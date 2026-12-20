/* lv-MPS v1.11 kernel C plugin loader (supply primitive, M0).
 *
 * Implements kernel/plugin.h: dlopen + descriptor validation + Cell creation
 * + init/fini dispatch + load records. The loader is a supply primitive: it
 * validates ABI/symbols/metadata and required mechanism capabilities, but
 * does not decide authorization policy, type compatibility, business order or
 * replacement (those belong to the meta loader/gate in M3/M6c). M0 supports the
 * KERNEL role only; a USER role request fails closed with LV_E_OUT_OF_SCOPE.
 *
 * Invariants:
 *   - dlopen/dlclose, descriptor entry, init and fini are never invoked while
 *     the loader mutex is held (reentrant loader queries from init/fini and
 *     concurrent loader inspection cannot deadlock);
 *   - the loader mutex protects the fixed record table and all loader-arena
 *     allocations (the arena is single-owner);
 *   - a load attempt reserves a record slot before any plugin code runs; every
 *     failure after that point stores a FAILED record (capacity permitting)
 *     and returns the original error plus a precise diagnostic;
 *   - a Cell is created only after descriptor validation; Cell state follows
 *     CREATED -> LOADING -> READY on success, LOADING -> FAILED -> DESTROYED on
 *     failed init with successful fini, and stays FAILED (or DRAINED) while
 *     cleanup is pending so unload can retry;
 *   - init failure still invokes fini with whatever instance_state init left;
 *     fini failure is recorded as LV_PLUGIN_RECORD_FINI_FAILED and the .so is
 *     kept loaded until cleanup succeeds;
 *   - duplicate active plugin ids are rejected (the existing record is left
 *     untouched); failed/unloaded ids may be loaded again. Replacement is not
 *     part of M0.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>

#include "../internal/boot/boot_internal.h"
#include "../internal/initial/initial_loader_internal.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Bounded instance arena handed to each plugin through env.arena. It is
 * carved from the loader arena per load attempt (never freed; the loader's
 * record table bounds the number of attempts). */
#define LOADER_INSTANCE_ARENA_BYTES (64u * 1024u)

_Static_assert(sizeof(lv_kernel_plugin_entry_fn) == sizeof(void *),
               "function and object pointers must have equal size on POSIX");

typedef struct loader_slot {
    bool used;
    lv_plugin_load_record rec;
    void *dl_handle;
    lv_err (*fini_fn)(void *);
    void *instance_state;
    bool fini_done;
} loader_slot;

struct lv_plugin_loader {
    lv_plugin_loader_config cfg;
    pthread_mutex_t lock;
    loader_slot *slots;
    uint32_t max_plugins;
    uint64_t next_load_id;
};

static bool loader_state_occupies_id(uint32_t state)
{
    return state == (uint32_t)LV_PLUGIN_LOADING ||
           state == (uint32_t)LV_PLUGIN_ACTIVE ||
           state == (uint32_t)LV_PLUGIN_UNLOADING ||
           state == (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
}

static int loader_lock_const(const lv_plugin_loader *loader)
{
    return pthread_mutex_lock((pthread_mutex_t *)&loader->lock);
}

static int loader_unlock_const(const lv_plugin_loader *loader)
{
    return pthread_mutex_unlock((pthread_mutex_t *)&loader->lock);
}

static void loader_snapshot_locked(const loader_slot *slot,
                                   lv_plugin_load_record *out)
{
    if (out != NULL) {
        *out = slot->rec;
    }
}

/* Mark a Cell as failed regardless of how far its load progressed; a cell
 * that is already failed or destroyed is accepted. */
static lv_err loader_cell_force_failed(lv_cell_core *cells,
                                       const lv_cell_id *cell)
{
    lv_cell_info info;
    lv_err err;

    err = lvmps_cell_core_get(cells, cell, &info);
    if (err == LV_E_STALE_HANDLE) {
        return LV_OK;
    }
    if (err != LV_OK) {
        return err;
    }
    if (info.state == (uint32_t)LV_CELL_FAILED ||
        info.state == (uint32_t)LV_CELL_DESTROYED) {
        return LV_OK;
    }
    return lvmps_cell_core_transition(cells, cell, (uint32_t)LV_CELL_FAILED);
}

/* Destroy a Cell that is no longer serving. A cell in a non-terminal state is
 * first moved to FAILED (the only non-terminal path that may reach DESTROYED
 * without serving) and then to DESTROYED. */
static lv_err loader_cell_destroy(lv_cell_core *cells, const lv_cell_id *cell)
{
    lv_cell_info info;
    lv_err err;

    err = lvmps_cell_core_get(cells, cell, &info);
    if (err == LV_E_STALE_HANDLE) {
        return LV_OK;
    }
    if (err != LV_OK) {
        return err;
    }
    if (info.state == (uint32_t)LV_CELL_DESTROYED) {
        return LV_OK;
    }
    if (info.state != (uint32_t)LV_CELL_FAILED &&
        info.state != (uint32_t)LV_CELL_DRAINED) {
        err = lvmps_cell_core_transition(cells, cell, (uint32_t)LV_CELL_FAILED);
        if (err != LV_OK) {
            return err;
        }
    }
    return lvmps_cell_core_transition(cells, cell, (uint32_t)LV_CELL_DESTROYED);
}

/* True iff the Cell has at least one direct child that is not DESTROYED.
 * CellCore counts historical (destroyed) children too, so live children are
 * resolved explicitly. Allocation failure fails closed. */
static lv_err loader_has_live_children(lv_cell_core *cells,
                                       const lv_cell_id *cell, bool *out_live)
{
    lv_cell_id stack_ids[16];
    lv_cell_id *ids = stack_ids;
    size_t total = 0u;
    size_t got = 0u;
    size_t i;
    lv_err err;

    *out_live = false;
    err = lvmps_cell_core_children(cells, cell, NULL, 0u, &total);
    if (err == LV_E_STALE_HANDLE) {
        return err;
    }
    if (err != LV_OK && err != LV_E_ARENA_FULL) {
        return err;
    }
    if (total == 0u) {
        return LV_OK;
    }
    if (total > sizeof(stack_ids) / sizeof(stack_ids[0])) {
        if (total > ((size_t)-1) / sizeof(lv_cell_id)) {
            return LV_E_ARENA_FULL;
        }
        ids = (lv_cell_id *)malloc(total * sizeof(lv_cell_id));
        if (ids == NULL) {
            return LV_E_ARENA_FULL;
        }
    }
    err = lvmps_cell_core_children(cells, cell, ids, total, &got);
    if (err != LV_OK || got != total) {
        if (ids != stack_ids) {
            free(ids);
        }
        return (err == LV_OK) ? LV_E_INTERNAL : err;
    }
    for (i = 0u; i < total && !(*out_live); ++i) {
        lv_cell_info child_info;
        if (lvmps_cell_core_get(cells, &ids[i], &child_info) == LV_OK &&
            child_info.state != (uint32_t)LV_CELL_DESTROYED) {
            *out_live = true;
        }
    }
    if (ids != stack_ids) {
        free(ids);
    }
    return LV_OK;
}

/* Validate a plugin descriptor against the loader configuration, the load
 * request and the mechanism table. Pure: no side effects. */
static lv_err loader_validate_desc(const lv_plugin_loader_config *cfg,
                                   const lv_kernel_plugin_desc *desc,
                                   const lv_plugin_load_spec *spec,
                                   lv_reason *out_reason,
                                   const char **out_detail)
{
    uint32_t i;

    *out_reason = LV_REASON_INTERNAL;
    *out_detail = "invalid plugin metadata";

    if (desc == NULL) {
        *out_reason = LV_REASON_TYPE_MISMATCH;
        *out_detail = "plugin entry returned no descriptor";
        return LV_E_TYPE_MISMATCH;
    }
    if (desc->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION) {
        *out_reason = LV_REASON_ABI_INCOMPATIBLE;
        *out_detail = "plugin API version is incompatible";
        return LV_E_TYPE_MISMATCH;
    }
    if (!lvmps_abi_compatible(lvmps_abi_pack(desc->abi_major, desc->abi_minor),
                              LVMPS_ABI_CURRENT)) {
        *out_reason = LV_REASON_ABI_INCOMPATIBLE;
        *out_detail = "plugin ABI is incompatible with this loader ABI";
        return LV_E_TYPE_MISMATCH;
    }
    if (desc->kind != (uint32_t)LV_KPLUG_KIND_GENERIC &&
        desc->kind != (uint32_t)LV_KPLUG_KIND_DECIDER) {
        *out_reason = LV_REASON_TYPE_MISMATCH;
        *out_detail = "plugin kind is unknown";
        return LV_E_TYPE_MISMATCH;
    }
    if (desc->flags != 0u) {
        *out_reason = LV_REASON_TYPE_MISMATCH;
        *out_detail = "plugin descriptor flags must be zero";
        return LV_E_TYPE_MISMATCH;
    }
    if (desc->version == 0u) {
        *out_reason = LV_REASON_TYPE_MISMATCH;
        *out_detail = "plugin version must be non-zero";
        return LV_E_TYPE_MISMATCH;
    }
    if (desc->plugin_id == NULL || desc->plugin_id[0] == '\0') {
        *out_reason = LV_REASON_TYPE_MISMATCH;
        *out_detail = "plugin id is missing";
        return LV_E_TYPE_MISMATCH;
    }
    if (desc->plugin_id_hash !=
        lvmps_fnv1a64(desc->plugin_id, strlen(desc->plugin_id))) {
        *out_reason = LV_REASON_TYPE_MISMATCH;
        *out_detail = "plugin id hash does not match plugin id";
        return LV_E_TYPE_MISMATCH;
    }
    if (desc->init == NULL) {
        *out_reason = LV_REASON_TYPE_MISMATCH;
        *out_detail = "plugin init callback is missing";
        return LV_E_TYPE_MISMATCH;
    }
    if (desc->dependency_count > 0u && desc->dependencies == NULL) {
        *out_reason = LV_REASON_TYPE_MISMATCH;
        *out_detail = "plugin dependency list is missing";
        return LV_E_TYPE_MISMATCH;
    }
    for (i = 0u; i < desc->dependency_count; ++i) {
        if (desc->dependencies[i] == NULL || desc->dependencies[i][0] == '\0') {
            *out_reason = LV_REASON_TYPE_MISMATCH;
            *out_detail = "plugin dependency name is missing";
            return LV_E_TYPE_MISMATCH;
        }
    }
    if (!lvmps_mechanism_has(cfg->mechanisms, desc->required_mechanisms)) {
        *out_reason = LV_REASON_MISSING_COVERAGE;
        *out_detail = "plugin requires a mechanism capability that is not available";
        return LV_E_NOT_READY;
    }
    if (spec->expected_id != NULL &&
        strcmp(spec->expected_id, desc->plugin_id) != 0) {
        *out_reason = LV_REASON_TYPE_MISMATCH;
        *out_detail = "plugin id does not match the expected id";
        return LV_E_TYPE_MISMATCH;
    }
    if (spec->expected_id_hash != 0u &&
        spec->expected_id_hash != desc->plugin_id_hash) {
        *out_reason = LV_REASON_TYPE_MISMATCH;
        *out_detail = "plugin id hash does not match the expected hash";
        return LV_E_TYPE_MISMATCH;
    }
    if (spec->expected_version != 0u &&
        spec->expected_version != desc->version) {
        *out_reason = LV_REASON_VERSION_MISMATCH;
        *out_detail = "plugin version does not match the expected version";
        return LV_E_TYPE_MISMATCH;
    }
    return LV_OK;
}

/* Finalize a load failure that left no Cell (pre-descriptor, descriptor,
 * duplicate id, arena exhaustion before Cell creation). */
static lv_err loader_finalize_no_cell(lv_plugin_loader *loader,
                                      loader_slot *slot, void *dl_handle,
                                      lv_err err, lv_reason reason,
                                      const char *detail,
                                      lv_plugin_load_record *out_record,
                                      lv_diag *out_diag)
{
    lv_plugin_load_record snapshot;

    memset(&snapshot, 0, sizeof(snapshot));
    if (dl_handle != NULL) {
        (void)dlclose(dl_handle);
    }
    pthread_mutex_lock(&loader->lock);
    slot->rec.state = (uint32_t)LV_PLUGIN_FAILED;
    slot->rec.flags = LV_PLUGIN_RECORD_NONE;
    slot->rec.last_error = err;
    slot->rec.reason = (uint32_t)reason;
    slot->dl_handle = NULL;
    loader_snapshot_locked(slot, &snapshot);
    pthread_mutex_unlock(&loader->lock);
    if (out_record != NULL) {
        *out_record = snapshot;
    }
    return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER, err,
                                reason, detail);
}

/* Finalize a load failure after a Cell was created and init (or the READY
 * transition) failed. init failure still calls fini; cleanup failure is kept
 * retryable. */
static lv_err loader_fail_after_cell(lv_plugin_loader *loader,
                                     loader_slot *slot, const lv_cell_id *cell,
                                     void *dl_handle,
                                     lv_err (*fini_fn)(void *),
                                     void *instance_state, lv_err err,
                                     lv_reason reason, const char *detail,
                                     lv_plugin_load_record *out_record,
                                     lv_diag *out_diag)
{
    lv_plugin_load_record snapshot;
    lv_err ferr = LV_OK;
    lv_err terr;
    bool fini_ok;
    bool destroyed = false;
    bool keep_handle;

    memset(&snapshot, 0, sizeof(snapshot));
    if (fini_fn != NULL) {
        ferr = lvmps_boot_err_normalize(fini_fn(instance_state));
    }
    terr = loader_cell_force_failed(loader->cfg.cells, cell);
    if (terr != LV_OK && ferr == LV_OK) {
        ferr = terr;
    }
    fini_ok = (ferr == LV_OK);
    if (fini_ok) {
        destroyed = (loader_cell_destroy(loader->cfg.cells, cell) == LV_OK);
    }
    keep_handle = (!fini_ok || !destroyed);
    if (!keep_handle && dl_handle != NULL) {
        (void)dlclose(dl_handle);
    }

    pthread_mutex_lock(&loader->lock);
    slot->fini_fn = fini_fn;
    slot->instance_state = instance_state;
    slot->fini_done = fini_ok;
    slot->dl_handle = keep_handle ? dl_handle : NULL;
    slot->rec.state = (uint32_t)LV_PLUGIN_FAILED;
    slot->rec.last_error = err;
    slot->rec.reason = (uint32_t)reason;
    slot->rec.flags = keep_handle ? LV_PLUGIN_RECORD_FINI_FAILED
                                  : LV_PLUGIN_RECORD_NONE;
    loader_snapshot_locked(slot, &snapshot);
    pthread_mutex_unlock(&loader->lock);

    if (out_record != NULL) {
        *out_record = snapshot;
    }
    return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER, err,
                                reason, detail);
}

lv_err lvmps_plugin_loader_create(const lv_plugin_loader_config *cfg,
                                  lv_plugin_loader **out)
{
    lv_plugin_loader *loader = NULL;
    loader_slot *slots = NULL;
    void *mem = NULL;
    size_t slots_bytes;
    lv_err err;

    if (out != NULL) {
        *out = NULL;
    }
    if (cfg == NULL || out == NULL || cfg->arena == NULL || cfg->cells == NULL ||
        cfg->handles == NULL || cfg->mechanisms == NULL ||
        cfg->issuance_domain == 0u || cfg->max_plugins < 1u ||
        cfg->flags != 0u) {
        return LV_E_INTERNAL;
    }
    if (cfg->mechanisms->api_version != LVMPS_MECHANISM_API_VERSION) {
        return LV_E_TYPE_MISMATCH;
    }
    if (cfg->mechanisms->struct_size < sizeof(lv_mechanism_table)) {
        return LV_E_INTERNAL;
    }

    err = lvmps_arena_alloc(cfg->arena, sizeof(*loader), 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    loader = (lv_plugin_loader *)mem;
    memset(loader, 0, sizeof(*loader));

    slots_bytes = (size_t)cfg->max_plugins * sizeof(*slots);
    if (slots_bytes / sizeof(*slots) != (size_t)cfg->max_plugins) {
        return LV_E_ARENA_FULL;
    }
    mem = NULL;
    err = lvmps_arena_alloc(cfg->arena, slots_bytes, 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    slots = (loader_slot *)mem;
    memset(slots, 0, slots_bytes);

    if (pthread_mutex_init(&loader->lock, NULL) != 0) {
        return LV_E_INTERNAL;
    }
    loader->cfg = *cfg;
    loader->slots = slots;
    loader->max_plugins = cfg->max_plugins;
    loader->next_load_id = 0u;
    *out = loader;
    return LV_OK;
}

lv_err lvmps_plugin_loader_load(lv_plugin_loader *loader, const char *path,
                                const lv_plugin_load_spec *spec,
                                lv_plugin_load_record *out_record,
                                lv_diag *out_diag)
{
    loader_slot *slot = NULL;
    uint32_t i;
    void *dl_handle = NULL;
    void *sym = NULL;
    lv_kernel_plugin_entry_fn entry = NULL;
    const lv_kernel_plugin_desc *desc = NULL;
    const char *pid_copy = NULL;
    lv_arena *instance_arena = NULL;
    lv_cell_id cell;
    lv_cell_spec cell_spec;
    lv_kernel_plugin_env env;
    void *instance_state = NULL;
    lv_err err;
    lv_err ierr;
    lv_reason reason = LV_REASON_INTERNAL;
    const char *detail = NULL;

    if (out_record != NULL) {
        memset(out_record, 0, sizeof(*out_record));
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (loader == NULL || path == NULL || path[0] == '\0' || spec == NULL ||
        spec->flags != 0u || spec->reserved != 0u ||
        (spec->role != (uint32_t)LV_PLUGIN_ROLE_KERNEL &&
         spec->role != (uint32_t)LV_PLUGIN_ROLE_USER) ||
        spec->cell_max_inflight < 1u ||
        (!lvmps_boot_cell_id_is_zero(&spec->parent) &&
         !lvmps_cell_id_valid(spec->parent))) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "invalid loader load argument");
    }

    /* Reserve a record slot before any foreign code runs. The table bounds
     * both active plugins and failed attempts; a full table is rejected with
     * no record. */
    if (pthread_mutex_lock(&loader->lock) != 0) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "loader lock failed");
    }
    for (i = 0u; i < loader->max_plugins; ++i) {
        if (!loader->slots[i].used) {
            slot = &loader->slots[i];
            break;
        }
    }
    if (slot == NULL) {
        pthread_mutex_unlock(&loader->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                    LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                    "loader record table is full");
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = true;
    loader->next_load_id += 1u;
    if (loader->next_load_id == 0u) {
        loader->next_load_id = 1u;
    }
    slot->rec.load_id = loader->next_load_id;
    slot->rec.state = (uint32_t)LV_PLUGIN_LOADING;
    slot->rec.reason = (uint32_t)LV_REASON_NONE;
    pthread_mutex_unlock(&loader->lock);

    /* M0 accepts kernel-role plugins only; the user plugin loader is M3. */
    if (spec->role != (uint32_t)LV_PLUGIN_ROLE_KERNEL) {
        return loader_finalize_no_cell(loader, slot, NULL, LV_E_OUT_OF_SCOPE,
                                       LV_REASON_OUT_OF_SCOPE,
                                       "user-role plugins are not supported by the M0 kernel loader",
                                       out_record, out_diag);
    }

    dlerror();
    dl_handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (dl_handle == NULL) {
        return loader_finalize_no_cell(loader, slot, NULL, LV_E_NOT_READY,
                                       LV_REASON_NOT_READY,
                                       "plugin shared object could not be loaded",
                                       out_record, out_diag);
    }

    dlerror();
    sym = dlsym(dl_handle, LVMPS_KERNEL_PLUGIN_SYMBOL);
    if (sym == NULL) {
        return loader_finalize_no_cell(loader, slot, dl_handle, LV_E_NOT_READY,
                                       LV_REASON_NOT_READY,
                                       "plugin entry symbol is missing",
                                       out_record, out_diag);
    }
    memcpy(&entry, &sym, sizeof(entry));
    desc = entry();
    err = loader_validate_desc(&loader->cfg, desc, spec, &reason, &detail);
    if (err != LV_OK) {
        return loader_finalize_no_cell(loader, slot, dl_handle, err, reason,
                                       detail, out_record, out_diag);
    }

    /* Copy audit metadata and check for a duplicate active identity under
     * the loader lock. The attempted identity is retained in a FAILED record
     * even when the duplicate is rejected; failed/unloaded records do not
     * reserve the id. */
    err = LV_OK;
    reason = LV_REASON_TYPE_MISMATCH;
    detail = "duplicate active plugin id";
    if (pthread_mutex_lock(&loader->lock) != 0) {
        return loader_finalize_no_cell(loader, slot, dl_handle, LV_E_INTERNAL,
                                       LV_REASON_INTERNAL,
                                       "loader lock failed", out_record,
                                       out_diag);
    }
    {
        size_t id_len = strlen(desc->plugin_id);
        void *copy_mem = NULL;
        lv_err aerr = lvmps_arena_alloc(loader->cfg.arena, id_len + 1u, 1u,
                                        &copy_mem);
        if (aerr != LV_OK) {
            reason = LV_REASON_CAPACITY;
            detail = "loader arena cannot hold the plugin id";
            err = LV_E_ARENA_FULL;
        } else {
            memcpy(copy_mem, desc->plugin_id, id_len + 1u);
            pid_copy = (const char *)copy_mem;
            slot->rec.plugin_id = pid_copy;
            slot->rec.plugin_id_hash = desc->plugin_id_hash;
            slot->rec.plugin_version = desc->version;
            slot->rec.kind = desc->kind;
            slot->rec.reason = (uint32_t)LV_REASON_NONE;
            slot->rec.last_error = LV_OK;
        }
    }
    if (err == LV_OK) {
        for (i = 0u; i < loader->max_plugins; ++i) {
            loader_slot *other = &loader->slots[i];
            if (other == slot || !other->used ||
                !loader_state_occupies_id(other->rec.state) ||
                other->rec.plugin_id == NULL) {
                continue;
            }
            if (strcmp(other->rec.plugin_id, desc->plugin_id) == 0) {
                err = LV_E_TYPE_MISMATCH;
                break;
            }
        }
    }
    pthread_mutex_unlock(&loader->lock);
    if (err != LV_OK) {
        return loader_finalize_no_cell(loader, slot, dl_handle, err, reason,
                                       detail, out_record, out_diag);
    }

    /* Per-plugin instance arena carved from the loader arena. */
    {
        void *chunk = NULL;
        err = LV_OK;
        if (pthread_mutex_lock(&loader->lock) != 0) {
            err = LV_E_INTERNAL;
        } else {
            err = lvmps_arena_alloc(loader->cfg.arena,
                                    LOADER_INSTANCE_ARENA_BYTES,
                                    LVMPS_ARENA_ALIGNMENT, &chunk);
            pthread_mutex_unlock(&loader->lock);
        }
        if (err != LV_OK) {
            return loader_finalize_no_cell(loader, slot, dl_handle,
                                           LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                           "loader arena cannot hold a plugin instance arena",
                                           out_record, out_diag);
        }
        err = lvmps_arena_create(chunk, LOADER_INSTANCE_ARENA_BYTES,
                                 &instance_arena);
        if (err != LV_OK) {
            return loader_finalize_no_cell(loader, slot, dl_handle,
                                           LV_E_INTERNAL, LV_REASON_INTERNAL,
                                           "plugin instance arena could not be created",
                                           out_record, out_diag);
        }
    }

    /* Create the Cell and enter LOADING before invoking init. */
    memset(&cell_spec, 0, sizeof(cell_spec));
    cell_spec.parent = spec->parent;
    cell_spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    cell_spec.roles = 0u;
    cell_spec.image_ref = 0u;
    cell_spec.max_inflight = spec->cell_max_inflight;
    cell_spec.quota_units = spec->cell_quota_units;
    memset(&cell, 0, sizeof(cell));
    err = lvmps_cell_core_add(loader->cfg.cells, &cell_spec, &cell);
    if (err != LV_OK) {
        return loader_finalize_no_cell(loader, slot, dl_handle, err,
                                       lvmps_boot_reason_for_err(err),
                                       "cell creation failed", out_record,
                                       out_diag);
    }
    pthread_mutex_lock(&loader->lock);
    slot->rec.cell = cell;
    pthread_mutex_unlock(&loader->lock);

    err = lvmps_cell_core_transition(loader->cfg.cells, &cell,
                                     (uint32_t)LV_CELL_LOADING);
    if (err != LV_OK) {
        (void)loader_cell_force_failed(loader->cfg.cells, &cell);
        (void)loader_cell_destroy(loader->cfg.cells, &cell);
        return loader_finalize_no_cell(loader, slot, dl_handle, err,
                                       lvmps_boot_reason_for_err(err),
                                       "cell could not enter LOADING", out_record,
                                       out_diag);
    }

    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.cell = cell;
    env.arena = instance_arena;
    env.handles = loader->cfg.handles;
    env.cells = loader->cfg.cells;
    env.gate = loader->cfg.gate;
    env.faults = loader->cfg.faults;
    env.judge = loader->cfg.judge;
    env.mechanisms = loader->cfg.mechanisms;
    env.plugin_id = pid_copy;
    env.plugin_id_hash = desc->plugin_id_hash;
    env.plugin_version = desc->version;
    env.flags = 0u;

    /* init runs outside the loader lock. */
    ierr = lvmps_boot_err_normalize(desc->init(&env, &instance_state));
    if (ierr != LV_OK) {
        return loader_fail_after_cell(loader, slot, &cell, dl_handle, desc->fini,
                                      instance_state, ierr,
                                      lvmps_boot_reason_for_err(ierr),
                                      "plugin init failed", out_record,
                                      out_diag);
    }

    err = lvmps_cell_core_transition(loader->cfg.cells, &cell,
                                     (uint32_t)LV_CELL_READY);
    if (err != LV_OK) {
        return loader_fail_after_cell(loader, slot, &cell, dl_handle, desc->fini,
                                      instance_state, err,
                                      lvmps_boot_reason_for_err(err),
                                      "cell could not enter READY after init",
                                      out_record, out_diag);
    }

    {
        lv_plugin_load_record snapshot;
        memset(&snapshot, 0, sizeof(snapshot));
        pthread_mutex_lock(&loader->lock);
        slot->rec.state = (uint32_t)LV_PLUGIN_ACTIVE;
        slot->rec.flags = LV_PLUGIN_RECORD_NONE;
        slot->rec.last_error = LV_OK;
        slot->rec.reason = (uint32_t)LV_REASON_NONE;
        slot->dl_handle = dl_handle;
        slot->fini_fn = desc->fini;
        slot->instance_state = instance_state;
        slot->fini_done = false;
        loader_snapshot_locked(slot, &snapshot);
        pthread_mutex_unlock(&loader->lock);
        if (out_record != NULL) {
            *out_record = snapshot;
        }
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

/* Restore an ACTIVE record after an unload attempt was refused before any
 * state change was committed. */
static void loader_restore_active(lv_plugin_loader *loader, loader_slot *slot)
{
    pthread_mutex_lock(&loader->lock);
    if (slot->rec.state == (uint32_t)LV_PLUGIN_UNLOADING) {
        slot->rec.state = (uint32_t)LV_PLUGIN_ACTIVE;
    }
    pthread_mutex_unlock(&loader->lock);
}

static lv_err loader_finish_unload_success(lv_plugin_loader *loader,
                                           loader_slot *slot,
                                           bool keep_last_error,
                                           lv_diag *out_diag)
{
    pthread_mutex_lock(&loader->lock);
    slot->rec.state = (uint32_t)LV_PLUGIN_UNLOADED;
    slot->rec.flags = LV_PLUGIN_RECORD_NONE;
    if (!keep_last_error) {
        slot->rec.last_error = LV_OK;
        slot->rec.reason = (uint32_t)LV_REASON_NONE;
    }
    slot->dl_handle = NULL;
    slot->fini_done = true;
    pthread_mutex_unlock(&loader->lock);
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

lv_err lvmps_plugin_loader_unload(lv_plugin_loader *loader, uint64_t load_id,
                                  lv_diag *out_diag)
{
    loader_slot *slot = NULL;
    uint32_t state;
    uint32_t i;
    lv_err err;
    lv_err ferr;
    lv_err (*fini_fn)(void *) = NULL;
    void *instance_state = NULL;
    void *dl_handle = NULL;
    bool fini_done = false;
    bool keep_last_error = false;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (loader == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "loader argument is missing");
    }
    if (pthread_mutex_lock(&loader->lock) != 0) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "loader lock failed");
    }
    for (i = 0u; i < loader->max_plugins; ++i) {
        if (loader->slots[i].used &&
            loader->slots[i].rec.load_id == load_id) {
            slot = &loader->slots[i];
            break;
        }
    }
    if (slot == NULL) {
        pthread_mutex_unlock(&loader->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    "unknown load id");
    }
    state = slot->rec.state;
    pthread_mutex_unlock(&loader->lock);

    switch (state) {
    case LV_PLUGIN_ACTIVE: {
        lv_cell_info info;
        bool live = false;

        pthread_mutex_lock(&loader->lock);
        if (slot->rec.state != (uint32_t)LV_PLUGIN_ACTIVE) {
            pthread_mutex_unlock(&loader->lock);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        LV_E_NOT_READY, LV_REASON_NOT_READY,
                                        "plugin is not in an unloadable state");
        }
        slot->rec.state = (uint32_t)LV_PLUGIN_UNLOADING;
        pthread_mutex_unlock(&loader->lock);

        err = lvmps_cell_core_get(loader->cfg.cells, &slot->rec.cell, &info);
        if (err != LV_OK) {
            loader_restore_active(loader, slot);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        err, lvmps_boot_reason_for_err(err),
                                        "plugin cell is not readable");
        }
        err = loader_has_live_children(loader->cfg.cells, &slot->rec.cell,
                                       &live);
        if (err != LV_OK) {
            loader_restore_active(loader, slot);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        err, lvmps_boot_reason_for_err(err),
                                        "cannot inspect plugin cell children");
        }
        if (info.in_flight != 0u || info.reserved_units != 0u || live) {
            loader_restore_active(loader, slot);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        LV_E_DRAINING, LV_REASON_NOT_READY,
                                        "plugin cell still has in-flight work or live children");
        }
        if (info.state == (uint32_t)LV_CELL_READY ||
            info.state == (uint32_t)LV_CELL_RUNNING) {
            err = lvmps_cell_core_transition(loader->cfg.cells,
                                             &slot->rec.cell,
                                             (uint32_t)LV_CELL_DRAINING);
            if (err != LV_OK) {
                loader_restore_active(loader, slot);
                return lvmps_boot_diag_fail(out_diag,
                                            LVMPS_BOOT_COMPONENT_LOADER, err,
                                            lvmps_boot_reason_for_err(err),
                                            "plugin cell could not enter DRAINING");
            }
            info.state = (uint32_t)LV_CELL_DRAINING;
        } else if (info.state != (uint32_t)LV_CELL_DRAINING &&
                   info.state != (uint32_t)LV_CELL_DRAINED) {
            loader_restore_active(loader, slot);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        LV_E_NOT_READY, LV_REASON_NOT_READY,
                                        "plugin cell is not in a drainable state");
        }
        if (info.state == (uint32_t)LV_CELL_DRAINING) {
            err = lvmps_cell_core_transition(loader->cfg.cells,
                                             &slot->rec.cell,
                                             (uint32_t)LV_CELL_DRAINED);
            if (err != LV_OK) {
                loader_restore_active(loader, slot);
                return lvmps_boot_diag_fail(out_diag,
                                            LVMPS_BOOT_COMPONENT_LOADER, err,
                                            lvmps_boot_reason_for_err(err),
                                            "plugin cell could not enter DRAINED");
            }
        }

        pthread_mutex_lock(&loader->lock);
        fini_fn = slot->fini_fn;
        instance_state = slot->instance_state;
        dl_handle = slot->dl_handle;
        fini_done = slot->fini_done;
        pthread_mutex_unlock(&loader->lock);

        ferr = LV_OK;
        if (!fini_done && fini_fn != NULL) {
            ferr = lvmps_boot_err_normalize(fini_fn(instance_state));
        }
        if (ferr != LV_OK) {
            pthread_mutex_lock(&loader->lock);
            slot->rec.state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
            slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
            slot->rec.last_error = ferr;
            slot->rec.reason = (uint32_t)lvmps_boot_reason_for_err(ferr);
            pthread_mutex_unlock(&loader->lock);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        ferr, lvmps_boot_reason_for_err(ferr),
                                        "plugin fini failed; unload can be retried");
        }
        err = loader_cell_destroy(loader->cfg.cells, &slot->rec.cell);
        if (err != LV_OK) {
            pthread_mutex_lock(&loader->lock);
            slot->rec.state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
            slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
            slot->rec.last_error = err;
            slot->rec.reason = (uint32_t)lvmps_boot_reason_for_err(err);
            slot->dl_handle = dl_handle;
            slot->fini_done = true;
            pthread_mutex_unlock(&loader->lock);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        err, lvmps_boot_reason_for_err(err),
                                        "plugin cell could not be destroyed after fini; unload can be retried");
        }
        if (dl_handle != NULL && dlclose(dl_handle) != 0) {
            pthread_mutex_lock(&loader->lock);
            slot->rec.state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
            slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
            slot->rec.last_error = LV_E_INTERNAL;
            slot->rec.reason = (uint32_t)LV_REASON_INTERNAL;
            slot->dl_handle = dl_handle;
            slot->fini_done = true;
            pthread_mutex_unlock(&loader->lock);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        "plugin shared object could not be closed; unload can be retried");
        }
        return loader_finish_unload_success(loader, slot, false, out_diag);
    }

    case LV_PLUGIN_UNLOAD_FAILED: {
        pthread_mutex_lock(&loader->lock);
        if (slot->rec.state != (uint32_t)LV_PLUGIN_UNLOAD_FAILED) {
            pthread_mutex_unlock(&loader->lock);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        LV_E_NOT_READY, LV_REASON_NOT_READY,
                                        "plugin is not in an unloadable state");
        }
        slot->rec.state = (uint32_t)LV_PLUGIN_UNLOADING;
        fini_fn = slot->fini_fn;
        instance_state = slot->instance_state;
        dl_handle = slot->dl_handle;
        fini_done = slot->fini_done;
        pthread_mutex_unlock(&loader->lock);

        if (!fini_done) {
            ferr = LV_OK;
            if (fini_fn != NULL) {
                ferr = lvmps_boot_err_normalize(fini_fn(instance_state));
            }
            if (ferr != LV_OK) {
                pthread_mutex_lock(&loader->lock);
                slot->rec.state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
                slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
                slot->rec.last_error = ferr;
                slot->rec.reason = (uint32_t)lvmps_boot_reason_for_err(ferr);
                pthread_mutex_unlock(&loader->lock);
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                            ferr, lvmps_boot_reason_for_err(ferr),
                                            "plugin fini retry failed; unload can be retried");
            }
            pthread_mutex_lock(&loader->lock);
            slot->fini_done = true;
            pthread_mutex_unlock(&loader->lock);
        }
        err = loader_cell_destroy(loader->cfg.cells, &slot->rec.cell);
        if (err != LV_OK) {
            pthread_mutex_lock(&loader->lock);
            slot->rec.state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
            slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
            slot->rec.last_error = err;
            slot->rec.reason = (uint32_t)lvmps_boot_reason_for_err(err);
            pthread_mutex_unlock(&loader->lock);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        err, lvmps_boot_reason_for_err(err),
                                        "plugin cell could not be destroyed; unload can be retried");
        }
        if (dl_handle != NULL && dlclose(dl_handle) != 0) {
            pthread_mutex_lock(&loader->lock);
            slot->rec.state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
            slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
            slot->rec.last_error = LV_E_INTERNAL;
            slot->rec.reason = (uint32_t)LV_REASON_INTERNAL;
            slot->dl_handle = dl_handle;
            pthread_mutex_unlock(&loader->lock);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        "plugin shared object could not be closed; unload can be retried");
        }
        return loader_finish_unload_success(loader, slot, false, out_diag);
    }

    case LV_PLUGIN_FAILED: {
        pthread_mutex_lock(&loader->lock);
        if (slot->rec.state != (uint32_t)LV_PLUGIN_FAILED ||
            (slot->rec.flags & LV_PLUGIN_RECORD_FINI_FAILED) == 0u) {
            uint32_t flags = slot->rec.flags;
            pthread_mutex_unlock(&loader->lock);
            if (flags == 0u) {
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                            LV_E_NOT_READY, LV_REASON_NOT_READY,
                                            "failed load record has no pending cleanup");
            }
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        LV_E_NOT_READY, LV_REASON_NOT_READY,
                                        "plugin is not in an unloadable state");
        }
        slot->rec.state = (uint32_t)LV_PLUGIN_UNLOADING;
        fini_fn = slot->fini_fn;
        instance_state = slot->instance_state;
        dl_handle = slot->dl_handle;
        fini_done = slot->fini_done;
        keep_last_error = true;
        pthread_mutex_unlock(&loader->lock);

        if (!fini_done) {
            ferr = LV_OK;
            if (fini_fn != NULL) {
                ferr = lvmps_boot_err_normalize(fini_fn(instance_state));
            }
            if (ferr != LV_OK) {
                pthread_mutex_lock(&loader->lock);
                slot->rec.state = (uint32_t)LV_PLUGIN_FAILED;
                slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
                pthread_mutex_unlock(&loader->lock);
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                            ferr, lvmps_boot_reason_for_err(ferr),
                                            "plugin fini retry failed; unload can be retried");
            }
            pthread_mutex_lock(&loader->lock);
            slot->fini_done = true;
            pthread_mutex_unlock(&loader->lock);
        }
        err = loader_cell_destroy(loader->cfg.cells, &slot->rec.cell);
        if (err != LV_OK) {
            pthread_mutex_lock(&loader->lock);
            slot->rec.state = (uint32_t)LV_PLUGIN_FAILED;
            slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
            slot->rec.last_error = err;
            slot->rec.reason = (uint32_t)lvmps_boot_reason_for_err(err);
            pthread_mutex_unlock(&loader->lock);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        err, lvmps_boot_reason_for_err(err),
                                        "failed-load cell could not be destroyed; unload can be retried");
        }
        if (dl_handle != NULL && dlclose(dl_handle) != 0) {
            pthread_mutex_lock(&loader->lock);
            slot->rec.state = (uint32_t)LV_PLUGIN_FAILED;
            slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
            slot->rec.last_error = LV_E_INTERNAL;
            slot->rec.reason = (uint32_t)LV_REASON_INTERNAL;
            slot->dl_handle = dl_handle;
            pthread_mutex_unlock(&loader->lock);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                        LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        "plugin shared object could not be closed; unload can be retried");
        }
        return loader_finish_unload_success(loader, slot, keep_last_error,
                                            out_diag);
    }

    default:
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_LOADER,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "record is not unloadable in its current state");
    }
}

lv_err lvmps_plugin_loader_get(const lv_plugin_loader *loader, uint64_t load_id,
                               lv_plugin_load_record *out)
{
    uint32_t i;
    lv_err err = LV_E_STALE_HANDLE;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (loader == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (loader_lock_const(loader) != 0) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < loader->max_plugins; ++i) {
        const loader_slot *slot = &loader->slots[i];
        if (slot->used && slot->rec.load_id == load_id) {
            *out = slot->rec;
            err = LV_OK;
            break;
        }
    }
    (void)loader_unlock_const(loader);
    return err;
}

lv_err lvmps_plugin_loader_count(const lv_plugin_loader *loader,
                                 uint32_t *out_count)
{
    uint32_t i;
    uint32_t n = 0u;

    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (loader == NULL || out_count == NULL) {
        return LV_E_INTERNAL;
    }
    if (loader_lock_const(loader) != 0) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < loader->max_plugins; ++i) {
        if (loader->slots[i].used) {
            n += 1u;
        }
    }
    (void)loader_unlock_const(loader);
    *out_count = n;
    return LV_OK;
}

/* L0-02: resolve an optional auxiliary exported symbol from a loaded ACTIVE
 * kernel plugin. The loader is a supply primitive: it resolves the symbol with
 * dlsym and returns the plugin-owned pointer; it does not interpret it. The
 * lookup and the dlsym run under the loader lock so a concurrent unload cannot
 * close the handle in between; no plugin callback is invoked and no lock is
 * held across a return to plugin code. The returned pointer is valid only
 * until the plugin is unloaded (and the plugin may be unloaded immediately
 * after this call returns). */
lv_err lvmps_plugin_loader_resolve(lv_plugin_loader *loader, uint64_t load_id,
                                   const char *symbol, void **out)
{
    loader_slot *slot = NULL;
    void *sym = NULL;
    const char *derr = NULL;
    uint32_t i;

    if (out != NULL) {
        *out = NULL;
    }
    if (loader == NULL || symbol == NULL || symbol[0] == '\0' || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&loader->lock) != 0) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < loader->max_plugins; ++i) {
        if (loader->slots[i].used &&
            loader->slots[i].rec.load_id == load_id) {
            slot = &loader->slots[i];
            break;
        }
    }
    if (slot == NULL) {
        pthread_mutex_unlock(&loader->lock);
        return LV_E_STALE_HANDLE;
    }
    if (slot->rec.state != (uint32_t)LV_PLUGIN_ACTIVE) {
        pthread_mutex_unlock(&loader->lock);
        return LV_E_NOT_READY;
    }
    if (slot->dl_handle == NULL) {
        pthread_mutex_unlock(&loader->lock);
        return LV_E_NOT_READY;
    }
    (void)dlerror();
    sym = dlsym(slot->dl_handle, symbol);
    derr = dlerror();
    if (derr != NULL || sym == NULL) {
        pthread_mutex_unlock(&loader->lock);
        return LV_E_OUT_OF_SCOPE;
    }
    *out = sym;
    pthread_mutex_unlock(&loader->lock);
    return LV_OK;
}

/* Internal record enumeration for the kernel plugin manifest (M10 C6).
 * Copies used records oldest-load-id first so callers get a deterministic
 * observation without any plugin callback or side effect. */
lv_err lvmps_initial_loader_snapshot_records(const lv_plugin_loader *loader,
                                             lv_plugin_load_record *out,
                                             uint32_t cap,
                                             uint32_t *out_count)
{
    uint32_t i;
    uint32_t total = 0u;
    uint32_t copied = 0u;

    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (loader == NULL || out_count == NULL || (out == NULL && cap != 0u)) {
        return LV_E_INTERNAL;
    }
    if (loader_lock_const(loader) != 0) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < loader->max_plugins; ++i) {
        if (!loader->slots[i].used) {
            continue;
        }
        total += 1u;
        if (out != NULL && copied < cap) {
            out[copied] = loader->slots[i].rec;
            copied += 1u;
        }
    }
    (void)loader_unlock_const(loader);
    *out_count = total;
    if (out != NULL && cap > 1u) {
        uint32_t a;
        for (a = 1u; a < copied; ++a) {
            lv_plugin_load_record key = out[a];
            uint32_t b = a;
            while (b > 0u && out[b - 1u].load_id > key.load_id) {
                out[b] = out[b - 1u];
                b -= 1u;
            }
            out[b] = key;
        }
    }
    if (out == NULL) {
        return LV_OK; /* count-only query */
    }
    return total > cap ? LV_E_ARENA_FULL : LV_OK;
}

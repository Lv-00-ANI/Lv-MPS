/* lv-MPS v1.11 minimal meta loader / C direct user plugin host (M1).
 *
 * Implements kernel/meta.h (lv_meta_loader_ops) in the host library; the
 * initial-material wrapper src/v111/plugins/initial/kplug_meta_loader.c calls
 * the service entry points below and exports lvmps_meta_loader_ops_v1.
 *
 * Semantics (frozen M1 contract):
 *   - load_user validates path/args, reserves a record, dlopens the user .so,
 *     validates the C direct user ABI (entry symbol, descriptor, platform ABI,
 *     id/hash/version, expected_*, hook mask vs exported hook symbols, call
 *     entry for BUSINESS/META, unsupported hook families, plugin dependencies),
 *     creates a RESTRICTED Cell under the requested parent, runs init and
 *     activates the plugin. Loading and binding are not authority: the loaded
 *     plugin is only reachable through the gate target callback or checker ops
 *     retrieval.
 *   - The governed target callback adapts lv_gate_request into lv_user_call,
 *     invokes desc.call, maps the explicit lv_user_call_result outcome into
 *     lv_finish_report (NONE/invalid -> UNKNOWN), and never infers the outcome
 *     from status. A callback invoked without a valid admission ticket
 *     (bypass attempt) or after the plugin stopped being ACTIVE invokes no
 *     plugin code and fails closed; a bypass attempt is also recorded as a
 *     BYPASS fault fact when a fault log is available.
 *   - unload_user refuses with LV_E_DRAINING while target calls are in flight
 *     or while the plugin Cell has live children / in-flight admissions;
 *     init failure still calls fini and leaves a FAILED record; fini failure
 *     leaves an UNLOAD_FAILED retryable record; unload success makes the old
 *     load_id stale (LV_E_STALE_HANDLE).
 *   - The loader never guesses artifact paths and never treats a user plugin
 *     as kernel material: ids in the reserved "kplug." namespace are rejected.
 *
 * Deliberate M1 limits (reported, not silently accepted):
 *   - user plugin dependencies are not resolved (dependency_count > 0 fails
 *     closed with LV_E_NOT_READY / MISSING_COVERAGE);
 *   - hook families TYPE and OUTBOUND have no frozen user hook ABI in M1 and
 *     are rejected (LV_E_NOT_READY); CHECKER/AUTH/DISPOSAL symbols are
 *     validated but only CHECKER ops are retrievable (AUTH/DISPOSAL wiring is
 *     M4/M6a);
 *   - the target adapter passes empty args/out slices (protocol payloads M3);
 *   - the per-plugin instance arena is a bounded 16 KiB block; user plugins
 *     are trusted same-process C in M1 (no untrusted isolation, M8).
 *
 * ASCII-only by contract (checked by scripts/check-ascii.sh).
 */
#include "meta_loader.h"

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/plugin/plugin.h>

#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define META_COMPONENT "kplug.meta_loader"
#define META_COMPONENT_VERSION 1u
#define META_STATE_MAGIC 0x4D455441u /* "META" */
#define META_MAX_RECORDS 128u
#define META_MAX_ID_LEN 127u
#define META_USER_ARENA_BYTES (16u * 1024u)

typedef struct meta_state meta_state;

typedef struct meta_slot {
    uint32_t used;
    uint32_t inflight;
    uint32_t pins; /* active pinned symbol/hook lookups; blocks unload */
    uint32_t fini_done;
    uint32_t reserved0;
    char id_buf[META_MAX_ID_LEN + 1u];
    lv_user_plugin_record rec;
    void *dl_handle;
    lv_arena *user_arena;
    void *arena_mem;
    void *instance_state;
    lv_err (*fini_fn)(void *);
    lv_err (*call_fn)(void *, const lv_user_call *, lv_user_call_result *);
    const lv_checker_ops *checker_ops;
    const lv_auth_ops *auth_ops;
    const lv_disposal_ops *disposal_ops;
} meta_slot;

/* Callback context handed to gate callers. Never freed while the loader state
 * lives; ctx->load_id ties it to one specific load so a stale context can never
 * reach a newer plugin that reuses the record slot. */
typedef struct meta_cb_ctx {
    meta_state *state;
    uint32_t index;
    uint32_t reserved;
    uint64_t load_id;
} meta_cb_ctx;

struct meta_state {
    uint32_t magic;
    uint32_t reserved;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_fault_log *faults;
    pthread_mutex_t lock;
    uint64_t next_load_id;
    lv_meta_loader_ops ops;
    lv_meta_loader_ext_ops ext_ops;
    meta_slot slots[META_MAX_RECORDS];
    meta_cb_ctx cbs[META_MAX_RECORDS];
};

_Static_assert(sizeof(meta_state) <= 60u * 1024u,
               "meta loader state must fit the kernel plugin instance arena");

/* --------------------------------------------------------------- helpers */

static bool meta_err_closed(lv_err err)
{
    switch (err) {
    case LV_OK:
    case LV_E_STALE_HANDLE:
    case LV_E_TYPE_MISMATCH:
    case LV_E_OWNER_MISMATCH:
    case LV_E_OUT_OF_SCOPE:
    case LV_E_UNJUDGED:
    case LV_E_CONSTRAINT_CHANGED:
    case LV_E_LEASE_EXPIRED:
    case LV_E_NOT_READY:
    case LV_E_DRAINING:
    case LV_E_DESTROYED:
    case LV_E_POOL_GONE:
    case LV_E_POOL_EPOCH:
    case LV_E_POOL_FULL:
    case LV_E_NOT_POOLABLE:
    case LV_E_DEPTH_EXCEEDED:
    case LV_E_ARENA_FULL:
    case LV_E_INTERNAL:
        return true;
    default:
        return false;
    }
}

static lv_err meta_err_normalize(lv_err err)
{
    if (err == LV_OK) {
        return LV_OK;
    }
    return meta_err_closed(err) ? err : LV_E_INTERNAL;
}

static lv_reason meta_reason_for_err(lv_err err)
{
    switch (err) {
    case LV_OK:
        return LV_REASON_NONE;
    case LV_E_STALE_HANDLE:
        return LV_REASON_HANDLE_STALE;
    case LV_E_TYPE_MISMATCH:
        return LV_REASON_TYPE_MISMATCH;
    case LV_E_OWNER_MISMATCH:
        return LV_REASON_OWNER_MISMATCH;
    case LV_E_OUT_OF_SCOPE:
        return LV_REASON_OUT_OF_SCOPE;
    case LV_E_UNJUDGED:
        return LV_REASON_UNDECIDABLE;
    case LV_E_CONSTRAINT_CHANGED:
        return LV_REASON_CONSTRAINT_CHANGED;
    case LV_E_LEASE_EXPIRED:
        return LV_REASON_LEASE_EXPIRED;
    case LV_E_NOT_READY:
        return LV_REASON_NOT_READY;
    case LV_E_DRAINING:
        return LV_REASON_NOT_READY;
    case LV_E_DESTROYED:
        return LV_REASON_NOT_READY;
    case LV_E_POOL_FULL:
        return LV_REASON_CAPACITY;
    case LV_E_ARENA_FULL:
        return LV_REASON_CAPACITY;
    case LV_E_DEPTH_EXCEEDED:
        return LV_REASON_DEPTH_EXCEEDED;
    case LV_E_INTERNAL:
    default:
        return LV_REASON_INTERNAL;
    }
}

static lv_err meta_diag_fail(lv_diag *diag, lv_err err, lv_reason reason,
                             const char *detail)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->budget_kind = (uint32_t)LV_BUDGET_NONE;
        diag->flags = 0u;
        diag->component_version = META_COMPONENT_VERSION;
        diag->line = 0u;
        diag->component = META_COMPONENT;
        diag->detail = detail;
        diag->location = NULL;
    }
    return err;
}

static bool meta_mode_valid(uint32_t mode)
{
    return mode == (uint32_t)LV_MODE_RESTRICTED ||
           mode == (uint32_t)LV_MODE_UNRESTRICTED;
}

/* Copy a loaded record snapshot; caller holds the state lock. */
static void meta_snapshot_locked(const meta_slot *slot, lv_user_plugin_record *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->hooks = slot->rec.hooks;
    out->state = slot->rec.state;
    out->flags = slot->rec.flags;
    out->load_id = slot->rec.load_id;
    out->cell = slot->rec.cell;
    out->plugin_id = slot->rec.plugin_id;
    out->plugin_id_hash = slot->rec.plugin_id_hash;
    out->plugin_version = slot->rec.plugin_version;
    out->reserved = 0u;
    out->last_error = slot->rec.last_error;
    out->reason = slot->rec.reason;
}

static bool meta_occupies_id(uint32_t state)
{
    return state == (uint32_t)LV_PLUGIN_LOADING ||
           state == (uint32_t)LV_PLUGIN_ACTIVE ||
           state == (uint32_t)LV_PLUGIN_UNLOADING ||
           state == (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
}

/* Force a non-terminal Cell to FAILED and then DESTROYED. */
static lv_err meta_cell_destroy(lv_cell_core *cells, const lv_cell_id *cell)
{
    lv_cell_info info;
    lv_err err;

    err = lvmps_cell_core_get(cells, cell, &info);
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

/* Determine whether the plugin Cell still has in-flight admissions or live
 * children. CellCore's info.children counts every direct child ever recorded
 * (including DESTROYED ones), so liveness must be checked per child: a child
 * ends only at DESTROYED. More children than the bounded inspection buffer is
 * treated as busy (fail closed; M1 user plugins do not spawn children). */
#define META_CHILD_SCAN_MAX 64u

static lv_err meta_cell_busy(lv_cell_core *cells, const lv_cell_id *cell,
                             bool *out_busy)
{
    lv_cell_info info;
    lv_err err;
    lv_cell_id ids[META_CHILD_SCAN_MAX];
    size_t total = 0u;
    size_t i;
    size_t scan;

    *out_busy = false;
    err = lvmps_cell_core_get(cells, cell, &info);
    if (err != LV_OK) {
        return err;
    }
    if (info.in_flight != 0u || info.reserved_units != 0u) {
        *out_busy = true;
        return LV_OK;
    }
    if (info.children == 0u) {
        return LV_OK;
    }
    err = lvmps_cell_core_children(cells, cell, ids, META_CHILD_SCAN_MAX,
                                   &total);
    if (err != LV_OK && err != LV_E_ARENA_FULL) {
        return err;
    }
    if (total > META_CHILD_SCAN_MAX) {
        *out_busy = true;
        return LV_OK;
    }
    scan = total;
    for (i = 0u; i < scan; ++i) {
        lv_cell_info child_info;
        if (lvmps_cell_core_get(cells, &ids[i], &child_info) != LV_OK) {
            *out_busy = true;
            return LV_OK;
        }
        if (child_info.state != (uint32_t)LV_CELL_DESTROYED) {
            *out_busy = true;
            return LV_OK;
        }
    }
    return LV_OK;
}

/* Record a boundary-bypass attempt observed by the target callback. Failure to
 * record is not reported as success of the operation (the callback still fails
 * closed); the gate itself is not involved because a bypass is by definition
 * outside the governed path. */
static void meta_emit_bypass(meta_state *state, const lv_gate_request *request,
                             uint64_t commit_ref, lv_reason reason)
{
    lv_fault_record fact;
    lv_diag diag;

    if (state == NULL || state->faults == NULL || request == NULL ||
        !lvmps_cell_id_valid(request->actor)) {
        return;
    }
    memset(&fact, 0, sizeof(fact));
    fact.subject = request->actor;
    if (lvmps_op_id_valid(request->op)) {
        fact.op = request->op;
    }
    fact.commit_ref = commit_ref;
    fact.mode = meta_mode_valid(request->mode) ? request->mode
                                               : (uint32_t)LV_MODE_RESTRICTED;
    fact.phase = (uint32_t)LV_FAULT_PHASE_BYPASS;
    fact.reason = (uint32_t)reason;
    fact.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_TERMINATE;
    fact.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_TERMINATE;
    fact.flags = 0u;
    lvmps_diag_clear(&diag);
    (void)lvmps_fault_emit(state->faults, &fact, &diag);
}

/* ------------------------------------------------------ hook ABI validation */

static lv_err meta_validate_checker_ops(const lv_checker_ops *ops,
                                        lv_diag *diag)
{
    uint32_t i;

    if (ops == NULL) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "checker hook returned no ops");
    }
    if (ops->api_version != LVMPS_CHECKER_API_VERSION) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_ABI_INCOMPATIBLE,
                              "checker hook API version is incompatible");
    }
    if (ops->path_class != (uint32_t)LV_CHECKER_FAST &&
        ops->path_class != (uint32_t)LV_CHECKER_SLOW) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "checker hook path class is invalid");
    }
    if (ops->version == 0u || ops->flags != 0u) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "checker hook version/flags are invalid");
    }
    if (ops->checker_id == NULL || ops->checker_id[0] == '\0' ||
        ops->checker_id_hash !=
            lvmps_fnv1a64(ops->checker_id, strlen(ops->checker_id))) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "checker hook identity is inconsistent");
    }
    if (ops->type_id == 0u || ops->type_version == 0u ||
        ops->content_hash == 0u || ops->check == NULL) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "checker hook binding or check entry is missing");
    }
    if (ops->dependency_count > 0u) {
        if (ops->dependencies == NULL) {
            return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  "checker hook dependency list is missing");
        }
        for (i = 0u; i < ops->dependency_count; ++i) {
            const lv_checker_dep *dep = &ops->dependencies[i];
            if (dep->checker_id == NULL || dep->checker_id[0] == '\0' ||
                dep->checker_id_hash !=
                    lvmps_fnv1a64(dep->checker_id, strlen(dep->checker_id))) {
                return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                                      LV_REASON_TYPE_MISMATCH,
                                      "checker hook dependency is inconsistent");
            }
        }
    }
    return LV_OK;
}

static lv_err meta_validate_auth_ops(const lv_auth_ops *ops, lv_diag *diag)
{
    if (ops == NULL) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "auth hook returned no ops");
    }
    if (ops->api_version != LVMPS_AUTH_API_VERSION) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_ABI_INCOMPATIBLE,
                              "auth hook API version is incompatible");
    }
    if (ops->path_class != (uint32_t)LV_AUTH_FAST &&
        ops->path_class != (uint32_t)LV_AUTH_SLOW) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "auth hook path class is invalid");
    }
    if (ops->version == 0u || ops->flags != 0u || ops->decide == NULL) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "auth hook version/flags/decide are invalid");
    }
    if (ops->provider_id == NULL || ops->provider_id[0] == '\0' ||
        ops->provider_id_hash !=
            lvmps_fnv1a64(ops->provider_id, strlen(ops->provider_id))) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "auth hook identity is inconsistent");
    }
    return LV_OK;
}

static lv_err meta_validate_disposal_ops(const lv_disposal_ops *ops,
                                         lv_diag *diag)
{
    if (ops == NULL) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "disposal hook returned no ops");
    }
    if (ops->api_version != LVMPS_DISPOSAL_API_VERSION) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_ABI_INCOMPATIBLE,
                              "disposal hook API version is incompatible");
    }
    if (ops->path_class != (uint32_t)LV_DISPOSAL_FAST &&
        ops->path_class != (uint32_t)LV_DISPOSAL_SLOW) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "disposal hook path class is invalid");
    }
    if (ops->version == 0u || ops->flags != 0u || ops->dispose == NULL) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "disposal hook version/flags/dispose are invalid");
    }
    if (ops->plugin_id == NULL || ops->plugin_id[0] == '\0' ||
        ops->plugin_id_hash !=
            lvmps_fnv1a64(ops->plugin_id, strlen(ops->plugin_id))) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "disposal hook identity is inconsistent");
    }
    return LV_OK;
}

/* --------------------------------------------------------- load validation */

/* Pure validation of the user plugin descriptor against the frozen user ABI
 * and the load request. No side effects. */
static lv_err meta_validate_desc(const lv_user_plugin_load *spec,
                                 const lv_user_plugin_desc *desc,
                                 lv_diag *diag)
{
    uint32_t supported;
    uint32_t i;

    if (desc == NULL) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_ABI_INCOMPATIBLE,
                              "user plugin entry returned no descriptor");
    }
    if (desc->api_version != LVMPS_USER_PLUGIN_API_VERSION) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_ABI_INCOMPATIBLE,
                              "user plugin API version is incompatible");
    }
    if (desc->struct_size < (uint32_t)sizeof(lv_user_plugin_desc)) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_ABI_INCOMPATIBLE,
                              "user plugin descriptor is smaller than the ABI");
    }
    if (!lvmps_abi_compatible(lvmps_abi_pack(desc->abi_major, desc->abi_minor),
                              LVMPS_ABI_CURRENT)) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_ABI_INCOMPATIBLE,
                              "user plugin platform ABI is incompatible");
    }
    if (desc->flags != 0u || desc->version == 0u) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "user plugin flags/version are invalid");
    }
    if ((desc->hooks & ~(uint32_t)LV_PLUGIN_HOOK_MASK) != 0u) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_ABI_INCOMPATIBLE,
                              "user plugin declares unknown hook bits");
    }
    supported = (uint32_t)LV_PLUGIN_HOOK_BUSINESS |
                (uint32_t)LV_PLUGIN_HOOK_META |
                (uint32_t)LV_PLUGIN_HOOK_CHECKER |
                (uint32_t)LV_PLUGIN_HOOK_AUTH |
                (uint32_t)LV_PLUGIN_HOOK_DISPOSAL;
    if ((desc->hooks & ~supported) != 0u) {
        return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              "user hook family is not supported in M1");
    }
    if ((desc->hooks &
         ((uint32_t)LV_PLUGIN_HOOK_BUSINESS | (uint32_t)LV_PLUGIN_HOOK_META)) !=
            0u &&
        desc->call == NULL) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "BUSINESS/META user plugin has no call entry");
    }
    if (desc->init == NULL) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "user plugin init callback is missing");
    }
    if (desc->plugin_id == NULL || desc->plugin_id[0] == '\0') {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "user plugin id is missing");
    }
    if (strlen(desc->plugin_id) > (size_t)META_MAX_ID_LEN) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "user plugin id exceeds the loader limit");
    }
    if (strncmp(desc->plugin_id, "kplug.", 6u) == 0) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "user plugin id claims the kernel material namespace");
    }
    if (desc->plugin_id_hash !=
        lvmps_fnv1a64(desc->plugin_id, strlen(desc->plugin_id))) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "user plugin id hash does not match the id");
    }
    if (desc->dependency_count > 0u) {
        if (desc->dependencies == NULL) {
            return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  "user plugin dependency list is missing");
        }
        for (i = 0u; i < desc->dependency_count; ++i) {
            if (desc->dependencies[i] == NULL ||
                desc->dependencies[i][0] == '\0') {
                return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                                      LV_REASON_TYPE_MISMATCH,
                                      "user plugin dependency name is missing");
            }
        }
        /* M1 meta loader does not resolve user plugin dependencies; refusing
         * is honest fail-closed (dependency order is M3). */
        return meta_diag_fail(diag, LV_E_NOT_READY,
                              LV_REASON_MISSING_COVERAGE,
                              "user plugin dependencies are not resolved in M1");
    }
    if (spec->expected_id != NULL &&
        strcmp(spec->expected_id, desc->plugin_id) != 0) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "user plugin id does not match the expected id");
    }
    if (spec->expected_id_hash != 0u &&
        spec->expected_id_hash != desc->plugin_id_hash) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              "user plugin id hash does not match the expected hash");
    }
    if (spec->expected_version != 0u &&
        spec->expected_version != desc->version) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_VERSION_MISMATCH,
                              "user plugin version does not match the expected version");
    }
    return LV_OK;
}

/* Resolve and validate all hook symbols for the declared hook mask. Must match
 * exactly: a declared hook bit requires its symbol, and an exported hook symbol
 * without the matching bit is rejected. */
static lv_err meta_resolve_hooks(void *dl_handle, uint32_t hooks,
                                 const lv_checker_ops **out_checker,
                                 const lv_auth_ops **out_auth,
                                 const lv_disposal_ops **out_disposal,
                                 lv_diag *diag)
{
    void *csym;
    void *asym;
    void *dsym;
    bool has_c;
    bool has_a;
    bool has_d;
    bool want_c = (hooks & (uint32_t)LV_PLUGIN_HOOK_CHECKER) != 0u;
    bool want_a = (hooks & (uint32_t)LV_PLUGIN_HOOK_AUTH) != 0u;
    bool want_d = (hooks & (uint32_t)LV_PLUGIN_HOOK_DISPOSAL) != 0u;
    lv_err err;

    *out_checker = NULL;
    *out_auth = NULL;
    *out_disposal = NULL;

    dlerror();
    csym = dlsym(dl_handle, LVMPS_CHECKER_SYMBOL);
    dlerror();
    asym = dlsym(dl_handle, LVMPS_AUTH_SYMBOL);
    dlerror();
    dsym = dlsym(dl_handle, LVMPS_DISPOSAL_SYMBOL);
    has_c = csym != NULL;
    has_a = asym != NULL;
    has_d = dsym != NULL;
    if (has_c != want_c || has_a != want_a || has_d != want_d) {
        return meta_diag_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_ABI_INCOMPATIBLE,
                              "user plugin hook mask and exported symbols do not match");
    }
    if (want_c) {
        lv_checker_entry_fn fn = NULL;
        const lv_checker_ops *ops;
        memcpy(&fn, &csym, sizeof(fn));
        ops = fn();
        err = meta_validate_checker_ops(ops, diag);
        if (err != LV_OK) {
            return err;
        }
        *out_checker = ops;
    }
    if (want_a) {
        lv_auth_entry_fn fn = NULL;
        const lv_auth_ops *ops;
        memcpy(&fn, &asym, sizeof(fn));
        ops = fn();
        err = meta_validate_auth_ops(ops, diag);
        if (err != LV_OK) {
            return err;
        }
        *out_auth = ops;
    }
    if (want_d) {
        lv_disposal_entry_fn fn = NULL;
        const lv_disposal_ops *ops;
        memcpy(&fn, &dsym, sizeof(fn));
        ops = fn();
        err = meta_validate_disposal_ops(ops, diag);
        if (err != LV_OK) {
            return err;
        }
        *out_disposal = ops;
    }
    return LV_OK;
}

/* Finalize a load failure that never reached a Cell (argument/ABI/duplicate/
 * arena/cell-creation failure). Drops the dl handle and per-plugin arena, keeps
 * a FAILED record, and returns the original error. */
static lv_err meta_fail_no_cell(meta_state *state, uint32_t index,
                                void *dl_handle, void *arena_mem,
                                lv_err err, lv_reason reason,
                                const char *detail,
                                lv_user_plugin_record *out, lv_diag *diag)
{
    meta_slot *slot;
    lv_user_plugin_record snapshot;

    if (dl_handle != NULL) {
        (void)dlclose(dl_handle);
    }
    if (arena_mem != NULL) {
        free(arena_mem);
    }
    pthread_mutex_lock(&state->lock);
    slot = &state->slots[index];
    slot->rec.state = (uint32_t)LV_PLUGIN_FAILED;
    slot->rec.flags = LV_PLUGIN_RECORD_NONE;
    slot->rec.last_error = err;
    slot->rec.reason = (uint32_t)reason;
    slot->dl_handle = NULL;
    slot->arena_mem = NULL;
    slot->user_arena = NULL;
    slot->fini_done = 0u;
    state->cbs[index].load_id = 0u;
    meta_snapshot_locked(slot, &snapshot);
    pthread_mutex_unlock(&state->lock);
    if (out != NULL) {
        *out = snapshot;
    }
    return meta_diag_fail(diag, err, reason, detail);
}

/* Finalize an init/activation failure after a Cell exists. Always calls fini
 * when provided. If fini (or cleanup) fails the record stays FAILED with
 * FINI_FAILED and the handle/arena are retained so a later unload_user can
 * retry cleanup; the original init error is returned either way. */
static lv_err meta_fail_after_cell(meta_state *state, uint32_t index,
                                   const lv_user_plugin_desc *desc,
                                   void *instance_state,
                                   lv_err err, lv_reason reason,
                                   const char *detail,
                                   lv_user_plugin_record *out, lv_diag *diag)
{
    meta_slot *slot = &state->slots[index];
    lv_cell_id cell;
    void *dl_handle;
    void *arena_mem;
    lv_arena *user_arena;
    lv_err (*fini_fn)(void *) = desc->fini;
    lv_err ferr = LV_OK;
    lv_err cerr;
    bool cleanup_ok;
    lv_user_plugin_record snapshot;

    pthread_mutex_lock(&state->lock);
    cell = slot->rec.cell;
    dl_handle = slot->dl_handle;
    arena_mem = slot->arena_mem;
    user_arena = slot->user_arena;
    pthread_mutex_unlock(&state->lock);
    (void)user_arena;

    if (fini_fn != NULL) {
        ferr = meta_err_normalize(fini_fn(instance_state));
    }
    if (ferr == LV_OK) {
        cerr = meta_cell_destroy(state->cells, &cell);
        cleanup_ok = (cerr == LV_OK);
        if (!cleanup_ok) {
            ferr = cerr;
        }
    } else {
        cleanup_ok = false;
        /* Keep the Cell FAILED (not destroyed) so cleanup can be retried. */
        (void)lvmps_cell_core_transition(state->cells, &cell,
                                         (uint32_t)LV_CELL_FAILED);
    }

    if (cleanup_ok) {
        if (dl_handle != NULL) {
            (void)dlclose(dl_handle);
        }
        if (arena_mem != NULL) {
            free(arena_mem);
        }
    }

    pthread_mutex_lock(&state->lock);
    slot->rec.state = (uint32_t)LV_PLUGIN_FAILED;
    slot->rec.flags = cleanup_ok ? LV_PLUGIN_RECORD_NONE
                                 : LV_PLUGIN_RECORD_FINI_FAILED;
    slot->rec.last_error = err;
    slot->rec.reason = (uint32_t)reason;
    slot->fini_fn = fini_fn;
    slot->instance_state = instance_state;
    slot->fini_done = cleanup_ok ? 1u : 0u;
    if (cleanup_ok) {
        slot->dl_handle = NULL;
        slot->arena_mem = NULL;
        slot->user_arena = NULL;
    }
    state->cbs[index].load_id = 0u;
    meta_snapshot_locked(slot, &snapshot);
    pthread_mutex_unlock(&state->lock);
    if (out != NULL) {
        *out = snapshot;
    }
    /* The init/activation error is the returned cause; a cleanup failure is
     * recorded in the record flags (FINI_FAILED) and can be retried. */
    return meta_diag_fail(diag, err, reason, detail);
}

/* ------------------------------------------------------------- operations */

static lv_err meta_load_user(void *ctx, const lv_user_plugin_load *spec,
                             lv_user_plugin_record *out, lv_diag *diag)
{
    meta_state *state = (meta_state *)ctx;
    uint32_t index = 0u;
    uint32_t i;
    meta_slot *slot;
    void *dl_handle = NULL;
    void *sym = NULL;
    lv_user_plugin_entry_fn entry = NULL;
    const lv_user_plugin_desc *desc = NULL;
    const lv_checker_ops *checker_ops = NULL;
    const lv_auth_ops *auth_ops = NULL;
    const lv_disposal_ops *disposal_ops = NULL;
    void *arena_mem = NULL;
    lv_arena *user_arena = NULL;
    lv_cell_spec cell_spec;
    lv_cell_id cell;
    lv_cell_id zero_cell;
    lv_user_plugin_env env;
    void *instance_state = NULL;
    lv_err err;
    lv_err ierr;
    lv_user_plugin_record snapshot;
    bool slot_found = false;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL && out->struct_size < (uint32_t)sizeof(*out)) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "user plugin record struct_size is invalid");
    }
    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader state is not initialized");
    }
    memset(&zero_cell, 0, sizeof(zero_cell));
    if (spec == NULL ||
        spec->struct_size < (uint32_t)sizeof(lv_user_plugin_load) ||
        spec->flags != 0u || spec->reserved != 0u || spec->reserved2 != 0u ||
        spec->path == NULL || spec->path[0] == '\0' ||
        spec->max_inflight == 0u ||
        (!lvmps_cell_id_valid(spec->parent) &&
         memcmp(&spec->parent, &zero_cell, sizeof(zero_cell)) != 0)) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "invalid user plugin load argument");
    }

    /* Reserve a record slot before any foreign code runs. */
    if (pthread_mutex_lock(&state->lock) != 0) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader lock failed");
    }
    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        if (state->slots[i].used == 0u) {
            index = i;
            slot_found = true;
            break;
        }
    }
    if (!slot_found) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                              "meta loader record table is full");
    }
    slot = &state->slots[index];
    memset(slot, 0, sizeof(*slot));
    slot->used = 1u;
    state->next_load_id += 1u;
    if (state->next_load_id == 0u) {
        state->next_load_id = 1u;
    }
    slot->rec.load_id = state->next_load_id;
    slot->rec.state = (uint32_t)LV_PLUGIN_LOADING;
    slot->rec.reason = (uint32_t)LV_REASON_NONE;
    memset(&state->cbs[index], 0, sizeof(state->cbs[index]));
    state->cbs[index].state = state;
    state->cbs[index].index = index;
    state->cbs[index].load_id = slot->rec.load_id;
    pthread_mutex_unlock(&state->lock);

    /* dlopen and descriptor validation. */
    dlerror();
    dl_handle = dlopen(spec->path, RTLD_NOW | RTLD_LOCAL);
    if (dl_handle == NULL) {
        return meta_fail_no_cell(state, index, NULL, NULL, LV_E_NOT_READY,
                                 LV_REASON_NOT_READY,
                                 "user plugin shared object could not be loaded",
                                 out, diag);
    }
    dlerror();
    sym = dlsym(dl_handle, LVMPS_USER_PLUGIN_SYMBOL);
    if (sym == NULL) {
        return meta_fail_no_cell(state, index, dl_handle, NULL,
                                 LV_E_TYPE_MISMATCH,
                                 LV_REASON_ABI_INCOMPATIBLE,
                                 "user plugin entry symbol is missing", out,
                                 diag);
    }
    memcpy(&entry, &sym, sizeof(entry));
    desc = entry();
    err = meta_validate_desc(spec, desc, diag);
    if (err != LV_OK) {
        lv_reason reason = (diag != NULL) ? diag->reason
                                          : LV_REASON_TYPE_MISMATCH;
        const char *detail = (diag != NULL && diag->detail != NULL)
                                 ? diag->detail
                                 : "user plugin descriptor is invalid";
        return meta_fail_no_cell(state, index, dl_handle, NULL, err, reason,
                                 detail, out, diag);
    }
    err = meta_resolve_hooks(dl_handle, desc->hooks, &checker_ops, &auth_ops,
                             &disposal_ops, diag);
    if (err != LV_OK) {
        lv_reason reason = (diag != NULL) ? diag->reason
                                          : LV_REASON_TYPE_MISMATCH;
        const char *detail = (diag != NULL && diag->detail != NULL)
                                 ? diag->detail
                                 : "user plugin hooks are invalid";
        return meta_fail_no_cell(state, index, dl_handle, NULL, err, reason,
                                 detail, out, diag);
    }

    /* Copy identity and reject duplicate active ids under the lock. */
    pthread_mutex_lock(&state->lock);
    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        const meta_slot *other = &state->slots[i];
        if (other == slot || other->used == 0u ||
            !meta_occupies_id(other->rec.state) ||
            other->rec.plugin_id == NULL) {
            continue;
        }
        if (strcmp(other->rec.plugin_id, desc->plugin_id) == 0) {
            pthread_mutex_unlock(&state->lock);
            return meta_fail_no_cell(state, index, dl_handle, NULL,
                                     LV_E_TYPE_MISMATCH,
                                     LV_REASON_TYPE_MISMATCH,
                                     "duplicate active user plugin id", out,
                                     diag);
        }
    }
    {
        size_t id_len = strlen(desc->plugin_id);
        memcpy(slot->id_buf, desc->plugin_id, id_len + 1u);
        slot->rec.plugin_id = slot->id_buf;
        slot->rec.plugin_id_hash = desc->plugin_id_hash;
        slot->rec.plugin_version = desc->version;
        slot->rec.hooks = desc->hooks;
        slot->call_fn = desc->call;
        slot->fini_fn = desc->fini;
        slot->checker_ops = checker_ops;
        slot->auth_ops = auth_ops;
        slot->disposal_ops = disposal_ops;
    }
    pthread_mutex_unlock(&state->lock);

    /* Per-plugin bounded instance arena (heap-backed so the loader arena stays
     * bounded; freed on unload/cleanup). */
    if (posix_memalign(&arena_mem, (size_t)LVMPS_ARENA_ALIGNMENT,
                       (size_t)META_USER_ARENA_BYTES) != 0 ||
        arena_mem == NULL) {
        return meta_fail_no_cell(state, index, dl_handle, NULL,
                                 LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                 "user plugin instance arena allocation failed",
                                 out, diag);
    }
    err = lvmps_arena_create(arena_mem, (size_t)META_USER_ARENA_BYTES,
                             &user_arena);
    if (err != LV_OK) {
        return meta_fail_no_cell(state, index, dl_handle, arena_mem,
                                 LV_E_INTERNAL, LV_REASON_INTERNAL,
                                 "user plugin instance arena could not be created",
                                 out, diag);
    }

    /* Create the RESTRICTED Cell and enter LOADING before init. */
    memset(&cell_spec, 0, sizeof(cell_spec));
    cell_spec.parent = spec->parent;
    cell_spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    cell_spec.roles = 0u;
    cell_spec.image_ref = 0u;
    cell_spec.max_inflight = spec->max_inflight;
    cell_spec.reserved = 0u;
    cell_spec.quota_units = spec->quota_units;
    memset(&cell, 0, sizeof(cell));
    err = lvmps_cell_core_add(state->cells, &cell_spec, &cell);
    if (err != LV_OK) {
        return meta_fail_no_cell(state, index, dl_handle, arena_mem, err,
                                 meta_reason_for_err(err),
                                 "user plugin cell could not be created", out,
                                 diag);
    }
    pthread_mutex_lock(&state->lock);
    slot->rec.cell = cell;
    slot->dl_handle = dl_handle;
    slot->arena_mem = arena_mem;
    slot->user_arena = user_arena;
    pthread_mutex_unlock(&state->lock);

    err = lvmps_cell_core_transition(state->cells, &cell,
                                     (uint32_t)LV_CELL_LOADING);
    if (err != LV_OK) {
        (void)meta_cell_destroy(state->cells, &cell);
        return meta_fail_no_cell(state, index, dl_handle, arena_mem, err,
                                 meta_reason_for_err(err),
                                 "user plugin cell could not enter LOADING", out,
                                 diag);
    }

    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_USER_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.cell = cell;
    env.arena = user_arena;
    env.plugin_id = slot->id_buf;
    env.plugin_id_hash = desc->plugin_id_hash;
    env.plugin_version = desc->version;
    env.flags = 0u;

    /* init runs outside the loader lock. */
    ierr = meta_err_normalize(desc->init(&env, &instance_state));
    if (ierr != LV_OK) {
        return meta_fail_after_cell(state, index, desc, instance_state, ierr,
                                    meta_reason_for_err(ierr),
                                    "user plugin init failed", out, diag);
    }

    err = lvmps_cell_core_transition(state->cells, &cell,
                                     (uint32_t)LV_CELL_READY);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(state->cells, &cell,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    if (err != LV_OK) {
        return meta_fail_after_cell(state, index, desc, instance_state, err,
                                    meta_reason_for_err(err),
                                    "user plugin cell could not become RUNNING",
                                    out, diag);
    }

    pthread_mutex_lock(&state->lock);
    slot->rec.state = (uint32_t)LV_PLUGIN_ACTIVE;
    slot->rec.flags = LV_PLUGIN_RECORD_NONE;
    slot->rec.last_error = LV_OK;
    slot->rec.reason = (uint32_t)LV_REASON_NONE;
    slot->instance_state = instance_state;
    slot->fini_done = 0u;
    state->cbs[index].load_id = slot->rec.load_id;
    meta_snapshot_locked(slot, &snapshot);
    pthread_mutex_unlock(&state->lock);
    if (out != NULL) {
        *out = snapshot;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err meta_get_user(void *ctx, uint64_t load_id,
                            lv_user_plugin_record *out, lv_diag *diag)
{
    meta_state *state = (meta_state *)ctx;
    uint32_t i;
    bool found = false;
    lv_user_plugin_record snapshot;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader state is not initialized");
    }
    if (out == NULL || out->struct_size < (uint32_t)sizeof(*out)) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "user plugin record output is invalid");
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader lock failed");
    }
    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        if (state->slots[i].used != 0u &&
            state->slots[i].rec.load_id == load_id) {
            meta_snapshot_locked(&state->slots[i], &snapshot);
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&state->lock);
    if (!found) {
        return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              "unknown user plugin load id");
    }
    *out = snapshot;
    return LV_OK;
}

static lv_err meta_count_user(void *ctx, uint32_t *out_count, lv_diag *diag)
{
    meta_state *state = (meta_state *)ctx;
    uint32_t i;
    uint32_t count = 0u;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader state is not initialized");
    }
    if (out_count == NULL) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "user plugin count output is missing");
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader lock failed");
    }
    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        if (state->slots[i].used != 0u) {
            count += 1u;
        }
    }
    pthread_mutex_unlock(&state->lock);
    *out_count = count;
    return LV_OK;
}

/* Unload helper: finish a drain/destroy/fini/dlclose sequence from a captured
 * slot snapshot. The caller has already set the record to UNLOADING. Returns
 * LV_OK on success and fills *out_arena_mem (to free after unlock); on failure
 * the record is left retryable and the error is returned. */
static lv_err meta_unload_finish(meta_state *state, uint32_t index,
                                 bool keep_last_error, lv_diag *diag)
{
    meta_slot *slot = &state->slots[index];
    lv_cell_id cell;
    void *dl_handle;
    void *arena_mem;
    void *instance_state;
    lv_err (*fini_fn)(void *);
    bool fini_done;
    lv_err err;
    lv_err ferr;
    lv_err cerr;

    pthread_mutex_lock(&state->lock);
    cell = slot->rec.cell;
    dl_handle = slot->dl_handle;
    arena_mem = slot->arena_mem;
    instance_state = slot->instance_state;
    fini_fn = slot->fini_fn;
    fini_done = slot->fini_done != 0u;
    pthread_mutex_unlock(&state->lock);

    /* Drain the Cell if it is not already DRAINED/DESTROYED. UNLOADING is only
     * entered when no in-flight work or children existed, so these transitions
     * are expected to succeed; failure is kept retryable. */
    if (!fini_done) {
        lv_cell_info info;
        err = lvmps_cell_core_get(state->cells, &cell, &info);
        if (err == LV_OK && info.state != (uint32_t)LV_CELL_DRAINED &&
            info.state != (uint32_t)LV_CELL_FAILED &&
            info.state != (uint32_t)LV_CELL_DESTROYED) {
            if (info.state == (uint32_t)LV_CELL_READY ||
                info.state == (uint32_t)LV_CELL_RUNNING) {
                err = lvmps_cell_core_transition(state->cells, &cell,
                                                 (uint32_t)LV_CELL_DRAINING);
            } else {
                err = LV_OK;
            }
            if (err == LV_OK) {
                err = lvmps_cell_core_transition(state->cells, &cell,
                                                 (uint32_t)LV_CELL_DRAINED);
            }
            if (err != LV_OK) {
                pthread_mutex_lock(&state->lock);
                slot->rec.state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
                slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
                slot->rec.last_error = err;
                slot->rec.reason = (uint32_t)meta_reason_for_err(err);
                pthread_mutex_unlock(&state->lock);
                return meta_diag_fail(diag, err, meta_reason_for_err(err),
                                      "user plugin cell could not be drained");
            }
        }
        if (fini_fn != NULL) {
            ferr = meta_err_normalize(fini_fn(instance_state));
            if (ferr != LV_OK) {
                pthread_mutex_lock(&state->lock);
                slot->rec.state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
                slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
                slot->rec.last_error = ferr;
                slot->rec.reason = (uint32_t)meta_reason_for_err(ferr);
                pthread_mutex_unlock(&state->lock);
                return meta_diag_fail(diag, ferr, meta_reason_for_err(ferr),
                                      "user plugin fini failed; unload can be retried");
            }
        }
        pthread_mutex_lock(&state->lock);
        slot->fini_done = 1u;
        pthread_mutex_unlock(&state->lock);
    }

    /* Destroy the Cell (DRAINED/FAILED -> DESTROYED). */
    cerr = meta_cell_destroy(state->cells, &cell);
    if (cerr != LV_OK) {
        pthread_mutex_lock(&state->lock);
        slot->rec.state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
        slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
        slot->rec.last_error = cerr;
        slot->rec.reason = (uint32_t)meta_reason_for_err(cerr);
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, cerr, meta_reason_for_err(cerr),
                              "user plugin cell could not be destroyed; unload can be retried");
    }
    if (dl_handle != NULL && dlclose(dl_handle) != 0) {
        pthread_mutex_lock(&state->lock);
        slot->rec.state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
        slot->rec.flags |= LV_PLUGIN_RECORD_FINI_FAILED;
        slot->rec.last_error = LV_E_INTERNAL;
        slot->rec.reason = (uint32_t)LV_REASON_INTERNAL;
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "user plugin shared object could not be closed; unload can be retried");
    }

    pthread_mutex_lock(&state->lock);
    slot->rec.state = (uint32_t)LV_PLUGIN_UNLOADED;
    slot->rec.flags = LV_PLUGIN_RECORD_NONE;
    if (!keep_last_error) {
        slot->rec.last_error = LV_OK;
        slot->rec.reason = (uint32_t)LV_REASON_NONE;
    }
    slot->dl_handle = NULL;
    slot->arena_mem = NULL;
    slot->user_arena = NULL;
    slot->instance_state = NULL;
    slot->fini_fn = NULL;
    slot->call_fn = NULL;
    slot->checker_ops = NULL;
    slot->auth_ops = NULL;
    slot->disposal_ops = NULL;
    slot->fini_done = 0u;
    slot->inflight = 0u;
    slot->pins = 0u;
    state->cbs[index].load_id = 0u;
    pthread_mutex_unlock(&state->lock);
    if (arena_mem != NULL) {
        free(arena_mem);
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err meta_unload_user(void *ctx, uint64_t load_id, lv_diag *diag)
{
    meta_state *state = (meta_state *)ctx;
    uint32_t i;
    uint32_t index = 0u;
    bool found = false;
    uint32_t state_now;
    bool busy = false;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader state is not initialized");
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader lock failed");
    }
    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        if (state->slots[i].used != 0u &&
            state->slots[i].rec.load_id == load_id) {
            index = i;
            found = true;
            break;
        }
    }
    if (!found) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              "unknown user plugin load id");
    }
    state_now = state->slots[index].rec.state;
    pthread_mutex_unlock(&state->lock);

    if (state_now == (uint32_t)LV_PLUGIN_UNLOADED) {
        return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              "user plugin is already unloaded");
    }
    if (state_now == (uint32_t)LV_PLUGIN_LOADING ||
        state_now == (uint32_t)LV_PLUGIN_UNLOADING) {
        return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              "user plugin is busy in another lifecycle step");
    }
    if (state_now == (uint32_t)LV_PLUGIN_FAILED) {
        bool pending;
        pthread_mutex_lock(&state->lock);
        pending = (state->slots[index].rec.flags &
                   LV_PLUGIN_RECORD_FINI_FAILED) != 0u;
        if (pending) {
            state->slots[index].rec.state = (uint32_t)LV_PLUGIN_UNLOADING;
        }
        pthread_mutex_unlock(&state->lock);
        if (!pending) {
            return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  "failed load record has no pending cleanup");
        }
        return meta_unload_finish(state, index, true, diag);
    }
    if (state_now == (uint32_t)LV_PLUGIN_UNLOAD_FAILED) {
        pthread_mutex_lock(&state->lock);
        if (state->slots[index].rec.state !=
            (uint32_t)LV_PLUGIN_UNLOAD_FAILED) {
            pthread_mutex_unlock(&state->lock);
            return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  "user plugin is not in an unloadable state");
        }
        state->slots[index].rec.state = (uint32_t)LV_PLUGIN_UNLOADING;
        pthread_mutex_unlock(&state->lock);
        return meta_unload_finish(state, index, false, diag);
    }
    if (state_now != (uint32_t)LV_PLUGIN_ACTIVE) {
        return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              "user plugin is not in an unloadable state");
    }

    /* ACTIVE: refuse while target calls are in flight or the Cell is busy. */
    pthread_mutex_lock(&state->lock);
    if (state->slots[index].rec.state != (uint32_t)LV_PLUGIN_ACTIVE) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              "user plugin is not in an unloadable state");
    }
    if (state->slots[index].inflight != 0u) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                              "user plugin has in-flight target calls");
    }
    if (state->slots[index].pins != 0u) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                              "user plugin has pinned symbol resolutions");
    }
    pthread_mutex_unlock(&state->lock);

    err = meta_cell_busy(state->cells, &state->slots[index].rec.cell, &busy);
    if (err != LV_OK) {
        return meta_diag_fail(diag, err, meta_reason_for_err(err),
                              "user plugin cell is not readable");
    }
    if (busy) {
        return meta_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                              "user plugin cell still has in-flight work or live children");
    }

    pthread_mutex_lock(&state->lock);
    if (state->slots[index].rec.state != (uint32_t)LV_PLUGIN_ACTIVE ||
        state->slots[index].inflight != 0u ||
        state->slots[index].pins != 0u) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                              "user plugin became busy before unload committed");
    }
    state->slots[index].rec.state = (uint32_t)LV_PLUGIN_UNLOADING;
    pthread_mutex_unlock(&state->lock);
    return meta_unload_finish(state, index, false, diag);
}

static lv_err meta_get_target(void *ctx, uint64_t load_id,
                              lv_gate_target_fn *out_fn, void **out_ctx,
                              lv_diag *diag);
static lv_err meta_get_checker_ops(void *ctx, uint64_t load_id,
                                   const lv_checker_ops **out_ops,
                                   lv_diag *diag);
static lv_err meta_target_callback(void *ctx, const lv_ticket *ticket,
                                   const lv_gate_request *request,
                                   lv_finish_report *report);

static lv_err meta_get_target(void *ctx, uint64_t load_id,
                              lv_gate_target_fn *out_fn, void **out_ctx,
                              lv_diag *diag)
{
    meta_state *state = (meta_state *)ctx;
    uint32_t i;
    meta_slot *slot;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader state is not initialized");
    }
    if (out_fn == NULL || out_ctx == NULL) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "target output arguments are missing");
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader lock failed");
    }
    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        slot = &state->slots[i];
        if (slot->used != 0u && slot->rec.load_id == load_id) {
            if (slot->rec.state == (uint32_t)LV_PLUGIN_ACTIVE) {
                if (slot->call_fn == NULL ||
                    (slot->rec.hooks &
                     ((uint32_t)LV_PLUGIN_HOOK_BUSINESS |
                      (uint32_t)LV_PLUGIN_HOOK_META)) == 0u) {
                    pthread_mutex_unlock(&state->lock);
                    return meta_diag_fail(diag, LV_E_NOT_READY,
                                          LV_REASON_NOT_READY,
                                          "user plugin has no governed call entry");
                }
                *out_fn = meta_target_callback;
                *out_ctx = &state->cbs[i];
                pthread_mutex_unlock(&state->lock);
                return LV_OK;
            }
            if (slot->rec.state == (uint32_t)LV_PLUGIN_UNLOADED) {
                pthread_mutex_unlock(&state->lock);
                return meta_diag_fail(diag, LV_E_STALE_HANDLE,
                                      LV_REASON_HANDLE_STALE,
                                      "user plugin has been unloaded");
            }
            pthread_mutex_unlock(&state->lock);
            return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  "user plugin is not active");
        }
    }
    pthread_mutex_unlock(&state->lock);
    return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "unknown user plugin load id");
}

static lv_err meta_get_checker_ops(void *ctx, uint64_t load_id,
                                   const lv_checker_ops **out_ops,
                                   lv_diag *diag)
{
    meta_state *state = (meta_state *)ctx;
    uint32_t i;
    meta_slot *slot;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader state is not initialized");
    }
    if (out_ops == NULL) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "checker ops output argument is missing");
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "meta loader lock failed");
    }
    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        slot = &state->slots[i];
        if (slot->used != 0u && slot->rec.load_id == load_id) {
            if (slot->rec.state == (uint32_t)LV_PLUGIN_ACTIVE) {
                const lv_checker_ops *ops = slot->checker_ops;
                if ((slot->rec.hooks & (uint32_t)LV_PLUGIN_HOOK_CHECKER) == 0u ||
                    ops == NULL) {
                    pthread_mutex_unlock(&state->lock);
                    return meta_diag_fail(diag, LV_E_NOT_READY,
                                          LV_REASON_NOT_READY,
                                          "user plugin exports no checker hook");
                }
                pthread_mutex_unlock(&state->lock);
                /* Re-validate shape at retrieval: the plugin is borrowed
                 * same-process memory and could have been mutated. */
                err = meta_validate_checker_ops(ops, diag);
                if (err != LV_OK) {
                    return err;
                }
                *out_ops = ops;
                return LV_OK;
            }
            if (slot->rec.state == (uint32_t)LV_PLUGIN_UNLOADED) {
                pthread_mutex_unlock(&state->lock);
                return meta_diag_fail(diag, LV_E_STALE_HANDLE,
                                      LV_REASON_HANDLE_STALE,
                                      "user plugin has been unloaded");
            }
            pthread_mutex_unlock(&state->lock);
            return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  "user plugin is not active");
        }
    }
    pthread_mutex_unlock(&state->lock);
    return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "unknown user plugin load id");
}

/* --------------------------------------------------------- target callback */

static void meta_report_fail_closed(lv_finish_report *report, lv_err status)
{
    if (report == NULL) {
        return;
    }
    report->outcome = (uint32_t)LV_FINISH_UNKNOWN;
    report->flags = 0u;
    report->target_status = status;
    report->reserved = 0u;
    report->disposition_ref = 0u;
    memset(&report->evidence, 0, sizeof(report->evidence));
}

static bool meta_ticket_matches(const lv_ticket *ticket,
                                const lv_gate_request *request)
{
    if (ticket == NULL || request == NULL) {
        return false;
    }
    if (ticket->ticket_id == 0u || ticket->nonce == 0u) {
        return false;
    }
    if (ticket->cell.realm != request->actor.realm ||
        ticket->cell.instance != request->actor.instance ||
        ticket->cell.generation != request->actor.generation) {
        return false;
    }
    if (ticket->op.issuance_domain != request->op.issuance_domain ||
        ticket->op.boot_generation != request->op.boot_generation ||
        ticket->op.sequence != request->op.sequence) {
        return false;
    }
    if (ticket->mode != request->mode ||
        ticket->effect_kind != request->effect_kind) {
        return false;
    }
    return true;
}

static lv_err meta_target_callback(void *ctx, const lv_ticket *ticket,
                                   const lv_gate_request *request,
                                   lv_finish_report *report)
{
    meta_cb_ctx *cb = (meta_cb_ctx *)ctx;
    meta_state *state;
    meta_slot *slot;
    lv_user_call call;
    lv_user_call_result result;
    lv_err (*call_fn)(void *, const lv_user_call *, lv_user_call_result *);
    void *instance_state;
    lv_err cerr;
    lv_err effective;
    uint32_t mapped;
    bool evidence_ok;
    bool active;

    if (report == NULL) {
        return LV_E_INTERNAL;
    }
    meta_report_fail_closed(report, LV_E_INTERNAL);
    if (cb == NULL || cb->state == NULL || cb->index >= META_MAX_RECORDS) {
        return LV_E_INTERNAL;
    }
    state = cb->state;
    if (state->magic != META_STATE_MAGIC) {
        return LV_E_INTERNAL;
    }

    /* Bypass detection: the target callback is only legitimate when called by
     * the gate with the matching admission ticket. A direct call with no or a
     * mismatched ticket never reaches plugin code and is reported as BYPASS. */
    if (!meta_ticket_matches(ticket, request)) {
        meta_emit_bypass(state, request, ticket != NULL ? ticket->ticket_id : 0u,
                         LV_REASON_OUT_OF_SCOPE);
        meta_report_fail_closed(report, LV_E_OUT_OF_SCOPE);
        return LV_E_OUT_OF_SCOPE;
    }
    if (request->effect_kind != (uint32_t)LV_EFFECT_NONE &&
        request->effect_kind != (uint32_t)LV_EFFECT_STATE &&
        request->effect_kind != (uint32_t)LV_EFFECT_EXTERNAL) {
        meta_report_fail_closed(report, LV_E_INTERNAL);
        return LV_E_INTERNAL;
    }

    pthread_mutex_lock(&state->lock);
    slot = &state->slots[cb->index];
    active = slot->used != 0u &&
             slot->rec.load_id == cb->load_id &&
             slot->rec.state == (uint32_t)LV_PLUGIN_ACTIVE &&
             slot->call_fn != NULL && slot->dl_handle != NULL;
    if (!active) {
        uint32_t state_now = slot->used != 0u ? slot->rec.state
                                              : (uint32_t)LV_PLUGIN_UNLOADED;
        pthread_mutex_unlock(&state->lock);
        if (state_now == (uint32_t)LV_PLUGIN_UNLOADED) {
            meta_report_fail_closed(report, LV_E_STALE_HANDLE);
            return LV_E_STALE_HANDLE;
        }
        meta_report_fail_closed(report, LV_E_NOT_READY);
        return LV_E_NOT_READY;
    }
    slot->inflight += 1u;
    call_fn = slot->call_fn;
    instance_state = slot->instance_state;
    pthread_mutex_unlock(&state->lock);

    memset(&call, 0, sizeof(call));
    call.struct_size = (uint32_t)sizeof(call);
    call.flags = 0u;
    call.mode = request->mode;
    call.effect_kind = request->effect_kind;
    call.op = request->op;
    call.subject = request->actor;
    call.target = request->target;
    call.args.ptr = NULL;
    call.args.len = 0u;
    call.out.buf = NULL;
    call.out.cap = 0u;
    call.out.len = 0u;
    call.args_codec = 0u;
    call.timeout_ms = 0u;
    call.reserved = 0u;
    call.reserved2 = 0u;

    memset(&result, 0, sizeof(result));
    result.struct_size = (uint32_t)sizeof(result);
    cerr = meta_err_normalize(call_fn(instance_state, &call, &result));

    pthread_mutex_lock(&state->lock);
    if (slot->inflight > 0u) {
        slot->inflight -= 1u;
    }
    pthread_mutex_unlock(&state->lock);

    /* Explicit outcome mapping; never inferred from status. */
    switch (result.outcome) {
    case LV_USER_OUTCOME_PERFORMED:
        mapped = (uint32_t)LV_FINISH_PERFORMED;
        break;
    case LV_USER_OUTCOME_NOT_PERFORMED:
        mapped = (uint32_t)LV_FINISH_NOT_PERFORMED;
        break;
    case LV_USER_OUTCOME_PARTIAL:
        mapped = (uint32_t)LV_FINISH_PARTIAL;
        break;
    case LV_USER_OUTCOME_UNKNOWN:
        mapped = (uint32_t)LV_FINISH_UNKNOWN;
        break;
    case LV_USER_OUTCOME_NONE:
    default:
        mapped = (uint32_t)LV_FINISH_UNKNOWN;
        break;
    }
    if (result.struct_size != 0u &&
        result.struct_size != (uint32_t)sizeof(result)) {
        mapped = (uint32_t)LV_FINISH_UNKNOWN;
    }

    effective = cerr;
    if (effective == LV_OK) {
        effective = meta_err_normalize(result.status);
    }

    /* Validate borrowed evidence before handing it to the gate finish path. */
    evidence_ok = result.evidence.kind <= (uint32_t)LV_EVIDENCE_DISPOSAL &&
                  (result.evidence.len == 0u || result.evidence.data != NULL);
    if (!evidence_ok) {
        mapped = (uint32_t)LV_FINISH_UNKNOWN;
        if (effective == LV_OK) {
            effective = LV_E_TYPE_MISMATCH;
        }
    }

    report->outcome = mapped;
    report->flags = 0u;
    report->target_status = effective;
    report->reserved = 0u;
    report->disposition_ref = 0u;
    memset(&report->evidence, 0, sizeof(report->evidence));
    if (evidence_ok) {
        report->evidence = result.evidence;
    }
    return effective;
}

/* ------------------------------------------------- meta loader extension ops */

/* Pins keep a plugin's shared object mapped while a borrowed ops pointer or
 * exported symbol is validated/resolved outside the loader lock. Unload
 * refuses with LV_E_DRAINING while any pin is held; a pin can only be taken
 * while the record is ACTIVE, so once the record becomes UNLOADING no new pin
 * can appear and dlclose() is safe. */

static lv_err meta_get_hook_ops(void *ctx, uint64_t load_id, uint32_t hook_kind,
                                const void **out_ops, lv_diag *diag)
{
    meta_state *state = (meta_state *)ctx;
    uint32_t i;
    uint32_t want_bit;
    uint32_t index = 0u;
    bool found = false;
    uint32_t state_now;
    const void *ops = NULL;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out_ops != NULL) {
        *out_ops = NULL;
    }
    if (out_ops == NULL) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_RETIRE_ARGS);
    }
    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_RETIRE_ARGS);
    }
    switch (hook_kind) {
    case (uint32_t)LV_PLUGIN_HOOK_AUTH:
        want_bit = (uint32_t)LV_PLUGIN_HOOK_AUTH;
        break;
    case (uint32_t)LV_PLUGIN_HOOK_DISPOSAL:
        want_bit = (uint32_t)LV_PLUGIN_HOOK_DISPOSAL;
        break;
    case (uint32_t)LV_PLUGIN_HOOK_CHECKER:
        want_bit = (uint32_t)LV_PLUGIN_HOOK_CHECKER;
        break;
    default:
        /* BUSINESS/META have no hook ops (their surface is get_target); any
         * other bit is equally out of scope for this selector. */
        return meta_diag_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MISSING_COVERAGE,
                              LVMPS_DETAIL_RETIRE_UNSUPPORTED);
    }

    if (pthread_mutex_lock(&state->lock) != 0) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_RETIRE_ARGS);
    }
    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        if (state->slots[i].used != 0u &&
            state->slots[i].rec.load_id == load_id) {
            index = i;
            found = true;
            break;
        }
    }
    if (!found) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }
    state_now = state->slots[index].rec.state;
    if (state_now == (uint32_t)LV_PLUGIN_UNLOADED) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }
    if (state_now != (uint32_t)LV_PLUGIN_ACTIVE) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }
    if ((state->slots[index].rec.hooks & want_bit) == 0u) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_NOT_READY,
                              LV_REASON_MISSING_COVERAGE,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }
    switch (hook_kind) {
    case (uint32_t)LV_PLUGIN_HOOK_AUTH:
        ops = state->slots[index].auth_ops;
        break;
    case (uint32_t)LV_PLUGIN_HOOK_DISPOSAL:
        ops = state->slots[index].disposal_ops;
        break;
    default:
        ops = state->slots[index].checker_ops;
        break;
    }
    if (ops == NULL) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_NOT_READY,
                              LV_REASON_MISSING_COVERAGE,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }
    if (state->slots[index].pins == 0xFFFFFFFFu) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_RETIRE_ARGS);
    }
    state->slots[index].pins += 1u;
    pthread_mutex_unlock(&state->lock);

    /* Re-validate the ops shape exactly as load_user did: the ops are borrowed
     * same-process memory and could have been mutated after activation. */
    switch (hook_kind) {
    case (uint32_t)LV_PLUGIN_HOOK_AUTH:
        err = meta_validate_auth_ops((const lv_auth_ops *)ops, diag);
        break;
    case (uint32_t)LV_PLUGIN_HOOK_DISPOSAL:
        err = meta_validate_disposal_ops((const lv_disposal_ops *)ops, diag);
        break;
    default:
        err = meta_validate_checker_ops((const lv_checker_ops *)ops, diag);
        break;
    }

    pthread_mutex_lock(&state->lock);
    if (state->slots[index].pins > 0u) {
        state->slots[index].pins -= 1u;
    }
    pthread_mutex_unlock(&state->lock);
    if (err != LV_OK) {
        return err;
    }
    *out_ops = ops;
    return LV_OK;
}

static lv_err meta_unload_checked(void *ctx, uint64_t load_id,
                                  const lv_retire_guard_ops *guard,
                                  lv_diag *diag)
{
    meta_state *state = (meta_state *)ctx;
    uint32_t i;
    uint32_t index = 0u;
    bool found = false;
    uint32_t state_now;
    lv_cell_id cell;
    lv_retire_target target;
    lv_retire_query query;
    lv_err qerr;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_RETIRE_ARGS);
    }
    /* A missing or unusable guard fails closed: without a working reference
     * query the loader cannot prove that no hold blocks retirement. */
    if (guard == NULL || guard->query == NULL) {
        return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_DETAIL_RETIRE_GUARD);
    }
    if (guard->api_version != LVMPS_RETIRE_API_VERSION ||
        guard->struct_size < (uint32_t)sizeof(lv_retire_guard_ops)) {
        return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_DETAIL_RETIRE_UNSUPPORTED);
    }

    if (pthread_mutex_lock(&state->lock) != 0) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_RETIRE_ARGS);
    }
    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        if (state->slots[i].used != 0u &&
            state->slots[i].rec.load_id == load_id) {
            index = i;
            found = true;
            break;
        }
    }
    if (!found) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }
    state_now = state->slots[index].rec.state;
    cell = state->slots[index].rec.cell;
    pthread_mutex_unlock(&state->lock);
    if (state_now == (uint32_t)LV_PLUGIN_UNLOADED) {
        return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }

    /* Query the reference guard outside the loader lock; guard->query is
     * foreign code and may call back into loader services. */
    memset(&target, 0, sizeof(target));
    target.struct_size = (uint32_t)sizeof(target);
    target.kind = (uint32_t)LV_RETIRE_TARGET_PLUGIN;
    target.load_id = load_id;
    target.cell = cell;
    memset(&query, 0, sizeof(query));
    query.struct_size = (uint32_t)sizeof(query);
    query.flags = 0u;
    qerr = guard->query(guard->ctx, &target, &query, diag);
    if (qerr != LV_OK) {
        lv_err norm = meta_err_normalize(qerr);
        if (diag != NULL && diag->status == LV_OK) {
            return meta_diag_fail(diag, norm, meta_reason_for_err(norm),
                                  LVMPS_DETAIL_RETIRE_GUARD);
        }
        return norm;
    }
    if (query.live_holds > 0u || query.live_refs > 0u) {
        return meta_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                              LVMPS_DETAIL_RETIRE_REFS);
    }

    /* No live reference: run the normal unload path so every state/retry
     * semantic (in-flight drain, fini failure -> UNLOAD_FAILED retry, stale
     * after UNLOADED) is preserved unchanged. */
    return meta_unload_user(state, load_id, diag);
}

static lv_err meta_resolve_symbol(void *ctx, uint64_t load_id,
                                  const char *symbol, void **out,
                                  lv_diag *diag)
{
    meta_state *state = (meta_state *)ctx;
    uint32_t i;
    uint32_t index = 0u;
    bool found = false;
    uint32_t state_now;
    void *dl_handle;
    void *sym;
    const char *derr;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL) {
        *out = NULL;
    }
    if (out == NULL || symbol == NULL || symbol[0] == '\0') {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_RETIRE_ARGS);
    }
    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_RETIRE_ARGS);
    }

    if (pthread_mutex_lock(&state->lock) != 0) {
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_RETIRE_ARGS);
    }
    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        if (state->slots[i].used != 0u &&
            state->slots[i].rec.load_id == load_id) {
            index = i;
            found = true;
            break;
        }
    }
    if (!found) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }
    state_now = state->slots[index].rec.state;
    if (state_now == (uint32_t)LV_PLUGIN_UNLOADED) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }
    if (state_now != (uint32_t)LV_PLUGIN_ACTIVE) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }
    dl_handle = state->slots[index].dl_handle;
    if (dl_handle == NULL) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_DETAIL_RETIRE_LOAD);
    }
    if (state->slots[index].pins == 0xFFFFFFFFu) {
        pthread_mutex_unlock(&state->lock);
        return meta_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_RETIRE_ARGS);
    }
    state->slots[index].pins += 1u;
    pthread_mutex_unlock(&state->lock);

    /* dlsym runs outside the loader lock (no foreign call under the lock). The
     * pin keeps the handle mapped and makes a concurrent unload fail closed
     * with LV_E_DRAINING instead of racing dlclose(). */
    (void)dlerror();
    sym = dlsym(dl_handle, symbol);
    derr = dlerror();

    pthread_mutex_lock(&state->lock);
    if (state->slots[index].pins > 0u) {
        state->slots[index].pins -= 1u;
    }
    pthread_mutex_unlock(&state->lock);
    if (derr != NULL || sym == NULL) {
        return meta_diag_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MISSING_COVERAGE,
                              LVMPS_DETAIL_RETIRE_UNSUPPORTED);
    }
    *out = sym;
    return LV_OK;
}

/* --------------------------------------------------------- service entry */

lv_err lvmps_meta_loader_service_init(const lv_kernel_plugin_env *env,
                                      void **out_state)
{
    meta_state *state = NULL;
    void *mem = NULL;
    lv_err err;

    if (out_state == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    if (env == NULL || env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION ||
        env->arena == NULL || env->cells == NULL) {
        return LV_E_INTERNAL;
    }
    /* Multiple meta loader instances may coexist in one host (e.g. a second
     * trusted initial-material set in the same process): each instance owns its
     * records, lock and policy state; there is no process-global singleton. */
    err = lvmps_arena_alloc(env->arena, sizeof(*state), 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    state = (meta_state *)mem;
    memset(state, 0, sizeof(*state));
    if (pthread_mutex_init(&state->lock, NULL) != 0) {
        return LV_E_INTERNAL;
    }
    state->arena = env->arena;
    state->cells = env->cells;
    state->faults = env->faults;
    state->next_load_id = 0u;
    state->ops.api_version = LVMPS_META_API_VERSION;
    state->ops.struct_size = (uint32_t)sizeof(state->ops);
    state->ops.ctx = state;
    state->ops.load_user = meta_load_user;
    state->ops.get_user = meta_get_user;
    state->ops.unload_user = meta_unload_user;
    state->ops.count_user = meta_count_user;
    state->ops.get_target = meta_get_target;
    state->ops.get_checker_ops = meta_get_checker_ops;
    state->ext_ops.api_version = LVMPS_RETIRE_API_VERSION;
    state->ext_ops.struct_size = (uint32_t)sizeof(state->ext_ops);
    state->ext_ops.ctx = state;
    state->ext_ops.get_hook_ops = meta_get_hook_ops;
    state->ext_ops.unload_checked = meta_unload_checked;
    state->ext_ops.resolve_symbol = meta_resolve_symbol;
    state->magic = META_STATE_MAGIC;
    *out_state = state;
    return LV_OK;
}

/* True when any user plugin still occupies resources: ACTIVE/LOADING/
 * UNLOADING/UNLOAD_FAILED, or a FAILED record awaiting cleanup (FINI_FAILED). */
static bool meta_state_busy(const meta_state *state, uint32_t *out_count)
{
    uint32_t i;
    uint32_t busy = 0u;

    for (i = 0u; i < META_MAX_RECORDS; ++i) {
        const meta_slot *slot = &state->slots[i];
        if (slot->used == 0u) {
            continue;
        }
        if (slot->inflight != 0u || slot->pins != 0u ||
            meta_occupies_id(slot->rec.state) ||
            (slot->rec.state == (uint32_t)LV_PLUGIN_FAILED &&
             (slot->rec.flags & LV_PLUGIN_RECORD_FINI_FAILED) != 0u)) {
            busy += 1u;
        }
    }
    if (out_count != NULL) {
        *out_count = busy;
    }
    return busy != 0u;
}

lv_err lvmps_meta_loader_service_fini(void *state_ptr)
{
    meta_state *state = (meta_state *)state_ptr;
    uint32_t busy = 0u;

    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (meta_state_busy(state, &busy)) {
        pthread_mutex_unlock(&state->lock);
        return LV_E_DRAINING;
    }
    state->magic = 0u;
    pthread_mutex_unlock(&state->lock);
    (void)pthread_mutex_destroy(&state->lock);
    return LV_OK;
}

const lv_meta_loader_ops *lvmps_meta_loader_service_ops(void *state_ptr)
{
    static const lv_meta_loader_ops null_ops = {
        LVMPS_META_API_VERSION,
        (uint32_t)sizeof(lv_meta_loader_ops),
        NULL,
        meta_load_user,
        meta_get_user,
        meta_unload_user,
        meta_count_user,
        meta_get_target,
        meta_get_checker_ops
    };
    meta_state *state = (meta_state *)state_ptr;

    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return &null_ops;
    }
    return &state->ops;
}

const lv_meta_loader_ext_ops *lvmps_meta_loader_service_ext_ops(void *state_ptr)
{
    static const lv_meta_loader_ext_ops null_ext_ops = {
        LVMPS_RETIRE_API_VERSION,
        (uint32_t)sizeof(lv_meta_loader_ext_ops),
        NULL,
        meta_get_hook_ops,
        meta_unload_checked,
        meta_resolve_symbol
    };
    meta_state *state = (meta_state *)state_ptr;

    if (state == NULL || state->magic != META_STATE_MAGIC) {
        return &null_ext_ops;
    }
    return &state->ext_ops;
}

/* M1.C constraint test utility (implementation-side tests; public ABI only).
 *
 * Builds a minimal real host (arena, handle table, CellCore, fault log, gate,
 * kernel plugin loader) and loads the REAL kplug_constraint.so wrapper through
 * the kernel plugin loader, resolving lvmps_constraint_ops_v1 with
 * lvmps_plugin_loader_resolve. No private implementation headers are used.
 */
#ifndef M1_CONSTRAINT_TEST_UTIL_H
#define M1_CONSTRAINT_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR "build/linux/v111/kplug"
#endif

#define M1CU_REALM UINT64_C(0x4D314355)
#define M1CU_DOMAIN UINT64_C(0x4D314355)
#define M1CU_ARENA_BYTES (4u * 1024u * 1024u)
#define M1CU_MAX_HOOKS 8u
#define M1CU_MAX_TICKETS 2048u
#define M1CU_PATH_MAX 512u
#define M1CU_PLUGIN_ID "kplug.constraint"
#define M1CU_PLUGIN_VERSION 1u
#define M1CU_OPS_SYMBOL "lvmps_constraint_ops_v1"

typedef struct m1cu_result {
    int passed;
    int failed;
} m1cu_result;

typedef struct m1cu_target_obs {
    int calls;
    int effects;
    uint32_t outcome;
    int override_outcome;
    lv_err ret;
} m1cu_target_obs;

typedef struct m1cu_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
    lv_plugin_load_record rec;
    const lv_constraint_ops *ops;
    lv_diag diag;
} m1cu_env;

static inline int m1cu_cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static inline void m1cu_check(m1cu_result *r, const char *name, int cond,
                              const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m1cu_check(m1cu_result *r, const char *name, int cond,
                              const char *fmt, ...) {
    va_list ap;
    if (cond) {
        r->passed++;
        printf("PASS %s\n", name);
        return;
    }
    r->failed++;
    printf("FAIL %s: ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static inline int m1cu_finish(const m1cu_result *r, const char *probe) {
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

static inline const char *m1cu_plugin_dir(void) {
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    if (d != NULL && d[0] != '\0') {
        return d;
    }
    return LVMPS_V111_KPLUG_DIR;
}

/* Copy the real wrapper .so to a unique temp path so a second loaded mapping
 * (independent wrapper statics and service instance) can be created in the
 * same process. Returns 0 on success; caller unlinks dst. */
static inline int m1cu_copy_plugin(const char *src_name, char *dst,
                                   size_t cap) {
    char src[M1CU_PATH_MAX];
    unsigned char buf[8192];
    FILE *in;
    FILE *out;
    size_t n;
    (void)snprintf(src, sizeof(src), "%s/%s", m1cu_plugin_dir(), src_name);
    (void)snprintf(dst, cap, "/var/tmp/m1-constraint-%ld-%s", (long)getpid(),
                   src_name);
    in = fopen(src, "rb");
    if (in == NULL) {
        return -1;
    }
    out = fopen(dst, "wb");
    if (out == NULL) {
        (void)fclose(in);
        return -1;
    }
    while ((n = fread(buf, 1u, sizeof(buf), in)) > 0u) {
        if (fwrite(buf, 1u, n, out) != n) {
            (void)fclose(in);
            (void)fclose(out);
            return -1;
        }
    }
    (void)fclose(in);
    if (fclose(out) != 0) {
        return -1;
    }
    return 0;
}

static inline lv_err m1cu_start_path(m1cu_env *e, const char *plugin_path,
                                     uint32_t required_hooks,
                                     uint32_t fault_capacity) {
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_plugin_loader_config lcfg;
    lv_plugin_load_spec spec;
    void *sym = NULL;
    const lv_constraint_ops *(*entry)(void) = NULL;
    lv_err err;

    memset(e, 0, sizeof(*e));
    lvmps_diag_clear(&e->diag);
    e->arena_mem = aligned_alloc(64u, M1CU_ARENA_BYTES);
    if (e->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_arena_create(e->arena_mem, M1CU_ARENA_BYTES, &e->arena);
    if (err != LV_OK) {
        return err;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M1CU_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 2048u;
    err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M1CU_REALM;
    ccfg.max_cells = 128u;
    ccfg.flags = 0u;
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = fault_capacity != 0u ? fault_capacity : 128u;
    fcfg.reserved = fcfg.capacity >= 8u ? 4u : 0u;
    err = lvmps_fault_log_create(e->arena, &fcfg, &e->faults);
    if (err != LV_OK) {
        return err;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = M1CU_DOMAIN;
    gcfg.max_hooks = M1CU_MAX_HOOKS;
    gcfg.max_tickets = M1CU_MAX_TICKETS;
    gcfg.required_hook_kinds = required_hooks;
    gcfg.flags = 0u;
    err = lvmps_gate_create(&gcfg, &e->gate);
    if (err != LV_OK) {
        return err;
    }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    e->mech.capability_mask = 0u;
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = e->arena;
    lcfg.cells = e->cells;
    lcfg.handles = e->handles;
    lcfg.gate = e->gate;
    lcfg.faults = e->faults;
    lcfg.judge = NULL;
    lcfg.mechanisms = &e->mech;
    lcfg.issuance_domain = M1CU_DOMAIN;
    lcfg.max_plugins = 8u;
    lcfg.flags = 0u;
    err = lvmps_plugin_loader_create(&lcfg, &e->loader);
    if (err != LV_OK) {
        return err;
    }
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = M1CU_PLUGIN_ID;
    spec.expected_id_hash =
        lvmps_fnv1a64(M1CU_PLUGIN_ID, strlen(M1CU_PLUGIN_ID));
    spec.expected_version = M1CU_PLUGIN_VERSION;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 4u;
    spec.cell_quota_units = 64u;
    memset(&e->rec, 0, sizeof(e->rec));
    err = lvmps_plugin_loader_load(e->loader, plugin_path, &spec, &e->rec,
                                   &e->diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_plugin_loader_resolve(e->loader, e->rec.load_id, M1CU_OPS_SYMBOL,
                                      &sym);
    if (err != LV_OK || sym == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    _Static_assert(sizeof(entry) == sizeof(sym),
                   "function pointer and void pointer sizes differ");
    memcpy(&entry, &sym, sizeof(entry));
    e->ops = entry();
    if (e->ops == NULL) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

static inline lv_err m1cu_start(m1cu_env *e, uint32_t required_hooks,
                                uint32_t fault_capacity) {
    char path[M1CU_PATH_MAX];
    (void)snprintf(path, sizeof(path), "%s/kplug_constraint.so",
                   m1cu_plugin_dir());
    return m1cu_start_path(e, path, required_hooks, fault_capacity);
}

static inline lv_err m1cu_unload(m1cu_env *e) {
    lv_diag d;
    lv_err err;
    if (e->rec.load_id == 0u) {
        return LV_OK;
    }
    lvmps_diag_clear(&d);
    err = lvmps_plugin_loader_unload(e->loader, e->rec.load_id, &d);
    if (err == LV_OK) {
        e->rec.load_id = 0u;
    }
    return err;
}

static inline lv_err m1cu_stop(m1cu_env *e) {
    lv_err err = m1cu_unload(e);
    free(e->arena_mem);
    e->arena_mem = NULL;
    return err;
}

static inline lv_err m1cu_make_task(m1cu_env *e, uint64_t quota_units,
                                    uint32_t max_inflight, lv_cell_id *out) {
    lv_cell_spec spec;
    lv_cell_id id;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = max_inflight;
    spec.quota_units = quota_units;
    err = lvmps_cell_core_add(e->cells, &spec, &id);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(e->cells, &id, (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &id,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &id,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    if (err == LV_OK && out != NULL) {
        *out = id;
    }
    return err;
}

static inline lv_err m1cu_issue(m1cu_env *e, lv_cell_id owner, uint32_t tag,
                                lv_handle *out) {
    lv_handle_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.owner = owner;
    spec.type = tag;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    return lvmps_handle_issue(e->handles, &spec, out);
}

static inline lv_allow_entry m1cu_allow(uint32_t effect_kind, uint32_t target_type,
                                        uint64_t max_units) {
    lv_allow_entry entry;
    memset(&entry, 0, sizeof(entry));
    entry.effect_kind = effect_kind;
    entry.target_type = target_type;
    entry.flags = (uint32_t)LV_ALLOW_ENTRY_ALLOW;
    entry.max_units = max_units;
    return entry;
}

static inline lv_allow_entry m1cu_deny(uint32_t effect_kind, uint32_t target_type,
                                       uint64_t max_units) {
    lv_allow_entry entry = m1cu_allow(effect_kind, target_type, max_units);
    entry.flags = (uint32_t)LV_ALLOW_ENTRY_DENY;
    return entry;
}

static inline lv_err m1cu_compile(m1cu_env *e, const lv_allow_entry *entries,
                                  uint32_t count, lv_allow_view_info *out) {
    lv_allow_view_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    spec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    spec.entry_count = count;
    spec.entry_size = (uint32_t)sizeof(lv_allow_entry);
    spec.entries = entries;
    memset(out, 0, sizeof(*out));
    lvmps_diag_clear(&e->diag);
    return e->ops->compile(e->ops->ctx, &spec, out, &e->diag);
}

static inline lv_err m1cu_install(m1cu_env *e, lv_cell_id task,
                                  const lv_allow_view_info *info,
                                  lv_allow_binding *out) {
    memset(out, 0, sizeof(*out));
    lvmps_diag_clear(&e->diag);
    return e->ops->install(e->ops->ctx, &task, info->view_id,
                           info->view_version, out, &e->diag);
}

static inline lv_err m1cu_request(m1cu_env *e, lv_cell_id actor, lv_handle target,
                                  uint32_t target_type, uint32_t effect_kind,
                                  uint32_t reserved_units, lv_gate_request *out) {
    lv_mono_time now;
    lv_err err;
    memset(out, 0, sizeof(*out));
    err = lvmps_gate_op_id(e->gate, &out->op);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_clock_mono(&now);
    if (err != LV_OK) {
        return err;
    }
    out->actor = actor;
    out->target = target;
    out->target_type = target_type;
    out->mode = (uint32_t)LV_MODE_RESTRICTED;
    out->effect_kind = effect_kind;
    out->reserved_units = reserved_units;
    out->deadline.ns = now.ns + UINT64_C(60000000000);
    out->deadline.boot_generation = now.boot_generation;
    return LV_OK;
}

static inline void m1cu_fill_versions(lv_gate_request *req, uint64_t view_epoch,
                                      uint64_t constraint_version) {
    req->versions.view_epoch = view_epoch;
    req->versions.service_gen = 1u;
    req->versions.binding_gen = 1u;
    req->versions.task_gen = 1u;
    req->versions.type_version = 1u;
    req->versions.auth_version = 1u;
    req->versions.constraint_version = constraint_version;
    req->versions.disposal_version = 0u;
}

static inline lv_err m1cu_set_versions(m1cu_env *e, lv_cell_id cell,
                                       uint64_t view_epoch,
                                       uint64_t constraint_version) {
    lv_gate_versions gv;
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = view_epoch;
    gv.service_gen = 1u;
    gv.binding_gen = 1u;
    gv.task_gen = 1u;
    gv.type_version = 1u;
    gv.auth_version = 1u;
    gv.constraint_version = constraint_version;
    gv.disposal_version = 0u;
    return lvmps_gate_set_versions(e->gate, &cell, &gv, &e->diag);
}

static inline uint32_t m1cu_fault_count(m1cu_env *e) {
    uint32_t n = 0u;
    if (lvmps_fault_count(e->faults, &n) != LV_OK) {
        return 0u;
    }
    return n;
}

static inline lv_err m1cu_target_cb(void *ctx, const lv_ticket *ticket,
                                    const lv_gate_request *request,
                                    lv_finish_report *report) {
    m1cu_target_obs *obs = (m1cu_target_obs *)ctx;
    (void)ticket;
    (void)request;
    if (obs == NULL || report == NULL) {
        return LV_E_INTERNAL;
    }
    obs->calls++;
    report->outcome = obs->override_outcome ? obs->outcome
                                            : (uint32_t)LV_FINISH_PERFORMED;
    report->target_status = obs->ret;
    if (obs->ret == LV_OK && report->outcome == (uint32_t)LV_FINISH_PERFORMED) {
        obs->effects++;
    }
    return obs->ret;
}

static inline lv_err m1cu_invoke(m1cu_env *e, const lv_gate_request *req,
                                 m1cu_target_obs *obs, lv_finish_report *report,
                                 lv_diag *diag) {
    memset(obs, 0, sizeof(*obs));
    memset(report, 0, sizeof(*report));
    lvmps_diag_clear(diag);
    return lvmps_gate_invoke(e->gate, req, m1cu_target_cb, obs, report, diag);
}

#endif /* M1_CONSTRAINT_TEST_UTIL_H */

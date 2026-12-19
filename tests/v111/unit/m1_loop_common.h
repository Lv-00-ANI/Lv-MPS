/* Shared helpers for m1_loop negative/adversarial implementation tests.
 * Public ABI plus the internal meta loader service entry (unit/dev tests only;
 * independent verification probes in tests/v111/independent/ never use this).
 * Not a test source: auto-discovery only compiles *.c.
 */
#ifndef M1_LOOP_COMMON_H
#define M1_LOOP_COMMON_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/plugin.h>

#include "kernel/protocol/meta_loader.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef LVMPS_V111_BUILD_DIR
#define LVMPS_V111_BUILD_DIR "."
#endif

#define ML_ARENA_BYTES (1u * 1024u * 1024u)
#define ML_TAG 0x3001u

typedef struct ml_host {
    void *mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_kernel_plugin_env env;
    void *meta;
    const lv_meta_loader_ops *ops;
} ml_host;

typedef struct ml_trace {
    char path[256];
} ml_trace;

static inline void ml_trace_init(ml_trace *t, const char *tag)
{
    (void)snprintf(t->path, sizeof(t->path), "/var/tmp/m1-loop-%s-%ld.txt",
                   tag, (long)getpid());
    (void)unlink(t->path);
    (void)setenv("LVMPS_DEMO_TRACE", t->path, 1);
}

static inline void ml_trace_done(ml_trace *t)
{
    (void)unlink(t->path);
}

static inline void ml_knobs_reset(ml_trace *t)
{
    (void)unsetenv("LVMPS_DEMO_INIT_FAIL");
    (void)unsetenv("LVMPS_DEMO_FINI_FAIL");
    (void)unsetenv("LVMPS_DEMO_CALL_OUTCOME");
    (void)unsetenv("LVMPS_DEMO_CALL_STATUS");
    (void)unsetenv("LVMPS_DEMO_CALL_SLEEP_MS");
    (void)setenv("LVMPS_DEMO_TRACE", t->path, 1);
}

static inline int ml_trace_count(const ml_trace *t, const char *word)
{
    FILE *f = fopen(t->path, "r");
    char line[256];
    int n = 0;

    if (f == NULL) {
        return 0;
    }
    while (fgets(line, (int)sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            line[len - 1u] = '\0';
            len -= 1u;
        }
        if (strcmp(line, word) == 0) {
            n += 1;
        }
    }
    (void)fclose(f);
    return n;
}

static inline void ml_example_path(const char *name, char *out, size_t cap)
{
    const char *dir = getenv("LVMPS_M1_LOOP_EXAMPLE_DIR");

    if (dir == NULL || dir[0] == '\0') {
        dir = LVMPS_V111_BUILD_DIR "/examples";
    }
    (void)snprintf(out, cap, "%s/%s", dir, name);
}

static inline int ml_host_init(ml_host *h)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_err e;

    memset(h, 0, sizeof(*h));
    h->mem = aligned_alloc(64u, ML_ARENA_BYTES);
    if (h->mem == NULL) {
        return -1;
    }
    if (lvmps_arena_create(h->mem, ML_ARENA_BYTES, &h->arena) != LV_OK) {
        return -1;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = 0x4C4F4F50ull;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 256u;
    if (lvmps_handle_table_create(h->arena, &hcfg, &h->handles) != LV_OK) {
        return -1;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = h->arena;
    ccfg.realm = 0x4C4F4F52ull;
    ccfg.max_cells = 48u;
    if (lvmps_cell_core_create(&ccfg, &h->cells) != LV_OK) {
        return -1;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 128u;
    fcfg.reserved = 16u;
    if (lvmps_fault_log_create(h->arena, &fcfg, &h->faults) != LV_OK) {
        return -1;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = h->arena;
    gcfg.handles = h->handles;
    gcfg.cells = h->cells;
    gcfg.faults = h->faults;
    gcfg.issuance_domain = 0x4C4F4F50ull;
    gcfg.max_hooks = 8u;
    gcfg.max_tickets = 128u;
    gcfg.required_hook_kinds = 0u;
    if (lvmps_gate_create(&gcfg, &h->gate) != LV_OK) {
        return -1;
    }
    memset(&h->env, 0, sizeof(h->env));
    h->env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    h->env.struct_size = (uint32_t)sizeof(h->env);
    h->env.arena = h->arena;
    h->env.handles = h->handles;
    h->env.cells = h->cells;
    h->env.gate = h->gate;
    h->env.faults = h->faults;
    h->env.plugin_id = "kplug.meta_loader";
    h->env.plugin_id_hash =
        lvmps_fnv1a64("kplug.meta_loader", strlen("kplug.meta_loader"));
    h->env.plugin_version = 1u;
    e = lvmps_meta_loader_service_init(&h->env, &h->meta);
    if (e != LV_OK) {
        return -1;
    }
    h->ops = lvmps_meta_loader_service_ops(h->meta);
    return h->ops != NULL ? 0 : -1;
}

static inline void ml_host_fini(ml_host *h, int fini_meta)
{
    if (fini_meta && h->meta != NULL) {
        (void)lvmps_meta_loader_service_fini(h->meta);
        h->meta = NULL;
    }
    if (h->mem != NULL) {
        free(h->mem);
        h->mem = NULL;
    }
}

static inline lv_err ml_make_task(ml_host *h, lv_cell_id *task)
{
    lv_cell_spec spec;
    lv_gate_versions gv;
    lv_diag diag;
    lv_err e;

    memset(&spec, 0, sizeof(spec));
    spec.parent = (lv_cell_id){0, 0, 0};
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 8u;
    spec.quota_units = 32u;
    memset(task, 0, sizeof(*task));
    e = lvmps_cell_core_add(h->cells, &spec, task);
    if (e != LV_OK) {
        return e;
    }
    e = lvmps_cell_core_transition(h->cells, task, (uint32_t)LV_CELL_LOADING);
    if (e == LV_OK) {
        e = lvmps_cell_core_transition(h->cells, task, (uint32_t)LV_CELL_READY);
    }
    if (e == LV_OK) {
        e = lvmps_cell_core_transition(h->cells, task, (uint32_t)LV_CELL_RUNNING);
    }
    if (e != LV_OK) {
        return e;
    }
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = 1u;
    gv.service_gen = 1u;
    gv.binding_gen = 1u;
    gv.task_gen = 1u;
    gv.type_version = 1u;
    gv.auth_version = 1u;
    gv.constraint_version = 1u;
    lvmps_diag_clear(&diag);
    return lvmps_gate_set_versions(h->gate, task, &gv, &diag);
}

static inline lv_err ml_load_ver(ml_host *h, const char *file,
                                 const char *exp_id, uint32_t exp_ver,
                                 lv_user_plugin_record *rec)
{
    lv_user_plugin_load spec;
    lv_diag diag;
    char path[512];

    ml_example_path(file, path, sizeof(path));
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = path;
    spec.expected_id = exp_id;
    spec.expected_id_hash =
        exp_id != NULL ? lvmps_fnv1a64(exp_id, strlen(exp_id)) : 0u;
    spec.expected_version = exp_ver;
    spec.max_inflight = 4u;
    spec.quota_units = 8u;
    if (rec != NULL) {
        memset(rec, 0, sizeof(*rec));
        rec->struct_size = (uint32_t)sizeof(*rec);
    }
    lvmps_diag_clear(&diag);
    return h->ops->load_user(h->ops->ctx, &spec, rec, &diag);
}

static inline lv_err ml_load(ml_host *h, const char *file, const char *exp_id,
                             lv_user_plugin_record *rec)
{
    return ml_load_ver(h, file, exp_id, 1u, rec);
}

static inline lv_err ml_invoke(ml_host *h, uint64_t load_id, lv_cell_id task,
                               lv_finish_report *rep)
{
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_handle target;
    lv_handle_spec hspec;
    lv_gate_request req;
    lv_mono_time now;
    lv_diag diag;
    lv_err e;

    memset(rep, 0, sizeof(*rep));
    lvmps_diag_clear(&diag);
    e = h->ops->get_target(h->ops->ctx, load_id, &fn, &ctx, &diag);
    if (e != LV_OK) {
        return e;
    }
    memset(&hspec, 0, sizeof(hspec));
    hspec.owner = task;
    hspec.type = ML_TAG;
    hspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    e = lvmps_handle_issue(h->handles, &hspec, &target);
    if (e != LV_OK) {
        return e;
    }
    memset(&req, 0, sizeof(req));
    e = lvmps_gate_op_id(h->gate, &req.op);
    if (e != LV_OK) {
        return e;
    }
    e = lvmps_clock_mono(&now);
    if (e != LV_OK) {
        return e;
    }
    req.actor = task;
    req.target = target;
    req.target_type = ML_TAG;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    req.effect_kind = (uint32_t)LV_EFFECT_NONE;
    req.deadline.ns = now.ns + 60000000000ull;
    req.deadline.boot_generation = now.boot_generation;
    req.versions.view_epoch = 1u;
    req.versions.service_gen = 1u;
    req.versions.binding_gen = 1u;
    req.versions.task_gen = 1u;
    req.versions.type_version = 1u;
    req.versions.auth_version = 1u;
    req.versions.constraint_version = 1u;
    return lvmps_gate_invoke(h->gate, &req, fn, ctx, rep, &diag);
}

static inline uint32_t ml_fault_count(ml_host *h)
{
    uint32_t n = 0u;

    (void)lvmps_fault_count(h->faults, &n);
    return n;
}

static inline void ml_fault_last(ml_host *h, lv_fault_record *out)
{
    uint32_t n = 0u;

    memset(out, 0, sizeof(*out));
    (void)lvmps_fault_count(h->faults, &n);
    if (n > 0u) {
        (void)lvmps_fault_get(h->faults, n - 1u, out);
    }
}

#endif /* M1_LOOP_COMMON_H */

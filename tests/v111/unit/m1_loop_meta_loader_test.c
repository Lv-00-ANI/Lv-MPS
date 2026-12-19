/* M1.D meta loader / C direct user plugin unit tests (real shared objects).
 *
 * Exercises the minimal meta loader through its public kernel/meta.h ops (the
 * same ops returned by kplug_meta_loader.so's lvmps_meta_loader_ops_v1) with
 * real host objects (arena, handle table, CellCore, fault log, gate) and the
 * real example user plugins built under $(BUILD)/v111/examples/. The initial
 * material group itself is covered by m1_loop_task_closure_test and the
 * independent M1 probes; this test focuses on loader ABI validation, record
 * lifecycle, governed target adaptation, explit outcome mapping, bypass
 * detection, failure cleanup and in-flight/children unload refusal.
 */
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
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef LVMPS_V111_BUILD_DIR
#define LVMPS_V111_BUILD_DIR "."
#endif

#define T_ARENA_BYTES (1u * 1024u * 1024u)
#define T_ISSUANCE_DOMAIN 0x4C4F4F50ull
#define T_REALM 0x4C4F4F52ull
#define T_TAG 0x3001u
#define T_MAX_ID 96

static int g_checks = 0;
static int g_fail = 0;
static char g_trace[256];

#define CHECK(cond, ...) \
    do { \
        g_checks += 1; \
        if (!(cond)) { \
            g_fail += 1; \
            (void)fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            (void)fprintf(stderr, __VA_ARGS__); \
            (void)fprintf(stderr, "\n"); \
        } \
    } while (0)

typedef struct thost {
    void *mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_kernel_plugin_env env;
    void *meta;
    const lv_meta_loader_ops *ops;
} thost;

static void knobs_reset(void)
{
    (void)unsetenv("LVMPS_DEMO_INIT_FAIL");
    (void)unsetenv("LVMPS_DEMO_FINI_FAIL");
    (void)unsetenv("LVMPS_DEMO_CALL_OUTCOME");
    (void)unsetenv("LVMPS_DEMO_CALL_STATUS");
    (void)unsetenv("LVMPS_DEMO_CALL_SLEEP_MS");
    (void)setenv("LVMPS_DEMO_TRACE", g_trace, 1);
}

static void trace_reset(void)
{
    (void)unlink(g_trace);
}

static int trace_count(const char *word)
{
    FILE *f = fopen(g_trace, "r");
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

static void ex_path(const char *name, char *out, size_t cap)
{
    const char *dir = getenv("LVMPS_M1_LOOP_EXAMPLE_DIR");

    if (dir == NULL || dir[0] == '\0') {
        dir = LVMPS_V111_BUILD_DIR "/examples";
    }
    (void)snprintf(out, cap, "%s/%s", dir, name);
}

static int host_init(thost *h, int with_meta)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_err e;

    memset(h, 0, sizeof(*h));
    h->mem = aligned_alloc(64u, T_ARENA_BYTES);
    if (h->mem == NULL) {
        return -1;
    }
    e = lvmps_arena_create(h->mem, T_ARENA_BYTES, &h->arena);
    if (e != LV_OK) {
        return -1;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = T_ISSUANCE_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 128u;
    e = lvmps_handle_table_create(h->arena, &hcfg, &h->handles);
    if (e != LV_OK) {
        return -1;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = h->arena;
    ccfg.realm = T_REALM;
    ccfg.max_cells = 32u;
    e = lvmps_cell_core_create(&ccfg, &h->cells);
    if (e != LV_OK) {
        return -1;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 64u;
    fcfg.reserved = 8u;
    e = lvmps_fault_log_create(h->arena, &fcfg, &h->faults);
    if (e != LV_OK) {
        return -1;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = h->arena;
    gcfg.handles = h->handles;
    gcfg.cells = h->cells;
    gcfg.faults = h->faults;
    gcfg.issuance_domain = T_ISSUANCE_DOMAIN;
    gcfg.max_hooks = 8u;
    gcfg.max_tickets = 64u;
    gcfg.required_hook_kinds = 0u;
    gcfg.flags = 0u;
    e = lvmps_gate_create(&gcfg, &h->gate);
    if (e != LV_OK) {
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
    if (with_meta) {
        e = lvmps_meta_loader_service_init(&h->env, &h->meta);
        if (e != LV_OK) {
            return -1;
        }
        h->ops = lvmps_meta_loader_service_ops(h->meta);
        if (h->ops == NULL || h->ops->ctx != h->meta) {
            return -1;
        }
    }
    return 0;
}

static void host_fini(thost *h, int fini_meta)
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

static lv_err make_task(thost *h, lv_cell_id parent, uint64_t quota,
                        uint32_t max_inflight, lv_cell_id *out)
{
    lv_cell_spec spec;
    lv_err e;

    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = max_inflight;
    spec.quota_units = quota;
    memset(out, 0, sizeof(*out));
    e = lvmps_cell_core_add(h->cells, &spec, out);
    if (e != LV_OK) {
        return e;
    }
    e = lvmps_cell_core_transition(h->cells, out, (uint32_t)LV_CELL_LOADING);
    if (e == LV_OK) {
        e = lvmps_cell_core_transition(h->cells, out, (uint32_t)LV_CELL_READY);
    }
    if (e == LV_OK) {
        e = lvmps_cell_core_transition(h->cells, out, (uint32_t)LV_CELL_RUNNING);
    }
    return e;
}

static lv_err issue_target(thost *h, lv_cell_id owner, uint32_t tag,
                           uint32_t mode, lv_handle *out)
{
    lv_handle_spec spec;

    memset(&spec, 0, sizeof(spec));
    spec.owner = owner;
    spec.type = tag;
    spec.mode = mode;
    return lvmps_handle_issue(h->handles, &spec, out);
}

static lv_err make_request(thost *h, lv_cell_id actor, lv_handle target,
                           uint32_t tag, uint32_t units, lv_gate_request *out)
{
    lv_mono_time now;
    lv_err e;

    memset(out, 0, sizeof(*out));
    e = lvmps_gate_op_id(h->gate, &out->op);
    if (e != LV_OK) {
        return e;
    }
    e = lvmps_clock_mono(&now);
    if (e != LV_OK) {
        return e;
    }
    out->actor = actor;
    out->target = target;
    out->target_type = tag;
    out->mode = (uint32_t)LV_MODE_RESTRICTED;
    out->effect_kind = (uint32_t)LV_EFFECT_NONE;
    out->reserved_units = units;
    out->deadline.ns = now.ns + 60000000000ull;
    out->deadline.boot_generation = now.boot_generation;
    return LV_OK;
}

static void fill_versions(lv_gate_request *req)
{
    req->versions.view_epoch = 1u;
    req->versions.service_gen = 1u;
    req->versions.binding_gen = 1u;
    req->versions.task_gen = 1u;
    req->versions.type_version = 1u;
    req->versions.auth_version = 1u;
    req->versions.constraint_version = 1u;
    req->versions.disposal_version = 0u;
}

static lv_err load_named(thost *h, const char *name, const char *exp_id,
                         uint32_t exp_ver, lv_cell_id parent,
                         lv_user_plugin_record *rec, lv_diag *diag)
{
    lv_user_plugin_load spec;
    char path[512];

    ex_path(name, path, sizeof(path));
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = path;
    spec.expected_id = exp_id;
    spec.expected_id_hash =
        exp_id != NULL ? lvmps_fnv1a64(exp_id, strlen(exp_id)) : 0u;
    spec.expected_version = exp_ver;
    spec.parent = parent;
    spec.max_inflight = 4u;
    spec.quota_units = 8u;
    if (rec != NULL) {
        memset(rec, 0, sizeof(*rec));
        rec->struct_size = (uint32_t)sizeof(*rec);
    }
    return h->ops->load_user(h->ops->ctx, &spec, rec, diag);
}

static lv_err invoke_loaded(thost *h, uint64_t load_id, lv_cell_id task,
                            uint32_t tag, lv_finish_report *rep,
                            lv_diag *diag)
{
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_handle target;
    lv_gate_request req;
    lv_err e;

    memset(rep, 0, sizeof(*rep));
    e = h->ops->get_target(h->ops->ctx, load_id, &fn, &ctx, diag);
    if (e != LV_OK) {
        return e;
    }
    e = issue_target(h, task, tag, (uint32_t)LV_MODE_RESTRICTED, &target);
    if (e != LV_OK) {
        return e;
    }
    e = make_request(h, task, target, tag, 0u, &req);
    if (e != LV_OK) {
        return e;
    }
    fill_versions(&req);
    return lvmps_gate_invoke(h->gate, &req, fn, ctx, rep, diag);
}

static uint32_t fault_count(thost *h)
{
    uint32_t n = 0u;

    (void)lvmps_fault_count(h->faults, &n);
    return n;
}

static void fault_last(thost *h, lv_fault_record *out)
{
    uint32_t n = 0u;
    uint32_t i;

    memset(out, 0, sizeof(*out));
    (void)lvmps_fault_count(h->faults, &n);
    for (i = n; i > 0u; --i) {
        if (lvmps_fault_get(h->faults, i - 1u, out) == LV_OK) {
            return;
        }
    }
}

static int valid_task(thost *h, lv_cell_id *task)
{
    lv_gate_versions gv;
    lv_diag diag;

    if (make_task(h, (lv_cell_id){0, 0, 0}, 32u, 8u, task) != LV_OK) {
        return 0;
    }
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = 1u;
    gv.service_gen = 1u;
    gv.binding_gen = 1u;
    gv.task_gen = 1u;
    gv.type_version = 1u;
    gv.auth_version = 1u;
    gv.constraint_version = 1u;
    gv.disposal_version = 0u;
    lvmps_diag_clear(&diag);
    return lvmps_gate_set_versions(h->gate, task, &gv, &diag) == LV_OK;
}

static void test_init_ops(void)
{
    thost h;
    void *second = NULL;
    lv_err e;

    CHECK(host_init(&h, 1) == 0, "host init");
    CHECK(h.ops != NULL && h.ops->ctx == h.meta, "ops bound to state");
    CHECK(h.ops->api_version == LVMPS_META_API_VERSION &&
          h.ops->struct_size == (uint32_t)sizeof(lv_meta_loader_ops),
          "ops version/size");
    CHECK(h.ops->load_user != NULL && h.ops->get_user != NULL &&
          h.ops->unload_user != NULL && h.ops->count_user != NULL &&
          h.ops->get_target != NULL && h.ops->get_checker_ops != NULL,
          "ops entries present");
    /* Multi-instance host: a second loader state (e.g. a second trusted
     * initial-material set in the same process) is independent, not rejected. */
    e = lvmps_meta_loader_service_init(&h.env, &second);
    CHECK(e == LV_OK && second != NULL && second != h.meta,
          "second loader instance independent: %s", lvmps_err_name(e));
    if (e == LV_OK) {
        const lv_meta_loader_ops *second_ops =
            lvmps_meta_loader_service_ops(second);
        uint32_t n2 = 99u;
        CHECK(second_ops != NULL && second_ops != h.ops &&
              second_ops->ctx == second &&
              second_ops->count_user(second_ops->ctx, &n2, NULL) == LV_OK &&
              n2 == 0u,
              "second instance has its own empty record table: n=%u", n2);
        CHECK(lvmps_meta_loader_service_fini(second) == LV_OK,
              "second instance fini");
    }
    e = lvmps_meta_loader_service_init(NULL, &second);
    CHECK(e == LV_E_INTERNAL, "init NULL env: %s", lvmps_err_name(e));
    e = lvmps_meta_loader_service_init(&h.env, NULL);
    CHECK(e == LV_E_INTERNAL, "init NULL out: %s", lvmps_err_name(e));
    host_fini(&h, 1);
    CHECK(lvmps_meta_loader_service_ops(NULL) != NULL, "null-state ops exists");
    {
        lv_user_plugin_record rec;
        lv_diag diag;
        lv_err e2;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        e2 = lvmps_meta_loader_service_ops(NULL)->load_user(NULL, NULL, &rec,
                                                             &diag);
        CHECK(e2 == LV_E_INTERNAL, "null-state ops fail closed: %s",
              lvmps_err_name(e2));
    }
}

static void test_load_call_unload(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_user_plugin_record got;
    lv_diag diag;
    lv_cell_id task;
    lv_finish_report rep;
    lv_cell_info info;
    uint32_t n = 0u;
    lv_err e;
    lv_gate_stats st;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));

    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &rec, &diag);
    CHECK(e == LV_OK, "load demo: %s (%s)", lvmps_err_name(e),
          diag.detail != NULL ? diag.detail : "");
    if (e != LV_OK) {
        host_fini(&h, 1);
        return;
    }
    CHECK(rec.state == LV_PLUGIN_ACTIVE &&
          rec.hooks == (uint32_t)LV_PLUGIN_HOOK_BUSINESS &&
          rec.load_id != 0u && rec.plugin_version == 1u &&
          rec.plugin_id != NULL &&
          strcmp(rec.plugin_id, "example.user.demo") == 0 &&
          rec.plugin_id_hash ==
              lvmps_fnv1a64("example.user.demo", strlen("example.user.demo")) &&
          rec.last_error == LV_OK && rec.reason == (uint32_t)LV_REASON_NONE,
          "active record fields");
    CHECK(lvmps_cell_id_valid(rec.cell), "plugin cell id valid");
    e = lvmps_cell_core_get(h.cells, &rec.cell, &info);
    CHECK(e == LV_OK && info.state == (uint32_t)LV_CELL_RUNNING &&
          info.mode == (uint32_t)LV_MODE_RESTRICTED &&
          info.parent.realm == 0u && info.max_inflight == 4u &&
          info.quota_units == 8u,
          "plugin cell is a running restricted root: state=%u mode=%u",
          info.state, info.mode);
    CHECK(trace_count("init") == 1, "init traced once: %d", trace_count("init"));

    e = h.ops->count_user(h.ops->ctx, &n, &diag);
    CHECK(e == LV_OK && n == 1u, "count_user=1: e=%s n=%u",
          lvmps_err_name(e), n);
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    e = h.ops->get_user(h.ops->ctx, rec.load_id, &got, &diag);
    CHECK(e == LV_OK && got.state == LV_PLUGIN_ACTIVE &&
          got.load_id == rec.load_id &&
          got.plugin_id != NULL &&
          strcmp(got.plugin_id, "example.user.demo") == 0 &&
          got.cell.instance == rec.cell.instance,
          "get_user returns active record: %s", lvmps_err_name(e));

    CHECK(valid_task(&h, &task), "task created");
    memset(&rep, 0, sizeof(rep));
    e = invoke_loaded(&h, rec.load_id, task, T_TAG, &rep, &diag);
    CHECK(e == LV_OK && rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
          rep.target_status == LV_OK && trace_count("call") == 1,
          "governed call once: e=%s outcome=%u status=%s calls=%d",
          lvmps_err_name(e), rep.outcome, lvmps_err_name(rep.target_status),
          trace_count("call"));
    memset(&st, 0, sizeof(st));
    (void)lvmps_gate_stats(h.gate, &st);
    CHECK(st.in_flight == 0u && st.reserved_units == 0u,
          "settled reservation: in_flight=%llu reserved=%llu",
          (unsigned long long)st.in_flight,
          (unsigned long long)st.reserved_units);
    e = invoke_loaded(&h, rec.load_id, task, T_TAG, &rep, &diag);
    CHECK(e == LV_OK && rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
          trace_count("call") == 2,
          "second governed call: e=%s calls=%d", lvmps_err_name(e),
          trace_count("call"));

    /* Unload: fini runs, cell is destroyed, old load_id is stale. */
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_OK && trace_count("fini") == 1,
          "unload ok + fini once: e=%s fini=%d", lvmps_err_name(e),
          trace_count("fini"));
    CHECK(lvmps_cell_core_get(h.cells, &rec.cell, &info) == LV_OK &&
          info.state == (uint32_t)LV_CELL_DESTROYED,
          "plugin cell destroyed: state=%u", info.state);
    {
        lv_gate_target_fn fn = NULL;
        void *ctx = NULL;
        lv_err e2 = h.ops->get_target(h.ops->ctx, rec.load_id, &fn, &ctx,
                                      &diag);
        CHECK(e2 == LV_E_STALE_HANDLE && fn == NULL && ctx == NULL,
              "get_target after unload stale: %s", lvmps_err_name(e2));
    }
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_E_STALE_HANDLE, "double unload stale: %s",
          lvmps_err_name(e));
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    e = h.ops->get_user(h.ops->ctx, rec.load_id, &got, &diag);
    CHECK(e == LV_OK && got.state == LV_PLUGIN_UNLOADED,
          "unloaded record readable: e=%s state=%u", lvmps_err_name(e),
          got.state);

    /* Same id can be loaded again after unload (no id reservation). */
    {
        lv_user_plugin_record rec2;
        lv_err e2 = load_named(&h, "user_plugin_demo.so", "example.user.demo",
                               1u, (lv_cell_id){0, 0, 0}, &rec2, &diag);
        CHECK(e2 == LV_OK && rec2.load_id != rec.load_id,
              "reload after unload: e=%s", lvmps_err_name(e2));
        if (e2 == LV_OK) {
            CHECK(h.ops->unload_user(h.ops->ctx, rec2.load_id, &diag) ==
                      LV_OK,
                  "second unload");
        }
    }
    CHECK(trace_count("init") == 2, "init traced twice: %d", trace_count("init"));
    host_fini(&h, 1);
    (void)unlink(g_trace);
}

static void test_outcomes(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_diag diag;
    lv_cell_id task;
    lv_finish_report rep;
    struct {
        const char *env;
        lv_err expect_err;
        uint32_t expect_outcome;
        lv_err expect_status;
        int expect_fault;
    } cases[6] = {
        {"not_performed", LV_OK, (uint32_t)LV_FINISH_NOT_PERFORMED, LV_OK, 0},
        {"partial", LV_OK, (uint32_t)LV_FINISH_PARTIAL, LV_OK, 0},
        {"unknown", LV_OK, (uint32_t)LV_FINISH_UNKNOWN, LV_OK, 1},
        {"none", LV_OK, (uint32_t)LV_FINISH_UNKNOWN, LV_OK, 1},
        {"invalid", LV_OK, (uint32_t)LV_FINISH_UNKNOWN, LV_OK, 1},
        {"error", LV_E_INTERNAL, (uint32_t)LV_FINISH_UNKNOWN, LV_E_INTERNAL, 1}
    };
    uint32_t i;
    lv_err e;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &rec, &diag);
    CHECK(e == LV_OK, "load demo: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        host_fini(&h, 1);
        return;
    }
    CHECK(valid_task(&h, &task), "task created");
    for (i = 0u; i < 6u; ++i) {
        int calls_before = trace_count("call");
        uint32_t f_before = fault_count(&h);
        lv_fault_record fr;
        memset(&fr, 0, sizeof(fr));
        if (strcmp(cases[i].env, "error") == 0) {
            (void)setenv("LVMPS_DEMO_CALL_STATUS", "error", 1);
            (void)unsetenv("LVMPS_DEMO_CALL_OUTCOME");
        } else {
            (void)unsetenv("LVMPS_DEMO_CALL_STATUS");
            (void)setenv("LVMPS_DEMO_CALL_OUTCOME", cases[i].env, 1);
        }
        e = invoke_loaded(&h, rec.load_id, task, T_TAG, &rep, &diag);
        if (cases[i].expect_fault) {
            fault_last(&h, &fr);
        }
        CHECK(e == cases[i].expect_err &&
              rep.outcome == cases[i].expect_outcome &&
              rep.target_status == cases[i].expect_status &&
              trace_count("call") == calls_before + 1 &&
              (cases[i].expect_fault == 0 ||
               (fault_count(&h) == f_before + 1u &&
                fr.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN)),
              "outcome %s: e=%s(want %s) outcome=%u(want %u) status=%s "
              "faults=%u->%u phase=%u",
              cases[i].env, lvmps_err_name(e),
              lvmps_err_name(cases[i].expect_err), rep.outcome,
              cases[i].expect_outcome, lvmps_err_name(rep.target_status),
              f_before, fault_count(&h), fr.phase);
    }
    knobs_reset();
    (void)h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    host_fini(&h, 1);
    (void)unlink(g_trace);
}

static void test_bypass(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_diag diag;
    lv_cell_id task;
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_handle target;
    lv_gate_request req;
    lv_finish_report rep;
    lv_ticket fake;
    lv_fault_record fr;
    uint32_t f_before;
    int calls_before;
    lv_err e;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &rec, &diag);
    CHECK(e == LV_OK, "load demo: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        host_fini(&h, 1);
        return;
    }
    CHECK(valid_task(&h, &task), "task created");
    e = h.ops->get_target(h.ops->ctx, rec.load_id, &fn, &ctx, &diag);
    CHECK(e == LV_OK && fn != NULL && ctx != NULL, "get_target");
    CHECK(issue_target(&h, task, T_TAG, (uint32_t)LV_MODE_RESTRICTED,
                       &target) == LV_OK,
          "issue target");
    CHECK(make_request(&h, task, target, T_TAG, 0u, &req) == LV_OK,
          "request");
    fill_versions(&req);

    calls_before = trace_count("call");
    f_before = fault_count(&h);
    memset(&rep, 0, sizeof(rep));
    e = fn(ctx, NULL, &req, &rep);
    fault_last(&h, &fr);
    CHECK(e == LV_E_OUT_OF_SCOPE &&
          rep.outcome == (uint32_t)LV_FINISH_UNKNOWN &&
          rep.target_status == LV_E_OUT_OF_SCOPE &&
          trace_count("call") == calls_before &&
          fault_count(&h) == f_before + 1u &&
          fr.phase == (uint32_t)LV_FAULT_PHASE_BYPASS &&
          fr.subject.instance == task.instance &&
          fr.actual_disposition == (uint32_t)LV_FAULT_DISPOSITION_TERMINATE,
          "NULL-ticket bypass fails closed: e=%s outcome=%u calls=%d faults=%u->%u phase=%u",
          lvmps_err_name(e), rep.outcome, trace_count("call"), f_before,
          fault_count(&h), fr.phase);

    memset(&fake, 0, sizeof(fake));
    f_before = fault_count(&h);
    memset(&rep, 0, sizeof(rep));
    e = fn(ctx, &fake, &req, &rep);
    fault_last(&h, &fr);
    CHECK(e == LV_E_OUT_OF_SCOPE &&
          rep.outcome == (uint32_t)LV_FINISH_UNKNOWN &&
          trace_count("call") == calls_before &&
          fault_count(&h) == f_before + 1u &&
          fr.phase == (uint32_t)LV_FAULT_PHASE_BYPASS,
          "zero-ticket bypass fails closed: e=%s calls=%d phase=%u",
          lvmps_err_name(e), trace_count("call"), fr.phase);

    memset(&rep, 0, sizeof(rep));
    e = fn(NULL, NULL, &req, &rep);
    CHECK(e == LV_E_INTERNAL && rep.outcome == (uint32_t)LV_FINISH_UNKNOWN &&
          trace_count("call") == calls_before,
          "NULL callback ctx fails closed: %s", lvmps_err_name(e));
    memset(&rep, 0, sizeof(rep));
    e = fn(ctx, NULL, &req, NULL);
    CHECK(e == LV_E_INTERNAL, "NULL report fails closed: %s",
          lvmps_err_name(e));

    /* Governed call still works after the rejected bypass attempts. */
    e = invoke_loaded(&h, rec.load_id, task, T_TAG, &rep, &diag);
    CHECK(e == LV_OK && rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
          trace_count("call") == calls_before + 1,
          "governed call after bypass: e=%s calls=%d", lvmps_err_name(e),
          trace_count("call"));
    (void)h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    host_fini(&h, 1);
    (void)unlink(g_trace);
}

static void test_init_fini_failures(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_user_plugin_record got;
    lv_diag diag;
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_err e;
    int inits_before;
    int finis_before;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));

    /* init failure: fini called with the instance state, FAILED record, no target. */
    inits_before = trace_count("init");
    finis_before = trace_count("fini");
    (void)setenv("LVMPS_DEMO_INIT_FAIL", "1", 1);
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &rec, &diag);
    (void)unsetenv("LVMPS_DEMO_INIT_FAIL");
    CHECK(e == LV_E_INTERNAL && rec.state == LV_PLUGIN_FAILED &&
          rec.flags == 0u && rec.load_id != 0u &&
          trace_count("init") == inits_before + 1 &&
          trace_count("fini") == finis_before + 1 &&
          trace_count("init-fail") >= 1,
          "init failure: e=%s state=%u flags=%u init=%d->%d fini=%d->%d",
          lvmps_err_name(e), rec.state, rec.flags, inits_before,
          trace_count("init"), finis_before, trace_count("fini"));
    e = h.ops->get_target(h.ops->ctx, rec.load_id, &fn, &ctx, &diag);
    CHECK(e != LV_OK, "failed record has no target: %s", lvmps_err_name(e));
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_E_NOT_READY,
          "failed record without pending cleanup not unloadable: %s",
          lvmps_err_name(e));

    /* fini failure: unload reported as failure, retry succeeds. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &rec, &diag);
    CHECK(e == LV_OK, "load for fini-fail: %s", lvmps_err_name(e));
    finis_before = trace_count("fini");
    (void)setenv("LVMPS_DEMO_FINI_FAIL", "1", 1);
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_E_INTERNAL && trace_count("fini") == finis_before + 1,
          "fini failure reports error: e=%s fini=%d->%d", lvmps_err_name(e),
          finis_before, trace_count("fini"));
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    e = h.ops->get_user(h.ops->ctx, rec.load_id, &got, &diag);
    CHECK(e == LV_OK && got.state == LV_PLUGIN_UNLOAD_FAILED &&
          (got.flags & LV_PLUGIN_RECORD_FINI_FAILED) != 0u,
          "UNLOAD_FAILED record kept: e=%s state=%u flags=0x%x",
          lvmps_err_name(e), got.state, got.flags);
    (void)unsetenv("LVMPS_DEMO_FINI_FAIL");
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_OK && trace_count("fini") == finis_before + 2,
          "fini retry succeeds: e=%s fini=%d", lvmps_err_name(e),
          trace_count("fini"));
    e = h.ops->get_target(h.ops->ctx, rec.load_id, &fn, &ctx, &diag);
    CHECK(e == LV_E_STALE_HANDLE, "stale after retry: %s", lvmps_err_name(e));
    host_fini(&h, 1);
    (void)unlink(g_trace);
}

static void test_abi_rejections(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_diag diag;
    lv_err e;
    int inits_before;
    struct {
        const char *file;
        const char *exp_id;
        uint32_t exp_ver;
    } bad[5] = {
        {"user_plugin_badabi.so", "example.user.badabi", 1u},
        {"user_plugin_nocall.so", "example.user.nocall", 1u},
        {"user_plugin_hookmismatch.so", "example.user.hookmismatch", 1u},
        {"user_plugin_extra_checker.so", "example.user.extrachecker", 1u},
        {"user_plugin_kernel_claim.so", "kplug.privileged", 1u}
    };
    uint32_t i;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));
    inits_before = trace_count("init");
    for (i = 0u; i < 5u; ++i) {
        e = load_named(&h, bad[i].file, bad[i].exp_id, bad[i].exp_ver,
                       (lv_cell_id){0, 0, 0}, &rec, &diag);
        CHECK(e == LV_E_TYPE_MISMATCH && rec.state == LV_PLUGIN_FAILED &&
              rec.load_id != 0u && trace_count("init") == inits_before,
              "reject %s: e=%s state=%u init=%d->%d", bad[i].file,
              lvmps_err_name(e), rec.state, inits_before, trace_count("init"));
    }
    /* expected id / version mismatches are rejected before init. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.other", 1u,
                   (lv_cell_id){0, 0, 0}, &rec, &diag);
    CHECK(e == LV_E_TYPE_MISMATCH && trace_count("init") == inits_before,
          "wrong expected id: %s", lvmps_err_name(e));
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 2u,
                   (lv_cell_id){0, 0, 0}, &rec, &diag);
    CHECK(e == LV_E_TYPE_MISMATCH && trace_count("init") == inits_before,
          "wrong expected version: %s", lvmps_err_name(e));
    /* missing artifact path -> not ready, no init. */
    {
        lv_user_plugin_load spec;
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.path = "/nonexistent/m1-loop-no-such-plugin.so";
        spec.expected_id = "example.user.demo";
        spec.expected_id_hash =
            lvmps_fnv1a64("example.user.demo", strlen("example.user.demo"));
        spec.expected_version = 1u;
        spec.max_inflight = 1u;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        e = h.ops->load_user(h.ops->ctx, &spec, &rec, &diag);
        CHECK(e == LV_E_NOT_READY && rec.state == LV_PLUGIN_FAILED &&
              trace_count("init") == inits_before,
              "missing path: e=%s state=%u", lvmps_err_name(e), rec.state);
    }
    host_fini(&h, 1);
    (void)unlink(g_trace);
}

static void test_args_and_unknowns(void)
{
    thost h;
    lv_user_plugin_load spec;
    lv_user_plugin_record rec;
    lv_user_plugin_record got;
    lv_diag diag;
    lv_cell_id task;
    lv_err e;
    char path[512];

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));
    CHECK(valid_task(&h, &task), "task created");
    ex_path("user_plugin_demo.so", path, sizeof(path));

    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = path;
    spec.expected_version = 1u;
    spec.max_inflight = 1u;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);

    e = h.ops->load_user(h.ops->ctx, NULL, &rec, &diag);
    CHECK(e == LV_E_INTERNAL, "NULL spec: %s", lvmps_err_name(e));
    {
        lv_user_plugin_load bad = spec;
        bad.struct_size = 4u;
        e = h.ops->load_user(h.ops->ctx, &bad, &rec, &diag);
        CHECK(e == LV_E_INTERNAL, "bad spec struct_size: %s",
              lvmps_err_name(e));
    }
    {
        lv_user_plugin_load bad = spec;
        bad.flags = 1u;
        e = h.ops->load_user(h.ops->ctx, &bad, &rec, &diag);
        CHECK(e == LV_E_INTERNAL, "spec flags: %s", lvmps_err_name(e));
    }
    {
        lv_user_plugin_load bad = spec;
        bad.max_inflight = 0u;
        e = h.ops->load_user(h.ops->ctx, &bad, &rec, &diag);
        CHECK(e == LV_E_INTERNAL, "max_inflight=0: %s", lvmps_err_name(e));
    }
    {
        lv_user_plugin_load bad = spec;
        bad.path = NULL;
        e = h.ops->load_user(h.ops->ctx, &bad, &rec, &diag);
        CHECK(e == LV_E_INTERNAL, "NULL path: %s", lvmps_err_name(e));
    }
    {
        lv_user_plugin_load bad = spec;
        bad.parent = (lv_cell_id){0u, 5u, 0u};
        e = h.ops->load_user(h.ops->ctx, &bad, &rec, &diag);
        CHECK(e == LV_E_INTERNAL, "invalid parent cell id: %s",
              lvmps_err_name(e));
    }
    {
        lv_user_plugin_record badrec;
        memset(&badrec, 0, sizeof(badrec));
        badrec.struct_size = 4u;
        e = h.ops->load_user(h.ops->ctx, &spec, &badrec, &diag);
        CHECK(e == LV_E_INTERNAL, "bad output struct_size: %s",
              lvmps_err_name(e));
    }
    e = h.ops->load_user(h.ops->ctx, &spec, NULL, &diag);
    CHECK(e == LV_OK, "NULL output record tolerated: %s",
          lvmps_err_name(e));
    if (e == LV_OK) {
        uint32_t n = 0u;
        CHECK(h.ops->count_user(h.ops->ctx, &n, &diag) == LV_OK && n == 1u,
              "count_user=1 after NULL-out load");
        e = h.ops->unload_user(h.ops->ctx, 0u, &diag);
        CHECK(e == LV_E_STALE_HANDLE, "unload load_id 0 stale: %s",
              lvmps_err_name(e));
        e = h.ops->unload_user(h.ops->ctx, 1u, &diag);
        CHECK(e == LV_OK, "unload record 1: %s", lvmps_err_name(e));
    }

    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    e = h.ops->get_user(h.ops->ctx, 999999u, &got, &diag);
    CHECK(e == LV_E_STALE_HANDLE, "get_user unknown: %s", lvmps_err_name(e));
    {
        lv_user_plugin_record badout;
        memset(&badout, 0, sizeof(badout));
        badout.struct_size = 4u;
        e = h.ops->get_user(h.ops->ctx, 1u, &badout, &diag);
        CHECK(e == LV_E_INTERNAL, "get_user bad out: %s", lvmps_err_name(e));
        e = h.ops->get_user(h.ops->ctx, 1u, NULL, &diag);
        CHECK(e == LV_E_INTERNAL, "get_user NULL out: %s", lvmps_err_name(e));
    }
    {
        lv_gate_target_fn fn = NULL;
        void *ctx = NULL;
        e = h.ops->get_target(h.ops->ctx, 999999u, &fn, &ctx, &diag);
        CHECK(e == LV_E_STALE_HANDLE, "get_target unknown: %s",
              lvmps_err_name(e));
        e = h.ops->get_target(h.ops->ctx, 999999u, NULL, &ctx, &diag);
        CHECK(e == LV_E_INTERNAL, "get_target NULL fn: %s",
              lvmps_err_name(e));
    }
    {
        const lv_checker_ops *ops = NULL;
        e = h.ops->get_checker_ops(h.ops->ctx, 999999u, &ops, &diag);
        CHECK(e == LV_E_STALE_HANDLE, "get_checker_ops unknown: %s",
              lvmps_err_name(e));
        e = h.ops->get_checker_ops(h.ops->ctx, 999999u, NULL, &diag);
        CHECK(e == LV_E_INTERNAL, "get_checker_ops NULL out: %s",
              lvmps_err_name(e));
    }
    e = h.ops->count_user(h.ops->ctx, NULL, &diag);
    CHECK(e == LV_E_INTERNAL, "count_user NULL: %s", lvmps_err_name(e));
    host_fini(&h, 1);
    (void)unlink(g_trace);
}

static void test_checker_and_duplicate(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_user_plugin_record rec2;
    lv_diag diag;
    const lv_checker_ops *ops = NULL;
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_err e;
    int inits_before;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));

    e = load_named(&h, "user_plugin_checker_demo.so", "example.user.checker",
                   1u, (lv_cell_id){0, 0, 0}, &rec, &diag);
    if (e != LV_OK) {
        CHECK(e == LV_OK, "load checker demo: %s", lvmps_err_name(e));
        host_fini(&h, 1);
        return;
    }
    CHECK(e == LV_OK && rec.state == LV_PLUGIN_ACTIVE &&
          rec.hooks == (uint32_t)LV_PLUGIN_HOOK_CHECKER,
          "load checker demo: e=%s hooks=0x%x", lvmps_err_name(e),
          rec.hooks);
    e = h.ops->get_checker_ops(h.ops->ctx, rec.load_id, &ops, &diag);
    CHECK(e == LV_OK && ops != NULL &&
          ops->api_version == LVMPS_CHECKER_API_VERSION &&
          ops->checker_id != NULL &&
          strcmp(ops->checker_id, "example.user.checker") == 0 &&
          ops->checker_id_hash ==
              lvmps_fnv1a64(ops->checker_id, strlen(ops->checker_id)) &&
          ops->type_id == 0x3001ull && ops->type_version == 1u &&
          ops->content_hash != 0u && ops->check != NULL &&
          ops->dependency_count == 0u,
          "checker ops returned: e=%s", lvmps_err_name(e));
    e = h.ops->get_target(h.ops->ctx, rec.load_id, &fn, &ctx, &diag);
    CHECK(e == LV_E_NOT_READY, "checker-only plugin has no target: %s",
          lvmps_err_name(e));
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_OK, "unload checker: %s", lvmps_err_name(e));
    ops = NULL;
    e = h.ops->get_checker_ops(h.ops->ctx, rec.load_id, &ops, &diag);
    CHECK(e == LV_E_STALE_HANDLE && ops == NULL,
          "checker ops stale after unload: %s", lvmps_err_name(e));

    /* Duplicate active id rejection; failed duplicate never runs init. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &rec, &diag);
    CHECK(e == LV_OK, "load first demo: %s", lvmps_err_name(e));
    inits_before = trace_count("init");
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &rec2, &diag);
    CHECK(e == LV_E_TYPE_MISMATCH && rec2.state == LV_PLUGIN_FAILED &&
          trace_count("init") == inits_before,
          "duplicate active id rejected before init: e=%s state=%u",
          lvmps_err_name(e), rec2.state);
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_OK, "unload first demo: %s", lvmps_err_name(e));
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &rec2, &diag);
    CHECK(e == LV_OK, "reload after duplicate failure: %s",
          lvmps_err_name(e));
    if (e == LV_OK) {
        (void)h.ops->unload_user(h.ops->ctx, rec2.load_id, &diag);
    }
    host_fini(&h, 1);
    (void)unlink(g_trace);
}

static void test_parent_and_live_children(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_diag diag;
    lv_cell_id task;
    lv_cell_id child;
    lv_cell_spec cspec;
    lv_cell_info info;
    lv_err e;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));
    CHECK(valid_task(&h, &task), "parent task created");
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, task,
                   &rec, &diag);
    CHECK(e == LV_OK, "load under parent task: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        host_fini(&h, 1);
        return;
    }
    e = lvmps_cell_core_get(h.cells, &rec.cell, &info);
    CHECK(e == LV_OK && info.parent.instance == task.instance &&
          info.parent.realm == task.realm &&
          info.parent.generation == task.generation,
          "plugin cell under parent task");

    /* Live child cell under the plugin blocks unload with LV_E_DRAINING. */
    memset(&cspec, 0, sizeof(cspec));
    cspec.parent = rec.cell;
    cspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    cspec.max_inflight = 2u;
    cspec.quota_units = 2u;
    memset(&child, 0, sizeof(child));
    e = lvmps_cell_core_add(h.cells, &cspec, &child);
    CHECK(e == LV_OK, "child cell added: %s", lvmps_err_name(e));
    if (e == LV_OK) {
        CHECK(lvmps_cell_core_transition(h.cells, &child,
                                         (uint32_t)LV_CELL_LOADING) == LV_OK &&
              lvmps_cell_core_transition(h.cells, &child,
                                         (uint32_t)LV_CELL_READY) == LV_OK &&
              lvmps_cell_core_transition(h.cells, &child,
                                         (uint32_t)LV_CELL_RUNNING) == LV_OK,
              "child cell running");
    }
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_E_DRAINING, "unload with live child draining: %s",
          lvmps_err_name(e));
    {
        lv_user_plugin_record got;
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        CHECK(h.ops->get_user(h.ops->ctx, rec.load_id, &got, &diag) == LV_OK &&
              got.state == LV_PLUGIN_ACTIVE,
              "active after drained unload refusal: state=%u", got.state);
    }
    /* Retire the child, then unload succeeds. */
    if (lvmps_cell_id_valid(child)) {
        (void)lvmps_cell_core_transition(h.cells, &child,
                                         (uint32_t)LV_CELL_DRAINING);
        (void)lvmps_cell_core_transition(h.cells, &child,
                                         (uint32_t)LV_CELL_DRAINED);
        (void)lvmps_cell_core_transition(h.cells, &child,
                                         (uint32_t)LV_CELL_DESTROYED);
    }
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_OK, "unload after child retired: %s", lvmps_err_name(e));
    host_fini(&h, 1);
    (void)unlink(g_trace);
}

typedef struct inflight_arg {
    thost *h;
    uint64_t load_id;
    lv_cell_id task;
    lv_err err;
    lv_finish_report rep;
    lv_diag diag;
} inflight_arg;

static void *inflight_worker(void *p)
{
    inflight_arg *a = (inflight_arg *)p;

    a->err = invoke_loaded(a->h, a->load_id, a->task, T_TAG, &a->rep, &a->diag);
    return NULL;
}

static void test_inflight_unload(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_diag diag;
    lv_cell_id task;
    pthread_t th;
    inflight_arg arg;
    lv_err e;
    struct timespec pause;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));
    CHECK(valid_task(&h, &task), "task created");
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &rec, &diag);
    CHECK(e == LV_OK, "load demo: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        host_fini(&h, 1);
        return;
    }
    (void)setenv("LVMPS_DEMO_CALL_SLEEP_MS", "300", 1);
    memset(&arg, 0, sizeof(arg));
    arg.h = &h;
    arg.load_id = rec.load_id;
    arg.task = task;
    CHECK(pthread_create(&th, NULL, inflight_worker, &arg) == 0,
          "worker started");
    pause.tv_sec = 0;
    pause.tv_nsec = 80L * 1000000L;
    (void)nanosleep(&pause, NULL);
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_E_DRAINING,
          "unload during in-flight call draining: %s", lvmps_err_name(e));
    CHECK(pthread_join(th, NULL) == 0, "worker joined");
    CHECK(arg.err == LV_OK &&
          arg.rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
          trace_count("call") == 1,
          "in-flight call still completed: e=%s outcome=%u calls=%d",
          lvmps_err_name(arg.err), arg.rep.outcome, trace_count("call"));
    (void)unsetenv("LVMPS_DEMO_CALL_SLEEP_MS");
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_OK, "unload after in-flight drained: %s",
          lvmps_err_name(e));
    host_fini(&h, 1);
    (void)unlink(g_trace);
}

static void test_service_fini_and_reinit(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_diag diag;
    lv_err e;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &rec, &diag);
    CHECK(e == LV_OK, "load demo: %s", lvmps_err_name(e));
    e = lvmps_meta_loader_service_fini(h.meta);
    CHECK(e == LV_E_DRAINING, "fini with active user plugin drains: %s",
          lvmps_err_name(e));
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_OK, "unload before fini: %s", lvmps_err_name(e));
    e = lvmps_meta_loader_service_fini(h.meta);
    CHECK(e == LV_OK, "fini with no active plugin: %s", lvmps_err_name(e));
    h.meta = NULL;

    /* Sequential re-init on the same environment is allowed. */
    e = lvmps_meta_loader_service_init(&h.env, &h.meta);
    CHECK(e == LV_OK && h.meta != NULL, "re-init after fini: %s",
          lvmps_err_name(e));
    if (e == LV_OK) {
        h.ops = lvmps_meta_loader_service_ops(h.meta);
        CHECK(h.ops != NULL && h.ops->ctx == h.meta, "re-init ops bound");
        e = lvmps_meta_loader_service_fini(h.meta);
        CHECK(e == LV_OK, "second fini: %s", lvmps_err_name(e));
        h.meta = NULL;
    }
    host_fini(&h, 0);
    (void)unlink(g_trace);
}

/* Two independent loader states in one process (e.g. a second trusted
 * initial-material set) own separate record tables, lifecycles and fini: one
 * instance's unload/fini never touches the other's active plugins. */
static void test_multi_instance(void)
{
    thost h;
    void *second = NULL;
    const lv_meta_loader_ops *ops2;
    lv_user_plugin_record r1;
    lv_user_plugin_record r2;
    lv_cell_id task;
    lv_finish_report rep;
    lv_diag diag;
    uint32_t n = 0u;
    lv_err e;
    int calls_before;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    memset(&diag, 0, sizeof(diag));
    e = lvmps_meta_loader_service_init(&h.env, &second);
    CHECK(e == LV_OK && second != NULL && second != h.meta,
          "second instance init: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        host_fini(&h, 1);
        return;
    }
    ops2 = lvmps_meta_loader_service_ops(second);
    CHECK(ops2 != NULL && ops2->ctx == second && ops2 != h.ops,
          "second ops bound");
    CHECK(valid_task(&h, &task), "task");

    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u,
                   (lv_cell_id){0, 0, 0}, &r1, &diag);
    CHECK(e == LV_OK, "instance1 load: %s", lvmps_err_name(e));
    {
        lv_user_plugin_load spec;
        char path[512];
        ex_path("user_plugin_demo.so", path, sizeof(path));
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.path = path;
        spec.expected_id = "example.user.demo";
        spec.expected_id_hash =
            lvmps_fnv1a64("example.user.demo", strlen("example.user.demo"));
        spec.expected_version = 1u;
        spec.max_inflight = 4u;
        spec.quota_units = 8u;
        memset(&r2, 0, sizeof(r2));
        r2.struct_size = (uint32_t)sizeof(r2);
        e = ops2->load_user(ops2->ctx, &spec, &r2, &diag);
        CHECK(e == LV_OK && r2.state == LV_PLUGIN_ACTIVE &&
              r2.cell.instance != r1.cell.instance,
              "instance2 loads same id independently: %s", lvmps_err_name(e));
    }
    if (e != LV_OK) {
        (void)h.ops->unload_user(h.ops->ctx, r1.load_id, &diag);
        (void)lvmps_meta_loader_service_fini(second);
        host_fini(&h, 1);
        return;
    }
    CHECK(h.ops->count_user(h.ops->ctx, &n, &diag) == LV_OK && n == 1u,
          "instance1 count=1: %u", n);
    CHECK(ops2->count_user(ops2->ctx, &n, &diag) == LV_OK && n == 1u,
          "instance2 count=1: %u", n);
    calls_before = trace_count("call");
    e = invoke_loaded(&h, r1.load_id, task, T_TAG, &rep, &diag);
    CHECK(e == LV_OK && rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
          trace_count("call") == calls_before + 1,
          "instance1 governed call: e=%s", lvmps_err_name(e));
    {
        lv_gate_target_fn fn = NULL;
        void *ctx = NULL;
        lv_handle target;
        lv_gate_request req;
        e = ops2->get_target(ops2->ctx, r2.load_id, &fn, &ctx, &diag);
        if (e == LV_OK) {
            e = issue_target(&h, task, T_TAG, (uint32_t)LV_MODE_RESTRICTED,
                             &target);
        }
        if (e == LV_OK) {
            e = make_request(&h, task, target, T_TAG, 0u, &req);
        }
        if (e == LV_OK) {
            fill_versions(&req);
            memset(&rep, 0, sizeof(rep));
            e = lvmps_gate_invoke(h.gate, &req, fn, ctx, &rep, &diag);
        }
        CHECK(e == LV_OK && rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
              trace_count("call") == calls_before + 2,
              "instance2 governed call: e=%s", lvmps_err_name(e));
    }
    /* unload/fini instance2 does not disturb instance1. */
    e = ops2->unload_user(ops2->ctx, r2.load_id, &diag);
    CHECK(e == LV_OK, "instance2 unload: %s", lvmps_err_name(e));
    e = lvmps_meta_loader_service_fini(second);
    CHECK(e == LV_OK, "instance2 fini: %s", lvmps_err_name(e));
    {
        lv_user_plugin_record got;
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        CHECK(h.ops->get_user(h.ops->ctx, r1.load_id, &got, &diag) == LV_OK &&
              got.state == LV_PLUGIN_ACTIVE,
              "instance1 active after instance2 fini: state=%u", got.state);
        e = invoke_loaded(&h, r1.load_id, task, T_TAG, &rep, &diag);
        CHECK(e == LV_OK && rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
              trace_count("call") == calls_before + 3,
              "instance1 call after instance2 fini: e=%s", lvmps_err_name(e));
    }
    e = h.ops->unload_user(h.ops->ctx, r1.load_id, &diag);
    CHECK(e == LV_OK, "instance1 unload: %s", lvmps_err_name(e));
    e = lvmps_meta_loader_service_fini(h.meta);
    CHECK(e == LV_OK, "instance1 fini: %s", lvmps_err_name(e));
    h.meta = NULL;
    host_fini(&h, 0);
    (void)unlink(g_trace);
}

int main(void)
{
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m1-loop-%ld-trace.txt",
                   (long)getpid());
    (void)unlink(g_trace);

    test_init_ops();
    test_multi_instance();
    test_load_call_unload();
    test_outcomes();
    test_bypass();
    test_init_fini_failures();
    test_abi_rejections();
    test_args_and_unknowns();
    test_checker_and_duplicate();
    test_parent_and_live_children();
    test_inflight_unload();
    test_service_fini_and_reinit();

    (void)unlink(g_trace);
    (void)printf("m1_loop_meta_loader_test: checks=%d failed=%d\n", g_checks,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}

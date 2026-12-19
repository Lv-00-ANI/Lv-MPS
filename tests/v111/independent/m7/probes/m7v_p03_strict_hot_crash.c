/* M7 independent probe P03: strict-hot rejection + crash boundary.
 *
 * Part A: a real gate configured STRICT_HOT with a slow Python-checker hook
 * rejects admission with SLOW_PATH_DISALLOWED before any Python code runs
 * (hook counter and Python trace stay zero).
 * Part B: Python code calling os._exit() inside a callback kills its process;
 * a forked child dies with the expected status while the parent's bridge is
 * unaffected and still usable. This demonstrates that crash/signal isolation
 * requires the independent-process boundary (M8); in-process CPython crashes
 * are not converted into recoverable bridge errors.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/checker.h>
#include "internal/bridge/bridge_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_checks = 0;
static int g_fail = 0;
#define CHECK(cond, ...) \
    do { g_checks += 1; if (!(cond)) { g_fail += 1; \
        (void)fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        (void)fprintf(stderr, __VA_ARGS__); (void)fprintf(stderr, "\n"); \
    } } while (0)

static const char *exdir(void)
{
    const char *d = getenv("LVMPS_M7_EXAMPLE_DIR");
    return (d != NULL && d[0] != '\0') ? d : "examples/v111/python";
}

static int trace_count(const char *path, const char *word)
{
    FILE *f = fopen(path, "r");
    char line[128];
    int n = 0;
    if (f == NULL) { return 0; }
    while (fgets(line, (int)sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            line[--len] = '\0';
        }
        if (strcmp(line, word) == 0) { n += 1; }
    }
    (void)fclose(f);
    return n;
}

static lv_err echo_int(const lv_bridge_ops *ops, int64_t v)
{
    uint8_t arg[16];
    uint8_t out[32];
    size_t n = 0u;
    unsigned i;
    lv_bridge_call call;
    lv_bridge_result res;
    int64_t got = -1;

    arg[n++] = (uint8_t)LV_VALUE_INT;
    for (i = 0u; i < 8u; ++i) {
        arg[n++] = (uint8_t)(((uint64_t)v >> (8u * i)) & 0xFFu);
    }
    memset(&call, 0, sizeof(call));
    call.op.issuance_domain = 1u;
    call.op.boot_generation = 2u;
    call.op.sequence = 3u;
    call.caller.realm = 1u;
    call.caller.instance = 2u;
    call.caller.generation = 1u;
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.codec_version = LVMPS_CODEC_VERSION;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = "call:py_calls:echo";
    call.args.ptr = arg;
    call.args.len = n;
    memset(&res, 0, sizeof(res));
    res.out.buf = out;
    res.out.cap = sizeof(out);
    if (ops->invoke(ops->ctx, &call, &res) != LV_OK || res.out.len != 9u) {
        return LV_E_INTERNAL;
    }
    {
        uint64_t u = 0u;
        for (i = 0u; i < 8u; ++i) {
            u |= ((uint64_t)out[1u + i]) << (8u * i);
        }
        got = (int64_t)u;
    }
    return got == v ? LV_OK : LV_E_INTERNAL;
}

/* Part A: strict-hot gate */
typedef struct hook_ctx { const lv_checker_ops *cops; int calls; } hook_ctx;

static lv_err hook_eval(void *ctx, const lv_gate_request *req,
                        lv_hook_decision *out)
{
    hook_ctx *hc = (hook_ctx *)ctx;
    lv_checker_query q;
    lv_verdict v;
    lv_err err;

    hc->calls += 1;
    memset(&q, 0, sizeof(q));
    q.op = req->op;
    q.subject = req->actor;
    q.type_id = 0x3001u;
    q.type_version = 1u;
    q.content_hash = UINT64_C(0x51A7E5C0DE123401);
    q.mode = req->mode;
    q.budget.steps = 300u;
    q.budget.bytes = 1024u;
    q.budget.depth = 8u;
    memset(&v, 0, sizeof(v));
    err = hc->cops->check(hc->cops->ctx, &q, &v);
    memset(out, 0, sizeof(*out));
    out->verdict = v.verdict;
    out->status = v.status;
    out->reason = v.reason;
    return err;
}

static lv_err gate_target(void *ctx, const lv_ticket *t, const lv_gate_request *r,
                          lv_finish_report *rep)
{
    (void)ctx; (void)t; (void)r;
    rep->outcome = (uint32_t)LV_FINISH_NOT_PERFORMED;
    rep->target_status = LV_OK;
    return LV_OK;
}

static void part_a(void)
{
    lv_bridge_ops *ops = NULL;
    lv_bridge_python_plugin *p = NULL;
    lv_bridge_python_plugin_spec spec;
    lv_diag diag;
    const lv_checker_ops *cops = NULL;
    void *mem = aligned_alloc(64u, 1024u * 1024u);
    lv_arena *arena = NULL;
    lv_handle_table *handles = NULL;
    lv_cell_core *cells = NULL;
    lv_fault_log *faults = NULL;
    lv_cell_id cell;
    lv_handle target;
    lv_gate_config gcfg;
    lv_gate *gate = NULL;
    lv_gate_hook hook;
    hook_ctx hc;
    lv_gate_versions vers;
    lv_gate_request req;
    lv_finish_report rep;
    lv_mono_time now;
    char trace[256];
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_cell_spec cspec;
    lv_handle_spec hspec;
    lv_err err;

    (void)snprintf(trace, sizeof(trace), "/var/tmp/m7v-p03-trace-%ld.txt", (long)getpid());
    (void)unlink(trace);
    (void)setenv("LVMPS_M7_TRACE_FILE", trace, 1);
    if (lvmps_bridge_python_session_open(&ops) != LV_OK || ops == NULL ||
        ops->init(ops->ctx) != LV_OK) {
        return;
    }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = "examples/v111/python/py_checker.py";
    spec.plugin_id = "example.py.checker";
    spec.plugin_version = 1u;
    spec.timeout_ms = 2000u;
    spec.cell = (lv_cell_id){1u, 2u, 1u};
    memset(&diag, 0, sizeof(diag));
    if (lvmps_bridge_python_plugin_load(ops, &spec, &p, &diag) != LV_OK || p == NULL) {
        (void)ops->fini(ops->ctx);
        (void)lvmps_bridge_python_session_close(ops);
        return;
    }
    CHECK(lvmps_bridge_python_plugin_checker_ops(p, &cops, &diag) == LV_OK &&
              cops != NULL, "checker ops for gate");
    if (mem == NULL || lvmps_arena_create(mem, 1024u * 1024u, &arena) != LV_OK) {
        return;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = 0x7777u;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 16u;
    (void)lvmps_handle_table_create(arena, &hcfg, &handles);
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = arena;
    ccfg.realm = 0x8888u;
    ccfg.max_cells = 8u;
    (void)lvmps_cell_core_create(&ccfg, &cells);
    memset(&cspec, 0, sizeof(cspec));
    cspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    cspec.max_inflight = 4u;
    cspec.quota_units = 100u;
    (void)lvmps_cell_core_add(cells, &cspec, &cell);
    (void)lvmps_cell_core_transition(cells, &cell, (uint32_t)LV_CELL_LOADING);
    (void)lvmps_cell_core_transition(cells, &cell, (uint32_t)LV_CELL_READY);
    (void)lvmps_cell_core_transition(cells, &cell, (uint32_t)LV_CELL_RUNNING);
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 32u;
    fcfg.reserved = 8u;
    (void)lvmps_fault_log_create(arena, &fcfg, &faults);
    memset(&hspec, 0, sizeof(hspec));
    hspec.owner = cell;
    hspec.type = 0x3001u;
    hspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    (void)lvmps_handle_issue(handles, &hspec, &target);
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = arena;
    gcfg.handles = handles;
    gcfg.cells = cells;
    gcfg.faults = faults;
    gcfg.issuance_domain = 0x7777u;
    gcfg.max_hooks = 4u;
    gcfg.max_tickets = 16u;
    gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    gcfg.flags = LV_GATE_FLAG_STRICT_HOT;
    (void)lvmps_gate_create(&gcfg, &gate);
    memset(&hc, 0, sizeof(hc));
    hc.cops = cops;
    memset(&hook, 0, sizeof(hook));
    hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
    hook.kind = (uint32_t)LV_GATE_HOOK_CHECK;
    hook.path_class = (uint32_t)LV_HOOK_PATH_SLOW;
    hook.id = "m7v.py.checker.hook";
    hook.id_hash = lvmps_fnv1a64(hook.id, strlen(hook.id));
    hook.version = 1u;
    hook.ctx = &hc;
    hook.evaluate = hook_eval;
    (void)lvmps_gate_add_hook(gate, &hook, &diag);
    memset(&vers, 0, sizeof(vers));
    vers.view_epoch = 1u;
    vers.service_gen = 1u;
    vers.binding_gen = 1u;
    vers.task_gen = 1u;
    vers.type_version = 1u;
    (void)lvmps_gate_set_versions(gate, &cell, &vers, &diag);
    (void)lvmps_clock_mono(&now);
    memset(&req, 0, sizeof(req));
    (void)lvmps_gate_op_id(gate, &req.op);
    req.actor = cell;
    req.target = target;
    req.target_type = 0x3001u;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    req.versions = vers;
    req.deadline.ns = now.ns + UINT64_C(5000000000);
    req.deadline.boot_generation = now.boot_generation;
    memset(&rep, 0, sizeof(rep));
    err = lvmps_gate_invoke(gate, &req, gate_target, NULL, &rep, &diag);
    CHECK(err == LV_E_NOT_READY && diag.reason == LV_REASON_SLOW_PATH_DISALLOWED,
          "strict-hot rejects slow Python hook (err=%u reason=%u)", err,
          diag.reason);
    CHECK(hc.calls == 0 && trace_count(trace, "check") == 0,
          "no Python checker ran under strict-hot (calls=%d trace=%d)", hc.calls,
          trace_count(trace, "check"));
    (void)lvmps_bridge_python_plugin_unload(p, &diag);
    (void)ops->fini(ops->ctx);
    (void)lvmps_bridge_python_session_close(ops);
    free(mem);
    (void)unlink(trace);
}

static void part_b(void)
{
    pid_t pid = fork();

    if (pid == 0) {
        /* child: initialize its own bridge, then call os._exit inside callback */
        lv_bridge_ops *cops = NULL;
        lv_bridge_call call;
        lv_bridge_result res;
        uint8_t out[16];
        (void)setenv("PYTHONPATH", exdir(), 1);
        if (lvmps_bridge_python_session_open(&cops) != LV_OK || cops == NULL ||
            cops->init(cops->ctx) != LV_OK) {
            _exit(90);
        }
        memset(&call, 0, sizeof(call));
        call.op.issuance_domain = 1u;
        call.op.boot_generation = 2u;
        call.op.sequence = 3u;
        call.caller.realm = 1u;
        call.caller.instance = 2u;
        call.caller.generation = 1u;
        call.mode = (uint32_t)LV_MODE_RESTRICTED;
        call.codec_version = LVMPS_CODEC_VERSION;
        call.entry = "call:py_calls:exit_process";
        memset(&res, 0, sizeof(res));
        res.out.buf = out;
        res.out.cap = sizeof(out);
        (void)cops->invoke(cops->ctx, &call, &res);
        _exit(91); /* must not be reached */
    } else if (pid > 0) {
        int status = 0;
        lv_bridge_ops *ops = NULL;
        (void)waitpid(pid, &status, 0);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7,
              "child process died with os._exit(7) inside Python callback (status=0x%x)",
              (unsigned)status);
        /* parent bridge remains independent and usable */
        (void)setenv("PYTHONPATH", exdir(), 1);
        CHECK(lvmps_bridge_python_session_open(&ops) == LV_OK && ops != NULL &&
                  ops->init(ops->ctx) == LV_OK,
              "parent bridge initializes after child crash");
        if (ops != NULL) {
            CHECK(echo_int(ops, 321) == LV_OK,
                  "parent bridge still invokes Python after child crash");
            (void)ops->fini(ops->ctx);
            (void)lvmps_bridge_python_session_close(ops);
        }
    } else {
        CHECK(0, "fork failed");
    }
}

int main(void)
{
    (void)setenv("PYTHONPATH", exdir(), 1);
    part_b();
    part_a();
    (void)printf("m7v_p03_strict_hot_crash: %d checks, %d failed\n", g_checks,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}

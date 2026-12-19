/* M7V P09: strict-hot rejects slow Python hooks with zero Python calls;
 * rejected admission never reaches a Python business target; fork crash
 * isolation (process boundary only).
 *
 * Oracle O8 (D13 14/11; T5 MPS-17/MPS-13/MPS-29; gate.h STRICT_HOT;
 * architecture 12.4/13). Real gate + real Python role plugins + probe-local
 * fast hook; child process os._exit inside Python business callback.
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
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/plugin.h>

#include "internal/bridge/bridge_service.h"
#include "m7v_helpers.h"
#include "m7v_probe_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static char g_trace[256];
static char g_knob[256];

static void knob_set(const char *k, const char *v)
{
    m7v_knob_set(g_knob, k, v);
}

static void knob_clear_all(void)
{
    m7v_knob_clear(g_knob);
}

typedef struct gate_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_cell_id cell;
    lv_handle target;
} gate_env;

static lv_err gate_env_start(gate_env *e)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_cell_spec cspec;
    lv_handle_spec hspec;
    lv_err err;

    memset(e, 0, sizeof(*e));
    e->arena_mem = aligned_alloc(64u, 1024u * 1024u);
    if (e->arena_mem == NULL) {
        return LV_E_INTERNAL;
    }
    if (lvmps_arena_create(e->arena_mem, 1024u * 1024u, &e->arena) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = 0x7777u;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 16u;
    if (lvmps_handle_table_create(e->arena, &hcfg, &e->handles) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = 0x8888u;
    ccfg.max_cells = 8u;
    if (lvmps_cell_core_create(&ccfg, &e->cells) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&cspec, 0, sizeof(cspec));
    cspec.parent = (lv_cell_id){0, 0, 0};
    cspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    cspec.max_inflight = 4u;
    cspec.quota_units = 100u;
    if (lvmps_cell_core_add(e->cells, &cspec, &e->cell) != LV_OK) {
        return LV_E_INTERNAL;
    }
    err = lvmps_cell_core_transition(e->cells, &e->cell, (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &e->cell, (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &e->cell, (uint32_t)LV_CELL_RUNNING);
    }
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 32u;
    fcfg.reserved = 8u;
    if (lvmps_fault_log_create(e->arena, &fcfg, &e->faults) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&hspec, 0, sizeof(hspec));
    hspec.owner = e->cell;
    hspec.type = 0x3001u;
    hspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    if (lvmps_handle_issue(e->handles, &hspec, &e->target) != LV_OK) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

static void gate_env_stop(gate_env *e)
{
    free(e->arena_mem);
    e->arena_mem = NULL;
}

typedef struct target_obs {
    int calls;
    lv_err last_err;
} target_obs;

static lv_err target_noop(void *ctx, const lv_ticket *ticket,
                          const lv_gate_request *request,
                          lv_finish_report *report)
{
    target_obs *o = (target_obs *)ctx;

    (void)ticket;
    (void)request;
    if (o != NULL) {
        o->calls += 1;
    }
    if (report != NULL) {
        report->outcome = (uint32_t)LV_FINISH_NOT_PERFORMED;
        report->flags = 0u;
        report->target_status = LV_OK;
    }
    return LV_OK;
}

/* ---- hook wrappers: count wrapper calls then delegate to real role ops ---- */

typedef struct checker_hook_ctx {
    const lv_checker_ops *cops;
    int calls;
} checker_hook_ctx;

static lv_err checker_hook_eval(void *ctx, const lv_gate_request *request,
                                lv_hook_decision *out)
{
    checker_hook_ctx *hc = (checker_hook_ctx *)ctx;
    lv_checker_query q;
    lv_verdict v;
    lv_err err;

    hc->calls += 1;
    memset(&q, 0, sizeof(q));
    q.op = request->op;
    q.subject = request->actor;
    q.type_id = 0x7101u;
    q.type_version = 1u;
    q.content_hash = UINT64_C(0x1234567890ABCDEF);
    q.target = request->target;
    q.mode = request->mode;
    q.view_epoch = request->versions.view_epoch;
    q.budget = hc->cops->budget;
    memset(&v, 0, sizeof(v));
    err = hc->cops->check(hc->cops->ctx, &q, &v);
    memset(out, 0, sizeof(*out));
    out->verdict = v.verdict;
    out->status = v.status;
    out->reason = v.reason;
    out->evidence = v.evidence;
    return err;
}

typedef struct auth_hook_ctx {
    const lv_auth_ops *aops;
    int calls;
} auth_hook_ctx;

static lv_err auth_hook_eval(void *ctx, const lv_gate_request *request,
                             lv_hook_decision *out)
{
    auth_hook_ctx *ac = (auth_hook_ctx *)ctx;
    lv_auth_query q;
    lv_auth_result ar;
    lv_mono_time now;
    lv_err err;

    ac->calls += 1;
    memset(&q, 0, sizeof(q));
    q.op = request->op;
    q.subject = request->actor;
    q.target = request->target;
    q.kind = 1u;
    q.mode = request->mode;
    q.binding_gen = request->versions.binding_gen;
    q.task_gen = request->versions.task_gen;
    q.view_epoch = request->versions.view_epoch;
    q.policy_version = 7u;
    q.deadline = request->deadline;
    (void)lvmps_clock_mono(&now);
    q.now = now;
    q.budget.steps = 20000u;
    q.budget.bytes = 1024u;
    q.budget.depth = 16u;
    memset(&ar, 0, sizeof(ar));
    err = ac->aops->decide(ac->aops->ctx, &q, &ar);
    memset(out, 0, sizeof(*out));
    out->verdict = (ar.status == LV_OK && ar.verdict == LV_TRI_LEGAL &&
                    ar.action == (uint32_t)LV_AUTH_ALLOW)
                       ? LV_TRI_LEGAL
                       : (ar.verdict == LV_TRI_PROBLEM ? LV_TRI_PROBLEM
                                                       : LV_TRI_UNDECIDABLE);
    out->status = ar.status;
    out->reason = ar.reason;
    out->evidence = ar.evidence;
    return err;
}

/* Probe-local fast C checker hook (strict-hot must still admit fast hooks). */
typedef struct fast_hook_ctx {
    int calls;
} fast_hook_ctx;

static lv_err fast_checker_eval(void *ctx, const lv_gate_request *request,
                                lv_hook_decision *out)
{
    fast_hook_ctx *fc = (fast_hook_ctx *)ctx;

    (void)request;
    fc->calls += 1;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

/* Business target: Python business plugin invoked only after admission. */
typedef struct biz_target_ctx {
    lv_bridge_python_plugin *p;
    int calls;
    int64_t last_got;
    lv_err last_err;
} biz_target_ctx;

static lv_err biz_target_fn(void *ctx, const lv_ticket *ticket,
                            const lv_gate_request *request,
                            lv_finish_report *report)
{
    biz_target_ctx *b = (biz_target_ctx *)ctx;
    lv_user_call call;
    lv_user_call_result ures;
    m7v_buf ab;
    uint8_t arg[16];
    uint8_t out[32];
    lv_err err;

    (void)ticket;
    (void)request;
    b->calls += 1;
    m7v_buf_init(&ab, arg, sizeof(arg));
    m7v_put_int(&ab, 2);
    memset(&call, 0, sizeof(call));
    call.struct_size = (uint32_t)sizeof(call);
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.effect_kind = (uint32_t)LV_EFFECT_STATE;
    call.op.issuance_domain = 0x6001u;
    call.op.boot_generation = 0x6002u;
    call.op.sequence = 0x6003u;
    call.subject.realm = 0x5501u;
    call.subject.instance = 0x5509u;
    call.subject.generation = 1u;
    call.args.ptr = arg;
    call.args.len = ab.len;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    memset(&ures, 0, sizeof(ures));
    ures.struct_size = (uint32_t)sizeof(ures);
    call.out.buf = out;
    call.out.cap = sizeof(out);
    memset(out, 0xAA, sizeof(out));
    err = lvmps_bridge_python_plugin_call(b->p, &call, &ures, NULL);
    b->last_err = err;
    b->last_got = INT64_MIN;
    if (err == LV_OK && call.out.len == 9u && out[0] == (uint8_t)LV_VALUE_INT) {
        uint64_t u = 0u;
        unsigned i;
        for (i = 0u; i < 8u; ++i) {
            u |= ((uint64_t)out[1 + i]) << (8u * i);
        }
        b->last_got = (int64_t)u;
    }
    if (report != NULL) {
        report->flags = 0u;
        report->target_status = err;
        report->outcome = (err == LV_OK && ures.outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED)
                              ? (uint32_t)LV_FINISH_PERFORMED
                              : (uint32_t)LV_FINISH_UNKNOWN;
    }
    return err;
}

static void fill_versions(lv_gate_versions *v, int required_auth)
{
    memset(v, 0, sizeof(*v));
    v->view_epoch = 1u;
    v->service_gen = 1u;
    v->binding_gen = 1u;
    v->task_gen = 1u;
    v->type_version = required_auth ? 0u : 1u;
    v->auth_version = required_auth ? 1u : 0u;
}

static void fill_request(lv_gate *gate, const gate_env *ge,
                         const lv_gate_versions *vers, uint32_t mode,
                         lv_gate_request *req)
{
    lv_mono_time now;

    memset(req, 0, sizeof(*req));
    (void)lvmps_gate_op_id(gate, &req->op);
    req->actor = ge->cell;
    req->target = ge->target;
    req->target_type = 0x3001u;
    req->mode = mode;
    req->effect_kind = 0u;
    req->reserved_units = 0u;
    req->versions = *vers;
    (void)lvmps_clock_mono(&now);
    req->deadline.ns = now.ns + UINT64_C(5000000000);
    req->deadline.boot_generation = now.boot_generation;
}

static lv_err load_role(lv_bridge_ops *ops, const char *file, const char *id,
                        uint32_t timeout_ms, lv_bridge_python_plugin **out)
{
    lv_bridge_python_plugin_spec sp;
    lv_diag diag;
    static char path[512];

    memset(&sp, 0, sizeof(sp));
    (void)snprintf(path, sizeof(path), "%s/%s", m7v_fixture_dir(), file);
    sp.struct_size = (uint32_t)sizeof(sp);
    sp.path = path;
    sp.plugin_id = id;
    sp.plugin_id_hash = 0u;
    sp.plugin_version = 1u;
    sp.timeout_ms = timeout_ms;
    sp.cell.realm = 0x5501u;
    sp.cell.instance = 0x5502u;
    sp.cell.generation = 1u;
    memset(&diag, 0, sizeof(diag));
    *out = NULL;
    return lvmps_bridge_python_plugin_load(ops, &sp, out, &diag);
}

static lv_bridge_python_plugin_spec biz_spec(void)
{
    lv_bridge_python_plugin_spec sp;
    static char path[512];

    memset(&sp, 0, sizeof(sp));
    (void)snprintf(path, sizeof(path), "%s/m7v_py_business.py", m7v_fixture_dir());
    sp.struct_size = (uint32_t)sizeof(sp);
    sp.path = path;
    sp.plugin_id = "m7v.py.business";
    sp.plugin_id_hash = 0u;
    sp.plugin_version = 1u;
    sp.timeout_ms = 1500u;
    sp.cell.realm = 0x5501u;
    sp.cell.instance = 0x5502u;
    sp.cell.generation = 1u;
    return sp;
}

static lv_err biz_call(lv_bridge_python_plugin *p, int64_t delta, int64_t *got)
{
    lv_user_call call;
    lv_user_call_result ures;
    m7v_buf ab;
    uint8_t arg[16];
    uint8_t out[32];
    lv_err err;

    m7v_buf_init(&ab, arg, sizeof(arg));
    m7v_put_int(&ab, delta);
    memset(&call, 0, sizeof(call));
    call.struct_size = (uint32_t)sizeof(call);
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.effect_kind = (uint32_t)LV_EFFECT_STATE;
    call.op.issuance_domain = 0x6001u;
    call.op.boot_generation = 0x6002u;
    call.op.sequence = 0x6003u;
    call.subject.realm = 0x5501u;
    call.subject.instance = 0x5509u;
    call.subject.generation = 1u;
    call.args.ptr = arg;
    call.args.len = ab.len;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    memset(out, 0xAA, sizeof(out));
    call.out.buf = out;
    call.out.cap = sizeof(out);
    memset(&ures, 0, sizeof(ures));
    ures.struct_size = (uint32_t)sizeof(ures);
    err = lvmps_bridge_python_plugin_call(p, &call, &ures, NULL);
    *got = INT64_MIN;
    if (err == LV_OK && call.out.len == 9u && out[0] == (uint8_t)LV_VALUE_INT) {
        uint64_t u = 0u;
        unsigned i;
        for (i = 0u; i < 8u; ++i) {
            u |= ((uint64_t)out[1 + i]) << (8u * i);
        }
        *got = (int64_t)u;
    }
    return err;
}

/* ---- A1/A2: slow checker hook under strict-hot, non-strict control ---- */
static void scenario_checker(m7v_ctx *ctx, lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    const lv_checker_ops *cops = NULL;
    lv_diag diag;
    lv_err err;

    knob_clear_all();
    err = load_role(ops, "m7v_py_checker.py", "m7v.py.checker", 400u, &p);
    m7v_check(ctx, "A: load slow checker plugin", err == LV_OK && p != NULL,
              "err=%s", m7v_errname(err));
    if (p == NULL) {
        return;
    }
    memset(&diag, 0, sizeof(diag));
    err = lvmps_bridge_python_plugin_checker_ops(p, &cops, &diag);
    m7v_check(ctx, "A: checker ops", err == LV_OK && cops != NULL, "err=%s",
              m7v_errname(err));
    if (cops == NULL) {
        return;
    }
    for (int strict = 1; strict >= 0; --strict) {
        gate_env ge;
        lv_gate_config gcfg;
        lv_gate *gate = NULL;
        lv_gate_hook hook;
        checker_hook_ctx hc;
        lv_gate_versions vers;
        lv_gate_request req;
        lv_finish_report rep;
        lv_gate_stats gs;
        target_obs tobs;
        char nm[96];

        err = gate_env_start(&ge);
        if (err != LV_OK) {
            m7v_check(ctx, "A: gate env start", false, "err=%s", m7v_errname(err));
            break;
        }
        memset(&gcfg, 0, sizeof(gcfg));
        gcfg.arena = ge.arena;
        gcfg.handles = ge.handles;
        gcfg.cells = ge.cells;
        gcfg.faults = ge.faults;
        gcfg.issuance_domain = 0x7777u;
        gcfg.max_hooks = 4u;
        gcfg.max_tickets = 16u;
        gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
        gcfg.flags = strict ? (uint32_t)LV_GATE_FLAG_STRICT_HOT : 0u;
        err = lvmps_gate_create(&gcfg, &gate);
        if (err != LV_OK) {
            m7v_check(ctx, "A: gate create", false, "err=%s", m7v_errname(err));
            gate_env_stop(&ge);
            continue;
        }
        memset(&hc, 0, sizeof(hc));
        hc.cops = cops;
        memset(&hook, 0, sizeof(hook));
        hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
        hook.kind = (uint32_t)LV_GATE_HOOK_CHECK;
        hook.path_class = (uint32_t)LV_HOOK_PATH_SLOW;
        hook.id = "m7v.slow.checker.hook";
        hook.id_hash = lvmps_fnv1a64(hook.id, strlen(hook.id));
        hook.version = 1u;
        hook.ctx = &hc;
        hook.evaluate = checker_hook_eval;
        err = lvmps_gate_add_hook(gate, &hook, &diag);
        if (err != LV_OK) {
            m7v_check(ctx, "A: gate add slow checker hook", false, "err=%s",
                      m7v_errname(err));
            gate_env_stop(&ge);
            continue;
        }
        fill_versions(&vers, 0);
        err = lvmps_gate_set_versions(gate, &ge.cell, &vers, &diag);
        if (err != LV_OK) {
            m7v_check(ctx, "A: gate set versions", false, "err=%s", m7v_errname(err));
            gate_env_stop(&ge);
            continue;
        }
        fill_request(gate, &ge, &vers, (uint32_t)LV_MODE_RESTRICTED, &req);
        memset(&tobs, 0, sizeof(tobs));
        memset(&rep, 0, sizeof(rep));
        m7v_trace_reset(g_trace);
        err = lvmps_gate_invoke(gate, &req, target_noop, &tobs, &rep, &diag);
        memset(&gs, 0, sizeof(gs));
        (void)lvmps_gate_stats(gate, &gs);
        if (strict) {
            m7v_check(ctx, "A1: strict-hot rejects slow Python checker before any hook (E_NOT_READY/SLOW_PATH_DISALLOWED)",
                      err == LV_E_NOT_READY &&
                          diag.reason == LV_REASON_SLOW_PATH_DISALLOWED &&
                          hc.calls == 0 && m7v_trace_count(g_trace, "chk_check") == 0 &&
                          tobs.calls == 0 && gs.admitted == 0u &&
                          gs.slow_hook_calls == 0u && gs.callbacks_invoked == 0u,
                      "err=%s reason=%u hcalls=%d trace=%d tcalls=%d admitted=%llu slow=%llu cbs=%llu",
                      m7v_errname(err), (unsigned)diag.reason, hc.calls,
                      m7v_trace_count(g_trace, "chk_check"), tobs.calls,
                      (unsigned long long)gs.admitted,
                      (unsigned long long)gs.slow_hook_calls,
                      (unsigned long long)gs.callbacks_invoked);
        } else {
            m7v_check(ctx, "A2 control: non-strict admits and invokes slow Python checker once (trace=1, slow_hook_calls=1)",
                      err == LV_OK && hc.calls == 1 &&
                          m7v_trace_count(g_trace, "chk_check") == 1 &&
                          tobs.calls == 1 && gs.admitted == 1u &&
                          gs.slow_hook_calls == 1u &&
                          rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED,
                      "err=%s hcalls=%d trace=%d tcalls=%d admitted=%llu slow=%llu",
                      m7v_errname(err), hc.calls,
                      m7v_trace_count(g_trace, "chk_check"), tobs.calls,
                      (unsigned long long)gs.admitted,
                      (unsigned long long)gs.slow_hook_calls);
        }
        (void)nm;
        gate_env_stop(&ge);
    }
    (void)lvmps_bridge_python_plugin_unload(p, &diag);
}

/* ---- A3: slow auth hook strict-hot vs control ---- */
static void scenario_auth(m7v_ctx *ctx, lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    const lv_auth_ops *aops = NULL;
    lv_diag diag;
    lv_err err;

    knob_clear_all();
    err = load_role(ops, "m7v_py_auth.py", "m7v.py.auth", 400u, &p);
    m7v_check(ctx, "A3: load slow auth plugin", err == LV_OK && p != NULL, "err=%s",
              m7v_errname(err));
    if (p == NULL) {
        return;
    }
    memset(&diag, 0, sizeof(diag));
    err = lvmps_bridge_python_plugin_auth_ops(p, &aops, &diag);
    m7v_check(ctx, "A3: auth ops", err == LV_OK && aops != NULL, "err=%s",
              m7v_errname(err));
    if (aops == NULL) {
        return;
    }
    for (int strict = 1; strict >= 0; --strict) {
        gate_env ge;
        lv_gate_config gcfg;
        lv_gate *gate = NULL;
        lv_gate_hook hook;
        auth_hook_ctx ac;
        lv_gate_versions vers;
        lv_gate_request req;
        lv_finish_report rep;
        lv_gate_stats gs;
        target_obs tobs;

        err = gate_env_start(&ge);
        if (err != LV_OK) {
            m7v_check(ctx, "A3: gate env start", false, "err=%s", m7v_errname(err));
            break;
        }
        memset(&gcfg, 0, sizeof(gcfg));
        gcfg.arena = ge.arena;
        gcfg.handles = ge.handles;
        gcfg.cells = ge.cells;
        gcfg.faults = ge.faults;
        gcfg.issuance_domain = 0x7777u;
        gcfg.max_hooks = 4u;
        gcfg.max_tickets = 16u;
        gcfg.required_hook_kinds = LV_GATE_REQUIRE_AUTH;
        gcfg.flags = strict ? (uint32_t)LV_GATE_FLAG_STRICT_HOT : 0u;
        err = lvmps_gate_create(&gcfg, &gate);
        if (err != LV_OK) {
            m7v_check(ctx, "A3: gate create", false, "err=%s", m7v_errname(err));
            gate_env_stop(&ge);
            continue;
        }
        memset(&ac, 0, sizeof(ac));
        ac.aops = aops;
        memset(&hook, 0, sizeof(hook));
        hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
        hook.kind = (uint32_t)LV_GATE_HOOK_AUTH;
        hook.path_class = (uint32_t)LV_HOOK_PATH_SLOW;
        hook.id = "m7v.slow.auth.hook";
        hook.id_hash = lvmps_fnv1a64(hook.id, strlen(hook.id));
        hook.version = 1u;
        hook.ctx = &ac;
        hook.evaluate = auth_hook_eval;
        err = lvmps_gate_add_hook(gate, &hook, &diag);
        if (err != LV_OK) {
            m7v_check(ctx, "A3: gate add slow auth hook", false, "err=%s",
                      m7v_errname(err));
            gate_env_stop(&ge);
            continue;
        }
        fill_versions(&vers, 1);
        err = lvmps_gate_set_versions(gate, &ge.cell, &vers, &diag);
        if (err != LV_OK) {
            m7v_check(ctx, "A3: gate set versions", false, "err=%s", m7v_errname(err));
            gate_env_stop(&ge);
            continue;
        }
        fill_request(gate, &ge, &vers, (uint32_t)LV_MODE_RESTRICTED, &req);
        memset(&tobs, 0, sizeof(tobs));
        memset(&rep, 0, sizeof(rep));
        m7v_trace_reset(g_trace);
        err = lvmps_gate_invoke(gate, &req, target_noop, &tobs, &rep, &diag);
        memset(&gs, 0, sizeof(gs));
        (void)lvmps_gate_stats(gate, &gs);
        if (strict) {
            m7v_check(ctx, "A3: strict-hot rejects slow Python auth hook before any hook (trace=0)",
                      err == LV_E_NOT_READY &&
                          diag.reason == LV_REASON_SLOW_PATH_DISALLOWED &&
                          ac.calls == 0 &&
                          m7v_trace_count(g_trace, "auth_decide") == 0 &&
                          tobs.calls == 0 && gs.admitted == 0u &&
                          gs.slow_hook_calls == 0u,
                      "err=%s reason=%u acalls=%d trace=%d tcalls=%d slow=%llu",
                      m7v_errname(err), (unsigned)diag.reason, ac.calls,
                      m7v_trace_count(g_trace, "auth_decide"), tobs.calls,
                      (unsigned long long)gs.slow_hook_calls);
        } else {
            m7v_check(ctx, "A3 control: non-strict admits with slow Python auth (trace=1)",
                      err == LV_OK && ac.calls == 1 &&
                          m7v_trace_count(g_trace, "auth_decide") == 1 &&
                          tobs.calls == 1 && gs.admitted == 1u &&
                          gs.slow_hook_calls == 1u,
                      "err=%s acalls=%d trace=%d tcalls=%d admitted=%llu slow=%llu",
                      m7v_errname(err), ac.calls,
                      m7v_trace_count(g_trace, "auth_decide"), tobs.calls,
                      (unsigned long long)gs.admitted,
                      (unsigned long long)gs.slow_hook_calls);
        }
        gate_env_stop(&ge);
    }
    (void)lvmps_bridge_python_plugin_unload(p, &diag);
}

/* ---- A4/A5: strict-hot fast hook passes; rejected admission never reaches
 * the Python business target; valid admission invokes it once ---- */
static void scenario_target(m7v_ctx *ctx, lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    lv_bridge_python_plugin_spec sp = biz_spec();
    lv_diag diag;
    lv_err err;

    knob_clear_all();
    memset(&diag, 0, sizeof(diag));
    err = lvmps_bridge_python_plugin_load(ops, &sp, &p, &diag);
    m7v_check(ctx, "A4/A5: load python business target plugin", err == LV_OK && p != NULL,
              "err=%s", m7v_errname(err));
    if (p == NULL) {
        return;
    }
    {
        gate_env ge;
        lv_gate_config gcfg;
        lv_gate *gate = NULL;
        lv_gate_hook hook;
        fast_hook_ctx fc;
        lv_gate_versions vers;
        lv_gate_request req;
        lv_finish_report rep;
        lv_gate_stats gs;
        uint64_t cb_before = 0u;
        biz_target_ctx bt;
        target_obs tobs;

        err = gate_env_start(&ge);
        if (err != LV_OK) {
            m7v_check(ctx, "A4: gate env start", false, "err=%s", m7v_errname(err));
            (void)lvmps_bridge_python_plugin_unload(p, &diag);
            return;
        }
        memset(&gcfg, 0, sizeof(gcfg));
        gcfg.arena = ge.arena;
        gcfg.handles = ge.handles;
        gcfg.cells = ge.cells;
        gcfg.faults = ge.faults;
        gcfg.issuance_domain = 0x7777u;
        gcfg.max_hooks = 4u;
        gcfg.max_tickets = 16u;
        gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
        gcfg.flags = (uint32_t)LV_GATE_FLAG_STRICT_HOT;
        err = lvmps_gate_create(&gcfg, &gate);
        m7v_check(ctx, "A4: strict-hot gate create", err == LV_OK, "err=%s",
                  m7v_errname(err));
        if (err != LV_OK) {
            gate_env_stop(&ge);
            (void)lvmps_bridge_python_plugin_unload(p, &diag);
            return;
        }
        memset(&fc, 0, sizeof(fc));
        memset(&hook, 0, sizeof(hook));
        hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
        hook.kind = (uint32_t)LV_GATE_HOOK_CHECK;
        hook.path_class = (uint32_t)LV_HOOK_PATH_FAST;
        hook.id = "m7v.fast.checker.hook";
        hook.id_hash = lvmps_fnv1a64(hook.id, strlen(hook.id));
        hook.version = 1u;
        hook.ctx = &fc;
        hook.evaluate = fast_checker_eval;
        err = lvmps_gate_add_hook(gate, &hook, &diag);
        m7v_check(ctx, "A4: add fast C hook", err == LV_OK, "err=%s", m7v_errname(err));
        fill_versions(&vers, 0);
        err = lvmps_gate_set_versions(gate, &ge.cell, &vers, &diag);
        m7v_check(ctx, "A4: set versions", err == LV_OK, "err=%s", m7v_errname(err));

        /* A4: fast hook under strict-hot admits; no Python call. */
        fill_request(gate, &ge, &vers, (uint32_t)LV_MODE_RESTRICTED, &req);
        memset(&tobs, 0, sizeof(tobs));
        memset(&rep, 0, sizeof(rep));
        m7v_trace_reset(g_trace);
        err = lvmps_gate_invoke(gate, &req, target_noop, &tobs, &rep, &diag);
        memset(&gs, 0, sizeof(gs));
        (void)lvmps_gate_stats(gate, &gs);
        m7v_check(ctx, "A4: strict-hot admits with fast C hook (slow_hook_calls=0, Python trace=0)",
                  err == LV_OK && tobs.calls == 1 && fc.calls == 1 &&
                      gs.admitted == 1u && gs.slow_hook_calls == 0u &&
                      m7v_trace_len(g_trace) == 0,
                  "err=%s tcalls=%d fcalls=%d admitted=%llu slow=%llu trace=%d",
                  m7v_errname(err), tobs.calls, fc.calls,
                  (unsigned long long)gs.admitted,
                  (unsigned long long)gs.slow_hook_calls, m7v_trace_len(g_trace));

        cb_before = gs.callbacks_invoked;
        /* A5 negative: mode mismatch rejected before target; Python target not reached. */
        fill_request(gate, &ge, &vers, (uint32_t)LV_MODE_UNRESTRICTED, &req);
        memset(&bt, 0, sizeof(bt));
        memset(&rep, 0, sizeof(rep));
        m7v_trace_reset(g_trace);
        err = lvmps_gate_invoke(gate, &req, biz_target_fn, &bt, &rep, &diag);
        memset(&gs, 0, sizeof(gs));
        (void)lvmps_gate_stats(gate, &gs);
        m7v_check(ctx, "A5: rejected admission (mode) never invokes Python business target (trace=0, calls=0, callbacks unchanged)",
                  err == LV_E_OUT_OF_SCOPE &&
                      diag.reason == LV_REASON_MODE_VIOLATION &&
                      bt.calls == 0 && m7v_trace_count(g_trace, "biz_call") == 0 &&
                      gs.callbacks_invoked == cb_before,
                  "err=%s reason=%u tcalls=%d trace=%d callbacks=%llu before=%llu",
                  m7v_errname(err), (unsigned)diag.reason, bt.calls,
                  m7v_trace_count(g_trace, "biz_call"),
                  (unsigned long long)gs.callbacks_invoked,
                  (unsigned long long)cb_before);

        /* A5 control: valid admission invokes Python business target once. */
        fill_request(gate, &ge, &vers, (uint32_t)LV_MODE_RESTRICTED, &req);
        memset(&bt, 0, sizeof(bt));
        bt.p = p;
        bt.last_err = LV_E_INTERNAL;
        memset(&rep, 0, sizeof(rep));
        m7v_trace_reset(g_trace);
        err = lvmps_gate_invoke(gate, &req, biz_target_fn, &bt, &rep, &diag);
        m7v_check(ctx, "A5 control: admitted request invokes Python business target once (counter=2, trace=1)",
                  err == LV_OK && bt.calls == 1 && bt.last_err == LV_OK &&
                      bt.last_got == 2 && rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
                      m7v_trace_count(g_trace, "biz_call") == 1,
                  "err=%s tcalls=%d target_err=%s got=%lld outcome=%u trace=%d",
                  m7v_errname(err), bt.calls, m7v_errname(bt.last_err),
                  (long long)bt.last_got, rep.outcome,
                  m7v_trace_count(g_trace, "biz_call"));
        gate_env_stop(&ge);
    }
    (void)lvmps_bridge_python_plugin_unload(p, &diag);
}

/* ---- B: fork crash isolation ---- */
static void scenario_fork(m7v_ctx *ctx, lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    lv_bridge_python_plugin_spec sp = biz_spec();
    lv_diag diag;
    lv_err err;
    int64_t got = 0;
    pid_t pid;
    int status = 0;

    knob_clear_all();
    memset(&diag, 0, sizeof(diag));
    err = lvmps_bridge_python_plugin_load(ops, &sp, &p, &diag);
    m7v_check(ctx, "B: load business plugin before fork", err == LV_OK && p != NULL,
              "err=%s", m7v_errname(err));
    if (p == NULL) {
        return;
    }
    err = biz_call(p, 5, &got);
    m7v_check(ctx, "B: parent baseline call (+5 -> 5) before fork",
              err == LV_OK && got == 5, "err=%s got=%lld", m7v_errname(err),
              (long long)got);

    knob_set("biz_call_mode", "crash");
    knob_set("biz_call_exit", "9");
    (void)fflush(NULL);
    pid = fork();
    if (pid == 0) {
        /* Child: crash inside the Python business callback via os._exit(9).
         * Inherited interpreter is only used here for the crash observation. */
        int64_t cg = 0;
        (void)biz_call(p, 1, &cg);
        _exit(42); /* must not be reached */
    }
    if (pid < 0) {
        knob_clear_all();
        m7v_check(ctx, "B: fork child", false, "fork failed");
        (void)lvmps_bridge_python_plugin_unload(p, &diag);
        return;
    }
    if (waitpid(pid, &status, 0) != pid) {
        status = -1;
    }
    m7v_check(ctx, "B: child died in Python callback with expected exit code 9 (process boundary)",
              status > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 9,
              "status=0x%x exited=%d code=%d", status, WIFEXITED(status) ? 1 : 0,
              WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    knob_clear_all();
    m7v_trace_reset(g_trace);
    got = 0;
    err = biz_call(p, 1, &got);
    m7v_check(ctx, "B: parent bridge session/plugin still usable after child crash (+1 -> 6)",
              err == LV_OK && got == 6 && m7v_trace_count(g_trace, "biz_call") == 1,
              "err=%s got=%lld trace=%d", m7v_errname(err), (long long)got,
              m7v_trace_count(g_trace, "biz_call"));
    {
        lv_bridge_stats st;
        lv_err se = lvmps_bridge_session_stats(ops, &st);
        m7v_check(ctx, "B: parent stats clean after child crash (inflight=0, outstanding=0)",
                  se == LV_OK && st.inflight == 0u && st.outstanding_handles == 0u,
                  "inflight=%u outstanding=%u", st.inflight, st.outstanding_handles);
    }
    {
        uint8_t out[32];
        lv_bridge_result res;
        char entry[512];
        m7v_buf ab;
        uint8_t arg[16];

        m7v_buf_init(&ab, arg, sizeof(arg));
        m7v_put_int(&ab, 7);
        (void)snprintf(entry, sizeof(entry), "call:m7v_py_calls:echo");
        memset(out, 0, sizeof(out));
        err = m7v_invoke(ops, &res, out, sizeof(out), entry, arg, ab.len, 0u,
                         (uint32_t)LV_MODE_RESTRICTED, NULL);
        m7v_check(ctx, "B: parent raw Python invoke still works after child crash",
                  err == LV_OK && res.out.len == ab.len &&
                      memcmp(out, arg, ab.len) == 0,
                  "err=%s len=%zu", m7v_errname(err), res.out.len);
    }
    err = lvmps_bridge_python_plugin_unload(p, &diag);
    m7v_check(ctx, "B: parent unload after child crash", err == LV_OK, "err=%s",
              m7v_errname(err));
}

int main(void)
{
    m7v_ctx ctx;
    lv_bridge_ops *ops = NULL;
    lv_err err;

    m7v_init(&ctx, "M7-P09", "real-abi");
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7v-p09-%ld.trace", (long)getpid());
    (void)snprintf(g_knob, sizeof(g_knob), "/var/tmp/m7v-p09-%ld.knob", (long)getpid());
    m7v_trace_reset(g_trace);
    m7v_knob_clear(g_knob);
    m7v_probe_env(g_trace, g_knob);

    err = lvmps_bridge_python_session_open(&ops);
    if (err == LV_OK) {
        err = ops->init(ops->ctx);
    }
    m7v_check(&ctx, "session init", err == LV_OK && ops != NULL, "err=%s",
              m7v_errname(err));
    if (ops == NULL || err != LV_OK) {
        return 1;
    }

    scenario_checker(&ctx, ops);
    scenario_auth(&ctx, ops);
    scenario_target(&ctx, ops);
    scenario_fork(&ctx, ops);

    err = ops->fini(ops->ctx);
    m7v_check(&ctx, "session fini", err == LV_OK, "err=%s", m7v_errname(err));
    (void)lvmps_bridge_python_session_close(ops);
    (void)unlink(g_trace);
    (void)unlink(g_knob);
    return m7v_finish(&ctx);
}

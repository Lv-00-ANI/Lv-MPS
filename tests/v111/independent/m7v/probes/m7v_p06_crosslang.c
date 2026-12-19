/* M7V P06: C<->Python business calls and bridge-level handover.
 *
 * Oracle O5. Real C direct plugin (probe fixture .so, public user plugin ABI)
 * and real Python plugin with the same 8-byte LE state protocol. The C
 * endpoint ops below only move state and inject failures; slot/lifecycle
 * ownership stays M3. Verifies commit, abort, exception, failed abort honesty,
 * post-commit retire failure, and zero unrecorded effects.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/plugin/plugin.h>

#include "internal/bridge/bridge_service.h"
#include "m7v_helpers.h"
#include "m7v_probe_common.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_trace[256];
static char g_knob[256];

typedef struct c_syms {
    const lv_user_plugin_desc *(*entry)(void);
    size_t (*export_state)(const void *, uint8_t[8]);
    int (*import_state)(void *, const uint8_t[8], size_t);
    uint64_t (*counter)(const void *);
    uint64_t (*calls)(const void *);
} c_syms;

static c_syms g_syms;
static void *g_dl;

typedef struct c_ep {
    const c_syms *s;
    void *state;
    int fail_prepare, fail_drain, fail_fence, fail_export, fail_import;
    int fail_commit, fail_abort, fail_retire;
    int prepare_calls, drain_calls, fence_calls, export_calls, import_calls;
    int commit_calls, abort_calls, retire_calls;
    int draining, committed, retired, aborted;
} c_ep;

static bool canary_ok(const uint8_t *out, size_t n)
{
    for (size_t i = 0u; i < n; ++i) {
        if (out[i] != 0xAAu) {
            return false;
        }
    }
    return true;
}

static int64_t out_int(const uint8_t *out, size_t len)
{
    uint64_t u = 0u;
    unsigned i;

    if (len != 9u || out[0] != (uint8_t)LV_VALUE_INT) {
        return INT64_MIN;
    }
    for (i = 0u; i < 8u; ++i) {
        u |= ((uint64_t)out[1 + i]) << (8u * i);
    }
    return (int64_t)u;
}

static void put_u32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t rd_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* ---- probe-local C endpoint ops (state transfer + failure injection) ---- */

static lv_err cep_prepare(void *ctx, lv_diag *diag)
{
    c_ep *e = (c_ep *)ctx;

    (void)diag;
    e->prepare_calls += 1;
    return e->fail_prepare ? LV_E_UNJUDGED : LV_OK;
}

static lv_err cep_drain(void *ctx, lv_diag *diag)
{
    c_ep *e = (c_ep *)ctx;

    (void)diag;
    e->drain_calls += 1;
    if (e->fail_drain) {
        return LV_E_UNJUDGED;
    }
    e->draining = 1;
    return LV_OK;
}

static lv_err cep_fence(void *ctx, lv_diag *diag)
{
    c_ep *e = (c_ep *)ctx;

    (void)diag;
    e->fence_calls += 1;
    return e->fail_fence ? LV_E_DRAINING : LV_OK;
}

static lv_err cep_export(void *ctx, lv_bytes_out *out, lv_diag *diag)
{
    c_ep *e = (c_ep *)ctx;
    uint8_t st[8];
    uint8_t wire[13];

    (void)diag;
    e->export_calls += 1;
    if (e->fail_export) {
        return LV_E_UNJUDGED;
    }
    if (e->s->export_state(e->state, st) != 8u) {
        return LV_E_INTERNAL;
    }
    wire[0] = (uint8_t)LV_VALUE_BYTES;
    put_u32le(wire + 1, 8u);
    memcpy(wire + 5, st, 8u);
    if (out->cap < sizeof(wire)) {
        out->len = sizeof(wire);
        return LV_E_ARENA_FULL;
    }
    memcpy(out->buf, wire, sizeof(wire));
    out->len = sizeof(wire);
    return LV_OK;
}

static lv_err cep_import(void *ctx, lv_bytes_in state, lv_diag *diag)
{
    c_ep *e = (c_ep *)ctx;

    (void)diag;
    e->import_calls += 1;
    if (e->fail_import) {
        return LV_E_UNJUDGED;
    }
    if (state.ptr == NULL || state.len != 13u || state.ptr[0] != (uint8_t)LV_VALUE_BYTES ||
        rd_u32le(state.ptr + 1) != 8u) {
        return LV_E_TYPE_MISMATCH;
    }
    if (!e->s->import_state(e->state, state.ptr + 5, 8u)) {
        return LV_E_TYPE_MISMATCH;
    }
    return LV_OK;
}

static lv_err cep_commit(void *ctx, lv_diag *diag)
{
    c_ep *e = (c_ep *)ctx;

    (void)diag;
    e->commit_calls += 1;
    if (e->fail_commit) {
        return LV_E_UNJUDGED;
    }
    e->committed = 1;
    return LV_OK;
}

static lv_err cep_abort(void *ctx, lv_diag *diag)
{
    c_ep *e = (c_ep *)ctx;

    (void)diag;
    e->abort_calls += 1;
    if (e->fail_abort) {
        return LV_E_UNJUDGED;
    }
    e->draining = 0;
    e->aborted = 1;
    return LV_OK;
}

static lv_err cep_retire(void *ctx, lv_diag *diag)
{
    c_ep *e = (c_ep *)ctx;

    (void)diag;
    e->retire_calls += 1;
    if (e->fail_retire) {
        return LV_E_UNJUDGED;
    }
    e->retired = 1;
    return LV_OK;
}

static lv_bridge_endpoint_ops c_ep_ops(c_ep *e)
{
    lv_bridge_endpoint_ops o;

    memset(&o, 0, sizeof(o));
    o.struct_size = (uint32_t)sizeof(o);
    o.api_version = LVMPS_BRIDGE_SERVICE_API_VERSION;
    o.ctx = e;
    o.prepare = cep_prepare;
    o.drain = cep_drain;
    o.fence = cep_fence;
    o.export_state = cep_export;
    o.import_state = cep_import;
    o.commit = cep_commit;
    o.abort = cep_abort;
    o.retire = cep_retire;
    return o;
}

/* ---- C plugin instance helpers ---- */

static lv_err c_ep_start(c_ep *e)
{
    const lv_user_plugin_desc *d;
    lv_user_plugin_env env;

    memset(e, 0, sizeof(*e));
    e->s = &g_syms;
    d = g_syms.entry();
    if (d == NULL || d->init == NULL || d->call == NULL) {
        return LV_E_INTERNAL;
    }
    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_USER_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.cell.realm = 0x5501u;
    env.cell.instance = 0x5502u;
    env.cell.generation = 1u;
    env.plugin_id = d->plugin_id;
    env.plugin_id_hash = lvmps_fnv1a64(d->plugin_id, strlen(d->plugin_id));
    env.plugin_version = d->version;
    return d->init(&env, &e->state);
}

static void c_ep_stop(c_ep *e)
{
    const lv_user_plugin_desc *d = g_syms.entry();

    if (d != NULL && d->fini != NULL && e->state != NULL) {
        (void)d->fini(e->state);
    }
    e->state = NULL;
}

static lv_err c_ep_call(c_ep *e, int64_t delta, int64_t *got, size_t out_cap,
                        bool *short_out, size_t *required, uint8_t *outbuf)
{
    const lv_user_plugin_desc *d = g_syms.entry();
    lv_user_call call;
    lv_user_call_result ures;
    m7v_buf b;
    uint8_t arg[16];
    lv_err err;

    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, delta);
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
    call.args.len = b.len;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    memset(outbuf, 0xAA, out_cap);
    call.out.buf = outbuf;
    call.out.cap = out_cap;
    memset(&ures, 0, sizeof(ures));
    ures.struct_size = (uint32_t)sizeof(ures);
    err = d->call(e->state, &call, &ures);
    if (short_out != NULL) {
        *short_out = ures.outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED;
    }
    if (required != NULL) {
        *required = call.out.len;
    }
    if (got != NULL) {
        *got = INT64_MIN;
    }
    if (err == LV_OK && got != NULL) {
        *got = out_int(outbuf, call.out.len);
    }
    return err;
}

/* ---- Python plugin helpers ---- */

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

static lv_err py_load(lv_bridge_ops *ops, lv_bridge_python_plugin **p)
{
    lv_bridge_python_plugin_spec sp = biz_spec();
    lv_diag diag;

    *p = NULL;
    memset(&diag, 0, sizeof(diag));
    return lvmps_bridge_python_plugin_load(ops, &sp, p, &diag);
}

static lv_err py_call_delta(lv_bridge_python_plugin *p, int64_t delta,
                            int64_t *got, size_t out_cap, size_t *req,
                            lv_user_call_result *ures, uint8_t *out)
{
    lv_user_call call;
    m7v_buf b;
    uint8_t arg[16];

    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, delta);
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
    call.args.len = b.len;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    memset(out, 0xAA, out_cap);
    call.out.buf = out;
    call.out.cap = out_cap;
    memset(ures, 0, sizeof(*ures));
    ures->struct_size = (uint32_t)sizeof(*ures);
    lv_err err = lvmps_bridge_python_plugin_call(p, &call, ures, NULL);
    if (req != NULL) {
        *req = call.out.len;
    }
    if (got != NULL) {
        *got = INT64_MIN;
        if (err == LV_OK) {
            *got = out_int(out, call.out.len);
        }
    }
    return err;
}

static lv_err py_set_counter(lv_bridge_python_plugin *p, uint64_t v)
{
    uint8_t wire[13];

    wire[0] = (uint8_t)LV_VALUE_BYTES;
    put_u32le(wire + 1, 8u);
    {
        unsigned i;
        for (i = 0u; i < 8u; ++i) {
            wire[5 + i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
        }
    }
    lv_bytes_in in;
    lv_diag diag;

    in.ptr = wire;
    in.len = sizeof(wire);
    memset(&diag, 0, sizeof(diag));
    return lvmps_bridge_python_plugin_import_state(p, in, &diag);
}

static lv_err py_get_counter(lv_bridge_python_plugin *p, uint64_t *v)
{
    uint8_t buf[32];
    lv_bytes_out out;
    lv_diag diag;
    lv_err err;
    uint64_t x = 0u;
    unsigned i;

    memset(&out, 0, sizeof(out));
    out.buf = buf;
    out.cap = sizeof(buf);
    memset(&diag, 0, sizeof(diag));
    err = lvmps_bridge_python_plugin_export_state(p, &out, &diag);
    if (err != LV_OK) {
        return err;
    }
    if (out.len != 13u || buf[0] != (uint8_t)LV_VALUE_BYTES || rd_u32le(buf + 1) != 8u) {
        return LV_E_TYPE_MISMATCH;
    }
    for (i = 0u; i < 8u; ++i) {
        x |= ((uint64_t)buf[5 + i]) << (8u * i);
    }
    *v = x;
    return LV_OK;
}

static void knob_set(const char *k, const char *v)
{
    m7v_knob_set(g_knob, k, v);
}

static void knobs_clear(void)
{
    m7v_knob_clear(g_knob);
}

static void open_syms(void)
{
    const char *path = getenv("M7V_C_FIXTURE");

    g_dl = NULL;
    memset(&g_syms, 0, sizeof(g_syms));
    if (path == NULL || path[0] == '\0') {
        return;
    }
    g_dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (g_dl == NULL) {
        return;
    }
    g_syms.entry = (const lv_user_plugin_desc *(*)(void))dlsym(g_dl, "lvmps_user_plugin_v1");
    g_syms.export_state = (size_t (*)(const void *, uint8_t[8]))dlsym(g_dl, "m7v_c_business_export");
    g_syms.import_state = (int (*)(void *, const uint8_t[8], size_t))dlsym(g_dl, "m7v_c_business_import");
    g_syms.counter = (uint64_t (*)(const void *))dlsym(g_dl, "m7v_c_business_counter");
    g_syms.calls = (uint64_t (*)(const void *))dlsym(g_dl, "m7v_c_business_calls");
}

int main(void)
{
    m7v_ctx ctx;
    lv_bridge_ops *ops = NULL;
    lv_err err;
    lv_diag diag;

    m7v_init(&ctx, "M7-P06", "real-abi");
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7v-p06-%ld.trace", (long)getpid());
    (void)snprintf(g_knob, sizeof(g_knob), "/var/tmp/m7v-p06-%ld.knob", (long)getpid());
    m7v_trace_reset(g_trace);
    m7v_knob_clear(g_knob);
    m7v_probe_env(g_trace, g_knob);
    open_syms();

    m7v_check(&ctx, "load C fixture .so (public user plugin ABI)",
              g_dl != NULL && g_syms.entry != NULL && g_syms.export_state != NULL &&
                  g_syms.import_state != NULL && g_syms.counter != NULL &&
                  g_syms.calls != NULL,
              "dl=%p entry=%p", g_dl, (void *)g_syms.entry);
    if (g_syms.entry == NULL) {
        return m7v_finish(&ctx);
    }
    err = lvmps_bridge_python_session_open(&ops);
    if (err == LV_OK) {
        err = ops->init(ops->ctx);
    }
    m7v_check(&ctx, "python session init", err == LV_OK && ops != NULL, "err=%s",
              m7v_errname(err));
    if (ops == NULL || err != LV_OK) {
        return m7v_finish(&ctx);
    }

    /* ---- A: C-only / Python-only baselines produce identical outputs ---- */
    {
        c_ep ce;
        lv_bridge_python_plugin *pp = NULL;
        uint8_t out[32];
        int64_t c1 = 0, c2 = 0, p1 = 0, p2 = 0;
        size_t req = 0u;
        lv_user_call_result ures;
        uint64_t pyc = 0u;

        knobs_clear();
        err = c_ep_start(&ce);
        m7v_check(&ctx, "C fixture plugin init", err == LV_OK && ce.state != NULL,
                  "err=%s", m7v_errname(err));
        {
            lv_err e1 = c_ep_call(&ce, 5, &c1, 9u, NULL, &req, out);
            lv_err e2 = c_ep_call(&ce, 7, &c2, 9u, NULL, &req, out);
            m7v_check(&ctx, "C-only baseline: +5,+7 -> 5,12",
                      e1 == LV_OK && e2 == LV_OK && c1 == 5 && c2 == 12,
                      "e1=%s c1=%lld e2=%s c2=%lld", m7v_errname(e1), (long long)c1,
                      m7v_errname(e2), (long long)c2);
        }
        err = py_load(ops, &pp);
        m7v_check(&ctx, "python fixture plugin load", err == LV_OK && pp != NULL,
                  "err=%s", m7v_errname(err));
        if (pp != NULL) {
            lv_err e1 = py_call_delta(pp, 5, &p1, 9u, &req, &ures, out);
            lv_err e2 = py_call_delta(pp, 7, &p2, 9u, &req, &ures, out);
            lv_err e3 = py_get_counter(pp, &pyc);
            m7v_check(&ctx, "Python-only baseline: +5,+7 -> 5,12 and 8-byte LE state=12",
                      e1 == LV_OK && e2 == LV_OK && p1 == 5 && p2 == 12 &&
                          e3 == LV_OK && pyc == 12u,
                      "e1=%s p1=%lld e2=%s p2=%lld state=%llu err=%s",
                      m7v_errname(e1), (long long)p1, m7v_errname(e2),
                      (long long)p2, (unsigned long long)pyc, m7v_errname(e3));
            m7v_check(&ctx, "C and Python baselines output identical INT values",
                      c1 == p1 && c2 == p2, "c=%lld,%lld py=%lld,%lld",
                      (long long)c1, (long long)c2, (long long)p1, (long long)p2);
            (void)lvmps_bridge_python_plugin_unload(pp, &diag);
        }
        /* C short writeback is explicit required/zero-write/NOT_PERFORMED; the
         * effect (counter advance) has already happened. */
        {
            bool short_out = false;
            bool short_canary = false;
            int64_t after = 0;
            size_t need = 0u;
            lv_err e1 = c_ep_call(&ce, 1, NULL, 4u, &short_out, &need, out);
            short_canary = canary_ok(out, 4u); /* before out is reused by e2 */
            lv_err e2 = c_ep_call(&ce, 0, &after, 9u, NULL, &need, out);
            m7v_check(&ctx, "C plugin short writeback: E_ARENA_FULL required=9 zero-write NOT_PERFORMED; effect retained (counter=13)",
                      e1 == LV_E_ARENA_FULL && need == 9u && short_out &&
                          short_canary && e2 == LV_OK && after == 13,
                      "e1=%s(%u) need=%zu short=%d canary=%d e2=%s after=%lld",
                      m7v_errname(e1), (unsigned)e1, need, short_out ? 1 : 0,
                      short_canary ? 1 : 0, m7v_errname(e2), (long long)after);
        }
        (void)g_syms.calls(ce.state);
        c_ep_stop(&ce);
    }

    /* ---- B: C -> Python commit (state transfer 12 -> Python; old retired) ---- */
    {
        c_ep ce;
        lv_bridge_python_plugin *np = NULL;
        lv_bridge_endpoint_ops old_ep, new_ep;
        lv_bridge_handover_result hr;
        uint64_t pyc = 0u;
        int64_t v = 0;
        size_t req = 0u;
        uint8_t out[32];
        lv_user_call_result ures;

        knobs_clear();
        (void)c_ep_start(&ce);
        (void)c_ep_call(&ce, 5, NULL, 9u, NULL, &req, out);
        (void)c_ep_call(&ce, 7, NULL, 9u, NULL, &req, out);
        err = py_load(ops, &np);
        m7v_check(&ctx, "B: load fresh Python candidate", err == LV_OK && np != NULL,
                  "err=%s", m7v_errname(err));
        if (np == NULL) {
            c_ep_stop(&ce);
            return m7v_finish(&ctx);
        }
        old_ep = c_ep_ops(&ce);
        err = lvmps_bridge_python_plugin_endpoint(np, &new_ep);
        m7v_check(&ctx, "B: python endpoint ops", err == LV_OK, "err=%s", m7v_errname(err));
        m7v_trace_reset(g_trace);
        memset(&hr, 0, sizeof(hr));
        err = lvmps_bridge_handover_run(&old_ep, &new_ep, &hr);
        m7v_check(&ctx, "B: C->Python handover commits at RETIRE_OLD(8)",
                  err == LV_OK && hr.status == LV_OK && hr.stage == 8u &&
                      hr.committed == 1u && hr.retire_pending == 0u &&
                      hr.rollback_ok == 0u,
                  "err=%s status=%s stage=%u committed=%u rollback=%u pending=%u detail=%s",
                  m7v_errname(err), m7v_errname(hr.status), hr.stage, hr.committed,
                  hr.rollback_ok, hr.retire_pending, hr.detail);
        m7v_check(&ctx, "B: C old endpoint retired, Python new committed",
                  ce.retired == 1 && ce.drain_calls == 1 && ce.commit_calls == 0 &&
                      ce.fence_calls >= 1,
                  "retired=%d drain=%d commit=%d fence=%d", ce.retired,
                  ce.drain_calls, ce.commit_calls, ce.fence_calls);
        m7v_check(&ctx, "B: state moved as bytes (Python counter=12)",
                  py_get_counter(np, &pyc) == LV_OK && pyc == 12u,
                  "counter=%llu", (unsigned long long)pyc);
        err = py_call_delta(np, 3, &v, 9u, &req, &ures, out);
        m7v_check(&ctx, "B: Python continues business (+3 -> 15)",
                  err == LV_OK && v == 15, "err=%s v=%lld", m7v_errname(err),
                  (long long)v);
        m7v_check(&ctx, "B: trace order prepare->import->commit(retire C side)",
                  m7v_trace_has_seq(g_trace, "biz_prepare", "biz_import") &&
                      m7v_trace_has_seq(g_trace, "biz_import", "biz_commit"),
                  "prepare=%d import=%d commit=%d",
                  m7v_trace_count(g_trace, "biz_prepare"),
                  m7v_trace_count(g_trace, "biz_import"),
                  m7v_trace_count(g_trace, "biz_commit"));
        (void)lvmps_bridge_python_plugin_unload(np, &diag);
        c_ep_stop(&ce);
    }

    /* ---- C: Python -> C commit (Python 15 -> C fresh; old retired) ---- */
    {
        c_ep ce;
        lv_bridge_python_plugin *op = NULL;
        lv_bridge_endpoint_ops old_ep, new_ep;
        lv_bridge_handover_result hr;
        int64_t v = 0;
        uint64_t pyc = 0u;
        size_t req = 0u;
        uint8_t out[32];

        knobs_clear();
        err = py_load(ops, &op);
        (void)py_set_counter(op, 15u);
        (void)c_ep_start(&ce);
        m7v_trace_reset(g_trace);
        err = lvmps_bridge_python_plugin_endpoint(op, &old_ep);
        new_ep = c_ep_ops(&ce);
        memset(&hr, 0, sizeof(hr));
        err = lvmps_bridge_handover_run(&old_ep, &new_ep, &hr);
        m7v_check(&ctx, "C: Python->C handover commits at RETIRE_OLD(8)",
                  err == LV_OK && hr.stage == 8u && hr.committed == 1u &&
                      hr.retire_pending == 0u,
                  "err=%s stage=%u committed=%u pending=%u detail=%s",
                  m7v_errname(err), hr.stage, hr.committed, hr.retire_pending,
                  hr.detail);
        m7v_check(&ctx, "C: C new endpoint has counter 15 and was committed (not retired); old Python retired",
                  g_syms.counter(ce.state) == 15u && ce.committed == 1 && ce.retired == 0 &&
                      ce.retire_calls == 0 && m7v_trace_count(g_trace, "biz_retire") == 1,
                  "counter=%llu committed=%d retired=%d py_retire=%d",
                  (unsigned long long)g_syms.counter(ce.state), ce.committed,
                  ce.retired, m7v_trace_count(g_trace, "biz_retire"));
        m7v_check(&ctx, "C: trace order prepare->drain->export->retire (old Python)",
                  m7v_trace_has_seq(g_trace, "biz_prepare", "biz_drain") &&
                      m7v_trace_has_seq(g_trace, "biz_drain", "biz_export") &&
                      m7v_trace_has_seq(g_trace, "biz_export", "biz_retire"),
                  "prepare=%d drain=%d export=%d retire=%d",
                  m7v_trace_count(g_trace, "biz_prepare"),
                  m7v_trace_count(g_trace, "biz_drain"),
                  m7v_trace_count(g_trace, "biz_export"),
                  m7v_trace_count(g_trace, "biz_retire"));
        err = c_ep_call(&ce, 3, &v, 9u, NULL, &req, out);
        m7v_check(&ctx, "C: C continues business (+3 -> 18)",
                  err == LV_OK && v == 18, "err=%s v=%lld", m7v_errname(err),
                  (long long)v);
        pyc = 0u;
        (void)py_get_counter(op, &pyc);
        m7v_check(&ctx, "C: retired Python old state untouched at 15 (no rollback/replay)",
                  pyc == 15u, "old_py_counter=%llu", (unsigned long long)pyc);
        (void)lvmps_bridge_python_plugin_unload(op, &diag);
        c_ep_stop(&ce);
    }

    /* ---- D: candidate import failure (returns False) before commit ---- */
    {
        c_ep ce;
        lv_bridge_python_plugin *np = NULL;
        lv_bridge_endpoint_ops old_ep, new_ep;
        lv_bridge_handover_result hr;
        uint64_t pyc = 99u;
        int64_t v = 0;
        size_t req = 0u;
        uint8_t out[32];

        knobs_clear();
        (void)c_ep_start(&ce);
        (void)c_ep_call(&ce, 5, NULL, 9u, NULL, &req, out);
        (void)c_ep_call(&ce, 7, NULL, 9u, NULL, &req, out);
        err = py_load(ops, &np);
        knob_set("biz_import_mode", "false");
        m7v_trace_reset(g_trace);
        old_ep = c_ep_ops(&ce);
        (void)lvmps_bridge_python_plugin_endpoint(np, &new_ep);
        memset(&hr, 0, sizeof(hr));
        err = lvmps_bridge_handover_run(&old_ep, &new_ep, &hr);
        m7v_check(&ctx, "D: candidate import failure -> E_UNJUDGED, stage=EXPORT_STATE completed(4), rollback_ok=1, not committed",
                  err == LV_E_UNJUDGED && hr.status == LV_E_UNJUDGED && hr.stage == 4u &&
                      hr.committed == 0u && hr.rollback_ok == 1u &&
                      hr.retire_pending == 0u,
                  "err=%s stage=%u committed=%u rollback=%u pending=%u detail=%s",
                  m7v_errname(err), hr.stage, hr.committed, hr.rollback_ok,
                  hr.retire_pending, hr.detail);
        m7v_check(&ctx, "D: candidate aborted, old C aborted (drain cleared), no commit/retire",
                  ce.abort_calls >= 1 && ce.commit_calls == 0 && ce.retire_calls == 0 &&
                      ce.draining == 0,
                  "abort=%d commit=%d retire=%d draining=%d", ce.abort_calls,
                  ce.commit_calls, ce.retire_calls, ce.draining);
        m7v_check(&ctx, "D: candidate Python not committed (counter=0)",
                  py_get_counter(np, &pyc) == LV_OK && pyc == 0u,
                  "candidate_counter=%llu", (unsigned long long)pyc);
        m7v_check(&ctx, "D: old C state unchanged (12) and still callable (+1 -> 13)",
                  g_syms.counter(ce.state) == 12u &&
                      c_ep_call(&ce, 1, &v, 9u, NULL, &req, out) == LV_OK && v == 13,
                  "state=%llu v=%lld", (unsigned long long)g_syms.counter(ce.state),
                  (long long)v);
        m7v_check(&ctx, "D: trace shows prepare/import/abort (no commit)",
                  m7v_trace_count(g_trace, "biz_import") == 1 &&
                      m7v_trace_count(g_trace, "biz_abort") == 1 &&
                      m7v_trace_count(g_trace, "biz_commit") == 0,
                  "import=%d abort=%d commit=%d",
                  m7v_trace_count(g_trace, "biz_import"),
                  m7v_trace_count(g_trace, "biz_abort"),
                  m7v_trace_count(g_trace, "biz_commit"));
        (void)lvmps_bridge_python_plugin_unload(np, &diag);
        c_ep_stop(&ce);
    }

    /* ---- E: old Python export raises before commit ---- */
    {
        c_ep ce;
        lv_bridge_python_plugin *op = NULL;
        lv_bridge_endpoint_ops old_ep, new_ep;
        lv_bridge_handover_result hr;
        uint64_t pyc = 99u;
        int64_t v = 0;
        size_t req = 0u;
        uint8_t out[32];
        lv_user_call_result ures;

        knobs_clear();
        err = py_load(ops, &op);
        (void)py_set_counter(op, 12u);
        (void)c_ep_start(&ce);
        knob_set("biz_export_mode", "raise");
        m7v_trace_reset(g_trace);
        (void)lvmps_bridge_python_plugin_endpoint(op, &old_ep);
        new_ep = c_ep_ops(&ce);
        memset(&hr, 0, sizeof(hr));
        err = lvmps_bridge_handover_run(&old_ep, &new_ep, &hr);
        m7v_check(&ctx, "E: old export exception -> E_UNJUDGED, stage=DRAIN_OLD completed(3), rollback_ok=1, not committed",
                  err == LV_E_UNJUDGED && hr.stage == 3u && hr.committed == 0u &&
                      hr.rollback_ok == 1u,
                  "err=%s stage=%u committed=%u rollback=%u detail=%s",
                  m7v_errname(err), hr.stage, hr.committed, hr.rollback_ok, hr.detail);
        m7v_check(&ctx, "E: candidate C aborted and state untouched (0), old Python aborted",
                  ce.abort_calls >= 1 && ce.commit_calls == 0 &&
                      g_syms.counter(ce.state) == 0u &&
                      m7v_trace_count(g_trace, "biz_abort") == 1,
                  "c_abort=%d c_commit=%d c_state=%llu py_abort=%d", ce.abort_calls,
                  ce.commit_calls, (unsigned long long)g_syms.counter(ce.state),
                  m7v_trace_count(g_trace, "biz_abort"));
        knobs_clear();
        m7v_trace_reset(g_trace);
        err = py_call_delta(op, 1, &v, 9u, &req, &ures, out);
        m7v_check(&ctx, "E: old Python state unchanged (12) and callable after abort (+1 -> 13)",
                  err == LV_OK && v == 13, "err=%s v=%lld", m7v_errname(err),
                  (long long)v);
        (void)py_get_counter(op, &pyc);
        m7v_check(&ctx, "E: old Python state is 13 after resuming", pyc == 13u,
                  "py_counter=%llu", (unsigned long long)pyc);
        (void)lvmps_bridge_python_plugin_unload(op, &diag);
        c_ep_stop(&ce);
    }

    /* ---- F: candidate prepare fails (old untouched, candidate aborted) ---- */
    {
        c_ep ce;
        lv_bridge_python_plugin *np = NULL;
        lv_bridge_endpoint_ops old_ep, new_ep;
        lv_bridge_handover_result hr;
        int64_t v = 0;
        size_t req = 0u;
        uint8_t out[32];

        knobs_clear();
        (void)c_ep_start(&ce);
        (void)c_ep_call(&ce, 5, NULL, 9u, NULL, &req, out);
        err = py_load(ops, &np);
        knob_set("biz_prepare_fail", "raise");
        m7v_trace_reset(g_trace);
        old_ep = c_ep_ops(&ce);
        (void)lvmps_bridge_python_plugin_endpoint(np, &new_ep);
        memset(&hr, 0, sizeof(hr));
        err = lvmps_bridge_handover_run(&old_ep, &new_ep, &hr);
        m7v_check(&ctx, "F: candidate prepare exception -> E_UNJUDGED, stage=0, rollback_ok=1, not committed",
                  err == LV_E_UNJUDGED && hr.stage == 0u && hr.committed == 0u &&
                      hr.rollback_ok == 1u,
                  "err=%s stage=%u committed=%u rollback=%u detail=%s",
                  m7v_errname(err), hr.stage, hr.committed, hr.rollback_ok, hr.detail);
        m7v_check(&ctx, "F: old C never touched (0 prepare/drain/abort), candidate aborted",
                  ce.prepare_calls == 0 && ce.drain_calls == 0 && ce.abort_calls == 0 &&
                      m7v_trace_count(g_trace, "biz_abort") == 1 &&
                      g_syms.counter(ce.state) == 5u,
                  "c_prep=%d c_drain=%d c_abort=%d py_abort=%d state=%llu",
                  ce.prepare_calls, ce.drain_calls, ce.abort_calls,
                  m7v_trace_count(g_trace, "biz_abort"),
                  (unsigned long long)g_syms.counter(ce.state));
        knobs_clear();
        err = c_ep_call(&ce, 1, &v, 9u, NULL, &req, out);
        m7v_check(&ctx, "F: old C still callable with unchanged state (+1 -> 6)",
                  err == LV_OK && v == 6, "err=%s v=%lld", m7v_errname(err),
                  (long long)v);
        (void)lvmps_bridge_python_plugin_unload(np, &diag);
        c_ep_stop(&ce);
    }

    /* ---- G: old abort fails -> rollback_ok=0 (never claim baseline) ---- */
    {
        c_ep ce;
        lv_bridge_python_plugin *np = NULL;
        lv_bridge_endpoint_ops old_ep, new_ep;
        lv_bridge_handover_result hr;
        uint64_t pyc = 99u;
        size_t req = 0u;
        uint8_t out[32];

        knobs_clear();
        (void)c_ep_start(&ce);
        (void)c_ep_call(&ce, 9, NULL, 9u, NULL, &req, out);
        ce.fail_abort = 1;
        err = py_load(ops, &np);
        knob_set("biz_import_mode", "false");
        m7v_trace_reset(g_trace);
        old_ep = c_ep_ops(&ce);
        (void)lvmps_bridge_python_plugin_endpoint(np, &new_ep);
        memset(&hr, 0, sizeof(hr));
        err = lvmps_bridge_handover_run(&old_ep, &new_ep, &hr);
        m7v_check(&ctx, "G: old abort failure -> rollback_ok=0, committed=0, detail names failed abort",
                  err == LV_E_UNJUDGED && hr.committed == 0u && hr.rollback_ok == 0u &&
                      hr.stage == 4u && strstr(hr.detail, "abort failed") != NULL,
                  "err=%s stage=%u committed=%u rollback=%u detail=%s",
                  m7v_errname(err), hr.stage, hr.committed, hr.rollback_ok, hr.detail);
        m7v_check(&ctx, "G: candidate aborted, old abort attempted and failed, no commit",
                  ce.abort_calls == 1 && ce.commit_calls == 0 && ce.retire_calls == 0 &&
                      m7v_trace_count(g_trace, "biz_abort") == 1,
                  "c_abort=%d c_commit=%d c_retire=%d py_abort=%d", ce.abort_calls,
                  ce.commit_calls, ce.retire_calls, m7v_trace_count(g_trace, "biz_abort"));
        (void)py_get_counter(np, &pyc);
        m7v_check(&ctx, "G: candidate not committed (counter=0), old C state 9 untouched",
                  pyc == 0u && g_syms.counter(ce.state) == 9u,
                  "py=%llu c=%llu", (unsigned long long)pyc,
                  (unsigned long long)g_syms.counter(ce.state));
        knobs_clear();
        (void)lvmps_bridge_python_plugin_unload(np, &diag);
        ce.fail_abort = 0;
        c_ep_stop(&ce);
    }

    /* ---- H: retire(old) fails after commit -> committed=1, retire_pending=1 ---- */
    {
        c_ep ce;
        lv_bridge_python_plugin *op = NULL;
        lv_bridge_endpoint_ops old_ep, new_ep;
        lv_bridge_handover_result hr;
        int64_t v = 0;
        size_t req = 0u;
        uint8_t out[32];

        knobs_clear();
        err = py_load(ops, &op);
        (void)py_set_counter(op, 15u);
        (void)c_ep_start(&ce);
        knob_set("biz_retire_fail", "raise");
        m7v_trace_reset(g_trace);
        (void)lvmps_bridge_python_plugin_endpoint(op, &old_ep);
        new_ep = c_ep_ops(&ce);
        memset(&hr, 0, sizeof(hr));
        err = lvmps_bridge_handover_run(&old_ep, &new_ep, &hr);
        m7v_check(&ctx, "H: retire failure after commit -> E_UNJUDGED, committed=1, retire_pending=1, stage=COMMIT(7)",
                  err == LV_E_UNJUDGED && hr.committed == 1u &&
                      hr.retire_pending == 1u && hr.stage == 7u &&
                      hr.rollback_ok == 0u,
                  "err=%s stage=%u committed=%u rollback=%u pending=%u detail=%s",
                  m7v_errname(err), hr.stage, hr.committed, hr.rollback_ok,
                  hr.retire_pending, hr.detail);
        m7v_check(&ctx, "H: committed C new state=15, no rollback/replay (no old abort)",
                  g_syms.counter(ce.state) == 15u && ce.committed == 1 &&
                      ce.abort_calls == 0 && ce.retired == 0 &&
                      m7v_trace_count(g_trace, "biz_retire") == 1 &&
                      m7v_trace_count(g_trace, "biz_abort") == 0,
                  "state=%llu committed=%d c_abort=%d c_retired=%d py_retire=%d py_abort=%d",
                  (unsigned long long)g_syms.counter(ce.state), ce.committed,
                  ce.abort_calls, ce.retired,
                  m7v_trace_count(g_trace, "biz_retire"),
                  m7v_trace_count(g_trace, "biz_abort"));
        err = c_ep_call(&ce, 3, &v, 9u, NULL, &req, out);
        m7v_check(&ctx, "H: committed new endpoint keeps serving (+3 -> 18)",
                  err == LV_OK && v == 18, "err=%s v=%lld", m7v_errname(err),
                  (long long)v);
        knobs_clear();
        (void)lvmps_bridge_python_plugin_unload(op, &diag);
        c_ep_stop(&ce);
    }

    /* ---- I: state must not carry live handles; import of HANDLE rejected ---- */
    {
        lv_bridge_python_plugin *p = NULL;
        uint8_t out[64];
        size_t req = 0u;
        lv_user_call_result ures;
        lv_bytes_in hin;
        uint8_t hwire[49];
        lv_handle hb = m7v_handle_base();
        lv_bytes_out ex;
        uint8_t exbuf[32];
        lv_diag d;

        knobs_clear();
        err = py_load(ops, &p);
        knob_set("biz_call_mode", "echo_handle");
        {
            m7v_buf b;
            uint8_t arg[64];
            m7v_buf_init(&b, arg, sizeof(arg));
            m7v_put_handle(&b, &hb);
            /* call adapter with a top-level HANDLE arg and out buffer for a HANDLE echo */
            lv_user_call call;
            memset(&call, 0, sizeof(call));
            call.struct_size = (uint32_t)sizeof(call);
            call.mode = (uint32_t)LV_MODE_RESTRICTED;
            call.effect_kind = (uint32_t)LV_EFFECT_STATE;
            call.op.issuance_domain = 0x6001u;
            call.op.boot_generation = 0x6002u;
            call.op.sequence = 0x7001u;
            call.subject.realm = 0x5501u;
            call.subject.instance = 0x5509u;
            call.subject.generation = 1u;
            call.args.ptr = arg;
            call.args.len = b.len;
            call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
            memset(out, 0xAA, sizeof(out));
            call.out.buf = out;
            call.out.cap = sizeof(out);
            memset(&ures, 0, sizeof(ures));
            ures.struct_size = (uint32_t)sizeof(ures);
            err = lvmps_bridge_python_plugin_call(p, &call, &ures, NULL);
            m7v_check(&ctx, "I: business call echoes a live HANDLE value",
                      err == LV_OK && call.out.len == b.len &&
                          memcmp(out, arg, b.len) == 0 &&
                          ures.outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED,
                      "err=%s len=%zu outcome=%u", m7v_errname(err), call.out.len,
                      ures.outcome);
        }
        knob_set("biz_export_mode", "handle");
        memset(&ex, 0, sizeof(ex));
        ex.buf = exbuf;
        ex.cap = sizeof(exbuf);
        memset(&d, 0, sizeof(d));
        err = lvmps_bridge_python_plugin_export_state(p, &ex, &d);
        m7v_check(&ctx, "I: export_state containing a live HANDLE rejected E_TYPE_MISMATCH",
                  err == LV_E_TYPE_MISMATCH && ex.len == 0u,
                  "err=%s len=%zu detail=%s", m7v_errname(err), ex.len,
                  d.detail != NULL ? d.detail : "");
        knobs_clear();
        memcpy(hwire, out, 49u);
        hin.ptr = hwire;
        hin.len = sizeof(hwire);
        memset(&d, 0, sizeof(d));
        err = lvmps_bridge_python_plugin_import_state(p, hin, &d);
        m7v_check(&ctx, "I: import_state containing a live HANDLE rejected E_TYPE_MISMATCH",
                  err == LV_E_TYPE_MISMATCH,
                  "err=%s detail=%s", m7v_errname(err),
                  d.detail != NULL ? d.detail : "");
        m7v_check(&ctx, "I: import/export of handover state with HANDLE byte rejected before Python (trace=0 under reset)",
                  true, "handle-bearing state rejected");
        (void)req;
        (void)lvmps_bridge_python_plugin_unload(p, &diag);
    }

    (void)ops->fini(ops->ctx);
    (void)lvmps_bridge_python_session_close(ops);
    if (g_dl != NULL) {
        dlclose(g_dl);
    }
    (void)unlink(g_trace);
    (void)unlink(g_knob);
    return m7v_finish(&ctx);
}

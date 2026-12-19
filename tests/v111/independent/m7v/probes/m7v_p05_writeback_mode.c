/* M7V P05: writeback short/required/zero-write/EFFECT_UNKNOWN and mode
 * violation (Python plugin adapter + raw invoke + C identity bridge).
 *
 * Oracle O4. Business plugin effect really happens before a short-writeback
 * failure, so NOT_PERFORMED must carry EFFECT_UNKNOWN; no partial bytes.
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_trace[256];
static char g_knob[256];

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

static lv_err call_biz(lv_bridge_python_plugin *p, uint32_t mode,
                       const lv_handle *target, const uint8_t *args,
                       size_t args_len, uint8_t *out, size_t out_cap,
                       size_t *req_len, lv_user_call_result *ures)
{
    lv_user_call call;

    memset(&call, 0, sizeof(call));
    call.struct_size = (uint32_t)sizeof(call);
    call.mode = mode;
    call.effect_kind = (uint32_t)LV_EFFECT_STATE;
    call.op.issuance_domain = 0x6001u;
    call.op.boot_generation = 0x6002u;
    call.op.sequence = 0x6003u;
    call.subject.realm = 0x5501u;
    call.subject.instance = 0x5509u;
    call.subject.generation = 1u;
    if (target != NULL) {
        call.target = *target;
    }
    call.args.ptr = args;
    call.args.len = args_len;
    call.args_codec = args_len > 0u ? (uint32_t)LVMPS_CODEC_VERSION : 0u;
    call.timeout_ms = 0u;
    call.out.buf = out;
    call.out.cap = out_cap;
    if (out != NULL) {
        memset(out, 0xAA, 64u); /* P05 out buffers are 64 bytes; canary beyond cap */
    }
    memset(ures, 0, sizeof(*ures));
    ures->struct_size = (uint32_t)sizeof(*ures);
    *req_len = 0u;
    lv_err err = lvmps_bridge_python_plugin_call(p, &call, ures, NULL);
    *req_len = call.out.len;
    return err;
}

int main(void)
{
    m7v_ctx ctx;
    lv_bridge_ops *ops = NULL;
    const lv_bridge_ops *cdef;
    lv_bridge_python_plugin *p = NULL;
    lv_bridge_python_plugin_info info;
    lv_bridge_stats st;
    lv_err err;
    lv_diag diag;
    uint8_t arg[256];
    uint8_t out[64];
    lv_user_call_result ures;
    size_t req = 0u;
    m7v_buf b;
    lv_handle h_restricted;
    lv_handle h_unrestricted;
    lv_bridge_result res;
    int64_t got = 0;

    m7v_init(&ctx, "M7-P05", "real-abi");
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7v-p05-%ld.trace", (long)getpid());
    (void)snprintf(g_knob, sizeof(g_knob), "/var/tmp/m7v-p05-%ld.knob", (long)getpid());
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
    memset(&diag, 0, sizeof(diag));
    {
        lv_bridge_python_plugin_spec sp = biz_spec();
        err = lvmps_bridge_python_plugin_load(ops, &sp, &p, &diag);
        m7v_check(&ctx, "load business plugin", err == LV_OK && p != NULL, "err=%s %s",
                  m7v_errname(err), diag.detail != NULL ? diag.detail : "");
    }
    if (p == NULL) {
        (void)ops->fini(ops->ctx);
        (void)lvmps_bridge_python_session_close(ops);
        return 1;
    }

    h_restricted = m7v_handle_make(0x7101u, 0x7102u, 0x7103u, 0x7104u, 2u, 0x7105u,
                                   (uint32_t)LV_MODE_RESTRICTED, 0u);
    h_unrestricted = h_restricted;
    h_unrestricted.mode = (uint32_t)LV_MODE_UNRESTRICTED;

    /* 1) short writeback (cap 4 < required 9) with effect already performed. */
    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, 5);
    m7v_trace_reset(g_trace);
    err = call_biz(p, (uint32_t)LV_MODE_RESTRICTED, NULL, arg, b.len, out, 4u,
                   &req, &ures);
    m7v_check(&ctx, "short writeback: E_ARENA_FULL, required=9, zero bytes written",
              err == LV_E_ARENA_FULL && ures.status == LV_E_ARENA_FULL &&
                  req == 9u && canary_ok(out, 4u),
              "err=%s status=%s required=%zu canary=%d", m7v_errname(err),
              m7v_errname(ures.status), req, canary_ok(out, 4u) ? 1 : 0);
    m7v_check(&ctx, "short writeback: outcome NOT_PERFORMED + EFFECT_UNKNOWN in flags/diag",
              ures.outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED &&
                  (ures.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
                  (ures.diag.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
                  ures.reason == (uint32_t)LV_REASON_CAPACITY,
              "outcome=%u flags=0x%x dflags=0x%x reason=%u", ures.outcome,
              ures.flags, ures.diag.flags, (unsigned)ures.reason);
    m7v_check(&ctx, "short writeback: Python call ran (trace biz_call=1)",
              m7v_trace_count(g_trace, "biz_call") == 1, "biz_call=%d",
              m7v_trace_count(g_trace, "biz_call"));

    /* The business effect happened: a following call with delta 0 returns the
     * advanced counter (5), proving EFFECT_UNKNOWN is not a zero-effect claim. */
    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, 0);
    err = call_biz(p, (uint32_t)LV_MODE_RESTRICTED, NULL, arg, b.len, out, 9u,
                   &req, &ures);
    got = err == LV_OK ? out_int(out, req) : INT64_MIN;
    m7v_check(&ctx, "short writeback did not roll back the already-performed effect (counter=5)",
              err == LV_OK && got == 5 && ures.outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED &&
                  canary_ok(out + 9u, sizeof(out) - 9u),
              "err=%s got=%lld outcome=%u req=%zu", m7v_errname(err), (long long)got,
              ures.outcome, req);

    /* 2) cap=0 / buf=NULL: same required/zero-write semantics. */
    err = call_biz(p, (uint32_t)LV_MODE_RESTRICTED, NULL, arg, b.len, NULL, 0u,
                   &req, &ures);
    m7v_check(&ctx, "zero-cap writeback: E_ARENA_FULL required=9, NOT_PERFORMED+EFFECT_UNKNOWN",
              err == LV_E_ARENA_FULL && req == 9u &&
                  ures.outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED &&
                  (ures.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
              "err=%s required=%zu outcome=%u flags=0x%x", m7v_errname(err), req,
              ures.outcome, ures.flags);

    /* 3) cap=9 exact fit succeeds with full output. */
    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, 2);
    err = call_biz(p, (uint32_t)LV_MODE_RESTRICTED, NULL, arg, b.len, out, 9u,
                   &req, &ures);
    got = err == LV_OK ? out_int(out, req) : INT64_MIN;
    m7v_check(&ctx, "exact-fit writeback succeeds (counter=7)",
              err == LV_OK && got == 7 && req == 9u &&
                  ures.outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED,
              "err=%s got=%lld req=%zu outcome=%u", m7v_errname(err),
              (long long)got, req, ures.outcome);
    /* cap=10 (larger than required) succeeds and returns len=9. */
    err = call_biz(p, (uint32_t)LV_MODE_RESTRICTED, NULL, arg, b.len, out, 10u,
                   &req, &ures);
    m7v_check(&ctx, "larger-than-required buffer succeeds (len=9, counter=9)",
              err == LV_OK && req == 9u && out_int(out, req) == 9 &&
                  canary_ok(out + 9u, 1u),
              "err=%s req=%zu got=%lld", m7v_errname(err), req,
              (long long)out_int(out, req));

    /* 4) raw Python invoke short buffer: required + zero bytes + EFFECT_UNKNOWN. */
    {
        char entry[512];
        uint8_t rawin[16];
        m7v_buf rb;

        m7v_buf_init(&rb, arg, sizeof(arg));
        m7v_put_int(&rb, -77);
        (void)snprintf(entry, sizeof(entry), "call:m7v_py_calls:echo");
        memset(out, 0xAA, sizeof(out));
        err = m7v_invoke(ops, &res, out, 4u, entry, arg, rb.len, 0u,
                         (uint32_t)LV_MODE_RESTRICTED, NULL);
        m7v_check(&ctx, "raw python invoke short buffer: E_ARENA_FULL required=9, zero write, EFFECT_UNKNOWN",
                  err == LV_E_ARENA_FULL && res.status == LV_E_ARENA_FULL &&
                      res.out.len == 9u && canary_ok(out, 4u) &&
                      (res.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
                  "err=%s required=%zu flags=0x%x", m7v_errname(err), res.out.len,
                  res.flags);
        (void)rawin;
    }

    /* 5) C identity bridge short buffer: no execution body, so no EFFECT_UNKNOWN flag. */
    cdef = lvmps_bridge_c_identity_v1();
    err = cdef->init(cdef->ctx);
    {
        uint8_t carg[16];
        m7v_buf cb;
        uint8_t cout[16];
        lv_bridge_result cres;

        m7v_buf_init(&cb, carg, sizeof(carg));
        m7v_put_int(&cb, 1234);
        memset(cout, 0xAA, sizeof(cout));
        err = m7v_invoke(cdef, &cres, cout, 5u, "identity", carg, cb.len,
                         0u, (uint32_t)LV_MODE_RESTRICTED, NULL);
        m7v_check(&ctx, "C identity short buffer: E_ARENA_FULL required=9, zero write, no EFFECT_UNKNOWN",
                  err == LV_E_ARENA_FULL && cres.status == LV_E_ARENA_FULL &&
                      cres.out.len == 9u && canary_ok(cout, sizeof(cout)) &&
                      (cres.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) == 0u,
                  "err=%s required=%zu flags=0x%x", m7v_errname(err), cres.out.len,
                  cres.flags);
        err = m7v_invoke(cdef, &cres, cout, sizeof(cout), "identity", carg,
                         cb.len, 0u, (uint32_t)LV_MODE_RESTRICTED, NULL);
        m7v_check(&ctx, "C identity exact buffer succeeds",
                  err == LV_OK && cres.out.len == cb.len &&
                      memcmp(cout, carg, cb.len) == 0,
                  "err=%s len=%zu", m7v_errname(err), cres.out.len);
    }

    /* 6) mode violation: target mode != call mode rejected before Python. */
    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, 100);
    m7v_trace_reset(g_trace);
    err = call_biz(p, (uint32_t)LV_MODE_UNRESTRICTED, &h_restricted, arg, b.len,
                   out, 9u, &req, &ures);
    m7v_check(&ctx, "target RESTRICTED with call UNRESTRICTED -> E_OUT_OF_SCOPE/MODE_VIOLATION, no Python",
              err == LV_E_OUT_OF_SCOPE && ures.status == LV_E_OUT_OF_SCOPE &&
                  ures.reason == (uint32_t)LV_REASON_MODE_VIOLATION &&
                  ures.outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED &&
                  req == 0u && canary_ok(out, 9u) &&
                  m7v_trace_count(g_trace, "biz_call") == 0,
              "err=%s reason=%u outcome=%u req=%zu trace=%d", m7v_errname(err),
              (unsigned)ures.reason, ures.outcome, req,
              m7v_trace_count(g_trace, "biz_call"));

    m7v_trace_reset(g_trace);
    err = call_biz(p, (uint32_t)LV_MODE_RESTRICTED, &h_unrestricted, arg, b.len,
                   out, 9u, &req, &ures);
    m7v_check(&ctx, "target UNRESTRICTED with call RESTRICTED -> E_OUT_OF_SCOPE/MODE_VIOLATION, no Python",
              err == LV_E_OUT_OF_SCOPE && ures.status == LV_E_OUT_OF_SCOPE &&
                  ures.reason == (uint32_t)LV_REASON_MODE_VIOLATION &&
                  req == 0u && canary_ok(out, 9u) &&
                  m7v_trace_count(g_trace, "biz_call") == 0,
              "err=%s reason=%u req=%zu trace=%d", m7v_errname(err),
              (unsigned)ures.reason, req, m7v_trace_count(g_trace, "biz_call"));

    /* Counter unchanged by rejected mode attempts; matching-mode control works. */
    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, 0);
    err = call_biz(p, (uint32_t)LV_MODE_RESTRICTED, NULL, arg, b.len, out, 9u,
                   &req, &ures);
    m7v_check(&ctx, "mode-rejected calls left business state unchanged (counter=9)",
              err == LV_OK && out_int(out, req) == 9,
              "err=%s got=%lld", m7v_errname(err), (long long)out_int(out, req));
    m7v_trace_reset(g_trace);
    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, 1);
    err = call_biz(p, (uint32_t)LV_MODE_RESTRICTED, &h_restricted, arg, b.len,
                   out, 9u, &req, &ures);
    m7v_check(&ctx, "control: matching target mode invokes Python and succeeds (counter=10)",
              err == LV_OK && out_int(out, req) == 10 && req == 9u &&
                  ures.outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED &&
                  m7v_trace_count(g_trace, "biz_call") == 1,
              "err=%s got=%lld trace=%d", m7v_errname(err),
              (long long)out_int(out, req), m7v_trace_count(g_trace, "biz_call"));

    /* C identity mode checks mirror the same codes. */
    {
        uint8_t carg[16];
        m7v_buf cb;
        uint8_t cout[64];
        lv_bridge_result cres;

        m7v_buf_init(&cb, carg, sizeof(carg));
        m7v_put_int(&cb, 3);
        memset(cout, 0xAA, sizeof(cout));
        err = m7v_invoke(cdef, &cres, cout, sizeof(cout), "identity", carg,
                         cb.len, 0u, (uint32_t)LV_MODE_UNRESTRICTED, &h_restricted);
        m7v_check(&ctx, "C identity: target/call mode mismatch -> E_OUT_OF_SCOPE/MODE_VIOLATION, zero output",
                  err == LV_E_OUT_OF_SCOPE &&
                      cres.reason == (uint32_t)LV_REASON_MODE_VIOLATION &&
                      cres.out.len == 0u && canary_ok(cout, sizeof(cout)),
                  "err=%s reason=%u len=%zu", m7v_errname(err),
                  (unsigned)cres.reason, cres.out.len);
        err = m7v_invoke(cdef, &cres, cout, sizeof(cout), "identity", carg,
                         cb.len, 0u, (uint32_t)LV_MODE_RESTRICTED, &h_restricted);
        m7v_check(&ctx, "C identity: matching mode with valid target succeeds",
                  err == LV_OK && cres.out.len == cb.len &&
                      memcmp(cout, carg, cb.len) == 0,
                  "err=%s len=%zu", m7v_errname(err), cres.out.len);
    }

    /* Mode tag does not bypass argument validation. */
    m7v_knob_set(g_knob, "x", "1");
    m7v_trace_reset(g_trace);
    err = call_biz(p, (uint32_t)LV_MODE_UNRESTRICTED, NULL, arg, 2u, out, 9u,
                   &req, &ures);
    m7v_check(&ctx, "mode does not bypass arg validation (malformed args -> E_TYPE_MISMATCH, no Python)",
              err == LV_E_TYPE_MISMATCH &&
                  m7v_trace_count(g_trace, "biz_call") == 0,
              "err=%s trace=%d", m7v_errname(err), m7v_trace_count(g_trace, "biz_call"));

    err = lvmps_bridge_session_stats(ops, &st);
    m7v_check(&ctx, "writeback_short stat counted across plugin-adapter and raw paths; handle/inflight clean",
              err == LV_OK && st.writeback_short >= 3u && st.outstanding_handles == 0u &&
                  st.inflight == 0u,
              "short=%llu outstanding=%u inflight=%u",
              (unsigned long long)st.writeback_short, st.outstanding_handles,
              st.inflight);

    err = lvmps_bridge_python_plugin_unload(p, &diag);
    m7v_check(&ctx, "unload business plugin", err == LV_OK, "err=%s", m7v_errname(err));
    err = cdef->fini(cdef->ctx);
    m7v_check(&ctx, "C identity fini", err == LV_OK, "err=%s", m7v_errname(err));
    err = ops->fini(ops->ctx);
    m7v_check(&ctx, "session fini", err == LV_OK, "err=%s", m7v_errname(err));
    (void)lvmps_bridge_python_session_close(ops);
    (void)info;
    (void)lvmps_bridge_python_plugin_info;
    (void)unlink(g_trace);
    (void)unlink(g_knob);
    return m7v_finish(&ctx);
}

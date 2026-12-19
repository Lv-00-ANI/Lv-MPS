/* M7 adversarial: handle identity tampering and output-handle forgery.
 *
 * Mutates every full-identity field of an encoded handle and verifies that the
 * bridge rejects the token structurally or as a mode violation, never invokes
 * target code with a forged token, never writes output and never leaks an
 * account hold. Also verifies duplicate/stashed/replayed output handles and
 * attempts to construct a Handle from Python fail closed.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include "internal/bridge/bridge_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;
static int g_fail = 0;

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

static lv_handle make_handle(void)
{
    lv_handle h;
    memset(&h, 0, sizeof(h));
    h.issuance_domain = UINT64_C(0x2122232425262728);
    h.boot_generation = lvmps_boot_generation();
    h.pool_epoch = 3u;
    h.resource_id = 4u;
    h.generation = 5u;
    h.type = 0x3001u;
    h.mode = (uint32_t)LV_MODE_RESTRICTED;
    h.flags = 0u;
    return h;
}

static size_t encode_handle(uint8_t *b, const lv_handle *h)
{
    uint64_t u64s[4];
    uint32_t u32s[4];
    unsigned i;
    unsigned j;
    size_t off = 0u;

    b[off++] = (uint8_t)LV_VALUE_HANDLE;
    u64s[0] = h->issuance_domain;
    u64s[1] = h->boot_generation;
    u64s[2] = h->pool_epoch;
    u64s[3] = h->resource_id;
    u32s[0] = h->generation;
    u32s[1] = h->type;
    u32s[2] = h->mode;
    u32s[3] = h->flags;
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 8u; ++j) {
            b[off++] = (uint8_t)((u64s[i] >> (8u * j)) & 0xFFu);
        }
    }
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 4u; ++j) {
            b[off++] = (uint8_t)((u32s[i] >> (8u * j)) & 0xFFu);
        }
    }
    return off;
}

static lv_err do_call(const lv_bridge_ops *ops, const char *entry,
                      const uint8_t *arg, size_t alen, lv_handle target,
                      uint32_t mode, uint8_t *out, size_t outcap,
                      lv_bridge_result *res)
{
    lv_bridge_call call;
    memset(&call, 0, sizeof(call));
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.caller.realm = 1u;
    call.caller.instance = 2u;
    call.caller.generation = 1u;
    call.mode = mode;
    call.codec_version = LVMPS_CODEC_VERSION;
    call.args_codec = alen == 0u ? 0u : (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = entry;
    call.args.ptr = arg;
    call.args.len = alen;
    call.target = target;
    memset(res, 0, sizeof(*res));
    res->out.buf = out;
    res->out.cap = outcap;
    return ops->invoke(ops->ctx, &call, res);
}

static void check_rejected(const lv_bridge_ops *ops, const lv_handle *h,
                           lv_err expect_err, lv_reason expect_reason,
                           const char *what)
{
    uint8_t arg[64];
    uint8_t out[64];
    size_t n = encode_handle(arg, h);
    lv_bridge_result res;
    lv_bridge_stats st;
    lv_err err;

    memset(out, 0x77, sizeof(out));
    err = do_call(ops, "call:py_calls:handle_fields", arg, n, (lv_handle){0},
                  (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out), &res);
    memset(&st, 0, sizeof(st));
    (void)lvmps_bridge_session_stats(ops, &st);
    CHECK(err == expect_err && res.status == expect_err &&
              res.reason == expect_reason && res.out.len == 0u &&
              out[0] == 0x77u && st.outstanding_handles == 0u,
          "%s rejected with E=%u reason=%u, no output/leak (err=%u reason=%u outlen=%zu)",
          what, expect_err, expect_reason, err, res.reason, res.out.len);
}

int main(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_handle h;
    lv_bridge_result res;
    uint8_t arg[128];
    uint8_t out[128];
    size_t n;
    lv_bridge_stats st;
    lv_err err;

    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    if (ops == NULL || ops->init(ops->ctx) != LV_OK) {
        return 2;
    }
    h = make_handle();

    /* valid baseline */
    n = encode_handle(arg, &h);
    err = do_call(ops, "call:py_calls:handle_identity", arg, n, (lv_handle){0},
                  (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len == n && memcmp(out, arg, n) == 0,
          "valid handle baseline round-trip");

    /* single-field tampering: structural rejection */
    {
        lv_handle m;
        m = h;
        m.issuance_domain = 0u;
        check_rejected(ops, &m, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "zero issuance_domain");
        m = h;
        m.boot_generation = 0u;
        check_rejected(ops, &m, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "zero boot_generation");
        m = h;
        m.resource_id = 0u;
        check_rejected(ops, &m, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "zero resource_id");
        m = h;
        m.generation = 0u;
        check_rejected(ops, &m, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "zero generation");
        m = h;
        m.type = 0u;
        check_rejected(ops, &m, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "zero type");
        m = h;
        m.mode = 99u;
        check_rejected(ops, &m, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "unknown mode");
        m = h;
        m.flags = 0x2u;
        check_rejected(ops, &m, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "reserved handle flag");
    }
    /* target field tampering: mode mismatch is an explicit mode violation */
    {
        lv_handle t = h;
        t.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        err = do_call(ops, "call:py_calls:echo", NULL, 0u, t,
                      (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out), &res);
        CHECK(err == LV_E_OUT_OF_SCOPE && res.reason == LV_REASON_MODE_VIOLATION,
              "unrestricted target in restricted call rejected (err=%u)", err);
        t = h;
        t.resource_id = 0u;
        err = do_call(ops, "call:py_calls:echo", NULL, 0u, t,
                      (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out), &res);
        CHECK(err == LV_E_STALE_HANDLE, "tampered target token rejected (err=%u)",
              err);
    }
    /* output handle forgery: duplicate, replayed stash, fabricated Handle */
    n = encode_handle(arg, &h);
    err = do_call(ops, "call:py_calls:handle_dup", arg, n, (lv_handle){0},
                  (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out), &res);
    CHECK(err == LV_E_STALE_HANDLE && res.reason == LV_REASON_HANDLE_STALE &&
              res.out.len == 0u,
          "duplicate unheld output rejected (err=%u)", err);
    err = do_call(ops, "call:py_calls:stash_handle", arg, n, (lv_handle){0},
                  (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out), &res);
    CHECK(err == LV_OK, "stash baseline call");
    err = do_call(ops, "call:py_calls:return_stashed", NULL, 0u, (lv_handle){0},
                  (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out), &res);
    CHECK(err == LV_E_STALE_HANDLE, "replayed stashed handle rejected (err=%u)",
          err);
    err = do_call(ops, "call:py_calls:fabricate_like", NULL, 0u, (lv_handle){0},
                  (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out), &res);
    CHECK(err == LV_E_UNJUDGED && res.diag.detail != NULL &&
              strstr(res.diag.detail, "TypeError") != NULL,
          "Python Handle construction rejected (err=%u)", err);
    /* handle + short writeback: account must be released, retry works */
    memset(out, 0x55, sizeof(out));
    err = do_call(ops, "call:py_calls:handle_identity", arg, n, (lv_handle){0},
                  (uint32_t)LV_MODE_RESTRICTED, out, 10u, &res);
    CHECK(err == LV_E_ARENA_FULL && res.out.len == n && out[0] == 0x55u,
          "short writeback with handle reports required/no partial (err=%u len=%zu)",
          err, res.out.len);
    err = do_call(ops, "call:py_calls:handle_identity", arg, n, (lv_handle){0},
                  (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len == n, "retry after short writeback works (err=%u)",
          err);
    memset(&st, 0, sizeof(st));
    (void)lvmps_bridge_session_stats(ops, &st);
    CHECK(st.outstanding_handles == 0u && st.inflight == 0u,
          "no account/in-flight leak after tamper sequence (out=%u inflight=%u)",
          st.outstanding_handles, st.inflight);
    (void)ops->fini(ops->ctx);
    (void)printf("m7 adv handle tamper checks: %d checks, %d failed\n", g_checks,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}

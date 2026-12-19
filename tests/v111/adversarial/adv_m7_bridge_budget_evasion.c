/* M7 adversarial: budget evasion attempts must still fail closed.
 *
 * Python code catches BaseException around a runaway loop (swallow_budget),
 * busy-loops, and sleeps; the trace budget sets an exceeded flag that is
 * checked after the call, so a swallowed exception or a normal return never
 * becomes success. Repeated attempts leave no in-flight/handle residue.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include "internal/bridge/bridge_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

static long long now_ms(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + (long long)(ts.tv_nsec / 1000000);
}

static lv_err call_str(const lv_bridge_ops *ops, const char *entry,
                       const char *argstr, uint32_t timeout_ms, uint8_t *out,
                       size_t outcap, lv_bridge_result *res)
{
    uint8_t arg[128];
    size_t n = argstr != NULL ? strlen(argstr) : 0u;
    size_t alen;
    lv_bridge_call call;

    if (n > 100u) {
        return LV_E_INTERNAL;
    }
    if (argstr != NULL) {
        arg[0] = 7u; /* STRING */
        arg[1] = (uint8_t)n;
        arg[2] = 0u;
        arg[3] = 0u;
        arg[4] = 0u;
        memcpy(arg + 5u, argstr, n);
        alen = 5u + n;
    } else {
        alen = 0u;
    }
    memset(&call, 0, sizeof(call));
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.caller.realm = 1u;
    call.caller.instance = 2u;
    call.caller.generation = 1u;
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.codec_version = LVMPS_CODEC_VERSION;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = entry;
    call.args.ptr = argstr != NULL ? arg : NULL;
    call.args.len = alen;
    call.args_codec = alen == 0u ? 0u : (uint32_t)LVMPS_CODEC_VERSION;
    call.timeout_ms = timeout_ms;
    memset(res, 0, sizeof(*res));
    res->out.buf = out;
    res->out.cap = outcap;
    return ops->invoke(ops->ctx, &call, res);
}

int main(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_bridge_result res;
    uint8_t out[64];
    lv_bridge_stats st;
    lv_err err;
    int i;

    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    if (ops == NULL || ops->init(ops->ctx) != LV_OK) {
        return 2;
    }
    /* swallowed budget exception must still fail */
    for (i = 0; i < 4; ++i) {
        long long t0 = now_ms();
        long long elapsed;
        memset(out, 0xAB, sizeof(out));
        err = call_str(ops, "call:py_calls:swallow_budget", "0.2", 40u, out,
                       sizeof(out), &res);
        elapsed = now_ms() - t0;
        CHECK(err == LV_E_UNJUDGED && res.status == LV_E_UNJUDGED &&
                  res.reason == LV_REASON_BUDGET_EXHAUSTED &&
                  (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
                  res.out.len == 0u && out[0] == 0xABu && elapsed < 3000,
              "swallowed budget attempt %d fails closed (%lld ms)", i, elapsed);
    }
    /* busy loop under a very short budget */
    for (i = 0; i < 3; ++i) {
        err = call_str(ops, "call:py_calls:busy_loop", NULL, 20u, out,
                       sizeof(out), &res);
        CHECK(err == LV_E_UNJUDGED && res.reason == LV_REASON_BUDGET_EXHAUSTED,
              "busy loop %d times out fail-closed", i);
    }
    /* no residue; bridge still healthy */
    memset(&st, 0, sizeof(st));
    (void)lvmps_bridge_session_stats(ops, &st);
    CHECK(st.inflight == 0u && st.outstanding_handles == 0u &&
              st.timeouts >= 7u,
          "budget attempts leave no residue (inflight=%u out=%u timeouts=%llu)",
          st.inflight, st.outstanding_handles,
          (unsigned long long)st.timeouts);
    {
        uint8_t arg[16];
        lv_bytes_out enc;
        lv_bridge_call call;
        memset(&enc, 0, sizeof(enc));
        enc.buf = arg;
        enc.cap = sizeof(arg);
        (void)lvmps_bridge_value_encode_int(3, &enc);
        memset(&call, 0, sizeof(call));
        call.op.issuance_domain = 11u;
        call.op.boot_generation = 22u;
        call.op.sequence = 33u;
        call.caller.realm = 1u;
        call.caller.instance = 2u;
        call.caller.generation = 1u;
        call.mode = (uint32_t)LV_MODE_RESTRICTED;
        call.codec_version = LVMPS_CODEC_VERSION;
        call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
        call.entry = "call:py_calls:echo";
        call.args.ptr = arg;
        call.args.len = enc.len;
        memset(&res, 0, sizeof(res));
        res.out.buf = out;
        res.out.cap = sizeof(out);
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_OK, "healthy call after budget stress (err=%u)", err);
    }
    (void)ops->fini(ops->ctx);
    (void)printf("m7 adv budget evasion checks: %d checks, %d failed\n", g_checks,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}

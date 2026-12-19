/* LVMPS-NEG: reason=E_UNJUDGED exit=1 side_effect=0 */
/* M7 negative: a Python callback that exhausts its call time budget fails
 * closed with E_UNJUDGED/BUDGET_EXHAUSTED and EFFECT_UNKNOWN; no output is
 * written and the bridge remains usable (budget is not a mechanism success). */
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

static long long now_ms(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + (long long)(ts.tv_nsec / 1000000);
}

int main(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_bridge_call call;
    lv_bridge_result res;
    uint8_t out[32];
    lv_bridge_stats st;
    lv_err err;
    long long t0;
    long long elapsed;

    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    if (ops == NULL || ops->init(ops->ctx) != LV_OK) {
        return 2;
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
    call.entry = "call:py_calls:busy_loop";
    call.timeout_ms = 40u;
    memset(&res, 0, sizeof(res));
    memset(out, 0xAA, sizeof(out));
    res.out.buf = out;
    res.out.cap = sizeof(out);
    t0 = now_ms();
    err = ops->invoke(ops->ctx, &call, &res);
    elapsed = now_ms() - t0;
    memset(&st, 0, sizeof(st));
    (void)lvmps_bridge_session_stats(ops, &st);
    if (err != LV_E_UNJUDGED || res.status != LV_E_UNJUDGED ||
        res.reason != LV_REASON_BUDGET_EXHAUSTED ||
        res.diag.budget_kind != (uint32_t)LV_BUDGET_TIME_NS ||
        (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) == 0u || res.out.len != 0u ||
        out[0] != 0xAAu || st.timeouts == 0u || st.inflight != 0u ||
        elapsed > 3000) {
        (void)ops->fini(ops->ctx);
        return 2;
    }
    if (ops->fini(ops->ctx) != LV_OK) {
        return 2;
    }
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_UNJUDGED side_effect=0\n");
    return 1;
}

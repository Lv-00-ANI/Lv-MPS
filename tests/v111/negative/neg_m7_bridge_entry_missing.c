/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* M7 negative: a missing Python entry fails with E_NOT_READY before any target
 * code runs; no output bytes are written and no handle/account residue remains. */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include "internal/bridge/bridge_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_bridge_call call;
    lv_bridge_result res;
    uint8_t out[32];
    lv_bridge_stats st;
    lv_err err;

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
    call.entry = "call:no_such_m7_module:fn";
    memset(&res, 0, sizeof(res));
    memset(out, 0x5A, sizeof(out));
    res.out.buf = out;
    res.out.cap = sizeof(out);
    err = ops->invoke(ops->ctx, &call, &res);
    memset(&st, 0, sizeof(st));
    (void)lvmps_bridge_session_stats(ops, &st);
    if (err != LV_E_NOT_READY || res.status != LV_E_NOT_READY ||
        res.reason != LV_REASON_NOT_READY || res.out.len != 0u ||
        out[0] != 0x5Au || st.outstanding_handles != 0u ||
        (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u) {
        (void)ops->fini(ops->ctx);
        return 2;
    }
    if (ops->fini(ops->ctx) != LV_OK) {
        return 2;
    }
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    return 1;
}

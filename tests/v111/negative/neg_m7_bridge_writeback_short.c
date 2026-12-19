/* LVMPS-NEG: reason=E_ARENA_FULL exit=1 side_effect=0 */
/* M7 negative: insufficient writeback capacity is an explicit failure. No
 * partial bytes are written, out.len reports the required size, the target is
 * pure (no effect), and the handle account/in-flight state is restored. */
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
    uint8_t arg[16];
    uint8_t out[32];
    lv_bytes_out enc;
    lv_bridge_stats st;
    lv_err err;

    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    if (ops == NULL || ops->init(ops->ctx) != LV_OK) {
        return 2;
    }
    memset(&enc, 0, sizeof(enc));
    enc.buf = arg;
    enc.cap = sizeof(arg);
    if (lvmps_bridge_value_encode_int(12345, &enc) != LV_OK) {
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
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = "call:py_calls:echo";
    call.args.ptr = arg;
    call.args.len = enc.len;
    memset(&res, 0, sizeof(res));
    memset(out, 0xCC, sizeof(out));
    res.out.buf = out;
    res.out.cap = 4u;
    err = ops->invoke(ops->ctx, &call, &res);
    memset(&st, 0, sizeof(st));
    (void)lvmps_bridge_session_stats(ops, &st);
    if (err != LV_E_ARENA_FULL || res.status != LV_E_ARENA_FULL ||
        res.reason != LV_REASON_CAPACITY || res.out.len != enc.len ||
        out[0] != 0xCCu || out[1] != 0xCCu || out[2] != 0xCCu ||
        out[3] != 0xCCu || st.outstanding_handles != 0u || st.inflight != 0u ||
        st.writeback_short != 1u ||
        (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) == 0u) {
        (void)ops->fini(ops->ctx);
        return 2;
    }
    if (ops->fini(ops->ctx) != LV_OK) {
        return 2;
    }
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_ARENA_FULL side_effect=0\n");
    return 1;
}

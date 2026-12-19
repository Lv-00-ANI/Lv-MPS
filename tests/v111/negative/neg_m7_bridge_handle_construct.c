/* LVMPS-NEG: reason=E_UNJUDGED exit=1 side_effect=0 */
/* M7 negative (D-M7-01): lv_mps.Handle is not constructible from Python.
 * Handle()/Handle(args) raise TypeError ("cannot create ..."), the raw call
 * fails closed with E_UNJUDGED/EFFECT_UNKNOWN, no output is written and no
 * handle account residue remains; the bridge still constructs real handles
 * internally (round-trip control). */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include "internal/bridge/bridge_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_err call(const lv_bridge_ops *ops, const char *entry, uint8_t *out,
                   size_t cap, lv_bridge_result *res)
{
    lv_bridge_call call;
    memset(&call, 0, sizeof(call));
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.caller.realm = 1u;
    call.caller.instance = 2u;
    call.caller.generation = 1u;
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.codec_version = LVMPS_CODEC_VERSION;
    call.entry = entry;
    memset(res, 0, sizeof(*res));
    res->out.buf = out;
    res->out.cap = cap;
    return ops->invoke(ops->ctx, &call, res);
}

int main(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_bridge_result res;
    lv_bridge_stats sb;
    lv_bridge_stats sa;
    uint8_t out[64];
    lv_err err;

    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    if (ops == NULL || ops->init(ops->ctx) != LV_OK) {
        return 2;
    }
    memset(out, 0xCC, sizeof(out));
    memset(&sb, 0, sizeof(sb));
    (void)lvmps_bridge_session_stats(ops, &sb);
    err = call(ops, "call:py_calls:fabricate_like", out, sizeof(out), &res);
    memset(&sa, 0, sizeof(sa));
    (void)lvmps_bridge_session_stats(ops, &sa);
    if (err != LV_E_UNJUDGED || res.status != LV_E_UNJUDGED ||
        res.reason != LV_REASON_UNDECIDABLE ||
        (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) == 0u || res.out.len != 0u ||
        out[0] != 0xCCu || res.diag.detail == NULL ||
        strstr(res.diag.detail, "TypeError") == NULL ||
        strstr(res.diag.detail, "cannot create") == NULL ||
        sa.failures != sb.failures + 1u || sa.outstanding_handles != 0u ||
        sa.inflight != 0u) {
        (void)ops->fini(ops->ctx);
        return 2;
    }
    /* with-argument construction is rejected too; account stays clean */
    memset(out, 0xEE, sizeof(out));
    err = call(ops, "call:py_calls:handle_ctor_args", out, sizeof(out), &res);
    if (err != LV_E_UNJUDGED || res.diag.detail == NULL ||
        strstr(res.diag.detail, "TypeError") == NULL || res.out.len != 0u ||
        out[0] != 0xEEu) {
        (void)ops->fini(ops->ctx);
        return 2;
    }
    if (ops->fini(ops->ctx) != LV_OK) {
        return 2;
    }
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_UNJUDGED side_effect=0\n");
    return 1;
}

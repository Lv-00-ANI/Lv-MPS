/* LVMPS-NEG: reason=E_STALE_HANDLE exit=1 side_effect=0 */
/* M7 negative: an output handle that was not held by this call (a Handle
 * stashed from an earlier call) is rejected with E_STALE_HANDLE; no output is
 * written and the handle account returns to zero. */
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

static void put_handle(uint8_t *b, size_t *off, const lv_handle *h)
{
    uint64_t u64s[4];
    uint32_t u32s[4];
    unsigned i;
    unsigned j;

    b[(*off)++] = (uint8_t)LV_VALUE_HANDLE;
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
            b[(*off)++] = (uint8_t)((u64s[i] >> (8u * j)) & 0xFFu);
        }
    }
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 4u; ++j) {
            b[(*off)++] = (uint8_t)((u32s[i] >> (8u * j)) & 0xFFu);
        }
    }
}

static lv_err do_call(const lv_bridge_ops *ops, const char *entry,
                      const uint8_t *arg, size_t alen, uint8_t *out,
                      size_t outcap, lv_bridge_result *res)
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
    call.args_codec = alen == 0u ? 0u : (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = entry;
    call.args.ptr = arg;
    call.args.len = alen;
    memset(res, 0, sizeof(*res));
    res->out.buf = out;
    res->out.cap = outcap;
    return ops->invoke(ops->ctx, &call, res);
}

int main(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_bridge_result res;
    lv_bridge_stats st;
    lv_handle h;
    uint8_t arg[128];
    uint8_t out[128];
    size_t off = 0u;
    lv_err err;

    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    if (ops == NULL || ops->init(ops->ctx) != LV_OK) {
        return 2;
    }
    memset(&h, 0, sizeof(h));
    h.issuance_domain = 0x2122232425262728ull;
    h.boot_generation = lvmps_boot_generation();
    h.pool_epoch = 1u;
    h.resource_id = 2u;
    h.generation = 1u;
    h.type = 0x3001u;
    h.mode = (uint32_t)LV_MODE_RESTRICTED;
    put_handle(arg, &off, &h);
    err = do_call(ops, "call:py_calls:stash_handle", arg, off, out, sizeof(out),
                  &res);
    if (err != LV_OK) {
        return 2;
    }
    memset(out, 0xEE, sizeof(out));
    err = do_call(ops, "call:py_calls:return_stashed", NULL, 0u, out,
                  sizeof(out), &res);
    memset(&st, 0, sizeof(st));
    (void)lvmps_bridge_session_stats(ops, &st);
    if (err != LV_E_STALE_HANDLE || res.status != LV_E_STALE_HANDLE ||
        res.reason != LV_REASON_HANDLE_STALE ||
        (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) == 0u || res.out.len != 0u ||
        out[0] != 0xEEu || st.outstanding_handles != 0u ||
        st.handle_stale == 0u) {
        (void)ops->fini(ops->ctx);
        return 2;
    }
    if (ops->fini(ops->ctx) != LV_OK) {
        return 2;
    }
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_STALE_HANDLE side_effect=0\n");
    return 1;
}

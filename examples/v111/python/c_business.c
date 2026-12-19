/* lv-MPS v1.11 M7 example: C direct business plugin (cross-language reference).
 *
 * Implements the public user plugin ABI (plugin/plugin.h) for the same
 * business protocol as examples/v111/python/py_business.py:
 *   args  = one encoded INT delta (canonical bridge value codec, BYTES kind 2)
 *   output= one encoded INT new counter (64-bit modular counter)
 * Callers supply call->out; a short buffer fails with E_ARENA_FULL,
 * out.len=required and outcome NOT_PERFORMED (never partial success).
 *
 * Extra exported helpers expose the same 8-byte little-endian state
 * representation to the bridge-level handover test (C endpoint). State is a
 * serialized value, not a pointer crossing languages.
 *
 * Built standalone (and by build integration) with -fPIC -shared -Iinclude;
 * lvmps_bridge_value_* helpers resolve from the host at dlopen time.
 * ASCII-only by contract.
 */
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/plugin/plugin.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Bridge value codec helpers exported by liblvmps_v111 (bridge_service.h). */
extern lv_err lvmps_bridge_value_encode_int(int64_t value, lv_bytes_out *out);
extern lv_err lvmps_bridge_value_decode_int(lv_bytes_in encoded,
                                            int64_t *out);

typedef struct c_business_state {
    uint64_t counter;
} c_business_state;

static uint64_t cb_fnv1a64(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 0xcbf29ce484222325ull;
    size_t i;

    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static lv_err cb_init(const lv_user_plugin_env *env, void **instance_state)
{
    c_business_state *st;

    if (env == NULL || instance_state == NULL ||
        env->api_version != LVMPS_USER_PLUGIN_API_VERSION ||
        env->struct_size < (uint32_t)sizeof(lv_user_plugin_env) ||
        !lvmps_cell_id_valid(env->cell) || env->plugin_id == NULL ||
        env->plugin_id_hash !=
            cb_fnv1a64(env->plugin_id, strlen(env->plugin_id))) {
        return LV_E_TYPE_MISMATCH;
    }
    st = (c_business_state *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        *instance_state = NULL;
        return LV_E_ARENA_FULL;
    }
    *instance_state = st;
    return LV_OK;
}

static lv_err cb_fini(void *instance_state)
{
    free(instance_state);
    return LV_OK;
}

static lv_err cb_call(void *instance_state, const lv_user_call *call,
                      lv_user_call_result *out)
{
    c_business_state *st = (c_business_state *)instance_state;
    lv_bytes_out *outb;
    int64_t delta = 0;
    uint8_t enc[9];
    lv_bytes_out tmp;
    lv_err err;

    if (st == NULL || call == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    outb = (lv_bytes_out *)&call->out;
    if (call->args.len == 0u || call->args.ptr == NULL ||
        call->args_codec != (uint32_t)LVMPS_CODEC_VERSION) {
        out->outcome = (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED;
        out->status = LV_E_TYPE_MISMATCH;
        out->reason = (uint32_t)LV_REASON_TYPE_MISMATCH;
        return LV_E_TYPE_MISMATCH;
    }
    err = lvmps_bridge_value_decode_int(call->args, &delta);
    if (err != LV_OK) {
        out->outcome = (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED;
        out->status = err;
        out->reason = (uint32_t)LV_REASON_TYPE_MISMATCH;
        return err;
    }
    st->counter = (st->counter + (uint64_t)delta) & UINT64_C(0xFFFFFFFFFFFFFFFF);
    memset(&tmp, 0, sizeof(tmp));
    tmp.buf = enc;
    tmp.cap = sizeof(enc);
    err = lvmps_bridge_value_encode_int((int64_t)st->counter, &tmp);
    if (err != LV_OK || tmp.len != sizeof(enc)) {
        out->outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
        out->status = LV_E_INTERNAL;
        out->reason = (uint32_t)LV_REASON_INTERNAL;
        return LV_E_INTERNAL;
    }
    if (call->out.buf == NULL && call->out.cap > 0u) {
        out->outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
        out->status = LV_E_INTERNAL;
        out->reason = (uint32_t)LV_REASON_INTERNAL;
        return LV_E_INTERNAL;
    }
    if (outb->cap < tmp.len) {
        outb->len = tmp.len;
        out->outcome = (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED;
        out->status = LV_E_ARENA_FULL;
        out->reason = (uint32_t)LV_REASON_CAPACITY;
        return LV_E_ARENA_FULL;
    }
    memcpy(outb->buf, enc, tmp.len);
    outb->len = tmp.len;
    out->outcome = (uint32_t)LV_USER_OUTCOME_PERFORMED;
    out->status = LV_OK;
    out->reason = (uint32_t)LV_REASON_NONE;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    out->evidence.version = 1u;
    out->evidence.data = NULL;
    out->evidence.len = 0u;
    out->evidence.digest = cb_fnv1a64("c-business", 10u);
    return LV_OK;
}

static const lv_user_plugin_desc g_desc = {
    .api_version = LVMPS_USER_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = (uint32_t)LV_PLUGIN_HOOK_BUSINESS,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .reserved = 0u,
    .plugin_id = "example.c.business",
    .plugin_id_hash = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved2 = 0u,
    .language = "c",
    .build_id = "m7-c-business-v1",
    .init = cb_init,
    .fini = cb_fini,
    .call = cb_call
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void)
{
    static lv_user_plugin_desc d;
    static int ready = 0;

    if (!ready) {
        d = g_desc;
        d.plugin_id_hash = cb_fnv1a64(d.plugin_id, strlen(d.plugin_id));
        ready = 1;
    }
    return &d;
}

/* Handover state helpers (8-byte little-endian counter; same representation
 * as py_business.py export_state/import_state). */
size_t lvmps_m7_c_business_export(const void *state, uint8_t out[8])
{
    const c_business_state *st = (const c_business_state *)state;
    unsigned i;

    if (st == NULL || out == NULL) {
        return 0u;
    }
    for (i = 0u; i < 8u; ++i) {
        out[i] = (uint8_t)((st->counter >> (8u * i)) & 0xFFu);
    }
    return 8u;
}

int lvmps_m7_c_business_import(void *state, const uint8_t in[8], size_t len)
{
    c_business_state *st = (c_business_state *)state;
    uint64_t v = 0u;
    unsigned i;

    if (st == NULL || in == NULL || len != 8u) {
        return 0;
    }
    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)in[i]) << (8u * i);
    }
    st->counter = v;
    return 1;
}

uint64_t lvmps_m7_c_business_counter(const void *state)
{
    const c_business_state *st = (const c_business_state *)state;

    return st != NULL ? st->counter : 0u;
}

void lvmps_m7_c_business_reset(void *state, uint64_t counter)
{
    c_business_state *st = (c_business_state *)state;

    if (st != NULL) {
        st->counter = counter;
    }
}

/* M7V independent verification fixture: C direct business plugin.
 *
 * Public user plugin ABI only (include/lvmps/plugin/plugin.h). Protocol shared
 * with fixtures/m7v_py_business.py:
 *   args   = one canonical bridge value INT (kind 2, 8-byte LE delta)
 *   output = one canonical bridge value INT (new 64-bit modular counter)
 *   state  = 8-byte little-endian counter (exported as a versioned byte value)
 * Short output buffer: E_ARENA_FULL, out.len=required, zero bytes written,
 * outcome NOT_PERFORMED. Test fixture only; no authority is derived from it.
 */
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/plugin/plugin.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

extern lv_err lvmps_bridge_value_encode_int(int64_t value, lv_bytes_out *out);
extern lv_err lvmps_bridge_value_decode_int(lv_bytes_in encoded, int64_t *out);

typedef struct m7v_c_state {
    uint64_t counter;
    uint64_t calls;
} m7v_c_state;

static uint64_t m7v_fnv1a64(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    size_t i;

    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

static lv_err m7v_c_init(const lv_user_plugin_env *env, void **instance_state)
{
    m7v_c_state *st;

    if (env == NULL || instance_state == NULL ||
        env->api_version != LVMPS_USER_PLUGIN_API_VERSION ||
        env->struct_size < (uint32_t)sizeof(lv_user_plugin_env) ||
        !lvmps_cell_id_valid(env->cell) || env->plugin_id == NULL ||
        env->plugin_version != 1u ||
        env->plugin_id_hash !=
            m7v_fnv1a64(env->plugin_id, strlen(env->plugin_id))) {
        return LV_E_TYPE_MISMATCH;
    }
    st = (m7v_c_state *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        *instance_state = NULL;
        return LV_E_ARENA_FULL;
    }
    *instance_state = st;
    return LV_OK;
}

static lv_err m7v_c_fini(void *instance_state)
{
    free(instance_state);
    return LV_OK;
}

static lv_err m7v_c_call(void *instance_state, const lv_user_call *call,
                         lv_user_call_result *out)
{
    m7v_c_state *st = (m7v_c_state *)instance_state;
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
    st->calls += 1u;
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
    st->counter = st->counter + (uint64_t)delta;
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
    if (outb->buf == NULL && outb->cap > 0u) {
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
    out->evidence.digest = m7v_fnv1a64("m7v-c-evidence", 14u);
    return LV_OK;
}

static const lv_user_plugin_desc g_m7v_c_desc = {
    .api_version = LVMPS_USER_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = (uint32_t)LV_PLUGIN_HOOK_BUSINESS,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .reserved = 0u,
    .plugin_id = "m7v.c.business",
    .plugin_id_hash = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved2 = 0u,
    .language = "c",
    .build_id = "m7v-c-fixture-v1",
    .init = m7v_c_init,
    .fini = m7v_c_fini,
    .call = m7v_c_call
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void)
{
    static lv_user_plugin_desc d;
    static int ready = 0;

    if (!ready) {
        d = g_m7v_c_desc;
        d.plugin_id_hash = m7v_fnv1a64(d.plugin_id, strlen(d.plugin_id));
        ready = 1;
    }
    return &d;
}

/* Fixture-local helpers for the handover C endpoint (8-byte LE state). */
size_t m7v_c_business_export(const void *state, uint8_t out[8])
{
    const m7v_c_state *st = (const m7v_c_state *)state;
    unsigned i;

    if (st == NULL || out == NULL) {
        return 0u;
    }
    for (i = 0u; i < 8u; ++i) {
        out[i] = (uint8_t)((st->counter >> (8u * i)) & 0xFFu);
    }
    return 8u;
}

int m7v_c_business_import(void *state, const uint8_t in[8], size_t len)
{
    m7v_c_state *st = (m7v_c_state *)state;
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

uint64_t m7v_c_business_counter(const void *state)
{
    const m7v_c_state *st = (const m7v_c_state *)state;

    return st != NULL ? st->counter : 0u;
}

uint64_t m7v_c_business_calls(const void *state)
{
    const m7v_c_state *st = (const m7v_c_state *)state;

    return st != NULL ? st->calls : 0u;
}

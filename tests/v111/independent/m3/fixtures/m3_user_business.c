/* Independent C direct business user plugin fixture (M1). */
#include <lvmps/plugin/plugin.h>
#include "m3_user_common.h"

#include <stdarg.h>

#ifndef M3V_PLUGIN_ID
#define M3V_PLUGIN_ID "user.m3v.business"
#endif

typedef struct m3v_state {
    int calls;
} m3v_state;

static lv_err business_init(const lv_user_plugin_env *env, void **instance_state) {
    m3v_state *st;
    m3v_trace("init");
    if (env == NULL || env->api_version != LVMPS_USER_PLUGIN_API_VERSION ||
        env->cell.instance == 0u) {
        m3v_trace("init-bad-env");
        return LV_E_TYPE_MISMATCH;
    }
    st = (m3v_state *)calloc(1u, sizeof(*st));
    if (st == NULL) return LV_E_ARENA_FULL;
    *instance_state = st;
    if (getenv("M3V_USER_INIT_FAIL") != NULL) {
        m3v_trace("init-fail");
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

static lv_err business_fini(void *instance_state) {
    if (getenv("M3V_USER_FINI_FAIL") != NULL) {
        /* Simulate a failed cleanup: state is NOT freed so a bounded retry
         * can call fini again without a double free. */
        m3v_trace("fini-fail");
        return LV_E_INTERNAL;
    }
    m3v_trace("fini");
    free(instance_state);
    return LV_OK;
}

static lv_err business_call(void *instance_state, const lv_user_call *call,
                            lv_user_call_result *out) {
    m3v_state *st = (m3v_state *)instance_state;
    (void)call;
    m3v_trace("call");
    if (st != NULL) st->calls++;
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (getenv("M3V_USER_CALL_FAIL") != NULL) {
        m3v_trace("call-fail");
        out->outcome = LV_USER_OUTCOME_UNKNOWN;
        out->status = LV_E_INTERNAL;
        out->reason = LV_REASON_INTERNAL;
        return LV_E_INTERNAL;
    }
    if (getenv("M3V_USER_CALL_UNKNOWN") != NULL) {
        out->outcome = LV_USER_OUTCOME_UNKNOWN;
        out->status = LV_OK;
        out->reason = LV_REASON_UNKNOWN_OUTCOME;
        return LV_OK;
    }
    if (getenv("M3V_USER_CALL_NOTPERF") != NULL) {
        out->outcome = LV_USER_OUTCOME_NOT_PERFORMED;
        out->status = LV_OK;
        out->reason = LV_REASON_NONE;
        return LV_OK;
    }
    out->outcome = LV_USER_OUTCOME_PERFORMED;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->flags = 0u;
    return LV_OK;
}

static const lv_user_plugin_desc g_desc = {
    .api_version = LVMPS_USER_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = LV_PLUGIN_HOOK_BUSINESS,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .plugin_id = M3V_PLUGIN_ID,
    .plugin_id_hash = 0u, /* filled in entry wrapper below */
    .language = "c",
    .build_id = "m3v-probe-fixture-v1",
    .init = business_init,
    .fini = business_fini,
    .call = business_call,
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void) {
    static lv_user_plugin_desc d;
    static int ready = 0;
    if (!ready) {
        d = g_desc;
        d.plugin_id_hash = m3v_fnv1a64(d.plugin_id, strlen(d.plugin_id));
        ready = 1;
    }
    return &d;
}
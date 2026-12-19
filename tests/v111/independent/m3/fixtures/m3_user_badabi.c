/* C user plugin fixture with an incompatible ABI version -> must be rejected. */
#include <lvmps/plugin/plugin.h>
#include "m3_user_common.h"

static lv_err ba_init(const lv_user_plugin_env *env, void **out) {
    (void)env;
    m3v_trace("init");
    *out = NULL;
    return LV_OK;
}
static lv_err ba_call(void *p, const lv_user_call *c, lv_user_call_result *out) {
    (void)p; (void)c;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = LV_USER_OUTCOME_PERFORMED;
    out->status = LV_OK;
    return LV_OK;
}
static const lv_user_plugin_desc g_desc = {
    .api_version = 99u,
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = LV_PLUGIN_HOOK_BUSINESS,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .plugin_id = "user.m3v.badabi",
    .plugin_id_hash = 0u,
    .language = "c",
    .build_id = "m3v-probe-fixture-v1",
    .init = ba_init,
    .fini = NULL,
    .call = ba_call,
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

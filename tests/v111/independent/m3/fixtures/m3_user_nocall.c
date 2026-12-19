/* C user plugin fixture that claims BUSINESS but has no call entry -> must be
 * rejected by the meta loader at ABI validation. */
#include <lvmps/plugin/plugin.h>
#include "m3_user_common.h"

static lv_err nc_init(const lv_user_plugin_env *env, void **out) {
    (void)env;
    m3v_trace("init");
    *out = NULL;
    return LV_OK;
}
static lv_err nc_fini(void *p) { (void)p; m3v_trace("fini"); return LV_OK; }

static const lv_user_plugin_desc g_desc = {
    .api_version = LVMPS_USER_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = LV_PLUGIN_HOOK_BUSINESS,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .plugin_id = "user.m3v.nocall",
    .plugin_id_hash = 0u,
    .language = "c",
    .build_id = "m3v-probe-fixture-v1",
    .init = nc_init,
    .fini = nc_fini,
    .call = NULL,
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

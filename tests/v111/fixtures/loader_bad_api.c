#include "loader_fixture_common.h"

static lv_err fx_init(const lv_kernel_plugin_env *env, void **state)
{
    (void)env;
    lf_trace("init:UNEXPECTED-bad-api");
    *state = LF_MAGIC;
    return LV_OK;
}

static lv_err fx_fini(void *state)
{
    (void)state;
    lf_trace("fini:UNEXPECTED-bad-api");
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    static lv_kernel_plugin_desc desc;
    static int ready;
    if (!ready) {
        memset(&desc, 0, sizeof(desc));
        desc.api_version = 99u;
        desc.kind = LV_KPLUG_KIND_GENERIC;
        desc.version = 1u;
        desc.plugin_id = "kplug.test.badapi";
        desc.plugin_id_hash = lf_fnv1a64(desc.plugin_id);
        desc.abi_major = 1u;
        desc.abi_minor = 0u;
        desc.init = fx_init;
        desc.fini = fx_fini;
        ready = 1;
    }
    return &desc;
}

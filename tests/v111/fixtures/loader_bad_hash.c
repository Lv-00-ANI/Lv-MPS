#include "loader_fixture_common.h"

static lv_err fx_init(const lv_kernel_plugin_env *env, void **state)
{
    (void)env;
    lf_trace("init:UNEXPECTED-bad-hash");
    *state = LF_MAGIC;
    return LV_OK;
}

static lv_err fx_fini(void *state)
{
    (void)state;
    lf_trace("fini:UNEXPECTED-bad-hash");
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    static lv_kernel_plugin_desc desc;
    static int ready;
    if (!ready) {
        memset(&desc, 0, sizeof(desc));
        desc.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
        desc.kind = LV_KPLUG_KIND_GENERIC;
        desc.version = 1u;
        desc.plugin_id = "kplug.test.badhash";
        desc.plugin_id_hash = UINT64_C(0x123456789abcdef0);
        desc.abi_major = 1u;
        desc.abi_minor = 0u;
        desc.init = fx_init;
        desc.fini = fx_fini;
        ready = 1;
    }
    return &desc;
}

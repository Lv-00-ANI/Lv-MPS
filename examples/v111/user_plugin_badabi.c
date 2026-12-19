/* lv-MPS v1.11 example fixture: intentionally invalid user plugin for
 * negative tests. Its descriptor declares user API version 99, so the meta
 * loader must reject it with LV_E_TYPE_MISMATCH before init is ever called.
 * Not a template for real plugins. ASCII-only.
 */
#include <lvmps/common.h>
#include <lvmps/plugin/plugin.h>

#include <stdint.h>
#include <string.h>

static lv_err badabi_init(const lv_user_plugin_env *env, void **out)
{
    (void)env;
    if (out != NULL) {
        *out = NULL;
    }
    return LV_OK;
}

static lv_err badabi_call(void *instance_state, const lv_user_call *call,
                          lv_user_call_result *out)
{
    (void)instance_state;
    (void)call;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = (uint32_t)LV_USER_OUTCOME_PERFORMED;
    out->status = LV_OK;
    return LV_OK;
}

static const lv_user_plugin_desc g_desc = {
    .api_version = 99u, /* incompatible on purpose */
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = (uint32_t)LV_PLUGIN_HOOK_BUSINESS,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .reserved = 0u,
    .plugin_id = "example.user.badabi",
    .plugin_id_hash = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved2 = 0u,
    .language = "c",
    .build_id = "m1-loop-negative-v1",
    .init = badabi_init,
    .fini = NULL,
    .call = badabi_call
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void)
{
    static lv_user_plugin_desc d;
    static int ready = 0;

    if (!ready) {
        uint64_t h = 0xcbf29ce484222325ull;
        size_t i;
        for (i = 0u; i < sizeof("example.user.badabi") - 1u; ++i) {
            h ^= (uint64_t)(uint8_t)g_desc.plugin_id[i];
            h *= 0x100000001b3ull;
        }
        d = g_desc;
        d.plugin_id_hash = h;
        ready = 1;
    }
    return &d;
}

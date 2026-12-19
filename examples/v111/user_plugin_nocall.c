/* lv-MPS v1.11 example fixture: intentionally invalid user plugin for
 * negative tests. It declares the BUSINESS hook (which requires desc.call)
 * but provides no call entry, so the meta loader must reject it with
 * LV_E_TYPE_MISMATCH before init is ever called. ASCII-only.
 */
#include <lvmps/common.h>
#include <lvmps/plugin/plugin.h>

#include <stdint.h>

static lv_err nocall_init(const lv_user_plugin_env *env, void **out)
{
    (void)env;
    if (out != NULL) {
        *out = NULL;
    }
    return LV_OK;
}

static lv_err nocall_fini(void *instance_state)
{
    (void)instance_state;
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
    .plugin_id = "example.user.nocall",
    .plugin_id_hash = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved2 = 0u,
    .language = "c",
    .build_id = "m1-loop-negative-v1",
    .init = nocall_init,
    .fini = nocall_fini,
    .call = NULL /* invalid for BUSINESS */
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void)
{
    static lv_user_plugin_desc d;
    static int ready = 0;

    if (!ready) {
        const char *id = "example.user.nocall";
        uint64_t h = 0xcbf29ce484222325ull;
        size_t len = 0u;
        size_t i;
        while (id[len] != '\0') {
            len += 1u;
        }
        for (i = 0u; i < len; ++i) {
            h ^= (uint64_t)(uint8_t)id[i];
            h *= 0x100000001b3ull;
        }
        d = g_desc;
        d.plugin_id_hash = h;
        ready = 1;
    }
    return &d;
}

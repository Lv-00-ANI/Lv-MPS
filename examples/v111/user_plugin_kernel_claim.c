/* lv-MPS v1.11 example fixture: intentionally invalid user plugin for
 * negative tests. It claims a kernel-material-looking plugin id in the
 * reserved "kplug." namespace; the meta loader must reject it with
 * LV_E_TYPE_MISMATCH. A name never confers kernel role or authority.
 * ASCII-only.
 */
#include <lvmps/common.h>
#include <lvmps/plugin/plugin.h>

#include <stdint.h>
#include <string.h>

static lv_err claim_init(const lv_user_plugin_env *env, void **out)
{
    (void)env;
    if (out != NULL) {
        *out = NULL;
    }
    return LV_OK;
}

static lv_err claim_call(void *instance_state, const lv_user_call *call,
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
    .api_version = LVMPS_USER_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = (uint32_t)LV_PLUGIN_HOOK_BUSINESS,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .reserved = 0u,
    .plugin_id = "kplug.privileged", /* reserved kernel namespace */
    .plugin_id_hash = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved2 = 0u,
    .language = "c",
    .build_id = "m1-loop-negative-v1",
    .init = claim_init,
    .fini = NULL,
    .call = claim_call
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void)
{
    static lv_user_plugin_desc d;
    static int ready = 0;

    if (!ready) {
        const char *id = "kplug.privileged";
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

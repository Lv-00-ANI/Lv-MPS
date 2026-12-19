/* lv-MPS v1.11 example fixture: intentionally invalid user plugin for
 * negative tests. It declares hooks = BUSINESS only but also exports the
 * checker hook symbol lvmps_checker_v1; the hook mask and exported symbols do
 * not match, so the meta loader must reject it with LV_E_TYPE_MISMATCH.
 * ASCII-only.
 */
#include <lvmps/common.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/plugin.h>

#include <stdint.h>
#include <string.h>

static uint64_t extra_fnv1a64(const char *s)
{
    uint64_t h = 0xcbf29ce484222325ull;
    size_t i = 0u;

    while (s[i] != '\0') {
        h ^= (uint64_t)(uint8_t)s[i];
        h *= 0x100000001b3ull;
        i += 1u;
    }
    return h;
}

static lv_err extra_init(const lv_user_plugin_env *env, void **out)
{
    (void)env;
    if (out != NULL) {
        *out = NULL;
    }
    return LV_OK;
}

static lv_err extra_call(void *instance_state, const lv_user_call *call,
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

static lv_err extra_check(void *ctx, const lv_checker_query *query,
                          lv_verdict *out)
{
    (void)ctx;
    (void)query;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    return LV_OK;
}

static const lv_checker_ops g_extra_checker = {
    .api_version = LVMPS_CHECKER_API_VERSION,
    .path_class = (uint32_t)LV_CHECKER_FAST,
    .version = 1u,
    .flags = 0u,
    .checker_id = "example.user.extrachecker",
    .checker_id_hash = 0u, /* filled by lvmps_checker_v1() */
    .type_id = 0x3002ull,
    .type_version = 1u,
    .content_hash = 0x1234567890abcdefull,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .ctx = NULL,
    .check = extra_check
};

const lv_checker_ops *lvmps_checker_v1(void)
{
    static lv_checker_ops ops;
    static int ready = 0;

    if (!ready) {
        ops = g_extra_checker;
        ops.checker_id_hash = extra_fnv1a64(ops.checker_id);
        ready = 1;
    }
    return &ops;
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
    .plugin_id = "example.user.extrachecker",
    .plugin_id_hash = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved2 = 0u,
    .language = "c",
    .build_id = "m1-loop-negative-v1",
    .init = extra_init,
    .fini = NULL,
    .call = extra_call
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void)
{
    static lv_user_plugin_desc d;
    static int ready = 0;

    if (!ready) {
        d = g_desc;
        d.plugin_id_hash = extra_fnv1a64(d.plugin_id);
        ready = 1;
    }
    return &d;
}

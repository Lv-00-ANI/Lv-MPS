/* M5 fixture: a real user plugin loaded through kplug.meta_loader (hooks
 * BUSINESS only) exporting lvmps_dependencies_v1 with two dependency
 * declarations and one DIRECT service exposure claim (no compensation). */
#include "m5_deps_ext_common.h"

#include <lvmps/plugin/dependencies.h>
#include <lvmps/plugin/plugin.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PLUGIN_ID "user.m5.plain"
#define PLUGIN_HASH UINT64_C(0x197a66923f2efb98)

static int g_state;

static lv_err plain_init(const lv_user_plugin_env *env, void **instance_state)
{
    (void)env;
    *instance_state = &g_state;
    return LV_OK;
}

static lv_err plain_fini(void *instance_state)
{
    (void)instance_state;
    return LV_OK;
}

static lv_err plain_call(void *instance_state, const lv_user_call *call,
                         lv_user_call_result *out)
{
    (void)instance_state;
    (void)call;
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = (uint32_t)LV_USER_OUTCOME_PERFORMED;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

static const lv_user_plugin_desc k_base = {
    .api_version = LVMPS_USER_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = (uint32_t)LV_PLUGIN_HOOK_BUSINESS,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .reserved = 0u,
    .plugin_id = PLUGIN_ID,
    .plugin_id_hash = PLUGIN_HASH,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved2 = 0u,
    .language = "c",
    .build_id = "m5-ext-plain",
    .init = plain_init,
    .fini = plain_fini,
    .call = plain_call
};

static const char *const k_req_caps[1] = {"read"};
static const char *const k_opt_caps[1] = {"opt"};
static const char *const k_expo_caps[1] = {"serve"};

static const lv_dep_plugin_decl k_decls[2] = {
    {
        .struct_size = (uint32_t)sizeof(lv_dep_plugin_decl),
        .flags = (uint32_t)LV_DEP_PLUGIN_DECL_REQUIRED,
        .role = "client",
        .realm = M5_EXT_REALM,
        .service_key = "m5.svc.a",
        .protocol = {.protocol_id = "m5.proto", .protocol_version = 1u,
                     .content_hash = UINT64_C(0x1111),
                     .interface_hash = 0u},
        .required_capabilities = k_req_caps,
        .required_capability_count = 1u,
        .optional_capability_count = 1u,
        .optional_capabilities = k_opt_caps,
        .required_provider = {0u, 0u, 0u},
        .required_provider_gen = 0u,
        .required_backend = {0u, 0u, 0u},
        .required_backend_gen = 0u,
        .constraint_ref = UINT64_C(0x2222),
        .reserved = 0u,
        .reserved2 = 0u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_dep_plugin_decl),
        .flags = 0u,
        .role = "client",
        .realm = M5_EXT_REALM,
        .service_key = "m5.svc.b",
        .protocol = {.protocol_id = "m5.proto", .protocol_version = 1u,
                     .content_hash = UINT64_C(0x2222),
                     .interface_hash = 0u},
        .required_capabilities = NULL,
        .required_capability_count = 0u,
        .optional_capability_count = 0u,
        .optional_capabilities = NULL,
        .required_provider = {0u, 0u, 0u},
        .required_provider_gen = 0u,
        .required_backend = {0u, 0u, 0u},
        .required_backend_gen = 0u,
        .constraint_ref = 0u,
        .reserved = 0u,
        .reserved2 = 0u
    }
};

static const lv_service_exposure k_exposures[1] = {
    {
        .struct_size = (uint32_t)sizeof(lv_service_exposure),
        .flags = 0u,
        .realm = M5_EXT_REALM,
        .service_key = "m5.exposed",
        .protocol = {.protocol_id = "m5.expo", .protocol_version = 1u,
                     .content_hash = UINT64_C(0x3333),
                     .interface_hash = 0u},
        .provider_kind = (uint32_t)LV_DEP_PLUGIN_PROVIDER_DIRECT,
        .capability_count = 1u,
        .capabilities = k_expo_caps,
        .reserved = 0u,
        .reserved2 = 0u
    }
};

static const lv_dependencies_desc k_ext = {
    .api_version = LVMPS_DEPENDENCY_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_dependencies_desc),
    .flags = 0u,
    .plugin_id = PLUGIN_ID,
    .plugin_id_hash = PLUGIN_HASH,
    .plugin_version = 1u,
    .reserved = 0u,
    .dependency_decl_count = 2u,
    .service_exposure_count = 1u,
    .dependency_decls = k_decls,
    .service_exposures = k_exposures,
    .compensation = NULL,
    .reserved2 = 0u,
    .reserved3 = 0u
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void);
const lv_dependencies_desc *lvmps_dependencies_v1(void);

const lv_user_plugin_desc *lvmps_user_plugin_v1(void)
{
    return &k_base;
}

const lv_dependencies_desc *lvmps_dependencies_v1(void)
{
    return &k_ext;
}

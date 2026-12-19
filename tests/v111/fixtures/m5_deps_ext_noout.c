/* M5 fixture: user plugin that exports a compensation adapter but does NOT
 * declare LV_PLUGIN_HOOK_OUTBOUND in its base descriptor. The host must reject
 * registering it fail-closed (deps.host.outbound_missing). */
#include "m5_deps_ext_common.h"

#include <lvmps/plugin/dependencies.h>
#include <lvmps/plugin/plugin.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PLUGIN_ID "user.m5.noout"
#define PLUGIN_HASH UINT64_C(0x6b24084ae811445d)

static int g_state;

static lv_err noout_query(void *instance_state,
                          const lv_compensation_request *request,
                          lv_compensation_query_result *out, lv_diag *diag)
{
    (void)instance_state;
    (void)request;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = (uint32_t)LV_COMPENSATION_STATE_NOT_APPLIED;
    out->status = LV_OK;
    return LV_OK;
}

static lv_err noout_compensate(void *instance_state,
                               const lv_compensation_request *request,
                               lv_compensation_result *out, lv_diag *diag)
{
    (void)instance_state;
    (void)request;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_PENDING;
    out->state = (uint32_t)LV_COMPENSATION_STATE_PENDING;
    out->status = LV_OK;
    return LV_OK;
}

static const lv_compensation_ops k_comp = {
    .api_version = LVMPS_DEPENDENCY_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_compensation_ops),
    .flags = 0u,
    .caps = (uint32_t)(LV_COMPENSATION_CAP_QUERYABLE |
                       LV_COMPENSATION_CAP_IDEMPOTENT),
    .max_retries = 1u,
    .reserved = 0u,
    .query = noout_query,
    .compensate = noout_compensate,
    .verify = NULL
};

static lv_err noout_init(const lv_user_plugin_env *env, void **instance_state)
{
    (void)env;
    *instance_state = &g_state;
    return LV_OK;
}

static lv_err noout_fini(void *instance_state)
{
    (void)instance_state;
    return LV_OK;
}

static lv_err noout_call(void *instance_state, const lv_user_call *call,
                         lv_user_call_result *out)
{
    (void)instance_state;
    (void)call;
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = (uint32_t)LV_USER_OUTCOME_PERFORMED;
    out->status = LV_OK;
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
    .build_id = "m5-ext-noout",
    .init = noout_init,
    .fini = noout_fini,
    .call = noout_call
};

static const lv_dependencies_desc k_ext = {
    .api_version = LVMPS_DEPENDENCY_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_dependencies_desc),
    .flags = 0u,
    .plugin_id = PLUGIN_ID,
    .plugin_id_hash = PLUGIN_HASH,
    .plugin_version = 1u,
    .reserved = 0u,
    .dependency_decl_count = 0u,
    .service_exposure_count = 0u,
    .dependency_decls = NULL,
    .service_exposures = NULL,
    .compensation = &k_comp,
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

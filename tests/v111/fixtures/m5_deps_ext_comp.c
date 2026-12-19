/* M5 fixture: real user plugin exporting lvmps_dependencies_v1 with a
 * cross-domain compensation adapter. Hooks include OUTBOUND. Loaded directly
 * (kplug.meta_loader currently rejects OUTBOUND); the test supplies an ACTIVE
 * record through the integration resolver after calling the real init. */
#include "m5_deps_ext_common.h"

#include <lvmps/plugin/dependencies.h>
#include <lvmps/plugin/plugin.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#define PLUGIN_ID "user.m5.comp"
#define PLUGIN_HASH UINT64_C(0x6fcdbc69ef134c23)

static int g_state;
static int g_mode = (int)M5_EXT_MODE_OK;
static unsigned g_delay_ms;
static unsigned long long g_qc;
static unsigned long long g_cc;
static unsigned long long g_vc;

void m5_ext_set_mode(int mode);
void m5_ext_set_delay_ms(unsigned ms);
void m5_ext_get_counts(unsigned long long *q, unsigned long long *c,
                       unsigned long long *v);

void m5_ext_set_mode(int mode)
{
    g_mode = mode;
}

void m5_ext_set_delay_ms(unsigned ms)
{
    g_delay_ms = ms;
}

void m5_ext_get_counts(unsigned long long *q, unsigned long long *c,
                       unsigned long long *v)
{
    if (q != NULL) {
        *q = g_qc;
    }
    if (c != NULL) {
        *c = g_cc;
    }
    if (v != NULL) {
        *v = g_vc;
    }
}

static void ext_sleep_ms(unsigned ms)
{
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    (void)nanosleep(&ts, NULL);
}

static lv_err comp_query(void *instance_state,
                         const lv_compensation_request *request,
                         lv_compensation_query_result *out, lv_diag *diag)
{
    (void)instance_state;
    (void)request;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    g_qc += 1u;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    if (g_mode == (int)M5_EXT_MODE_ALREADY) {
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        out->observed_version = 5u;
        m5_ext_evidence(&out->evidence);
    } else {
        out->state = (uint32_t)LV_COMPENSATION_STATE_NOT_APPLIED;
    }
    return LV_OK;
}

static lv_err comp_compensate(void *instance_state,
                              const lv_compensation_request *request,
                              lv_compensation_result *out, lv_diag *diag)
{
    (void)instance_state;
    (void)request;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    g_cc += 1u;
    if (g_mode == (int)M5_EXT_MODE_BLOCK) {
        ext_sleep_ms(g_delay_ms);
    }
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    if (g_mode == (int)M5_EXT_MODE_OK || g_mode == (int)M5_EXT_MODE_BLOCK ||
        g_mode == (int)M5_EXT_MODE_VERIFY_FAIL ||
        g_mode == (int)M5_EXT_MODE_CB_ERROR) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        out->observed_version = 7u;
        m5_ext_evidence(&out->evidence);
        if (g_mode == (int)M5_EXT_MODE_CB_ERROR) {
            /* A non-OK callback status never implies completion, even when
             * the result fields claim it. */
            return LV_E_NOT_READY;
        }
    } else if (g_mode == (int)M5_EXT_MODE_ALREADY) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        out->observed_version = 7u;
        m5_ext_evidence(&out->evidence);
    } else if (g_mode == (int)M5_EXT_MODE_PENDING) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_PENDING;
        out->state = (uint32_t)LV_COMPENSATION_STATE_PENDING;
    } else if (g_mode == (int)M5_EXT_MODE_REFUSED) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_REFUSED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_APPLIED;
    } else {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_FAILED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_PARTIAL;
    }
    return LV_OK;
}

static lv_err comp_verify(void *instance_state,
                          const lv_compensation_request *request,
                          lv_compensation_verify_result *out, lv_diag *diag)
{
    (void)instance_state;
    (void)request;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    g_vc += 1u;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    if (g_mode == (int)M5_EXT_MODE_VERIFY_FAIL) {
        out->verified = 0u;
        out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
    } else {
        out->verified = 1u;
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        out->observed_version = 7u;
        m5_ext_evidence(&out->evidence);
    }
    return LV_OK;
}

static const lv_compensation_ops k_comp = {
    .api_version = LVMPS_DEPENDENCY_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_compensation_ops),
    .flags = 0u,
    .caps = (uint32_t)(LV_COMPENSATION_CAP_QUERYABLE |
                       LV_COMPENSATION_CAP_IDEMPOTENT |
                       LV_COMPENSATION_CAP_VERIFY |
                       LV_COMPENSATION_CAP_CROSS_DOMAIN |
                       LV_COMPENSATION_CAP_EXTERNAL),
    .max_retries = 2u,
    .reserved = 0u,
    .query = comp_query,
    .compensate = comp_compensate,
    .verify = comp_verify
};

static lv_err comp_init(const lv_user_plugin_env *env, void **instance_state)
{
    (void)env;
    *instance_state = &g_state;
    return LV_OK;
}

static lv_err comp_fini(void *instance_state)
{
    (void)instance_state;
    return LV_OK;
}

static lv_err comp_call(void *instance_state, const lv_user_call *call,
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
    .hooks = (uint32_t)(LV_PLUGIN_HOOK_BUSINESS | LV_PLUGIN_HOOK_OUTBOUND),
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
    .build_id = "m5-ext-comp",
    .init = comp_init,
    .fini = comp_fini,
    .call = comp_call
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

/* lv-MPS v1.11: kplug.decider_cic initial-material kernel C plugin wrapper.
 *
 * Built by build owner's v111-plugins target into
 * $(BUILD)/v111/kplug/kplug_decider_cic.so. This source is NOT compiled into
 * liblvmps_v111.a: the host loads it via the kernel plugin loader (dlopen) and
 * resolves lv-MPS/CIC symbols from the host executable (host exports symbols +
 * whole-archive static libraries). The wrapper only calls the adapter API
 * declared in cic/cic.h and the public M2 surface in kernel/cic.h (no lz2_*
 * types here).
 *
 * M2 shape: one kernel-material plugin instance creates a bounded CIC
 * judgement runtime (worker pool + in-memory verdict cache, allocated in
 * init/configure; no allocation on the decide path) and binds its decider view
 * to the judge supplied by the loader environment (LV_JUDGE_TYPE). Loading
 * order is type_system -> decider_cic -> base_checkers; init fails closed when
 * the judge is absent or binding fails. The M1 exports
 * (lvmps_kernel_plugin_v1 / lvmps_decider_cic_v1) are unchanged; M2 adds
 * lvmps_decider_cic_ops_v1 for pool/cache/config observation and one-time
 * pre-decision configuration.
 *
 * Single kernel-material instance per process (unchanged from M1): a second
 * init before fini fails closed. The runtime is destroyed on fini; ops/view
 * are NULL outside an active init..fini interval.
 */
#include "cic/cic.h"
#include "cic/cic_plugin.h"

#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/plugin.h>

#include <stdint.h>
#include <string.h>

typedef struct plugin_state {
    lv_judge *judge;
    uint32_t bound;
    uint32_t reserved;
} plugin_state;

static plugin_state g_cic_plugin_state;
static lv_cic_runtime *g_cic_runtime;

static lv_err cic_plugin_init(const lv_kernel_plugin_env *env,
                              void **instance_state);
static lv_err cic_plugin_fini(void *instance_state);

static const char *const k_deps[] = {LVMPS_CIC_DEP_TYPE_SYSTEM};

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = LV_KPLUG_KIND_DECIDER,
    .version = LVCIC_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = LVMPS_CIC_PLUGIN_ID,
    .plugin_id_hash = LVMPS_CIC_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = k_deps,
    .dependency_count = 1u,
    .reserved = 0u,
    .build_id = "lvcic-model-v1+m2",
    .init = cic_plugin_init,
    .fini = cic_plugin_fini
};

static lv_err cic_plugin_init(const lv_kernel_plugin_env *env,
                              void **instance_state)
{
    lv_cic_runtime *rt = NULL;
    lv_diag diag;
    lv_err rc;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (env == NULL) {
        return LV_E_INTERNAL;
    }
    if (env->judge == NULL) {
        /* Judge not configured: registration of the decider must not pretend
         * success. Startup fails closed. */
        return LV_E_NOT_READY;
    }
    if (g_cic_runtime != NULL || g_cic_plugin_state.bound != 0u) {
        return LV_E_NOT_READY; /* single kernel-material instance */
    }
    lvmps_diag_clear(&diag);
    rc = lvmps_cic_runtime_create(&rt, (uint32_t)LV_JUDGE_TYPE, NULL, &diag);
    if (rc != LV_OK || rt == NULL) {
        return rc != LV_OK ? rc : LV_E_INTERNAL;
    }
    rc = lvmps_judge_bind(env->judge, lvmps_cic_runtime_decider(rt), &diag);
    if (rc != LV_OK) {
        lvmps_cic_runtime_destroy(rt);
        return rc;
    }
    g_cic_runtime = rt;
    g_cic_plugin_state.judge = env->judge;
    g_cic_plugin_state.bound = 1u;
    *instance_state = &g_cic_plugin_state;
    return LV_OK;
}

static lv_err cic_plugin_fini(void *instance_state)
{
    lv_diag diag;
    lv_err rc = LV_OK;

    if (instance_state == NULL) {
        return LV_OK; /* init failed before state was published */
    }
    if (instance_state != &g_cic_plugin_state) {
        return LV_E_INTERNAL;
    }
    if (g_cic_plugin_state.bound != 0u && g_cic_plugin_state.judge != NULL) {
        lvmps_diag_clear(&diag);
        rc = lvmps_judge_unbind(g_cic_plugin_state.judge, LV_JUDGE_TYPE, &diag);
        if (rc == LV_E_STALE_HANDLE) {
            rc = LV_OK; /* already unbound: cleanup is idempotent */
        }
    }
    g_cic_plugin_state.judge = NULL;
    g_cic_plugin_state.bound = 0u;
    if (g_cic_runtime != NULL) {
        lvmps_cic_runtime_destroy(g_cic_runtime);
        g_cic_runtime = NULL;
    }
    return rc;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_decider *lvmps_decider_cic_v1(void)
{
    return g_cic_runtime != NULL ? lvmps_cic_runtime_decider(g_cic_runtime)
                                 : NULL;
}

const lv_cic_decider_ops *lvmps_decider_cic_ops_v1(void)
{
    if (g_cic_runtime == NULL || g_cic_plugin_state.bound == 0u) {
        return NULL;
    }
    return lvmps_cic_runtime_ops(g_cic_runtime);
}

/* lv-MPS v1.11: kplug.lifecycle initial-material kernel C plugin wrapper (M3).
 *
 * Built by v111-plugins into $(BUILD)/v111/kplug/kplug_lifecycle.so. This
 * source is NOT compiled into liblvmps_v111.a: the host loads it through the
 * kernel plugin loader (dlopen) and resolves the host helpers declared in
 * internal/lifecycle/lifecycle_internal.h from the host executable. The wrapper
 * only exports the kernel plugin entry, the lifecycle ops and the retire guard
 * ops; all service state lives in the host implementation, one instance per
 * loaded wrapper mapping. init creates an unconfigured lifecycle service and
 * an unconfigured retire guard; public configure() calls bind the callbacks,
 * tables and Cell registry. Either failure fails init closed.
 */
#include "internal/lifecycle/lifecycle_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>

#include <stddef.h>

static void *g_lifecycle_state;
static const lv_lifecycle_ops *g_lifecycle_ops;
static void *g_guard_state;
static const lv_retire_guard_ops *g_guard_ops;

static lv_err lifecycle_wrap_init(const lv_kernel_plugin_env *env,
                                  void **instance_state);
static lv_err lifecycle_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = LVMPS_LIFECYCLE_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = LVMPS_LIFECYCLE_PLUGIN_ID,
    .plugin_id_hash = LVMPS_LIFECYCLE_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = LVMPS_LIFECYCLE_PLUGIN_BUILD_ID,
    .init = lifecycle_wrap_init,
    .fini = lifecycle_wrap_fini
};

static lv_err lifecycle_wrap_init(const lv_kernel_plugin_env *env,
                                  void **instance_state)
{
    lv_err rc;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (env == NULL) {
        return LV_E_INTERNAL;
    }
    if (g_lifecycle_state != NULL || g_lifecycle_ops != NULL ||
        g_guard_state != NULL || g_guard_ops != NULL) {
        return LV_E_NOT_READY; /* one instance per loaded wrapper mapping */
    }
    rc = lvmps_lifecycle_service_create(env, &g_lifecycle_state,
                                        &g_lifecycle_ops);
    if (rc != LV_OK) {
        g_lifecycle_state = NULL;
        g_lifecycle_ops = NULL;
        return rc;
    }
    rc = lvmps_retire_guard_service_create(env, &g_guard_state, &g_guard_ops);
    if (rc != LV_OK) {
        (void)lvmps_lifecycle_service_destroy(g_lifecycle_state);
        g_lifecycle_state = NULL;
        g_lifecycle_ops = NULL;
        g_guard_state = NULL;
        g_guard_ops = NULL;
        return rc;
    }
    *instance_state = g_lifecycle_state;
    return LV_OK;
}

static lv_err lifecycle_wrap_fini(void *instance_state)
{
    lv_err rc;
    lv_err first = LV_OK;

    if (instance_state == NULL) {
        return LV_OK; /* init failed before state was published */
    }
    if (g_lifecycle_state == NULL || instance_state != g_lifecycle_state) {
        return LV_E_INTERNAL;
    }
    rc = lvmps_retire_guard_service_destroy(g_guard_state);
    g_guard_state = NULL;
    g_guard_ops = NULL;
    if (rc != LV_OK) {
        first = rc;
    }
    rc = lvmps_lifecycle_service_destroy(g_lifecycle_state);
    g_lifecycle_state = NULL;
    g_lifecycle_ops = NULL;
    if (rc != LV_OK && first == LV_OK) {
        first = rc;
    }
    return first;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_lifecycle_ops *lvmps_lifecycle_ops_v1(void);
const lv_retire_guard_ops *lvmps_retire_guard_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_lifecycle_ops *lvmps_lifecycle_ops_v1(void)
{
    return g_lifecycle_ops;
}

const lv_retire_guard_ops *lvmps_retire_guard_ops_v1(void)
{
    return g_guard_ops;
}

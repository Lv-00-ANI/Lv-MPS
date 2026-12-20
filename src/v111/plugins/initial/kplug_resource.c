/* lv-MPS v1.11: kplug.resource kernel C plugin wrapper (M10 C5/C6).
 *
 * Built by v111-plugins into $(BUILD)/v111/kplug/kplug_resource.so as a
 * standalone .so (not part of liblvmps_v111.a). Loaded through the kernel
 * plugin loader; host helpers declared in internal/ownership/ownership_internal.h
 * are resolved from the host executable at dlopen time. The wrapper exports
 * the kernel plugin entry, the service ops symbol LVMPS_OWNERSHIP_OPS_SYMBOL
 * (lvmps_ownership_ops_v1) and nothing else. All ownership state lives in the
 * service instances created by ops->open() in host memory.
 */
#include "internal/ownership/ownership_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/ownership.h>
#include <lvmps/kernel/plugin.h>

#include <stddef.h>

static void *g_ownership_state;
static const lv_ownership_ops *g_ownership_ops;

static lv_err resource_wrap_init(const lv_kernel_plugin_env *env,
                                 void **instance_state);
static lv_err resource_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_resource_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = LVMPS_OWNERSHIP_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = LVMPS_OWNERSHIP_PLUGIN_ID,
    .plugin_id_hash = LVMPS_OWNERSHIP_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = LVMPS_OWNERSHIP_PLUGIN_BUILD_ID,
    .init = resource_wrap_init,
    .fini = resource_wrap_fini
};

static lv_err resource_wrap_init(const lv_kernel_plugin_env *env,
                                 void **instance_state)
{
    lv_err rc;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_ownership_state != NULL || g_ownership_ops != NULL) {
        return LV_E_NOT_READY;
    }
    rc = lvmps_ownership_plugin_init(env, &g_ownership_state, &g_ownership_ops);
    if (rc != LV_OK) {
        g_ownership_state = NULL;
        g_ownership_ops = NULL;
        return rc;
    }
    *instance_state = g_ownership_state;
    return LV_OK;
}

static lv_err resource_wrap_fini(void *instance_state)
{
    lv_err rc;

    if (instance_state == NULL) {
        return LV_OK;
    }
    if (instance_state != g_ownership_state || g_ownership_ops == NULL) {
        return LV_E_INTERNAL;
    }
    rc = lvmps_ownership_plugin_fini(g_ownership_state);
    g_ownership_state = NULL;
    g_ownership_ops = NULL;
    return rc;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_ownership_ops *lvmps_ownership_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_resource_desc;
}

const lv_ownership_ops *lvmps_ownership_ops_v1(void)
{
    return g_ownership_ops;
}

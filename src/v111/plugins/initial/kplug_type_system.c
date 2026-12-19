/* lv-MPS v1.11: kplug.type_system initial-material kernel C plugin wrapper.
 *
 * Built by v111-plugins into $(BUILD)/v111/kplug/kplug_type_system.so. This
 * source is NOT compiled into liblvmps_v111.a: the host loads it through the
 * kernel plugin loader (dlopen) and resolves the host helpers declared in
 * internal/type/type_internal.h from the host executable (whole-archive
 * static libraries + -rdynamic). The wrapper only exports the kernel plugin
 * entry, the service ops symbol and the optional M3 retirement extension
 * symbol; all registry state lives in the host implementation, one instance
 * per loaded wrapper mapping.
 */
#include "internal/type/type_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>

#include <stddef.h>

static void *g_type_state;
static const lv_type_system_ops *g_type_ops;
static const char *const k_type_deps[] = {LVMPS_TYPE_DEP_KERNEL_AUTH};

static lv_err type_wrap_init(const lv_kernel_plugin_env *env,
                             void **instance_state);
static lv_err type_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_type_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = LVMPS_TYPE_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = LVMPS_TYPE_PLUGIN_ID,
    .plugin_id_hash = LVMPS_TYPE_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = k_type_deps,
    .dependency_count = 1u,
    .reserved = 0u,
    .build_id = LVMPS_TYPE_PLUGIN_BUILD_ID,
    .init = type_wrap_init,
    .fini = type_wrap_fini
};

static lv_err type_wrap_init(const lv_kernel_plugin_env *env,
                             void **instance_state)
{
    lv_err rc;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_type_state != NULL || g_type_ops != NULL) {
        return LV_E_NOT_READY;
    }
    rc = lvmps_type_plugin_init(env, &g_type_state, &g_type_ops);
    if (rc != LV_OK) {
        g_type_state = NULL;
        g_type_ops = NULL;
        return rc;
    }
    *instance_state = g_type_state;
    return LV_OK;
}

static lv_err type_wrap_fini(void *instance_state)
{
    lv_err rc;

    if (instance_state == NULL) {
        return LV_OK;
    }
    if (instance_state != g_type_state) {
        return LV_E_INTERNAL;
    }
    rc = lvmps_type_plugin_fini(g_type_state);
    g_type_state = NULL;
    g_type_ops = NULL;
    return rc;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_type_system_ops *lvmps_type_system_ops_v1(void);
const lv_type_retire_ops *lvmps_type_system_retire_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_type_desc;
}

const lv_type_system_ops *lvmps_type_system_ops_v1(void)
{
    return g_type_ops;
}

const lv_type_retire_ops *lvmps_type_system_retire_ops_v1(void)
{
    return lvmps_type_plugin_retire_ops(g_type_state);
}

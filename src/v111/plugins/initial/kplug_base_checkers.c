/* lv-MPS v1.11: kplug.base_checkers initial-material kernel C plugin wrapper.
 *
 * Built by v111-plugins into $(BUILD)/v111/kplug/kplug_base_checkers.so; not
 * compiled into liblvmps_v111.a. Exports the kernel plugin entry and the base
 * checkers ops symbol; the install callback and base checker implementations
 * are host-exported (internal/type/type_internal.h), one instance per loaded
 * wrapper mapping.
 */
#include "internal/type/type_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>

#include <stddef.h>

static void *g_bc_state;
static const lv_base_checkers_ops *g_bc_ops;
static const char *const k_bc_deps[] = {LVMPS_TYPE_DEP_DECIDER_CIC};

static lv_err bc_wrap_init(const lv_kernel_plugin_env *env,
                           void **instance_state);
static lv_err bc_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_bc_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = LVMPS_TYPE_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = LVMPS_BASE_CHECKERS_PLUGIN_ID,
    .plugin_id_hash = LVMPS_BASE_CHECKERS_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = k_bc_deps,
    .dependency_count = 1u,
    .reserved = 0u,
    .build_id = LVMPS_TYPE_PLUGIN_BUILD_ID,
    .init = bc_wrap_init,
    .fini = bc_wrap_fini
};

static lv_err bc_wrap_init(const lv_kernel_plugin_env *env,
                           void **instance_state)
{
    lv_err rc;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_bc_state != NULL || g_bc_ops != NULL) {
        return LV_E_NOT_READY;
    }
    rc = lvmps_base_checkers_plugin_init(env, &g_bc_state, &g_bc_ops);
    if (rc != LV_OK) {
        g_bc_state = NULL;
        g_bc_ops = NULL;
        return rc;
    }
    *instance_state = g_bc_state;
    return LV_OK;
}

static lv_err bc_wrap_fini(void *instance_state)
{
    lv_err rc;

    if (instance_state == NULL) {
        return LV_OK;
    }
    if (instance_state != g_bc_state) {
        return LV_E_INTERNAL;
    }
    rc = lvmps_base_checkers_plugin_fini(g_bc_state);
    g_bc_state = NULL;
    g_bc_ops = NULL;
    return rc;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_base_checkers_ops *lvmps_base_checkers_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_bc_desc;
}

const lv_base_checkers_ops *lvmps_base_checkers_ops_v1(void)
{
    return g_bc_ops;
}

/* lv-MPS v1.11: kplug.bridge kernel C plugin wrapper (M10 C6 / WP-07).
 *
 * Built as $(BUILD)/v111/kplug/kplug_bridge.so and loaded through the real
 * kernel plugin loader. Exports the kernel plugin entry, the public bridge
 * service entry LVMPS_BRIDGE_SYMBOL (the Python bridge ops table; the public
 * contract's bridge entry) and the C identity bridge entry
 * lvmps_bridge_c_identity_v1 (FAST identity bridge). Both tables are
 * host-owned; the wrapper validates and publishes them and owns no bridge or
 * interpreter state. Calling ops->init() remains the caller's operation.
 */
#include "internal/initial/initial_host_ops.h"

#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define KP_BRIDGE_ID "kplug.bridge"
#define KP_BRIDGE_ID_HASH UINT64_C(0xdd4d9a90e83e9bc9)
#define KP_BRIDGE_VERSION 1u

static int g_bridge_sentinel;
static void *g_bridge_state;
static const lv_bridge_ops *g_bridge_ops;
static const lv_bridge_ops *g_bridge_c_ops;

static lv_err bridge_wrap_init(const lv_kernel_plugin_env *env,
                               void **instance_state);
static lv_err bridge_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = KP_BRIDGE_VERSION,
    .flags = 0u,
    .plugin_id = KP_BRIDGE_ID,
    .plugin_id_hash = KP_BRIDGE_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m10-wp07-kplug-bridge-v1",
    .init = bridge_wrap_init,
    .fini = bridge_wrap_fini
};

static int bridge_ops_valid(const lv_bridge_ops *ops, uint32_t language,
                            uint32_t path_class)
{
    if (ops == NULL || ops->api_version != LVMPS_BRIDGE_API_VERSION ||
        ops->language != language || ops->path_class != path_class ||
        ops->bridge_id == NULL || ops->bridge_id[0] == '\0' ||
        ops->bridge_id_hash !=
            lvmps_fnv1a64(ops->bridge_id, strlen(ops->bridge_id)) ||
        ops->version == 0u || ops->init == NULL || ops->invoke == NULL ||
        ops->fini == NULL) {
        return 0;
    }
    return 1;
}

static lv_err bridge_wrap_init(const lv_kernel_plugin_env *env,
                               void **instance_state)
{
    const lv_bridge_ops *py;
    const lv_bridge_ops *c;

    if (instance_state == NULL || env == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_bridge_state != NULL || g_bridge_ops != NULL ||
        g_bridge_c_ops != NULL) {
        return LV_E_NOT_READY;
    }
    py = lvmps_initial_host_bridge_python_ops();
    c = lvmps_initial_host_bridge_c_ops();
    if (!bridge_ops_valid(py, (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON,
                          (uint32_t)LV_BRIDGE_SLOW) ||
        !bridge_ops_valid(c, (uint32_t)LV_BRIDGE_LANGUAGE_C,
                          (uint32_t)LV_BRIDGE_FAST)) {
        return LV_E_NOT_READY;
    }
    g_bridge_ops = py;
    g_bridge_c_ops = c;
    g_bridge_state = &g_bridge_sentinel;
    *instance_state = g_bridge_state;
    return LV_OK;
}

static lv_err bridge_wrap_fini(void *instance_state)
{
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (g_bridge_state == NULL || instance_state != g_bridge_state) {
        return LV_E_INTERNAL;
    }
    g_bridge_state = NULL;
    g_bridge_ops = NULL;
    g_bridge_c_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_bridge_ops *lvmps_bridge_v1(void);
const lv_bridge_ops *lvmps_bridge_c_identity_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_bridge_ops *lvmps_bridge_v1(void)
{
    return g_bridge_ops;
}

const lv_bridge_ops *lvmps_bridge_c_identity_v1(void)
{
    return g_bridge_c_ops;
}

/* lv-MPS v1.11: kplug.store kernel C plugin wrapper (M10 C6 / WP-07).
 *
 * Built as $(BUILD)/v111/kplug/kplug_store.so and loaded through the real
 * kernel plugin loader. Exports the kernel plugin entry and the storage ops
 * table LVMPS_STORE_OPS_SYMBOL. The wrapper owns no storage state; host ops
 * open() creates the store handle from its config.
 */
#include "internal/initial/initial_host_ops.h"

#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/store.h>

#include <stddef.h>
#include <stdint.h>

#define KP_STORE_ID "kplug.store"
#define KP_STORE_ID_HASH UINT64_C(0x32b3e8441cce81dd)
#define KP_STORE_VERSION 1u

static int g_store_sentinel;
static void *g_store_state;
static const lv_store_ops *g_store_ops;

static lv_err store_wrap_init(const lv_kernel_plugin_env *env,
                              void **instance_state);
static lv_err store_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = KP_STORE_VERSION,
    .flags = 0u,
    .plugin_id = KP_STORE_ID,
    .plugin_id_hash = KP_STORE_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m10-wp07-kplug-store-v1",
    .init = store_wrap_init,
    .fini = store_wrap_fini
};

static lv_err store_wrap_init(const lv_kernel_plugin_env *env,
                              void **instance_state)
{
    const lv_store_ops *ops;

    if (instance_state == NULL || env == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_store_state != NULL || g_store_ops != NULL) {
        return LV_E_NOT_READY;
    }
    ops = lvmps_initial_host_store_ops();
    if (ops == NULL || ops->api_version != LVMPS_STORE_API_VERSION ||
        ops->struct_size != (uint32_t)sizeof(lv_store_ops) ||
        ops->open == NULL || ops->close == NULL || ops->caps == NULL ||
        ops->publish_object == NULL || ops->append_log == NULL ||
        ops->scan_log == NULL || ops->sync == NULL) {
        return LV_E_NOT_READY;
    }
    g_store_ops = ops;
    g_store_state = &g_store_sentinel;
    *instance_state = g_store_state;
    return LV_OK;
}

static lv_err store_wrap_fini(void *instance_state)
{
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (g_store_state == NULL || instance_state != g_store_state) {
        return LV_E_INTERNAL;
    }
    g_store_state = NULL;
    g_store_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_store_ops *lvmps_store_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_store_ops *lvmps_store_ops_v1(void)
{
    return g_store_ops;
}

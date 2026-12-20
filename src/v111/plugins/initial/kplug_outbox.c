/* lv-MPS v1.11: kplug.outbox kernel C plugin wrapper (M10 C6 / WP-07).
 *
 * Built as $(BUILD)/v111/kplug/kplug_outbox.so and loaded through the real
 * kernel plugin loader. Exports the kernel plugin entry and the per-config
 * outbox ops table LVMPS_OUTBOX_OPS_SYMBOL. The table is host-owned and its
 * open() creates the service handle; the wrapper owns no outbox state. This
 * wrapper is kernel material: kplug.outbox is not user-replaceable.
 */
#include "internal/initial/initial_host_ops.h"

#include <lvmps/common.h>
#include <lvmps/kernel/outbox.h>
#include <lvmps/kernel/plugin.h>

#include <stddef.h>
#include <stdint.h>

#define KP_OUTBOX_ID "kplug.outbox"
#define KP_OUTBOX_ID_HASH UINT64_C(0xad33a15bf42c50d9)
#define KP_OUTBOX_VERSION 1u

static int g_outbox_sentinel;
static void *g_outbox_state;
static const lv_outbox_ops *g_outbox_ops;

static lv_err outbox_wrap_init(const lv_kernel_plugin_env *env,
                               void **instance_state);
static lv_err outbox_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = KP_OUTBOX_VERSION,
    .flags = 0u,
    .plugin_id = KP_OUTBOX_ID,
    .plugin_id_hash = KP_OUTBOX_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m10-wp07-kplug-outbox-v1",
    .init = outbox_wrap_init,
    .fini = outbox_wrap_fini
};

static lv_err outbox_wrap_init(const lv_kernel_plugin_env *env,
                               void **instance_state)
{
    const lv_outbox_ops *ops;

    if (instance_state == NULL || env == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_outbox_state != NULL || g_outbox_ops != NULL) {
        return LV_E_NOT_READY;
    }
    ops = lvmps_initial_host_outbox_ops();
    if (ops == NULL || ops->api_version != LVMPS_OUTBOX_API_VERSION ||
        ops->struct_size != (uint32_t)sizeof(lv_outbox_ops) ||
        ops->open == NULL || ops->close == NULL || ops->register_adapter == NULL ||
        ops->submit == NULL || ops->persist == NULL || ops->arm == NULL ||
        ops->send == NULL || ops->export_pending == NULL ||
        ops->get_record == NULL || ops->stats == NULL) {
        return LV_E_NOT_READY;
    }
    g_outbox_ops = ops;
    g_outbox_state = &g_outbox_sentinel;
    *instance_state = g_outbox_state;
    return LV_OK;
}

static lv_err outbox_wrap_fini(void *instance_state)
{
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (g_outbox_state == NULL || instance_state != g_outbox_state) {
        return LV_E_INTERNAL;
    }
    g_outbox_state = NULL;
    g_outbox_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_outbox_ops *lvmps_outbox_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_outbox_ops *lvmps_outbox_ops_v1(void)
{
    return g_outbox_ops;
}

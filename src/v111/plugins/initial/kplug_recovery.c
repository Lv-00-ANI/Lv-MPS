/* lv-MPS v1.11: kplug.recovery kernel C plugin wrapper (M10 C6 / WP-07).
 *
 * Built as $(BUILD)/v111/kplug/kplug_recovery.so and loaded through the real
 * kernel plugin loader. Exports the kernel plugin entry and the recovery ops
 * table LVMPS_RECOVERY_OPS_SYMBOL. The wrapper owns no recovery state; open()
 * on the host ops creates the service handle from its config.
 */
#include "internal/initial/initial_host_ops.h"

#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/recovery.h>

#include <stddef.h>
#include <stdint.h>

#define KP_RECOVERY_ID "kplug.recovery"
#define KP_RECOVERY_ID_HASH UINT64_C(0xd897d09f27e1e1e3)
#define KP_RECOVERY_VERSION 1u

static int g_recovery_sentinel;
static void *g_recovery_wrap_state;
static const lv_recovery_ops *g_recovery_ops;

static lv_err recovery_wrap_init(const lv_kernel_plugin_env *env,
                                 void **instance_state);
static lv_err recovery_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = KP_RECOVERY_VERSION,
    .flags = 0u,
    .plugin_id = KP_RECOVERY_ID,
    .plugin_id_hash = KP_RECOVERY_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m10-wp07-kplug-recovery-v1",
    .init = recovery_wrap_init,
    .fini = recovery_wrap_fini
};

static lv_err recovery_wrap_init(const lv_kernel_plugin_env *env,
                                 void **instance_state)
{
    const lv_recovery_ops *ops;

    if (instance_state == NULL || env == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_recovery_wrap_state != NULL || g_recovery_ops != NULL) {
        return LV_E_NOT_READY;
    }
    ops = lvmps_initial_host_recovery_ops();
    if (ops == NULL || ops->api_version != LVMPS_RECOVERY_API_VERSION ||
        ops->struct_size != (uint32_t)sizeof(lv_recovery_ops) ||
        ops->open == NULL || ops->close == NULL || ops->run == NULL ||
        ops->backfill == NULL || ops->transfer == NULL ||
        ops->list_pending == NULL || ops->list_reconcile == NULL) {
        return LV_E_NOT_READY;
    }
    g_recovery_ops = ops;
    g_recovery_wrap_state = &g_recovery_sentinel;
    *instance_state = g_recovery_wrap_state;
    return LV_OK;
}

static lv_err recovery_wrap_fini(void *instance_state)
{
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (g_recovery_wrap_state == NULL ||
        instance_state != g_recovery_wrap_state) {
        return LV_E_INTERNAL;
    }
    g_recovery_wrap_state = NULL;
    g_recovery_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_recovery_ops *lvmps_recovery_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_recovery_ops *lvmps_recovery_ops_v1(void)
{
    return g_recovery_ops;
}

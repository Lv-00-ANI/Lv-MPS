/* lv-MPS v1.11: kplug.faults kernel C plugin wrapper (M10 C6 / WP-07).
 *
 * Built as $(BUILD)/v111/kplug/kplug_faults.so and loaded through the real
 * kernel plugin loader. Exports the kernel plugin entry and the full-field
 * fault service ops table LVMPS_FAULTS_OPS_SYMBOL. The wrapper is kernel
 * material and owns no fault state; open() on the host ops creates a service
 * handle.
 */
#include "internal/initial/initial_host_ops.h"

#include <lvmps/common.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/plugin.h>

#include <stddef.h>
#include <stdint.h>

#define KP_FAULTS_ID "kplug.faults"
#define KP_FAULTS_ID_HASH UINT64_C(0x6b5c86922f01aa81)
#define KP_FAULTS_VERSION 1u

static int g_faults_sentinel;
static void *g_faults_state;
static const lv_faults_ops *g_faults_ops;

static lv_err faults_wrap_init(const lv_kernel_plugin_env *env,
                               void **instance_state);
static lv_err faults_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = KP_FAULTS_VERSION,
    .flags = 0u,
    .plugin_id = KP_FAULTS_ID,
    .plugin_id_hash = KP_FAULTS_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m10-wp07-kplug-faults-v1",
    .init = faults_wrap_init,
    .fini = faults_wrap_fini
};

static lv_err faults_wrap_init(const lv_kernel_plugin_env *env,
                               void **instance_state)
{
    const lv_faults_ops *ops;

    if (instance_state == NULL || env == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_faults_state != NULL || g_faults_ops != NULL) {
        return LV_E_NOT_READY;
    }
    ops = lvmps_initial_host_faults_ops();
    if (ops == NULL || ops->api_version != LVMPS_FAULTS_API_VERSION ||
        ops->struct_size != (uint32_t)sizeof(lv_faults_ops) ||
        ops->open == NULL || ops->close == NULL || ops->emit == NULL ||
        ops->get_fact == NULL || ops->count_facts == NULL ||
        ops->default_action == NULL || ops->stats == NULL) {
        return LV_E_NOT_READY;
    }
    g_faults_ops = ops;
    g_faults_state = &g_faults_sentinel;
    *instance_state = g_faults_state;
    return LV_OK;
}

static lv_err faults_wrap_fini(void *instance_state)
{
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (g_faults_state == NULL || instance_state != g_faults_state) {
        return LV_E_INTERNAL;
    }
    g_faults_state = NULL;
    g_faults_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_faults_ops *lvmps_faults_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_faults_ops *lvmps_faults_ops_v1(void)
{
    return g_faults_ops;
}

/* lv-MPS v1.11: kplug.protocol_system kernel C plugin wrapper.
 *
 * Built by v111-plugins into $(BUILD)/v111/kplug/kplug_protocol_system.so.
 * This source is NOT compiled into liblvmps_v111.a: the host loads it through
 * the kernel plugin loader and resolves the lvmps_* helpers declared in
 * internal/protocol/protocol_internal.h from the host executable
 * (whole-archive + -rdynamic). The wrapper exports only the kernel plugin
 * entry and lvmps_protocol_system_ops_v1(); all registry state lives in the
 * host implementation, one instance per loaded wrapper mapping. configure()
 * binds the instance to its caller's arena/cells/gate key for the assembly
 * host binding table; destroy() unregisters it.
 */
#include "internal/protocol/protocol_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>

#include <stdint.h>

#define LVMPS_PROTOCOL_SYSTEM_PLUGIN_ID "kplug.protocol_system"
#define LVMPS_PROTOCOL_SYSTEM_PLUGIN_ID_HASH UINT64_C(0xc60155dc4e9300dc)

static void *g_protocol_system_state;
static const lv_protocol_system_ops *g_protocol_system_ops;

static lv_err protocol_system_plugin_init(const lv_kernel_plugin_env *env,
                                          void **instance_state);
static lv_err protocol_system_plugin_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = LV_KPLUG_KIND_GENERIC,
    .version = 1u,
    .flags = 0u,
    .plugin_id = LVMPS_PROTOCOL_SYSTEM_PLUGIN_ID,
    .plugin_id_hash = LVMPS_PROTOCOL_SYSTEM_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m3-protocol-system-v1",
    .init = protocol_system_plugin_init,
    .fini = protocol_system_plugin_fini
};

static lv_err protocol_system_plugin_init(const lv_kernel_plugin_env *env,
                                          void **instance_state) {
    void *state = NULL;
    const lv_protocol_system_ops *ops = NULL;
    lv_err err;

    if (instance_state == NULL || env == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_protocol_system_state != NULL || g_protocol_system_ops != NULL) {
        return LV_E_NOT_READY; /* one instance per loaded wrapper mapping */
    }
    err = lvmps_protocol_system_create(&state, &ops);
    if (err != LV_OK) {
        g_protocol_system_state = NULL;
        g_protocol_system_ops = NULL;
        return err;
    }
    g_protocol_system_state = state;
    g_protocol_system_ops = ops;
    *instance_state = state;
    return LV_OK;
}

static lv_err protocol_system_plugin_fini(void *instance_state) {
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (g_protocol_system_state == NULL ||
        instance_state != g_protocol_system_state) {
        return LV_E_INTERNAL;
    }
    lvmps_protocol_system_destroy(g_protocol_system_state);
    g_protocol_system_state = NULL;
    g_protocol_system_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_protocol_system_ops *lvmps_protocol_system_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void) {
    return &k_desc;
}

const lv_protocol_system_ops *lvmps_protocol_system_ops_v1(void) {
    return g_protocol_system_ops;
}

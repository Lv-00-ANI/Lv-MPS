/* lv-MPS v1.11: kplug.control initial-material kernel C plugin wrapper.
 *
 * Built by v111-plugins into $(BUILD)/v111/kplug/kplug_control.so; not
 * compiled into liblvmps_v111.a. Exports lvmps_kernel_plugin_v1() and
 * lvmps_control_ops_v1() (the lv_control_ops table; open() creates the
 * per-config service handle). The wrapper owns one loaded instance; the
 * service ops are stateless apart from the handle so no loader environment
 * state is required. The plugin id hash is FNV-1a 64 of "kplug.control"
 * (0x9f8009b32683fc31).
 *
 * ASCII-only. */
#include "internal/process/control_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/process.h>

#include <stdint.h>

#define LVMPS_CONTROL_PLUGIN_VERSION 1u
#define LVMPS_CONTROL_PLUGIN_ID_HASH UINT64_C(0x9f8009b32683fc31)

static void *g_control_state;
static const lv_control_ops *g_control_ops;
static int g_control_sentinel;

static lv_err kplug_control_init(const lv_kernel_plugin_env *env,
                                 void **instance_state);
static lv_err kplug_control_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = LV_KPLUG_KIND_GENERIC,
    .version = LVMPS_CONTROL_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = "kplug.control",
    .plugin_id_hash = LVMPS_CONTROL_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m6c-control-v1",
    .init = kplug_control_init,
    .fini = kplug_control_fini
};

static lv_err kplug_control_init(const lv_kernel_plugin_env *env,
                                 void **instance_state)
{
    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (env == NULL) {
        return LV_E_INTERNAL;
    }
    if (g_control_state != NULL || g_control_ops != NULL) {
        return LV_E_NOT_READY; /* one service instance per loaded mapping */
    }
    g_control_ops = lvmps_control_ops_v1();
    if (g_control_ops == NULL ||
        g_control_ops->api_version != LVMPS_CONTROL_API_VERSION ||
        g_control_ops->struct_size != (uint32_t)sizeof(lv_control_ops)) {
        g_control_ops = NULL;
        return LV_E_INTERNAL;
    }
    g_control_state = &g_control_sentinel;
    *instance_state = g_control_state;
    return LV_OK;
}

static lv_err kplug_control_fini(void *instance_state)
{
    if (instance_state == NULL) {
        return LV_OK; /* init failed before state was published */
    }
    if (g_control_state == NULL || instance_state != g_control_state) {
        return LV_E_INTERNAL;
    }
    g_control_state = NULL;
    g_control_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_control_ops *lvmps_control_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_control_ops *lvmps_control_ops_v1(void)
{
    return g_control_ops;
}

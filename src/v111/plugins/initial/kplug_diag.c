/* lv-MPS v1.11: kplug.diag kernel C plugin wrapper (M10 C6 / WP-07).
 *
 * Built as $(BUILD)/v111/kplug/kplug_diag.so and loaded through the real
 * kernel plugin loader. diag has no separate public service ops symbol: the
 * observation/diagnostic facility is host-owned (internal diag/perf surface).
 * init binds to that real facility by taking a snapshot (must return LV_OK);
 * if the facility is missing or broken init fails closed. No verdict, counter
 * or diagnostic state is changed by the wrapper or by init.
 */
#include "internal/diag/perf_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define KP_DIAG_ID "kplug.diag"
#define KP_DIAG_ID_HASH UINT64_C(0x3b39a01104ea7293)
#define KP_DIAG_VERSION 1u

static int g_diag_sentinel;
static void *g_diag_state;

static lv_err diag_wrap_init(const lv_kernel_plugin_env *env,
                             void **instance_state);
static lv_err diag_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = KP_DIAG_VERSION,
    .flags = 0u,
    .plugin_id = KP_DIAG_ID,
    .plugin_id_hash = KP_DIAG_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m10-wp07-kplug-diag-v1",
    .init = diag_wrap_init,
    .fini = diag_wrap_fini
};

static lv_err diag_wrap_init(const lv_kernel_plugin_env *env,
                             void **instance_state)
{
    lvmps_perf_snapshot_t snap;
    lv_err rc;

    if (instance_state == NULL || env == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_diag_state != NULL) {
        return LV_E_NOT_READY;
    }
    memset(&snap, 0, sizeof(snap));
    snap.struct_size = (uint32_t)sizeof(snap);
    rc = lvmps_perf_snapshot(&snap);
    if (rc != LV_OK || snap.struct_size != (uint32_t)sizeof(snap) ||
        snap.trace_capacity != (uint32_t)LVMPS_PERF_TRACE_CAP) {
        return LV_E_NOT_READY;
    }
    g_diag_state = &g_diag_sentinel;
    *instance_state = g_diag_state;
    return LV_OK;
}

static lv_err diag_wrap_fini(void *instance_state)
{
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (g_diag_state == NULL || instance_state != g_diag_state) {
        return LV_E_INTERNAL;
    }
    g_diag_state = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

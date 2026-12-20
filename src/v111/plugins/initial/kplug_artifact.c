/* lv-MPS v1.11: kplug.artifact kernel C plugin wrapper (M10 C6 / WP-07).
 *
 * Built as $(BUILD)/v111/kplug/kplug_artifact.so and loaded through the real
 * kernel plugin loader. Exports the kernel plugin entry and the artifact ops
 * template LVMPS_ARTIFACT_OPS_SYMBOL (ctx NULL; callers obtain a bound ops
 * table from the artifact provider open entry). The wrapper owns no artifact
 * state and clears its published pointer on unload.
 */
#include "internal/initial/initial_host_ops.h"

#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/plugin.h>

#include <stddef.h>
#include <stdint.h>

#define KP_ARTIFACT_ID "kplug.artifact"
#define KP_ARTIFACT_ID_HASH UINT64_C(0xfcb1faa0ba88b9a6)
#define KP_ARTIFACT_VERSION 1u

static int g_artifact_sentinel;
static void *g_artifact_state;
static const lv_artifact_ops *g_artifact_ops;

static lv_err artifact_wrap_init(const lv_kernel_plugin_env *env,
                                 void **instance_state);
static lv_err artifact_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = KP_ARTIFACT_VERSION,
    .flags = 0u,
    .plugin_id = KP_ARTIFACT_ID,
    .plugin_id_hash = KP_ARTIFACT_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m10-wp07-kplug-artifact-v1",
    .init = artifact_wrap_init,
    .fini = artifact_wrap_fini
};

static lv_err artifact_wrap_init(const lv_kernel_plugin_env *env,
                                 void **instance_state)
{
    const lv_artifact_ops *ops;

    if (instance_state == NULL || env == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_artifact_state != NULL || g_artifact_ops != NULL) {
        return LV_E_NOT_READY;
    }
    ops = lvmps_initial_host_artifact_ops();
    if (ops == NULL || ops->api_version != LVMPS_ARTIFACT_API_VERSION ||
        ops->struct_size != (uint32_t)sizeof(lv_artifact_ops) ||
        ops->put == NULL || ops->verify == NULL || ops->locate == NULL ||
        ops->verify_image_artifacts == NULL ||
        ops->encode_release_manifest == NULL || ops->verify_release == NULL ||
        ops->check_reproducible == NULL || ops->publish_release == NULL) {
        return LV_E_NOT_READY;
    }
    g_artifact_ops = ops;
    g_artifact_state = &g_artifact_sentinel;
    *instance_state = g_artifact_state;
    return LV_OK;
}

static lv_err artifact_wrap_fini(void *instance_state)
{
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (g_artifact_state == NULL || instance_state != g_artifact_state) {
        return LV_E_INTERNAL;
    }
    g_artifact_state = NULL;
    g_artifact_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_artifact_ops *lvmps_artifact_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_artifact_ops *lvmps_artifact_ops_v1(void)
{
    return g_artifact_ops;
}

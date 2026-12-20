/* lv-MPS v1.11: kplug.effects kernel C plugin wrapper (M10 C6 / WP-07).
 *
 * Built as $(BUILD)/v111/kplug/kplug_effects.so and loaded through the real
 * kernel plugin loader. Exports the kernel plugin entry, the effect ops symbol
 * LVMPS_EFFECT_OPS_SYMBOL and the optional revocation ops symbol
 * LVMPS_REVOCATION_OPS_SYMBOL (same wrapper, same loaded lifetime). Both ops
 * tables are host-owned; the wrapper validates and publishes them, owns no
 * service state, and clears its published pointers on unload.
 */
#include "internal/initial/initial_host_ops.h"

#include <lvmps/common.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/revocation.h>

#include <stddef.h>
#include <stdint.h>

#define KP_EFFECTS_ID "kplug.effects"
#define KP_EFFECTS_ID_HASH UINT64_C(0xc338ce8380cc71d2)
#define KP_EFFECTS_VERSION 1u

static int g_effects_sentinel;
static void *g_effects_state;
static const lv_effect_ops *g_effects_ops;
static const lv_revocation_ops *g_revocation_ops;

static lv_err effects_wrap_init(const lv_kernel_plugin_env *env,
                                void **instance_state);
static lv_err effects_wrap_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = KP_EFFECTS_VERSION,
    .flags = 0u,
    .plugin_id = KP_EFFECTS_ID,
    .plugin_id_hash = KP_EFFECTS_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m10-wp07-kplug-effects-v1",
    .init = effects_wrap_init,
    .fini = effects_wrap_fini
};

static lv_err effects_wrap_init(const lv_kernel_plugin_env *env,
                                void **instance_state)
{
    const lv_effect_ops *ops;
    const lv_revocation_ops *rev;

    if (instance_state == NULL || env == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_effects_state != NULL || g_effects_ops != NULL ||
        g_revocation_ops != NULL) {
        return LV_E_NOT_READY; /* one loaded instance per wrapper mapping */
    }
    ops = lvmps_initial_host_effect_ops();
    rev = lvmps_initial_host_revocation_ops();
    if (ops == NULL || rev == NULL ||
        ops->api_version != LVMPS_EFFECT_API_VERSION ||
        ops->struct_size != (uint32_t)sizeof(lv_effect_ops) ||
        ops->open == NULL || ops->close == NULL ||
        ops->apply_effect == NULL || ops->dispose == NULL ||
        ops->stats == NULL ||
        rev->api_version != LVMPS_REVOCATION_API_VERSION ||
        rev->struct_size != (uint32_t)sizeof(lv_revocation_ops) ||
        rev->configure == NULL || rev->begin == NULL || rev->run == NULL ||
        rev->get == NULL) {
        return LV_E_NOT_READY;
    }
    g_effects_ops = ops;
    g_revocation_ops = rev;
    g_effects_state = &g_effects_sentinel;
    *instance_state = g_effects_state;
    return LV_OK;
}

static lv_err effects_wrap_fini(void *instance_state)
{
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (g_effects_state == NULL || instance_state != g_effects_state) {
        return LV_E_INTERNAL;
    }
    g_effects_state = NULL;
    g_effects_ops = NULL;
    g_revocation_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_effect_ops *lvmps_effect_ops_v1(void);
const lv_revocation_ops *lvmps_revocation_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_effect_ops *lvmps_effect_ops_v1(void)
{
    return g_effects_ops;
}

const lv_revocation_ops *lvmps_revocation_ops_v1(void)
{
    return g_revocation_ops;
}

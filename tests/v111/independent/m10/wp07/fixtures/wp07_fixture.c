/* lv-MPS M10 WP-07 independent hostile/control kernel-plugin fixtures.
 * Compiled into separate .so artifacts with -DWP07_VARIANT=<n>; these are
 * verification-side fixtures only and are never part of the product tree. */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>
#include <stddef.h>
#include <stdint.h>

#ifndef WP07_VARIANT
#define WP07_VARIANT 1
#endif

#if WP07_VARIANT == 1
#define FX_ID "kplug.unlisted_probe"
#define FX_HASH UINT64_C(0xb9ecdb0150efb5ef)
#define FX_VERSION 1u
#define FX_KIND ((uint32_t)LV_KPLUG_KIND_GENERIC)
#define FX_FAIL_INIT 0
#elif WP07_VARIANT == 2
#define FX_ID "kplug.verify_hooks"
#define FX_HASH UINT64_C(0xd9662003449b35b2)
#define FX_VERSION 1u
#define FX_KIND ((uint32_t)LV_KPLUG_KIND_GENERIC)
#define FX_FAIL_INIT 0
#elif WP07_VARIANT == 3
#define FX_ID "kplug.effects"
#define FX_HASH UINT64_C(0xc338ce8380cc71d2)
#define FX_VERSION 2u
#define FX_KIND ((uint32_t)LV_KPLUG_KIND_GENERIC)
#define FX_FAIL_INIT 0
#elif WP07_VARIANT == 4
#define FX_ID "kplug.decider_cic"
#define FX_HASH UINT64_C(0x8494e549f1a772ac)
#define FX_VERSION 1u
#define FX_KIND ((uint32_t)LV_KPLUG_KIND_GENERIC)
#define FX_FAIL_INIT 0
#elif WP07_VARIANT == 5
#define FX_ID "kplug.effects"
#define FX_HASH UINT64_C(0xc338ce8380cc71d2)
#define FX_VERSION 1u
#define FX_KIND ((uint32_t)LV_KPLUG_KIND_DECIDER)
#define FX_FAIL_INIT 0
#elif WP07_VARIANT == 6
#define FX_ID "kplug.store"
#define FX_HASH UINT64_C(0x32b3e8441cce81dd)
#define FX_VERSION 1u
#define FX_KIND ((uint32_t)LV_KPLUG_KIND_GENERIC)
#define FX_FAIL_INIT 1
#else
#error "unknown WP07_VARIANT"
#endif

static int fx_sentinel;

static lv_err fx_init(const lv_kernel_plugin_env *env, void **instance_state)
{
    if (env == NULL || instance_state == NULL) { return LV_E_INTERNAL; }
    *instance_state = NULL;
#if FX_FAIL_INIT
    return LV_E_NOT_READY;
#else
    *instance_state = &fx_sentinel;
    return LV_OK;
#endif
}

static lv_err fx_fini(void *instance_state)
{
    (void)instance_state;
    (void)fx_sentinel;
    return LV_OK;
}

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = FX_KIND,
    .version = FX_VERSION,
    .flags = 0u,
    .plugin_id = FX_ID,
    .plugin_id_hash = FX_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "wp07-independent-fixture",
    .init = fx_init,
    .fini = fx_fini
};

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}
/* lv-MPS v1.11: kplug.deps kernel C plugin wrapper.
 *
 * Built by v111-plugins into $(BUILD)/v111/kplug/kplug_deps.so. Not compiled
 * into liblvmps_v111.a. The wrapper exports:
 *   - lvmps_kernel_plugin_v1(): kernel plugin descriptor (kplug.deps, version
 *     1, kind GENERIC, no kernel-plugin dependencies);
 *   - lvmps_deps_ops_v1(): the lvmps_deps_ops_v1 service of this instance
 *     (configure() is still required before use).
 *
 * init() creates one dependency service state from the loader environment;
 * fini() destroys it and clears the exported pointer. The ops pointer is
 * never dereferenced by the wrapper after fini; callers must not use ops
 * after unload. The plugin id hash is FNV-1a 64 of "kplug.deps"
 * (0xa43ea01140b43192).
 */
#include "internal/deps/deps_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/plugin.h>

#include <stdint.h>

#define LVMPS_DEPS_PLUGIN_ID "kplug.deps"
#define LVMPS_DEPS_PLUGIN_ID_HASH UINT64_C(0xa43ea01140b43192)
#define LVMPS_DEPS_PLUGIN_VERSION 1u

static void *g_deps_state;
static const lv_deps_ops *g_deps_ops;

static lv_err kplug_deps_init(const lv_kernel_plugin_env *env,
                              void **instance_state);
static lv_err kplug_deps_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = LV_KPLUG_KIND_GENERIC,
    .version = LVMPS_DEPS_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = LVMPS_DEPS_PLUGIN_ID,
    .plugin_id_hash = LVMPS_DEPS_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m5-deps-v1",
    .init = kplug_deps_init,
    .fini = kplug_deps_fini
};

static lv_err kplug_deps_init(const lv_kernel_plugin_env *env,
                              void **instance_state)
{
    lv_err err;
    void *state = NULL;
    const lv_deps_ops *ops = NULL;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (env == NULL) {
        return LV_E_INTERNAL;
    }
    if (g_deps_state != NULL || g_deps_ops != NULL) {
        return LV_E_NOT_READY; /* one service instance per loaded mapping */
    }
    err = lvmps_deps_service_create(env, &state, &ops);
    if (err != LV_OK) {
        return err;
    }
    g_deps_state = state;
    g_deps_ops = ops;
    *instance_state = state;
    return LV_OK;
}

static lv_err kplug_deps_fini(void *instance_state)
{
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (g_deps_state == NULL || instance_state != g_deps_state) {
        return LV_E_INTERNAL;
    }
    lvmps_deps_service_destroy(g_deps_state);
    g_deps_state = NULL;
    g_deps_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_deps_ops *lvmps_deps_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_deps_ops *lvmps_deps_ops_v1(void)
{
    return g_deps_ops;
}

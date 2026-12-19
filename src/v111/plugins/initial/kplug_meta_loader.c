/* lv-MPS v1.11: kplug.meta_loader initial-material kernel C plugin wrapper.
 *
 * Built by the build owner's v111-plugins target into
 * $(BUILD)/v111/kplug/kplug_meta_loader.so. This source is NOT compiled into
 * liblvmps_v111.a: the host loads it through the kernel plugin loader and
 * resolves the lvmps_* implementation symbols from the host executable
 * (whole-archive + -rdynamic). The wrapper exports:
 *   - lvmps_kernel_plugin_v1(): kernel plugin descriptor (kplug.meta_loader,
 *     version 1, kind GENERIC, no dependencies);
 *   - lvmps_meta_loader_ops_v1(): the service ops for the initialized state;
 *   - lvmps_meta_loader_ext_ops_v1(): the optional extension ops
 *     (kernel/retire.h: get_hook_ops, unload_checked, resolve_symbol) for the
 *     initialized state. Before init / after fini it is a non-NULL fail-closed
 *     ops table (every operation returns LV_E_INTERNAL);
 *   - lvmps_unit_ops_v1(): optional unit structure analysis ops
 *     (kernel/unit.h, MPS-21) for one instance owned by this wrapper mapping;
 *   - lvmps_assembly_ops_v1(): optional nine-stage assembly ops
 *     (kernel/assembly.h) for one instance owned by this wrapper mapping.
 *     Both are created in init and destroyed in fini; before init / after fini
 *     the symbols return NULL (fail closed).
 *
 * The meta loader state is created in init from the loader environment
 * (cells, arena, faults) and destroyed in fini. fini fails with LV_E_DRAINING
 * when user plugins are still loaded; it never orphan-unloads them. The
 * plugin id hash equals FNV-1a 64 of "kplug.meta_loader"
 * (0x1b9fd8e2a61451fd), matching the initial-material catalogue.
 */
#include "kernel/protocol/meta_loader.h"
#include "internal/assembly/assembly_internal.h"
#include "internal/unit/unit_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>

#include <stdint.h>

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_meta_loader_ops *lvmps_meta_loader_ops_v1(void);
const lv_meta_loader_ext_ops *lvmps_meta_loader_ext_ops_v1(void);
const lv_unit_ops *lvmps_unit_ops_v1(void);
const lv_assembly_ops *lvmps_assembly_ops_v1(void);

static void *g_meta_state = NULL;
static void *g_unit_state = NULL;
static const lv_unit_ops *g_unit_ops = NULL;
static void *g_assemb_state = NULL;
static const lv_assembly_ops *g_assemb_ops = NULL;

static lv_err meta_plugin_init(const lv_kernel_plugin_env *env,
                               void **instance_state);
static lv_err meta_plugin_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = LV_KPLUG_KIND_GENERIC,
    .version = 1u,
    .flags = 0u,
    .plugin_id = "kplug.meta_loader",
    .plugin_id_hash = 0x1b9fd8e2a61451fdull,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m1-loop-meta-loader-v1",
    .init = meta_plugin_init,
    .fini = meta_plugin_fini
};

static lv_err meta_plugin_init(const lv_kernel_plugin_env *env,
                               void **instance_state)
{
    lv_err err;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (g_meta_state != NULL) {
        return LV_E_NOT_READY; /* single kernel-material instance */
    }
    err = lvmps_meta_loader_service_init(env, &g_meta_state);
    if (err != LV_OK) {
        g_meta_state = NULL;
        return err;
    }
    err = lvmps_unit_service_create(&g_unit_state, &g_unit_ops);
    if (err != LV_OK) {
        (void)lvmps_meta_loader_service_fini(g_meta_state);
        g_meta_state = NULL;
        g_unit_state = NULL;
        g_unit_ops = NULL;
        return err;
    }
    err = lvmps_assembly_create(&g_assemb_state, &g_assemb_ops);
    if (err != LV_OK) {
        lvmps_unit_service_destroy(g_unit_state);
        (void)lvmps_meta_loader_service_fini(g_meta_state);
        g_meta_state = NULL;
        g_unit_state = NULL;
        g_unit_ops = NULL;
        g_assemb_state = NULL;
        g_assemb_ops = NULL;
        return err;
    }
    *instance_state = g_meta_state;
    return LV_OK;
}

static lv_err meta_plugin_fini(void *instance_state)
{
    lv_err err;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    if (g_meta_state == NULL || instance_state != g_meta_state) {
        return LV_E_INTERNAL;
    }
    err = lvmps_meta_loader_service_fini(instance_state);
    if (err == LV_OK) {
        g_meta_state = NULL;
        if (g_assemb_state != NULL) {
            lvmps_assembly_destroy(g_assemb_state);
            g_assemb_state = NULL;
            g_assemb_ops = NULL;
        }
        if (g_unit_state != NULL) {
            lvmps_unit_service_destroy(g_unit_state);
            g_unit_state = NULL;
            g_unit_ops = NULL;
        }
    }
    return err;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_meta_loader_ops *lvmps_meta_loader_ops_v1(void)
{
    return lvmps_meta_loader_service_ops(g_meta_state);
}

const lv_meta_loader_ext_ops *lvmps_meta_loader_ext_ops_v1(void)
{
    return lvmps_meta_loader_service_ext_ops(g_meta_state);
}

const lv_unit_ops *lvmps_unit_ops_v1(void)
{
    return g_unit_ops;
}

const lv_assembly_ops *lvmps_assembly_ops_v1(void)
{
    return g_assemb_ops;
}

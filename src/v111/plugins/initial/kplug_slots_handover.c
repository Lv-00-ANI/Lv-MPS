/* lv-MPS v1.11: kplug.slots_handover initial-material kernel C plugin wrapper.
 *
 * Built by the build owner's v111-plugins target into
 * $(BUILD)/v111/kplug/kplug_slots_handover.so. This source is NOT compiled
 * into liblvmps_v111.a: the host loads it via the kernel plugin loader
 * (dlopen) and resolves the lvmps_* implementation symbols from the host
 * executable (whole-archive + -rdynamic). The wrapper exports:
 *   - lvmps_kernel_plugin_v1(): kernel plugin descriptor (kplug.slots_handover,
 *     version 1, kind GENERIC, no kernel-plugin dependencies);
 *   - lvmps_slots_ops_v1(): slots ops of this instance;
 *   - lvmps_handover_ops_v1(): handover ops of the SAME instance (shared slot /
 *     binding / lease / broker backend registry).
 *
 * init() creates one combined service state from the loader environment
 * (env->cells required) and publishes both ops pointers; configure() is still
 * required on each ops before use. fini() destroys the state and clears the
 * exported pointers; the loader only calls fini on an instance whose init
 * succeeded, but NULL instance_state (init failed before publication) is
 * tolerated as a no-op. A stale ops pointer after fini is never dereferenced
 * by the wrapper; callers must not use ops after unload.
 *
 * The plugin id hash equals FNV-1a 64 of "kplug.slots_handover"
 * (0xabb7924f91a856bd).
 */
#include "internal/handover/handover_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/handover.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/slots.h>

#include <stdint.h>

#define LVMPS_SLOTS_HANDOVER_PLUGIN_ID "kplug.slots_handover"
#define LVMPS_SLOTS_HANDOVER_PLUGIN_ID_HASH UINT64_C(0xabb7924f91a856bd)
#define LVMPS_SLOTS_HANDOVER_PLUGIN_VERSION 1u

static void *g_slots_handover_state;
static lv_slots_ops *g_slots_ops;
static lv_handover_ops *g_handover_ops;

static lv_err kplug_slots_handover_init(const lv_kernel_plugin_env *env,
                                        void **instance_state);
static lv_err kplug_slots_handover_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = LV_KPLUG_KIND_GENERIC,
    .version = LVMPS_SLOTS_HANDOVER_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = LVMPS_SLOTS_HANDOVER_PLUGIN_ID,
    .plugin_id_hash = LVMPS_SLOTS_HANDOVER_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m3-slots-handover-v1",
    .init = kplug_slots_handover_init,
    .fini = kplug_slots_handover_fini
};

static lv_err kplug_slots_handover_init(const lv_kernel_plugin_env *env,
                                        void **instance_state) {
    lv_err err;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (env == NULL) {
        return LV_E_INTERNAL;
    }
    if (g_slots_handover_state != NULL || g_slots_ops != NULL ||
        g_handover_ops != NULL) {
        return LV_E_NOT_READY; /* one service instance per loaded mapping */
    }
    err = lvmps_slots_handover_service_init(
        env, &g_slots_handover_state, &g_slots_ops, &g_handover_ops);
    if (err != LV_OK) {
        g_slots_handover_state = NULL;
        g_slots_ops = NULL;
        g_handover_ops = NULL;
        return err;
    }
    *instance_state = g_slots_handover_state;
    return LV_OK;
}

static lv_err kplug_slots_handover_fini(void *instance_state) {
    if (instance_state == NULL) {
        return LV_OK; /* init failed before state was published */
    }
    if (g_slots_handover_state == NULL ||
        instance_state != g_slots_handover_state) {
        return LV_E_INTERNAL;
    }
    lvmps_slots_handover_service_fini(g_slots_handover_state);
    g_slots_handover_state = NULL;
    g_slots_ops = NULL;
    g_handover_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_slots_ops *lvmps_slots_ops_v1(void);
const lv_handover_ops *lvmps_handover_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void) {
    return &k_desc;
}

const lv_slots_ops *lvmps_slots_ops_v1(void) {
    return g_slots_ops;
}

const lv_handover_ops *lvmps_handover_ops_v1(void) {
    return g_handover_ops;
}

/* lv-MPS v1.11: kplug.constraint initial-material kernel C plugin wrapper.
 *
 * Built by the build owner's v111-plugins target into
 * $(BUILD)/v111/kplug/kplug_constraint.so. This source is NOT compiled into
 * liblvmps_v111.a: the host loads it via the kernel plugin loader (dlopen) and
 * resolves lvmps_* symbols from the host executable (lead M1 freeze ruling:
 * host exports symbols + whole-archive static libraries). The wrapper only
 * calls the host-exported service API declared in
 * internal/constraint/constraint_internal.h (no lz2_* types here).
 *
 * M1 shape: one kernel-material plugin instance per loaded wrapper mapping
 * starts an independent constraint service instance in init (requires
 * env->gate and env->cells; registers the fast CHECK hook on that gate),
 * exports its lv_constraint_ops for startup, and destroys the instance in
 * fini. Missing gate/cells or hook registration failure fails init closed.
 * Each wrapper mapping has its own state and ops; distinct mappings (e.g.
 * verification fixture copies loaded from different paths) are fully isolated.
 */
#include "internal/constraint/constraint_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/plugin.h>

#include <stdint.h>

#define LVMPS_CONSTRAINT_PLUGIN_ID "kplug.constraint"
#define LVMPS_CONSTRAINT_PLUGIN_ID_HASH UINT64_C(0x4ccdf96f26799ceb)
#define LVMPS_CONSTRAINT_PLUGIN_VERSION 1u
#define LVMPS_CONSTRAINT_DEP_BASE_TYPES "kplug.base_types"
#define LVMPS_CONSTRAINT_DEP_KERNEL_AUTH "kplug.kernel_auth"

static void *g_constraint_state;
static lv_constraint_ops *g_constraint_ops;

static lv_err kplug_constraint_init(const lv_kernel_plugin_env *env,
                                    void **instance_state);
static lv_err kplug_constraint_fini(void *instance_state);

static const char *const k_deps[] = {LVMPS_CONSTRAINT_DEP_BASE_TYPES,
                                     LVMPS_CONSTRAINT_DEP_KERNEL_AUTH};

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = LV_KPLUG_KIND_GENERIC,
    .version = LVMPS_CONSTRAINT_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = LVMPS_CONSTRAINT_PLUGIN_ID,
    .plugin_id_hash = LVMPS_CONSTRAINT_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = k_deps,
    .dependency_count = 2u,
    .reserved = 0u,
    .build_id = "m1-constraint-v1",
    .init = kplug_constraint_init,
    .fini = kplug_constraint_fini
};

static lv_err kplug_constraint_init(const lv_kernel_plugin_env *env,
                                    void **instance_state) {
    lv_err err;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (env == NULL) {
        return LV_E_INTERNAL;
    }
    if (g_constraint_state != NULL || g_constraint_ops != NULL) {
        return LV_E_NOT_READY; /* one instance per loaded wrapper mapping */
    }
    err = lvmps_constraint_service_create(env, &g_constraint_state,
                                          &g_constraint_ops);
    if (err != LV_OK) {
        g_constraint_state = NULL;
        g_constraint_ops = NULL;
        return err;
    }
    *instance_state = g_constraint_state;
    return LV_OK;
}

static lv_err kplug_constraint_fini(void *instance_state) {
    lv_err err;

    if (instance_state == NULL) {
        return LV_OK; /* init failed before state was published */
    }
    if (g_constraint_state == NULL || instance_state != g_constraint_state) {
        return LV_E_INTERNAL;
    }
    err = lvmps_constraint_service_destroy(g_constraint_state);
    if (err == LV_OK) {
        g_constraint_state = NULL;
        g_constraint_ops = NULL;
    }
    return err;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_constraint_ops *lvmps_constraint_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void) {
    return &k_desc;
}

const lv_constraint_ops *lvmps_constraint_ops_v1(void) {
    return g_constraint_ops;
}

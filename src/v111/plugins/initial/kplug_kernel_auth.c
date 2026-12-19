/* lv-MPS v1.11: kplug.kernel_auth initial-material kernel C plugin wrapper.
 *
 * Built into $(BUILD)/v111/kplug/kplug_kernel_auth.so and loaded via the
 * kernel plugin loader. The wrapper only calls host-exported service APIs
 * declared in internal/auth/auth_internal.h and internal/modes/modes_internal.h
 * (no lz2_* types here).
 *
 * M4 shape: one wrapper mapping starts one independent kernel default
 * authorization service (M1 v1 ops + M4 model + unified fast AUTH hook) and
 * one mode service (ModeGrant service + fast mode gate hook) in init, wires
 * the mode service's auth-host callbacks to the authorization service, and
 * exports:
 *   lvmps_kernel_plugin_v1
 *   lvmps_kernel_auth_ops_v1        (M1 v1 ops, unchanged layout)
 *   lvmps_kernel_auth_model_ops_v1  (M4 full model)
 *   lvmps_mode_ops_v1               (M4 mode service; implemented by m4-modes)
 * fini destroys modes first, then the authorization service. Missing
 * gate/cells or init failure fails closed (startup fails; no ACTIVE
 * half-initialized root). Each wrapper mapping has isolated state/ops.
 */
#include "internal/auth/auth_internal.h"
#include "internal/modes/modes_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/kernel/plugin.h>

#include <stdint.h>
#include <string.h>

#define LVMPS_KERNEL_AUTH_PLUGIN_ID "kplug.kernel_auth"
#define LVMPS_KERNEL_AUTH_PLUGIN_ID_HASH UINT64_C(0xf04b5d7ad3765230)
#define LVMPS_KERNEL_AUTH_PLUGIN_VERSION 1u
#define LVMPS_KERNEL_AUTH_DEP_META_LOADER "kplug.meta_loader"

static void *g_kernel_auth_state;
static lv_kernel_auth_ops *g_kernel_auth_ops;
static const lv_kernel_auth_model_ops *g_kernel_auth_model_ops;
static void *g_mode_state;
static lv_mode_service_ops *g_mode_ops;

static lv_err kplug_kernel_auth_init(const lv_kernel_plugin_env *env,
                                     void **instance_state);
static lv_err kplug_kernel_auth_fini(void *instance_state);

static const char *const k_deps[] = {LVMPS_KERNEL_AUTH_DEP_META_LOADER};

/* L0-M4-09: when the authorization host reports an AuthBinding lifecycle
 * change (replacement, revocation, provider unavailable), revalidate all
 * DOMAIN_AUTH_PLUGIN ModeGrants against the current domain AuthBinding so the
 * mode service invalidates stale grants (fast mode gate hook fails closed). */
static void mode_binding_notify(void *ctx, const lv_binding_key *key,
                                uint64_t old_generation,
                                uint64_t old_content_hash,
                                uint64_t new_generation,
                                uint64_t new_content_hash, uint32_t cause) {
    lv_diag d;
    (void)key;
    (void)old_generation;
    (void)old_content_hash;
    (void)new_generation;
    (void)new_content_hash;
    (void)cause;
    if (ctx == NULL) {
        return;
    }
    lvmps_diag_clear(&d);
    (void)lvmps_mode_service_revalidate_bindings(ctx, &d);
}

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = LV_KPLUG_KIND_GENERIC,
    .version = LVMPS_KERNEL_AUTH_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = LVMPS_KERNEL_AUTH_PLUGIN_ID,
    .plugin_id_hash = LVMPS_KERNEL_AUTH_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = k_deps,
    .dependency_count = 1u,
    .reserved = 0u,
    .build_id = "m4-kernel-auth-v1",
    .init = kplug_kernel_auth_init,
    .fini = kplug_kernel_auth_fini
};

static lv_err kplug_kernel_auth_init(const lv_kernel_plugin_env *env,
                                     void **instance_state) {
    lvmps_modes_auth_host host;
    lv_err err;

    if (instance_state == NULL) {
        return LV_E_INTERNAL;
    }
    *instance_state = NULL;
    if (env == NULL) {
        return LV_E_INTERNAL;
    }
    if (g_kernel_auth_state != NULL || g_kernel_auth_ops != NULL ||
        g_mode_state != NULL || g_mode_ops != NULL) {
        return LV_E_NOT_READY; /* one instance per loaded wrapper mapping */
    }
    err = lvmps_auth_service_create(env, &g_kernel_auth_state,
                                    &g_kernel_auth_ops);
    if (err != LV_OK) {
        g_kernel_auth_state = NULL;
        g_kernel_auth_ops = NULL;
        return err;
    }
    {
        lv_kernel_auth_model_ops *mops = NULL;
        err = lvmps_auth_service_get_model_ops(g_kernel_auth_state, &mops);
        g_kernel_auth_model_ops = mops;
    }
    if (err != LV_OK || g_kernel_auth_model_ops == NULL) {
        (void)lvmps_auth_service_destroy(g_kernel_auth_state);
        g_kernel_auth_state = NULL;
        g_kernel_auth_ops = NULL;
        g_kernel_auth_model_ops = NULL;
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    memset(&host, 0, sizeof(host));
    host.struct_size = (uint32_t)sizeof(host);
    host.ctx = g_kernel_auth_state;
    host.resolve_auth_binding = lvmps_auth_service_resolve_binding;
    host.authorize_mode_grant = lvmps_auth_service_authorize_mode_grant;
    host.subject_relation = lvmps_auth_service_subject_relation;
    err = lvmps_mode_service_create(env, &host, &g_mode_state, &g_mode_ops);
    if (err != LV_OK || g_mode_ops == NULL) {
        (void)lvmps_auth_service_destroy(g_kernel_auth_state);
        g_kernel_auth_state = NULL;
        g_kernel_auth_ops = NULL;
        g_kernel_auth_model_ops = NULL;
        g_mode_state = NULL;
        g_mode_ops = NULL;
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    err = lvmps_auth_service_set_binding_notifier(g_kernel_auth_state,
                                                  mode_binding_notify,
                                                  g_mode_state);
    if (err != LV_OK) {
        (void)lvmps_mode_service_destroy(g_mode_state);
        (void)lvmps_auth_service_destroy(g_kernel_auth_state);
        g_kernel_auth_state = NULL;
        g_kernel_auth_ops = NULL;
        g_kernel_auth_model_ops = NULL;
        g_mode_state = NULL;
        g_mode_ops = NULL;
        return err;
    }
    *instance_state = g_kernel_auth_state;
    return LV_OK;
}

static lv_err kplug_kernel_auth_fini(void *instance_state) {
    lv_err merr;
    lv_err aerr;

    if (instance_state == NULL) {
        return LV_OK; /* init failed before state was published */
    }
    if (g_kernel_auth_state == NULL || instance_state != g_kernel_auth_state) {
        return LV_E_INTERNAL;
    }
    /* Detach the binding-change callback before destroying the mode service
     * so no notification can reach a dead mode state. */
    (void)lvmps_auth_service_set_binding_notifier(g_kernel_auth_state, NULL,
                                                  NULL);
    if (g_mode_state != NULL) {
        merr = lvmps_mode_service_destroy(g_mode_state);
        if (merr != LV_OK) {
            return merr; /* retryable: keep both states for a later fini */
        }
        g_mode_state = NULL;
        g_mode_ops = NULL;
    }
    aerr = lvmps_auth_service_destroy(g_kernel_auth_state);
    if (aerr != LV_OK) {
        return aerr;
    }
    g_kernel_auth_state = NULL;
    g_kernel_auth_ops = NULL;
    g_kernel_auth_model_ops = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_kernel_auth_ops *lvmps_kernel_auth_ops_v1(void);
const lv_kernel_auth_model_ops *lvmps_kernel_auth_model_ops_v1(void);
const lv_mode_service_ops *lvmps_mode_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void) {
    return &k_desc;
}

const lv_kernel_auth_ops *lvmps_kernel_auth_ops_v1(void) {
    return g_kernel_auth_ops;
}

const lv_kernel_auth_model_ops *lvmps_kernel_auth_model_ops_v1(void) {
    return g_kernel_auth_model_ops;
}

const lv_mode_service_ops *lvmps_mode_ops_v1(void) {
    return g_mode_ops;
}

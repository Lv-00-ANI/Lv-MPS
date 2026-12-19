/* lv-MPS v1.11 internal header: kernel default authorization service (M1+M4).
 *
 * Host-side implementation API called by the kplug.kernel_auth wrapper .so
 * (src/v111/plugins/initial/kplug_kernel_auth.c). The wrapper is built as a
 * standalone shared object that resolves these symbols from the host
 * executable. This header is internal (never included by public headers or
 * user plugins).
 *
 * Per-instance state: each successful create() allocates an independent
 * service state holding the M1 explicit-binding table, the M4 authorization
 * model (P/T/B/L, policy/plan, provider host, lifecycle marks) and a single
 * unified fast AUTH hook. The hook evaluates a complete M4 B when present and
 * otherwise falls back to the M1 explicit-binding semantics (M1 compatibility).
 * Control operations are documented in kernel/auth.h.
 */
#ifndef LVMPS_INTERNAL_AUTH_H
#define LVMPS_INTERNAL_AUTH_H

#include <lvmps/common.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/plugin.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Create an independent authorization service instance (M1 v1 ops + M4 model
 * + unified AUTH hook) from the kernel plugin environment. Requires env->gate
 * and env->cells. On success stores the instance state in *out_state and the
 * borrowed v1 ops (ops->ctx == state) in *out_ops. Fails closed with no state
 * retained on bad env, missing gate/cells, allocation failure or hook
 * registration error. */
lv_err lvmps_auth_service_create(const lv_kernel_plugin_env *env,
                                 void **out_state,
                                 lv_kernel_auth_ops **out_ops);

/* Destroy an instance: marks the hook inactive (subsequent evaluations fail
 * closed), drops bindings/model and frees the state. Returns LV_E_INTERNAL for
 * NULL or unknown state. */
lv_err lvmps_auth_service_destroy(void *state);

/* Retrieve the M4 model ops owned by the service instance (borrowed; valid
 * until destroy). NULL state -> LV_E_INTERNAL. */
lv_err lvmps_auth_service_get_model_ops(
    void *state, lv_kernel_auth_model_ops **out_model_ops);

/* ---- mode-service host callbacks (used by kplug_kernel_auth wrapper) ----
 * ctx is the service state returned by lvmps_auth_service_create. */

/* Resolve the ACTIVE AuthBinding at DOMAIN scope (realm, domain). Missing ->
 * E_NOT_READY/binding.absent; corrupt -> E_TYPE_MISMATCH/binding.corrupt;
 * expired/revoked -> fail closed. */
lv_err lvmps_auth_service_resolve_binding(void *auth_state, uint64_t realm,
                                          uint64_t domain,
                                          lv_binding_record *out,
                                          lv_diag *diag);

/* Resolve an AuthBinding at an exact key and return the bound provider ops
 * (both NULL for an explicit kernel-default binding). A user-plugin binding
 * whose provider ops are not registered fails closed (auth.provider_unavailable). */
lv_err lvmps_auth_service_resolve_provider(void *auth_state,
                                           const lv_binding_key *key,
                                           lv_binding_record *out_binding,
                                           const lv_auth_ops **out_v1,
                                           const lv_auth_m4_ops **out_m4,
                                           lv_diag *diag);

/* Ask the user-authorization provider bound to a DOMAIN/CELL AuthBinding to
 * decide a mode-grant request (LV_AUTH_QUERY_FLAG_MODE_GRANT + MODE_GRANT_V1
 * facts). Kernel-default binding or a provider without
 * LV_AUTH_M4_CAP_MODE_GRANT -> E_OUT_OF_SCOPE/mode.plugin_unsupported. Only
 * out->verdict==LEGAL && out->status==OK && policy_version matching the query
 * authorizes; the mode service treats anything else as a denial. */
lv_err lvmps_auth_service_authorize_mode_grant(
    void *auth_state, const lv_binding_record *binding,
    const lv_binding_record *grant_request,
    const lv_auth_mode_grant_facts *facts, lv_auth_result *out, lv_diag *diag);

/* Provable subject relation bits (LV_MODE_SUBJECT_REL_*) for a ModeGrant
 * request: SELF and BOUND_BY_GRANTOR only; unproven relations are omitted. */
lv_err lvmps_auth_service_subject_relation(
    void *auth_state, const lv_binding_record *grant_request,
    uint64_t *out_relation, lv_diag *diag);

/* L0-M4-09: AuthBinding lifecycle events. The service invokes the registered
 * callback OUTSIDE its model lock after an AuthBinding generation changes:
 *   cause 1 (REPLACED)    new binding or replacement (old_generation may be 0);
 *   cause 2 (REVOKED)     unbind_provider / explicit revocation;
 *   cause 3 (UNAVAILABLE) provider lifecycle invalidation or a binding observed
 *                         missing/expired/revoked at admission time.
 * The key and generation/hash values describe the affected binding; a zero key
 * with zero generations means "revalidate all dependent records" (kick). The
 * wrapper registers a callback that calls
 * lvmps_mode_service_revalidate_bindings(mode_state) so DOMAIN_AUTH_PLUGIN
 * ModeGrants pinned to an invalid binding fail closed (including the fast
 * mode gate hook). */
#ifndef LVMPS_AUTH_BINDING_NOTIFY_FN_DEFINED
#define LVMPS_AUTH_BINDING_NOTIFY_FN_DEFINED
typedef void (*lv_auth_binding_notify_fn)(
    void *ctx, const lv_binding_key *key, uint64_t old_generation,
    uint64_t old_content_hash, uint64_t new_generation,
    uint64_t new_content_hash, uint32_t cause);
#endif
#ifndef LVMPS_AUTH_BINDING_CAUSE_DEFINED
#define LVMPS_AUTH_BINDING_CAUSE_DEFINED
enum {
    LV_AUTH_BINDING_CAUSE_REPLACED = 1,
    LV_AUTH_BINDING_CAUSE_REVOKED = 2,
    LV_AUTH_BINDING_CAUSE_UNAVAILABLE = 3
};
#endif
lv_err lvmps_auth_service_set_binding_notifier(
    void *state, lv_auth_binding_notify_fn notify, void *ctx);
/* Invalidate every current user AuthBinding selecting the provider identity
 * (provider_id_hash; provider_version 0 = any version), append REVOKED
 * generations and notify the binding callback so dependent ModeGrants fail
 * closed. Called by the host/M3 when a bound provider's lifecycle ends
 * (unload/stop) or it becomes otherwise unavailable. */
lv_err lvmps_auth_service_provider_unavailable(void *state,
                                               uint64_t provider_id_hash,
                                               uint32_t provider_version,
                                               lv_diag *diag);

/* Forward a normalized M3 lifecycle event to the M4 model. */
lv_err lvmps_auth_service_notify_lifecycle(
    void *auth_state, const lv_binding_lifecycle_event *event, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_AUTH_H */
/* lv-MPS v1.11 internal header: constraint-coverage mode service (M4).
 *
 * Host-side implementation API called by the kplug.kernel_auth wrapper .so
 * (src/v111/plugins/initial/kplug_kernel_auth.c), which exports
 * lvmps_mode_ops_v1 (kernel/modes.h). This header is internal (never included
 * by public headers or user plugins).
 *
 * The mode service owns:
 *   - the in-memory ModeGrant record table (kernel/binding.h kind MODE_GRANT;
 *     record generation, content hash and revocation semantics; persistence /
 *     recovery is M6b);
 *   - authority validation (kernel path, domain owner/assembly, domain-bound
 *     authorization plugin with owner basis) and the restricted-parent rule;
 *   - governed unrestricted Cell creation (CellCore internal extension) and
 *     per-cell mode checks;
 *   - the fast gate hook ("kplug.kernel_auth.mode") that re-verifies an active
 *     valid ModeGrant for unrestricted actors/targets before hooks/targets;
 *   - cross-mode / capability-transfer checks and lifecycle notifications.
 *
 * Auth host callbacks: the wrapper passes the three callbacks below (declared
 * in internal/auth/auth_internal.h and implemented by the auth host). They are
 * used only on control paths (grant_issue, cell_add); the gate hook never
 * calls auth host code (bounded/allocation-free/syscall-free fast path).
 *
 * Per-instance state: create() allocates independent state keyed by the
 * plugin environment; authority registrations are per-instance (boot_generation
 * + realm + domain), never a process-global default. destroy() invalidates the
 * retained hook token (stale hook fails closed) and frees the state. All
 * pointers in returned binding records are borrowed from service-owned stable
 * storage and remain valid until destroy() or the record is superseded.
 */
#ifndef LVMPS_INTERNAL_MODES_H
#define LVMPS_INTERNAL_MODES_H

#include <lvmps/common.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/auth.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Auth host callbacks. struct_size must equal sizeof(lvmps_modes_auth_host).
 * Every callback is optional at the struct level; a missing callback fails
 * closed for the authority that needs it. */
typedef struct lvmps_modes_auth_host {
    uint32_t struct_size;
    void *ctx; /* auth service state (opaque here) */

    /* Resolve the ACTIVE AuthBinding at DOMAIN scope (realm, domain). Missing
     * -> LV_E_NOT_READY/binding.absent; corrupt -> E_TYPE_MISMATCH; expired ->
     * E_LEASE_EXPIRED; revoked -> E_OUT_OF_SCOPE; ACTIVE -> LV_OK with the
     * record filled (content_hash validated). */
    lv_err (*resolve_auth_binding)(void *ctx, uint64_t realm, uint64_t domain,
                                   lv_binding_record *out, lv_diag *diag);

    /* Ask the bound user provider whether it authorizes the explicit mode
     * grant (MODE_GRANT facts, LV_AUTH_QUERY_FLAG_MODE_GRANT). The callback
     * must return LV_OK with out filled when the provider produced a decision;
     * only out->verdict == LV_TRI_LEGAL && out->status == LV_OK &&
     * out->policy_version == facts->policy_version authorizes. Kernel-default
     * bindings, providers without LV_AUTH_M4_CAP_MODE_GRANT and provider
     * failures return a non-OK error (the service maps that to
     * mode.plugin_unsupported / fail closed). */
    lv_err (*authorize_mode_grant)(void *ctx, const lv_binding_record *binding,
                                   const lv_binding_record *grant_request,
                                   const lv_auth_mode_grant_facts *facts,
                                   lv_auth_result *out, lv_diag *diag);

    /* Optional: derive provable subject-relation bits (LV_MODE_SUBJECT_REL_*)
     * from authoritative installation/binding records for the proposed grant.
     * Returned bits are OR-ed with the service's own derivations (SELF and the
     * declared bits) and all are enforced; a callback failure fails closed. */
    lv_err (*subject_relation)(void *ctx, const lv_binding_record *grant_request,
                               uint64_t *out_relation, lv_diag *diag);
} lvmps_modes_auth_host;

/* Create an independent mode service instance. Requires env, env->cells,
 * env->gate and env->handles; registers the fast mode gate hook. host may be
 * NULL (then DOMAIN_AUTH_PLUGIN grants fail closed). On success stores the
 * instance state in *out_state and the borrowed ops (ops->ctx == state) in
 * *out_ops. Fails closed with no state retained and no hook left usable on bad
 * env, allocation failure or hook registration error. */
lv_err lvmps_mode_service_create(const lv_kernel_plugin_env *env,
                                 const lvmps_modes_auth_host *host,
                                 void **out_state,
                                 lv_mode_service_ops **out_ops);

/* Destroy an instance created by lvmps_mode_service_create: marks the gate
 * hook inactive (subsequent evaluations fail closed), drops grant/authority
 * tables and frees the state. Returns LV_E_INTERNAL for NULL/unknown state. */
lv_err lvmps_mode_service_destroy(void *state);

/* Forward one normalized binding lifecycle event (see internal/auth host
 * adapter; lv_lifecycle_event -> lv_binding_lifecycle_event). Same semantics
 * as ops->notify_lifecycle; exposed so the auth host can forward a single
 * event to both services. Re-verifies all DOMAIN_AUTH_PLUGIN ModeGrants against
 * their domain AuthBinding (L0-M4-09). */
lv_err lvmps_mode_service_notify_lifecycle(void *state,
                                           const lv_binding_lifecycle_event *ev,
                                           lv_diag *diag);

/* L0-M4-09 (lead ruling 2026-12-19): re-verify every current
 * DOMAIN_AUTH_PLUGIN ModeGrant against the domain AuthBinding (through the
 * auth host resolve_auth_binding callback). A grant whose binding is missing,
 * corrupt, expired, revoked, replaced (content_hash/provider mismatch), lacks
 * LV_AUTH_M4_CAP_MODE_GRANT, or has lost its owner basis / provider identity
 * match is invalidated by appending a REVOKED generation (old generations are
 * kept as history). Restoration never revives an invalidated grant: a new
 * grant_issue is required. The same verification runs lazily in
 * grant_get/grant_check/cell_mode and inside notify_lifecycle, and the fast
 * gate hook relies on these invalidations (it never calls the auth host).
 * The auth host should call this after bind_provider/unbind_provider and when
 * a bound provider becomes unavailable/fails so a subsequent admission is
 * rejected by the fast hook without an intervening control check. Returns
 * LV_OK when the scan completed (invalidations are recorded, not errors);
 * LV_E_INTERNAL on bad args/inactive state. */
lv_err lvmps_mode_service_revalidate_bindings(void *state, lv_diag *diag);

/* Authority registry (per-instance, host/test registration; M4 has no
 * persistent domain/assembly registry yet). Kinds: */
enum {
    LV_MODE_AUTHORITY_KIND_ASSEMBLY = 1,
    LV_MODE_AUTHORITY_KIND_DOMAIN_OWNER = 2
};

/* Registration record. boot_generation must equal the instance's boot
 * generation (registration is never portable across boots); realm/domain are
 * the registration key; authority_id_hash is the assembly/owner identity; an
 * optional authority_cell pins the issuing Cell. Evidence is informational
 * (borrowed for the call; only presence is recorded). Registering a key that
 * already exists with different content replaces it; identical content is
 * idempotent. Missing authority -> fail closed at grant/cell time. */
typedef struct lv_mode_authority_record {
    uint32_t struct_size;
    uint32_t kind; /* LV_MODE_AUTHORITY_KIND_* */
    uint64_t boot_generation;
    uint64_t realm;
    uint64_t domain;
    uint64_t authority_id_hash;
    lv_cell_id authority_cell;
    lv_evidence evidence;
    uint64_t reserved;
} lv_mode_authority_record;

/* Register (or replace) a domain-owner / assembly authority for this instance.
 * Capacity exhausted -> LV_E_POOL_FULL/mode.capacity; stale boot generation ->
 * LV_E_CONSTRAINT_CHANGED/binding.generation; bad args -> LV_E_INTERNAL/
 * mode.args. */
lv_err lvmps_mode_service_register_authority(void *state,
                                             const lv_mode_authority_record *rec,
                                             lv_diag *diag);

/* Remove one registration (realm, domain, kind, authority_id_hash). Missing
 * entry -> LV_E_NOT_READY/binding.absent. */
lv_err lvmps_mode_service_unregister_authority(void *state, uint32_t kind,
                                               uint64_t realm, uint64_t domain,
                                               uint64_t authority_id_hash,
                                               lv_diag *diag);

/* Clear all registrations for this instance (used on host reset / tests). */
lv_err lvmps_mode_service_clear_authorities(void *state, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_MODES_H */

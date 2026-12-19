/* lv-MPS v1.11 public contract: constraint-coverage mode grants and cross-mode
 * checks (M4).
 *
 * Layer: kernel service (owned by kplug.kernel_auth together with the kernel
 * default authorization model; optional export lvmps_mode_ops_v1 resolved by
 * the M4 host). Maturity: M4 (new). M1/M2 headers and semantics are unchanged.
 *
 * Mode is NOT trust and NOT isolation (D13 6.7/11.2; P-010/P-013 D4):
 *   - Restricted is the default for every new execution domain, instance, task
 *     and binding. A restricted domain may produce only governed effects that
 *     fall inside its type, ownership, accessible scope and task constraints;
 *     default deny; not covered/missing/version mismatch/undecidable produces
 *     no effect; out-of-scope attempts are blocked before effect.
 *   - Unrestricted is explicit: it grants host/raw capabilities outside the
 *     constraint set (direct syscalls, raw memory, devices, arbitrary external
 *     I/O), but it NEVER bypasses type, ownership, the invocation gate, effect
 *     records or disposal. It only removes the per-operation compiled allow-set
 *     coverage requirement of the constraint allow view; type and ownership
 *     checks, mode tags, gate admission and settlement still apply.
 *   - Non-restricted does not imply trusted or isolated; restricted does not
 *     imply process isolation. Untrusted native code still requires its own
 *     process and minimal OS rights; same-process non-restricted is only for
 *     host-trusted plugins (M8); trust never follows from mode, language,
 *     name, origin or signature.
 *
 * Grant authority (D13 6.7/12.5/19.3; P-013 D4; MPS-51):
 *   - A non-restricted subject requires an explicit ModeGrant structure record
 *     (kernel/binding.h, kind LV_BINDING_KIND_MODE_GRANT) whose subject key
 *     matches the domain/cell and whose mode is LV_MODE_UNRESTRICTED.
 *   - Kernel components and kernel materials: only the kernel path
 *     (LV_BINDING_AUTHORITY_KERNEL_PATH, FLAG_KERNEL_MATERIAL) may grant; user
 *     authorization plugins cannot manage or bind kernel components.
 *   - User domains: only the domain owner, its configured assembly path, or
 *     the domain's bound user authorization plugin acting within the recorded
 *     domain-owner authority and policy may grant.
 *   - Checker/type plugins can never declare or grant a mode:
 *     LV_BINDING_AUTHORITY_CHECKER_PLUGIN / TYPE_PLUGIN are recognized only to
 *     reject them distinctly (mode.plugin_declares).
 *   - Self-grant of non-restricted mode is forbidden. The grantor cannot be
 *     the subject cell or subject component/provider; a domain authorization
 *     plugin additionally cannot grant to a subject whose relation is
 *     SELF/INSTALLED_BY_GRANTOR/BOUND_BY_GRANTOR, must carry the domain owner
 *     authority basis (non-empty authority_proof and matching AuthBinding
 *     hash) and must be answered ALLOW/LEGAL by the bound provider with
 *     LV_AUTH_M4_CAP_MODE_GRANT (mode.self_grant / mode.owner_basis /
 *     mode.plugin_unsupported otherwise).
 *   - No inheritance or automatic production: every new cell/task/binding is
 *     restricted by default. A parent's mode or grant never auto-grants a
 *     child; an unrestricted parent still requires an explicit grant for the
 *     child. A restricted parent cannot produce a child grant: a grant derived
 *     from the parent (parent_grant_generation != 0) or issued by the parent
 *     cell as authority requires the parent to be unrestricted, otherwise
 *     mode.restricted_parent. An independent grant from a valid authority
 *     (kernel path; domain owner/assembly; domain auth plugin with owner basis)
 *     that explicitly names the subject domain/cell is required for creation
 *     even when the parent is restricted; the parent is not the grantor and
 *     does not inherit the mode.
 *
 * Cell mode lifecycle:
 *   - Mode is immutable per Cell generation and is assigned only at cell
 *     creation (cell_add). There is no in-place mode change. Changing mode
 *     requires a new Cell generation and a new explicit grant/re-authorization
 *     (D13 6.7: mode change is an explicit structure/authorization change).
 *   - M0 lvmps_cell_core_add still rejects LV_MODE_UNRESTRICTED (M0/M1
 *     semantics unchanged). cell_add is the M4 supported path for creating an
 *     unrestricted cell; the mode service validates the grant and uses the
 *     CellCore extension. Creating a restricted cell is unchanged and needs no
 *     grant.
 *   - Mode/grant recovery restores the same mode and grant; it never upgrades.
 *     An unrestricted cell whose grant is missing/corrupt/expired/revoked at
 *     recovery or check time fails closed (blocked for new work), not silently
 *     downgraded or allowed; a missing grant for a restricted default is the
 *     normal restricted state. Time-bound grants do not survive a boot
 *     generation change (boot_generation mismatch -> expired); non-expiring
 *     grants (expires_at_ns == 0) restore the same mode.
 *   - Revocation/expiry blocks new admissions; already-admitted operations
 *     converge by the declared response deadline. Revocation does not rewrite
 *     a cell's mode tag; it invalidates the grant and the mode gate hook fails
 *     closed for new work.
 *
 * Handles/capabilities and cross-mode:
 *   - Handles/capabilities carry a mode tag (lv_handle.mode) owned by the
 *     handle table; the tag is never caller-asserted and never derived from a
 *     request field. A mutated/forged/missing tag is stale or mode-violating.
 *   - A non-restricted capability must never be passed into a restricted
 *     domain (no handle laundering); a restricted domain must never call a
 *     non-restricted entry; cross-mode calls go only through the governed gate
 *     and retain the target's mode tag. LVMPS_MODE_ANY is a lookup sentinel
 *     only and never grants anything.
 *   - cross_check is the helper contract for boundaries (slots, channels,
 *     bridge, transfer paths); the gate and handle table remain authoritative.
 *
 * Integration and hot path:
 *   - The mode service installs a fast gate hook (in the kplug.kernel_auth
 *     initialization path) that verifies, for every unrestricted actor/target,
 *     an active valid mode grant and matching mode tags; missing/corrupt/
 *     expired/revoked grants fail closed before hooks/targets. The gate's own
 *     mode checks (request.mode == target.mode; restricted actor cannot use
 *     unrestricted target) remain in force and are not weakened.
 *   - Restricted hot path: compiled local allow view only; no per-operation
 *     mode-service call. Unrestricted: no per-operation allow-set coverage;
 *     type/ownership/auth/disposal/gate checks remain. The mode hook itself is
 *     bounded, allocation-free and syscall-free.
 *
 * Error/detail mapping (closed lv_err/lv_reason set; stable detail tokens):
 *   invalid args / struct_size / flags / NULL      -> LV_E_INTERNAL
 *       / LV_REASON_INTERNAL (mode.args)
 *   table/capacity exhausted                       -> LV_E_POOL_FULL
 *       / LV_REASON_CAPACITY (mode.capacity)
 *   grant for LV_MODE_RESTRICTED                   -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_OUT_OF_SCOPE (mode.restricted_not_granted)
 *   checker/type plugin declares/grants mode       -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_OUT_OF_SCOPE (mode.plugin_declares)
 *   self-grant                                     -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_OUT_OF_SCOPE (mode.self_grant)
 *   restricted parent / derived grant under it     -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_MODE_VIOLATION (mode.restricted_parent)
 *   missing grant for unrestricted creation        -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_MODE_VIOLATION (mode.grant_missing)
 *   unrestricted cell with missing grant at check  -> LV_E_NOT_READY
 *       / LV_REASON_AUTH_MISSING (mode.grant_missing)
 *   expired grant                                  -> LV_E_LEASE_EXPIRED
 *       / LV_REASON_LEASE_EXPIRED (mode.grant_expired)
 *   revoked grant                                  -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_MODE_VIOLATION (mode.grant_revoked)
 *   corrupt/invalid record                         -> LV_E_TYPE_MISMATCH
 *       / LV_REASON_TYPE_MISMATCH (mode.grant_corrupt / binding.corrupt)
 *   kernel scope without kernel path               -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_MODE_VIOLATION (mode.kernel_path_required)
 *   user scope with kernel path                    -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_MODE_VIOLATION (mode.user_authority_required)
 *   domain auth plugin without owner basis         -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_OWNER_MISMATCH (mode.owner_basis)
 *   provider lacks LV_AUTH_M4_CAP_MODE_GRANT       -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_MODE_VIOLATION (mode.plugin_unsupported)
 *   grant scope does not cover creation            -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_MODE_VIOLATION (mode.grant_scope)
 *   unknown cell                                   -> LV_E_STALE_HANDLE
 *       / LV_REASON_HANDLE_STALE (mode.cell_unknown)
 *   grant generation CAS mismatch                  -> LV_E_CONSTRAINT_CHANGED
 *       / LV_REASON_BINDING_STALE (binding.generation)
 *   cross-mode denied / capability launched        -> LV_E_OUT_OF_SCOPE
 *       / LV_REASON_MODE_VIOLATION (mode.cross_denied /
 *          mode.capability_launder / mode.launder / mode.tag_mismatch)
 *   CellCore state errors propagate unchanged (E_NOT_READY / E_DRAINING /
 *       E_DESTROYED / E_OUT_OF_SCOPE).
 */
#ifndef LVMPS_KERNEL_MODES_H
#define LVMPS_KERNEL_MODES_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/cell.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_MODE_API_VERSION 1u
#define LVMPS_MODE_OPS_SYMBOL "lvmps_mode_ops_v1"

/* Detail tokens. */
#define LVMPS_MODE_DETAIL_ARGS "mode.args"
#define LVMPS_MODE_DETAIL_CAPACITY "mode.capacity"
#define LVMPS_MODE_DETAIL_RESTRICTED_NOT_GRANTED "mode.restricted_not_granted"
#define LVMPS_MODE_DETAIL_PLUGIN_DECLARES "mode.plugin_declares"
#define LVMPS_MODE_DETAIL_SELF_GRANT "mode.self_grant"
#define LVMPS_MODE_DETAIL_RESTRICTED_PARENT "mode.restricted_parent"
#define LVMPS_MODE_DETAIL_GRANT_MISSING "mode.grant_missing"
#define LVMPS_MODE_DETAIL_GRANT_EXPIRED "mode.grant_expired"
#define LVMPS_MODE_DETAIL_GRANT_REVOKED "mode.grant_revoked"
#define LVMPS_MODE_DETAIL_GRANT_CORRUPT "mode.grant_corrupt"
#define LVMPS_MODE_DETAIL_GRANT_SCOPE "mode.grant_scope"
#define LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED "mode.kernel_path_required"
#define LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED "mode.user_authority_required"
#define LVMPS_MODE_DETAIL_OWNER_BASIS "mode.owner_basis"
#define LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED "mode.plugin_unsupported"
#define LVMPS_MODE_DETAIL_CELL_UNKNOWN "mode.cell_unknown"
#define LVMPS_MODE_DETAIL_CROSS_DENIED "mode.cross_denied"
#define LVMPS_MODE_DETAIL_CAPABILITY_LAUNDER "mode.capability_launder"
#define LVMPS_MODE_DETAIL_TAG_MISMATCH "mode.tag_mismatch"
#define LVMPS_MODE_DETAIL_LAUNDER "mode.launder"

typedef enum lv_mode_cross_direction {
    LV_MODE_CROSS_SAME = 1,
    LV_MODE_CROSS_RESTRICTED_TO_UNRESTRICTED = 2,
    LV_MODE_CROSS_UNRESTRICTED_TO_RESTRICTED = 3,
    LV_MODE_CROSS_CAPABILITY_TRANSFER = 4
} lv_mode_cross_direction;

/* Result of a mode/grant check. state is the binding state of the governing
 * record: ABSENT = no grant (restricted default for a restricted cell; blocked
 * for an unrestricted cell), ACTIVE = valid grant, EXPIRED/REVOKED/CORRUPT =
 * fail closed. mode is the effective mode (RESTRICTED when ABSENT on a
 * restricted default; otherwise the granted mode). */
typedef struct lv_mode_check_result {
    uint32_t struct_size;
    uint32_t state;             /* lv_binding_state */
    uint32_t mode;              /* lv_mode */
    uint32_t flags;             /* must be 0 */
    uint64_t grant_generation;
    uint64_t grant_content_hash;
    lv_err status;
    lv_reason reason;
} lv_mode_check_result;

/* Cross-mode / capability boundary check (helper; gate authoritative). All
 * mode tags are authoritative tags from CellCore/handle table; requested_mode
 * must equal target_mode. */
typedef struct lv_mode_cross_check {
    uint32_t struct_size;
    uint32_t flags;             /* must be 0 */
    lv_cell_id actor;           /* calling cell; valid */
    uint32_t actor_mode;        /* authoritative actor cell mode */
    uint32_t requested_mode;    /* request.mode; must equal target_mode */
    lv_handle target;           /* target capability token */
    uint32_t target_mode;       /* authoritative handle mode tag */
    uint32_t effect_kind;       /* lv_effect_kind */
    lv_cell_id destination;     /* CAPABILITY_TRANSFER: receiving cell; zero otherwise */
    uint32_t destination_mode;  /* CAPABILITY_TRANSFER: receiving cell mode */
    uint32_t direction;         /* lv_mode_cross_direction */
    uint64_t reserved;          /* must be 0 */
} lv_mode_cross_check;

typedef struct lv_mode_stats {
    uint32_t struct_size;
    uint32_t active_grants;
    uint64_t grants_issued;
    uint64_t grants_revoked;
    uint64_t grants_expired;
    uint64_t self_grants_denied;
    uint64_t plugin_declares_denied;
    uint64_t restricted_parent_denied;
    uint64_t cells_created_unrestricted;
    uint64_t checks;
    uint64_t cross_denied;
    uint64_t capability_launder_denied;
} lv_mode_stats;

/* Mode service operations. ctx is plugin-private and opaque. All records use
 * kernel/binding.h; a mode grant record has kind LV_BINDING_KIND_MODE_GRANT. */
typedef struct lv_mode_service_ops {
    uint32_t api_version; /* LVMPS_MODE_API_VERSION */
    uint32_t struct_size;
    void *ctx;

    /* Issue or supersede a ModeGrant. request kind must be MODE_GRANT, mode
     * must be LV_MODE_UNRESTRICTED, record_generation 0 (assigned by service;
     * existing active generation -> new generation = old + 1); issued_at
     * 0 -> now; expires_at/authority/conditions/subject_relation/authority
     * rules validated. For authority DOMAIN_AUTH_PLUGIN the service resolves
     * the domain's AuthBinding and asks the bound provider via its m4_ops
     * decide_m4 with LV_AUTH_QUERY_FLAG_MODE_GRANT + mode-grant facts; only an
     * ALLOW/LEGAL answer authorizes; provider missing/m4 cap absent/failure ->
     * mode.plugin_unsupported or fail closed (never transform denial into
     * grant). On success out holds the stored record with record_generation,
     * content_hash and current state fields. Does not create cells. */
    lv_err (*grant_issue)(void *ctx, const lv_binding_record *request,
                          lv_binding_record *out, lv_diag *diag);

    /* Read the current generation for key. Missing -> LV_E_NOT_READY/
     * binding.absent; corrupt -> LV_E_TYPE_MISMATCH/binding.corrupt; ACTIVE ->
     * LV_OK; EXPIRED -> LV_E_LEASE_EXPIRED/binding.expired with out filled;
     * REVOKED -> LV_E_OUT_OF_SCOPE/binding.revoked with out filled. Callers
     * must fail closed for every non-ACTIVE state. */
    lv_err (*grant_get)(void *ctx, const lv_binding_key *key,
                        lv_binding_record *out, lv_diag *diag);

    /* Revoke the current generation (or expected_generation exact). Only the
     * grantor/issuer or an higher authorized authority (kernel path for kernel
     * scope; domain owner/assembly/host for user scope) may revoke; a revoked
     * record is terminal for that generation and stays in history. */
    lv_err (*grant_revoke)(void *ctx, const lv_binding_key *key,
                           uint64_t expected_generation,
                           const lv_binding_revoke_spec *spec, lv_diag *diag);

    /* Evaluate the mode of key at now. ABSENT -> LV_OK, state ABSENT,
     * mode RESTRICTED (the default; a missing record never upgrades). EXPIRED/
     * REVOKED/CORRUPT -> fail closed (see table); ACTIVE -> LV_OK with granted
     * mode. For CELL scope, an active grant must match the cell's current mode
     * tag or fail closed (mode.grant_corrupt). */
    lv_err (*grant_check)(void *ctx, const lv_binding_key *key,
                          const lv_mono_time *now,
                          lv_mode_check_result *out, lv_diag *diag);

    /* Create a cell. For spec->mode == LV_MODE_RESTRICTED, grant_key must be
     * NULL and this is the unchanged restricted CellCore path (no grant
     * needed). For spec->mode == LV_MODE_UNRESTRICTED, grant_key must have
     * scope DOMAIN matching the child's domain (kernel-path grants carry
     * FLAG_KERNEL_MATERIAL + authority KERNEL_PATH) and grant_generation
     * (0 = current active generation) is required; the service validates the
     * grant, the authority/restricted-parent rules above, then creates the
     * cell through the CellCore extension with mode = UNRESTRICTED. Returns
     * CellCore errors unchanged and creates nothing on failure. */
    lv_err (*cell_add)(void *ctx, lv_cell_core *cells,
                       const lv_cell_spec *spec,
                       const lv_binding_key *grant_key,
                       uint64_t grant_generation, lv_cell_id *out_id,
                       lv_diag *diag);

    /* Read the mode/grant state for an existing cell (domain/cell effective
     * grant). A restricted cell with no grant -> LV_OK restricted/ABSENT. An
     * unrestricted cell without a valid active grant -> fail closed
     * (mode.grant_missing / expired / revoked / corrupt); never allowed, never
     * silently downgraded. Unknown cell -> E_STALE_HANDLE. */
    lv_err (*cell_mode)(void *ctx, const lv_cell_id *cell,
                        lv_mode_check_result *out, lv_diag *diag);

    /* Cross-mode / capability-transfer helper. Rules: requested_mode must
     * equal target_mode (else mode.launder); target.mode must equal
     * target_mode and caller tags must be authoritative (else mode.tag_mismatch
     * / mode.launder); a restricted actor with an unrestricted target/request
     * or direction RESTRICTED_TO_UNRESTRICTED -> mode.cross_denied; a
     * CAPABILITY_TRANSFER of an unrestricted target into a restricted
     * destination -> mode.capability_launder. direction is advisory: the
     * service must derive/validate it from actor/target/destination mode tags
     * and treat an inconsistent direction as mode.launder. Same-mode and
     * unrestricted->restricted calls are allowed only as a boundary check;
     * type/ownership/auth/gate still decide execution. */
    lv_err (*cross_check)(void *ctx, const lv_mode_cross_check *request,
                          lv_diag *diag);

    /* Forward M3 lifecycle events (mapped from lv_lifecycle_event). New
     * generation/image/REAUTH invalidates cell-scoped grants for the old
     * cell generation; domain grants stay as records but a new cell still
     * needs explicit cell_add with a grant (no automatic mode carry-over).
     * STOP/ADMISSION_CLOSED/DESTROYED cause checks for the stopped/destroyed
     * cell to fail closed while grant history remains. */
    lv_err (*notify_lifecycle)(void *ctx,
                               const lv_binding_lifecycle_event *event,
                               lv_diag *diag);

    lv_err (*stats)(void *ctx, lv_mode_stats *out, lv_diag *diag);
} lv_mode_service_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_MODES_H */

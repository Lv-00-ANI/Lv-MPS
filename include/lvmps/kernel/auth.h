/* lv-MPS v1.11 public contract: kernel default authorization service (M1).
 *
 * Layer: kernel (kernel plugin kplug.kernel_auth; kernel material managed by
 * the kernel authorization path). Maturity: M1 minimal kernel-default
 * authorization (explicit binding gate); full P/T/B/L model, multi-source
 * independent authorization, delegation, user authorization plugin bindings and
 * mode grants are M4 and are added below. The M1 declarations above remain
 * unchanged (v1 ops/symbols/layout and M1 semantics are frozen).
 *
 * The system does not fix grant/ACL/capability/RBAC structures. In M1 the
 * kernel default authorization is intentionally minimal: it authorizes a
 * governed request only when the actor task Cell has an explicit
 * LV_AUTH_BINDING_KERNEL_DEFAULT binding installed (with matching
 * auth_version/binding_gen/task_gen) and the compiled allow view/type checks
 * pass. The scope decision (which operations/targets are allowed) is carried by
 * the compiled allow view of kplug.constraint (kernel/constraint.h) and the
 * type system; this service only records the explicit default-authorization
 * binding and fails closed when it is missing or stale. User authorization
 * plugins and any non-default structure are M4.
 *
 * Failure semantics (D13 v1.11 8.2/12.5/19.3):
 *   - missing binding, corrupt binding or stale binding versions -> fail
 *     closed, never fall back to "allow" or to another provider;
 *   - the AUTH hook returns LV_TRI_UNDECIDABLE with LV_REASON_AUTH_MISSING when
 *     no valid binding exists for the actor (gate returns LV_E_UNJUDGED);
 *   - an explicit binding-only decision; "missing" and explicit kernel default
 *     are distinct (get_binding returns LV_E_NOT_READY for missing);
 *   - the kernel/authorization boundary is independent of mode/threshold:
 *     kernel, meta, C, user and language identities confer no implicit
 *     permission; every governed effect still passes the gate; a kernel
 *     component never gains user-domain authority from its role.
 *
 * Gate hook (registered by kplug.kernel_auth init):
 *   A fast AUTH hook. It looks up the binding for request.actor; a missing
 *   binding -> UNDECIDABLE/AUTH_MISSING; a binding whose auth_version,
 *   binding_gen or task_gen differs from request.versions -> UNDECIDABLE/
 *   AUTH_MISSING (gate pre-check/commit reports version changes as
 *   LV_E_CONSTRAINT_CHANGED); a matching binding -> LEGAL. The hook never
 *   evaluates allow sets, quotas or types and never modifies other services.
 *
 * Error mapping for ops:
 *   invalid arguments / bad flags / zero policy_version/binding_gen/task_gen
 *                                                     -> LV_E_INTERNAL
 *   bind kind != LV_AUTH_BINDING_KERNEL_DEFAULT      -> LV_E_OUT_OF_SCOPE
 *   unknown task Cell                                 -> LV_E_STALE_HANDLE
 *   task Cell mode != LV_MODE_RESTRICTED              -> LV_E_OUT_OF_SCOPE
 *       (unrestricted mode grants are M4; restricted default only in M1)
 *   get_binding / unbind without a binding            -> LV_E_NOT_READY
 *   duplicate/replace bind                            -> LV_OK; auth_version
 *       advances monotonically
 */
#ifndef LVMPS_KERNEL_AUTH_H
#define LVMPS_KERNEL_AUTH_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/constraint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_KERNEL_AUTH_API_VERSION 1u
#define LVMPS_KERNEL_AUTH_OPS_SYMBOL "lvmps_kernel_auth_ops_v1"

typedef enum lv_auth_binding_kind {
    LV_AUTH_BINDING_KERNEL_DEFAULT = 1, /* explicit "use kernel default" */
    LV_AUTH_BINDING_USER_PLUGIN = 2     /* M4; rejected in M1 */
} lv_auth_binding_kind;

/* Explicit authorization binding for one task Cell. task must be an existing
 * restricted Cell; policy_version, binding_gen and task_gen must be non-zero
 * and are recorded with the binding; auth_version is assigned by the service
 * on bind (non-zero, monotonic per service; input value ignored). The caller
 * passes auth_version/binding_gen/task_gen in lv_gate_versions and the task
 * binding's gate version tuple must match this record. */
typedef struct lv_auth_binding_record {
    uint32_t struct_size;
    uint32_t kind;  /* lv_auth_binding_kind */
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
    lv_cell_id task;
    uint64_t policy_version;
    uint64_t binding_gen;
    uint64_t task_gen;
    uint64_t auth_version; /* out on bind; in on get_binding */
    uint64_t reserved2;
} lv_auth_binding_record;

typedef struct lv_kernel_auth_stats {
    uint32_t struct_size;
    uint32_t bindings; /* currently installed */
    uint64_t binds;
    uint64_t allows;
    uint64_t denies;
    uint64_t undecidable;
} lv_kernel_auth_stats;

/* Kernel default authorization ops. ctx is plugin-private and opaque. */
typedef struct lv_kernel_auth_ops {
    uint32_t api_version; /* LVMPS_KERNEL_AUTH_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*bind)(void *ctx, const lv_auth_binding_record *binding,
                   lv_auth_binding_record *out, lv_diag *diag);
    lv_err (*get_binding)(void *ctx, const lv_cell_id *task,
                          lv_auth_binding_record *out, lv_diag *diag);
    lv_err (*unbind)(void *ctx, const lv_cell_id *task, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_kernel_auth_stats *out, lv_diag *diag);
} lv_kernel_auth_ops;

/* ==========================================================================
 * M4 additive contract: full kernel default authorization model (P/T/B/L,
 * multi-source delegated/independent grants, revocation/expiry, decision
 * plans/policy versions, response deadlines), authorization provider binding
 * host, cross-object modification and lifecycle re-authorization.
 *
 * M1 compatibility: everything above (LVMPS_KERNEL_AUTH_API_VERSION = 1,
 * lv_auth_binding_kind, lv_auth_binding_record, lv_kernel_auth_ops,
 * lvmps_kernel_auth_ops_v1) is unchanged in layout and semantics. M4 adds a
 * separate optional ops symbol, LVMPS_KERNEL_AUTH_MODEL_OPS_SYMBOL, exported by
 * the M4 kplug.kernel_auth implementation (M1 plugin can omit it; M4 consumers
 * fail closed when absent). M1 explicit task bindings remain valid: the M4
 * AUTH hook accepts a matching M1 explicit kernel-default binding with the
 * same failure semantics; when a full model B exists for a subject, B is
 * authoritative and mismatches fail closed. M4 must not weaken M1 rejection
 * paths (missing/corrupt/version mismatch fail closed; no fallback allow).
 *
 * Design boundaries:
 *   - The system does not fix grant/ACL/capability/RBAC structures for user
 *     authorization plugins. User plugins implement their own structure behind
 *     the plugin/auth.h hook and are bound through AuthBinding records
 *     (kernel/binding.h). P/T/B/L below are the kernel default plugin's
 *     reference model only (D13 6.1/19.2); user providers may adopt, trim or
 *     replace them.
 *   - The kernel default model is the authorization reference: capability
 *     snapshot P (Cp), authorization T (Ct, issuer, subject, target instance,
 *     validity/expiry, response deadline, expiry action, predecessor/parent),
 *     local binding B (subject task/sub-Cell onto an instance), and runtime
 *     ledger L (in-flight, reserved/consumed units, pending convergence,
 *     disposal reference). "Two bindings": P is installed at instance
 *     assembly; B is created when a task set/sub-Cell binds onto the instance.
 *     A single task only uses its own B and local ledger.
 *   - Cp/Ct use the frozen M1 compiled allow-entry key (effect_kind,
 *     target_type, max_units; DENY/ALLOW/wildcards; explicit empty set vs
 *     missing key) from kernel/constraint.h. That keeps scope semantics
 *     consistent with kplug.constraint; user providers are free to use other
 *     encodings.
 *   - Multi-source: a subject may hold several T grants, each from a parent
 *     delegation (PARENT_DELEGATE) or an independent authority (RESOURCE_OWNER,
 *     DOMAIN_OWNER, KERNEL, OTHER_AUTHORITY). Every grant is evaluated
 *     separately: any valid grant covering the operation allows (unless an
 *     explicit deny/deny entry applies), explicit deny wins; missing coverage
 *     or no valid grant is UNDECIDABLE/AUTH_MISSING; explicit deny/empty set/
 *     revoked/expired pinned grant is PROBLEM/AUTH_DENIED. Parent/sibling
 *     borrowing is impossible by construction: only grants bound to the
 *     subject's B or whose subject equals the actor are evaluated, and
 *     delegated grants must pin a live parent grant. Independent grants may
 *     exceed the parent's transferable scope and are unaffected by the parent
 *     revoking its delegation; parent lifecycle termination still stops all
 *     child rights (gate ancestor liveness + lifecycle notifications).
 *   - Issuer validity: every authority is limited by its own transferable
 *     scope, the target P (Cp / param ceiling), resource-owner limits and
 *     explicit denies (D13 6.6). A grant never exceeds its issuer's authority.
 *     Issuer availability is revalidated at decision/bind: a stopped/failed/
 *     destroyed issuer cell (or unavailable authority) makes its grants fail
 *     closed (AUTH_UNAVAILABLE); an issuer revoking its grant affects only that
 *     grant/its delegated descendants, not independent grants of other issuers.
 *   - Expiry: validity boundary is now >= expires_at on the same boot
 *     generation; expiry acts per T (RECLAIM or ESCALATE) and does not rely on
 *     a timer waking up. A different boot generation invalidates a time-bound
 *     T (clock basis invalid; fail closed); T is short-lived and is re-obtained
 *     on recovery (not a structure-repo record). response_deadline bounds
 *     in-flight convergence after a change; it never extends new admissions.
 *   - Policy/plan: decisions are bound to an immutable policy_version and
 *     policy_generation plus a compiled decision plan version. install_policy
 *     advances the generation, marks old plans stale and never decreases a
 *     version; plan_compile redecides under the current policy; the AUTH hook
 *     returns LV_E_CONSTRAINT_CHANGED for requests/bindings bound to a stale
 *     plan/policy (old permit never rides a new policy). In-flight admitted
 *     operations may settle; no new effect under an old ticket; pending old
 *     work converges by the declared response deadline.
 *   - Cross-object modification: any plugin (including meta/user auth plugins)
 *     may modify another object after obtaining authorization and passing the
 *     governed flow; the model imposes no "owner only" hard rule. Cross-object
 *     requests use query flag LV_AUTH_QUERY_FLAG_CROSS_OBJECT and OP facts
 *     (lv_auth_op_facts: target owner/object/revision, required process,
 *     authority_ref). If OP flag REQUIRE_PROCESS is set and required_process is
 *     0 (or the process cannot be verified), deny (auth.process_required).
 *     Role/name/origin/kernel identity confers no implicit permission.
 *
 * Provider binding host and routing (plugin/auth.h, kernel/binding.h):
 *   - AuthBinding resolution order for an actor: CELL scope, then COMPONENT,
 *     then DOMAIN, then kernel component scope for kernel materials. Missing
 *     (ABSENT) or corrupt at every applicable scope fails closed (AUTH_MISSING
 *     / AUTH_UNAVAILABLE); there is NO implicit kernel-default fallback. The
 *     assembly/domain owner must install an explicit kernel-default
 *     AuthBinding for domains that choose the kernel default.
 *   - Kernel components/materials (KERNEL_COMPONENT) are bound only to the
 *     kernel default provider by the kernel path; a user plugin binding for
 *     that scope, or a user provider claiming the kernel auth provider id, is
 *     rejected (binding.user_manages_kernel / binding.user_replaces_kernel).
 *   - Explicit kernel default: auth_kind = KERNEL_DEFAULT_EXPLICIT,
 *     provider_id_hash = LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH; decisions route
 *     to the model decide() below. User plugin: auth_kind = USER_PLUGIN; the
 *     bound provider's v1 decide() decides ordinary queries, and its optional
 *     lvmps_auth_m4_v1 decide_m4() decides M4-special queries when its
 *     LV_AUTH_M4_CAP_* allows. A v1-only provider is never sent M4-special
 *     queries; the host fails closed (AUTH_UNAVAILABLE /
 *     auth.provider_unsupported).
 *   - Provider failure/unavailability/over-budget/non-OK/undecidable/corrupt
 *     binding -> fail closed for the governed scope, record a fault fact and
 *     report the exception; never fall back to kernel-default allow and never
 *     try another provider. Provider switch/version update is an explicit new
 *     binding generation (no auto-upgrade); old B/plan become stale
 *     (E_CONSTRAINT_CHANGED) until redecided/rebound; unload of a bound
 *     provider fails closed (reference protection is enforced by the host).
 *   - Slow providers: path class recorded in AuthBinding; strict-hot
 *     deployments reject slow binding (bind_provider) or the host fails closed;
 *     slow decisions happen outside the commit lock and are counted.
 *   - Provider ops acquisition and reference protection (M3 integration): the
 *     v1 lv_auth_ops pointer is obtained for an ACTIVE user plugin via the M3
 *     meta-loader extension lvmps_meta_loader_ext_ops_v1.get_hook_ops(load_id,
 *     LV_PLUGIN_HOOK_AUTH) (kernel/retire.h). The optional lvmps_auth_m4_v1
 *     pointer (M4 ops) is resolved for the same loaded plugin with the M3.2
 *     optional extension lv_meta_loader_ext_ops.resolve_symbol(load_id,
 *     LVMPS_AUTH_M4_SYMBOL, &out) (only ACTIVE plugins; missing symbol ->
 *     E_OUT_OF_SCOPE/MISSING_COVERAGE; pointer valid while loaded, never
 *     cached across unload). When unavailable provider_caps is 0 and all
 *     M4-special queries to that provider fail closed. A binding that holds a
 *     provider must take a retire guard reference (LV_RETIRE_TARGET_AUTH_PROVIDER
 *     with provider id/hash/version + load_id/cell) while bound and release it
 *     after unbind/drain; lv_meta_loader_ext_ops.unload_checked then refuses
 *     unload with E_DRAINING (retire.refs) while a hold is live.
 *   - Mode: modes are granted/bound by the mode service (kernel/modes.h). The
 *     AUTH hook/model does not grant modes; it verifies B.mode equals
 *     query.mode and relies on the mode gate hook for the active ModeGrant.
 *     Unrestricted mode removes only the compiled allow-set coverage
 *     requirement; type/ownership/auth/disposal/gate checks still apply; a
 *     task still needs an explicit T authorization.
 *
 * Lifecycle (M3 lv_lifecycle_event -> lv_binding_lifecycle_event; see
 * kernel/binding.h):
 *   - STOP/ADMISSION_CLOSED/DESTROYED: gate/CellCore blocks new admissions;
 *     existing B/T for the stopped/destroyed cell are unusable; independent
 *     issuer ledger entries are retained, not erased; parent/sibling cannot
 *     borrow child grants.
 *   - OWNER_TRANSFERRED + SAME_GENERATION: independent grants remain valid
 *     under their issuers; parent-delegated grants do not carry over and must
 *     be reissued by the new parent. Transfer does not transfer authorization.
 *   - REAUTH_REQUIRED / NEW_GENERATION / NEW_IMAGE: T/B for the affected
 *     cell/instance become stale; issuers must reissue; old authorization is
 *     not carried across the generation/image change. The issuer's independent
 *     grant ledger is retained for audit; no automatic re-grant.
 *   - FAILED: fail closed for new work; cleanup/pending responsibility stays.
 *
 * Error/detail mapping for M4 ops (closed lv_err/lv_reason; stable tokens):
 *   invalid args/struct_size/ct_count/cp_count -> LV_E_INTERNAL (auth.args)
 *   table/capacity exhausted -> LV_E_POOL_FULL / CAPACITY (auth.capacity)
 *   grant issue:
 *     P ref unknown -> LV_E_OUT_OF_SCOPE/MISSING_COVERAGE (auth.cp_unknown)
 *     parent grant missing/unknown -> LV_E_OUT_OF_SCOPE/MISSING_COVERAGE
 *         (auth.parent_grant_missing); not delegable -> LV_E_OUT_OF_SCOPE/
 *         OUT_OF_SCOPE (auth.parent_not_delegable)
 *     issuer not parent/ancestor -> LV_E_OUT_OF_SCOPE/OWNER_MISMATCH
 *         (auth.not_parent)
 *     Ct not subset of parent/CP, or ceiling exceeds parent/P/resource limit
 *         -> LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE (auth.delegation_exceeds /
 *         auth.resource_limit)
 *     issuer authority mismatch -> LV_E_OUT_OF_SCOPE/OWNER_MISMATCH
 *         (auth.issuer_unauthorized); issuer unavailable -> LV_E_OUT_OF_SCOPE/
 *         AUTH_UNAVAILABLE (auth.issuer_unavailable)
 *     predecessor missing -> LV_E_STALE_HANDLE/HANDLE_STALE (auth.grant_unknown);
 *         expected version mismatch -> LV_E_CONSTRAINT_CHANGED/VERSION_MISMATCH
 *         (auth.version_changed)
 *   grant_get / task_bind / plan_compile / task_get_binding:
 *     grant unknown -> LV_E_STALE_HANDLE (auth.grant_unknown)
 *     grant superseded/version mismatch -> LV_E_CONSTRAINT_CHANGED/
 *         VERSION_MISMATCH (auth.grant_stale / auth.version_changed)
 *     grant revoked -> LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE (auth.grant_revoked);
 *         expired -> LV_E_LEASE_EXPIRED/LEASE_EXPIRED (auth.grant_expired)
 *     subject not bound to grant (task-set membership) -> LV_E_OUT_OF_SCOPE/
 *         OWNER_MISMATCH (auth.subject_mismatch)
 *     binding missing -> LV_E_NOT_READY/NOT_READY (auth.binding_missing);
 *         corrupt -> LV_E_TYPE_MISMATCH/TYPE_MISMATCH (auth.binding_corrupt);
 *         wrong provider kind -> LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE
 *         (auth.wrong_provider)
 *   grant_revoke:
 *     revoker not issuer/authorized -> LV_E_OUT_OF_SCOPE/OWNER_MISMATCH
 *         (auth.revoke_unauthorized); generation CAS mismatch ->
 *         LV_E_CONSTRAINT_CHANGED/BINDING_STALE (binding.generation)
 *   policy_install:
 *     same version different hash -> LV_E_TYPE_MISMATCH/VERSION_MISMATCH
 *         (auth.policy_conflict); decreasing version -> LV_E_CONSTRAINT_CHANGED/
 *         VERSION_MISMATCH (auth.version_changed)
 *   plan_compile / plan_get: missing -> LV_E_NOT_READY/NOT_READY
 *         (auth.plan_missing / auth.binding_missing); stale -> LV_E_CONSTRAINT_
 *         CHANGED/CONSTRAINT_CHANGED (auth.plan_stale)
 *   bind_provider:
 *     user plugin for KERNEL_COMPONENT or kernel material -> LV_E_OUT_OF_SCOPE/
 *         OUT_OF_SCOPE (binding.user_manages_kernel); provider claims kernel
 *         auth id -> LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE (binding.user_replaces_kernel);
 *         self-binding by domain auth plugin -> LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE
 *         (binding.self_binding); provider ops/record mismatch -> LV_E_TYPE_
 *         MISMATCH/TYPE_MISMATCH (auth.provider_version / binding.corrupt);
 *         slow provider under strict-hot -> LV_E_NOT_READY/SLOW_PATH_DISALLOWED
 *         (auth.provider_slow)
 *   get_provider_binding: absent -> LV_E_NOT_READY/NOT_READY (binding.absent);
 *         corrupt -> LV_E_TYPE_MISMATCH/TYPE_MISMATCH (binding.corrupt)
 *   unbind_provider: generation CAS mismatch -> LV_E_CONSTRAINT_CHANGED/
 *         BINDING_STALE (binding.generation); unauthorized -> LV_E_OUT_OF_SCOPE/
 *         OWNER_MISMATCH (auth.revoke_unauthorized)
 *   decide (returns LV_OK with a decision for LEGAL/PROBLEM/UNDECIDABLE):
 *     missing/corrupt binding or B -> UNDECIDABLE, reason AUTH_MISSING;
 *     no valid source / key not covered -> UNDECIDABLE, reason AUTH_MISSING;
 *     explicit deny/empty set/units over limit/revoked or expired pinned
 *     grant/required process missing -> PROBLEM, reason AUTH_DENIED;
 *     policy/plan/binding/grant version stale -> out.status
 *         LV_E_CONSTRAINT_CHANGED, verdict non-LEGAL (gate propagates
 *         E_CONSTRAINT_CHANGED);
 *     unknown/unsupported facts or target mismatch -> UNDECIDABLE/
 *         MISSING_COVERAGE (auth.facts / auth.target_mismatch);
 *     B.mode != query.mode -> PROBLEM/MODE_VIOLATION (auth.mode_mismatch);
 *     issuer unavailable -> UNDECIDABLE/AUTH_UNAVAILABLE;
 *     delegated parent chain deeper than LVMPS_AUTH_MAX_PARENT_DEPTH ->
 *         out.status LV_E_DEPTH_EXCEEDED, verdict UNDECIDABLE, reason
 *         DEPTH_EXCEEDED, detail auth.parent_depth (unless another source
 *         allows or explicitly denies);
 *     args error -> return LV_E_INTERNAL, out non-LEGAL.
 *   notify_lifecycle: unknown cell -> LV_E_STALE_HANDLE/HANDLE_STALE; events are
 *         idempotent; invalid args -> LV_E_INTERNAL.
 *
 * Evidence: decisions may carry LV_EVIDENCE_POLICY (version
 * LVMPS_AUTH_EVIDENCE_VERSION = 1, digest = FNV-1a 64 over canonical policy/
 * grant/decision inputs, data optional/borrowed); evidence is traceability, not
 * authority, and never replaces version revalidation at gate commit.
 */
#define LVMPS_KERNEL_AUTH_MODEL_API_VERSION 1u
#define LVMPS_KERNEL_AUTH_MODEL_OPS_SYMBOL "lvmps_kernel_auth_model_ops_v1"
#define LVMPS_AUTH_EVIDENCE_VERSION 1u
#define LVMPS_AUTH_MAX_SOURCES 16u
#define LVMPS_AUTH_MAX_CT_ENTRIES LVMPS_ALLOW_VIEW_MAX_ENTRIES
#define LVMPS_AUTH_MAX_CP_ENTRIES LVMPS_ALLOW_VIEW_MAX_ENTRIES
/* M10 WP-13: bound on the number of PARENT_DELEGATE hops followed from an
 * evaluated grant. A chain with at most this many delegated grants is
 * verified in full; a longer chain fails closed with the named depth bound
 * below (never an unbounded walk). */
#define LVMPS_AUTH_MAX_PARENT_DEPTH 16u

/* Detail tokens. */
#define LVMPS_AUTH_DETAIL_ARGS "auth.args"
#define LVMPS_AUTH_DETAIL_CAPACITY "auth.capacity"
#define LVMPS_AUTH_DETAIL_CP_UNKNOWN "auth.cp_unknown"
#define LVMPS_AUTH_DETAIL_CT_TOO_LARGE "auth.ct_too_large"
#define LVMPS_AUTH_DETAIL_NOT_PARENT "auth.not_parent"
#define LVMPS_AUTH_DETAIL_PARENT_GRANT_MISSING "auth.parent_grant_missing"
#define LVMPS_AUTH_DETAIL_PARENT_NOT_DELEGABLE "auth.parent_not_delegable"
#define LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS "auth.delegation_exceeds"
#define LVMPS_AUTH_DETAIL_RESOURCE_LIMIT "auth.resource_limit"
#define LVMPS_AUTH_DETAIL_ISSUER_UNAUTHORIZED "auth.issuer_unauthorized"
#define LVMPS_AUTH_DETAIL_ISSUER_UNAVAILABLE "auth.issuer_unavailable"
#define LVMPS_AUTH_DETAIL_SUBJECT_MISMATCH "auth.subject_mismatch"
#define LVMPS_AUTH_DETAIL_GRANT_UNKNOWN "auth.grant_unknown"
#define LVMPS_AUTH_DETAIL_VERSION_CHANGED "auth.version_changed"
#define LVMPS_AUTH_DETAIL_GRANT_STALE "auth.grant_stale"
#define LVMPS_AUTH_DETAIL_GRANT_REVOKED "auth.grant_revoked"
#define LVMPS_AUTH_DETAIL_GRANT_EXPIRED "auth.grant_expired"
#define LVMPS_AUTH_DETAIL_REVOKE_UNAUTHORIZED "auth.revoke_unauthorized"
#define LVMPS_AUTH_DETAIL_POLICY_CONFLICT "auth.policy_conflict"
#define LVMPS_AUTH_DETAIL_PLAN_STALE "auth.plan_stale"
#define LVMPS_AUTH_DETAIL_PLAN_MISSING "auth.plan_missing"
#define LVMPS_AUTH_DETAIL_BINDING_MISSING "auth.binding_missing"
#define LVMPS_AUTH_DETAIL_BINDING_CORRUPT "auth.binding_corrupt"
#define LVMPS_AUTH_DETAIL_BINDING_STALE "auth.binding_stale"
#define LVMPS_AUTH_DETAIL_PROVIDER_UNSUPPORTED "auth.provider_unsupported"
#define LVMPS_AUTH_DETAIL_PROVIDER_UNAVAILABLE "auth.provider_unavailable"
#define LVMPS_AUTH_DETAIL_PROVIDER_FAILED "auth.provider_failed"
#define LVMPS_AUTH_DETAIL_PROVIDER_VERSION "auth.provider_version"
#define LVMPS_AUTH_DETAIL_PROVIDER_SLOW "auth.provider_slow"
#define LVMPS_AUTH_DETAIL_PROCESS_REQUIRED "auth.process_required"
#define LVMPS_AUTH_DETAIL_TARGET_MISMATCH "auth.target_mismatch"
#define LVMPS_AUTH_DETAIL_FACTS "auth.facts"
#define LVMPS_AUTH_DETAIL_MODE_MISMATCH "auth.mode_mismatch"
#define LVMPS_AUTH_DETAIL_USER_REPLACES_KERNEL "auth.user_replaces_kernel"
#define LVMPS_AUTH_DETAIL_USER_MANAGES_KERNEL "auth.user_manages_kernel"
#define LVMPS_AUTH_DETAIL_SELF_BINDING "auth.self_binding"
#define LVMPS_AUTH_DETAIL_WRONG_PROVIDER "auth.wrong_provider"
#define LVMPS_AUTH_DETAIL_PARENT_DEPTH "auth.parent_depth"

/* Normative model rules for the M4 kernel default provider (kplug.kernel_auth).
 * The service validates authority/times/lifecycle against live state (CellCore,
 * kernel path, host authority records); P/T/B/L are transient (not persisted as
 * structure records; T is re-obtained after recovery; key bindings are the
 * persistent records in kernel/binding.h).
 *
 * P (capability_install/get):
 *   - cp_count <= LVMPS_AUTH_MAX_CP_ENTRIES (64); cp_format ==
 *     LVMPS_ALLOW_ENTRY_FORMAT_M1; entries have reserved == 0 and known
 *     effect_kind/flags; cp empty = explicitly empty capability range (deny all,
 *     never unlimited). snapshot_version 0 -> assigned monotonically; get by
 *     exact snapshot_version; unknown -> E_OUT_OF_SCOPE/MISSING_COVERAGE
 *     (auth.cp_unknown). content_hash covers the canonical P fields.
 *
 * T (grant_issue/get/list/revoke):
 *   - Common: struct_size/flags/ct_count valid; p_ref references an installed P;
 *     ct_format M1; issuer_domain, issuer_id_hash non-zero; subject and
 *     target_instance valid; principal zero (= subject) or valid; issuer_kind
 *     not NONE; expiry_action valid; flags only DELEGABLE. failure before
 *     assignment has no side effect.
 *   - PARENT_DELEGATE (source DELEGATED): parent_auth_ref + parent_auth_version
 *     must pin the exact current ACTIVE parent grant (parent auth_version,
 *     not revoked/superseded/expired, LV_AUTH_GRANT_FLAG_DELEGABLE set);
 *     issuer_cell valid and is the parent or an ancestor of subject
 *     (CellCore parent chain; subject != issuer_cell); parent grant subject ==
 *     issuer_cell; target_instance and p_ref equal the parent's; child Ct must
 *     be a subset of the parent Ct (see containment below); child effective
 *     unit ceiling must not exceed the parent's; resource_owner must equal the
 *     parent's; parent_auth_ref must be 0 for all other issuer kinds.
 *   - RESOURCE_OWNER (INDEPENDENT): issuer_cell must equal the effective
 *     resource owner (resource_owner if non-zero else target_instance);
 *     Ct must be a subset of P.Cp; effective unit ceiling = min of non-zero
 *     P.param_limit_units and resource_limit_units; each non-zero Ct ALLOW
 *     max_units must be <= that ceiling. May exceed any parent scope (no parent
 *     ref); parent/sibling cannot borrow it.
 *   - DOMAIN_OWNER (INDEPENDENT): issuer is the domain owner (a root Cell of
 *     the same realm, or a configured owner matching issuer_id_hash); Ct subset
 *     of P.Cp; may exceed parent. KERNEL (ROOT): kernel path authority; Ct
 *     subset of P.Cp. OTHER_AUTHORITY (INDEPENDENT): issuer_id_hash non-zero,
 *     authority_proof non-empty, authority verified by the host registry;
 *     Ct subset of P.Cp.
 *   - Containment (child Ct <= parent scope S, where S is parent Ct or P.Cp):
 *     for every child ALLOW entry there must be a matching ALLOW entry in S
 *     (same effect_kind/target_type, or wildcard via LVMPS_ALLOW_ANY / target 0)
 *     whose max_units is 0 or >= the child max_units (child 0 = unlimited
 *     requires parent 0); and no DENY entry in S matching the child key. A
 *     child DENY entry may further restrict (it never needs coverage). S with
 *     zero entries allows no child ALLOW entry (empty child Ct is trivially a
 *     subset). Ceiling inflation beyond S is rejected (auth.delegation_exceeds
 *     / auth.resource_limit).
 *   - Supersede: predecessor_ref = grant_id, auth_version = expected current
 *     version or 0 (latest); same subject, issuer identity/domain/kind,
 *     target_instance; authority rules revalidated; new auth_version =
 *     current + 1; old version becomes SUPERSEDED for new admissions; old
 *     in-flight operations converge by the old T's response_deadline. A
 *     revoked/expired predecessor cannot be superseded (issue a new grant).
 *     Grant ids are unique per issuance domain/boot generation; unknown ->
 *     E_STALE_HANDLE (auth.grant_unknown).
 *   - grant_get/list: auth_version 0 = current; output flags include
 *     REVOKED/SUPERSEDED/EXPIRED evaluated at the service clock; expired when
 *     expires_at is non-zero and either the clock boot generation differs or
 *     now >= expires_at.
 *   - grant_revoke: expected_auth_version 0 = current else exact CAS (mismatch
 *     -> E_CONSTRAINT_CHANGED/VERSION_MISMATCH auth.version_changed). Allowed
 *     revokers: the issuer itself (revoker_id_hash == issuer_id_hash or
 *     revoker_cell == issuer_cell), or a superior authority for its own grants
 *     (kernel path for kernel scope; domain owner for grants it issued). A
 *     parent revoking its delegation does not affect independent grants from
 *     other issuers; delegated descendants pinned to the revoked parent fail
 *     closed at decision/bind. Revocation is terminal for that version;
 *     independent issuer ledger entries stay.
 *
 * B (task_bind/unbind/get) and L (ledger_get):
 *   - Resolve the actor's AuthBinding (CELL > COMPONENT > DOMAIN >
 *     KERNEL_COMPONENT); missing/corrupt fails closed. Kernel default branch:
 *     grant_id/p_ref required; grant current and active; subject is grant.subject
 *     or a task-set descendant of it (CellCore parent chain; else
 *     auth.subject_mismatch); target_instance == grant.target_instance; p_ref
 *     == grant.p_ref; mode == subject Cell's authoritative mode; compile a plan
 *     under the current policy; assign auth_version (must equal expected
 *     input if non-zero), effective_generation (monotonic), provider binding
 *     hash, policy_version, plan_version. User provider branch: grant_id and
 *     p_ref must be 0; auth_version input non-zero (provider-defined version);
 *     policy_version = auth_version; plan basis USER_PROVIDER; observe(BOUND)
 *     may be notified but is not authority; decide failures fail closed.
 *     Replacing B bumps effective_generation; old B is stale; old admitted
 *     operations may settle.
 *   - effective_limit = min of non-zero P.param_limit_units and
 *     T.resource_limit_units; an operation requests units from OP facts.
 *   - L.in_flight/reserved_units mirror CellCore/gate; pending_convergence_ops
 *     and response_deadline track old operations; disposal_ref is the
 *     registered disposition record.
 *
 * Policy/plan:
 *   - policy_install: policy_version non-zero, non-decreasing; same version +
 *     same hash = idempotent; same version + different hash = auth.policy_conflict;
 *     lower version = auth.version_changed; new version bumps policy_generation
 *     and marks all plans stale. plan_compile redecides the current B under the
 *     current policy (kernel: B/T/P current; user: binding/version current),
 *     bumps plan_version, updates B; old plans stale. plan_get returns the
 *     current plan; missing -> auth.plan_missing. A request whose B policy/plan
 *     is not current fails E_CONSTRAINT_CHANGED (out.status); old in-flight
 *     operations may settle but no new admission under an old plan.
 *
 * decide (kernel default model):
 *   1. Validate args; query.facts must be OP_V1 (else UNDECIDABLE/
 *      MISSING_COVERAGE auth.facts); unknown OP flags/codec, invalid
 *      effect_kind/target_type, or target_type inconsistent with query.target
 *      (when target non-zero) -> UNDECIDABLE/MISSING_COVERAGE
 *      (auth.facts/auth.target_mismatch). CROSS_OBJECT without OP flag
 *      CROSS_OBJECT is inconsistent -> fail closed.
 *   2. Cross-object: if OP flag REQUIRE_PROCESS is set and required_process == 0
 *      -> PROBLEM/AUTH_DENIED (auth.process_required); if REVISION_BOUND and
 *      target_revision == 0 -> UNDECIDABLE/MISSING_COVERAGE (auth.facts). The
 *      model never rejects a target merely because subject != target_owner;
 *      the grant and the governed process decide. target_owner/authority_ref
 *      are passed through facts; revision is revalidated at the actual
 *      resource entry.
 *   3. B: missing/corrupt -> UNDECIDABLE/AUTH_MISSING (auth.binding_missing /
 *      auth.binding_corrupt); binding_gen/task_gen must match query; current
 *      resolved provider binding must be explicit kernel default and its
 *      content_hash must equal B.provider_binding_hash and the grant's binding
 *      (else E_CONSTRAINT_CHANGED/auth.binding_stale or auth.wrong_provider for
 *      a user-bound subject); B.policy_version/plan_version must be current
 *      (else out.status = LV_E_CONSTRAINT_CHANGED, reason CONSTRAINT_CHANGED,
 *      auth.plan_stale); B.mode == query.mode (else PROBLEM/MODE_VIOLATION
 *      auth.mode_mismatch).
 *   4. Sources: every current ACTIVE grant whose subject == query.subject
 *      (deduped), plus the grant referenced by B (task-set binding). For each
 *      source: version must equal the pinned version in B or be current; a
 *      pinned grant that is superseded/revoked/expired is an explicit deny
 *      (PROBLEM/AUTH_DENIED, auth.grant_stale/revoked/expired); delegated
 *      grants require the pinned parent chain ACTIVE+DELEGABLE; issuer
 *      availability (issuer_cell READY/RUNNING when set) must hold (else
 *      UNDECIDABLE/AUTH_UNAVAILABLE); target_instance must equal B.instance;
 *      P.param_limit/resource_limit ceilings apply. Evaluate Ct entries:
 *      any matching DENY -> source DENY; else any matching ALLOW with units <=
 *      matching entry max_units (0 = no entry limit) and units <= effective
 *      ceiling -> source ALLOW (over-limit is explicit DENY); else if
 *      ct_count == 0 -> source DENY (explicit empty set); else source
 *      UNDECIDED (missing key).
 *      A delegated source whose parent chain needs more than
 *      LVMPS_AUTH_MAX_PARENT_DEPTH PARENT_DELEGATE hops is not walked further:
 *      that source evaluates as UNDECIDABLE with status LV_E_DEPTH_EXCEEDED,
 *      reason DEPTH_EXCEEDED and detail LVMPS_AUTH_DETAIL_PARENT_DEPTH
 *      (auth.parent_depth); exactly LVMPS_AUTH_MAX_PARENT_DEPTH hops are
 *      allowed. The bound only invalidates that delegated source: another
 *      independent source may still ALLOW; if no source allows/denies, the
 *      aggregate is LV_E_DEPTH_EXCEEDED / DEPTH_EXCEEDED (auth.parent_depth).
 *   5. Aggregate: any source DENY -> PROBLEM/AUTH_DENIED (explicit deny wins);
 *      else any source ALLOW -> LEGAL/ALLOW; else (no source, or all
 *      undecided) -> UNDECIDABLE/AUTH_MISSING. result.policy_version =
 *      B.policy_version; flags set EXPLICIT_DEFAULT / DELEGATED_SOURCE /
 *      INDEPENDENT_SOURCE / RESPONSE_DEADLINE as applicable; evidence may be
 *      LV_EVIDENCE_POLICY v1 with FNV digest. Parent/sibling grants are never
 *      included (no borrowing).
 *
 * Provider binding (bind_provider/get/unbind/list):
 *   - Validate the AuthBinding request per kernel/binding.h, then resolve
 *     provider_ops/m4_ops: kernel default requires both NULL; user plugin
 *     requires provider_ops matching the record (api_version, non-empty
 *     provider_id+FNV hash, version, path class, flags == 0, decide != NULL) and
 *     optional m4_ops (api_version, caps known bits, flags 0, decide_m4 != NULL;
 *     record provider_caps must equal m4_ops->caps, 0 if absent). Mismatch ->
 *     E_TYPE_MISMATCH/TYPE_MISMATCH (auth.provider_version).
 *   - KERNEL_COMPONENT scope: kernel default only, authority KERNEL_PATH;
 *     user plugin or non-kernel authority -> binding.user_manages_kernel;
 *     user provider with kernel auth id -> binding.user_replaces_kernel;
 *     domain auth plugin binding itself -> binding.self_binding.
 *   - Strict-hot deployments: a slow provider (path class SLOW) is rejected at
 *     bind_provider or fails closed (E_NOT_READY/SLOW_PATH_DISALLOWED
 *     auth.provider_slow); slow decisions run outside the commit lock and are
 *     counted by the gate.
 *   - bind_provider request record_generation 0; identical active content is
 *     idempotent; different content -> generation+1; old binding is stale for
 *     new admissions. unbind creates a REVOKED generation (CAS
 *     expected_generation; 0 = current); authorized revoker only; kernel
 *     binding cannot be unbound by user authority. get returns ABSENT ->
 *     E_NOT_READY/binding.absent or CORRUPT -> E_TYPE_MISMATCH/binding.corrupt.
 *   - AUTH hook routes: explicit default -> model decide(); user plugin ->
 *     v1 decide() for ordinary queries and m4_ops.decide_m4() for cross-object/
 *     mode-grant queries when the cap is set; absent cap -> fail closed
 *     (AUTH_UNAVAILABLE auth.provider_unsupported). Provider non-OK, non-LEGAL,
 *     undecidable, over-budget, exception -> fail closed (no fallback).
 *
 * notify_lifecycle: see kernel/binding.h. Additionally: REAUTH_REQUIRED/
 * NEW_GENERATION/NEW_IMAGE invalidates B and T for the affected cell/instance
 * (issuers reissue); SAME_GENERATION transfer keeps independent grants valid
 * but invalidates parent-delegated grants; DESTROYED drops B/L for the cell
 * while retaining independent grant ledger entries; STOP/ADMISSION_CLOSED/
 * FAILED fail closed for new work (gate ancestor checks also enforce).
 */

typedef enum lv_auth_issuer_kind {
    LV_AUTH_ISSUER_NONE = 0,
    LV_AUTH_ISSUER_PARENT_DELEGATE = 1, /* parent Cell/task delegation */
    LV_AUTH_ISSUER_RESOURCE_OWNER = 2,  /* independent: resource owner */
    LV_AUTH_ISSUER_DOMAIN_OWNER = 3,    /* independent: domain owner */
    LV_AUTH_ISSUER_KERNEL = 4,          /* root: kernel path authority */
    LV_AUTH_ISSUER_OTHER_AUTHORITY = 5  /* independent: other authority + proof */
} lv_auth_issuer_kind;

typedef enum lv_auth_source_kind {
    LV_AUTH_SOURCE_NONE = 0,
    LV_AUTH_SOURCE_DELEGATED = 1,
    LV_AUTH_SOURCE_INDEPENDENT = 2,
    LV_AUTH_SOURCE_ROOT = 3
} lv_auth_source_kind;

typedef enum lv_auth_expiry_action {
    LV_AUTH_EXPIRY_NONE = 0,
    LV_AUTH_EXPIRY_RECLAIM = 1,  /* stop new use; reclaim/close per resource contract */
    LV_AUTH_EXPIRY_ESCALATE = 2  /* escalate to the agreed recipient; keep pending responsibility */
} lv_auth_expiry_action;

/* Grant flags. Input accepts only DELEGABLE (and 0); service fills the output
 * state flags: REVOKED, SUPERSEDED, EXPIRED. */
enum {
    LV_AUTH_GRANT_FLAG_NONE = 0,
    LV_AUTH_GRANT_FLAG_DELEGABLE = 1u << 0,  /* parent may delegate within its Ct */
    LV_AUTH_GRANT_FLAG_REVOKED = 1u << 1,    /* out: revoked */
    LV_AUTH_GRANT_FLAG_SUPERSEDED = 1u << 2, /* out: newer auth_version exists */
    LV_AUTH_GRANT_FLAG_EXPIRED = 1u << 3,    /* out: expiry predicate true */
    LV_AUTH_GRANT_FLAG_RESERVED_MASK = ~0xFu
};

/* Capability snapshot P. Cp is an array of M1 allow entries; 0 entries means
 * an explicitly empty capability range (deny all), never "unlimited". A
 * snapshot is installed for an instance and referenced by T/B through
 * snapshot_version. cp points to service-owned storage on get; borrowed for
 * the issue call. snapshot_version 0 on install -> assigned monotonically. */
typedef struct lv_auth_capability_snapshot {
    uint32_t struct_size;
    uint32_t flags;               /* must be 0 */
    uint64_t snapshot_version;    /* out: non-zero ref; in: 0 for new */
    uint64_t content_hash;        /* out: FNV-1a 64 of canonical P */
    uint64_t type_content_hash;   /* type snapshot/content address */
    uint64_t impl_version;        /* implementation version */
    uint64_t param_limit_units;   /* per-op ceiling; 0 = no additional */
    uint64_t compiled_rule_version;
    uint64_t cp_view_id;          /* compiled allow-view identity; 0 if none */
    uint64_t cp_view_version;
    uint32_t cp_count;            /* <= LVMPS_AUTH_MAX_CP_ENTRIES */
    uint32_t cp_format;           /* LVMPS_ALLOW_ENTRY_FORMAT_M1 */
    const lv_allow_entry *cp;     /* borrowed on issue; service-owned on get */
    uint64_t source_ref;          /* type snapshot/instance registration ref */
    uint64_t reserved;            /* must be 0 */
} lv_auth_capability_snapshot;

/* Authorization T. Short-lived; not a structure-repo record and not restored
 * across crash (re-obtain after recovery). Ct is an array of M1 allow entries
 * (flags ALLOW/DENY, effect_kind ANY, target_type 0 wildcard, max_units 0 =
 * no per-entry limit); the effective per-operation ceiling is min of non-zero
 * P.param_limit_units and resource_limit_units, plus matching entry max_units.
 * Empty Ct (ct_count == 0) is an explicit empty set (deny), distinct from a
 * missing key. On issue, grant_id/auth_version/content_hash/source_kind are
 * assigned by the service (input grant_id 0, auth_version 0 for new; on
 * supersede predecessor_ref = grant_id and auth_version = expected current
 * version or 0). On get, ct points to service-owned storage. */
typedef struct lv_auth_grant {
    uint32_t struct_size;
    uint32_t flags;               /* input: DELEGABLE; output adds state bits */
    uint64_t grant_id;            /* out on issue; 0 on new input; CAS on supersede */
    uint64_t auth_version;        /* out; expected current on supersede (0 = latest) */
    uint64_t issuer_domain;       /* non-zero issuing domain */
    uint32_t issuer_kind;         /* lv_auth_issuer_kind */
    uint32_t source_kind;         /* out: derived lv_auth_source_kind */
    lv_cell_id issuer_cell;       /* parent/resource-owner/domain-owner cell; may be zero for kernel config */
    uint64_t issuer_id_hash;      /* authority identity; non-zero */
    lv_cell_id subject;           /* task set or sub-Cell; valid Cell id */
    lv_cell_id principal;         /* acting principal; zero = subject */
    lv_cell_id target_instance;   /* target instance generation; valid Cell id */
    lv_cell_id resource_owner;    /* resource/domain owner; zero = target_instance */
    uint64_t predecessor_ref;     /* 0 = new grant; else grant_id to supersede */
    uint64_t parent_auth_ref;     /* delegated: parent grant_id; 0 independent/root */
    uint64_t parent_auth_version; /* delegated: exact parent auth_version pinned */
    uint64_t p_ref;               /* capability snapshot ref (snapshot_version) */
    uint64_t resource_limit_units;/* resource-owner per-op ceiling; 0 = no additional */
    uint64_t ct_view_id;          /* compiled Ct allow-view id; 0 if none */
    uint64_t ct_view_version;
    uint32_t ct_count;            /* <= LVMPS_AUTH_MAX_CT_ENTRIES; 0 = explicit empty */
    uint32_t ct_format;           /* LVMPS_ALLOW_ENTRY_FORMAT_M1 */
    const lv_allow_entry *ct;     /* borrowed on issue; service-owned on get */
    uint32_t expiry_action;       /* lv_auth_expiry_action */
    uint32_t reserved;            /* must be 0 */
    lv_mono_time valid_from;      /* zero = immediately */
    lv_mono_time expires_at;      /* zero = no expiry; now >= expires => expired */
    lv_mono_time response_deadline; /* convergence deadline; zero = none */
    lv_evidence authority_proof;  /* borrowed; evidence of issuer authority */
    uint64_t content_hash;        /* out: FNV-1a 64 of canonical T */
    uint64_t reserved2;           /* must be 0 */
} lv_auth_grant;

/* Local binding B: a task set/sub-Cell bound onto an instance. For the kernel
 * default provider, grant_id/auth_version/p_ref reference T/P and the plan is
 * compiled from them; for a user plugin provider, grant_id and p_ref are 0 and
 * auth_version is the provider-defined authorization version (non-zero),
 * policy_version == auth_version, plan basis is USER_PROVIDER. task_bind
 * assigns effective_generation (monotonic per subject), provider_binding_hash
 * (resolved AuthBinding content hash), policy_version and plan_version. B is
 * short-lived/local; the service keeps the current B per subject. */
typedef struct lv_auth_local_binding {
    uint32_t struct_size;
    uint32_t flags;               /* must be 0 */
    lv_cell_id subject;           /* task/sub-Cell; valid */
    lv_cell_id instance;          /* target instance generation; valid */
    uint64_t binding_gen;         /* non-zero; must match gate versions.binding_gen */
    uint64_t task_gen;            /* non-zero; must match gate versions.task_gen */
    uint64_t grant_id;            /* kernel default: T ref; user plugin: 0 */
    uint64_t auth_version;        /* out: T auth_version (kernel) or provider auth version (user) */
    uint64_t p_ref;               /* kernel default: P ref; user plugin: 0 */
    uint64_t effective_generation;/* out: monotonic per subject */
    uint64_t service_protocol_version; /* non-zero */
    uint64_t compiled_view_id;    /* compiled view allowed for this binding; 0 if none */
    uint64_t compiled_view_version;
    uint64_t provider_binding_hash; /* out: resolved AuthBinding content_hash */
    uint64_t policy_version;      /* out: bound policy version */
    uint64_t plan_version;        /* out: bound decision-plan version */
    uint64_t mode;                /* lv_mode; must match subject cell's authoritative mode */
    uint64_t reserved;            /* must be 0 */
} lv_auth_local_binding;

/* Runtime ledger L. in_flight/reserved_units mirror CellCore/gate counters for
 * the subject; pending_convergence_ops/response_deadline track old operations
 * converging after a revocation/policy/version change; disposal_ref identifies
 * the registered disposition record. L never writes back into P/T. */
typedef struct lv_auth_runtime_ledger {
    uint32_t struct_size;
    uint32_t flags;               /* must be 0 */
    lv_cell_id subject;
    uint64_t binding_gen;
    uint64_t task_gen;
    uint64_t in_flight;
    uint64_t reserved_units;
    uint64_t consumed_units;
    uint64_t pending_convergence_ops;
    uint64_t disposal_ref;
    lv_mono_time response_deadline;
    uint64_t last_converged_op_seq;
    uint64_t reserved2;           /* must be 0 */
} lv_auth_runtime_ledger;

/* Policy snapshot install request/info. policy_version is a non-zero content
 * version; policy_generation is assigned monotonically by the service (never
 * decreases). Same policy_version + same content_hash is idempotent; same
 * version + different hash -> auth.policy_conflict; a lower version ->
 * auth.version_changed. Installing a new policy marks all existing plans
 * stale; new admissions fail E_CONSTRAINT_CHANGED until plan_compile (or
 * task_bind) redecides under the new policy. */
typedef struct lv_auth_policy_spec {
    uint32_t struct_size;
    uint32_t flags;               /* must be 0 */
    uint64_t policy_version;      /* non-zero */
    uint64_t content_hash;        /* non-zero; FNV of policy content */
    lv_evidence evidence;         /* borrowed; optional */
    uint64_t reserved;            /* must be 0 */
} lv_auth_policy_spec;

typedef struct lv_auth_policy_info {
    uint32_t struct_size;
    uint32_t flags;               /* must be 0 */
    uint64_t policy_version;
    uint64_t policy_generation;   /* out: monotonic */
    uint64_t previous_policy_version;
    uint64_t content_hash;
    uint64_t installed_at_ns;
    uint64_t boot_generation;
    uint64_t reserved;
} lv_auth_policy_info;

/* Decision plan: the immutable evaluation plan bound to a B and policy
 * version. Plan basis: KERNEL_MODEL (compiled from P/T/grants/policy) or
 * USER_PROVIDER (provider-defined; plan_compile revalidates binding/version).
 * Plan version is monotonic per subject; old plans are stale and fail closed
 * with E_CONSTRAINT_CHANGED. source_count is the number of effective grants
 * considered by the kernel model (0 for USER_PROVIDER). */
typedef enum lv_auth_plan_basis {
    LV_AUTH_PLAN_BASIS_KERNEL_MODEL = 1,
    LV_AUTH_PLAN_BASIS_USER_PROVIDER = 2
} lv_auth_plan_basis;

typedef struct lv_auth_decision_plan {
    uint32_t struct_size;
    uint32_t flags;               /* must be 0 */
    lv_cell_id subject;
    lv_cell_id instance;
    uint64_t binding_gen;
    uint64_t task_gen;
    uint64_t plan_id;
    uint64_t plan_version;        /* out: monotonic per subject */
    uint64_t policy_version;
    uint64_t policy_generation;
    uint64_t grant_id;
    uint64_t auth_version;
    uint64_t p_ref;
    uint64_t mode;
    uint64_t provider_binding_hash;
    uint64_t compiled_view_id;
    uint64_t compiled_view_version;
    uint32_t source_count;        /* out */
    uint32_t basis;               /* lv_auth_plan_basis */
    lv_mono_time expires_at;
    lv_mono_time response_deadline;
    uint64_t content_hash;        /* out: FNV of canonical plan */
    uint64_t reserved;
} lv_auth_decision_plan;

/* Per-source explanation entry (explain): outcome of one effective grant
 * (delegated or independent) for the query. matched = 1 when the source
 * allowed the operation. */
typedef struct lv_auth_source_info {
    uint32_t struct_size;
    uint32_t source_kind;         /* lv_auth_source_kind */
    uint32_t verdict;             /* lv_tri */
    uint32_t matched;             /* 1 = this source satisfied the request */
    uint64_t grant_id;
    uint64_t auth_version;
    uint64_t issuer_id_hash;
    uint64_t policy_version;
    lv_err status;
    lv_reason reason;
    uint64_t reserved;
} lv_auth_source_info;

typedef struct lv_auth_model_stats {
    uint32_t struct_size;
    uint32_t capabilities;
    uint32_t grants_active;
    uint32_t plans_active;
    uint64_t policy_generation;
    uint64_t grants_issued;
    uint64_t grants_delegated;
    uint64_t grants_independent;
    uint64_t grants_revoked;
    uint64_t grants_expired;
    uint64_t grants_superseded;
    uint64_t task_binds;
    uint64_t task_unbinds;
    uint64_t allows;
    uint64_t denies;
    uint64_t undecidables;
    uint64_t source_allows;
    uint64_t source_denies;
    uint64_t explicit_default_decisions;
    uint64_t self_grants_denied;
    uint64_t user_manages_kernel_denied;
    uint64_t provider_bindings_active;
    uint64_t provider_bindings_kernel_default;
    uint64_t provider_bindings_user;
    uint64_t lifecycle_events;
} lv_auth_model_stats;

/* Full kernel default authorization model ops. ctx is plugin-private. All
 * functions are called on the kplug.kernel_auth M4 instance. */
typedef struct lv_kernel_auth_model_ops {
    uint32_t api_version; /* LVMPS_KERNEL_AUTH_MODEL_API_VERSION */
    uint32_t struct_size;
    void *ctx;

    /* P: install (snapshot_version 0 -> assigned) and get (exact version). */
    lv_err (*capability_install)(void *ctx,
                                 const lv_auth_capability_snapshot *in,
                                 lv_auth_capability_snapshot *out,
                                 lv_diag *diag);
    lv_err (*capability_get)(void *ctx, uint64_t snapshot_version,
                             lv_auth_capability_snapshot *out, lv_diag *diag);

    /* T: issue (new, delegated or independent) / supersede (predecessor_ref),
     * exact get (auth_version 0 = current), list by subject (zero subject =
     * all), revoke (CAS expected_auth_version; 0 = current). */
    lv_err (*grant_issue)(void *ctx, const lv_auth_grant *in,
                          lv_auth_grant *out, lv_diag *diag);
    lv_err (*grant_get)(void *ctx, uint64_t grant_id, uint64_t auth_version,
                        lv_auth_grant *out, lv_diag *diag);
    lv_err (*grant_list)(void *ctx, const lv_cell_id *subject,
                         lv_auth_grant *out, size_t cap, size_t *out_count,
                         lv_diag *diag);
    lv_err (*grant_revoke)(void *ctx, uint64_t grant_id,
                           uint64_t expected_auth_version,
                           const lv_binding_revoke_spec *spec, lv_diag *diag);

    /* B and L: second binding onto an instance; get/unbind; ledger read. */
    lv_err (*task_bind)(void *ctx, const lv_auth_local_binding *in,
                        lv_auth_local_binding *out, lv_diag *diag);
    lv_err (*task_unbind)(void *ctx, const lv_cell_id *subject,
                          lv_diag *diag);
    lv_err (*task_get_binding)(void *ctx, const lv_cell_id *subject,
                               lv_auth_local_binding *out, lv_diag *diag);
    lv_err (*ledger_get)(void *ctx, const lv_cell_id *subject,
                         lv_auth_runtime_ledger *out, lv_diag *diag);

    /* Policy and decision plan. plan_compile redecides the current B under
     * the current policy (kernel model: validates B/T/P/policy; user provider:
     * revalidates binding/auth version and bumps plan_version); it returns the
     * new plan and updates B. plan_get returns the current plan. */
    lv_err (*policy_install)(void *ctx, const lv_auth_policy_spec *spec,
                             lv_auth_policy_info *out, lv_diag *diag);
    lv_err (*plan_compile)(void *ctx, const lv_cell_id *subject,
                           lv_auth_decision_plan *out, lv_diag *diag);
    lv_err (*plan_get)(void *ctx, const lv_cell_id *subject,
                       lv_auth_decision_plan *out, lv_diag *diag);

    /* Kernel default model decision for one query (multi-source over grants of
     * the subject/B; cross-object via OP facts; provider routing is done by the
     * AUTH hook, not here). Returns LV_OK when a decision was produced (see
     * out->verdict/status/reason); LV_E_INTERNAL on args. explain lists each
     * effective source; if cap < total it fills cap entries and returns
     * LV_E_ARENA_FULL with out_count = total (out_result still filled). */
    lv_err (*decide)(void *ctx, const lv_auth_query *query,
                     lv_auth_result *out, lv_diag *diag);
    lv_err (*explain)(void *ctx, const lv_auth_query *query,
                      lv_auth_source_info *out, size_t cap, size_t *out_count,
                      lv_auth_result *out_result, lv_diag *diag);

    /* Provider binding host (kernel/binding.h AuthBinding).
     * bind_provider: request kind AUTH_BINDING; input record_generation 0;
     * service validates authority/provider, assigns generation/issued/hash and
     * persists; identical active content is idempotent, different content
     * creates generation+1. provider_ops/m4_ops must be NULL for explicit
     * kernel default and non-NULL for user plugin. get: absent ->
     * E_NOT_READY/binding.absent; corrupt -> E_TYPE_MISMATCH/binding.corrupt.
     * unbind: CAS + revocation; user cannot unbind kernel scope. list: filter
     * NULL = all; else exact key; out_count total; cap short -> E_ARENA_FULL. */
    lv_err (*bind_provider)(void *ctx, const lv_binding_record *request,
                            const lv_auth_ops *provider_ops,
                            const lv_auth_m4_ops *m4_ops,
                            lv_binding_record *out, lv_diag *diag);
    lv_err (*get_provider_binding)(void *ctx, const lv_binding_key *key,
                                   lv_binding_record *out, lv_diag *diag);
    lv_err (*unbind_provider)(void *ctx, const lv_binding_key *key,
                              uint64_t expected_generation,
                              const lv_binding_revoke_spec *spec,
                              lv_diag *diag);
    lv_err (*list_provider_bindings)(void *ctx,
                                     const lv_binding_key *filter,
                                     lv_binding_record *out, size_t cap,
                                     size_t *out_count, lv_diag *diag);

    /* M3 lifecycle notification (see kernel/binding.h). Idempotent. */
    lv_err (*notify_lifecycle)(void *ctx,
                               const lv_binding_lifecycle_event *event,
                               lv_diag *diag);

    lv_err (*stats)(void *ctx, lv_auth_model_stats *out, lv_diag *diag);
} lv_kernel_auth_model_ops;

/* M4 AUTH gate-hook behaviour (implemented by kplug.kernel_auth; this header
 * only fixes the contract):
 *   - For each request, resolve the actor's AuthBinding (CELL > COMPONENT >
 *     DOMAIN > KERNEL_COMPONENT). ABSENT/corrupt -> UNDECIDABLE/AUTH_MISSING
 *     (fail closed; no fallback).
 *   - User plugin binding: call its v1 decide() for ordinary queries; for
 *     cross-object/mode-grant queries require lvmps_auth_m4_v1 with the
 *     matching cap, else fail closed. Provider non-OK/undecidable/over-budget/
 *     exception -> fail closed (AUTH_UNAVAILABLE/AUTH_DENIED per result),
 *     record a fault fact; never fall back to kernel default.
 *   - Kernel default binding: call model decide() above. Verify B/provider
 *     binding/plan/policy versions; stale -> E_CONSTRAINT_CHANGED. The hook
 *     runs outside the commit lock; the gate revalidates the version tuple at
 *     commit. A slow provider never runs in a strict-hot deployment.
 *   - The hook never evaluates allow sets itself (kplug.constraint owns the
 *     compiled allow view for restricted domains), never bypasses type/
 *     ownership/disposal, and never deletes fault facts.
 *   - Mode grant validity is enforced by the mode service hook; the AUTH hook
 *     neither grants nor widens modes.
 */

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_AUTH_H */


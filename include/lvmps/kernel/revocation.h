/* lv-MPS v1.11 public contract: selective revocation, responsibility-scope
 * withdrawal, four-column report and revocation recovery (M5).
 *
 * Layer: kernel (M5 service; optional extension symbol
 * LVMPS_REVOCATION_OPS_SYMBOL exported by kplug.effects together with the M6a
 * effect service, or by a host revocation component configured with the effect
 * service). Maturity: M5 new contract (M5.1, pending lead freeze). M1-M4/M6b
 * headers and semantics are unchanged.
 *
 * Authority split (lead ruling 2026-12-19; D13 8.4-8.6/9.1-9.2/20.4-20.5;
 * MPS-09/10/38):
 *   - M6a kernel/effect.h is the single authority for effect domains,
 *     contribution records, disposal templates/records, inverse/compensation
 *     execution, shadow validation and independence evidence. This header
 *     INCLUDES kernel/effect.h and MUST NOT redefine those types. It also
 *     references the user compensation adapter ABI in
 *     plugin/dependencies.h (cross-domain / out-of-bound coordination).
 *   - M5 (this header) owns revocation orchestration: revocation unit and
 *     scope, unique execution right, freeze/drain barrier, classification and
 *     ordering, independence decision policy (default DENY or ISOLATE when
 *     independence is not proven), shared-write refusal/isolation/sequential
 *     rebuild choice, cross-domain compensation-only coordination, the
 *     four-column report (undone/skipped/refused/residual), pending external
 *     responsibility, final verdict and export/resume recovery.
 *   - M6b owns persistence of the exported revocation state, pending ledger
 *     merge and external backfill transport; this service never claims
 *     durability it did not obtain and never reports unknown as complete.
 *
 * Revocation unit (D13 8.4/20.5): the unit is the terminated responsibility
 * scope, not "the easy items". Scope kinds:
 *   TASK / SUBDOMAIN / INSTANCE: all contributions of the terminated task,
 *     subdomain or instance/domain, including child domains that are still
 *     responsible to it. The scope is collected through the configured collect
 *     callback AFTER freeze/drain; collect must report the complete set
 *     (complete=1). An incomplete scope is refused before any inverse runs;
 *     cherry-picking a subset while claiming a responsibility scope is not
 *     expressible by omission: the collect callback is the authority for the
 *     complete set and the service freezes that set (frozen_digest).
 *   INIT_CANCEL: a cancelled initialization execution generation; its
 *     unpublished REGISTERED contributions belong to the unit too. They are
 *     accounted as SKIPPED with the "unpublished/no effect" basis when the
 *     effect record confirms REGISTERED/CANCELLED, or disposed if applied.
 *   CONTRIBUTIONS: an explicit selective set. This is the ONLY scope that
 *     uses the independent-undo optimization; it requires independence
 *     evidence for every pair (selected, non-selected unsettled contribution)
 *     and defaults to refusing the selection when independence is not proven.
 *
 * Unique execution right and phases:
 *   - A revocation request is identified by its governed operation id (op).
 *     begin() acquires the unique execution right per op: a repeated begin
 *     with the same op and identical request returns the existing revocation
 *     (idempotent; the later caller only waits/reads), while the same op with
 *     different content is a conflict (revocation.duplicate). A second
 *     revocation targeting the same contribution cannot execute the inverse
 *     concurrently: effect dispose is serialized by the effect service
 *     (DISPOSING state and stable ids); the loser observes ALREADY_DONE,
 *     REFUSED or pending and must wait/read, never blindly repeat.
 *   - Phases (single transition owner; run() is idempotent and advances as far
 *     as possible):
 *       REQUESTED -> FREEZING -> FROZEN -> DISPOSING -> COMPLETED
 *                                            \-> PENDING -> (run) -> ...
 *                                            \-> FAILED
 *       REQUESTED/FREEZING/FROZEN -> REFUSED    (policy/authority/scope refusal)
 *       REQUESTED/FREEZING/FROZEN -> ISOLATED   (policy isolation performed)
 *     Terminal: COMPLETED, FAILED, REFUSED, ISOLATED. PENDING is re-enterable.
 *   - begin(): validates the request, calls the REQUIRED authorize hook (the
 *     current effective authorization plugin decides whether the actor may
 *     revoke this scope; non-LEGAL/non-OK fails closed and creates no record).
 *     It then creates the record in REQUESTED. begin never executes effects.
 *   - run(): advances the state machine. First freeze: call freeze (close new
 *     admission for the scope; idempotent) unless ALREADY_FROZEN was attested,
 *     then probe in-flight/delayed/background counts. Non-zero counts (or
 *     freeze still converging) return LV_OK with phase FREEZING and the
 *     observed counts; time or "no writes for a while" is never proof of
 *     drain. Only when all counts are zero does the set freeze: the scope is
 *     collected and frozen with a canonical digest (FROZEN). Collection must
 *     be complete for responsibility scopes (else REFUSED). No inverse or
 *     compensation runs before FROZEN.
 *   - DISPOSING: classification, policy evaluation and ordered execution (see
 *     below). Each step is preceded by an effect-service record (DISPOSING)
 *     or a compensation attempt record; progress is kept in memory and can be
 *     exported at any time. A crash mid-step leaves an exported/durable state
 *     from which resume() re-queries the step before any retry; an inverse is
 *     never blindly replayed.
 *   - PENDING: some required work is unknown/deferred/external; responsibility
 *     is retained and complete=0. run() may re-query (bounded retry_limit and
 *     only with query/idempotency evidence) and continue; it never re-applies
 *     or blindly retries an inverse. Pending is never reported as completion.
 *
 * Independence policy (selective CONTRIBUTIONS scope only; D13 8.5/20.5):
 *   - collect_independence supplies lv_independence_evidence records for every
 *     pair (selected A, non-selected unsettled B); it reports remaining_count,
 *     required_pairs and covered_pairs. M5 requires covered_pairs ==
 *     required_pairs, evidence status PROVEN, all mandatory flags/fields true,
 *     tests_run covering LV_INDEPENDENCE_TEST_REQUIRED plus OBSERVABLE_EQUIV
 *     and LOCAL_RESULTS, no alias, no shared write without exclusive recovery
 *     right, and non-empty evidence. Missing evidence, NOT_PROVEN, CONFLICT,
 *     uncovered pairs, malformed/contradictory evidence or over-capacity
 *     evidence all mean "not proven". M5 does not trust a PROVEN label alone.
 *   - Not proven -> independence_mode:
 *       DENY (default): refuse the selective request before any inverse runs;
 *         phase REFUSED; every selected item REFUSED with basis
 *         independence_unproven/conflict; complete=0. No partial "independent
 *         subset" is silently executed when the requested selection is not
 *         proven.
 *       ISOLATE: call isolate (combination isolation) for the affected
 *         selection; on success phase ISOLATED, verdict ISOLATED, complete=0,
 *         no separate undo claimed; isolate unavailable/failed -> FAILED.
 *   - Responsibility scopes (TASK/INSTANCE/SUBDOMAIN/INIT_CANCEL) do not need
 *     pairwise independence for the unit (the whole responsibility set is
 *     revoked); they still enforce shared-write/alias policy and ordering.
 *
 * Shared-write policy (all scopes; D13 8.4/20.5; effect.h):
 *   - If an in-bound item is SHARED_WRITE or ALIASED without
 *     EXCLUSIVE_RECOVERY_RIGHT, it must not be restored from a pre-image.
 *     shared_write_mode:
 *       REFUSE (default): the item is REFUSED before dispose with basis
 *         shared_write (zero execution); independent items may continue; the
 *         overall verdict is FAILED (refused responsibility), never COMPLETE.
 *       ISOLATE / SEQUENTIAL_REBUILD: M5 does not execute a separate inverse;
 *         it calls isolate(mode) for the affected combination (the item plus
 *         related contributions in the frozen set, as determined by the
 *         isolate hook/effect relations). Success -> phase ISOLATED, verdict
 *         ISOLATED, complete=0; failure/unavailable -> FAILED.
 *     Shared write WITH exclusive recovery right may be undone in-bound (the
 *     effect service still enforces its own rule and may refuse); any refusal
 *     is reported and fails the request.
 *   - Alias: aliases are never independent by name. If the alias flag or
 *     evidence alias_detected is set, selective independence is not proven;
 *     shared-write policy applies to the item.
 *
 * Cross-domain and out-of-bound (compensation only; D13 8.4/20.5):
 *   - A contribution is cross-domain when its resource owner or the
 *     template's target domain differs from the owning execution domain/task/
 *     instance (template fetched through the effect service), or when the
 *     item is external/out-of-bound. Cross-domain/external effects are NEVER
 *     handled by an in-bound inverse, even if a record claims one; they may
 *     only be compensated/coordinated with the resource owner through the
 *     configured compensate/query_compensation hooks backed by the
 *     plugin/dependencies.h compensation adapter. The lv_compensation_request
 *     is built from the effect record: contribution_ref = contribution_id,
 *     effect_domain_ref = effect_domain_id, owner = record.domain, op,
 *     actor/requester, auth_version, domain_owner = resource_owner, target =
 *     target_ref bytes (codec LVMPS_REVOCATION_COMP_TARGET_REF_CODEC),
 *     external_ref = empty unless supplied by the host, expected_version,
 *     idempotency_key = dedup_key bytes when present, evidence = record
 *     evidence, deadline. The adapter contract (unknown/pending never
 *     completion, query before retry, idempotency, bounded retries, no
 *     authority widening, no in-bound inverse claim) applies.
 *   - Out-of-bound same-domain contributions are disposed as forward
 *     compensation through effects->dispose (M6a). If the effect service
 *     reports EXTERNAL_FORWARD / entry unavailable and a compensation adapter
 *     is configured, M5 routes it through the compensation hooks; otherwise
 *     the item stays pending or refused. A compensated item is reported as
 *     COMPENSATED (separate from undone); it is never counted as undone.
 *   - Out-of-bound compensation progress and unknown evidence are listed
 *     separately (list_compensations) in addition to the report item; unknown
 *     external effects stay PENDING and complete=0.
 *
 * Ordering and dependency pause (D13 8.4/20.5):
 *   - Contribution deps of kind PREDECESSOR or DEPENDS_ON define ordering:
 *     the dependent contribution is undone BEFORE the contribution it depends
 *     on. M5 topologically orders the frozen set in reverse dependency order
 *     (dependents first). A cycle in the dependency graph cannot be ordered
 *     safely: it is handled like unproven independence (independence_mode
 *     DENY -> REFUSED with basis dependency_cycle and the concrete cycle ids;
 *     ISOLATE -> ISOLATED).
 *   - Before undoing Y, every selected contribution X that depends on Y must
 *     already be resolved: if X is PENDING/unknown, Y stays PENDING
 *     (dependency_pending; no unsafe undo); if X is RESIDUAL or REFUSED, Y is
 *     REFUSED with basis dependency_not_restored (required responsibility
 *     left unmet -> failure). Independent items continue cleaning up; only
 *     items that depend on an unrestored object pause. A dependency outside
 *     the selected set is allowed for selective undo of X (the dependency
 *     remains), but a non-selected contribution that depends on a selected
 *     one is caught by the independence requirement (deny/isolate).
 *   - After an inverse/compensation runs, M5 verifies the resulting
 *     contribution state and evidence; a claimed success without evidence is
 *     treated as unverified (skipped -> REFUSED/skip_unverified; undone ->
 *     residual/pending), never reported as done.
 *
 * Mapping effect dispose outcomes to report categories:
 *   UNDONE (verified) -> UNDONE; COMPENSATED (verified) -> COMPENSATED;
 *   ALREADY_DONE -> SKIPPED (basis already_done, evidence required);
 *   SKIPPED -> SKIPPED only with evidence and a valid basis (already
 *     settled/unpublished/takeover), else REFUSED (skip_unverified);
 *   REFUSED -> REFUSED (basis shared_write / dependency_not_restored /
 *     refused_effect / etc.); PARTIAL -> RESIDUAL; FAILED -> RESIDUAL when
 *     residual is flagged, REFUSED when known no-change failure, otherwise
 *     PENDING; UNKNOWN / DEFERRED / PENDING_RETAINED -> PENDING (not
 *     complete, retry only after query/evidence or declared idempotency);
 *   EXTERNAL_FORWARD -> PENDING or compensated path; never UNDONE.
 *   Before dispose, an item already in state UNDONE/COMPENSATED/CANCELLED is
 *   SKIPPED with basis already_settled (or takeover when handover_ref != 0);
 *   a REGISTERED (never applied) contribution of a cancelled initialization is
 *   SKIPPED with basis unpublished (the effect record state is the evidence);
 *   UNKNOWN/PENDING is not disposed and stays PENDING; it is never re-applied.
 *   An in-bound UNKNOWN/PENDING item can only change state through the effect
 *   service's own explicit evidence path (resolve/backfill); each run()
 *   re-reads the record and proceeds only when it becomes APPLIED, or reports
 *   it settled when it becomes UNDONE/COMPENSATED/CANCELLED. M5 may call
 *   effects->resolve only with non-empty source and evidence obtained from an
 *   external query (never guesses); COMMITTED makes an unknown contribution
 *   disposable, ROLLED_BACK records "happened and compensated" and is reported
 *   COMPENSATED/SKIPPED with evidence, never CANCELLED or undone.
 *   Pending query/retry is bounded by the effective retry limit
 *   (min(policy.retry_limit, cfg.max_retries)); when the limit is reached an
 *   unknown item stays PENDING with responsibility retained, never residual
 *   and never complete.
 *
 * Report and verdict (D13 8.5; "four columns, not a sum"):
 *   - The report lists per-item category and evidence; counts are kept for
 *     undone / skipped / refused / residual (four columns). COMPENSATED and
 *     PENDING are reported separately and are never added into "undone".
 *     A total is not success: the verdict is computed from the obligations.
 *   - COMPLETE requires: scope complete; every item UNDONE, SKIPPED with a
 *     valid basis and evidence, or COMPENSATED with verified evidence; no
 *     residual; no refused item; no pending/unknown; no unverified skip; no
 *     scope mismatch. complete=1 only then.
 *   - FAILED: known residual, any refused item after execution began
 *     (including shared-write refusal, dependency not restored, effect
 *     refusal, failed/unavailable isolation, failed/unavailable compensation),
 *     or any unverified skip. A known residual or a refused responsibility is
 *     a failure even if other items were undone.
 *   - REFUSED: the request is refused before any inverse/compensation runs:
 *     independence unproven under DENY, dependency cycle under DENY, scope
 *     incomplete or mismatched, or collection failure. No item is UNDONE and
 *     complete=0.
 *   - A shared-write item refused under REFUSE is an item-level refusal after
 *     classification, so the verdict is FAILED (independent items may still
 *     have been undone); it is never COMPLETE.
 *   - ISOLATED: isolation (independence ISOLATE, shared-write ISOLATE/
 *     SEQUENTIAL_REBUILD) was performed; no separate undo is claimed.
 *   - PENDING: no known failure/residual/refusal, but at least one item is
 *     pending/unknown/external; complete=0; responsibility retained.
 *   - Unknown is never completion; a skipped item without sufficient evidence
 *     is refused, not silently accepted.
 *
 * Recovery (M6b integration): export_state() emits a canonical, versioned,
 * hash-protected progress snapshot (magic LVMPS-RV, format/codec 1, FNV-1a 64
 * content hash; no pointers; exact layout owned by the M5 implementation and
 * documented in its report). resume() validates the snapshot (format, hash,
 * identity, frozen set, progress consistency); corruption/identity mismatch
 * fails closed with E_NOT_READY / revocation.recovery_missing and changes
 * nothing. Resume never re-executes verified UNDONE/COMPENSATED/SKIPPED/
 * REFUSED/RESIDUAL items; PENDING/UNKNOWN/DEFERRED items are re-queried
 * through the effect service and compensation query before any retry; retries
 * stay bounded; a previously undone contribution that reappears APPLIED is a
 * conflict (residual/FAILED), never silently redone. Resume on an already
 * active revocation id returns the current report without a second execution;
 * conflicting snapshot content is revocation.recovery_conflict. The unique
 * execution right and freeze remain in force across resume.
 *
 * ABI: LVMPS_REVOCATION_API_VERSION=1; struct_size must equal the current
 * size; reserved fields must be 0; configure() must succeed first. Error
 * mapping (closed lv_err/lv_reason set; stable detail tokens):
 *   bad args/struct_size/flags/enums/zero ids/empty strings/invalid policy
 *       -> E_INTERNAL / INTERNAL (revocation.args)
 *   configure twice / not configured / missing effect service or required
 *   callback                                          -> E_NOT_READY / NOT_READY
 *                                                        (revocation.config)
 *   authorization hook PROBLEM                        -> E_OUT_OF_SCOPE /
 *                                                        OUT_OF_SCOPE
 *                                                        (revocation.unauthorized)
 *   authorization hook UNDECIDABLE                    -> E_UNJUDGED /
 *                                                        UNDECIDABLE
 *                                                        (revocation.unauthorized)
 *   authorization hook unavailable/non-OK             -> propagated status or
 *                                                        E_NOT_READY
 *                                                        (revocation.authorize_unavailable)
 *   duplicate op with different content               -> E_TYPE_MISMATCH /
 *                                                        TYPE_MISMATCH
 *                                                        (revocation.duplicate)
 *   unknown revocation id                             -> E_STALE_HANDLE /
 *                                                        HANDLE_STALE
 *                                                        (revocation.unknown)
 *   run on terminal phase                             -> LV_OK (report returned;
 *                                                        no re-execution)
 *   freeze/probe/collect/isolate/compensation hook
 *   failure                                           -> propagated status or
 *                                                        E_NOT_READY
 *                                                        (revocation.freeze /
 *                                                         revocation.probe /
 *                                                         revocation.scope /
 *                                                         revocation.isolate /
 *                                                         revocation.compensation)
 *   scope exceeds capacity or incomplete              -> run returns LV_OK
 *                                                        with REFUSED and
 *                                                        scope_incomplete=1
 *                                                        (basis scope_incomplete;
 *                                                         no execution)
 *   independence evidence unavailable/over-capacity   -> treated as not proven
 *                                                        (policy DENY/ISOLATE)
 *   export_state buffer too small                     -> E_ARENA_FULL / CAPACITY
 *                                                        with out->len=required
 *                                                        (revocation.list)
 *   resume corrupt/mismatched snapshot                -> E_NOT_READY / NOT_READY
 *                                                        (revocation.recovery_missing)
 *   resume conflicting active state                   -> E_TYPE_MISMATCH /
 *                                                        VERSION_MISMATCH
 *                                                        (revocation.recovery_conflict)
 *   capacity exhausted (revocations)                  -> E_POOL_FULL / CAPACITY
 *                                                        (revocation.capacity)
 *   list buffer too small                             -> E_ARENA_FULL / CAPACITY
 *                                                        with total count
 *                                                        (revocation.list)
 *   run reaching COMPLETED/FAILED/REFUSED/ISOLATED/
 *   PENDING/FREEZING                                  -> LV_OK; inspect report
 *                                                        phase/verdict/diag
 *   state/basis detail tokens                         -> defined below
 */
#ifndef LVMPS_KERNEL_REVOCATION_H
#define LVMPS_KERNEL_REVOCATION_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/plugin/dependencies.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_REVOCATION_API_VERSION 1u
#define LVMPS_REVOCATION_OPS_SYMBOL "lvmps_revocation_ops_v1"

#define LVMPS_REVOCATION_MAX_ITEMS 1024u
#define LVMPS_REVOCATION_MAX_CYCLE 16u
#define LVMPS_REVOCATION_MAX_REVOCATIONS 32u
#define LVMPS_REVOCATION_MAX_RETRIES 8u
#define LVMPS_REVOCATION_MAX_INDEPENDENCE_PAIRS 256u

#define LVMPS_REVOCATION_STATE_MAGIC "LVMPS-RV"
#define LVMPS_REVOCATION_STATE_FORMAT_V1 1u
#define LVMPS_REVOCATION_STATE_CODEC_V1 1u

/* Target/external descriptor codecs for the lv_compensation_request built by
 * M5 from an effect contribution record. target is target_ref bytes (UTF-8/
 * ASCII string), idempotency_key is dedup_key bytes when present. */
#define LVMPS_REVOCATION_COMP_TARGET_REF_CODEC 1u
#define LVMPS_REVOCATION_COMP_IDEMPOTENCY_CODEC 1u

/* Error detail tokens. */
#define LVMPS_REVOCATION_DETAIL_ARGS "revocation.args"
#define LVMPS_REVOCATION_DETAIL_CONFIG "revocation.config"
#define LVMPS_REVOCATION_DETAIL_CAPACITY "revocation.capacity"
#define LVMPS_REVOCATION_DETAIL_LIST "revocation.list"
#define LVMPS_REVOCATION_DETAIL_UNKNOWN "revocation.unknown"
#define LVMPS_REVOCATION_DETAIL_DUPLICATE "revocation.duplicate"
#define LVMPS_REVOCATION_DETAIL_UNAUTHORIZED "revocation.unauthorized"
#define LVMPS_REVOCATION_DETAIL_AUTHORIZE_UNAVAILABLE "revocation.authorize_unavailable"
#define LVMPS_REVOCATION_DETAIL_FREEZE "revocation.freeze"
#define LVMPS_REVOCATION_DETAIL_PROBE "revocation.probe"
#define LVMPS_REVOCATION_DETAIL_SCOPE "revocation.scope"
#define LVMPS_REVOCATION_DETAIL_ISOLATE "revocation.isolate"
#define LVMPS_REVOCATION_DETAIL_COMPENSATION "revocation.compensation"
#define LVMPS_REVOCATION_DETAIL_RECOVERY_MISSING "revocation.recovery_missing"
#define LVMPS_REVOCATION_DETAIL_RECOVERY_CONFLICT "revocation.recovery_conflict"

/* Report item basis tokens (static strings, always set for non-UNDONE items;
 * UNDONE items may use basis_undone). They explain the column choice and are
 * part of the observable contract. */
#define LVMPS_REVOCATION_BASIS_UNDONE "revocation.basis_undone"
#define LVMPS_REVOCATION_BASIS_COMPENSATED "revocation.basis_compensated"
#define LVMPS_REVOCATION_BASIS_ALREADY_SETTLED "revocation.basis_already_settled"
#define LVMPS_REVOCATION_BASIS_ALREADY_DONE "revocation.basis_already_done"
#define LVMPS_REVOCATION_BASIS_UNPUBLISHED "revocation.basis_unpublished"
#define LVMPS_REVOCATION_BASIS_TAKEOVER "revocation.basis_takeover"
#define LVMPS_REVOCATION_BASIS_SKIPPED_POLICY "revocation.basis_skipped_policy"
#define LVMPS_REVOCATION_BASIS_INDEPENDENCE_UNPROVEN "revocation.basis_independence_unproven"
#define LVMPS_REVOCATION_BASIS_INDEPENDENCE_CONFLICT "revocation.basis_independence_conflict"
#define LVMPS_REVOCATION_BASIS_SHARED_WRITE "revocation.basis_shared_write"
#define LVMPS_REVOCATION_BASIS_DEPENDENCY_CYCLE "revocation.basis_dependency_cycle"
#define LVMPS_REVOCATION_BASIS_DEPENDENCY_NOT_RESTORED "revocation.basis_dependency_not_restored"
#define LVMPS_REVOCATION_BASIS_DEPENDENCY_PENDING "revocation.basis_dependency_pending"
#define LVMPS_REVOCATION_BASIS_SCOPE_INCOMPLETE "revocation.basis_scope_incomplete"
#define LVMPS_REVOCATION_BASIS_SCOPE_MISMATCH "revocation.basis_scope_mismatch"
#define LVMPS_REVOCATION_BASIS_ISOLATED "revocation.basis_isolated"
#define LVMPS_REVOCATION_BASIS_ISOLATE_UNAVAILABLE "revocation.basis_isolate_unavailable"
#define LVMPS_REVOCATION_BASIS_REFUSED_EFFECT "revocation.basis_refused_effect"
#define LVMPS_REVOCATION_BASIS_SKIP_UNVERIFIED "revocation.basis_skip_unverified"
#define LVMPS_REVOCATION_BASIS_RESIDUAL "revocation.basis_residual"
#define LVMPS_REVOCATION_BASIS_PENDING "revocation.basis_pending"
#define LVMPS_REVOCATION_BASIS_COMPENSATION_PENDING "revocation.basis_compensation_pending"
#define LVMPS_REVOCATION_BASIS_COMPENSATION_REFUSED "revocation.basis_compensation_refused"
#define LVMPS_REVOCATION_BASIS_COMPENSATION_UNAVAILABLE "revocation.basis_compensation_unavailable"

/* ------------------------------------------------------------------ enums */

typedef enum lv_revocation_scope_kind {
    LV_REVOCATION_SCOPE_NONE = 0,
    LV_REVOCATION_SCOPE_CONTRIBUTIONS = 1, /* explicit selective set */
    LV_REVOCATION_SCOPE_TASK = 2,          /* terminated task responsibility */
    LV_REVOCATION_SCOPE_SUBDOMAIN = 3,     /* terminated subdomain responsibility */
    LV_REVOCATION_SCOPE_INSTANCE = 4,      /* whole instance/domain responsibility */
    LV_REVOCATION_SCOPE_INIT_CANCEL = 5    /* cancelled init execution generation */
} lv_revocation_scope_kind;

typedef enum lv_revocation_phase {
    LV_REVOCATION_PHASE_NONE = 0,
    LV_REVOCATION_PHASE_REQUESTED = 1,
    LV_REVOCATION_PHASE_FREEZING = 2,  /* admission closing; drain pending */
    LV_REVOCATION_PHASE_FROZEN = 3,    /* drained; frozen set collected */
    LV_REVOCATION_PHASE_DISPOSING = 4, /* inverse/compensation execution */
    LV_REVOCATION_PHASE_PENDING = 5,   /* unknown/deferred/external; retained */
    LV_REVOCATION_PHASE_COMPLETED = 6,
    LV_REVOCATION_PHASE_FAILED = 7,
    LV_REVOCATION_PHASE_REFUSED = 8,
    LV_REVOCATION_PHASE_ISOLATED = 9
} lv_revocation_phase;

typedef enum lv_revocation_verdict {
    LV_REVOCATION_VERDICT_NONE = 0,     /* not evaluated yet / in progress */
    LV_REVOCATION_VERDICT_COMPLETE = 1,
    LV_REVOCATION_VERDICT_PENDING = 2,
    LV_REVOCATION_VERDICT_FAILED = 3,
    LV_REVOCATION_VERDICT_REFUSED = 4,
    LV_REVOCATION_VERDICT_ISOLATED = 5
} lv_revocation_verdict;

typedef enum lv_revocation_category {
    LV_REVOCATION_CAT_NONE = 0,
    LV_REVOCATION_CAT_UNDONE = 1,
    LV_REVOCATION_CAT_SKIPPED = 2,
    LV_REVOCATION_CAT_REFUSED = 3,
    LV_REVOCATION_CAT_RESIDUAL = 4,
    LV_REVOCATION_CAT_COMPENSATED = 5, /* out-of-bound; separate, not undone */
    LV_REVOCATION_CAT_PENDING = 6      /* pending/unknown; not complete */
} lv_revocation_category;

typedef enum lv_revocation_independence_mode {
    LV_REVOCATION_INDEPENDENCE_DEFAULT = 0, /* = DENY */
    LV_REVOCATION_INDEPENDENCE_DENY = 1,    /* refuse selective undo; no guessing */
    LV_REVOCATION_INDEPENDENCE_ISOLATE = 2  /* isolate affected combination */
} lv_revocation_independence_mode;

typedef enum lv_revocation_shared_write_mode {
    LV_REVOCATION_SHARED_WRITE_DEFAULT = 0, /* = REFUSE */
    LV_REVOCATION_SHARED_WRITE_REFUSE = 1,  /* refuse item; no pre-image restore */
    LV_REVOCATION_SHARED_WRITE_ISOLATE = 2, /* isolate affected combination */
    LV_REVOCATION_SHARED_WRITE_SEQUENTIAL_REBUILD = 3 /* isolate + rebuild in order */
} lv_revocation_shared_write_mode;

/* Isolation mode passed to the isolate hook. */
enum {
    LV_REVOCATION_ISOLATE_NONE = 0,
    LV_REVOCATION_ISOLATE_COMBINATION = 1,
    LV_REVOCATION_ISOLATE_SEQUENTIAL_REBUILD = 2
};

/* Request flags. */
enum {
    LV_REVOCATION_FLAG_NONE = 0,
    /* Caller attests admission is already closed for the scope; run still
     * probes drain and never skips the barrier. */
    LV_REVOCATION_FLAG_ALREADY_FROZEN = 1u << 0,
    LV_REVOCATION_FLAG_RESERVED_MASK = ~1u
};

/* Report item flags (classification facts). */
enum {
    LV_REVOCATION_ITEM_FLAG_NONE = 0,
    LV_REVOCATION_ITEM_FLAG_IN_BOUND = 1u << 0,
    LV_REVOCATION_ITEM_FLAG_OUT_OF_BOUND = 1u << 1,
    LV_REVOCATION_ITEM_FLAG_EXTERNAL = 1u << 2,
    LV_REVOCATION_ITEM_FLAG_CROSS_DOMAIN = 1u << 3,
    LV_REVOCATION_ITEM_FLAG_COMPENSATION_ROUTE = 1u << 4, /* uses adapter, not inverse */
    LV_REVOCATION_ITEM_FLAG_SHARED_WRITE = 1u << 5,
    LV_REVOCATION_ITEM_FLAG_EXCLUSIVE_RECOVERY = 1u << 6,
    LV_REVOCATION_ITEM_FLAG_ALIASED = 1u << 7,
    LV_REVOCATION_ITEM_FLAG_TRANSFERRED = 1u << 8,
    LV_REVOCATION_ITEM_FLAG_UNPUBLISHED = 1u << 9,
    LV_REVOCATION_ITEM_FLAG_RESERVED_MASK = ~0x3FFu
};

/* ---------------------------------------------------------------- records */

/* Drain/barrier counts observed by the probe hook. DRAINED requires all three
 * (in_flight, delayed_writes, background) to be zero; a timeout or "quiet for
 * a while" is never proof. */
typedef struct lv_revocation_counts {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t in_flight;
    uint64_t delayed_writes;
    uint64_t background;
    lv_evidence evidence;
    uint32_t reserved;
    uint32_t reserved2;
} lv_revocation_counts;

/* Revocation policy. Zero modes mean DEFAULT (DENY/REFUSE). There is no
 * option for cross-domain in-bound inverse and no option to skip without
 * evidence; retry_limit is bounded by the configured max_retries and applies
 * to query/retry of pending/unknown steps. */
typedef struct lv_revocation_policy {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t independence_mode; /* lv_revocation_independence_mode */
    uint32_t shared_write_mode; /* lv_revocation_shared_write_mode */
    uint32_t retry_limit;
    uint32_t reserved;
    uint32_t reserved2;
    uint32_t reserved3;
} lv_revocation_policy;

/* Begin request. scope/subject/op/auth_version/requester are required as
 * described in the header comment. For CONTRIBUTIONS, contributions[] is the
 * explicit selected set (non-zero unique ids; no duplicates) and subject may
 * be zero; for responsibility scopes, contributions must be NULL/0 and the set
 * comes from collect(). execution_generation is required for INIT_CANCEL and
 * otherwise optional (0 = any). policy NULL selects the configured default.
 * The operation must already be admitted by the gate; the authorize hook
 * consults the current effective authorization plugin (auth_version non-zero
 * is recorded and supplied to dispose/compensation). */
typedef struct lv_revocation_request {
    uint32_t struct_size;
    uint32_t flags; /* LV_REVOCATION_FLAG_* */
    uint64_t revocation_id; /* out */
    uint32_t scope;         /* lv_revocation_scope_kind */
    uint32_t reserved;
    lv_cell_id subject;
    lv_cell_id actor;
    lv_cell_id parent;
    uint64_t execution_generation;
    lv_op_id op;
    uint64_t auth_version;
    const char *requester;      /* requester/responsible identity; non-empty */
    uint64_t requester_id_hash; /* non-zero */
    const uint64_t *contributions;
    uint32_t contribution_count;
    uint32_t reserved2;
    const lv_revocation_policy *policy; /* NULL = configured default */
    lv_mono_time now;
    lv_mono_time deadline; /* optional; zero = none */
    lv_evidence authority_evidence;
    lv_evidence evidence;
    uint32_t reserved3;
    uint32_t reserved4;
} lv_revocation_request;

/* Per-item report row. category is the final/current column; state is the
 * effect contribution state after the step; basis is a static detail token
 * explaining the category; evidence carries the step/refusal/takeover/
 * compensation evidence (must be non-empty for UNDONE, COMPENSATED and every
 * SKIPPED item). attempts counts dispose/compensation attempts. For
 * out-of-bound/cross-domain items, category is COMPENSATED/PENDING/REFUSED/
 * RESIDUAL and basis identifies the compensation route. */
typedef struct lv_revocation_item {
    uint32_t struct_size;
    uint32_t flags; /* LV_REVOCATION_ITEM_FLAG_* */
    uint32_t category; /* lv_revocation_category */
    uint32_t state;    /* lv_contribution_state after the step */
    uint64_t contribution_id;
    uint64_t effect_domain_id;
    uint64_t execution_generation;
    lv_op_id op;
    lv_cell_id domain;
    lv_cell_id resource_owner;
    uint64_t handover_ref;
    uint64_t record_generation;
    uint64_t observed_version;
    uint32_t attempts;
    uint32_t reserved0;
    lv_err status;
    lv_reason reason;
    const char *basis; /* static detail token; non-NULL */
    lv_evidence evidence;
} lv_revocation_item;

/* Report/verdict summary. Counts are totals over the frozen item set:
 * undone/skipped/refused/residual are the four columns; compensated and
 * pending are separate and never added to undone. complete is 1 only for the
 * COMPLETE verdict. cycle_len/cycle_ids give the concrete dependency cycle
 * when the request was refused/isolated for a cycle. frozen_digest is FNV-1a64
 * over the canonical frozen set (ids, domains, execution generations, ops)
 * and ties the report and exported state to one frozen unit. */
typedef struct lv_revocation_report {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t revocation_id;
    uint32_t phase;   /* lv_revocation_phase */
    uint32_t verdict; /* lv_revocation_verdict */
    uint32_t complete;
    uint32_t scope;   /* lv_revocation_scope_kind */
    lv_cell_id subject;
    lv_cell_id actor;
    lv_op_id op;
    uint32_t items_total;
    uint32_t undone;
    uint32_t skipped;
    uint32_t refused;
    uint32_t residual;
    uint32_t compensated;
    uint32_t pending;
    uint32_t unverified_skipped;
    uint32_t scope_complete;   /* 1 = complete set / valid explicit set */
    uint32_t scope_incomplete; /* 1 = refusal due to incomplete scope */
    uint32_t independence_status; /* lv_effect_independence_status or 0 */
    uint32_t isolation_mode;      /* LV_REVOCATION_ISOLATE_* or 0 */
    uint32_t retry_attempts;
    uint32_t cycle_len;
    uint64_t cycle_ids[LVMPS_REVOCATION_MAX_CYCLE];
    uint64_t frozen_digest;
    lv_revocation_counts drain_counts; /* last barrier counts observed while FREEZING */
    lv_mono_time started_at;
    lv_mono_time frozen_at;
    lv_mono_time finished_at;
    lv_mono_time updated_at;
    lv_evidence evidence; /* freeze/isolation/authority evidence summary */
    lv_diag diag;
    uint32_t reserved;
    uint32_t reserved2;
} lv_revocation_report;

/* Out-of-bound/cross-domain compensation progress, recorded separately from
 * the four columns (out-of-bound progress and unknown evidence are listed
 * separately, per D13 8.5). state is the adapter
 * lv_compensation_state; outcome is the last lv_compensation_outcome (NONE if
 * not called). UNKNOWN/PENDING keep responsibility and never complete. */
typedef struct lv_revocation_comp_item {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t state;   /* lv_compensation_state */
    uint32_t outcome; /* lv_compensation_outcome */
    uint64_t contribution_id;
    uint64_t effect_domain_id;
    uint64_t execution_generation;
    uint64_t observed_version;
    uint32_t attempts;
    uint32_t reserved;
    lv_evidence evidence;
    uint32_t reserved2;
    uint32_t reserved3;
} lv_revocation_comp_item;

/* ------------------------------------------------------------- callbacks */

/* M5 requires the M6a effect service for contribution/record/template queries
 * and dispose/resolve. The remaining callbacks connect the revocation
 * orchestration to lifecycle/slots (freeze/probe), the current authorization
 * plugin (authorize), scope enumeration including child domains (collect),
 * effect-store independence evidence (collect_independence), isolation/rebuild
 * (isolate) and the plugin/dependencies.h compensation adapter route
 * (compensate/query_compensation). Hooks are called outside service locks and
 * must not re-enter the same revocation. */

typedef struct lv_revocation_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;
    lv_cell_core *cells; /* optional; fault/cell context */
    lv_gate *gate;       /* optional; fault context */
    lv_fault_log *faults;/* optional */
    const lv_effect_ops *effects; /* required M6a effect service */
    lv_effects *effects_handle;   /* required */
    /* Bounds: 0 selects the built-in default (16 revocations, 256 items, 256
     * pairs, 0 retries). max_revocations <= 32, max_items <= 1024,
     * max_independence_pairs <= 256; max_retries must be 0..8. Out-of-range
     * values are rejected at configure (revocation.args). The effective retry
     * limit for a request is min(policy.retry_limit, max_retries). */
    uint32_t max_revocations;
    uint32_t max_items;
    uint32_t max_retries;
    uint32_t max_independence_pairs;
    lv_revocation_policy default_policy; /* struct_size 0 = built-in defaults
                                          * (independence DENY, shared write
                                          * REFUSE, retry_limit 0) */

    /* REQUIRED. Current effective authorization plugin decision for this
     * revocation request. LEGAL proceeds; PROBLEM -> E_OUT_OF_SCOPE; UNDECIDABLE
     * -> E_UNJUDGED; non-OK -> refused/unavailable. Called once in begin. */
    lv_err (*authorize)(void *ctx, const lv_revocation_request *request,
                        lv_hook_decision *out);
    void *authorize_ctx;

    /* REQUIRED (configure rejects when absent, fail closed). For responsibility
     * scopes: close new admission for the scope (e.g. CellCore DRAINING /
     * lifecycle stop); idempotent. Called before probe on every attempt until
     * the set freezes. Not called for CONTRIBUTIONS scope. */
    lv_err (*freeze)(void *ctx, const lv_revocation_request *request,
                     lv_evidence *out, lv_diag *diag);
    void *freeze_ctx;

    /* REQUIRED (configure rejects when absent). For responsibility scopes:
     * observe in-flight/delayed/background counts; all zero is required to
     * freeze. Not called for CONTRIBUTIONS scope. */
    lv_err (*probe)(void *ctx, const lv_revocation_request *request,
                    lv_revocation_counts *out, lv_diag *diag);
    void *probe_ctx;

    /* REQUIRED (configure rejects when absent). For responsibility scopes:
     * fill the complete frozen set of contribution ids for the scope into
     * out_ids (up to cap; M5 passes max_items). out_complete=1 only when the set is complete (all
     * contributions, including child domains still responsible to the scope);
     * 0 means "cannot establish completeness" and causes REFUSED before any
     * inverse. out_evidence carries collection basis. E_ARENA_FULL (more than
     * cap) is treated as scope incomplete/refused, not as a partial set. */
    lv_err (*collect)(void *ctx, const lv_revocation_request *request,
                      uint64_t *out_ids, uint32_t cap, uint32_t *out_count,
                      uint32_t *out_complete, lv_evidence *out_evidence,
                      lv_diag *diag);
    void *collect_ctx;

    /* REQUIRED (configure rejects when absent). For CONTRIBUTIONS scope: fill
     * lv_independence_evidence records
     * for every pair (selected A, non-selected unsettled contribution B), up
     * to cap (max_independence_pairs); out_remaining = number of non-selected
     * unsettled contributions considered; out_required_pairs =
     * selected_count * remaining; out_covered_pairs = pairs for which evidence
     * is provided. If required > covered, or out_count > cap
     * (E_ARENA_FULL), independence is not proven. M5 validates every evidence
     * record's fields/tests/flags; the callback only exports evidence. */
    lv_err (*collect_independence)(void *ctx,
                                   const lv_revocation_request *request,
                                   const uint64_t *selected_ids,
                                   uint32_t selected_count,
                                   lv_independence_evidence *out, uint32_t cap,
                                   uint32_t *out_count,
                                   uint32_t *out_remaining,
                                   uint32_t *out_required_pairs,
                                   uint32_t *out_covered_pairs,
                                   lv_diag *diag);
    void *independence_ctx;

    /* Optional; required when policy may isolate (independence ISOLATE or
     * shared-write ISOLATE/SEQUENTIAL_REBUILD). Isolate/rebuild the affected
     * combination before returning success; out evidence must be non-empty. It
     * does not claim any inverse was undone. mode is LV_REVOCATION_ISOLATE_*;
     * contribution_ids is the frozen selected set for independence isolation,
     * or the shared-write item(s) for shared-write isolation (the hook isolates
     * the affected combination including related contributions). Absent or
     * failing isolation => FAILED, never a silent partial undo. */
    lv_err (*isolate)(void *ctx, const lv_revocation_request *request,
                      uint32_t mode, const uint64_t *contribution_ids,
                      uint32_t count, lv_evidence *out, lv_diag *diag);
    void *isolate_ctx;

    /* Cross-domain/external compensation route (plugin/dependencies.h
     * adapter), required when such items exist. The callback builds/routes the
     * governed lv_compensation_request and returns the adapter result. */
    lv_err (*compensate)(void *ctx, const lv_compensation_request *request,
                         lv_compensation_result *out, lv_diag *diag);
    void *compensate_ctx;

    /* External query route for pending/unknown out-of-bound/cross-domain
     * items (query before any retry). Optional; absent means pending cannot be
     * resolved by query (items remain PENDING, never completed). */
    lv_err (*query_compensation)(void *ctx,
                                 const lv_compensation_request *request,
                                 lv_compensation_query_result *out,
                                 lv_diag *diag);
    void *query_compensation_ctx;

    uint32_t reserved;
    uint32_t reserved2;
} lv_revocation_config;

typedef struct lv_revocation_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t revocations;
    uint32_t active;
    uint32_t completed;
    uint32_t pending;
    uint32_t failed;
    uint32_t refused;
    uint32_t isolated;
    uint64_t items;
    uint64_t undone;
    uint64_t skipped;
    uint64_t refused_items;
    uint64_t residual;
    uint64_t compensated;
    uint64_t pending_items;
    uint64_t dispose_calls;
    uint64_t compensation_calls;
    uint64_t query_calls;
    uint64_t retries;
    uint64_t isolates;
    uint64_t independence_checks;
    uint64_t independence_unproven;
    uint64_t shared_write_refusals;
    uint64_t cycle_refusals;
    uint64_t scope_refusals;
    uint64_t resumes;
    uint64_t recovery_missing;
    uint64_t recovery_conflict;
    uint64_t capacity_rejects;
    uint64_t args_rejects;
} lv_revocation_stats;

/* Revocation ops (symbol lvmps_revocation_ops_v1; optional extension exported
 * by kplug.effects together with lv_effect_ops, or by a host component
 * configured with the effect service). configure() once. List ops:
 * *out_count always receives the total; short buffer fills cap entries and
 * returns E_ARENA_FULL / CAPACITY / detail revocation.list. run() returns
 * LV_OK whenever a defined phase is reached (including FREEZING, PENDING,
 * REFUSED, FAILED, ISOLATED, COMPLETED); non-OK only for argument/config/hook
 * failures. begin/run/get/resume fill a report; list_report_items and
 * list_compensations expose per-item rows. */
typedef struct lv_revocation_ops {
    uint32_t api_version; /* LVMPS_REVOCATION_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*configure)(void *ctx, const lv_revocation_config *cfg,
                        lv_diag *diag);
    lv_err (*begin)(void *ctx, const lv_revocation_request *request,
                    lv_revocation_report *out, lv_diag *diag);
    lv_err (*run)(void *ctx, uint64_t revocation_id, lv_mono_time now,
                  lv_revocation_report *out, lv_diag *diag);
    lv_err (*get)(void *ctx, uint64_t revocation_id,
                  lv_revocation_report *out, lv_diag *diag);
    lv_err (*list_report_items)(void *ctx, uint64_t revocation_id,
                                lv_revocation_item *out, uint32_t cap,
                                uint32_t *out_count, lv_diag *diag);
    lv_err (*list_compensations)(void *ctx, uint64_t revocation_id,
                                 lv_revocation_comp_item *out, uint32_t cap,
                                 uint32_t *out_count, lv_diag *diag);
    lv_err (*export_state)(void *ctx, uint64_t revocation_id,
                           lv_bytes_out *out, lv_diag *diag);
    lv_err (*resume)(void *ctx, const lv_bytes_in *state,
                     lv_revocation_report *out, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_revocation_stats *out, lv_diag *diag);
} lv_revocation_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_REVOCATION_H */

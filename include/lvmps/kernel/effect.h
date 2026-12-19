/* lv-MPS v1.11 public contract: effect domains, contributions, disposal
 * templates/records, inverse/compensation, shadow validation and independence.
 *
 * Layer: kernel (kernel plugin kplug.effects; optional export
 * LVMPS_EFFECT_OPS_SYMBOL = "lvmps_effect_ops_v1"; consumed by M5 selective
 * revocation, M6a outbox, M6b recovery probes/pending and M9 independent
 * verification). Maturity: M6a contract (new; pending lead freeze).
 *
 * Authority: D13 v1.11 8.3-8.6, 9.5, 10.1, 12.3-12.5, 20.4-20.5; P-013 D3/D6/D7/
 * D8; architecture 10.1/10.4/15.2/18; T5 MPS-07/08/15/38/52/53/54. Lead ruling
 * (2026-12-19): M6a is the single authority for the effect data model. M5
 * includes this header and must not redefine lv_effect_domain,
 * lv_contribution_record, lv_independence_evidence, lv_disposal_template or
 * lv_disposal_record; this header never includes M5 headers (kernel/deps.h,
 * kernel/views.h, kernel/revocation.h).
 *
 * Ownership split (so M5 and M6a do not diverge):
 *   - M6a (this header + outbox.h + fault.h + disposal.h): effect domains,
 *     contribution records (unified fields and stable id), disposal template
 *     registration, per-operation disposal records, inverse/compensation
 *     execution, shadow validation, independence evidence type/storage,
 *     effect pending export, outbox, full fault facts and the disposal host.
 *   - M5 (kernel/deps.h, views.h, revocation.h): dependency edges/views,
 *     service resolution/proxies, identity-sensitive consumers, revocation
 *     unit/policy, independence decision policy (default refuse/isolate when
 *     independence is not proven), shared-write isolation/rebuild choice,
 *     cross-domain compensation coordination and the four-column report
 *     (undone/skipped/refused/residual). M5 calls this service's query and
 *     dispose/resolve operations; it reads lv_independence_evidence and the
 *     shared-write/exclusive-recovery flags below.
 *   - M6b (kernel/store.h, recovery.h): storage/journal/durability primitives,
 *     read-only probes, pending ledger merge, external backfill and
 *     responsibility transfer. This service persists its records through the
 *     store/journal and exports pending items compatible with lv_pending_item;
 *     recovery never executes an inverse/compensation and never guesses an
 *     external outcome.
 *   - M4 (kernel/binding.h, auth.h): DisposalBinding selects a disposal plugin
 *     (fault.h/disposal.h); ModeGrant/ownership remain authoritative. This
 *     header never grants a mode or an authorization.
 *
 * Core semantics (D13 8.3-8.6; MPS-08/38):
 *   - A governed effect must be registered BEFORE it is applied. Registration
 *     fixes the disposal template, the concrete target, operation id,
 *     contribution id, responsible party, recovery version, canonical
 *     pre-image (in-bound inverse) or forward compensation parameters
 *     (out-of-bound), read/write sets, affected range, queryability,
 *     idempotency scope/dedup key and the independent disposal entry identity.
 *     A template alone without this per-operation basis is NOT sufficient to
 *     recover; only registered contributions may be applied.
 *   - Boundary and reversibility are declared, not guessed: IN_BOUND effects
 *     require CANONICAL BYTE backup plus a VERIFIED INVERSE (disposal_kind
 *     INVERSE, reversibility VERIFIED_INVERSE, shadow validation mandatory);
 *     OUT_OF_BOUND effects require forward COMPENSATION (no undo; reverse
 *     commit is NOT an inverse). A declaration contradicting the boundary, an
 *     unreachable entry, a missing per-op record or missing shadow proof
 *     fails closed before any real effect. Read-only operations produce no
 *     disposal obligation and must not be registered as effects.
 *   - Shadow validation (in-bound inverse only) follows the nine steps of
 *     D13 8.3: context/entry/domain/calling convention; read/write scope and
 *     affected objects; fixed parameters/version/baseline/existence/alias/
 *     copy/undeclared-region fingerprint; apply the same canonical input to an
 *     ISOLATED copy; obtain and verify the trial inverse is independently
 *     callable; execute the inverse on the copy and compare canonical snapshot
 *     and unauthorized regions; recheck the real read set/dependencies/version
 *     and prepare the per-op record; apply once on the real target and check
 *     postcondition/residual; recheck touched range and publish. The shadow
 *     phase MUST perform zero real-target writes. Failure in the shadow phase
 *     means zero real effect. A real application failure/unknown retains the
 *     disposal record and pending responsibility; a postcondition failure
 *     after a real application never discards the record.
 *   - Disposal records and contribution ids are stable across retry,
 *     recovery, handover and re-registration of the same template version.
 *     State changes append a new record generation; history is retained for
 *     audit. A transferred contribution keeps takeover evidence and must not
 *     be undone/replayed by the old responsible party.
 *   - Shared writes and independence: overlapping writes without an exclusive
 *     recovery right MUST NOT be silently restored from a pre-image (that
 *     would erase another legal later write). The record carries shared_write,
 *     exclusive_recovery_right, aliased and dependency/shared-write relations;
 *     dispose refuses an in-bound inverse for a SHARED_WRITE or ALIASED
 *     contribution that lacks EXCLUSIVE_RECOVERY_RIGHT. M5 may instead
 *     isolate, serially rebuild, or refuse the selective withdrawal. Aliases
 *     are never treated as independent by name. lv_independence_evidence
 *     records the observational tests/scale and the proven/not-proven result;
 *     when independence cannot be proven M5 must not use the independent
 *     undo optimization.
 *   - Unknown external effects remain pending responsibility; they are not
 *     completed and not blindly retried. An UNKNOWN/PENDING contribution is
 *     not disposed or re-applied; only explicit evidence (resolve/backfill)
 *     can settle it. ROLLED_BACK means the external action happened and was
 *     compensated/rolled back; it is never recorded as "the action never
 *     happened". COMMITTED confirms the effect happened; disposal may then
 *     proceed through the registered compensation/inverse entry.
 *   - Fault facts are kernel generated and append-only; effect failures and
 *     blocked applications emit/append facts through kplug.faults
 *     (kernel/fault.h) and never delete or suppress them.
 *
 * Disposal template rules (lvmps_effects_register_template):
 *   - template_id and template_version are stable caller-assigned identities
 *     (non-zero). Registration is immutable: same (id, version) and same
 *     canonical content (content_hash) is idempotent; same identity with
 *     different content is a conflict (template.conflict), never an
 *     overwrite. A changed declaration requires a new version.
 *   - effect_kind is STATE or EXTERNAL (NONE is invalid for an effect
 *     template). EXTERNAL requires OUT_OF_BOUND + COMPENSATION +
 *     FORWARD_COMPENSATION. IN_BOUND requires INVERSE + VERIFIED_INVERSE +
 *     shadow_required = 1; OUT_OF_BOUND requires COMPENSATION +
 *     FORWARD_COMPENSATION (shadow not required; optional trial evidence does
 *     not turn compensation into an inverse).
 *   - Disposal entries must be independently callable (registered entry
 *     identity: kind/path_class/api_version/entry_ref/hash/provider id hash/
 *     provider version), not only a private function pointer on the original
 *     call stack. The callback pointer registered in process is a same-domain
 *     fast path; the persisted record keeps the entry descriptor so a
 *     different process can re-resolve and call it. If the entry cannot be
 *     re-resolved/registered after restart, dispose fails closed with
 *     entry_unavailable and pending responsibility is retained.
 *   - queryable and idempotent are explicit. An idempotent template carries a
 *     non-empty idempotency scope; per-operation dedup keys must be within
 *     that scope. Non-idempotent or non-queryable declarations are never
 *     upgraded implicitly. For EXTERNAL effects, outbox (kernel/outbox.h)
 *     applies the queryable/idempotent retry table.
 *   - target_domain is the declared affected domain (valid cell id); impact
 *     declares the declared impact scope. responsible is non-empty.
 *
 * Per-operation record rules (lvmps_effects_begin_operation):
 *   - The caller provides the template id/version (registered), existing OPEN
 *     effect domain, owner/task/instance/resource-owner cells, execution
 *     generation, op id, target reference/generation/expected version,
 *     canonical baseline (required for IN_BOUND inverse; canonical pre-image
 *     bytes), compensation parameters (required for OUT_OF_BOUND), the same
 *     canonical input that will be applied, read/write sets, observable
 *     face, dependencies/shared-write relations, responsible party, recovery
 *     version, idempotency scope/dedup key when idempotent, response deadline
 *     and required durability. Owner/task/instance/target/op must match.
 *   - The service assigns contribution_id and disposal_record_id (both stable
 *     and non-zero) and record_generation 1; it persists the intent and the
 *     disposal record at required durability BEFORE returning. If the store
 *     cannot achieve the required durability, no usable ids are issued and
 *     no apply is permitted (durability_insufficient / not_persisted). AT0 is
 *     allowed only for context-local (in-thread) work declared by
 *     LV_EFFECT_BEGIN_FLAG_CONTEXT_LOCAL and a CONTEXT_LOCAL template;
 *     EXTERNAL and OUT_OF_BOUND require AT2 or higher for durable pending
 *     responsibility. A process-crash inverse guarantee requires at least the
 *     declared durable record (AT1/AT2); a context-local table cannot claim
 *     crash coverage.
 *   - If the template is idempotent, idempotency scope must equal/fall under
 *     the template scope and dedup key must be non-empty; a repeated begin
 *     with the same op id + same canonical content returns the existing
 *     contribution/record (idempotent); same op id + different content is a
 *     conflict (record.op_conflict), never a second effect.
 *   - Freeze flags: SHARED_WRITE (may overlap other writes), ALIASED (an alias
 *     to the same resource exists), EXCLUSIVE_RECOVERY_RIGHT (this execution
 *     holds the exclusive right to restore the pre-image). The latter is
 *     required to undo SHARED_WRITE/ALIASED in-bound changes. Flags are fixed
 *     at begin; later evidence goes through resolve/audit, never by silently
 *     rewriting the frozen record.
 *
 * Apply rules (lvmps_effects_apply_effect):
 *   - Applies the effect outcome exactly once for a REGISTERED contribution.
 *     The target operation itself is executed under the gate; this call
 *     records the real outcome and postcondition. The caller supplies the
 *     gate finish outcome (NOT_PERFORMED/PERFORMED/PARTIAL/UNKNOWN), the
 *     postcondition verdict, residual evidence and commit/ticket reference.
 *     IN_BOUND requires a successful shadow validation bound to the same
 *     contribution, target and expected version (shadow_ref + matching
 *     record generation); otherwise apply fails closed (shadow_required).
 *   - NOT_PERFORMED with evidence known-no-effect -> contribution CANCELLED;
 *     no disposal obligation remains (the record is retained for audit).
 *     PERFORMED + postcondition VERIFIED -> APPLIED. PERFORMED with
 *     postcondition FAILED or PARTIAL -> APPLIED with residual/pending
 *     responsibility retained (the disposal record is never dropped).
 *     UNKNOWN -> UNKNOWN; responsibility retained; no apply retry. An
 *     existing APPLIED/UNKNOWN/PENDING/CANCELLED contribution with the same
 *     outcome/evidence is idempotent; a different outcome is a conflict.
 *     A failed persistence of the outcome never reports APPLIED (fail closed;
 *     the real target may have changed, so the caller must treat the effect
 *     as UNKNOWN and keep the responsibility).
 *   - Read-only/unregistered effects are rejected; there is no path that
 *     applies an effect without a registered disposal record.
 *
 * Dispose rules (lvmps_effects_dispose):
 *   - Executes the registered inverse (IN_BOUND) or forward compensation
 *     (OUT_OF_BOUND) for a contribution that is known APPLIED (or confirmed
 *     COMMITTED by resolve). Only an authorized/current responsible requester
 *     may invoke it (M5/M4 determine authorization; this service records the
 *     requester identity). If responsibility was transferred (handover_ref
 *     non-zero), only the new responsible party may dispose.
 *   - SHARED_WRITE / ALIASED without EXCLUSIVE_RECOVERY_RIGHT, an ISOLATED
 *     domain/contribution, an UNKNOWN/PENDING material state, an unavailable
 *     entry/template, an expired deadline or a missing persisted record all
 *     refuse with zero execution (outcome REFUSED/SKIPPED; reason/detail
 *     recorded). Refusal never changes a contribution to undone/compensated.
 *   - Before invoking the entry, the service durably records DISPOSING at the
 *     required durability (so a crash mid-inverse is visible as an unfinished
 *     disposal, not as a clean pre-state). The entry is invoked outside locks
 *     with the registered baseline/compensation parameters, target, op id,
 *     deadline and attempt number. After the call: verified inverse ->
 *     UNDONE; verified compensation -> COMPENSATED; REFUSED/SKIPPED/Failed
 *     with known no change -> state unchanged; UNKNOWN/PARTIAL/DEFERRED ->
 *     PENDING with residual responsibility. A real inverse/compensation
 *     failure or unknown is never discarded and never blindly retried:
 *     a DISPOSING/PENDING record refuses another dispose unless external
 *     evidence resolves it through resolve (COMMITTED leaves the effect
 *     applied; ROLLED_BACK records that the action happened and was
 *     compensated, not that it never happened). A successful inverse is not
 *     repeated (ALREADY_DONE with evidence).
 *   - Out-of-bound compensation is itself a forward action; if the template
 *     is marked EXTERNAL_FORWARD, the entry/host must arrange it through the
 *     governed outbox/authorization path (kernel/outbox.h). This service never
 *     bypasses authorization for an external compensation and never claims a
 *     deferred external compensation is done.
 *   - All outcomes are reported to M5 for the four-column report. M5 maps:
 *     undone -> UNDONE; compensated -> COMPENSATED; skipped -> SKIPPED/
 *     ALREADY_DONE; refused -> REFUSED; residual -> PARTIAL/UNKNOWN/PENDING.
 *
 * Resolve rules (lvmps_effects_resolve):
 *   - Batch external evidence backfill mirroring recovery backfill: the batch
 *     is validated as a whole before any change (unknown contribution,
 *     mismatched op/execution generation/target/expected version -> whole
 *     batch rejected with zero change). Consistent duplicate is idempotent;
 *     a conflicting resolution/evidence keeps the prior resolution and is
 *     isolated/reported (result.conflicted, flag CONFLICT_ISOLATED, overall
 *     LV_E_TYPE_MISMATCH/VERSION_MISMATCH, detail effect.resolve_conflict)
 *     while consistent records in the same batch are applied. Resolution
 *     values are COMMITTED or ROLLED_BACK only (UNKNOWN is rejected).
 *     ROLLED_BACK never sets CANCELLED and never erases the record; it marks
 *     the action as having happened and been compensated. COMMITTED on an
 *     UNKNOWN/PENDING contribution makes it APPLIED so a registered disposal
 *     may proceed. Conflicts keep pending responsibility; no evidence is
 *     accepted without a source.
 *
 * Domain rules (lvmps_effects_create_domain/close_domain/transfer):
 *   - Every instance, task and independently terminable sub-task has a
 *     logical effect domain. Records belong to the domain/task that produced
 *     the contribution; the resource owner remains separately recorded and is
 *     responsible for final state/reclamation. A domain may close while
 *     external/pending responsibility remains: closing never deletes or
 *     resolves contributions or pending items; they stay and are exported to
 *     the pending ledger/recovery. A domain cannot be reopened; a closed or
 *     isolated domain rejects new begins. REGISTERED (unapplied) contributions
 *     must be cancelled or applied before closing; APPLIED/UNKNOWN/PENDING
 *     may remain with responsibility retained and counted.
 *   - Responsibility transfer requires confirmed acceptance evidence and
 *     strictly newer control generation (old_control_generation <
 *     new_control_generation); it transfers only pending/effect
 *     responsibility, never task authorization, resource ownership or kernel
 *     bindings. The old party loses dispose/handover write rights for the
 *     transferred contributions; the takeover evidence is retained
 *     (handover_ref). Failure before commit leaves the old responsibility and
 *     records unchanged.
 *
 * Error/detail mapping (closed lv_err/lv_reason set; stable tokens; detail
 * token macros below):
 *   invalid args/struct_size/flags/enums/reserved/non-zero/empty required
 *   strings/oversized blobs/read-only registration shape
 *       -> LV_E_INTERNAL / LV_REASON_INTERNAL (effect.args)
 *   capacity (templates/domains/contributions/records/deps/evidence/pending)
 *       -> LV_E_POOL_FULL / LV_REASON_CAPACITY (effect.capacity)
 *   template missing -> LV_E_OUT_OF_SCOPE / LV_REASON_MISSING_COVERAGE
 *       (effect.template_missing); template identity conflict or same version
 *       different content -> LV_E_TYPE_MISMATCH / LV_REASON_VERSION_MISMATCH
 *       (effect.template_conflict)
 *   boundary/reversibility/kind/entry inconsistency, missing baseline/comp
 *   params, shadow_required mismatch -> LV_E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *       (effect.boundary_mismatch / effect.entry_unavailable /
 *        effect.baseline_missing / effect.compensation_missing)
 *   domain missing/closed/isolated/state mismatch -> LV_E_STALE_HANDLE,
 *   LV_E_DRAINING or LV_E_DESTROYED (effect.domain_missing/domain_closed/
 *   domain_state)
 *   registered record missing/stale -> LV_E_STALE_HANDLE / HANDLE_STALE
 *       (effect.record_missing); duplicate op same content -> LV_E_NOT_READY /
 *       NOT_READY (effect.record_exists, idempotent); same op different content
 *       -> LV_E_TYPE_MISMATCH / TYPE_MISMATCH (effect.record_conflict)
 *   apply state/shadow/inconsistency:
 *       shadow required/not passed/stale -> LV_E_NOT_READY / NOT_READY or
 *         LV_E_CONSTRAINT_CHANGED / CONSTRAINT_CHANGED (effect.shadow_required /
 *         effect.shadow_missing / effect.shadow_stale)
 *       apply on non-REGISTERED state with different outcome -> LV_E_TYPE_MISMATCH /
 *         VERSION_MISMATCH (effect.state_conflict); same outcome idempotent
 *       shadow failure -> LV_E_OUT_OF_SCOPE or LV_E_UNJUDGED? (effect.shadow_failed /
 *         effect.shadow_writes / effect.shadow_inverse / effect.shadow_baseline /
 *         effect.shadow_unbound)
 *   dispose:
 *       not APPLIED / UNKNOWN/PENDING (no blind retry) -> LV_E_NOT_READY /
 *         NOT_READY (effect.state / effect.pending_no_retry)
 *       shared write/alias without exclusive recovery -> LV_E_OUT_OF_SCOPE /
 *         OUT_OF_SCOPE (effect.shared_write_no_exclusive)
 *       not responsible / transferred -> LV_E_OWNER_MISMATCH / OWNER_MISMATCH
 *         (effect.not_responsible)
 *       moved to ISOLATED -> LV_E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *         (effect.isolated)
 *       entry/template unavailable -> LV_E_NOT_READY / NOT_READY
 *         (effect.entry_unavailable)
 *       deadline expired/clock basis mismatch -> LV_E_LEASE_EXPIRED /
 *         LEASE_EXPIRED (effect.deadline_expired)
 *       persistence/durability failure -> LV_E_NOT_READY / NOT_READY or
 *         UNKNOWN_OUTCOME (effect.not_persisted / effect.durability_insufficient);
 *         never reports a durable APPLIED/DISPOSED result
 *   resolve: unknown/mismatched -> LV_E_OUT_OF_SCOPE or LV_E_STALE_HANDLE
 *       (effect.resolve_unknown); conflict -> LV_E_TYPE_MISMATCH /
 *       VERSION_MISMATCH (effect.resolve_conflict); UNKNOWN resolution ->
 *       LV_E_INTERNAL (effect.args)
 *   transfer: unconfirmed acceptance / control generation / no pending ->
 *       LV_E_NOT_READY (effect.handover_unconfirmed), LV_E_OUT_OF_SCOPE
 *       (effect.handover_state), LV_E_CONSTRAINT_CHANGED (effect.handover_control)
 *   independence evidence: missing/invalid/conflict -> LV_E_INTERNAL
 *       (effect.args), LV_E_STALE_HANDLE (effect.evidence_missing),
 *       LV_E_TYPE_MISMATCH (effect.evidence_conflict)
 *   storage unavailable -> LV_E_NOT_READY (store.unavailable/store.io); no
 *       completion is reported without the required durability
 *
 * Record codecs: canonical bytes for template/record/contribution content
 * hashes and journal payloads are versioned by LVMPS_EFFECT_TEMPLATE_CODEC_V1 /
 * LVMPS_EFFECT_RECORD_CODEC_V1 (deterministic, little-endian, no padding, no
 * pointers; exact layout owned by the M6a implementation and documented in its
 * report). content_hash is FNV-1a 64 over those canonical bytes and is an
 * integrity/traceability digest, not a security primitive. Returned records
 * borrow string/blob/evidence storage from the service until the next call on
 * the same handle or close; callers copy what they retain. Inputs are borrowed
 * only for the duration of the call.
 */
#ifndef LVMPS_KERNEL_EFFECT_H
#define LVMPS_KERNEL_EFFECT_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/recovery.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_EFFECT_API_VERSION 1u
#define LVMPS_EFFECT_OPS_SYMBOL "lvmps_effect_ops_v1"
#define LVMPS_EFFECT_TEMPLATE_CODEC_V1 1u
#define LVMPS_EFFECT_RECORD_CODEC_V1 1u
#define LVMPS_EFFECT_DOMAIN_CODEC_V1 1u
#define LVMPS_EFFECT_EVIDENCE_CODEC_V1 1u

#define LVMPS_EFFECT_MAX_DEPS 64u
#define LVMPS_EFFECT_TARGET_REF_MAX 256u
#define LVMPS_EFFECT_RESPONSIBLE_MAX 128u
#define LVMPS_EFFECT_IDEMPOTENCY_SCOPE_MAX 128u
#define LVMPS_EFFECT_DEDUP_KEY_MAX 128u
#define LVMPS_EFFECT_ENTRY_REF_MAX 128u
#define LVMPS_EFFECT_BLOB_MAX (1u << 20)
#define LVMPS_EFFECT_TEMPLATE_MAX 512u
#define LVMPS_EFFECT_EVIDENCE_MAX 64u

#define LVMPS_EFFECT_DETAIL_ARGS "effect.args"
#define LVMPS_EFFECT_DETAIL_CAPACITY "effect.capacity"
#define LVMPS_EFFECT_DETAIL_TEMPLATE_MISSING "effect.template_missing"
#define LVMPS_EFFECT_DETAIL_TEMPLATE_CONFLICT "effect.template_conflict"
#define LVMPS_EFFECT_DETAIL_BOUNDARY_MISMATCH "effect.boundary_mismatch"
#define LVMPS_EFFECT_DETAIL_ENTRY_UNAVAILABLE "effect.entry_unavailable"
#define LVMPS_EFFECT_DETAIL_BASELINE_MISSING "effect.baseline_missing"
#define LVMPS_EFFECT_DETAIL_COMPENSATION_MISSING "effect.compensation_missing"
#define LVMPS_EFFECT_DETAIL_DOMAIN_MISSING "effect.domain_missing"
#define LVMPS_EFFECT_DETAIL_DOMAIN_CLOSED "effect.domain_closed"
#define LVMPS_EFFECT_DETAIL_DOMAIN_STATE "effect.domain_state"
#define LVMPS_EFFECT_DETAIL_RECORD_MISSING "effect.record_missing"
#define LVMPS_EFFECT_DETAIL_RECORD_EXISTS "effect.record_exists"
#define LVMPS_EFFECT_DETAIL_RECORD_CONFLICT "effect.record_conflict"
#define LVMPS_EFFECT_DETAIL_SHADOW_REQUIRED "effect.shadow_required"
#define LVMPS_EFFECT_DETAIL_SHADOW_MISSING "effect.shadow_missing"
#define LVMPS_EFFECT_DETAIL_SHADOW_STALE "effect.shadow_stale"
#define LVMPS_EFFECT_DETAIL_SHADOW_FAILED "effect.shadow_failed"
#define LVMPS_EFFECT_DETAIL_SHADOW_WRITES "effect.shadow_writes"
#define LVMPS_EFFECT_DETAIL_SHADOW_INVERSE "effect.shadow_inverse"
#define LVMPS_EFFECT_DETAIL_SHADOW_BASELINE "effect.shadow_baseline"
#define LVMPS_EFFECT_DETAIL_SHADOW_UNBOUND "effect.shadow_unbound"
#define LVMPS_EFFECT_DETAIL_STATE "effect.state"
#define LVMPS_EFFECT_DETAIL_STATE_CONFLICT "effect.state_conflict"
#define LVMPS_EFFECT_DETAIL_PENDING_NO_RETRY "effect.pending_no_retry"
#define LVMPS_EFFECT_DETAIL_SHARED_WRITE_NO_EXCLUSIVE "effect.shared_write_no_exclusive"
#define LVMPS_EFFECT_DETAIL_NOT_RESPONSIBLE "effect.not_responsible"
#define LVMPS_EFFECT_DETAIL_ISOLATED "effect.isolated"
#define LVMPS_EFFECT_DETAIL_DEADLINE_EXPIRED "effect.deadline_expired"
#define LVMPS_EFFECT_DETAIL_NOT_PERSISTED "effect.not_persisted"
#define LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT "effect.durability_insufficient"
#define LVMPS_EFFECT_DETAIL_RESOLVE_UNKNOWN "effect.resolve_unknown"
#define LVMPS_EFFECT_DETAIL_RESOLVE_CONFLICT "effect.resolve_conflict"
#define LVMPS_EFFECT_DETAIL_HANDOVER_UNCONFIRMED "effect.handover_unconfirmed"
#define LVMPS_EFFECT_DETAIL_HANDOVER_STATE "effect.handover_state"
#define LVMPS_EFFECT_DETAIL_HANDOVER_CONTROL "effect.handover_control"
#define LVMPS_EFFECT_DETAIL_EVIDENCE_MISSING "effect.evidence_missing"
#define LVMPS_EFFECT_DETAIL_EVIDENCE_CONFLICT "effect.evidence_conflict"
#define LVMPS_EFFECT_DETAIL_RESIDUAL "effect.residual"
#define LVMPS_EFFECT_DETAIL_UNKNOWN "effect.unknown"

/* -------------------------------------------------------------- basic types */

/* Borrowed/copied canonical byte blob. On input data is borrowed for the call;
 * digest may be 0 (service computes) or must equal FNV-1a 64 of data. On output
 * data points into service storage valid until the next call/close; digest is
 * the service-computed FNV-1a 64 of the bytes (0 for empty). codec identifies
 * the interpretation/representation version of the bytes; codec == 0 with
 * len == 0 means absent. */
typedef struct lv_effect_blob {
    uint32_t codec;
    uint32_t reserved; /* must be 0 */
    const uint8_t *data;
    size_t len;
    uint64_t digest;
} lv_effect_blob;

typedef enum lv_effect_boundary {
    LV_EFFECT_IN_BOUND = 1,     /* has canonical byte pre-image + verified inverse */
    LV_EFFECT_OUT_OF_BOUND = 2  /* no undo; forward compensation only */
} lv_effect_boundary;

typedef enum lv_effect_disposal_kind {
    LV_EFFECT_DISPOSAL_NONE = 0,
    LV_EFFECT_DISPOSAL_INVERSE = 1,      /* in-bound reversible inverse (not reverse commit) */
    LV_EFFECT_DISPOSAL_COMPENSATION = 2  /* out-of-bound forward compensation */
} lv_effect_disposal_kind;

typedef enum lv_effect_reversibility {
    LV_EFFECT_REVERSIBILITY_NONE = 0,
    LV_EFFECT_REVERSIBILITY_VERIFIED_INVERSE = 1,     /* trial-proven inverse, canonical bytes */
    LV_EFFECT_REVERSIBILITY_FORWARD_COMPENSATION = 2  /* forward compensation, no undo */
} lv_effect_reversibility;

typedef enum lv_effect_entry_kind {
    LV_EFFECT_ENTRY_KERNEL_SERVICE = 1, /* kernel service/symbol entry, independently resolvable */
    LV_EFFECT_ENTRY_PLUGIN_SYMBOL = 2,  /* loaded plugin exported symbol/entry */
    LV_EFFECT_ENTRY_EXTERNAL_ADAPTER = 3/* external forward adapter; only for OUT_OF_BOUND compensation */
} lv_effect_entry_kind;

/* Independent callable disposal entry identity. The descriptor is persisted in
 * the per-operation record; callback pointers are never persisted. entry_ref
 * must be non-empty and identify a callable entry (service name or exported
 * symbol); provider_id_hash is FNV-1a 64 of the provider/plugin id and must be
 * non-zero; path_class is lv_disposal_path_class (FAST/SLOW). */
typedef struct lv_disposal_entry {
    uint32_t kind;        /* lv_effect_entry_kind */
    uint32_t path_class;  /* lv_disposal_path_class */
    uint32_t api_version; /* entry/hook API version; non-zero */
    uint32_t flags;       /* must be 0 */
    const char *entry_ref;/* borrowed on input; copied by service; non-empty */
    uint64_t entry_ref_hash;
    uint64_t provider_id_hash;
    uint32_t provider_version; /* non-zero */
    uint32_t reserved;
} lv_disposal_entry;

typedef struct lv_disposal_ref {
    uint64_t template_id;
    uint64_t template_version;
    uint64_t template_hash;
    uint64_t record_id;
    uint64_t record_generation;
} lv_disposal_ref;

typedef struct lv_contribution_ref {
    uint64_t contribution_id;
    uint64_t effect_domain_id;
    uint64_t execution_generation;
} lv_contribution_ref;

/* Dependency / shared-write relation to another contribution. */
typedef enum lv_effect_dep_kind {
    LV_EFFECT_DEP_PREDECESSOR = 1, /* happened earlier in the same chain (undo order) */
    LV_EFFECT_DEP_DEPENDS_ON = 2,  /* depends on the other contribution; undo dependent first */
    LV_EFFECT_DEP_SHARED_WRITE = 3,/* explicit shared/overlapping write relation */
    LV_EFFECT_DEP_ALIAS = 4        /* resources alias; independence must not be inferred by name */
} lv_effect_dep_kind;

typedef struct lv_contribution_dep {
    uint64_t contribution_id;
    uint32_t kind;  /* lv_effect_dep_kind */
    uint32_t flags; /* must be 0 */
} lv_contribution_dep;

/* ---------------------------------------------------------- effect domain */

typedef enum lv_effect_domain_state {
    LV_EFFECT_DOMAIN_OPEN = 1,     /* accepts begins/applies */
    LV_EFFECT_DOMAIN_CLOSING = 2,  /* no new begins; in-flight converge under deadline */
    LV_EFFECT_DOMAIN_CLOSED = 3,   /* closed locally; pending/external responsibility retained */
    LV_EFFECT_DOMAIN_ISOLATED = 4  /* conflict/undecidable; no automatic disposal; pending retained */
} lv_effect_domain_state;

enum {
    LV_EFFECT_DOMAIN_FLAG_NONE = 0,
    LV_EFFECT_DOMAIN_FLAG_CONTEXT_LOCAL = 1u << 0, /* AT0 in-context only; no crash/recovery claim */
    LV_EFFECT_DOMAIN_FLAG_PENDING_EXTERNAL = 1u << 1, /* closed with unresolved external/pending responsibility */
    LV_EFFECT_DOMAIN_FLAG_TRANSFERRED = 1u << 2,      /* responsibility handed over; takeover evidence kept */
    LV_EFFECT_DOMAIN_FLAG_ISOLATED = 1u << 3,
    LV_EFFECT_DOMAIN_FLAG_RESERVED_MASK = ~0x0Fu
};

typedef struct lv_effect_domain {
    uint32_t struct_size;
    uint32_t state; /* lv_effect_domain_state */
    uint32_t flags; /* LV_EFFECT_DOMAIN_FLAG_* */
    uint32_t reserved0;
    uint64_t domain_id;      /* service assigned; non-zero */
    lv_cell_id owner;        /* logical domain owner (instance/task/subtask); valid */
    lv_cell_id parent_owner; /* parent domain owner cell; zero if none */
    uint64_t parent_domain_id;
    lv_cell_id instance;     /* root/instance cell; valid */
    lv_cell_id task;         /* task cell; zero if none */
    uint64_t execution_generation;
    const char *responsible; /* current responsible party; non-empty */
    uint64_t responsible_hash;
    uint64_t handover_ref;   /* takeover evidence ref; 0 if none */
    uint64_t contribution_count; /* total contributions ever registered in this domain */
    uint64_t open_contributions; /* REGISTERED/APPLIED/UNKNOWN/PENDING (unsettled) */
    uint64_t pending_contributions; /* UNKNOWN/PENDING or pending responsibility flags */
    lv_mono_time created_at;
    lv_mono_time closed_at;  /* zero if not closed */
    lv_mono_time response_deadline; /* convergence deadline; zero = none */
    lv_evidence evidence;    /* creation/closure/transfer evidence */
    uint64_t reserved1;
} lv_effect_domain;

typedef struct lv_effect_domain_spec {
    uint32_t struct_size;
    uint32_t flags; /* LV_EFFECT_DOMAIN_FLAG_*; only CONTEXT_LOCAL meaningful on create */
    lv_cell_id owner;        /* valid */
    lv_cell_id parent_owner; /* zero if root */
    uint64_t parent_domain_id; /* 0 iff parent_owner is zero; else existing domain */
    lv_cell_id instance;     /* valid */
    lv_cell_id task;         /* zero or valid */
    uint64_t execution_generation; /* non-zero */
    const char *responsible; /* non-empty */
    uint32_t required_durability; /* lv_at_level; AT0 requires CONTEXT_LOCAL flag */
    uint32_t reserved;
    lv_mono_time response_deadline; /* optional; zero = none */
    uint64_t reserved2;
} lv_effect_domain_spec;

typedef struct lv_effect_domain_close {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t domain_id;
    uint64_t execution_generation; /* must match; CAS guard */
    lv_mono_time now;
    uint32_t required_durability;
    uint32_t reserved;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_effect_domain_close;

/* Responsibility handover for a domain's contributions/pending items.
 * Confirmed acceptance and strictly newer control generation are required;
 * only responsibility moves (never task authorization, resource ownership or
 * kernel bindings). contribution_count == 0 selects all currently pending/
 * unknown contributions of the domain (and its recorded handover scope). */
typedef struct lv_effect_transfer {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id scope;      /* domain/subject cell scope; valid */
    uint64_t domain_id;    /* 0 = all domains of scope; else exact */
    uint64_t execution_generation;
    const char *old_responsible; /* non-empty */
    const char *new_responsible; /* non-empty; != old */
    uint64_t old_control_generation;
    uint64_t new_control_generation; /* must be > old */
    const uint64_t *contribution_ids; /* optional explicit set */
    uint32_t contribution_count;
    uint32_t required_durability;
    const char *acceptance_ref;    /* non-empty or takeover_evidence.len > 0 */
    lv_evidence takeover_evidence;
    lv_mono_time now;
    uint64_t reserved;
} lv_effect_transfer;

enum {
    LV_EFFECT_TRANSFER_FLAG_NONE = 0,
    LV_EFFECT_TRANSFER_FLAG_ACCEPTED = 1u << 0,
    LV_EFFECT_TRANSFER_FLAG_OLD_LOST_WRITE = 1u << 1, /* old party fenced for transferred items */
    LV_EFFECT_TRANSFER_FLAG_RESERVED_MASK = ~3u
};

typedef struct lv_effect_transfer_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_EFFECT_TRANSFER_FLAG_* */
    uint32_t transferred;
    uint32_t remaining;
    uint64_t handover_ref; /* non-zero on success; stored on each transferred item */
    uint64_t ledger_sequence;
    lv_evidence evidence;
    uint64_t reserved;
} lv_effect_transfer_result;

/* --------------------------------------------------- disposal template */

typedef struct lv_disposal_template {
    uint32_t struct_size;
    uint32_t flags; /* LV_EFFECT_TEMPLATE_FLAG_* */
    uint32_t disposal_kind;  /* lv_effect_disposal_kind */
    uint32_t boundary;       /* lv_effect_boundary */
    uint32_t reversibility;  /* lv_effect_reversibility */
    uint32_t effect_kind;    /* lv_effect_kind (STATE/EXTERNAL; NONE rejected) */
    uint32_t target_type;    /* 0 = any; else handle type tag */
    uint32_t queryable;      /* 0/1 */
    uint32_t idempotent;     /* 0/1 */
    uint32_t shadow_required;/* 0/1; must be 1 for IN_BOUND inverse */
    uint32_t reserved0;
    uint64_t template_id;     /* caller-assigned stable identity; non-zero */
    uint64_t template_version;/* caller-assigned; non-zero (content change -> new version) */
    uint64_t content_hash;    /* out: FNV-1a 64 of canonical template; 0 on input */
    lv_cell_id target_domain; /* declared subject/affected domain; valid */
    const char *idempotency_scope; /* non-empty iff idempotent; else NULL/"" */
    uint64_t idempotency_scope_hash;
    const char *responsible;  /* non-empty responsible party */
    uint64_t responsible_hash;
    lv_effect_blob impact;    /* declared impact scope (bytes/codec), non-empty */
    lv_disposal_entry entry;  /* independently callable entry identity */
    lv_mono_time issued_at;   /* out: service clock at registration */
    uint64_t boot_generation; /* out: boot generation at registration */
    uint64_t reserved1;
} lv_disposal_template;

enum {
    LV_EFFECT_TEMPLATE_FLAG_NONE = 0,
    LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED = 1u << 0,   /* must be set for IN_BOUND inverse */
    LV_EFFECT_TEMPLATE_FLAG_EXTERNAL_FORWARD = 1u << 1,  /* out-bound compensation is an external forward action via outbox/auth */
    LV_EFFECT_TEMPLATE_FLAG_CONTEXT_LOCAL = 1u << 2,     /* AT0 in-context only; no crash guarantee */
    LV_EFFECT_TEMPLATE_FLAG_RESERVED_MASK = ~0x07u
};

/* Invoke callback for an inverse/compensation entry. It is called with
 * call->flags containing LV_DISPOSAL_CALL_FLAG_SHADOW for trial inverse runs
 * (must operate only on call->shadow_target and never touch the real target)
 * and without it for real disposal. The callback must be independently
 * callable from the persisted record (no dependence on the original call
 * stack/private state), must not delete/suppress fault facts, and must not
 * allow/modify the original blocked operation. A non-OK status or unknown
 * outcome is failure/unknown; it never implies zero effect unless the result
 * explicitly guarantees no change. */
typedef struct lv_disposal_call lv_disposal_call;
typedef struct lv_disposal_call_result lv_disposal_call_result;
typedef lv_err (*lv_effect_invoke_fn)(void *ctx, const lv_disposal_call *call,
                                      lv_disposal_call_result *out);

typedef struct lv_disposal_template_reg {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_disposal_template tmpl; /* declarative fields; template_id/version required */
    lv_effect_invoke_fn invoke; /* required; same-domain fast path for the entry */
    void *ctx;                  /* passed to invoke */
    uint64_t reserved;
} lv_disposal_template_reg;

/* ------------------------------------------- inverse / compensation call */

typedef enum lv_effect_dispose_outcome {
    LV_EFFECT_DISPOSE_NONE = 0,
    LV_EFFECT_DISPOSE_UNDONE = 1,     /* in-bound inverse applied and verified */
    LV_EFFECT_DISPOSE_COMPENSATED = 2,/* out-of-bound forward compensation applied and verified */
    LV_EFFECT_DISPOSE_ALREADY_DONE = 3,/* inverse/compensation already verified; no second execution */
    LV_EFFECT_DISPOSE_REFUSED = 4,    /* refused; zero execution */
    LV_EFFECT_DISPOSE_SKIPPED = 5,    /* skipped by policy (e.g. already settled/transferred); not undone */
    LV_EFFECT_DISPOSE_PARTIAL = 6,    /* partially applied; residual retained */
    LV_EFFECT_DISPOSE_UNKNOWN = 7,    /* may have applied; pending; no blind retry */
    LV_EFFECT_DISPOSE_DEFERRED = 8,   /* accepted for bounded async handling; not done */
    LV_EFFECT_DISPOSE_FAILED = 9      /* known failed; may have changed unless NO_CHANGE flag */
} lv_effect_dispose_outcome;

typedef enum lv_effect_postcondition {
    LV_EFFECT_POSTCONDITION_NOT_CHECKED = 0,
    LV_EFFECT_POSTCONDITION_VERIFIED = 1,
    LV_EFFECT_POSTCONDITION_FAILED = 2
} lv_effect_postcondition;

enum {
    LV_DISPOSAL_CALL_FLAG_NONE = 0,
    LV_DISPOSAL_CALL_FLAG_SHADOW = 1u << 0,          /* trial run on isolated copy; zero real writes */
    LV_DISPOSAL_CALL_FLAG_TRIAL_INVERSE = 1u << 1,   /* verify inverse is callable on isolated copy */
    LV_DISPOSAL_CALL_FLAG_FORWARD_COMPENSATION = 1u << 2, /* out-of-bound forward compensation (no undo) */
    LV_DISPOSAL_CALL_FLAG_DEADLINE = 1u << 3,        /* deadline set; callback must bound its work */
    LV_DISPOSAL_CALL_FLAG_RESERVED_MASK = ~0x0Fu
};

enum {
    LV_DISPOSAL_CALL_RESULT_FLAG_NONE = 0,
    LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED = 1u << 0,   /* postcondition/canonical equality verified */
    LV_DISPOSAL_CALL_RESULT_FLAG_NO_CHANGE = 1u << 1,  /* known: no real change from this call */
    LV_DISPOSAL_CALL_RESULT_FLAG_RETRYABLE = 1u << 2,  /* bounded retry may be considered by caller policy */
    LV_DISPOSAL_CALL_RESULT_FLAG_RESIDUAL = 1u << 3,   /* residual observed; not clean */
    LV_DISPOSAL_CALL_RESULT_FLAG_PARTIAL = 1u << 4,    /* partial */
    LV_DISPOSAL_CALL_RESULT_FLAG_REAL_WRITE = 1u << 5, /* a real/isolated write was observed */
    LV_DISPOSAL_CALL_RESULT_FLAG_EXTERNAL = 1u << 6,   /* forward action was external/governed */
    LV_DISPOSAL_CALL_RESULT_FLAG_RESERVED_MASK = ~0x7Fu
};

/* Request passed to an inverse/compensation entry. Pointers/blobs are
 * service-owned and valid for the call only. shadow_target is meaningful only
 * when flags has LV_DISPOSAL_CALL_FLAG_SHADOW; a shadow callback must act on
 * shadow_target and must never write the real target. For a real call, the
 * target is the recorded target_ref/target_generation/expected_version. */
struct lv_disposal_call {
    uint32_t struct_size;
    uint32_t flags; /* LV_DISPOSAL_CALL_FLAG_* */
    uint32_t disposal_kind; /* lv_effect_disposal_kind */
    uint32_t boundary;      /* lv_effect_boundary */
    uint32_t attempts;      /* 1-based attempt number */
    uint32_t reserved0;
    uint64_t contribution_id;
    uint64_t disposal_record_id;
    uint64_t record_generation;
    uint64_t template_id;
    uint64_t template_version;
    uint64_t template_hash;
    lv_op_id op;
    lv_cell_id domain;   /* effect domain owner/task cell */
    lv_cell_id task;     /* may be zero */
    lv_cell_id instance;
    uint64_t execution_generation;
    const char *target_ref; /* borrowed; non-empty */
    uint64_t target_ref_hash;
    uint64_t target_generation;
    uint64_t expected_version;
    lv_effect_blob baseline;       /* in-bound canonical pre-image bytes */
    lv_effect_blob compensation;   /* out-of-bound forward compensation parameters */
    lv_effect_blob canonical_input;/* canonical input of the forward operation */
    lv_effect_blob shadow_target;  /* isolated target reference when SHADOW is set */
    uint64_t recovery_version;
    lv_mono_time deadline;         /* zero = none; same boot generation rule */
    lv_evidence evidence;
    uint64_t reserved1;
};

struct lv_disposal_call_result {
    uint32_t struct_size;
    uint32_t flags;    /* LV_DISPOSAL_CALL_RESULT_FLAG_* */
    uint32_t outcome;  /* lv_effect_dispose_outcome */
    uint32_t postcondition; /* lv_effect_postcondition */
    lv_err status;
    lv_reason reason;
    lv_evidence evidence;
    lv_effect_blob observed; /* observed post-state/result bytes; borrowed for the call */
    lv_diag diag;
    uint64_t reserved0;
};

/* ------------------------------------------------------- shadow validation */

enum {
    LV_SHADOW_STEP_CTX_ENTRY = 1u << 0,        /* step 1: context/entry/domain/calling convention */
    LV_SHADOW_STEP_SCOPE = 1u << 1,            /* step 2: read/write scope and affected objects */
    LV_SHADOW_STEP_FIX_BASELINE = 1u << 2,     /* step 3: parameters/version/baseline/existence/alias/fingerprint */
    LV_SHADOW_STEP_ISOLATE_APPLY = 1u << 3,    /* step 4: apply same canonical input to isolated copy */
    LV_SHADOW_STEP_TRIAL_INVERSE = 1u << 4,    /* step 5: obtain trial inverse, verify callable */
    LV_SHADOW_STEP_INVERSE_COMPARE = 1u << 5,  /* step 6: inverse on copy, compare canonical + unbound */
    LV_SHADOW_STEP_RECHECK_RECORD = 1u << 6,   /* step 7: recheck real read set/deps/version; prepare record */
    LV_SHADOW_STEP_REAL_APPLY = 1u << 7,       /* step 8: real apply + postcondition (apply_effect) */
    LV_SHADOW_STEP_PUBLISH = 1u << 8,          /* step 9: touched range recheck + publish (apply_effect) */
    LV_SHADOW_STEP_REQUIRED_SHADOW = LV_SHADOW_STEP_CTX_ENTRY |
        LV_SHADOW_STEP_SCOPE | LV_SHADOW_STEP_FIX_BASELINE |
        LV_SHADOW_STEP_ISOLATE_APPLY | LV_SHADOW_STEP_TRIAL_INVERSE |
        LV_SHADOW_STEP_INVERSE_COMPARE | LV_SHADOW_STEP_RECHECK_RECORD,
    LV_SHADOW_STEP_REQUIRED_ALL = LV_SHADOW_STEP_REQUIRED_SHADOW |
        LV_SHADOW_STEP_REAL_APPLY | LV_SHADOW_STEP_PUBLISH
};

typedef enum lv_shadow_diff_kind {
    LV_SHADOW_DIFF_NONE = 0,
    LV_SHADOW_DIFF_BASELINE = 1, /* restored copy differs from canonical baseline */
    LV_SHADOW_DIFF_UNBOUND = 2,  /* undeclared region fingerprint changed */
    LV_SHADOW_DIFF_OBSERVED = 3, /* observed bytes inconsistent */
    LV_SHADOW_DIFF_TARGET = 4    /* isolated target/entry inconsistent */
} lv_shadow_diff_kind;

typedef struct lv_shadow_request lv_shadow_request;

/* Provider callbacks for the isolated-copy trial. The probe must never write
 * the real target; apply_forward operates on isolated_target only and reports
 * real_writes (must be 0; any non-zero fails the shadow and is a contract
 * violation). snapshot returns canonical bytes; compare returns equality and
 * the first differing offset. release frees the isolated copy/environment.
 * All callbacks are invoked outside service locks; their outputs are consumed
 * by the service and not retained after release. */
typedef struct lv_shadow_probe {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    void *ctx;
    lv_err (*isolate)(void *ctx, const lv_shadow_request *req,
                      lv_effect_blob *out_isolated_target, lv_diag *diag);
    lv_err (*apply_forward)(void *ctx, lv_effect_blob isolated_target,
                            const lv_shadow_request *req,
                            lv_effect_blob *out_observed,
                            uint64_t *out_real_writes, lv_diag *diag);
    lv_err (*snapshot)(void *ctx, lv_effect_blob target,
                       lv_effect_blob *out_canonical, lv_diag *diag);
    lv_err (*compare)(void *ctx, lv_effect_blob expected,
                      lv_effect_blob actual, uint64_t *out_equal,
                      uint64_t *out_first_diff_offset, lv_diag *diag);
    lv_err (*fingerprint_unbound)(void *ctx, const lv_shadow_request *req,
                                  lv_effect_blob *out_fingerprint,
                                  lv_diag *diag);
    lv_err (*release)(void *ctx, lv_effect_blob isolated_target, lv_diag *diag);
    uint64_t reserved;
} lv_shadow_probe;

typedef struct lv_shadow_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    uint64_t contribution_id;
    uint64_t disposal_record_id;
    uint64_t expected_record_generation; /* 0 = current; non-zero must match */
    uint64_t template_id;
    uint64_t template_version;
    uint64_t template_hash;
    uint32_t effect_kind;
    uint32_t boundary;
    const char *target_ref; /* non-empty; must match record */
    uint64_t target_ref_hash;
    uint64_t target_generation;
    uint64_t expected_version;
    lv_effect_blob canonical_input;
    lv_effect_blob baseline;      /* canonical pre-image bytes; non-empty for in-bound */
    lv_effect_blob unbound_fingerprint; /* undeclared-region fingerprint before shadow */
    lv_effect_blob read_set;
    lv_effect_blob write_set;
    uint64_t recovery_version;
    lv_mono_time now;
    lv_mono_time deadline;        /* zero = none */
    uint32_t budget_steps;
    uint32_t required_durability;
    const lv_shadow_probe *probe; /* required */
    lv_evidence evidence;
    uint64_t reserved;
} lv_shadow_request;

enum {
    LV_SHADOW_RESULT_FLAG_NONE = 0,
    LV_SHADOW_RESULT_FLAG_PASSED = 1u << 0,
    LV_SHADOW_RESULT_FLAG_REAL_WRITES_NONZERO = 1u << 1, /* contract violation; zero real writes required */
    LV_SHADOW_RESULT_FLAG_INVERSE_NOT_CALLABLE = 1u << 2,
    LV_SHADOW_RESULT_FLAG_BASELINE_MISMATCH = 1u << 3,
    LV_SHADOW_RESULT_FLAG_UNBOUND_CHANGED = 1u << 4,
    LV_SHADOW_RESULT_FLAG_STALE = 1u << 5,        /* target/version/record changed after trial */
    LV_SHADOW_RESULT_FLAG_PROBE_FAILED = 1u << 6,
    LV_SHADOW_RESULT_FLAG_RESERVED_MASK = ~0x7Fu
};

typedef struct lv_shadow_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_SHADOW_RESULT_FLAG_* */
    uint32_t passed; /* 1 iff required steps done, real_writes == 0 and all checks pass */
    uint32_t steps_done; /* LV_SHADOW_STEP_* bitmask actually completed */
    uint32_t inverse_callable; /* 1 iff trial inverse was obtained and declared callable */
    uint32_t baseline_matched; /* 1 iff canonical restored bytes equal baseline */
    uint32_t unbound_unchanged; /* 1 iff undeclared-region fingerprint unchanged */
    uint32_t first_diff_kind;  /* lv_shadow_diff_kind */
    uint64_t shadow_ref;       /* out: service-assigned non-zero on pass; bound to contribution/record/target */
    uint64_t real_writes;      /* out: real-target writes observed during shadow; MUST be 0 */
    uint64_t isolated_writes;  /* out: writes on isolated copy (informational) */
    uint64_t first_diff_offset;/* byte offset of first difference; 0 if none */
    uint64_t record_generation;/* out: record generation the shadow is bound to */
    uint64_t target_generation;
    uint64_t expected_version;
    lv_effect_blob observed;   /* observed/restored bytes evidence */
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved;
} lv_shadow_result;

/* --------------------------------------------------- contribution record */

typedef enum lv_contribution_state {
    LV_CONTRIBUTION_REGISTERED = 1, /* intent + disposal record fixed; no effect yet */
    LV_CONTRIBUTION_APPLIED = 2,    /* real effect applied; postcondition verified or residual retained */
    LV_CONTRIBUTION_UNKNOWN = 3,    /* apply/outcome unknown; responsibility retained; not completed */
    LV_CONTRIBUTION_PENDING = 4,    /* unknown/query unresolved/non-idempotent/conflict; pending */
    LV_CONTRIBUTION_UNDONE = 5,     /* in-bound inverse applied and verified */
    LV_CONTRIBUTION_COMPENSATED = 6,/* out-of-bound forward compensation applied and verified */
    LV_CONTRIBUTION_CANCELLED = 7,  /* known no effect (pre-apply cancel/NOT_PERFORMED); no obligation */
    LV_CONTRIBUTION_ISOLATED = 8    /* conflict/undecidable; isolated; no automatic disposal */
} lv_contribution_state;

enum {
    LV_CONTRIBUTION_FLAG_NONE = 0,
    LV_CONTRIBUTION_FLAG_QUERYABLE = 1u << 0,
    LV_CONTRIBUTION_FLAG_IDEMPOTENT = 1u << 1,
    LV_CONTRIBUTION_FLAG_SHARED_WRITE = 1u << 2,            /* may overlap other writes */
    LV_CONTRIBUTION_FLAG_EXCLUSIVE_RECOVERY_RIGHT = 1u << 3,/* holder may restore pre-image; required to undo shared/aliased */
    LV_CONTRIBUTION_FLAG_ALIASED = 1u << 4,                 /* an alias to the same resource exists */
    LV_CONTRIBUTION_FLAG_TRANSFERRED = 1u << 5,             /* responsibility handed over; takeover evidence kept */
    LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY = 1u << 6,  /* unresolved pending responsibility retained */
    LV_CONTRIBUTION_FLAG_RESIDUAL = 1u << 7,                /* known residual after apply/dispose; not clean */
    LV_CONTRIBUTION_FLAG_ISOLATED = 1u << 8,
    LV_CONTRIBUTION_FLAG_SHADOW_REQUIRED = 1u << 9,
    LV_CONTRIBUTION_FLAG_SHADOW_PASSED = 1u << 10,
    LV_CONTRIBUTION_FLAG_EXTERNAL_EFFECT = 1u << 11,        /* effect_kind EXTERNAL / out-of-bound */
    LV_CONTRIBUTION_FLAG_CONTEXT_LOCAL = 1u << 12,          /* AT0 in-context only; no crash guarantee */
    LV_CONTRIBUTION_FLAG_RESOLVED_COMMITTED = 1u << 13,     /* external evidence: committed */
    LV_CONTRIBUTION_FLAG_RESOLVED_ROLLED_BACK = 1u << 14,   /* external evidence: happened and compensated */
    LV_CONTRIBUTION_FLAG_RESERVED_MASK = ~0x7FFFu
};

typedef struct lv_contribution_record {
    uint32_t struct_size;
    uint32_t flags;         /* LV_CONTRIBUTION_FLAG_* */
    uint32_t state;         /* lv_contribution_state */
    uint32_t disposal_kind; /* lv_effect_disposal_kind */
    uint32_t boundary;      /* lv_effect_boundary */
    uint32_t effect_kind;   /* lv_effect_kind */
    uint32_t resolution;    /* lv_resolution: UNKNOWN/COMMITTED/ROLLED_BACK */
    uint32_t reserved0;
    uint64_t contribution_id;   /* stable; service assigned; never changes across retry/recovery/handover */
    uint64_t effect_domain_id;
    lv_cell_id domain;          /* owner execution domain/task cell (valid) */
    lv_cell_id task;            /* task cell; zero if none */
    lv_cell_id instance;        /* instance cell (valid) */
    lv_cell_id resource_owner;  /* resource owner cell; zero = domain */
    uint64_t execution_generation;
    lv_op_id op;
    uint64_t commit_ref;        /* gate ticket/commit reference; 0 if none */
    const char *target_ref;     /* affected subject/target reference; non-empty */
    uint64_t target_ref_hash;
    uint64_t target_generation;
    uint64_t expected_version;
    lv_effect_blob read_set;    /* canonical read set */
    lv_effect_blob write_set;   /* canonical write set */
    uint64_t version;           /* resource version/epoch recorded at begin */
    const lv_contribution_dep *deps; /* borrowed array; NULL if dep_count == 0 */
    uint32_t dep_count;
    uint32_t reserved1;
    lv_disposal_ref disposal;
    lv_effect_blob observable;  /* declared observable face */
    const char *responsible;    /* current responsible party; non-empty */
    uint64_t responsible_hash;
    uint64_t handover_ref;      /* takeover evidence; 0 if none */
    uint64_t shadow_ref;        /* successful shadow validation ref; 0 if none */
    const char *idempotency_scope;
    uint64_t idempotency_scope_hash;
    const char *dedup_key;
    uint64_t dedup_key_hash;
    const char *resolution_source; /* source of external evidence; NULL if none */
    uint64_t resolution_source_hash;
    lv_evidence evidence;          /* creation/registration evidence */
    lv_evidence resolution_evidence;
    lv_mono_time created_at;
    lv_mono_time updated_at;
    lv_mono_time response_deadline; /* zero = none */
    uint64_t record_generation; /* monotonic per contribution id; starts at 1; state changes append */
    uint64_t content_hash;      /* FNV-1a 64 over canonical record (codec V1); service computed */
    uint64_t reserved2;
} lv_contribution_record;

/* --------------------------------------------- per-operation disposal record */

typedef enum lv_disposal_record_state {
    LV_DISPOSAL_RECORD_REGISTERED = 1,   /* fixed before effect; no shadow yet */
    LV_DISPOSAL_RECORD_SHADOW_VALIDATED = 2, /* in-bound shadow passed; ready to apply */
    LV_DISPOSAL_RECORD_APPLIED = 3,      /* real effect observed; disposal obligation active */
    LV_DISPOSAL_RECORD_DISPOSING = 4,    /* inverse/compensation attempt persisted; outcome not yet recorded */
    LV_DISPOSAL_RECORD_DISPOSED = 5,     /* inverse/compensation verified; obligation settled */
    LV_DISPOSAL_RECORD_PENDING = 6,      /* unknown/partial/deferred/failed with residual; responsibility retained */
    LV_DISPOSAL_RECORD_CANCELLED = 7,    /* known no effect; no disposal obligation */
    LV_DISPOSAL_RECORD_ISOLATED = 8      /* conflict/isolated; no automatic disposal */
} lv_disposal_record_state;

enum {
    LV_DISPOSAL_RECORD_FLAG_NONE = 0,
    LV_DISPOSAL_RECORD_FLAG_CONTEXT_LOCAL = 1u << 0,
    LV_DISPOSAL_RECORD_FLAG_SHARED_WRITE = 1u << 1,
    LV_DISPOSAL_RECORD_FLAG_EXCLUSIVE_RECOVERY_RIGHT = 1u << 2,
    LV_DISPOSAL_RECORD_FLAG_ALIASED = 1u << 3,
    LV_DISPOSAL_RECORD_FLAG_TRANSFERRED = 1u << 4,
    LV_DISPOSAL_RECORD_FLAG_RESIDUAL = 1u << 5,
    LV_DISPOSAL_RECORD_FLAG_PENDING = 1u << 6,
    LV_DISPOSAL_RECORD_FLAG_SHADOW_REQUIRED = 1u << 7,
    LV_DISPOSAL_RECORD_FLAG_EXTERNAL_FORWARD = 1u << 8,
    LV_DISPOSAL_RECORD_FLAG_RESERVED_MASK = ~0x1FFu
};

typedef struct lv_disposal_record {
    uint32_t struct_size;
    uint32_t flags;  /* LV_DISPOSAL_RECORD_FLAG_* */
    uint32_t state;  /* lv_disposal_record_state */
    uint32_t disposal_kind;
    uint32_t boundary;
    uint32_t effect_kind;
    uint32_t queryable;
    uint32_t idempotent;
    uint64_t record_id;          /* service assigned; stable */
    uint64_t record_generation;  /* monotonic per record id; starts at 1 */
    uint64_t contribution_id;
    uint64_t effect_domain_id;
    lv_op_id op;
    lv_cell_id domain;
    lv_cell_id task;
    lv_cell_id instance;
    uint64_t execution_generation;
    uint64_t template_id;
    uint64_t template_version;
    uint64_t template_hash;
    lv_disposal_entry entry;     /* persisted independent entry identity */
    const char *target_ref;      /* non-empty */
    uint64_t target_ref_hash;
    uint64_t target_generation;
    uint64_t expected_version;
    lv_effect_blob baseline;     /* canonical byte pre-image for in-bound inverse */
    lv_effect_blob compensation; /* forward compensation parameters for out-of-bound */
    lv_effect_blob canonical_input;
    uint64_t recovery_version;
    const char *responsible;
    uint64_t responsible_hash;
    const char *idempotency_scope;
    uint64_t idempotency_scope_hash;
    const char *dedup_key;
    uint64_t dedup_key_hash;
    uint64_t shadow_ref;
    lv_evidence shadow_evidence;
    uint64_t handover_ref;
    lv_evidence disposal_evidence; /* last disposal/refusal evidence */
    lv_mono_time created_at;
    lv_mono_time updated_at;
    lv_mono_time response_deadline;
    uint64_t content_hash;       /* FNV-1a 64 over canonical record (codec V1) */
    uint64_t reserved2;
} lv_disposal_record;

/* --------------------------------------------------- independence evidence */

typedef enum lv_effect_equivalence_scale {
    LV_EQUIV_CANONICAL_BYTES = 1,   /* full canonical byte sequence under the same version */
    LV_EQUIV_NORMALIZED_STATE = 2,  /* declared deterministic normalization only */
    LV_EQUIV_DECLARED_SET = 3,      /* named declarations and effective relations; order-insensitive */
    LV_EQUIV_OBSERVABLE = 4         /* contract-allowed tests/operations; never hides public identity/audit */
} lv_effect_equivalence_scale;

typedef enum lv_effect_independence_status {
    LV_INDEPENDENCE_UNKNOWN = 0,    /* not established */
    LV_INDEPENDENCE_PROVEN = 1,     /* all mandatory conditions proven at the declared scale */
    LV_INDEPENDENCE_NOT_PROVEN = 2, /* tested and not established; M5 must not use independent undo */
    LV_INDEPENDENCE_CONFLICT = 3    /* evidence contradicts itself/shared write without exclusive right */
} lv_effect_independence_status;

enum {
    LV_INDEPENDENCE_FLAG_NONE = 0,
    LV_INDEPENDENCE_FLAG_ALIAS = 1u << 0,               /* alias to same resource detected */
    LV_INDEPENDENCE_FLAG_SHARED_WRITE = 1u << 1,        /* shared/overlapping write exists */
    LV_INDEPENDENCE_FLAG_EXCLUSIVE_RECOVERY = 1u << 2,  /* one side holds exclusive recovery right */
    LV_INDEPENDENCE_FLAG_FORWARD_COMMUTATIVE = 1u << 3, /* A after B == B after A observationally */
    LV_INDEPENDENCE_FLAG_INVERSE_A_VALID_AFTER_B = 1u << 4,
    LV_INDEPENDENCE_FLAG_INVERSE_B_VALID_AFTER_A = 1u << 5,
    LV_INDEPENDENCE_FLAG_UNDO_A_AFTER_B_EQUALS_B = 1u << 6, /* U(G(F(s))) ~= G(s) */
    LV_INDEPENDENCE_FLAG_UNDO_B_AFTER_A_EQUALS_A = 1u << 7,
    LV_INDEPENDENCE_FLAG_LOCAL_RESULTS_UNCHANGED = 1u << 8,
    LV_INDEPENDENCE_FLAG_RESERVED_MASK = ~0x1FFu
};

enum {
    LV_INDEPENDENCE_TEST_FORWARD_COMMUTE = 1u << 0,
    LV_INDEPENDENCE_TEST_INVERSE_A_VALID = 1u << 1,
    LV_INDEPENDENCE_TEST_INVERSE_B_VALID = 1u << 2,
    LV_INDEPENDENCE_TEST_UNDO_A_AFTER_B = 1u << 3,
    LV_INDEPENDENCE_TEST_UNDO_B_AFTER_A = 1u << 4,
    LV_INDEPENDENCE_TEST_ALIAS = 1u << 5,
    LV_INDEPENDENCE_TEST_SHARED_WRITE = 1u << 6,
    LV_INDEPENDENCE_TEST_OBSERVABLE_EQUIV = 1u << 7,
    LV_INDEPENDENCE_TEST_LOCAL_RESULTS = 1u << 8,
    LV_INDEPENDENCE_TEST_REQUIRED = LV_INDEPENDENCE_TEST_FORWARD_COMMUTE |
        LV_INDEPENDENCE_TEST_INVERSE_A_VALID | LV_INDEPENDENCE_TEST_INVERSE_B_VALID |
        LV_INDEPENDENCE_TEST_UNDO_A_AFTER_B | LV_INDEPENDENCE_TEST_UNDO_B_AFTER_A |
        LV_INDEPENDENCE_TEST_ALIAS | LV_INDEPENDENCE_TEST_SHARED_WRITE
};

/* Independence evidence for contributions A and B (D13 8.5 Proposition 4 and
 * counterexamples). PROVEN is a claim about the declared scale and executed
 * tests: both are applicable from the same legal initial state, each inverse
 * stays valid after the other contribution, the forward operations and the
 * undo-after-other compositions are observationally equivalent, and no
 * shared write without exclusive recovery right or alias violates the
 * conditions. It is evidence, not an authorization. M5 decides whether to use
 * the independent-undo optimization and defaults to refuse/isolate when
 * PROVEN is absent. shared_write/exclusive_recovery_right/alias flags are
 * readable by M5 policy directly. */
typedef struct lv_independence_evidence {
    uint32_t struct_size;
    uint32_t flags;   /* LV_INDEPENDENCE_FLAG_* */
    uint32_t scale;   /* lv_effect_equivalence_scale */
    uint32_t status;  /* lv_effect_independence_status */
    uint64_t evidence_id; /* out: service assigned; 0 on input */
    uint64_t content_hash;/* out: FNV-1a 64 of canonical evidence */
    lv_contribution_ref a;
    lv_contribution_ref b;
    uint64_t shared_write;            /* 0/1 */
    uint64_t exclusive_recovery_right;/* 0/1 */
    uint64_t alias_detected;          /* 0/1 */
    uint64_t forward_commutative;     /* 0/1 */
    uint64_t inverse_a_valid_after_b; /* 0/1 */
    uint64_t inverse_b_valid_after_a; /* 0/1 */
    uint64_t undo_a_after_b_equals_b; /* 0/1 */
    uint64_t undo_b_after_a_equals_a; /* 0/1 */
    uint64_t local_results_unchanged; /* 0/1 */
    uint32_t tests_run;               /* LV_INDEPENDENCE_TEST_* bitmask */
    uint32_t reserved0;
    uint64_t first_diff_a;            /* offset/evidence ref for A mismatch; 0 if none */
    uint64_t first_diff_b;
    lv_mono_time observed_at;
    uint64_t observed_boot_generation;
    const char *observer;             /* non-empty observer identity */
    uint64_t observer_hash;
    const char *basis_ref;            /* optional evidence/query basis reference */
    lv_evidence evidence;
    uint64_t reserved1;
} lv_independence_evidence;

/* ------------------------------------------------------- operation flows */

enum {
    LV_EFFECT_BEGIN_FLAG_NONE = 0,
    LV_EFFECT_BEGIN_FLAG_SHARED_WRITE = 1u << 0,
    LV_EFFECT_BEGIN_FLAG_EXCLUSIVE_RECOVERY_RIGHT = 1u << 1,
    LV_EFFECT_BEGIN_FLAG_ALIASED = 1u << 2,
    LV_EFFECT_BEGIN_FLAG_CONTEXT_LOCAL = 1u << 3, /* AT0 in-thread only; no crash guarantee */
    LV_EFFECT_BEGIN_FLAG_RESERVED_MASK = ~0x0Fu
};

typedef struct lv_effect_begin_request {
    uint32_t struct_size;
    uint32_t flags; /* LV_EFFECT_BEGIN_FLAG_* */
    uint64_t effect_domain_id; /* existing OPEN domain */
    lv_cell_id domain;         /* owner/task cell; must match domain */
    lv_cell_id task;
    lv_cell_id instance;
    lv_cell_id resource_owner; /* zero = domain */
    uint64_t execution_generation;
    lv_op_id op;
    uint64_t commit_ref;
    uint64_t template_id;
    uint64_t template_version;
    const char *target_ref;    /* non-empty */
    uint64_t target_generation;
    uint64_t expected_version;
    lv_effect_blob baseline;   /* required for IN_BOUND inverse; canonical bytes; empty for OUT_OF_BOUND */
    lv_effect_blob compensation; /* required for OUT_OF_BOUND; compensation parameters */
    lv_effect_blob canonical_input; /* same canonical input applied on real target and shadow */
    const lv_contribution_dep *deps; /* optional; dep_count <= LVMPS_EFFECT_MAX_DEPS */
    uint32_t dep_count;
    uint32_t reserved0;
    lv_effect_blob read_set;
    lv_effect_blob write_set;
    lv_effect_blob observable;
    uint64_t version;
    uint64_t recovery_version; /* non-zero recovery/format version */
    const char *responsible;   /* non-empty */
    const char *idempotency_scope; /* required if template idempotent */
    const char *dedup_key;         /* required if template idempotent */
    uint32_t required_durability;  /* lv_at_level */
    uint32_t reserved1;
    lv_mono_time response_deadline; /* zero = none */
    lv_mono_time now;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_effect_begin_request;

typedef struct lv_effect_begin_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_EFFECT_BEGIN_RESULT_FLAG_* */
    uint32_t state; /* lv_contribution_state (REGISTERED) or 0 on failure */
    uint32_t record_state; /* lv_disposal_record_state (REGISTERED) or 0 */
    uint64_t contribution_id;
    uint64_t disposal_record_id;
    uint64_t record_generation;
    uint64_t effect_domain_id;
    lv_disposal_ref disposal;
    uint64_t persisted; /* 1 iff intent + disposal record durable at required durability */
    uint32_t achieved_durability;
    uint32_t reserved;
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved2;
} lv_effect_begin_result;

enum {
    LV_EFFECT_BEGIN_RESULT_FLAG_NONE = 0,
    LV_EFFECT_BEGIN_RESULT_FLAG_IDEMPOTENT = 1u << 0, /* same op/content returned existing record */
    LV_EFFECT_BEGIN_RESULT_FLAG_UNPERSISTED = 1u << 1,/* diagnostic only; no usable ids */
    LV_EFFECT_BEGIN_RESULT_FLAG_RESERVED_MASK = ~3u
};

enum {
    LV_EFFECT_APPLY_FLAG_NONE = 0,
    LV_EFFECT_APPLY_FLAG_RESIDUAL = 1u << 0,        /* residual observed; not clean */
    LV_EFFECT_APPLY_FLAG_POSTCONDITION_FAILED = 1u << 1,
    LV_EFFECT_APPLY_FLAG_NO_EFFECT_KNOWN = 1u << 2, /* NOT_PERFORMED with evidence known no effect */
    LV_EFFECT_APPLY_FLAG_RESERVED_MASK = ~7u
};

typedef struct lv_effect_apply_request {
    uint32_t struct_size;
    uint32_t flags; /* LV_EFFECT_APPLY_FLAG_* */
    uint64_t contribution_id;
    uint64_t disposal_record_id;
    uint64_t expected_record_generation; /* 0 = current */
    lv_op_id op;              /* must match contribution op */
    uint64_t commit_ref;      /* gate ticket/commit reference; may be 0 */
    uint32_t outcome;         /* lv_finish_outcome (gate.h) */
    uint32_t postcondition;   /* lv_effect_postcondition */
    uint64_t shadow_ref;      /* required for IN_BOUND; must match recorded shadow */
    lv_effect_blob observed;  /* observed post-state / residual evidence */
    lv_effect_blob residual;  /* residual description; may be empty */
    lv_mono_time now;
    uint32_t required_durability; /* lv_at_level */
    uint32_t reserved0;
    lv_evidence evidence;
    uint64_t reserved1;
} lv_effect_apply_request;

typedef struct lv_effect_apply_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_EFFECT_APPLY_RESULT_FLAG_* */
    uint32_t state; /* resulting lv_contribution_state */
    uint32_t record_state; /* resulting lv_disposal_record_state */
    uint64_t contribution_id;
    uint64_t disposal_record_id;
    uint64_t record_generation;
    uint64_t shadow_ref;
    uint64_t persisted;
    uint32_t achieved_durability;
    uint32_t reserved;
    lv_effect_blob observed;
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved2;
} lv_effect_apply_result;

enum {
    LV_EFFECT_APPLY_RESULT_FLAG_NONE = 0,
    LV_EFFECT_APPLY_RESULT_FLAG_IDEMPOTENT = 1u << 0,
    LV_EFFECT_APPLY_RESULT_FLAG_RESIDUAL = 1u << 1,
    LV_EFFECT_APPLY_RESULT_FLAG_UNKNOWN = 1u << 2,     /* outcome unknown; responsibility retained */
    LV_EFFECT_APPLY_RESULT_FLAG_CANCELLED = 1u << 3,   /* known no effect */
    LV_EFFECT_APPLY_RESULT_FLAG_UNPERSISTED = 1u << 4, /* real effect may exist; not durably recorded */
    LV_EFFECT_APPLY_RESULT_FLAG_RESERVED_MASK = ~0x1Fu
};

typedef struct lv_effect_dispose_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t contribution_id;
    uint64_t disposal_record_id; /* 0 = resolve from contribution; non-zero must match */
    lv_op_id op;                 /* must match contribution op */
    uint64_t expected_record_generation; /* 0 = current; CAS guard */
    uint64_t requester_id_hash;  /* non-zero requester identity */
    lv_cell_id requester;        /* optional */
    lv_evidence evidence;
    lv_mono_time now;
    lv_mono_time deadline;       /* 0 -> record response_deadline; non-zero must be same boot */
    uint32_t required_durability;/* lv_at_level */
    uint32_t reserved;
    uint64_t reserved2;
} lv_effect_dispose_request;

enum {
    LV_EFFECT_DISPOSE_RESULT_FLAG_NONE = 0,
    LV_EFFECT_DISPOSE_RESULT_FLAG_ALREADY_DONE = 1u << 0,
    LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED = 1u << 1,
    LV_EFFECT_DISPOSE_RESULT_FLAG_SKIPPED = 1u << 2,
    LV_EFFECT_DISPOSE_RESULT_FLAG_RESIDUAL = 1u << 3,
    LV_EFFECT_DISPOSE_RESULT_FLAG_UNKNOWN = 1u << 4,
    LV_EFFECT_DISPOSE_RESULT_FLAG_PENDING_RETAINED = 1u << 5,
    LV_EFFECT_DISPOSE_RESULT_FLAG_SHARED_WRITE_BLOCKED = 1u << 6,
    LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_RESPONSIBLE = 1u << 7,
    LV_EFFECT_DISPOSE_RESULT_FLAG_ISOLATED_DOMAIN = 1u << 8,
    LV_EFFECT_DISPOSE_RESULT_FLAG_DEADLINE_EXPIRED = 1u << 9,
    LV_EFFECT_DISPOSE_RESULT_FLAG_ENTRY_UNAVAILABLE = 1u << 10,
    LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_PERSISTED = 1u << 11,
    LV_EFFECT_DISPOSE_RESULT_FLAG_VERIFIED = 1u << 12,
    LV_EFFECT_DISPOSE_RESULT_FLAG_EXTERNAL_FORWARD = 1u << 13,
    LV_EFFECT_DISPOSE_RESULT_FLAG_RESERVED_MASK = ~0x3FFFu
};

typedef struct lv_effect_dispose_result {
    uint32_t struct_size;
    uint32_t flags;   /* LV_EFFECT_DISPOSE_RESULT_FLAG_* */
    uint32_t outcome; /* lv_effect_dispose_outcome */
    uint32_t state;   /* resulting lv_contribution_state */
    uint32_t record_state; /* resulting lv_disposal_record_state */
    uint32_t attempts;     /* attempts executed (0 if refused before entry call) */
    uint32_t postcondition;/* lv_effect_postcondition */
    uint32_t residual;     /* 1 iff residual retained */
    uint64_t contribution_id;
    uint64_t disposal_record_id;
    uint64_t record_generation;
    uint64_t template_id;
    uint64_t template_version;
    uint64_t template_hash;
    uint64_t requester_id_hash;
    lv_mono_time deadline;
    lv_effect_blob observed;
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved;
} lv_effect_dispose_result;

/* Batch external resolution (backfill). Mirrors recovery backfill: validate the
 * whole batch before any change; consistent duplicate idempotent; conflicting
 * resolution/evidence isolated with prior resolution preserved; UNKNOWN
 * rejected. See header rules. */
typedef struct lv_effect_resolution {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t contribution_id;
    uint64_t disposal_record_id; /* 0 = resolve from contribution */
    lv_op_id op;
    uint64_t execution_generation;
    uint32_t resolution; /* COMMITTED or ROLLED_BACK (lv_resolution); UNKNOWN rejected */
    uint32_t reserved0;
    const char *target_ref; /* optional; if non-empty must match contribution target */
    uint64_t expected_version; /* if non-zero must match contribution expected_version */
    const char *source;     /* non-empty evidence source */
    lv_evidence evidence;   /* non-empty; source evidence */
    uint64_t reserved1;
} lv_effect_resolution;

typedef struct lv_effect_resolve_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_EFFECT_RESOLVE_RESULT_FLAG_* */
    uint32_t accepted;
    uint32_t idempotent;
    uint32_t conflicted;
    uint32_t reserved;
    uint64_t first_conflict_contribution;
    lv_diag diag;
    uint64_t reserved2;
} lv_effect_resolve_result;

enum {
    LV_EFFECT_RESOLVE_RESULT_FLAG_NONE = 0,
    LV_EFFECT_RESOLVE_RESULT_FLAG_CONFLICT_ISOLATED = 1u << 0,
    LV_EFFECT_RESOLVE_RESULT_FLAG_RESERVED_MASK = ~1u
};

/* Pending export filter. Output items follow lv_pending_item (recovery.h) and
 * are borrowed from service storage until the next call/close. */
typedef struct lv_effect_pending_filter {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t domain_id; /* 0 = all domains */
    lv_cell_id task;    /* zero = any */
    lv_op_id op;        /* zero = any */
    uint32_t states;    /* bitmask of LV_CONTRIBUTION_* to include; 0 = unresolved set */
    uint32_t reserved;
} lv_effect_pending_filter;

/* ---------------------------------------------------------- service API */

typedef struct lv_effects lv_effects;

typedef struct lv_effects_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;             /* required */
    const lv_store_ops *store;   /* optional; NULL allows AT0 context-local only */
    lv_store *store_handle;      /* required when store != NULL */
    const lv_faults_ops *faults; /* required: kernel fault facts are always recorded */
    lv_faults *faults_handle;    /* required */
    uint64_t writer_id;          /* non-zero journal writer id */
    uint32_t max_templates;      /* >= 1 */
    uint32_t max_domains;        /* >= 1 */
    uint32_t max_contributions;  /* >= 1 */
    uint32_t max_disposal_records; /* >= 1 */
    uint32_t max_evidence;       /* >= 1 */
    uint32_t default_required_durability; /* lv_at_level used when caller passes 0? 0 means invalid; no implicit default */
    uint32_t default_timeout_ns; /* 0 = none; default response deadline offset from now when request deadline is zero */
    uint32_t reserved;
    lv_err (*clock)(void *ctx, lv_mono_time *out); /* required */
    void *clock_ctx;
    uint64_t reserved2;
} lv_effects_config;

typedef struct lv_effect_stats {
    uint64_t templates;
    uint64_t domains;
    uint64_t contributions;
    uint64_t disposal_records;
    uint64_t evidence;
    uint64_t begins;
    uint64_t begins_idempotent;
    uint64_t applies;
    uint64_t shadows;
    uint64_t shadows_failed;
    uint64_t disposes;
    uint64_t undones;
    uint64_t compensations;
    uint64_t refusals;
    uint64_t pending;
    uint64_t resolutions;
    uint64_t transfers;
    uint64_t faults_emitted;
} lv_effect_stats;

typedef struct lv_effect_ops {
    uint32_t api_version; /* LVMPS_EFFECT_API_VERSION */
    uint32_t struct_size;
    void *ctx;

    lv_err (*open)(void *ctx, const lv_effects_config *cfg,
                   lv_effects **out, lv_diag *diag);
    lv_err (*close)(lv_effects *effects, lv_diag *diag);

    /* Disposal templates (registration before effect). */
    lv_err (*register_template)(lv_effects *effects,
                                const lv_disposal_template_reg *reg,
                                lv_disposal_template *out, lv_diag *diag);
    lv_err (*get_template)(const lv_effects *effects, uint64_t template_id,
                           uint64_t template_version,
                           lv_disposal_template *out, lv_diag *diag);
    lv_err (*list_templates)(const lv_effects *effects, uint32_t disposal_kind,
                             lv_disposal_template *out, uint32_t cap,
                             uint32_t *out_count, lv_diag *diag);

    /* Effect domains. create_domain returns the new domain; get by id;
     * close_domain closes (pending retained); transfer_responsibility hands
     * pending/effect responsibility over with confirmed acceptance. */
    lv_err (*create_domain)(lv_effects *effects,
                            const lv_effect_domain_spec *spec,
                            lv_effect_domain *out, lv_diag *diag);
    lv_err (*get_domain)(const lv_effects *effects, uint64_t domain_id,
                         lv_effect_domain *out, lv_diag *diag);
    lv_err (*close_domain)(lv_effects *effects,
                           const lv_effect_domain_close *request,
                           lv_effect_domain *out, lv_diag *diag);
    lv_err (*transfer_responsibility)(lv_effects *effects,
                                      const lv_effect_transfer *request,
                                      lv_effect_transfer_result *out,
                                      lv_diag *diag);

    /* Register intent + per-operation disposal record (persisted before any
     * effect). Returns stable contribution/disposal ids; failure -> no usable
     * ids and no apply permitted. */
    lv_err (*begin_operation)(lv_effects *effects,
                              const lv_effect_begin_request *request,
                              lv_effect_begin_result *out, lv_diag *diag);

    /* Shadow validation of an in-bound inverse (nine-step, zero real writes).
     * Result prefix is written into *result; shadow_ref is stored in the
     * records. */
    lv_err (*shadow_validate)(lv_effects *effects,
                              const lv_shadow_request *request,
                              lv_shadow_result *result, lv_diag *diag);

    /* Record the real effect outcome exactly once (postcondition/residual
     * retained). IN_BOUND requires a passing shadow bound to this
     * contribution/target/version. */
    lv_err (*apply_effect)(lv_effects *effects,
                           const lv_effect_apply_request *request,
                           lv_effect_apply_result *out, lv_diag *diag);

    /* Execute inverse/compensation (or refuse with zero execution). Only a
     * known APPLIED (or resolved COMMITTED) contribution can be disposed;
     * UNKNOWN/PENDING/ISOLATED/shared-without-exclusive are refused. */
    lv_err (*dispose)(lv_effects *effects,
                      const lv_effect_dispose_request *request,
                      lv_effect_dispose_result *out, lv_diag *diag);

    /* Batch external evidence backfill (COMMITTED/ROLLED_BACK). */
    lv_err (*resolve)(lv_effects *effects,
                      const lv_effect_resolution *records, uint32_t count,
                      lv_effect_resolve_result *out, lv_diag *diag);

    /* Query contributions and disposal records. Returned pointers are
     * service-owned until the next call/close. */
    lv_err (*get_contribution)(const lv_effects *effects,
                               uint64_t contribution_id,
                               lv_contribution_record *out, lv_diag *diag);
    lv_err (*list_contributions)(const lv_effects *effects,
                                 uint64_t effect_domain_id, uint32_t state,
                                 lv_contribution_record *out, uint32_t cap,
                                 uint32_t *out_count, lv_diag *diag);
    lv_err (*get_disposal_record)(const lv_effects *effects,
                                  uint64_t record_id,
                                  lv_disposal_record *out, lv_diag *diag);
    lv_err (*list_disposal_records)(const lv_effects *effects,
                                    uint64_t effect_domain_id, uint32_t state,
                                    lv_disposal_record *out, uint32_t cap,
                                    uint32_t *out_count, lv_diag *diag);

    /* Independence evidence storage (M5 may use it; evidence is not an
     * authorization). */
    lv_err (*put_independence_evidence)(lv_effects *effects,
                                        const lv_independence_evidence *evidence,
                                        lv_independence_evidence *out,
                                        lv_diag *diag);
    lv_err (*get_independence_evidence)(const lv_effects *effects,
                                        uint64_t evidence_id,
                                        lv_independence_evidence *out,
                                        lv_diag *diag);
    lv_err (*list_independence_evidence)(const lv_effects *effects,
                                         uint64_t contribution_id,
                                         lv_independence_evidence *out,
                                         uint32_t cap, uint32_t *out_count,
                                         lv_diag *diag);

    /* Export unresolved/pending contributions as lv_pending_item entries for
     * recovery/pending ledger. Never marks them done; skipped/pending items
     * remain pending. */
    lv_err (*export_pending)(const lv_effects *effects,
                             const lv_effect_pending_filter *filter,
                             lv_pending_item *out, uint32_t cap,
                             uint32_t *out_count, lv_diag *diag);

    lv_err (*stats)(const lv_effects *effects, lv_effect_stats *out,
                    lv_diag *diag);
} lv_effect_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_EFFECT_H */

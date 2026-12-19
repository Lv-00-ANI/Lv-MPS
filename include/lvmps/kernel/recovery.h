/* lv-MPS v1.11 public contract: recovery orchestration, pending ledger,
 * reconciliation and responsibility handover.
 *
 * Layer: kernel (kernel plugin kplug.recovery; provider exports
 * LVMPS_RECOVERY_OPS_SYMBOL; consumed by the control/meta host, kplug.outbox,
 * kplug.effects and M6c meta-process rebuild). Maturity: M6b contract (pending
 * lead freeze). Not part of the user plugin ABI.
 *
 * D13 v1.11 10.4/10.6/12.1-12.5 and P-013 D7. Recovery is ORCHESTRATION only:
 * it confirms the domain/instance generation and that old writers are fenced,
 * verifies structure history/anchors/key bindings, rebuilds long-term material
 * from authoritative inputs, reconciles unfinished operations/pending entries
 * through read-only probes, settles or hands over responsibility and produces
 * a report. It NEVER guesses business outcomes, never executes or replays the
 * original operation, never acquires execution rights, never grants or
 * resurrects short-lived task authorizations, never changes kernel bindings
 * (kernel update is the M6c path) and never deletes evidence.
 *
 * Scope boundaries (interfaces owned elsewhere):
 *   - slots/handover/lifecycle state machines and their residual/cleanup
 *     ledgers: M3 (kernel/handover.h, lifecycle.h). Recovery reads the
 *     caller-supplied residual/pending records and may transfer the
 *     responsibility for pending/unknown effects; it does not drive slot or
 *     lifecycle phases. M3 records use opaque residual/cleanup references
 *     (lv_handover_info.cleanup_ref/residual_items; lv_lifecycle_event
 *     cleanup_ref/residual_items and cell/op/evidence); the caller converts
 *     them into lv_pending_item entries for recovery. recovery.h never includes
 *     or drives M3 handover/lifecycle headers.
 *   - control generation, old-writer fencing and meta-process rebuild: M6c
 *     (kplug.control/host). Recovery requires a successful fence as an input
 *     precondition (new_control_generation > old_control_generation plus
 *     non-empty isolation evidence); it never fences writers itself. If old
 *     writers are not isolated, recovery refuses to start.
 *   - outbox state machine / external send adapter: M6a (kplug.outbox).
 *     Recovery consumes pending/unknown outbox entries supplied by the caller
 *     (or found in the recovery ledger) and uses read-only probe providers;
 *     it never sends, retries blindly or marks unknown as done.
 *   - storage primitives, type snapshot storage and binding persistence:
 *     kernel/store.h; type snapshot import/re-export: kernel/type.h (M2);
 *     git history/anchors: kernel/git.h; artifact/image verification:
 *     kernel/artifact.h. Recovery calls those services; it does not duplicate
 *     them.
 *
 * Recovery steps (D13 12.3, architecture 11.3), all fail-closed:
 *   1. precondition: domain id, execution generation, old/new control
 *      generations and isolation evidence are valid; new_control_generation >
 *      old_control_generation; old writers are fenced. Otherwise refuse
 *      (recovery.writers_not_isolated), no state change.
 *   2. structure history: the anchor commit exists, optional previous_commit
 *      is an ancestor of it (history prefix direction), and the segment chain
 *      passed by the caller is verified through kernel/git.h
 *      (lvmps_git_verify_segment_chain when anchors are supplied). Broken
 *      history/prefix -> reject (recovery.history).
 *   3. authoritative inputs and key bindings: the type snapshot at the anchor
 *      (explicit generation + snapshot_hash) is loaded from the store, its
 *      container/hashes are checked, it is imported into the type system with
 *      VERIFY_ONLY first and then applied atomically; the re-exported canonical
 *      bytes must equal the authoritative bytes. A mismatch isolates the
 *      disputed material (recovery.snapshot_mismatch), reports the first
 *      differing byte offset and blocks affected work; it never silently
 *      chooses one version. Missing snapshot/registration -> blocked
 *      (recovery.authority_missing), never rebuilt from cache or log.
 *      Key bindings are read from the structure plane AT THE SAME ANCHOR
 *      (store.get_binding/list_bindings with structure_commit =
 *      anchor.structure_commit, never silently from a newer head) and
 *      validated through kernel/binding.h; the restored generation/content
 *      hash is recorded so the same binding is restored: 
 *        AUTH_BINDING   missing/expired/revoked/corrupt -> fail closed
 *                       (blocked; never falls back to default authorization);
 *                       an explicit "use kernel default" is an ordinary ACTIVE
 *                       record and is restored as-is;
 *        DISPOSAL_BINDING missing/unavailable/corrupt -> kernel default
 *                       disposition is used AND the report records
 *                       "default disposition" (never "no fault"/"completed");
 *        MODE_GRANT     restored only as the same grant; missing -> restricted
 *                       default only (never an auto-upgrade); corrupt/foreign
 *                       -> fail closed for unrestricted work; no silent mode
 *                       change;
 *        TYPE_BINDING   missing/mismatched/foreign pin -> block affected
 *                       instances/operations (never run untyped or default-pass).
 *      Recovery never upgrades mode, authorization or bindings.
 *   4. instance classification (meta-process rebuild integration): each
 *      instance is ALIVE (its execution context survives; keep its local
 *      views/authorizations; do not restart it and do not re-issue exclusive
 *      rights), LOST (rebuild long-term material from snapshot + registration;
 *      it must obtain NEW authorization through the normal gate path before
 *      any work resumes) or UNVERIFIABLE (no exclusive rights may be issued;
 *      keep blocked/pending). An instance's registration fact is read from the
 *      structure plane (object namespace "instances", anchored at
 *      structure_commit) and its SHA-256 digest must match the supplied
 *      registration_digest; missing/mismatch -> instance blocked
 *      (recovery.registration_missing / recovery.registration_mismatch). For
 *      LOST instances the pinned ProgramImage artifacts must verify through
 *      kernel/artifact.h before the instance is reported rebuilt; missing
 *      artifact service -> blocked (recovery.artifact_unavailable).
 *   5. long-term material / cache comparison (MPS-14). Rebuilt canonical
 *      material bytes are supplied per cache key (lv_recovery_material) by the
 *      type/check-view rebuild path from the authoritative snapshot +
 *      registration. Mode NORMAL_MIGRATION (original domain alive): the cache
 *      entry is REQUIRED and must be present and byte-identical to the rebuilt
 *      material; missing -> withdraw (recovery.cache_required), mismatch ->
 *      isolate + first diff (recovery.cache_mismatch). Mode CRASH_REBUILD
 *      (original domain died): cache is never authority; rebuilt material comes
 *      from the snapshot + registration only; if a cache entry exists it is
 *      compared (mismatch -> isolate + first diff); if it is absent it is
 *      rebuilt and the report records cache_missing (never "compared"); a
 *      missing cache entry is never fabricated as the old version. Temporary
 *      task authorizations, leases and grants are NEVER read from cache/log
 *      and never resurrected; task restart always requires new authorization.
 *      The cache bytes are compared directly; the first differing offset is
 *      reported (recovery.material_mismatch / recovery.cache_mismatch).
 *   6. pending / unfinished operations: the pending ledger (journal records of
 *      kind PENDING/CLOSEOUT/RECONCILE, plus caller-supplied pending items from
 *      outbox/effects) is loaded and merged by op id (identical duplicates are
 *      idempotent; conflicting duplicates are isolated and reported). Each
 *      pending item is classified by the 2x2 decision table (queryable /
 *      idempotent):
 *        queryable + idempotent      -> query first; confirmed not-happened or
 *                                       completed per evidence; partial ->
 *                                       pending; never "query failed = not done";
 *        queryable + non-idempotent  -> query; only explicit evidence permits
 *                                       roll-forward/rollback; otherwise pending;
 *        not queryable + idempotent  -> replay only within an idempotency
 *                                       scope with a valid dedup key and only
 *                                       after NEW authorization (the recovery
 *                                       orchestrator never replays; it records
 *                                       the next step/responsible);
 *        not queryable + non-idempotent -> pending; default is skip + report
 *                                       of inconsistency or external handover;
 *                                       "skipped" is NOT completed.
 *      Probes are read-only: they must not modify the recovered log or acquire
 *      the original operation's execution rights (contract on providers). A
 *      queryable-but-unreachable probe is temporary evidence absence, not
 *      "permanently unqueryable"; it remains pending. Probe outcomes are
 *      NOT_HAPPENED, COMPLETED, PARTIAL, INDETERMINATE or EVIDENCE_UNAVAILABLE;
 *      none of them is folded into success. External resolution values are
 *      unknown / committed / rolled_back; a rolled_back / compensated result is
 *      never recorded as "the original action never happened".
 *   7. structure-vs-log reconciliation: findings are reported for (a) intent
 *      without a matching structure commit (verify via transaction id; never
 *      infer "not executed" from a missing declaration alone), (b) commit
 *      without a result record (verify ownership/write-set/content; record the
 *      result without re-committing), (c) result referencing a missing version
 *      or segment (retain dangling reference and affected scope; block related
 *      writes; recover anchor or hand over), and (d) both present with digest
 *      mismatch (isolate the disputed version; compare serialization
 *      version/source before roll-forward/compensation). These are reported as
 *      reconciliation findings and resolved only by evidence/authorized action;
 *      recovery does not create structure commits.
 *   8. responsibility and report: settle confirmed items, persist the updated
 *      pending ledger durably (journal; required_durability), transfer
 *      responsibility where requested, and produce a RecoveryReport
 *      (confirmed / pending / residual / skipped / refused, next responsible,
 *      evidence). Recovery completion is reported ONLY when the state is
 *      COMPLETE: all bindings usable, no unresolved pending, no residual, no
 *      refused/blocked item. Unresolved or skipped items never yield success;
 *      operations requiring a durability level are refused until recovery
 *      completes. If the ledger cannot be persisted at the required
 *      durability, recovery fails closed (never reports completion while a
 *      resolution is unpersisted).
 *
 * Responsibility handover (lv_recovery_transfer): moves pending/unknown-effect
 * responsibility for a scope from the old responsible party/control generation
 * to a new one. It requires a strictly newer control generation, receiver
 * acceptance evidence, and transfers only pending responsibility - not task
 * authorization, resource ownership, effect ownership or kernel bindings. The
 * old party loses write/settle rights for transferred items once committed;
 * the handover record retains takeover evidence and each transferred item's
 * handover reference. Unconfirmed acceptance is never success. Failure to
 * persist leaves the old responsibility and items in place.
 *
 * Error mapping (status/reason + stable diag.detail tokens):
 *   bad args/struct_size/flags/reserved, invalid mode/state   -> LV_E_INTERNAL
 *                                                (recovery.args)
 *   old writers not isolated / control generation not newer   -> LV_E_NOT_READY
 *                                                / NOT_READY
 *                                                (recovery.writers_not_isolated)
 *   structure history broken / previous not an ancestor /
 *     segment chain invalid                     -> LV_E_TYPE_MISMATCH /
 *                                                VERSION_MISMATCH (recovery.history)
 *   missing authoritative snapshot/registration -> LV_E_NOT_READY /
 *                                                MISSING_COVERAGE
 *                                                (recovery.authority_missing)
 *   snapshot missing at anchor                  -> LV_E_STALE_HANDLE
 *                                                (store.snapshot_missing)
 *   snapshot re-export differs from anchor      -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH
 *                                                (recovery.snapshot_mismatch;
 *                                                 report.first_diff_offset)
 *   registration object missing / digest differs -> LV_E_NOT_READY
 *                                                (recovery.registration_missing)
 *                                                / LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH
 *                                                (recovery.registration_mismatch)
 *   auth binding absent/corrupt/expired/revoked -> LV_E_NOT_READY /
 *                                                AUTH_MISSING
 *                                                (recovery.auth_binding;
 *                                                 binding.absent/corrupt/...)
 *   disposal binding absent/unusable            -> not an error by itself:
 *                                                default disposition is used
 *                                                and reported
 *                                                (recovery.disposal_default)
 *   mode grant absent (restricted only)         -> not an error: restricted
 *                                                default, no upgrade
 *                                                (recovery.mode_restricted);
 *                                                corrupt/foreign mode ->
 *                                                LV_E_NOT_READY /
 *                                                MODE_VIOLATION
 *                                                (recovery.mode_invalid)
 *   type binding missing/mismatch               -> LV_E_NOT_READY /
 *                                                MISSING_COVERAGE
 *                                                (recovery.type_binding)
 *   normal migration cache missing              -> LV_E_NOT_READY /
 *                                                MISSING_COVERAGE
 *                                                (recovery.cache_required)
 *   rebuilt material differs from cache         -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH
 *                                                (recovery.material_mismatch;
 *                                                 first_diff_offset)
 *   open reconciliation findings (step 7)       -> LV_E_NOT_READY /
 *                                                UNKNOWN_OUTCOME
 *                                                (recovery.reconcile); digest
 *                                                mismatch -> ISOLATED; missing
 *                                                ref -> BLOCKED
 *   pending/unresolved / skipped remain         -> LV_E_NOT_READY /
 *                                                UNKNOWN_OUTCOME (recovery.pending,
 *                                                recovery.skipped,
 *                                                recovery.residual)
 *   external backfill unknown op/target/gen     -> LV_E_OUT_OF_SCOPE
 *                                                (recovery.backfill_unknown)
 *   conflicting backfill (different resolution/evidence) -> LV_E_TYPE_MISMATCH /
 *                                                VERSION_MISMATCH
 *                                                (recovery.backfill_conflict;
 *                                                 isolated, pending preserved)
 *   handover unconfirmed / wrong generation / unknown op
 *                                             -> LV_E_NOT_READY (recovery.handover_*)
 *                                                or LV_E_OUT_OF_SCOPE
 *                                                (recovery.handover_unknown_op)
 *   lost instance artifact service missing / image or artifact mismatch
 *                                             -> LV_E_NOT_READY
 *                                                (recovery.artifact_unavailable)
 *                                                / LV_E_TYPE_MISMATCH
 *                                                (recovery.artifact_mismatch)
 *   required durability unsupported / storage failure / unknown persist
 *                                             -> LV_E_OUT_OF_SCOPE /
 *                                                MISSING_COVERAGE
 *                                                (store.durability_insufficient)
 *                                                / LV_E_NOT_READY (store.*,
 *                                                UNKNOWN_OUTCOME + store.sync_unknown)
 *   LV_OK is returned ONLY by run when report.state == COMPLETE, by backfill
 *   when the batch is valid (conflicts are isolated and counted), and by
 *   transfer when acceptance/persistence succeeded. Unknown, skipped,
 *   unverified, unpersisted or unconfirmed is NEVER success.
 */
#ifndef LVMPS_KERNEL_RECOVERY_H
#define LVMPS_KERNEL_RECOVERY_H

#include <lvmps/common.h>
#include <lvmps/type.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/type.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_RECOVERY_API_VERSION 1u
#define LVMPS_RECOVERY_OPS_SYMBOL "lvmps_recovery_ops_v1"
#define LVMPS_RECOVERY_REF_MAX 256u
#define LVMPS_RECOVERY_TEXT_MAX 512u
#define LVMPS_RECOVERY_INSTANCE_MAX 256u
#define LVMPS_RECOVERY_PENDING_MAX 1024u
#define LVMPS_RECOVERY_MATERIAL_MAX 1024u
#define LVMPS_RECOVERY_PROBE_MAX 64u
#define LVMPS_RECOVERY_BACKFILL_MAX 256u

/* Stable detail tokens (diag.detail). */
#define LVMPS_RECOVERY_DETAIL_ARGS "recovery.args"
#define LVMPS_RECOVERY_DETAIL_WRITERS_NOT_ISOLATED "recovery.writers_not_isolated"
#define LVMPS_RECOVERY_DETAIL_HISTORY "recovery.history"
#define LVMPS_RECOVERY_DETAIL_AUTHORITY_MISSING "recovery.authority_missing"
#define LVMPS_RECOVERY_DETAIL_AUTH_BINDING "recovery.auth_binding"
#define LVMPS_RECOVERY_DETAIL_DISPOSAL_DEFAULT "recovery.disposal_default"
#define LVMPS_RECOVERY_DETAIL_MODE_RESTRICTED "recovery.mode_restricted"
#define LVMPS_RECOVERY_DETAIL_MODE_INVALID "recovery.mode_invalid"
#define LVMPS_RECOVERY_DETAIL_TYPE_BINDING "recovery.type_binding"
#define LVMPS_RECOVERY_DETAIL_REGISTRATION_MISSING "recovery.registration_missing"
#define LVMPS_RECOVERY_DETAIL_REGISTRATION_MISMATCH "recovery.registration_mismatch"
#define LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH "recovery.snapshot_mismatch"
#define LVMPS_RECOVERY_DETAIL_CACHE_REQUIRED "recovery.cache_required"
#define LVMPS_RECOVERY_DETAIL_CACHE_MISMATCH "recovery.cache_mismatch"
#define LVMPS_RECOVERY_DETAIL_MATERIAL_MISMATCH "recovery.material_mismatch"
#define LVMPS_RECOVERY_DETAIL_PENDING "recovery.pending"
#define LVMPS_RECOVERY_DETAIL_SKIPPED "recovery.skipped"
#define LVMPS_RECOVERY_DETAIL_RESIDUAL "recovery.residual"
#define LVMPS_RECOVERY_DETAIL_BACKFILL_UNKNOWN "recovery.backfill_unknown"
#define LVMPS_RECOVERY_DETAIL_BACKFILL_CONFLICT "recovery.backfill_conflict"
#define LVMPS_RECOVERY_DETAIL_HANDOVER "recovery.handover"
#define LVMPS_RECOVERY_DETAIL_HANDOVER_UNCONFIRMED "recovery.handover_unconfirmed"
#define LVMPS_RECOVERY_DETAIL_HANDOVER_UNKNOWN_OP "recovery.handover_unknown_op"
#define LVMPS_RECOVERY_DETAIL_ARTIFACT_UNAVAILABLE "recovery.artifact_unavailable"
#define LVMPS_RECOVERY_DETAIL_ARTIFACT_MISMATCH "recovery.artifact_mismatch"
#define LVMPS_RECOVERY_DETAIL_RECONCILE "recovery.reconcile"
#define LVMPS_RECOVERY_DETAIL_PROBE_NOT_HANDLED "probe.not_handled"

/* Recovery mode: normal migration keeps the original domain alive and requires
 * the delivered long-term cache + version binding proof; crash rebuild starts
 * from type snapshot + instance registration only and never treats cache/log
 * as authority. Both never resurrect short-lived authorizations. */
typedef enum lv_recovery_mode {
    LV_RECOVERY_MODE_CRASH_REBUILD = 1,
    LV_RECOVERY_MODE_NORMAL_MIGRATION = 2
} lv_recovery_mode;

/* Overall state of a run. Only COMPLETE may be reported as recovery success. */
typedef enum lv_recovery_state {
    LV_RECOVERY_COMPLETE = 1,   /* all confirmed; no pending/residual/blocked */
    LV_RECOVERY_INCOMPLETE = 2, /* pending/skipped/residual remain; not success */
    LV_RECOVERY_BLOCKED = 3,    /* missing authority/binding/isolation; work blocked */
    LV_RECOVERY_ISOLATED = 4    /* snapshot/material/cache mismatch isolated */
} lv_recovery_state;

typedef enum lv_recovery_instance_state {
    LV_RECOVERY_INSTANCE_ALIVE = 1,       /* survives; keep context; no restart, no new exclusive auth */
    LV_RECOVERY_INSTANCE_LOST = 2,        /* lost; rebuild long-term material; new authorization required */
    LV_RECOVERY_INSTANCE_UNVERIFIABLE = 3 /* cannot prove alive or stopped; no exclusive rights */
} lv_recovery_instance_state;

typedef enum lv_probe_outcome {
    LV_PROBE_OUTCOME_NONE = 0,
    LV_PROBE_NOT_HAPPENED = 1,          /* resource evidence: action did not happen */
    LV_PROBE_COMPLETED = 2,             /* resource evidence: action completed */
    LV_PROBE_PARTIAL = 3,               /* partial completion; not a pass */
    LV_PROBE_INDETERMINATE = 4,         /* resource says cannot determine */
    LV_PROBE_EVIDENCE_UNAVAILABLE = 5   /* queryable but temporarily unreachable: evidence absent, not "never queryable" */
} lv_probe_outcome;

/* Pending resolution values (D13 12.4). UNKNOWN is the initial value. */
typedef enum lv_resolution {
    LV_RESOLUTION_UNKNOWN = 0,
    LV_RESOLUTION_COMMITTED = 1,
    LV_RESOLUTION_ROLLED_BACK = 2
} lv_resolution;

/* Recovery decision/action for a pending item. Only CONFIRMED and
 * NOT_PERFORMED close a pending item; every other action remains pending
 * (counted in pending/skipped/residual) and prevents COMPLETE. REPLAY_REAUTH
 * and COMPENSATE are next steps for a NEWLY authorized operation/plugin, never
 * executed by the recovery orchestrator. */
typedef enum lv_recovery_action {
    LV_RECOVERY_ACTION_NONE = 0,
    LV_RECOVERY_ACTION_CONFIRMED = 1,      /* probe / backfill proves completed */
    LV_RECOVERY_ACTION_NOT_PERFORMED = 2,  /* probe proves no effect occurred */
    LV_RECOVERY_ACTION_AWAIT_EVIDENCE = 3, /* indeterminate/unavailable: stay pending */
    LV_RECOVERY_ACTION_REPLAY_REAUTH = 4,  /* idempotent + valid dedup key; replay only after new authorization */
    LV_RECOVERY_ACTION_COMPENSATE = 5,     /* roll-forward/compensation via authorized action */
    LV_RECOVERY_ACTION_SKIP_PENDING = 6,   /* default skip: still pending, NOT completed */
    LV_RECOVERY_ACTION_HANDOVER = 7,       /* responsibility handed over/external */
    LV_RECOVERY_ACTION_BLOCKED = 8         /* missing authority/binding; blocked */
} lv_recovery_action;

/* Pending item (D13 12.4): op id, task/execution gen, block reason, scope,
 * resources, original disposition reference, responsible party, external
 * resolution (unknown/committed/rolled_back), evidence/source, next
 * responsible/step and deadline/retry condition. Used both as input (from
 * outbox/effects/M3 residual ledgers) and output (recovery ledger). String
 * pointers are borrowed for the call; output strings are borrowed from
 * recovery-owned storage until the next recovery call or close. */
typedef struct lv_pending_item {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 on input */
    lv_op_id op;    /* non-zero */
    lv_cell_id task;
    uint64_t execution_generation;
    uint32_t block_reason; /* lv_reason */
    uint32_t resolution;   /* lv_resolution */
    uint32_t action;       /* lv_recovery_action (output; 0 on input) */
    uint32_t reserved;
    const char *scope;          /* impact scope */
    const char *resources;      /* related resource references */
    const char *target_ref;     /* subject/resource reference (matched by probe/backfill) */
    uint64_t expected_version;  /* expected target version/epoch; 0 if none */
    const char *disposition_ref;/* original disposition declaration reference */
    const char *responsible;    /* current responsible party */
    const char *next_responsible; /* next responsible/step (output) */
    const char *deadline;       /* deadline/retry condition (text) */
    lv_evidence evidence;       /* evidence/source */
    uint64_t handover_ref;      /* opaque takeover/handover evidence ref; 0 if none */
    uint64_t reserved2;
} lv_pending_item;

/* Read-only probe request. The provider must not modify the recovered log,
 * must not execute the original operation and must not acquire execution
 * rights; it queries the actual resource protocol by op id/resource/expected
 * version/query basis. */
typedef struct lv_recovery_probe_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id task;
    uint64_t execution_generation;
    const char *resource_ref;
    const char *expected_version;
    const char *query_basis; /* query basis and idempotency/dedup scope */
    uint32_t reserved;
    uint32_t reserved2;
} lv_recovery_probe_request;

typedef struct lv_recovery_probe_result {
    uint32_t struct_size;
    uint32_t outcome; /* lv_probe_outcome */
    uint32_t flags;   /* must be 0 */
    uint32_t reserved;
    lv_evidence evidence;
    lv_diag diag;
} lv_recovery_probe_result;

/* Probe provider hook. Returns LV_OK with a definitive outcome when it handles
 * the request; LV_E_OUT_OF_SCOPE (detail probe.not_handled) to decline so the
 * orchestrator tries the next provider; any other non-OK status is treated as
 * EVIDENCE_UNAVAILABLE (temporary evidence absence), never as "not happened".
 * All providers declining -> EVIDENCE_UNAVAILABLE. */
typedef lv_err (*lv_recovery_probe_fn)(void *ctx,
                                       const lv_recovery_probe_request *request,
                                       lv_recovery_probe_result *out);

typedef struct lv_recovery_probe {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
    uint32_t reserved2;
    const char *provider_id;
    uint64_t provider_id_hash;
    void *ctx;
    lv_recovery_probe_fn probe;
} lv_recovery_probe;

/* Structure/type/binding anchor. structure_commit is the authoritative
 * structure revision to recover to; previous_commit (optional) is the commit
 * history must still contain as an ancestor (history prefix direction:
 * pre-operation history is a prefix of post-operation history). The type
 * snapshot is selected explicitly by generation and snapshot_hash (never
 * implicitly "latest"); either may be 0 only if the other is non-zero, and
 * both are validated against the stored snapshot. segment_anchors (optional)
 * are verified through lvmps_git_verify_segment_chain against structure_commit
 * as tip; empty/NULL skips chain verification (only history existence/prefix
 * is checked). */
typedef struct lv_recovery_anchor {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *structure_commit;
    const char *previous_commit;
    uint64_t type_snapshot_generation;
    uint64_t type_snapshot_hash;
    const lv_git_segment_anchor *segment_anchors;
    uint32_t segment_anchor_count;
    uint32_t reserved;
} lv_recovery_anchor;

/* Instance classification input. cell/instance_generation identify the
 * instance; image_commit is its pinned ProgramImage commit; image_ref is the
 * opaque CellCore image reference. registration_name/digest locate the
 * instance registration fact in the structure plane (namespace "instances",
 * read at the anchor commit) and must verify before the instance is accepted.
 * registration_digest must be non-zero. evidence carries liveness/fence
 * evidence. For ALIVE instances recovery verifies image_commit equals the
 * pinned image and does not restart or re-grant; for LOST it rebuilds long-term
 * material and (when artifact ops are available) verifies image artifacts;
 * for UNVERIFIABLE it issues no exclusive rights. */
typedef struct lv_recovery_instance {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id cell;
    uint64_t instance_generation;
    uint32_t state; /* lv_recovery_instance_state */
    uint32_t reserved;
    const char *image_commit;
    uint64_t image_ref;
    const char *registration_name;
    lv_digest registration_digest;
    lv_evidence evidence;
} lv_recovery_instance;

/* Rebuilt long-term material for one cache key (canonical bytes produced by the
 * type/check-view rebuild from the authoritative snapshot + instance
 * registration; see kernel/store.h cache key and LVMPS_CACHE_REPRESENTATION_V1).
 * Compared against the stored cache entry when present; in NORMAL_MIGRATION
 * the cache entry is required. The first differing byte offset is reported on
 * mismatch. */
typedef struct lv_recovery_material {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cache_key key;
    lv_bytes_in rebuilt_bytes;
    uint32_t reserved;
    uint32_t reserved2;
} lv_recovery_material;

/* Structure-vs-log reconciliation (D13 12.4). Observations are supplied by the
 * caller (from the journal/structure scan or a verification harness) and
 * classified by recovery; recovery never writes a structure commit or infers
 * "not executed" from a missing declaration alone. The four cases map to the
 * required handling:
 *   INTENT_WITHOUT_COMMIT  -> VERIFY_TXN: use the transaction id to verify the
 *                             actual change; a missing declaration alone is
 *                             never proof of non-execution;
 *   COMMIT_WITHOUT_RESULT  -> RECORD_RESULT: verify ownership/write-set/content
 *                             and record the result from evidence without
 *                             re-committing;
 *   RESULT_REF_MISSING     -> BLOCK_WRITES: retain the dangling reference and
 *                             affected scope, block related writes, recover the
 *                             anchor or hand over;
 *   DIGEST_MISMATCH        -> ISOLATE: isolate the disputed version; compare
 *                             serialization version/source before deciding
 *                             roll-forward or compensation.
 * A case is OPEN until resolved by evidence/authorized action (or explicitly
 * marked resolved with evidence in a later observation); open findings keep
 * recovery INCOMPLETE/BLOCKED/ISOLATED and never yield success. */
enum {
    LV_RECONCILE_OBS_FLAG_NONE = 0,
    LV_RECONCILE_OBS_FLAG_HAS_INTENT = 1u << 0,
    LV_RECONCILE_OBS_FLAG_HAS_COMMIT = 1u << 1,
    LV_RECONCILE_OBS_FLAG_HAS_RESULT = 1u << 2,
    LV_RECONCILE_OBS_FLAG_REF_MISSING = 1u << 3,  /* referenced version/segment absent */
    LV_RECONCILE_OBS_FLAG_RESOLVED = 1u << 4,     /* evidence shows the finding is resolved */
    LV_RECONCILE_OBS_FLAG_RESERVED_MASK = ~0x1Fu
};

typedef struct lv_recovery_txn_observation {
    uint32_t struct_size;
    uint32_t flags; /* LV_RECONCILE_OBS_FLAG_* */
    lv_op_id op;
    const char *transaction_id;
    const char *intent_ref;   /* log record reference for the intent, may be empty */
    const char *commit_ref;   /* structure commit reference, may be empty */
    const char *result_ref;   /* result/closeout record reference, may be empty */
    const char *write_set_digest; /* declared write-set digest, empty if none */
    const char *actual_digest;    /* observed actual content/tree digest, empty if none */
    const char *affected_scope;
    lv_evidence evidence;
    uint64_t reserved;
} lv_recovery_txn_observation;

typedef enum lv_reconcile_case {
    LV_RECONCILE_CASE_NONE = 0,
    LV_RECONCILE_CASE_INTENT_WITHOUT_COMMIT = 1,
    LV_RECONCILE_CASE_COMMIT_WITHOUT_RESULT = 2,
    LV_RECONCILE_CASE_RESULT_REF_MISSING = 3,
    LV_RECONCILE_CASE_DIGEST_MISMATCH = 4
} lv_reconcile_case;

typedef enum lv_reconcile_disposition {
    LV_RECONCILE_DISPOSITION_NONE = 0,
    LV_RECONCILE_DISPOSITION_VERIFY_TXN = 1,
    LV_RECONCILE_DISPOSITION_RECORD_RESULT = 2,
    LV_RECONCILE_DISPOSITION_BLOCK_WRITES = 3,
    LV_RECONCILE_DISPOSITION_ISOLATE = 4,
    LV_RECONCILE_DISPOSITION_HANDOVER = 5,
    LV_RECONCILE_DISPOSITION_PENDING = 6
} lv_reconcile_disposition;

enum {
    LV_RECONCILE_FINDING_FLAG_NONE = 0,
    LV_RECONCILE_FINDING_FLAG_OPEN = 1u << 0,       /* unresolved; blocks COMPLETE */
    LV_RECONCILE_FINDING_FLAG_RESOLVED = 1u << 1,   /* evidence resolved it */
    LV_RECONCILE_FINDING_FLAG_BLOCKS_WRITES = 1u << 2, /* related writes must be refused */
    LV_RECONCILE_FINDING_FLAG_ISOLATED = 1u << 3,   /* disputed version isolated */
    LV_RECONCILE_FINDING_FLAG_RESERVED_MASK = ~0x0Fu
};

typedef struct lv_reconcile_finding {
    uint32_t struct_size;
    uint32_t case_kind;   /* lv_reconcile_case */
    uint32_t disposition; /* lv_reconcile_disposition */
    uint32_t flags;       /* LV_RECONCILE_FINDING_FLAG_* */
    lv_op_id op;
    const char *transaction_id;
    const char *intent_ref;
    const char *commit_ref;
    const char *result_ref;
    const char *write_set_digest;
    const char *actual_digest;
    const char *affected_scope;
    const char *next_responsible;
    lv_evidence evidence;
} lv_reconcile_finding;

/* Recovery run request. The caller must have fenced old writers: 
 * new_control_generation > old_control_generation and non-empty isolation
 * evidence (isolation_ref or isolation_evidence.len > 0). instances/pending/
 * materials/probes are optional (NULL/0 allowed). pending is the caller's
 * pending/unknown ledger (outbox/effects/M3 residuals); it is merged with the
 * persisted recovery ledger by op id. required_durability applies to recovery
 * ledger/report journal writes; when the store cannot achieve it, recovery
 * fails closed (never reports completion unpersisted). */
typedef struct lv_recovery_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t mode;  /* lv_recovery_mode */
    uint32_t reserved;
    lv_cell_id domain;             /* domain/instance being recovered; non-zero */
    uint64_t execution_generation; /* new execution generation; non-zero */
    uint64_t old_control_generation;
    uint64_t new_control_generation; /* must be > old_control_generation */
    const char *isolation_ref;
    lv_evidence isolation_evidence;
    const lv_recovery_anchor *anchor;
    const lv_recovery_instance *instances;
    uint32_t instance_count;
    uint32_t reserved2;
    const lv_pending_item *pending;
    uint32_t pending_count;
    uint32_t reserved3;
    const lv_recovery_material *materials;
    uint32_t material_count;
    uint32_t reserved4;
    const lv_recovery_probe *probes;
    uint32_t probe_count;
    uint32_t reserved5;
    const lv_recovery_txn_observation *txns; /* optional structure-vs-log observations */
    uint32_t txn_count;
    uint32_t required_durability; /* lv_at_level for ledger/report persistence */
    uint32_t reserved6;
    uint64_t reserved7;
} lv_recovery_request;

/* Recovery report. Counts are authoritative; skipped items are also pending
 * (skipped <= pending); completed only when state == COMPLETE and pending == 0
 * and residual == 0 and blocked == 0. reconcile_open counts open reconciliation
 * findings; any open finding (or an isolated digest mismatch) prevents
 * COMPLETE (ISOLATED for digest mismatch, BLOCKED for missing-ref findings,
 * INCOMPLETE otherwise). first_diff_offset is meaningful for
 * snapshot/material/cache mismatches (ISOLATED). binding_*_state use
 * lv_binding_state from kernel/binding.h; auth_explicit_default /
 * auth_user_plugin distinguish the explicit default record from a user plugin
 * binding; auth_missing means no record (fail closed). next_responsible is
 * borrowed from recovery-owned storage until the next call/close. evidence may
 * carry a report digest/journal reference. */
enum {
    LV_RECOVERY_REPORT_FLAG_NONE = 0,
    LV_RECOVERY_REPORT_FLAG_CACHE_CHECKED = 1u << 0,     /* at least one cache entry compared */
    LV_RECOVERY_REPORT_FLAG_SKIPPED_NOT_DONE = 1u << 1,  /* skipped items remain unresolved */
    LV_RECOVERY_REPORT_FLAG_DEFAULT_DISPOSITION = 1u << 2, /* disposal default recorded */
    LV_RECOVERY_REPORT_FLAG_MODE_RESTRICTED = 1u << 3,   /* no mode grant restored; restricted only */
    LV_RECOVERY_REPORT_FLAG_AUTH_EXPLICIT_DEFAULT = 1u << 4,
    LV_RECOVERY_REPORT_FLAG_AUTH_USER_PLUGIN = 1u << 5,
    LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED = 1u << 6, /* always set: no short-lived auth resurrected/issued */
    LV_RECOVERY_REPORT_FLAG_RESERVED_MASK = ~0x7Fu
};

typedef struct lv_recovery_report {
    uint32_t struct_size;
    uint32_t state; /* lv_recovery_state */
    uint32_t flags; /* LV_RECOVERY_REPORT_FLAG_* */
    uint32_t confirmed;
    uint32_t pending;
    uint32_t residual;
    uint32_t skipped;
    uint32_t refused;
    uint32_t blocked_instances;
    uint32_t alive_instances;
    uint32_t rebuilt_instances;
    uint32_t unverifiable_instances;
    uint32_t cache_checked;
    uint32_t cache_matched;
    uint32_t cache_missing;
    uint32_t cache_mismatched;
    uint32_t material_checked;
    uint32_t material_mismatched;
    uint32_t reconcile_findings;
    uint32_t reconcile_intent_without_commit;
    uint32_t reconcile_commit_without_result;
    uint32_t reconcile_ref_missing;
    uint32_t reconcile_digest_mismatch;
    uint32_t reconcile_open;
    uint32_t first_diff_kind;   /* LV_RECOVERY_DIFF_* */
    uint64_t first_diff_offset; /* byte offset of first difference, 0 if none */
    uint32_t binding_auth_state;     /* lv_binding_state */
    uint32_t binding_disposal_state; /* lv_binding_state */
    uint32_t binding_mode_state;     /* lv_binding_state */
    uint32_t binding_type_state;     /* lv_binding_state */
    uint32_t auth_explicit_default;
    uint32_t auth_user_plugin;
    uint32_t mode_grants_restored;
    uint32_t type_bindings_verified;
    lv_git_oid structure_commit;
    uint64_t snapshot_generation;
    uint64_t snapshot_hash;
    uint64_t ledger_writer_id;
    uint64_t ledger_sequence; /* last ledger record written, 0 if none */
    const char *next_responsible;
    lv_evidence evidence;
} lv_recovery_report;

enum {
    LV_RECOVERY_DIFF_NONE = 0,
    LV_RECOVERY_DIFF_SNAPSHOT = 1, /* re-exported snapshot differs from anchor */
    LV_RECOVERY_DIFF_MATERIAL = 2, /* rebuilt material differs from cached bytes */
    LV_RECOVERY_DIFF_CACHE = 3     /* cache entry differs in another way / corrupt */
};

/* Backfill request: external evidence resolves a pending item to committed or
 * rolled_back. The pending item must exist with the same op/task/execution
 * generation and target_ref/expected_version (when either is non-zero in the
 * pending item); an unknown op or a target/version/generation mismatch is
 * rejected (recovery.backfill_unknown) before any change. A rolled_back value means the
 * external action happened and was compensated/rolled back; it is NEVER
 * recorded as "the original action never happened". Repeating the same
 * resolution/evidence is idempotent; a different resolution or evidence for
 * an already-resolved item is a conflict, isolated and reported
 * (recovery.backfill_conflict) with the pending item and its prior resolution
 * preserved. A batch is validated as a whole before any change: any record
 * naming an unknown/mismatched op or target rejects the entire batch with zero
 * change (recovery.backfill_unknown). Consistent records then apply atomically
 * at required_durability; conflicting records are isolated, counted
 * (result.conflicted, FLAG_CONFLICT_ISOLATED) and make the call return
 * LV_E_TYPE_MISMATCH / VERSION_MISMATCH (recovery.backfill_conflict) while the
 * consistent records in the same batch remain applied and the conflicting
 * pending items keep their prior resolution. */
typedef struct lv_recovery_backfill {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id task;
    uint64_t execution_generation;
    uint32_t resolution; /* COMMITTED or ROLLED_BACK; UNKNOWN rejected */
    uint32_t reserved;
    const char *target_ref;
    uint64_t expected_version;
    const char *source;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_recovery_backfill;

typedef struct lv_recovery_backfill_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_RECOVERY_BACKFILL_* */
    uint32_t accepted;
    uint32_t idempotent;
    uint32_t conflicted;
    uint32_t reserved;
    lv_op_id first_conflict_op;
    uint64_t reserved2;
} lv_recovery_backfill_result;

enum {
    LV_RECOVERY_BACKFILL_FLAG_NONE = 0,
    LV_RECOVERY_BACKFILL_FLAG_CONFLICT_ISOLATED = 1u << 0,
    LV_RECOVERY_BACKFILL_FLAG_RESERVED_MASK = ~1u
};

/* Responsibility handover request. Transfers pending/unknown-effect
 * responsibility for the given ops (or all pending ops of the scope when
 * op_count == 0) from the old responsible party/control generation to the new
 * one. Requires new_control_generation > old_control_generation and receiver
 * acceptance evidence (takeover_evidence.len > 0 or acceptance_ref non-empty);
 * unconfirmed acceptance is not success. Does not transfer task authorization,
 * resource/effect ownership, kernel bindings or execution rights. On commit,
 * transferred items record responsibility=the new party and
 * item.handover_ref=result.handover_ref; the old party loses settle/write
 * rights for those items. Persisted at required_durability; failure before
 * commit leaves old responsibility and items unchanged (no partial handover). */
typedef struct lv_recovery_transfer {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id scope;
    uint64_t execution_generation;
    const char *old_responsible;
    const char *new_responsible;
    uint64_t old_control_generation;
    uint64_t new_control_generation;
    const lv_op_id *ops; /* optional explicit op set */
    uint32_t op_count;
    uint32_t reserved;
    const char *acceptance_ref;
    lv_evidence takeover_evidence;
    uint32_t required_durability;
    uint32_t reserved2;
} lv_recovery_transfer;

enum {
    LV_RECOVERY_TRANSFER_FLAG_NONE = 0,
    LV_RECOVERY_TRANSFER_FLAG_ACCEPTED = 1u << 0,   /* receiver accepted */
    LV_RECOVERY_TRANSFER_FLAG_OLD_LOST_WRITE = 1u << 1, /* old party fenced for transferred items */
    LV_RECOVERY_TRANSFER_FLAG_RESERVED_MASK = ~3u
};

typedef struct lv_recovery_transfer_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_RECOVERY_TRANSFER_FLAG_* */
    uint32_t transferred;
    uint32_t remaining;
    uint64_t handover_ref; /* opaque takeover evidence id; non-zero on success */
    uint64_t ledger_sequence;
    lv_evidence evidence;
} lv_recovery_transfer_result;

/* Opaque recovery handle (per domain). */
typedef struct lv_recovery lv_recovery;

typedef struct lv_recovery_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const lv_store_ops *store; /* required */
    lv_store *store_handle;    /* required: opened store */
    const lv_type_system_ops *type_system; /* required */
    const lv_artifact_ops *artifacts;      /* optional; required to rebuild LOST instances */
    const char *recovery_id;   /* optional identity for ledger records */
    uint32_t reserved;
    uint32_t reserved2;
} lv_recovery_config;

/* Recovery service operations. The handle owns the domain's pending ledger and
 * report state; run/backfill/transfer update it. No operation in this service
 * grants authorization, executes the original operation, replays an external
 * effect, deletes evidence or changes kernel bindings. */
typedef struct lv_recovery_ops {
    uint32_t api_version; /* LVMPS_RECOVERY_API_VERSION */
    uint32_t struct_size;
    void *ctx;

    lv_err (*open)(void *ctx, const lv_recovery_config *cfg,
                   lv_recovery **out, lv_diag *diag);
    lv_err (*close)(lv_recovery *recovery, lv_diag *diag);

    /* Run recovery. Returns LV_OK iff report.state == COMPLETE. On any
     * incomplete/blocked/isolated outcome the report is filled, the updated
     * pending ledger is persisted when durability allows, and the call returns
     * the mapped non-OK status (see error mapping). */
    lv_err (*run)(lv_recovery *recovery, const lv_recovery_request *request,
                  lv_recovery_report *report, lv_diag *diag);

    /* External evidence backfill (see lv_recovery_backfill). */
    lv_err (*backfill)(lv_recovery *recovery,
                       const lv_recovery_backfill *records, uint32_t count,
                       lv_recovery_backfill_result *result, lv_diag *diag);

    /* Responsibility handover (see lv_recovery_transfer). */
    lv_err (*transfer)(lv_recovery *recovery,
                       const lv_recovery_transfer *request,
                       lv_recovery_transfer_result *result, lv_diag *diag);

    /* Inspect the current pending ledger (after run/backfill/transfer). count
     * semantics: *out_count = total; insufficient cap fills cap entries and
     * returns LV_E_ARENA_FULL. Items returned include their action/resolution/
     * responsible/handover_ref; strings are borrowed until the next call. */
    lv_err (*list_pending)(lv_recovery *recovery, lv_pending_item *out,
                           uint32_t cap, uint32_t *out_count, lv_diag *diag);

    /* Inspect reconciliation findings from the last run (in observation order).
     * *out_count = total; insufficient cap fills cap entries and returns
     * LV_E_ARENA_FULL. Strings are borrowed until the next call/close. */
    lv_err (*list_reconcile)(lv_recovery *recovery,
                             lv_reconcile_finding *out, uint32_t cap,
                             uint32_t *out_count, lv_diag *diag);
} lv_recovery_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_RECOVERY_H */
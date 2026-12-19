/* lv-MPS v1.11 public contract: outbox state machine, external effects,
 * pending/reconciliation and external adapter host.
 *
 * Layer: kernel (kernel plugin kplug.outbox; optional export
 * LVMPS_OUTBOX_OPS_SYMBOL = "lvmps_outbox_ops_v1"; consumed by the gate/loop
 * host, kplug.effects, kplug.recovery (pending export/backfill), M6c control
 * and M9 verification). Maturity: M6a contract (new; pending lead freeze).
 *
 * Authority: D13 v1.11 8.3/8.4, 10.2, 10.4, 12.3-12.5; P-013 D6/D7; architecture
 * 10.2/10.4/15.2/18; T5 MPS-15/38/52/53/54.
 *
 * Outbox is a kernel C plugin, NOT a fixed point and NOT user-replaceable: it
 * ships/updates with the kernel and is not in the fixed-point list. User
 * plugins may provide external send/query/compensation adapters
 * (plugin/disposal.h: lv_outbox_adapter_ops, symbol lvmps_outbox_adapter_v1),
 * registered here; adapters are slow-path user plugins with no authority over
 * authorization or the state machine.
 *
 * Scope boundary with M5/M6b:
 *   - M6a owns the outbox state machine, records, retry/query/compensation
 *     policy, adapters and pending export. M5 owns revocation/withdrawal
 *     orchestration and reports; it may read outbox pending state and call
 *     backfill/query where its policy requires. M6b recovery consumes
 *     lv_pending_item entries from export_pending and read-only probes; it
 *     never sends, blindly retries or marks unknown as done. Outbox never
 *     writes recovery's ledger; the host/unified pending ledger merges by op
 *     id (identical duplicates idempotent, conflicts isolated).
 *   - Effects are governed by kplug.effects (kernel/effect.h): only an
 *     ALLOWED external effect or a FAULT_REPORT action enters the outbox.
 *     Blocked/out-of-bounds attempts never enter the outbox; they produce a
 *     fault fact only (kernel/fault.h). A submit marked BLOCKED or lacking an
 *     allowed contribution/authorization reference is rejected with zero
 *     record and zero external effect.
 *
 * Core guarantees (D13 10.2/12.5; MPS-15/53):
 *   - at-least-once, NEVER exactly-once. A send may be repeated only when the
 *     idempotency scope and dedup key are valid and declared, or when query
 *     evidence proves the earlier attempt did not happen; at-least-once means
 *     a duplicate delivery is possible and must be absorbed by the declared
 *     idempotency scope. No API, flag or adapter may claim exactly-once.
 *   - Unknown is never completion. An attempted send whose outcome/receipt is
 *     unknown is UNKNOWN or PENDING, never CONFIRMED/RESOLVED. A query timeout
 *     or unavailable query is evidence absence, not "not happened". Partial
 *     completion is not a pass. A local log alone never proves an external
 *     effect happened, and absence of a receipt never proves it did not.
 *   - No blind retry. Retry is allowed only under the D13 12.3 table:
 *       queryable + idempotent      -> query first; evidence decides (not a
 *                                      query failure = not done);
 *       queryable + non-idempotent  -> query first; explicit evidence only;
 *       not queryable + idempotent  -> replay only within a valid idempotency
 *                                      scope + dedup key and after NEW
 *                                      authorization;
 *       not queryable + non-idempotent -> PENDING; default skip + report or
 *                                      external handover; no replay.
 *     A new operation id is never made idempotent by an old scope. Retry after
 *     the deadline is refused; expiry never resolves a record.
 *   - Durable intent before send. Intent (INTENT) and send are separate:
 *     submit persists the intent at the requested durability; arm persists
 *     ARMED and claims the single send right; send persists SENT BEFORE
 *     invoking the adapter (so a crash mid-send is visible as SENT/unknown,
 *     not as an unsent intent); if any required durable step cannot be
 *     achieved, the send is not performed and no completion is reported.
 *     Sending after a failed/insufficient intent persistence is forbidden
 *     (outbox.not_persisted). AT0 is never an outbox durability (requires
 *     AT1 or AT2; AT1/AT2 only).
 *   - Single send right: one non-idempotent send is owned by one execution
 *     generation (claim); another generation cannot arm/send the same record
 *     while the claim is held. Replay after allowed retry takes a new claim
 *     only after the retry policy permits it.
 *   - Adapter failures/unavailability, outbox store failures and transport
 *     failures never silently drop a record or report completion: the record
 *     stays/moves to UNKNOWN/PENDING (or NOT_SENT only with evidence that no
 *     external effect happened), with responsibility retained and audit/fault
 *     facts recorded.
 *   - Responsibility transfer: on domain death/retirement/handover, pending/
 *     unknown records transfer responsibility with confirmed acceptance and
 *     strictly newer control generation; takeover evidence is retained
 *     (handover_ref). The old party loses arm/send/retry/compensate/backfill/
 *     withdraw rights for transferred records. Transfer never moves task
 *     authorization, resource ownership or kernel bindings; a query/backfill
 *     by recovery is allowed as the trusted host path.
 *   - Hostile/broken adapter results are fail-closed: a send FAILED without
 *     NO_EFFECT_GUARANTEED is treated as UNKNOWN; EXECUTED without verified
 *     receipt evidence is not CONFIRMED; query COMPLETED without evidence is
 *     not a confirmation; adapter timeout is unknown (never "not sent"); an
 *     adapter that violates the contract (out-of-range enum, bad identity) is
 *     rejected and the record stays pending/unknown.
 *
 * State machine (lv_outbox_state):
 *   INTENT --arm--> ARMED --send(persist SENT)--> SENT
 *   INTENT/NOT_SENT --withdraw--> WITHDRAWN
 *   ARMED --withdraw--> WITHDRAWN
 *   ARMED --send pre-send failure/adapter unavailable--> NOT_SENT or PENDING
 *   SENT --receipt verified--> CONFIRMED
 *   SENT --no/unknown receipt--> UNKNOWN
 *   SENT/UNKNOWN --cannot verify / unresolved / non-idempotent--> PENDING
 *   SENT/UNKNOWN/PENDING --query COMPLETED+evidence--> CONFIRMED
 *   SENT/UNKNOWN/PENDING --query NOT_HAPPENED+evidence--> NOT_SENT
 *   SENT/UNKNOWN/PENDING --backfill COMMITTED--> RESOLVED(COMMITTED)
 *   SENT/UNKNOWN/PENDING --backfill ROLLED_BACK--> RESOLVED(ROLLED_BACK)
 *   CONFIRMED --compensate verified--> RESOLVED(ROLLED_BACK)
 *   CONFIRMED/RESOLVED/WITHDRAWN are terminal; a retry on them never sends
 *     (idempotent no-op with ALREADY_SETTLED). No state skipping: SENT cannot
 *     be reached without durable INTENT + ARMED; CONFIRMED/RESOLVED cannot be
 *     reached without evidence; PENDING is never a completion; NOT_SENT only
 *     with evidence that no external effect happened (pre-send failure, known
 *     not-connected/not-sent, NO_EFFECT_GUARANTEED, or query NOT_HAPPENED).
 *   Conflict isolation never overwrites terminal/pending state: conflicting
 *   evidence keeps the prior state/resolution, sets CONFLICT_ISOLATED and is
 *   reported with zero blind change.
 *
 * Record content and identity:
 *   - op is unique per record; record_id is a stable service id. Same op +
 *     same canonical content is idempotent (returns the existing record);
 *     same op + different content is rejected (outbox.op_conflict) and never
 *     overwrites/replays. The canonical content covers contribution/fault ref,
 *     domain/task/instance/execution generation, target/expected version,
 *     payload digest/codec/len, idempotency scope/dedup key, adapter identity,
 *     disposal/compensation refs, auth_ref, flags; record_digest is FNV-1a 64
 *     over the versioned canonical record (LVMPS_OUTBOX_RECORD_CODEC_V1).
 *   - Payload is bounded by LVMPS_OUTBOX_PAYLOAD_MAX and copied/persisted as
 *     the record payload; payload_digest is FNV-1a 64. The adapter receives
 *     the stored payload bytes borrowed for its call only.
 *   - idempotency scope/dedup key: idempotent records require non-empty scope
 *     and dedup key; dedup key validity is scoped to the declared scope and
 *     op id. Non-idempotent records must not declare a dedup replay right.
 *     queryable is explicit: an adapter without the query capability makes a
 *     queryable record temporarily unqueryable (evidence unavailable, not
 *     permanently unqueryable); it never allows blind replay.
 *   - Durable persistence uses kernel/store.h (journal LV_LOG_KIND_INTENT/
 *     OBSERVATION/PENDING/CLOSEOUT/RECONCILE and/or objects) via the versioned
 *     record codec; every state transition is persisted before being reported
 *     as complete. Records whose current state is not durable at the required
 *     level carry persisted=0 and are never sent/retried until persisted.
 *     Outbox records/journal payloads are not stored in git (D13 12.1).
 *
 * Adapter host:
 *   - register_adapter validates api_version/struct_size/id/id_hash/version/
 *     path_class/caps/callbacks; user adapters are registered with load_id/cell
 *     and held with a retire-guard PLUGIN hold (config.retire required); a
 *     builtin kernel adapter may register with LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN
 *     and no load_id. Duplicate (id_hash, version) is rejected unless identical
 *     builtin; unregister releases the hold; a send/query/compensate with a
 *     missing/unloaded adapter is adapter_unavailable -> pending/unknown, not
 *     dropped.
 *   - Adapter callbacks run outside all outbox locks; host checks identity,
 *     outcome enum ranges, receipt evidence and elapsed deadline. Bound
 *     budget_steps/deadline are passed. Callback failure maps to UNKNOWN/
 *     PENDING (send), evidence unavailable (query), or UNKNOWN/PENDING
 *     (compensate). The adapter cannot mark a record complete; only the host
 *     applies state transitions.
 *
 * Error/detail mapping (closed lv_err/lv_reason set; stable tokens):
 *   invalid args/struct_size/flags/reserved/NULL required/zero op/oversized
 *   payload/empty required strings/invalid enums
 *       -> LV_E_INTERNAL / LV_REASON_INTERNAL (outbox.args)
 *   capacity (records/adapters/payload/pending) -> LV_E_POOL_FULL or
 *       LV_E_ARENA_FULL / LV_REASON_CAPACITY (outbox.capacity)
 *   submit blocked/lacking allowed effect or authorization ->
 *       LV_E_OUT_OF_SCOPE / LV_REASON_OUT_OF_SCOPE (outbox.blocked_not_allowed /
 *       outbox.not_allowed / outbox.not_authorized)
 *   durability < AT1 or > AT2 / store cannot achieve requested level ->
 *       LV_E_OUT_OF_SCOPE / MISSING_COVERAGE (outbox.durability_insufficient);
 *       intent persistence failure keeps record persisted=0, flags NOT_PERSISTED,
 *       returns LV_E_NOT_READY/NOT_READY (outbox.not_persisted); no send
 *   same op different content -> LV_E_TYPE_MISMATCH / OUT_OF_SCOPE
 *       (outbox.op_conflict); same op same content -> LV_OK with
 *       LV_OUTBOX_RESULT_FLAG? use record flags/evidence + idempotent detail
 *       (outbox.idempotent, LV_OK)
 *   unknown record/op -> LV_E_STALE_HANDLE / HANDLE_STALE (outbox.unknown)
 *   wrong state/transition -> LV_E_NOT_READY / NOT_READY (outbox.state);
 *       send right claimed by another -> LV_E_OWNER_MISMATCH / OWNER_MISMATCH
 *       (outbox.send_claimed); transferred/not responsible -> LV_E_OWNER_MISMATCH
 *       (outbox.not_responsible)
 *   arm/send before persisted intent, or durable state transition failure ->
 *       LV_E_NOT_READY / UNKNOWN_OUTCOME (outbox.not_persisted /
 *       outbox.storage); SENT may have happened; never completion
 *   adapter unavailable/mismatch -> PENDING/NOT_SENT or UNKNOWN depending on
 *       send phase; LV_E_NOT_READY (outbox.adapter_unavailable /
 *       outbox.adapter_mismatch); fault fact OUTBOX_UNAVAILABLE emitted
 *   adapter send timeout/failure unknown -> state UNKNOWN; LV_E_NOT_READY /
 *       UNKNOWN_OUTCOME (outbox.adapter_failed / outbox.adapter_timeout)
 *   query unavailable/not queryable -> LV_E_NOT_READY (outbox.query_unavailable);
 *       record stays pending/unknown; evidence unavailable is not NOT_HAPPENED
 *   query PARTIAL/INDETERMINATE/EVIDENCE_UNAVAILABLE -> LV_E_NOT_READY /
 *       UNKNOWN_OUTCOME (outbox.query_unresolved); PENDING; never completed
 *   blind retry (non-idempotent & unqueryable, or idempotency scope/dedup
 *       invalid, or query evidence absent) -> LV_E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *       (outbox.blind_retry_disallowed); no send; record PENDING
 *   retry deadline passed -> LV_E_LEASE_EXPIRED / LEASE_EXPIRED
 *       (outbox.deadline_expired); no send; PENDING
 *   retry attempts exhausted -> LV_E_NOT_READY / NOT_READY
 *       (outbox.retry_exhausted)
 *   withdraw after SENT -> LV_E_NOT_READY / NOT_READY
 *       (outbox.withdraw_after_send); record unchanged; a delivered message
 *       cannot be withdrawn, only queried/compensated
 *   backfill unknown/mismatched target/version/op -> LV_E_OUT_OF_SCOPE or
 *       LV_E_STALE_HANDLE (outbox.backfill_unknown), whole batch zero change;
 *       conflict -> LV_E_TYPE_MISMATCH / VERSION_MISMATCH
 *       (outbox.backfill_conflict), isolated and reported; consistent records
 *       in the same batch apply
 *   handover unconfirmed acceptance -> LV_E_NOT_READY
 *       (outbox.handover_unconfirmed); control generation not newer ->
 *       LV_E_CONSTRAINT_CHANGED (outbox.handover_control); unknown op/scope/
 *       empty selection -> LV_E_OUT_OF_SCOPE or LV_E_NOT_READY
 *       (outbox.handover_unknown_op / outbox.handover_state); old responsible
 *       mismatch -> LV_E_OWNER_MISMATCH (outbox.responsibility)
 *   compensate on non-applied/unknown without committed evidence ->
 *       LV_E_NOT_READY (outbox.compensate_not_applied); compensation never
 *       makes "never happened" true (RESOLVED ROLLED_BACK = happened and
 *       compensated)
 *   fault external report: unknown fault id -> LV_E_STALE_HANDLE
 *       (outbox.fault_unknown); missing fault refs -> outbox.not_allowed
 *   audit/fault append capacity -> LV_E_ARENA_FULL (outbox.capacity /
 *       outbox.fault_unrecorded); the outbox record is not lost; the failure to
 *       append is reported explicitly, never hidden
 *
 * Codec: canonical outbox record/pending payloads are versioned by
 * LVMPS_OUTBOX_RECORD_CODEC_V1 (deterministic, little-endian, no padding, no
 * pointers; exact layout owned by the M6a implementation and documented in
 * its report). Returned record pointers (target_ref, payload, strings,
 * evidence) are service-owned until the next call/close.
 */
#ifndef LVMPS_KERNEL_OUTBOX_H
#define LVMPS_KERNEL_OUTBOX_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/store.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_OUTBOX_API_VERSION 1u
#define LVMPS_OUTBOX_OPS_SYMBOL "lvmps_outbox_ops_v1"
#define LVMPS_OUTBOX_RECORD_CODEC_V1 1u
#define LVMPS_OUTBOX_PAYLOAD_MAX (1u << 20)
#define LVMPS_OUTBOX_TARGET_REF_MAX 256u
#define LVMPS_OUTBOX_RESPONSIBLE_MAX 128u
#define LVMPS_OUTBOX_SCOPE_MAX 128u
#define LVMPS_OUTBOX_DEDUP_MAX 128u
#define LVMPS_OUTBOX_EXTERNAL_REF_MAX 256u
#define LVMPS_OUTBOX_MAX_RECORDS 4096u
#define LVMPS_OUTBOX_MAX_ADAPTERS 64u

#define LVMPS_OUTBOX_DETAIL_ARGS "outbox.args"
#define LVMPS_OUTBOX_DETAIL_CAPACITY "outbox.capacity"
#define LVMPS_OUTBOX_DETAIL_DURABILITY "outbox.durability_insufficient"
#define LVMPS_OUTBOX_DETAIL_NOT_PERSISTED "outbox.not_persisted"
#define LVMPS_OUTBOX_DETAIL_STORAGE "outbox.storage"
#define LVMPS_OUTBOX_DETAIL_BLOCKED_NOT_ALLOWED "outbox.blocked_not_allowed"
#define LVMPS_OUTBOX_DETAIL_NOT_ALLOWED "outbox.not_allowed"
#define LVMPS_OUTBOX_DETAIL_NOT_AUTHORIZED "outbox.not_authorized"
#define LVMPS_OUTBOX_DETAIL_OP_CONFLICT "outbox.op_conflict"
#define LVMPS_OUTBOX_DETAIL_IDEMPOTENT "outbox.idempotent"
#define LVMPS_OUTBOX_DETAIL_UNKNOWN "outbox.unknown"
#define LVMPS_OUTBOX_DETAIL_STATE "outbox.state"
#define LVMPS_OUTBOX_DETAIL_SEND_CLAIMED "outbox.send_claimed"
#define LVMPS_OUTBOX_DETAIL_NOT_RESPONSIBLE "outbox.not_responsible"
#define LVMPS_OUTBOX_DETAIL_RESPONSIBILITY "outbox.responsibility"
#define LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE "outbox.adapter_unavailable"
#define LVMPS_OUTBOX_DETAIL_ADAPTER_MISMATCH "outbox.adapter_mismatch"
#define LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED "outbox.adapter_failed"
#define LVMPS_OUTBOX_DETAIL_ADAPTER_TIMEOUT "outbox.adapter_timeout"
#define LVMPS_OUTBOX_DETAIL_ADAPTER_DUPLICATE "outbox.adapter_duplicate"
#define LVMPS_OUTBOX_DETAIL_QUERY_UNAVAILABLE "outbox.query_unavailable"
#define LVMPS_OUTBOX_DETAIL_QUERY_UNRESOLVED "outbox.query_unresolved"
#define LVMPS_OUTBOX_DETAIL_BLIND_RETRY "outbox.blind_retry_disallowed"
#define LVMPS_OUTBOX_DETAIL_RETRY_EXHAUSTED "outbox.retry_exhausted"
#define LVMPS_OUTBOX_DETAIL_DEADLINE_EXPIRED "outbox.deadline_expired"
#define LVMPS_OUTBOX_DETAIL_WITHDRAW_AFTER_SEND "outbox.withdraw_after_send"
#define LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN "outbox.backfill_unknown"
#define LVMPS_OUTBOX_DETAIL_BACKFILL_CONFLICT "outbox.backfill_conflict"
#define LVMPS_OUTBOX_DETAIL_HANDOVER_UNCONFIRMED "outbox.handover_unconfirmed"
#define LVMPS_OUTBOX_DETAIL_HANDOVER_UNKNOWN_OP "outbox.handover_unknown_op"
#define LVMPS_OUTBOX_DETAIL_HANDOVER_CONTROL "outbox.handover_control"
#define LVMPS_OUTBOX_DETAIL_HANDOVER_STATE "outbox.handover_state"
#define LVMPS_OUTBOX_DETAIL_COMPENSATE_NOT_APPLIED "outbox.compensate_not_applied"
#define LVMPS_OUTBOX_DETAIL_FAULT_UNKNOWN "outbox.fault_unknown"
#define LVMPS_OUTBOX_DETAIL_FAULT_UNRECORDED "outbox.fault_unrecorded"
#define LVMPS_OUTBOX_DETAIL_CONFLICT "outbox.conflict"

typedef enum lv_outbox_state {
    LV_OUTBOX_INTENT = 1,    /* durable intent recorded; not armed/sent */
    LV_OUTBOX_ARMED = 2,     /* prepared; send right claimed; not sent */
    LV_OUTBOX_SENT = 3,      /* send attempt happened; receipt/pending confirmation */
    LV_OUTBOX_CONFIRMED = 4, /* receipt/query evidence confirms external completion */
    LV_OUTBOX_UNKNOWN = 5,   /* send may have happened; no usable evidence; responsibility retained */
    LV_OUTBOX_PENDING = 6,   /* unresolved responsibility (query pending, non-idempotent, conflict, adapter/storage unavailable) */
    LV_OUTBOX_RESOLVED = 7,  /* external evidence backfill/compensation resolved (COMMITTED/ROLLED_BACK); not deletion */
    LV_OUTBOX_NOT_SENT = 8,  /* known no external effect; may be re-armed/withdrawn */
    LV_OUTBOX_WITHDRAWN = 9  /* withdrawn before send; terminal; no external effect */
} lv_outbox_state;

typedef enum lv_outbox_pending_reason {
    LV_OUTBOX_PENDING_NONE = 0,
    LV_OUTBOX_PENDING_QUERY_UNRESOLVED = 1,   /* query PARTIAL/INDETERMINATE/UNAVAILABLE/timeout */
    LV_OUTBOX_PENDING_NON_IDEMPOTENT = 2,     /* not queryable + non-idempotent; default skip/handover */
    LV_OUTBOX_PENDING_CONFLICT = 3,           /* evidence conflict isolated; prior state retained */
    LV_OUTBOX_PENDING_ADAPTER_UNAVAILABLE = 4,/* adapter missing/failed before send; no external effect known */
    LV_OUTBOX_PENDING_STORAGE_DEGRADED = 5,   /* cannot persist required state; unknown/retained */
    LV_OUTBOX_PENDING_RESPONSIBILITY = 6,     /* handed over; new responsible party */
    LV_OUTBOX_PENDING_EXTERNAL_UNKNOWN = 7,   /* adapter returned unknown */
    LV_OUTBOX_PENDING_DEADLINE_EXCEEDED = 8,  /* deadline passed; no further retry; retained */
    LV_OUTBOX_PENDING_OTHER = 9
} lv_outbox_pending_reason;

enum {
    LV_OUTBOX_FLAG_NONE = 0,
    LV_OUTBOX_FLAG_FAULT_REPORT = 1u << 0,       /* external fault report (fault_id + auth_ref) */
    LV_OUTBOX_FLAG_COMPENSATION = 1u << 1,       /* forward compensation action (auth_ref required) */
    LV_OUTBOX_FLAG_IDEMPOTENT = 1u << 2,
    LV_OUTBOX_FLAG_QUERYABLE = 1u << 3,
    LV_OUTBOX_FLAG_RECEIPT_VERIFIED = 1u << 4,   /* receipt/evidence verified */
    LV_OUTBOX_FLAG_EXTERNAL_ACCEPTED = 1u << 5,  /* adapter saw acceptance; execution may be pending */
    LV_OUTBOX_FLAG_EXTERNAL_EXECUTED = 1u << 6,  /* adapter reported execution (may lack receipt) */
    LV_OUTBOX_FLAG_NOT_PERSISTED = 1u << 7,      /* current state not durable at required level */
    LV_OUTBOX_FLAG_CONFLICT_ISOLATED = 1u << 8,  /* conflicting evidence/backfill isolated */
    LV_OUTBOX_FLAG_RESPONSIBILITY_TRANSFERRED = 1u << 9,
    LV_OUTBOX_FLAG_QUERY_PROVEN_NOT_HAPPENED = 1u << 10, /* query evidence: no external effect happened */
    LV_OUTBOX_FLAG_SEND_ATTEMPTED = 1u << 11,    /* at least one adapter send call happened */
    LV_OUTBOX_FLAG_DEADLINE_EXCEEDED = 1u << 12,
    LV_OUTBOX_FLAG_RESOLVED_BY_BACKFILL = 1u << 13,
    LV_OUTBOX_FLAG_RESOLVED_BY_QUERY = 1u << 14,
    LV_OUTBOX_FLAG_RESOLVED_BY_COMPENSATION = 1u << 15,
    LV_OUTBOX_FLAG_HANDOVER_RECORDED = 1u << 16,
    LV_OUTBOX_FLAG_RESERVED_MASK = ~0x1FFFFu
};

/* Outbox record. Returned record fields pointing to strings/bytes/evidence are
 * borrowed from service-owned storage until the next call/close. Payload is
 * the stored payload bytes (borrowed). */
typedef struct lv_outbox_record {
    uint32_t struct_size;
    uint32_t flags;          /* LV_OUTBOX_FLAG_* */
    uint32_t state;          /* lv_outbox_state */
    uint32_t pending_reason; /* lv_outbox_pending_reason */
    uint32_t idempotent;     /* 0/1 */
    uint32_t queryable;      /* 0/1 */
    uint32_t send_attempted; /* 0/1: an adapter send call was made */
    uint32_t reserved0;
    uint64_t record_id;      /* stable service id; non-zero */
    uint64_t record_generation; /* monotonic per record; starts at 1 */
    lv_op_id op;             /* operation id; unique within record set */
    uint64_t contribution_id;/* allowed effect/contribution; 0 only for FAULT_REPORT */
    uint64_t fault_id;       /* non-zero only for FAULT_REPORT */
    lv_cell_id domain;       /* owner domain cell (valid) */
    lv_cell_id task;         /* task cell; zero if none */
    lv_cell_id instance;     /* instance cell (valid) */
    uint64_t execution_generation;
    const char *target_ref;  /* non-empty target/subject reference */
    uint64_t target_ref_hash;
    uint64_t target_generation;
    uint64_t expected_version; /* 0 if none */
    lv_bytes_in payload;     /* persisted payload bytes; may be empty */
    uint64_t payload_digest; /* FNV-1a 64 of payload */
    uint64_t payload_len;
    uint32_t payload_codec;
    uint32_t reserved1;
    uint64_t input_version;
    const char *idempotency_scope;
    uint64_t idempotency_scope_hash;
    const char *dedup_key;
    uint64_t dedup_key_hash;
    uint64_t disposal_ref;    /* disposal template/record reference; 0 if none */
    uint64_t compensation_ref;/* compensation reference; 0 if none */
    uint64_t auth_ref;        /* authorization/admission reference; non-zero */
    const char *responsible;  /* current responsible party; non-empty */
    uint64_t responsible_hash;
    uint64_t handover_ref;    /* takeover evidence; 0 if none */
    const char *adapter_id;
    uint64_t adapter_id_hash;
    uint32_t adapter_version;
    uint32_t adapter_caps;
    uint32_t resolution;      /* lv_resolution: UNKNOWN/COMMITTED/ROLLED_BACK */
    uint32_t attempts;        /* send attempts made (bounded by max_attempts) */
    uint32_t max_attempts;    /* >= 1 */
    uint32_t conflict_isolated;/* 1 iff conflict evidence isolated */
    uint64_t send_claim_owner;/* execution generation holding send right; 0 none */
    uint64_t send_claim_id;   /* non-zero while claim held */
    const char *external_ref; /* adapter external id/receipt reference; may be NULL */
    uint64_t external_ref_hash;
    lv_evidence receipt;      /* receipt/evidence */
    lv_evidence evidence;     /* record/query/backfill evidence */
    lv_err last_status;
    lv_reason last_reason;
    uint64_t reserved2;
    lv_mono_time next_retry_at; /* zero = no scheduled retry */
    lv_mono_time deadline;      /* zero = none; expiry now >= deadline */
    lv_mono_time response_deadline; /* per-attempt response bound; zero = none */
    lv_mono_time created_at;
    lv_mono_time updated_at;
    uint64_t required_durability; /* AT1/AT2 */
    uint32_t achieved_durability;
    uint32_t persisted;       /* 1 iff current state durable at required level */
    uint64_t record_digest;   /* FNV-1a 64 over canonical record content */
    uint64_t reserved3;
} lv_outbox_record;

/* ------------------------------------------------------------ adapter reg */

enum {
    LV_OUTBOX_ADAPTER_REG_FLAG_NONE = 0,
    LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN = 1u << 0, /* kernel builtin; no user load/guard hold */
    LV_OUTBOX_ADAPTER_REG_FLAG_RESERVED_MASK = ~1u
};

typedef struct lv_outbox_adapter_reg {
    uint32_t struct_size;
    uint32_t flags; /* LV_OUTBOX_ADAPTER_REG_FLAG_* */
    uint64_t load_id; /* user adapter load id; required for non-builtin */
    lv_cell_id cell;  /* adapter cell; zero for builtin */
    const lv_outbox_adapter_ops *ops; /* required; validated on register */
    uint64_t reserved;
} lv_outbox_adapter_reg;

typedef struct lv_outbox_adapter_info {
    uint32_t struct_size;
    uint32_t flags;
    const char *id;       /* borrowed */
    uint64_t id_hash;
    uint32_t version;
    uint32_t caps;
    uint32_t path_class;
    uint32_t builtin;
    uint64_t load_id;
    lv_cell_id cell;
    uint64_t hold_id;     /* retire guard hold; 0 for builtin */
    uint64_t reserved;
} lv_outbox_adapter_info;

/* ------------------------------------------------------------ submit etc. */

enum {
    LV_OUTBOX_SUBMIT_FLAG_NONE = 0,
    LV_OUTBOX_SUBMIT_FLAG_ALLOWED_EFFECT = 1u << 0, /* gate-admitted external effect (required unless FAULT_REPORT) */
    LV_OUTBOX_SUBMIT_FLAG_FAULT_REPORT = 1u << 1,   /* external fault report; requires fault_id + auth_ref */
    LV_OUTBOX_SUBMIT_FLAG_COMPENSATION = 1u << 2,   /* forward compensation action; allowed+authorized */
    LV_OUTBOX_SUBMIT_FLAG_BLOCKED_ATTEMPT = 1u << 3,/* must be rejected: blocked attempts never enter outbox */
    LV_OUTBOX_SUBMIT_FLAG_RESERVED_MASK = ~0x0Fu
};

typedef struct lv_outbox_submit_request {
    uint32_t struct_size;
    uint32_t flags; /* LV_OUTBOX_SUBMIT_FLAG_* */
    lv_op_id op;    /* required; unique */
    uint64_t contribution_id; /* allowed effect/contribution; 0 only for FAULT_REPORT */
    uint64_t fault_id; /* required for FAULT_REPORT; 0 otherwise */
    lv_cell_id domain;
    lv_cell_id task;
    lv_cell_id instance;
    uint64_t execution_generation;
    const char *target_ref; /* non-empty */
    uint64_t target_generation;
    uint64_t expected_version;
    lv_bytes_in payload;    /* optional; <= LVMPS_OUTBOX_PAYLOAD_MAX */
    uint32_t payload_codec;
    uint32_t reserved0;
    uint64_t input_version;
    const char *idempotency_scope; /* required if idempotent */
    const char *dedup_key;         /* required if idempotent */
    uint32_t idempotent; /* 0/1 */
    uint32_t queryable;  /* 0/1 */
    uint64_t disposal_ref;
    uint64_t compensation_ref;
    uint64_t auth_ref;   /* non-zero authorization/admission reference */
    const char *responsible; /* non-empty */
    const char *adapter_id;  /* non-empty; adapter chosen for send/query/compensate */
    uint64_t adapter_id_hash;
    uint32_t adapter_version; /* non-zero */
    uint32_t max_attempts;    /* >= 1 */
    lv_mono_time deadline;    /* zero = none */
    lv_mono_time response_deadline; /* zero = none */
    lv_mono_time now;
    uint32_t required_durability; /* AT1 or AT2 */
    uint32_t reserved1;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_outbox_submit_request;

typedef struct lv_outbox_arm_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t record_id; /* 0 = match by op */
    lv_op_id op;        /* zero = match by record_id */
    uint64_t expected_record_generation; /* 0 = current */
    uint64_t execution_generation; /* non-zero; owner of the send claim */
    lv_mono_time now;
    uint32_t required_durability; /* AT1/AT2 */
    uint32_t reserved;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_outbox_arm_request;

typedef struct lv_outbox_persist_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t record_id;
    lv_op_id op;
    uint64_t expected_record_generation;
    uint64_t requester_id_hash; /* optional */
    lv_mono_time now;
    uint32_t required_durability;
    uint32_t reserved;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_outbox_persist_request;

typedef struct lv_outbox_send_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t record_id;
    lv_op_id op;
    uint64_t expected_record_generation;
    uint64_t execution_generation; /* must match send claim owner */
    uint64_t send_claim_id;        /* must match held claim */
    lv_mono_time now;
    lv_mono_time deadline; /* 0 -> record.deadline; expiry now >= deadline */
    uint32_t budget_steps;
    uint32_t required_durability; /* AT1/AT2 */
    lv_evidence evidence;
    uint64_t reserved;
} lv_outbox_send_request;

enum {
    LV_OUTBOX_SEND_FLAG_NONE = 0,
    LV_OUTBOX_SEND_FLAG_SENT = 1u << 0,
    LV_OUTBOX_SEND_FLAG_CONFIRMED = 1u << 1,      /* receipt verified */
    LV_OUTBOX_SEND_FLAG_ACCEPTED = 1u << 2,       /* accepted; execution pending */
    LV_OUTBOX_SEND_FLAG_NOT_SENT = 1u << 3,       /* known no external effect */
    LV_OUTBOX_SEND_FLAG_UNKNOWN = 1u << 4,        /* may have happened */
    LV_OUTBOX_SEND_FLAG_PENDING = 1u << 5,
    LV_OUTBOX_SEND_FLAG_ADAPTER_UNAVAILABLE = 1u << 6,
    LV_OUTBOX_SEND_FLAG_DEADLINE_EXPIRED = 1u << 7,
    LV_OUTBOX_SEND_FLAG_PERSIST_FAILED = 1u << 8, /* durable SENT/result write failed; do not claim completion */
    LV_OUTBOX_SEND_FLAG_RESERVED_MASK = ~0x1FFu
};

typedef struct lv_outbox_send_result {
    uint32_t struct_size;
    uint32_t flags;          /* LV_OUTBOX_SEND_FLAG_* */
    uint32_t adapter_outcome;/* lv_outbox_send_outcome (adapter-reported; 0 if not called) */
    uint32_t reserved;
    lv_outbox_record record; /* resulting record (borrowed fields) */
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved2;
} lv_outbox_send_result;

/* Read-only query operation. Does not send. Query evidence may CONFIRM or
 * prove NOT_HAPPENED; it never turns unavailable/indeterminate into NOT_HAPPENED. */
typedef struct lv_outbox_query_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t record_id;
    lv_op_id op;
    uint64_t expected_record_generation;
    uint64_t requester_id_hash;
    lv_mono_time now;
    lv_mono_time deadline;
    uint32_t budget_steps;
    uint32_t required_durability;
    lv_evidence evidence;
    uint64_t reserved;
} lv_outbox_query_request;

enum {
    LV_OUTBOX_QUERY_FLAG_NONE = 0,
    LV_OUTBOX_QUERY_FLAG_QUERYED = 1u << 0,
    LV_OUTBOX_QUERY_FLAG_CONFIRMED = 1u << 1,
    LV_OUTBOX_QUERY_FLAG_PROVEN_NOT_HAPPENED = 1u << 2,
    LV_OUTBOX_QUERY_FLAG_STILL_PENDING = 1u << 3,
    LV_OUTBOX_QUERY_FLAG_UNAVAILABLE = 1u << 4,
    LV_OUTBOX_QUERY_FLAG_RESERVED_MASK = ~0x1Fu
};

typedef struct lv_outbox_query_result {
    uint32_t struct_size;
    uint32_t flags;   /* LV_OUTBOX_QUERY_FLAG_* */
    uint32_t outcome; /* lv_outbox_query_outcome */
    uint32_t reserved;
    lv_outbox_record record;
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved2;
} lv_outbox_query_result;

enum {
    LV_OUTBOX_RETRY_FLAG_NONE = 0,
    LV_OUTBOX_RETRY_FLAG_REPLAYED = 1u << 0,       /* adapter send was invoked for this retry */
    LV_OUTBOX_RETRY_FLAG_REFUSED = 1u << 1,        /* no send; policy refused */
    LV_OUTBOX_RETRY_FLAG_QUERYED = 1u << 2,
    LV_OUTBOX_RETRY_FLAG_RESOLVED = 1u << 3,       /* evidence resolved record; no replay */
    LV_OUTBOX_RETRY_FLAG_ALREADY_SETTLED = 1u << 4,/* terminal record; idempotent no-op */
    LV_OUTBOX_RETRY_FLAG_ATTEMPTS_EXHAUSTED = 1u << 5,
    LV_OUTBOX_RETRY_FLAG_DEADLINE_EXPIRED = 1u << 6,
    LV_OUTBOX_RETRY_FLAG_RESERVED_MASK = ~0x7Fu
};

typedef struct lv_outbox_retry_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t record_id;
    lv_op_id op;
    uint64_t expected_record_generation;
    uint64_t execution_generation; /* non-zero; new send try owner */
    uint64_t auth_ref;             /* non-zero; NEW authorization for any replay */
    uint64_t requester_id_hash;
    lv_mono_time now;
    lv_mono_time deadline;         /* 0 -> record.deadline */
    uint32_t budget_steps;
    uint32_t required_durability;
    lv_evidence evidence;
    uint64_t reserved;
} lv_outbox_retry_request;

typedef struct lv_outbox_retry_result {
    uint32_t struct_size;
    uint32_t flags;   /* LV_OUTBOX_RETRY_FLAG_* */
    uint32_t query_outcome; /* lv_outbox_query_outcome; 0 if no query */
    uint32_t adapter_outcome; /* lv_outbox_send_outcome; 0 if no send */
    lv_outbox_record record;
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved;
} lv_outbox_retry_result;

enum {
    LV_OUTBOX_COMPENSATE_FLAG_NONE = 0,
    LV_OUTBOX_COMPENSATE_FLAG_COMPENSATED = 1u << 0, /* verified; RESOLVED(ROLLED_BACK) */
    LV_OUTBOX_COMPENSATE_FLAG_FAILED = 1u << 1,
    LV_OUTBOX_COMPENSATE_FLAG_UNKNOWN = 1u << 2,
    LV_OUTBOX_COMPENSATE_FLAG_NOT_APPLIED = 1u << 3,
    LV_OUTBOX_COMPENSATE_FLAG_NOT_RESPONSIBLE = 1u << 4,
    LV_OUTBOX_COMPENSATE_FLAG_PERSIST_FAILED = 1u << 5,
    LV_OUTBOX_COMPENSATE_FLAG_RESERVED_MASK = ~0x3Fu
};

typedef struct lv_outbox_compensate_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t record_id;
    lv_op_id op;
    uint64_t expected_record_generation;
    uint64_t execution_generation;
    uint64_t auth_ref; /* non-zero; new authorization for the forward compensation */
    uint64_t requester_id_hash; /* non-zero; must match responsible if transferred */
    lv_mono_time now;
    lv_mono_time deadline;
    uint32_t budget_steps;
    uint32_t required_durability;
    lv_evidence evidence;
    uint64_t reserved;
} lv_outbox_compensate_request;

typedef struct lv_outbox_compensate_result {
    uint32_t struct_size;
    uint32_t flags;   /* LV_OUTBOX_COMPENSATE_FLAG_* */
    uint32_t adapter_outcome; /* lv_outbox_compensate_outcome; 0 if not called */
    uint32_t reserved;
    lv_outbox_record record;
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved2;
} lv_outbox_compensate_result;

typedef struct lv_outbox_withdraw_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t record_id;
    lv_op_id op;
    uint64_t expected_record_generation;
    uint64_t requester_id_hash; /* non-zero; must match responsible if transferred */
    lv_mono_time now;
    uint32_t required_durability;
    uint32_t reserved;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_outbox_withdraw_request;

/* Backfill (external evidence) records. Same semantics as recovery backfill:
 * validate the whole batch first; consistent duplicate idempotent; conflict
 * isolated with prior state/resolution preserved; UNKNOWN rejected. */
typedef struct lv_outbox_backfill {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t record_id; /* 0 = match by op */
    lv_op_id op;
    uint64_t expected_record_generation; /* 0 = current */
    const char *target_ref; /* optional; non-empty must match record target */
    uint64_t target_ref_hash;
    uint64_t expected_version; /* non-zero must match record expected_version */
    uint32_t resolution; /* COMMITTED or ROLLED_BACK (lv_resolution); UNKNOWN rejected */
    uint32_t reserved0;
    const char *source; /* non-empty evidence source */
    lv_evidence evidence; /* non-empty source evidence */
    uint64_t reserved1;
} lv_outbox_backfill;

enum {
    LV_OUTBOX_BACKFILL_FLAG_NONE = 0,
    LV_OUTBOX_BACKFILL_FLAG_CONFLICT_ISOLATED = 1u << 0,
    LV_OUTBOX_BACKFILL_FLAG_RESERVED_MASK = ~1u
};

typedef struct lv_outbox_backfill_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_OUTBOX_BACKFILL_FLAG_* */
    uint32_t accepted;
    uint32_t idempotent;
    uint32_t conflicted;
    uint32_t reserved;
    lv_op_id first_conflict_op;
    lv_diag diag;
    uint64_t reserved2;
} lv_outbox_backfill_result;

typedef struct lv_outbox_handover_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id scope;      /* domain/subject cell scope; valid */
    uint64_t domain_id;    /* 0 = all domains of scope; else exact */
    uint64_t execution_generation;
    const char *old_responsible; /* non-empty; must match each selected record */
    const char *new_responsible; /* non-empty; != old */
    uint64_t old_control_generation;
    uint64_t new_control_generation; /* must be > old */
    const lv_op_id *ops;   /* optional explicit set; NULL/0 = all pending/unknown of scope */
    uint32_t op_count;
    uint32_t required_durability;
    const char *acceptance_ref; /* non-empty or takeover_evidence.len > 0 */
    lv_evidence takeover_evidence;
    lv_mono_time now;
    uint64_t reserved;
} lv_outbox_handover_request;

enum {
    LV_OUTBOX_HANDOVER_FLAG_NONE = 0,
    LV_OUTBOX_HANDOVER_FLAG_ACCEPTED = 1u << 0,
    LV_OUTBOX_HANDOVER_FLAG_OLD_LOST_WRITE = 1u << 1,
    LV_OUTBOX_HANDOVER_FLAG_RESERVED_MASK = ~3u
};

typedef struct lv_outbox_handover_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_OUTBOX_HANDOVER_FLAG_* */
    uint32_t transferred;
    uint32_t remaining;
    uint64_t handover_ref;
    uint64_t ledger_sequence;
    lv_evidence evidence;
    uint64_t reserved;
} lv_outbox_handover_result;

typedef struct lv_outbox_pending_filter {
    uint32_t struct_size;
    uint32_t flags; /* LV_OUTBOX_PENDING_FILTER_FLAG_* */
    uint64_t domain_id; /* 0 = all */
    lv_cell_id task;    /* zero = any */
    lv_op_id op;        /* zero = any */
    uint32_t state_mask;/* bitmask over lv_outbox_state; 0 = unresolved external set {SENT,UNKNOWN,PENDING} */
    uint32_t reserved;
} lv_outbox_pending_filter;

enum {
    LV_OUTBOX_PENDING_FILTER_FLAG_NONE = 0,
    LV_OUTBOX_PENDING_FILTER_FLAG_INCLUDE_UNSENT = 1u << 0, /* include INTENT/ARMED as unsent responsibility */
    LV_OUTBOX_PENDING_FILTER_FLAG_RESERVED_MASK = ~1u
};

typedef struct lv_outbox_filter {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t state_mask; /* 0 = all states */
    uint32_t reserved;
    uint64_t domain_id; /* 0 = all */
    lv_cell_id task;
    lv_op_id op;
} lv_outbox_filter;

typedef struct lv_outbox_stats {
    uint64_t records;
    uint64_t by_state[10]; /* index = lv_outbox_state (1..9) */
    uint64_t submitted;
    uint64_t idempotent_submits;
    uint64_t armed;
    uint64_t sends;
    uint64_t confirmed;
    uint64_t unknown;
    uint64_t pending;
    uint64_t not_sent;
    uint64_t withdrawn;
    uint64_t resolved;
    uint64_t queries;
    uint64_t retries;
    uint64_t retry_refusals;
    uint64_t compensations;
    uint64_t backfills;
    uint64_t handovers;
    uint64_t conflicts;
    uint64_t adapters;
    uint64_t fault_unrecorded;
} lv_outbox_stats;

typedef struct lv_outbox lv_outbox;

typedef struct lv_outbox_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;             /* required */
    const lv_store_ops *store;   /* required: durable intent/state/payload */
    lv_store *store_handle;      /* required */
    const lv_faults_ops *faults; /* required: fault facts/audit */
    lv_faults *faults_handle;    /* required */
    const lv_retire_guard_ops *retire; /* optional; required to register non-builtin adapters */
    uint64_t writer_id;          /* non-zero journal writer id */
    uint32_t max_records;        /* 1..LVMPS_OUTBOX_MAX_RECORDS */
    uint32_t max_adapters;       /* 1..LVMPS_OUTBOX_MAX_ADAPTERS */
    uint32_t default_required_durability; /* AT1/AT2; used when request passes 0 */
    uint32_t reserved;
    lv_err (*clock)(void *ctx, lv_mono_time *out); /* required */
    void *clock_ctx;
    uint64_t reserved2;
} lv_outbox_config;

typedef struct lv_outbox_ops {
    uint32_t api_version; /* LVMPS_OUTBOX_API_VERSION */
    uint32_t struct_size;
    void *ctx;

    lv_err (*open)(void *ctx, const lv_outbox_config *cfg,
                   lv_outbox **out, lv_diag *diag);
    lv_err (*close)(lv_outbox *outbox, lv_diag *diag);

    /* Adapter host. */
    lv_err (*register_adapter)(lv_outbox *outbox,
                               const lv_outbox_adapter_reg *reg,
                               lv_outbox_adapter_info *out, lv_diag *diag);
    lv_err (*unregister_adapter)(lv_outbox *outbox, uint64_t adapter_id_hash,
                                 uint32_t adapter_version,
                                 lv_diag *diag);
    lv_err (*list_adapters)(const lv_outbox *outbox,
                            lv_outbox_adapter_info *out, uint32_t cap,
                            uint32_t *out_count, lv_diag *diag);

    /* Submit durable intent (only allowed external effects/fault reports;
     * blocked attempts rejected with zero record). Same op+content is
     * idempotent; same op+different content is a conflict. If required intent
     * persistence fails, out carries persisted=0/NOT_PERSISTED and an error is
     * returned; no send is allowed until persist succeeds. */
    lv_err (*submit)(lv_outbox *outbox,
                     const lv_outbox_submit_request *request,
                     lv_outbox_record *out, lv_diag *diag);

    /* Persist an unpersisted record (or verify current durability). */
    lv_err (*persist)(lv_outbox *outbox,
                      const lv_outbox_persist_request *request,
                      lv_outbox_record *out, lv_diag *diag);

    /* Claim the single send right and move durable INTENT/NOT_SENT to ARMED.
     * Requires persisted intent; a different execution generation cannot arm
     * while a claim is held. */
    lv_err (*arm)(lv_outbox *outbox, const lv_outbox_arm_request *request,
                  lv_outbox_record *out, lv_diag *diag);

    /* Send an ARMED record: persist SENT first, invoke the adapter outside
     * locks, then record acceptance/confirmation/unknown/not-sent. Never
     * reports completion without evidence. */
    lv_err (*send)(lv_outbox *outbox, const lv_outbox_send_request *request,
                   lv_outbox_send_result *out, lv_diag *diag);

    /* Read-only query; no send. */
    lv_err (*query)(lv_outbox *outbox,
                    const lv_outbox_query_request *request,
                    lv_outbox_query_result *out, lv_diag *diag);

    /* Retry under the policy table (query first when queryable; idempotent
     * replay only within scope+dedup and with new authorization; otherwise
     * refuse/keep pending). Terminal records are idempotent no-ops. */
    lv_err (*retry)(lv_outbox *outbox,
                    const lv_outbox_retry_request *request,
                    lv_outbox_retry_result *out, lv_diag *diag);

    /* Forward compensation for an applied external effect (CONFIRMED or
     * RESOLVED COMMITTED), authorized; verified result -> RESOLVED
     * ROLLED_BACK (happened and compensated). */
    lv_err (*compensate)(lv_outbox *outbox,
                         const lv_outbox_compensate_request *request,
                         lv_outbox_compensate_result *out, lv_diag *diag);

    /* Withdraw before any send (INTENT/ARMED/NOT_SENT); a sent message cannot
     * be withdrawn. */
    lv_err (*withdraw)(lv_outbox *outbox,
                       const lv_outbox_withdraw_request *request,
                       lv_outbox_record *out, lv_diag *diag);

    /* External evidence backfill (batch). */
    lv_err (*backfill)(lv_outbox *outbox,
                       const lv_outbox_backfill *records, uint32_t count,
                       lv_outbox_backfill_result *out, lv_diag *diag);

    /* Responsibility handover for pending/unknown records. */
    lv_err (*handover)(lv_outbox *outbox,
                       const lv_outbox_handover_request *request,
                       lv_outbox_handover_result *out, lv_diag *diag);

    /* Export pending/unknown records as lv_pending_item for recovery/pending
     * ledger. Never marks them resolved. */
    lv_err (*export_pending)(const lv_outbox *outbox,
                             const lv_outbox_pending_filter *filter,
                             lv_pending_item *out, uint32_t cap,
                             uint32_t *out_count, lv_diag *diag);

    /* Query records. */
    lv_err (*get_record)(const lv_outbox *outbox, uint64_t record_id,
                         lv_op_id op, lv_outbox_record *out, lv_diag *diag);
    lv_err (*list_records)(const lv_outbox *outbox,
                           const lv_outbox_filter *filter,
                           lv_outbox_record *out, uint32_t cap,
                           uint32_t *out_count, lv_diag *diag);

    lv_err (*stats)(const lv_outbox *outbox, lv_outbox_stats *out,
                    lv_diag *diag);
} lv_outbox_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_OUTBOX_H */

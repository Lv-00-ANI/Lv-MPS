/* lv-MPS v1.11 internal contract: outbox service, record/journal codecs and
 * adapter host (M6a.B, kplug.outbox).
 *
 * NOT a public include/lvmps ABI. Shared only between the outbox service
 * sources under src/v111/kernel/outbox/ and the M6a implementation-side tests.
 * The public contract is include/lvmps/kernel/outbox.h (state machine, records,
 * submit/persist/arm/send/query/retry/compensate/withdraw/backfill/handover/
 * export_pending, adapter ABI from include/lvmps/plugin/disposal.h).
 *
 * Ownership boundaries:
 *   - authorization/admission/effects: kplug.effects (kernel/effect.h); the
 *     outbox only accepts already-allowed external effects/fault reports with
 *     a non-zero authorization reference and never authorizes anything itself.
 *   - durable storage: kernel/store.h (journal + ARTIFACT_DEV object area for
 *     payloads too large for one journal record). Records/journal payloads are
 *     never stored in git.
 *   - fault facts/audit: kernel/fault.h (lv_faults_ops; full facts, default
 *     containment recorded; outbox never calls disposal plugins directly).
 *   - adapter plugins: plugin/disposal.h lv_outbox_adapter_ops; user adapters
 *     are registered with load_id/cell and held with a retire-guard PLUGIN
 *     hold. Callbacks run outside all outbox locks and never decide state.
 *   - recovery pending ledger: kernel/recovery.h lv_pending_item (export_pending
 *     is read-only and never marks an item resolved).
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_OUTBOX_H
#define LVMPS_INTERNAL_OUTBOX_H

#include <lvmps/common.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/outbox.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/store.h>
#include <lvmps/plugin/disposal.h>

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_OUTBOX_COMPONENT "kplug.outbox"
#define LVMPS_OUTBOX_COMPONENT_VERSION 1u
#define LVMPS_OUTBOX_RECORD_MAGIC "LVMPS-OR"
#define LVMPS_OUTBOX_JOURNAL_MAGIC "LVMPS-OBJ"
#define LVMPS_OUTBOX_FORMAT_V1 1u
#define LVMPS_OUTBOX_EVIDENCE_MAX 512u
#define LVMPS_OUTBOX_INLINE_PAYLOAD_MAX (768u * 1024u)
#define LVMPS_OUTBOX_ADAPTER_ID_MAX 128u
#define LVMPS_OUTBOX_TEXT_MAX 96u
#define LVMPS_OUTBOX_JOURNAL_MAX_COUNT LVMPS_OUTBOX_MAX_RECORDS

/* Service module entry points (library symbols; kplug.outbox wiring and
 * M3/M6c host wiring resolve these). lvmps_outbox_ops_v1 returns the ops table
 * whose ctx is ignored: open() creates the handle from cfg. */
const lv_outbox_ops *lvmps_outbox_ops_v1(void);

/* ------------------------------------------------------------ evidence */

typedef struct ob_ev {
    uint32_t kind;    /* lv_evidence_kind */
    uint32_t version;
    uint32_t len;
    uint32_t flags;
    uint64_t digest;  /* FNV-1a 64 of data */
    uint8_t data[LVMPS_OUTBOX_EVIDENCE_MAX];
} ob_ev;

/* Copy an input evidence envelope (args checked; digest recomputed/verified).
 * Returns 1 if valid, 0 if invalid. */
int ob_ev_from_input(ob_ev *dst, const lv_evidence *src);
/* Validate an evidence already stored in ob_ev form (length/digest/kind). */
int ob_ev_valid(const ob_ev *ev);
/* Materialize a borrowed lv_evidence view over the record-owned bytes. */
lv_evidence ob_ev_view(const ob_ev *ev);
int ob_ev_empty(const ob_ev *ev);

/* ------------------------------------------------------------- records */

typedef struct ob_record {
    uint32_t flags;          /* LV_OUTBOX_FLAG_* (public + canonical) */
    uint32_t state;          /* lv_outbox_state */
    uint32_t pending_reason; /* lv_outbox_pending_reason */
    uint32_t idempotent;
    uint32_t queryable;
    uint32_t send_attempted;
    uint64_t record_id;
    uint64_t record_generation;
    lv_op_id op;
    uint64_t contribution_id;
    uint64_t fault_id;
    lv_cell_id domain;
    lv_cell_id task;
    lv_cell_id instance;
    uint64_t execution_generation;
    char target_ref[LVMPS_OUTBOX_TARGET_REF_MAX + 1u];
    uint64_t target_ref_hash;
    uint64_t target_generation;
    uint64_t expected_version;
    uint8_t *payload;        /* malloc'd; length payload_len */
    uint32_t payload_len;
    uint64_t payload_digest;
    uint32_t payload_codec;
    uint32_t payload_offloaded; /* 1: payload bytes stored as store object */
    uint64_t input_version;
    char idem_scope[LVMPS_OUTBOX_SCOPE_MAX + 1u];
    uint64_t idem_scope_hash;
    char dedup_key[LVMPS_OUTBOX_DEDUP_MAX + 1u];
    uint64_t dedup_key_hash;
    uint64_t disposal_ref;
    uint64_t compensation_ref;
    uint64_t auth_ref;
    char responsible[LVMPS_OUTBOX_RESPONSIBLE_MAX + 1u];
    uint64_t responsible_hash;
    uint64_t handover_ref;
    char adapter_id[LVMPS_OUTBOX_ADAPTER_ID_MAX + 1u];
    uint64_t adapter_id_hash;
    uint32_t adapter_version;
    uint32_t adapter_caps;
    uint32_t resolution;
    uint32_t attempts;
    uint32_t max_attempts;
    uint32_t conflict_isolated;
    uint64_t send_claim_owner;
    uint64_t send_claim_id;
    char external_ref[LVMPS_OUTBOX_EXTERNAL_REF_MAX + 1u];
    uint64_t external_ref_hash;
    ob_ev receipt;
    ob_ev evidence;
    uint32_t last_status;
    uint32_t last_reason;
    lv_mono_time next_retry_at;
    lv_mono_time deadline;
    lv_mono_time response_deadline;
    lv_mono_time created_at;
    lv_mono_time updated_at;
    uint32_t required_durability;
    uint32_t achieved_durability;
    uint32_t persisted;
    uint64_t record_digest;  /* FNV-1a 64 over canonical record bytes */
    uint64_t content_hash;   /* FNV-1a 64 over canonical submit content */
    /* runtime-only state (not persisted) */
    uint32_t in_use;
    uint32_t claim_active;   /* 1 while an adapter send is in flight */
    char disposition_text[40];
    char deadline_text[LVMPS_OUTBOX_TEXT_MAX];
} ob_record;

typedef struct ob_adapter {
    uint32_t used;
    uint32_t builtin;
    char id[LVMPS_OUTBOX_ADAPTER_ID_MAX + 1u];
    uint64_t id_hash;
    uint32_t version;
    uint32_t caps;
    uint32_t path_class;
    uint64_t load_id;
    lv_cell_id cell;
    uint64_t hold_id;
    const lv_outbox_adapter_ops *ops;
} ob_adapter;

typedef struct lv_outbox {
    lv_outbox_ops ops; /* first member: ops.ctx == this */
    pthread_mutex_t lock;
    lv_outbox_config cfg;
    lv_arena *arena;
    const lv_store_ops *store;
    lv_store *store_handle;
    const lv_faults_ops *faults;
    lv_faults *faults_handle;
    const lv_retire_guard_ops *retire;
    uint64_t writer_id;
    uint32_t max_records;
    uint32_t max_adapters;
    uint32_t default_required_durability;
    uint32_t store_effective_durability;
    lv_err (*clock)(void *ctx, lv_mono_time *out);
    void *clock_ctx;
    ob_record *records;
    uint32_t record_count;
    ob_adapter *adapters;
    uint32_t adapter_count;
    uint64_t next_record_id;
    uint64_t next_handover_ref;
    lv_outbox_stats stats;
} lv_outbox;

/* --------------------------------------------------------- diagnostics */

/* Set an error triple on diag (preserving already-set LV_DIAG_FLAG_* flags). */
lv_err ob_fail(lv_diag *diag, lv_err err, lv_reason reason,
               const char *detail, const char *location);
/* Set a success detail (e.g. outbox.idempotent) without changing status. */
void ob_ok_detail(lv_diag *diag, const char *detail);
void ob_diag_flag(lv_diag *diag, uint32_t flag);
void ob_diag_copy(lv_diag *dst, const lv_diag *src);

/* ------------------------------------------------------------- helpers */

int ob_cell_eq(lv_cell_id a, lv_cell_id b);
int ob_cell_zero(lv_cell_id a);
int ob_op_eq(lv_op_id a, lv_op_id b);
int ob_op_zero(lv_op_id a);
uint64_t ob_hash_str(const char *s);
int ob_str_copy(char *dst, size_t cap, const char *src);
int ob_str_valid(const char *s, size_t max_len); /* non-NULL, non-empty, <= max */

/* Time: request now if valid boot generation, else configured clock. */
lv_err ob_now(const lv_outbox *ob, const lv_mono_time *req_now,
              lv_mono_time *out, lv_diag *diag);
/* Validate a deadline relative to now (same boot generation). Returns 1 if
 * expired (now >= deadline), 0 if not expired, -1 on clock-basis error
 * (different boot generation; diag set to LEASE_EXPIRED/outbox.deadline_expired). */
int ob_deadline_state(lv_mono_time now, lv_mono_time deadline,
                      lv_diag *diag);

/* Resolve/validate required durability (AT1/AT2 only) against store. */
lv_err ob_required_dur(lv_outbox *ob, uint32_t requested, uint32_t fallback,
                       uint32_t *out, lv_diag *diag);

ob_record *ob_find_by_id(lv_outbox *ob, uint64_t record_id);
ob_record *ob_find_by_op(lv_outbox *ob, lv_op_id op);
lv_err ob_resolve(lv_outbox *ob, uint64_t record_id, lv_op_id op,
                  ob_record **out, lv_diag *diag);
lv_err ob_check_expected(const ob_record *rec, uint64_t expected,
                         lv_diag *diag);
void ob_materialize(const ob_record *rec, lv_outbox_record *dst);
void ob_fill_text(ob_record *rec);

/* Canonical content hash for submit idempotency/conflict detection. */
uint64_t ob_content_digest(const ob_record *rec);

/* Durability: publish payload object (if offloaded) and append a record
 * snapshot / batch snapshot to the journal. On failure the record(s) are left
 * persisted=0 with NOT_PERSISTED and the canonical digest filled. */
lv_err ob_persist_record(lv_outbox *ob, ob_record *rec, uint32_t req_dur,
                         lv_diag *diag);
lv_err ob_persist_batch(lv_outbox *ob, ob_record *const *recs, uint32_t count,
                        uint32_t req_dur, uint64_t *out_sequence,
                        lv_diag *diag);

/* Adapter host operations (ops table entry points; lock inside). */
lv_err ob_register_adapter(lv_outbox *ob, const lv_outbox_adapter_reg *reg,
                           lv_outbox_adapter_info *out, lv_diag *diag);
lv_err ob_unregister_adapter(lv_outbox *ob, uint64_t adapter_id_hash,
                             uint32_t adapter_version, lv_diag *diag);
lv_err ob_list_adapters(const lv_outbox *ob, lv_outbox_adapter_info *out,
                        uint32_t cap, uint32_t *out_count, lv_diag *diag);

/* Adapter lookup by identity (registration order irrelevant). */
lv_err ob_find_adapter(lv_outbox *ob, uint64_t id_hash, uint32_t version,
                       ob_adapter **out);
ob_adapter *ob_find_adapter_ptr(lv_outbox *ob, uint64_t id_hash,
                                uint32_t version);

/* Fault facts / external fault report auditing. All are best effort: on
 * failure they increment fault_unrecorded and set LV_DIAG_FLAG_FAULT_UNRECORDED
 * on diag (the record/outcome is never silently dropped or completed). */
lv_err ob_emit_fault_rec(lv_outbox *ob, const ob_record *rec, uint32_t phase,
                         uint32_t category, uint32_t reason, lv_evidence ev,
                         const char *detail, uint32_t fallback_used,
                         lv_diag *diag);
lv_err ob_emit_fault_blocked(lv_outbox *ob,
                             const lv_outbox_submit_request *req,
                             uint32_t category, uint32_t reason,
                             const char *detail, lv_diag *diag);
lv_err ob_fault_audit_external(lv_outbox *ob, const ob_record *rec,
                               uint32_t report_state, uint32_t kind,
                               lv_evidence ev, const char *detail,
                               lv_diag *diag);

/* ------------------------------------------------- internal operations */

/* Send one ARMED record (claim already held). Persists SENT first, calls the
 * adapter outside locks, applies the result. Used by send() and retry(). */
lv_err ob_send_armed(lv_outbox *ob, ob_record *rec, uint64_t exec_gen,
                     uint64_t claim_id, lv_mono_time now,
                     lv_mono_time deadline, uint32_t budget_steps,
                     uint32_t req_dur, const lv_evidence *req_ev,
                     lv_outbox_send_result *out, lv_diag *diag);

/* Read-only query implementation; updates state per evidence and persists. */
lv_err ob_query_record(lv_outbox *ob, ob_record *rec, lv_mono_time now,
                       lv_mono_time deadline, uint32_t budget_steps,
                       uint32_t req_dur, const lv_evidence *req_ev,
                       lv_outbox_query_result *out, lv_diag *diag);

/* Validate a queryable record's adapter for query without calling it. */
int ob_adapter_can_query(const ob_adapter *ad);

/* Public ops entry points implemented across the outbox source files. */
lv_err ob_op_send(lv_outbox *ob, const lv_outbox_send_request *request,
                  lv_outbox_send_result *out, lv_diag *diag);
lv_err ob_op_query(lv_outbox *ob, const lv_outbox_query_request *request,
                   lv_outbox_query_result *out, lv_diag *diag);
lv_err ob_op_retry(lv_outbox *ob, const lv_outbox_retry_request *request,
                   lv_outbox_retry_result *out, lv_diag *diag);
lv_err ob_op_compensate(lv_outbox *ob,
                        const lv_outbox_compensate_request *request,
                        lv_outbox_compensate_result *out, lv_diag *diag);
uint64_t ob_record_canonical_digest(const ob_record *rec);
lv_err ob_op_backfill(lv_outbox *ob, const lv_outbox_backfill *records,
                      uint32_t count, lv_outbox_backfill_result *out,
                      lv_diag *diag);
lv_err ob_op_handover(lv_outbox *ob,
                      const lv_outbox_handover_request *request,
                      lv_outbox_handover_result *out, lv_diag *diag);
lv_err ob_op_export_pending(const lv_outbox *ob,
                            const lv_outbox_pending_filter *filter,
                            lv_pending_item *out, uint32_t cap,
                            uint32_t *out_count, lv_diag *diag);
lv_err ob_op_get_record(const lv_outbox *ob, uint64_t record_id,
                        lv_op_id op, lv_outbox_record *out, lv_diag *diag);
lv_err ob_op_list_records(const lv_outbox *ob, const lv_outbox_filter *filter,
                          lv_outbox_record *out, uint32_t cap,
                          uint32_t *out_count, lv_diag *diag);
lv_err ob_op_stats(const lv_outbox *ob, lv_outbox_stats *out, lv_diag *diag);

/* Deterministic ARTIFACT_DEV object name for an offloaded payload. */
void ob_payload_object_name(const ob_record *rec, char *name, size_t cap);

/* Canonical record/journal codecs (outbox_codec.c). */
lv_err ob_record_encode(const ob_record *rec, lv_bytes_out *out,
                        uint64_t *out_digest, lv_diag *diag);
lv_err ob_record_decode(lv_bytes_in bytes, ob_record *out, lv_diag *diag);
lv_err ob_journal_encode(ob_record *const *recs, uint32_t count,
                         uint8_t **out_buf, size_t *out_len, lv_diag *diag);
lv_err ob_journal_decode(lv_bytes_in payload, ob_record **out_recs,
                         uint32_t *out_count, uint32_t max_count,
                         lv_diag *diag);

/* Fault/storage degradation helper shared by outbox_send.c and admin. */
lv_err ob_emit_storage_fault(lv_outbox *ob, const ob_record *rec,
                             lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_OUTBOX_H */

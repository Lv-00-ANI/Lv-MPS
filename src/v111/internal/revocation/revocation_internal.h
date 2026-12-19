/* lv-MPS v1.11 internal: selective revocation orchestration state.
 *
 * NOT public ABI. Implements the frozen kernel/revocation.h contract as an
 * optional extension symbol (lvmps_revocation_ops_v1) of the effect service
 * host component. M6a kernel/effect.h remains the single authority for
 * contribution/effect/independence records; this module only orchestrates
 * revocation units, policy, ordered execution, the four-column report and
 * export/resume.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_REVOCATION_INTERNAL_H
#define LVMPS_INTERNAL_REVOCATION_INTERNAL_H

#include <lvmps/kernel/revocation.h>

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RV_COMPONENT "lvmps.kernel.revocation"
#define RV_COMPONENT_VERSION 1u

/* Accepted/stored evidence bytes (M6a hooks return at most 256 bytes; the
 * revocation layer keeps a little more room for adapter evidence). */
#define RV_EVIDENCE_MAX 512u
#define RV_TEXT_MAX 256u
#define RV_DEFAULT_MAX_REVOCATIONS 16u
#define RV_DEFAULT_MAX_ITEMS 256u
#define RV_DEFAULT_MAX_PAIRS 256u
#define RV_DEFAULT_MAX_RETRIES 0u

/* Internal sentinel for "scope data is inconsistent" (not an ABI error). */
#define RV_SCOPE_BAD UINT32_C(0x7FFFFFFF)

/* Basis token ids (stable within the exported LVMPS-RV state format v1). */
typedef enum rv_basis_id {
    RV_BASIS_NONE = 0,
    RV_BASIS_UNDONE = 1,
    RV_BASIS_COMPENSATED = 2,
    RV_BASIS_ALREADY_SETTLED = 3,
    RV_BASIS_ALREADY_DONE = 4,
    RV_BASIS_UNPUBLISHED = 5,
    RV_BASIS_TAKEOVER = 6,
    RV_BASIS_SKIPPED_POLICY = 7,
    RV_BASIS_INDEPENDENCE_UNPROVEN = 8,
    RV_BASIS_INDEPENDENCE_CONFLICT = 9,
    RV_BASIS_SHARED_WRITE = 10,
    RV_BASIS_DEPENDENCY_CYCLE = 11,
    RV_BASIS_DEPENDENCY_NOT_RESTORED = 12,
    RV_BASIS_DEPENDENCY_PENDING = 13,
    RV_BASIS_SCOPE_INCOMPLETE = 14,
    RV_BASIS_SCOPE_MISMATCH = 15,
    RV_BASIS_ISOLATED = 16,
    RV_BASIS_ISOLATE_UNAVAILABLE = 17,
    RV_BASIS_REFUSED_EFFECT = 18,
    RV_BASIS_SKIP_UNVERIFIED = 19,
    RV_BASIS_RESIDUAL = 20,
    RV_BASIS_PENDING = 21,
    RV_BASIS_COMPENSATION_PENDING = 22,
    RV_BASIS_COMPENSATION_REFUSED = 23,
    RV_BASIS_COMPENSATION_UNAVAILABLE = 24,
    RV_BASIS_MAX = 24
} rv_basis_id;

/* Item processing routes for out-of-bound/cross-domain handling. */
enum {
    RV_ROUTE_NONE = 0,
    RV_ROUTE_EFFECT_DISPOSE = 1, /* M6a dispose (in-bound inverse or forward) */
    RV_ROUTE_ADAPTER = 2         /* plugin/dependencies.h compensation route */
};

/* Owned copy of an lv_evidence value. */
typedef struct rv_ev {
    uint32_t kind;
    uint32_t version;
    uint32_t flags;
    size_t len;
    uint64_t digest;
    uint8_t *buf;
} rv_ev;

typedef struct rv_item {
    uint64_t contribution_id;
    uint64_t effect_domain_id;
    uint64_t execution_generation;
    lv_op_id op;
    lv_cell_id domain;
    lv_cell_id task;
    lv_cell_id instance;
    lv_cell_id resource_owner;
    uint64_t handover_ref;
    uint64_t record_generation;
    uint64_t observed_version;
    uint64_t disposal_record_id;
    uint64_t target_generation;
    uint64_t expected_version;
    uint32_t flags;       /* LV_REVOCATION_ITEM_FLAG_* */
    uint32_t state;       /* lv_contribution_state */
    uint32_t category;    /* lv_revocation_category */
    lv_err status;
    lv_reason reason;
    uint32_t basis_id;    /* rv_basis_id */
    rv_ev evidence;
    rv_ev record_evidence; /* creation/registration evidence of the record */
    uint32_t attempts;
    uint32_t boundary;
    uint32_t effect_kind;
    uint32_t disposal_kind;
    uint32_t shared_write;
    uint32_t exclusive_recovery;
    uint32_t aliased;
    uint32_t transferred;
    uint32_t foreign;     /* resource owner/template target differs */
    uint32_t unpublished;
    uint32_t comp_flag;   /* listed by list_compensations */
    uint32_t comp_attempted;
    uint32_t comp_state;  /* lv_compensation_state */
    uint32_t comp_outcome;/* lv_compensation_outcome */
    uint64_t comp_observed_version;
    rv_ev comp_evidence;
    uint32_t route;       /* RV_ROUTE_* */
    lv_contribution_dep *deps;
    uint32_t dep_count;
    char *target_ref;
    char *dedup_key;
    uint64_t created_seq;
} rv_item;

typedef struct rv_record {
    uint32_t used;
    uint64_t revocation_id;
    /* Public request as supplied to hooks (owned copies behind the pointers
     * are refreshed by rv_hook_request()). */
    lv_revocation_request pub;
    lv_revocation_policy policy_pub;
    char *requester;
    uint64_t *sel_ids; /* CONTRIBUTIONS explicit set, sorted ascending */
    uint32_t sel_count;
    rv_ev authority_ev;
    rv_ev request_ev;
    /* Resolved effective policy. */
    uint32_t inde_mode;   /* DENY / ISOLATE */
    uint32_t shared_mode; /* REFUSE / ISOLATE / SEQUENTIAL_REBUILD */
    uint32_t retry_limit;
    /* State machine. */
    uint32_t phase;
    uint32_t verdict;
    uint32_t complete;
    uint32_t scope_complete;
    uint32_t scope_incomplete;
    uint32_t independence_status;
    uint32_t isolation_mode;
    uint32_t cycle_len;
    uint64_t cycle_ids[LVMPS_REVOCATION_MAX_CYCLE];
    uint32_t unverified_skipped;
    uint64_t frozen_digest;
    uint64_t drain_in_flight;
    uint64_t drain_delayed;
    uint64_t drain_background;
    rv_ev drain_ev;
    rv_ev freeze_ev;
    rv_ev collect_ev;
    rv_ev report_evidence;
    lv_mono_time started_at;
    lv_mono_time frozen_at;
    lv_mono_time finished_at;
    lv_mono_time updated_at;
    uint32_t frozen;
    uint32_t gates_done;
    uint32_t runner_busy;
    uint32_t retry_attempts;
    uint32_t ever_executed;
    uint32_t order_valid;
    uint32_t *order;
    rv_item *items;
    uint32_t item_count;
    uint32_t recorded_seq;
} rv_record;

typedef struct rv_service {
    pthread_mutex_t lock;
    uint32_t configured;
    lv_revocation_config cfg;
    uint32_t max_revocations;
    uint32_t max_items;
    uint32_t max_retries;
    uint32_t max_independence_pairs;
    uint32_t def_inde_mode;
    uint32_t def_shared_mode;
    uint32_t def_retry_limit;
    rv_record *records;
    uint32_t record_capacity;
    uint64_t next_revocation_id;
    uint64_t next_seq;
    uint32_t in_use;
    lv_revocation_stats ctr; /* incremental counters only; derived in stats op */
} rv_service;

/* Service singleton and diag helpers (defined in revocation_service.c). */
rv_service *rv_singleton(void);
void rv_lock(rv_service *st);
void rv_unlock(rv_service *st);
void rv_ok(lv_diag *diag);
lv_err rv_fail(lv_diag *diag, lv_err err, lv_reason reason, const char *detail);
const char *rv_basis_token(uint32_t basis_id);

/* Evidence ownership helpers. */
void rv_ev_clear(rv_ev *e);
void rv_ev_init(rv_ev *e);
int rv_ev_src_valid(const lv_evidence *e);
lv_err rv_ev_copy(rv_ev *dst, const lv_evidence *src);
lv_err rv_ev_bytes(rv_ev *dst, uint32_t kind, const void *data, size_t len);
void rv_ev_out(const rv_ev *e, lv_evidence *out);
int rv_ev_present(const rv_ev *e);

/* Report/record helpers. */
void rv_fill_report_locked(const rv_record *r, lv_revocation_report *out);
void rv_free_record(rv_record *r);
void rv_free_item(rv_item *it);
int rv_record_is_terminal(const rv_record *r);
int rv_op_eq(const lv_op_id *a, const lv_op_id *b);
int rv_cell_eq(lv_cell_id a, lv_cell_id b);
int rv_cell_valid(lv_cell_id a);
int rv_cell_valid_or_zero(lv_cell_id a);
lv_err rv_hook_request(rv_record *r, lv_revocation_request *out);
uint64_t rv_compute_digest(const rv_item *items, uint32_t n);
rv_record *rv_find_by_id_locked(rv_service *st, uint64_t id);
rv_record *rv_find_free_locked(rv_service *st);

/* export/resume ops are in revocation_codec.c. */
lv_err rv_op_export_state(void *ctx, uint64_t revocation_id,
                          lv_bytes_out *out, lv_diag *diag);
lv_err rv_op_resume(void *ctx, const lv_bytes_in *state,
                    lv_revocation_report *out, lv_diag *diag);

/* Implementation-side test reset (not part of the public ABI). */
void lvmps_revocation_internal_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_REVOCATION_INTERNAL_H */

/* lv-MPS v1.11 public contract: user disposition (disposal) plugin hook ABI.
 *
 * Layer: user plugin ABI. Maturity: M1 frozen (hook shape and no-allow/no-delete
 * semantics); user disposal plugin binding/wiring is M6a. M1 default
 * disposition is kernel-provided (block + fault fact); no user disposal plugin
 * is called by M1.
 *
 * Disposition plugins act ONLY after a violation has been blocked and a fault
 * fact recorded. They may isolate, report, record or apply user policy for the
 * blocked case. They MUST NOT allow/exempt the blocked operation, change type
 * or authorization judgments, delete/suppress/alter fault facts, or bypass a
 * mandatory boundary. The interface has no allow outcome and no delete/clear
 * operation. A failing, timed-out or unavailable plugin falls back to the
 * kernel default disposition and appends a "disposition plugin failed" fact;
 * retries are bounded and non-recursive.
 *
 * Entry symbol exported by a disposal hook module:
 *   const lv_disposal_ops *lvmps_disposal_v1(void);
 */
#ifndef LVMPS_PLUGIN_DISPOSAL_H
#define LVMPS_PLUGIN_DISPOSAL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_DISPOSAL_API_VERSION 1u
#define LVMPS_DISPOSAL_SYMBOL "lvmps_disposal_v1"

typedef enum lv_disposal_path_class {
    LV_DISPOSAL_FAST = 1,
    LV_DISPOSAL_SLOW = 2
} lv_disposal_path_class;

typedef enum lv_disposal_outcome {
    LV_DISPOSAL_HANDLED = 1,  /* plugin performed the declared post-block action */
    LV_DISPOSAL_DEFERRED = 2, /* accepted for bounded asynchronous handling */
    LV_DISPOSAL_FAILED = 3    /* plugin failed; caller falls back to default */
} lv_disposal_outcome;

/* Post-block request. Carries the blocked operation/fault facts as borrowed
 * data; phase is the fault phase (blocked/effective/unknown/bypass). The
 * plugin must not treat this as permission to continue the blocked operation. */
typedef struct lv_disposal_request {
    lv_op_id op;
    lv_cell_id subject;
    uint32_t mode;       /* lv_mode */
    uint32_t phase;      /* fault phase (kernel/fault.h) */
    uint32_t reason;     /* lv_reason */
    uint32_t categories; /* plugin-defined category bitmask */
    uint64_t fault_ref;  /* opaque fault reference (kernel assigned) */
    uint64_t commit_ref; /* gate ticket id, 0 if none */
    lv_evidence evidence;
    lv_bytes_in detail;  /* encoded detail; detail_codec */
    uint32_t detail_codec;
    uint32_t budget_steps;
} lv_disposal_request;

typedef struct lv_disposal_result {
    lv_tri verdict;        /* informational only; never allow/exempt */
    uint32_t outcome;      /* lv_disposal_outcome */
    lv_err status;
    lv_reason reason;
    uint32_t flags;
    uint32_t reserved;
    lv_evidence evidence;
    lv_diag diag;
} lv_disposal_result;

/* Disposition plugin operations. The plugin must never mutate the fault record
 * or return an allow/exempt decision; unknown outcome or non-OK status is
 * treated as failure and falls back to default. */
typedef struct lv_disposal_ops {
    uint32_t api_version; /* LVMPS_DISPOSAL_API_VERSION */
    uint32_t path_class;  /* lv_disposal_path_class */
    uint32_t version;
    uint32_t flags;
    const char *plugin_id;    /* non-empty static string */
    uint64_t plugin_id_hash;  /* FNV-1a 64 of plugin_id */
    uint32_t categories;     /* fault categories this plugin handles */
    uint32_t max_retries;    /* bounded; 0 means no retry */
    void *ctx;
    lv_err (*dispose)(void *ctx, const lv_disposal_request *request,
                      lv_disposal_result *out);
} lv_disposal_ops;

typedef const lv_disposal_ops *(*lv_disposal_entry_fn)(void);


/* ==========================================================================
 * M6a additive surface (user plugin ABI; stays kernel-free).
 *
 * Two families are appended here because both are user-side effect-disposal
 * hooks loaded as user plugins:
 *   1. Extended post-block disposition hook: lvmps_disposal_ext_v1. The frozen
 *      v1 hook (lvmps_disposal_v1, LVMPS_DISPOSAL_API_VERSION = 1) above is
 *      unchanged. The extended hook receives the full fault fact context
 *      (category, phase, effect state, default action, refs, deadline) and may
 *      report a post-block action. It still has NO allow/exempt/unblock/delete
 *      outcome. The host (kernel/disposal.h) invokes it only AFTER the kernel
 *      has blocked/contained the violation and recorded/persisted the fault
 *      fact; for EFFECTIVE/BYPASS/UNKNOWN facts the kernel default containment
 *      is already in force (default_containment_applied = 1) and the plugin may
 *      only add/substitute post-block handling, never normalize the incident
 *      to a pre-effect block, claim no effect, or continue the operation.
 *   2. External-effect adapters: lvmps_outbox_adapter_v1. User plugins that
 *      send, query and compensate external effects on behalf of kplug.outbox
 *      (kernel/outbox.h). Each callback is slow-path, bounded, outside outbox
 *      locks and separate from authorization (the outbox/gate decides whether
 *      an effect is allowed; adapters never authorize and never claim
 *      exactly-once).
 *
 * Kernel-free numeric mirrors (must equal kernel/fault.h and kernel/gate.h):
 *   phase:    1 BLOCKED, 2 EFFECTIVE, 3 UNKNOWN, 4 BYPASS
 *   effect:   0 NO, 1 OCCURRED, 2 UNKNOWN
 *   actions:  1 BLOCK, 2 TERMINATE, 3 ISOLATE, 4 REPORT, 5 RECOVER,
 *             6 REBUILD, 7 PENDING, 8 HANDOVER, 9 FAIL_CLOSED
 *   category bits (LV_FAULT_CAT_* in kernel/fault.h):
 *             1<<0 CHECK_REJECT, 1<<1 AUTH_DENY, 1<<2 AUTH_UNAVAILABLE,
 *             1<<3 CHECKER_UNAVAILABLE, 1<<4 CONSTRAINT, 1<<5 MODE_VIOLATION,
 *             1<<6 BYPASS, 1<<7 EFFECT_UNKNOWN, 1<<8 DISPOSAL_PLUGIN_FAILED,
 *             1<<9 OUTBOX_UNAVAILABLE, 1<<10 STORAGE_DEGRADED,
 *             1<<11 LIFECYCLE, 1<<12 HANDOVER, 1<<13 KERNEL_COMPONENT,
 *             1<<14 METAPROCESS, 1<<15 EXTERNAL_PENDING; bits 16..31 user.
 *   The host rejects any action/outcome outside the documented sets.
 * ========================================================================== */

#define LVMPS_DISPOSAL_EXT_API_VERSION 1u
#define LVMPS_DISPOSAL_EXT_SYMBOL "lvmps_disposal_ext_v1"
#define LVMPS_DISPOSAL_TEXT_MAX 256u
#define LVMPS_OUTBOX_ADAPTER_API_VERSION 1u
#define LVMPS_OUTBOX_ADAPTER_SYMBOL "lvmps_outbox_adapter_v1"

/* Post-block actions a plugin may request (numeric mirrors of lv_fault_action
 * in kernel/fault.h). Allowed plugin actions are REPORT, ISOLATE, TERMINATE,
 * PENDING and HANDOVER; NONE means "no extra action; default containment
 * remains". BLOCK/FAIL_CLOSED are not plugin choices (the block/containment is
 * already in force); RECOVER/REBUILD are kernel-level component recovery and
 * are not plugin choices. No allow/exempt/unblock/delete action exists. */
#define LVMPS_DISPOSAL_ACTION_NONE 0u
#define LVMPS_DISPOSAL_ACTION_BLOCK 1u
#define LVMPS_DISPOSAL_ACTION_TERMINATE 2u
#define LVMPS_DISPOSAL_ACTION_ISOLATE 3u
#define LVMPS_DISPOSAL_ACTION_REPORT 4u
#define LVMPS_DISPOSAL_ACTION_RECOVER 5u
#define LVMPS_DISPOSAL_ACTION_REBUILD 6u
#define LVMPS_DISPOSAL_ACTION_PENDING 7u
#define LVMPS_DISPOSAL_ACTION_HANDOVER 8u
#define LVMPS_DISPOSAL_ACTION_FAIL_CLOSED 9u
#define LVMPS_DISPOSAL_ACTION_PLUGIN_ALLOWED_MASK \
    ((1u << 2) | (1u << 3) | (1u << 4) | (1u << 7) | (1u << 8))

#define LVMPS_DISPOSAL_PHASE_BLOCKED 1u
#define LVMPS_DISPOSAL_PHASE_EFFECTIVE 2u
#define LVMPS_DISPOSAL_PHASE_UNKNOWN 3u
#define LVMPS_DISPOSAL_PHASE_BYPASS 4u
#define LVMPS_DISPOSAL_EFFECT_NONE 0u
#define LVMPS_DISPOSAL_EFFECT_OCCURRED 1u
#define LVMPS_DISPOSAL_EFFECT_UNKNOWN 2u

#define LVMPS_DISPOSAL_CATEGORY_CHECK_REJECT (1u << 0)
#define LVMPS_DISPOSAL_CATEGORY_AUTH_DENY (1u << 1)
#define LVMPS_DISPOSAL_CATEGORY_AUTH_UNAVAILABLE (1u << 2)
#define LVMPS_DISPOSAL_CATEGORY_CHECKER_UNAVAILABLE (1u << 3)
#define LVMPS_DISPOSAL_CATEGORY_CONSTRAINT (1u << 4)
#define LVMPS_DISPOSAL_CATEGORY_MODE_VIOLATION (1u << 5)
#define LVMPS_DISPOSAL_CATEGORY_BYPASS (1u << 6)
#define LVMPS_DISPOSAL_CATEGORY_EFFECT_UNKNOWN (1u << 7)
#define LVMPS_DISPOSAL_CATEGORY_DISPOSAL_PLUGIN_FAILED (1u << 8)
#define LVMPS_DISPOSAL_CATEGORY_OUTBOX_UNAVAILABLE (1u << 9)
#define LVMPS_DISPOSAL_CATEGORY_STORAGE_DEGRADED (1u << 10)
#define LVMPS_DISPOSAL_CATEGORY_LIFECYCLE (1u << 11)
#define LVMPS_DISPOSAL_CATEGORY_HANDOVER (1u << 12)
#define LVMPS_DISPOSAL_CATEGORY_KERNEL_COMPONENT (1u << 13)
#define LVMPS_DISPOSAL_CATEGORY_METAPROCESS (1u << 14)
#define LVMPS_DISPOSAL_CATEGORY_EXTERNAL_PENDING (1u << 15)
#define LVMPS_DISPOSAL_CATEGORY_USER_BASE (1u << 16)

/* v1 result flags (additive; v1 callers may ignore). */
enum {
    LV_DISPOSAL_RESULT_FLAG_NONE = 0,
    LV_DISPOSAL_RESULT_FLAG_RETRYABLE = 1u << 0, /* bounded retry may be attempted */
    LV_DISPOSAL_RESULT_FLAG_RESIDUAL = 1u << 1,  /* residual/partial handling */
    LV_DISPOSAL_RESULT_FLAG_ACTION_APPLIED = 1u << 2, /* plugin's declared post-block action was applied */
    LV_DISPOSAL_RESULT_FLAG_RESERVED_MASK = ~7u
};

/* Extended post-block request. Carries the fault fact fields plus the response
 * deadline and the already-applied kernel default containment. All pointers
 * are borrowed for the call. default_containment_applied is 1 whenever the
 * kernel default action/containment has already been enforced before the
 * plugin is called (including pre-effect BLOCK); the plugin cannot undo it.
 * The request is read-only for the plugin: the plugin cannot mutate the fault
 * fact or the blocked operation. */
typedef struct lv_disposal_ext_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id subject;
    lv_cell_id domain;
    lv_cell_id task;
    uint64_t execution_generation;
    uint32_t mode;
    uint32_t phase;        /* LVMPS_DISPOSAL_PHASE_* */
    uint32_t effect_state; /* LVMPS_DISPOSAL_EFFECT_* */
    uint32_t reason;       /* lv_reason */
    uint32_t category;     /* LVMPS_DISPOSAL_CATEGORY_* bitmask */
    uint32_t default_action; /* lv_fault_action numeric value */
    uint32_t default_containment_applied; /* 1 = kernel default already in force */
    uint32_t budget_steps;
    uint64_t fault_id;
    uint64_t related_fault_id;
    uint64_t commit_ref;
    uint64_t fault_ref;    /* opaque fault reference (same as fault_id for the full host) */
    uint64_t boundary_ref;
    uint64_t rule_ref;
    uint64_t effect_ref;
    uint64_t disposal_ref;
    uint64_t type_id;
    uint64_t type_version;
    uint64_t type_content_hash;
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t checker_flags;
    uint64_t constraint_view_id;
    uint64_t constraint_version;
    lv_mono_time deadline; /* response deadline; same boot generation; zero = none */
    lv_mono_time now;
    lv_evidence evidence;  /* fault evidence (read-only) */
    lv_bytes_in detail;    /* encoded detail; borrowed */
    uint32_t detail_codec;
    uint32_t reserved;
    uint64_t reserved2;
} lv_disposal_ext_request;

/* Extended post-block result. outcome is the frozen lv_disposal_outcome set:
 * HANDLED (plugin performed its declared post-block action), DEFERRED
 * (accepted for bounded async handling; not done), FAILED (fallback to default
 * and a related "disposal plugin failed" fact). action is the plugin's
 * requested post-block action (LVMPS_DISPOSAL_ACTION_*; NONE = only default
 * containment remains); the host rejects actions outside the allowed plugin
 * mask and never upgrades a blocked/contained operation to allowed. The
 * host decides retry/fallback from outcome+flags+deadline; a plugin cannot mark
 * itself successful when it timed out or declined. */
typedef struct lv_disposal_ext_result {
    uint32_t struct_size;
    uint32_t flags;   /* LV_DISPOSAL_RESULT_FLAG_* */
    uint32_t outcome; /* lv_disposal_outcome */
    uint32_t action;  /* LVMPS_DISPOSAL_ACTION_*; NONE or an allowed post-block action */
    lv_err status;
    lv_reason reason;
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved;
} lv_disposal_ext_result;

typedef struct lv_disposal_ext_ops {
    uint32_t api_version; /* LVMPS_DISPOSAL_EXT_API_VERSION */
    uint32_t struct_size;
    uint32_t flags;       /* must be 0 */
    uint32_t version;     /* plugin implementation version; non-zero */
    uint32_t path_class;  /* lv_disposal_path_class */
    uint32_t categories;  /* category bitmask this plugin handles (LVMPS_DISPOSAL_CATEGORY_*) */
    uint32_t max_retries; /* bounded; 0 = no retry */
    uint32_t reserved;
    const char *plugin_id; /* non-empty static string */
    uint64_t plugin_id_hash;
    void *ctx;
    lv_err (*dispose_ext)(void *ctx, const lv_disposal_ext_request *request,
                          lv_disposal_ext_result *out);
} lv_disposal_ext_ops;

typedef const lv_disposal_ext_ops *(*lv_disposal_ext_entry_fn)(void);

/* ===================== external-effect adapter ABI ===================== */

enum {
    LV_OUTBOX_ADAPTER_CAP_NONE = 0,
    LV_OUTBOX_ADAPTER_CAP_SEND = 1u << 0,
    LV_OUTBOX_ADAPTER_CAP_QUERY = 1u << 1,
    LV_OUTBOX_ADAPTER_CAP_COMPENSATE = 1u << 2,
    LV_OUTBOX_ADAPTER_CAP_IDEMPOTENT_SCOPE = 1u << 3,
    LV_OUTBOX_ADAPTER_CAP_DEDUP_KEY = 1u << 4,
    LV_OUTBOX_ADAPTER_CAP_RECEIPT_EVIDENCE = 1u << 5,
    LV_OUTBOX_ADAPTER_CAP_EXTERNAL_REF = 1u << 6,
    LV_OUTBOX_ADAPTER_CAP_RESERVED_MASK = ~0x7Fu
};

/* Send outcomes. Connection acquisition and message send are separately
 * bounded: NOT_CONNECTED means the connection/session was not established and
 * no message was sent; NOT_SENT means the adapter knows no message left the
 * boundary; ACCEPTED means the peer/service accepted the message but execution
 * may still be pending; EXECUTED means external execution is confirmed with
 * receipt evidence; UNKNOWN means the adapter cannot determine whether the
 * message left/executed; FAILED means an error whose effect is only known to
 * be absent when LV_OUTBOX_SEND_RESULT_FLAG_NO_EFFECT_GUARANTEED is set.
 * Retrying is decided by the outbox (idempotency/query evidence), not by the
 * adapter. */
typedef enum lv_outbox_send_outcome {
    LV_OUTBOX_SEND_NONE = 0,
    LV_OUTBOX_SEND_NOT_CONNECTED = 1,
    LV_OUTBOX_SEND_NOT_SENT = 2,
    LV_OUTBOX_SEND_ACCEPTED = 3,
    LV_OUTBOX_SEND_EXECUTED = 4,
    LV_OUTBOX_SEND_UNKNOWN = 5,
    LV_OUTBOX_SEND_FAILED = 6
} lv_outbox_send_outcome;

enum {
    LV_OUTBOX_SEND_RESULT_FLAG_NONE = 0,
    LV_OUTBOX_SEND_RESULT_FLAG_NO_EFFECT_GUARANTEED = 1u << 0, /* adapter proves no external effect */
    LV_OUTBOX_SEND_RESULT_FLAG_RECEIPT_VERIFIED = 1u << 1,     /* receipt evidence verifies accept/execute */
    LV_OUTBOX_SEND_RESULT_FLAG_RETRYABLE = 1u << 2,            /* only advisory; outbox decides */
    LV_OUTBOX_SEND_RESULT_FLAG_PARTIAL = 1u << 3,              /* partial completion; not a pass */
    LV_OUTBOX_SEND_RESULT_FLAG_RESIDUAL = 1u << 4,
    LV_OUTBOX_SEND_RESULT_FLAG_EXTERNAL_REF = 1u << 5,
    LV_OUTBOX_SEND_RESULT_FLAG_EXECUTED = 1u << 6,
    LV_OUTBOX_SEND_RESULT_FLAG_RESERVED_MASK = ~0x7Fu
};

typedef struct lv_outbox_adapter_send_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    uint64_t outbox_record_id;
    uint64_t contribution_id;
    uint64_t fault_id;      /* non-zero when this is a fault external report */
    uint64_t execution_generation;
    const char *target_ref; /* non-empty */
    uint64_t target_ref_hash;
    uint64_t target_generation;
    uint64_t expected_version;
    lv_bytes_in payload;    /* borrowed for the call; opaque to the adapter */
    uint32_t payload_codec;
    uint32_t reserved0;
    uint64_t input_version;
    const char *idempotency_scope; /* non-empty iff idempotent */
    uint64_t idempotency_scope_hash;
    const char *dedup_key; /* non-empty when dedup key is valid */
    uint64_t dedup_key_hash;
    uint32_t idempotent;   /* 0/1 */
    uint32_t queryable;    /* 0/1 */
    lv_mono_time deadline; /* response deadline; zero = none */
    lv_mono_time now;
    uint32_t attempts;
    uint32_t budget_steps;
    lv_evidence evidence;  /* authorization/admission reference evidence */
    uint64_t reserved1;
} lv_outbox_adapter_send_request;

typedef struct lv_outbox_adapter_send_result {
    uint32_t struct_size;
    uint32_t flags;   /* LV_OUTBOX_SEND_RESULT_FLAG_* */
    uint32_t outcome; /* lv_outbox_send_outcome */
    lv_err status;
    lv_reason reason;
    lv_evidence receipt; /* receipt/evidence; borrowed for the call */
    const char *external_ref; /* optional external id; borrowed */
    lv_diag diag;
    uint64_t reserved;
} lv_outbox_adapter_send_result;

/* Query outcomes (values mirror lv_probe_outcome in kernel/recovery.h):
 * NOT_HAPPENED, COMPLETED, PARTIAL, INDETERMINATE, EVIDENCE_UNAVAILABLE.
 * Query is read-only: it must not modify the recovered log, must not execute
 * the original operation and must not acquire execution rights. A queryable
 * service that is temporarily unreachable returns EVIDENCE_UNAVAILABLE (a
 * temporary absence of evidence), not NOT_HAPPENED. */
typedef enum lv_outbox_query_outcome {
    LV_OUTBOX_QUERY_NONE = 0,
    LV_OUTBOX_QUERY_NOT_HAPPENED = 1,
    LV_OUTBOX_QUERY_COMPLETED = 2,
    LV_OUTBOX_QUERY_PARTIAL = 3,
    LV_OUTBOX_QUERY_INDETERMINATE = 4,
    LV_OUTBOX_QUERY_EVIDENCE_UNAVAILABLE = 5
} lv_outbox_query_outcome;

enum {
    LV_OUTBOX_QUERY_RESULT_FLAG_NONE = 0,
    LV_OUTBOX_QUERY_RESULT_FLAG_EVIDENCE = 1u << 0,
    LV_OUTBOX_QUERY_RESULT_FLAG_EXTERNAL_REF = 1u << 1,
    LV_OUTBOX_QUERY_RESULT_FLAG_RESERVED_MASK = ~3u
};

typedef struct lv_outbox_adapter_query_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    uint64_t outbox_record_id;
    const char *target_ref; /* non-empty */
    uint64_t target_ref_hash;
    uint64_t target_generation;
    uint64_t expected_version;
    const char *idempotency_scope;
    uint64_t idempotency_scope_hash;
    const char *dedup_key;
    uint64_t dedup_key_hash;
    lv_bytes_in query_basis; /* optional read-only query basis; borrowed */
    uint32_t query_basis_codec;
    uint32_t reserved0;
    lv_mono_time deadline;
    lv_mono_time now;
    uint32_t budget_steps;
    uint32_t reserved1;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_outbox_adapter_query_request;

typedef struct lv_outbox_adapter_query_result {
    uint32_t struct_size;
    uint32_t flags;   /* LV_OUTBOX_QUERY_RESULT_FLAG_* */
    uint32_t outcome; /* lv_outbox_query_outcome */
    lv_err status;
    lv_reason reason;
    lv_evidence evidence;
    const char *source; /* evidence source; borrowed */
    const char *external_ref;
    lv_diag diag;
    uint64_t reserved;
} lv_outbox_adapter_query_result;

/* Compensation outcomes. Compensation is itself a forward external action
 * (there is no undo for out-of-bound effects); it is authorized/recorded by
 * the outbox host. A verified compensation does not mean the original action
 * never happened: the outbox records "happened and was compensated". */
typedef enum lv_outbox_compensate_outcome {
    LV_OUTBOX_COMPENSATE_NONE = 0,
    LV_OUTBOX_COMPENSATE_COMPENSATED = 1,
    LV_OUTBOX_COMPENSATE_FAILED = 2,
    LV_OUTBOX_COMPENSATE_UNKNOWN = 3,
    LV_OUTBOX_COMPENSATE_NOT_APPLICABLE = 4,
    LV_OUTBOX_COMPENSATE_REFUSED = 5
} lv_outbox_compensate_outcome;

enum {
    LV_OUTBOX_COMPENSATE_RESULT_FLAG_NONE = 0,
    LV_OUTBOX_COMPENSATE_RESULT_FLAG_VERIFIED = 1u << 0,
    LV_OUTBOX_COMPENSATE_RESULT_FLAG_NO_CHANGE = 1u << 1,
    LV_OUTBOX_COMPENSATE_RESULT_FLAG_RETRYABLE = 1u << 2,
    LV_OUTBOX_COMPENSATE_RESULT_FLAG_RESIDUAL = 1u << 3,
    LV_OUTBOX_COMPENSATE_RESULT_FLAG_EXTERNAL_REF = 1u << 4,
    LV_OUTBOX_COMPENSATE_RESULT_FLAG_RESERVED_MASK = ~0x1Fu
};

typedef struct lv_outbox_adapter_compensate_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    uint64_t outbox_record_id;
    uint64_t contribution_id;
    const char *target_ref;
    uint64_t target_ref_hash;
    uint64_t target_generation;
    uint64_t expected_version;
    lv_bytes_in compensation_params; /* declared compensation parameters; borrowed */
    uint32_t compensation_codec;
    uint32_t reserved0;
    const char *idempotency_scope;
    uint64_t idempotency_scope_hash;
    const char *dedup_key;
    uint64_t dedup_key_hash;
    lv_mono_time deadline;
    lv_mono_time now;
    uint32_t budget_steps;
    uint32_t reserved1;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_outbox_adapter_compensate_request;

typedef struct lv_outbox_adapter_compensate_result {
    uint32_t struct_size;
    uint32_t flags;   /* LV_OUTBOX_COMPENSATE_RESULT_FLAG_* */
    uint32_t outcome; /* lv_outbox_compensate_outcome */
    lv_err status;
    lv_reason reason;
    lv_evidence evidence;
    const char *external_ref;
    lv_diag diag;
    uint64_t reserved;
} lv_outbox_adapter_compensate_result;

/* Adapter operations exported by a user plugin as
 *   const lv_outbox_adapter_ops *lvmps_outbox_adapter_v1(void);
 * The host registers the returned pointer with kplug.outbox (register_adapter)
 * and holds a reference-protection hold for the plugin while registered.
 * Identity: id non-empty; id_hash = FNV-1a 64 of id; version non-zero; caps
 * must match the callbacks provided and the declared capabilities. An adapter
 * callback that fails, exceeds its deadline, returns an unknown outcome, or is
 * unavailable causes the outbox to keep/hold the record in unknown/pending
 * state; it never turns into "completed" or "not happened". Adapters are
 * user plugins and gain no authority from registration: authorization and the
 * outbox state machine remain in the kernel plugin. The host never calls
 * callbacks while holding outbox locks and never passes kernel-internal
 * pointers. Each callback must bound its own work (budget_steps/deadline) and
 * must not recurse into outbox operations. */
typedef struct lv_outbox_adapter_ops {
    uint32_t api_version; /* LVMPS_OUTBOX_ADAPTER_API_VERSION */
    uint32_t struct_size;
    uint32_t flags;       /* must be 0 */
    uint32_t path_class;  /* lv_disposal_path_class (slow path) */
    uint32_t version;     /* adapter implementation version; non-zero */
    uint32_t caps;        /* LV_OUTBOX_ADAPTER_CAP_* */
    uint32_t reserved0;
    uint32_t reserved1;
    const char *id;       /* non-empty static string */
    uint64_t id_hash;     /* FNV-1a 64 of id */
    void *ctx;
    lv_err (*send)(void *ctx, const lv_outbox_adapter_send_request *request,
                   lv_outbox_adapter_send_result *out);
    lv_err (*query)(void *ctx, const lv_outbox_adapter_query_request *request,
                    lv_outbox_adapter_query_result *out);
    lv_err (*compensate)(void *ctx, const lv_outbox_adapter_compensate_request *request,
                         lv_outbox_adapter_compensate_result *out);
} lv_outbox_adapter_ops;

typedef const lv_outbox_adapter_ops *(*lv_outbox_adapter_entry_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_PLUGIN_DISPOSAL_H */

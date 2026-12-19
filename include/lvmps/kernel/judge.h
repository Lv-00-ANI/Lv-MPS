/* lv-MPS v1.11 public contract: fixed-point judge interface and deciders.
 *
 * Layer: kernel ABI / fixed point. Maturity: M0 target (freeze pending lead review) (interface + envelope).
 *
 * The fixed point owns the judge interface and the three-state evidence
 * envelope, and performs no type/CIC logic itself. Concrete judgement is
 * supplied by a decider (e.g. kplug.decider_cic, or a synthetic decider in
 * M0 fixtures). The judge never executes constraint dispositions and never
 * mutates target objects.
 *
 * Rules:
 *   - A missing decider for the requested kind is never a pass: the judge
 *     returns LV_E_UNJUDGED with verdict UNDECIDABLE.
 *   - A decider returning an error or an invalid verdict cannot yield LEGAL;
 *     the judge fails closed to UNDECIDABLE and preserves the diagnostic.
 *   - Budget exhaustion is reported by the decider as UNDECIDABLE with reason
 *     LV_REASON_BUDGET_EXHAUSTED; the engine never upgrades it.
 *   - The decider callback is invoked without any judge-internal lock held;
 *     bind/unbind/decide must be externally synchronized when a decider is not
 *     thread-safe (CIC pools serialize their own instances).
 */
#ifndef LVMPS_KERNEL_JUDGE_H
#define LVMPS_KERNEL_JUDGE_H

#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_DECIDER_API_VERSION 1u
#define LVMPS_JUDGE_API_VERSION 1u

typedef enum lv_judge_kind {
    LV_JUDGE_TYPE = 1,
    LV_JUDGE_CONSTRAINT = 2
} lv_judge_kind;

/* Bounded evaluation budget supplied by the caller; deciders must not exceed
 * it silently. depth is the maximum recursion depth; steps/bytes are advisory
 * upper bounds that the decider accounts for and reports on exhaustion. */
typedef struct lv_judge_budget {
    uint64_t steps;
    uint64_t bytes;
    uint32_t depth;
    uint32_t flags;
} lv_judge_budget;

/* Judge request. view is an opaque compiled view (e.g. compiled type/constraint
 * view produced by kplug.type_system); facts is the encoded operation facts.
 * Both are borrowed for the call. The judge does not interpret either. */
typedef struct lv_judge_request {
    uint32_t judge_kind;   /* lv_judge_kind */
    uint32_t view_codec;   /* compiled-view codec version */
    lv_bytes_in view;
    uint32_t facts_codec;  /* operation-facts codec version */
    uint32_t mode;         /* lv_mode */
    lv_bytes_in facts;
    lv_judge_budget budget;
    lv_op_id op;
    lv_cell_id subject;
    uint32_t flags;
    uint32_t reserved;
} lv_judge_request;

/* Decider provider (kernel material). id_hash must equal lvmps_fnv1a64(id).
 * decide must be non-NULL and must fill out even on failure (verdict and
 * status must never claim LEGAL on error). */
typedef struct lv_decider {
    uint32_t api_version;  /* LVMPS_DECIDER_API_VERSION */
    uint32_t judge_kind;   /* lv_judge_kind */
    uint32_t version;
    uint32_t flags;
    const char *id;        /* static/borrowed, non-empty */
    uint64_t id_hash;      /* FNV-1a 64 of id */
    void *ctx;
    lv_err (*decide)(void *ctx, const lv_judge_request *request,
                     lv_verdict *out);
} lv_decider;

typedef struct lv_judge lv_judge;

/* Create a judge engine in arena memory. At most one decider per judge kind is
 * bound at a time; the type system composes multiple checkers into one decider
 * before binding. */
lv_err lvmps_judge_create(lv_arena *arena, lv_judge **out);

/* Bind a decider. Validates api_version, kind, non-empty id, id_hash and
 * decide. A duplicate binding for the same kind returns LV_E_TYPE_MISMATCH;
 * an incompatible ABI returns LV_E_TYPE_MISMATCH with reason
 * LV_REASON_ABI_INCOMPATIBLE. */
lv_err lvmps_judge_bind(lv_judge *judge, const lv_decider *decider,
                        lv_diag *out_diag);

/* Unbind the decider for a kind. Returns LV_E_STALE_HANDLE if none is bound. */
lv_err lvmps_judge_unbind(lv_judge *judge, uint32_t judge_kind,
                          lv_diag *out_diag);

/* Evaluate a request. Always initializes *out and out_diag (if non-NULL).
 * Missing decider -> LV_E_UNJUDGED, out->verdict = LV_TRI_UNDECIDABLE,
 * reason LV_REASON_CHECKER_UNAVAILABLE, no callback. A decider error is
 * propagated; a non-LEGAL verdict with status LV_OK returns LV_OK (the
 * caller decides how to reject) unless the verdict is invalid, in which case
 * LV_E_UNJUDGED is returned with UNDECIDABLE. */
lv_err lvmps_judge_decide(lv_judge *judge, const lv_judge_request *request,
                          lv_verdict *out, lv_diag *out_diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_JUDGE_H */

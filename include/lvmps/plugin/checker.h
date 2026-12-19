/* lv-MPS v1.11 public contract: user checker hook ABI.
 *
 * Layer: user plugin ABI (shared checker hook ABI; base checkers are kernel
 * material implementing the same ops). Maturity: M1 frozen.
 *
 * A checker performs only the type-layer judgement (LEGAL / PROBLEM /
 * UNDECIDABLE + evidence + reason). It does not enforce constraints, does not
 * execute dispositions and does not decide behavior correctness. Checker
 * results are consumed by the type system and bound to type/view versions at
 * the gate; they are not authority. A missing, failing, timed-out or
 * over-budget checker fails closed (never "pass").
 *
 * Every checker is bound to a type registration: ops.type_id/type_version must
 * equal the registered type version and ops.content_hash is the checker
 * content hash that the type registration's checker binding must match.
 * Checkers form a rooted, acyclic, dependency-closed chain rooted at base
 * checkers; a user checker cannot certify itself or become a root. The type
 * system/type composition correspondence must hold (dependencies must match
 * registered checker dependencies).
 *
 * Fast-path checkers must be bounded: no heap allocation, no blocking, no
 * system calls and a declared step/byte/depth budget (all non-zero in M1).
 * Slow/interpreter/cross-process checkers are slow-path and are not permitted
 * in strict hot deployments. Budget exhaustion must return UNDECIDABLE with
 * LV_REASON_BUDGET_EXHAUSTED; exceeding declared budget is not a pass.
 *
 * Query: filled by the type system from the gate request. M1 passes empty
 * operation facts (facts_codec = 0, facts.len = 0); target/mode/op are
 * available. query.content_hash is the type registration content hash (not
 * the checker content hash). budget is the checker's declared budget.
 *
 * Entry symbol exported by a checker hook module:
 *   const lv_checker_ops *lvmps_checker_v1(void);
 */
#ifndef LVMPS_PLUGIN_CHECKER_H
#define LVMPS_PLUGIN_CHECKER_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/type.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_CHECKER_API_VERSION 1u
#define LVMPS_CHECKER_SYMBOL "lvmps_checker_v1"

/* Query delivered to a checker. All slices are borrowed for the call. */
typedef struct lv_checker_query {
    lv_op_id op;
    lv_cell_id subject;
    uint64_t type_id;
    uint64_t type_version;
    uint64_t content_hash; /* type registration content hash */
    lv_handle target;      /* target capability, if any (may be zero) */
    uint32_t mode;         /* lv_mode */
    uint32_t facts_codec;  /* 0 in M1 (empty facts); M2 defines operation facts */
    lv_bytes_in facts;     /* encoded operation facts */
    uint64_t view_epoch;
    lv_checker_budget budget;
    uint32_t flags;
    uint32_t reserved;
} lv_checker_query;

/* Checker operations. check must always fill out (verdict and status); on
 * error, verdict must not be LEGAL. Exceeding the budget must return
 * UNDECIDABLE with reason LV_REASON_BUDGET_EXHAUSTED. content_hash is the
 * checker content hash (FNV-1a 64 over the checker binding identity); it must
 * be non-zero and match the type registration's checker binding. */
typedef struct lv_checker_ops {
    uint32_t api_version; /* LVMPS_CHECKER_API_VERSION */
    uint32_t path_class;  /* lv_checker_path_class */
    uint32_t version;
    uint32_t flags;
    const char *checker_id;    /* non-empty static string */
    uint64_t checker_id_hash;  /* FNV-1a 64 of checker_id */
    uint64_t type_id;
    uint64_t type_version;
    uint64_t content_hash;     /* checker content hash (not type content hash) */
    lv_checker_budget budget;  /* declared step/byte/depth bounds (all non-zero in M1) */
    const lv_checker_dep *dependencies;
    uint32_t dependency_count;
    uint32_t reserved;
    void *ctx;
    lv_err (*check)(void *ctx, const lv_checker_query *query,
                    lv_verdict *out);
} lv_checker_ops;

typedef const lv_checker_ops *(*lv_checker_entry_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_PLUGIN_CHECKER_H */

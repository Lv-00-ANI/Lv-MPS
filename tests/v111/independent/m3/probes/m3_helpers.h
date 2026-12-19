/* Shared probe-side helpers for M3 user types/checkers and target callbacks.
 * Public headers only; no implementation internals.
 */
#ifndef M3_HELPERS_H
#define M3_HELPERS_H

#include "m3_fixture.h"
#include "m3_model.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build a dependency on the base checker bound to base.memory (root). */
lv_err m3_root_dep(m3_fixture *fx, lv_checker_dep *out_dep,
                   uint64_t *out_base_type_id, uint32_t *out_base_checker_version,
                   lv_diag *diag);

/* Register a USER checker from caller-provided ops (ops.type_id/type_version
 * describe the user type it will bind; deps must include a rooted chain). */
lv_err m3_register_user_checker(m3_fixture *fx, const lv_checker_ops *ops,
                                lv_checker_record *out, lv_diag *diag);

/* Specification for a USER type registration. A default model/scope/ownership
 * is filled when the corresponding pointer is NULL (model bytes are built with
 * the independent encoder). */
typedef struct m3_user_type_spec {
    uint64_t type_id;
    uint64_t type_version;
    uint32_t handle_type_tag;
    const char *name;
    const char *checker_id;
    uint64_t checker_hash;
    uint32_t checker_version;
    const uint8_t *model;
    size_t model_len;
    const char *scope;
    const char *abstractions;
    const char *residuals;
    uint64_t member_type_id;
    uint64_t member_type_version;
    int omit_model;
    int omit_scope;
    int omit_ownership;
    int omit_composition;
    int use_base_flag;
    int use_base_id;
    int use_base_name;
    int use_low_tag;
} m3_user_type_spec;

/* Fill the spec with a default valid USER type bound to base.memory. The
 * caller still sets type_id/tag/name/checker_* (or uses the defaults below). */
void m3_user_type_spec_default(m3_user_type_spec *spec, uint64_t type_id,
                               uint32_t handle_tag, const char *checker_id,
                               uint64_t checker_hash, uint32_t checker_version);

lv_err m3_register_user_type(m3_fixture *fx, const m3_user_type_spec *spec,
                             lv_type_record *out, lv_diag *diag);

/* Default checker callback: always LEGAL / LV_OK. */
lv_err m3_check_legal(void *ctx, const lv_checker_query *query, lv_verdict *out);
/* Return PROBLEM / LV_OK. */
lv_err m3_check_problem(void *ctx, const lv_checker_query *query, lv_verdict *out);
/* Return UNDECIDABLE / LV_OK with REASON_UNDECIDABLE. */
lv_err m3_check_undecidable(void *ctx, const lv_checker_query *query, lv_verdict *out);
/* Return error status (LV_E_INTERNAL) with a LEGAL-looking verdict. */
lv_err m3_check_error(void *ctx, const lv_checker_query *query, lv_verdict *out);
/* Return invalid verdict value (99) / LV_OK. */
lv_err m3_check_invalid_verdict(void *ctx, const lv_checker_query *query, lv_verdict *out);
/* Return UNDECIDABLE + BUDGET_EXHAUSTED and record the observed query budget. */
lv_err m3_check_budget(void *ctx, const lv_checker_query *query, lv_verdict *out);

/* Read-only counter of checker invocations; set as ops.ctx. */
typedef struct m3_check_obs {
    int calls;
    int saw_query;
    uint64_t last_type_id;
    uint64_t last_type_version;
    uint64_t last_content_hash;
    uint64_t last_budget_steps;
    uint64_t last_budget_bytes;
    uint32_t last_budget_depth;
    uint32_t last_mode;
} m3_check_obs;

/* A registered USER checker + USER type pair rooted at base.memory. */
typedef struct m3_user_pair {
    lv_type_record type;
    lv_checker_record checker;
    char checker_id[64];
    char type_name[64];
    uint64_t type_id;
    uint32_t handle_tag;
} m3_user_pair;

/* Register a USER checker (depends on the base.memory base-root checker) and a
 * valid USER type bound to it with an independently encoded minimal model.
 * MODEL/checker content hashes are derived from the probe-side identity. */
lv_err m3_setup_user_pair(m3_fixture *fx, uint64_t type_id, uint32_t handle_tag,
                          const char *tag_name,
                          lv_err (*check)(void *, const lv_checker_query *, lv_verdict *),
                          void *check_ctx, m3_user_pair *out, lv_diag *diag);

typedef struct m3_bound_task {
    lv_cell_id task;
    lv_allow_binding binding;
    lv_auth_binding_record auth;
} m3_bound_task;

/* Create a restricted task Cell under parent, compile+install an allow view
 * (entries/n), bind KERNEL_DEFAULT auth and install gate versions (with
 * type_version = type_version). */
lv_err m3_setup_task(m3_fixture *fx, lv_cell_id parent, uint64_t quota_units,
                     uint32_t max_inflight, const lv_allow_entry *entries,
                     uint32_t entry_count, uint64_t type_version,
                     uint64_t policy_version, m3_bound_task *out,
                     lv_diag *diag);

/* Target callback counters. */
typedef struct m3_target_obs {
    int calls;
    int effects;
    lv_err ret_status;
    uint32_t outcome; /* 0 => PERFORMED */
    int outcome_override;
} m3_target_obs;

/* Target callback: increments calls/effects, sets outcome (PERFORMED by
 * default or obs->outcome when outcome_override), returns obs->ret_status. */
lv_err m3_target_count(void *ctx, const lv_ticket *ticket,
                       const lv_gate_request *request,
                       lv_finish_report *report);

#ifdef __cplusplus
}
#endif

#endif /* M3_HELPERS_H */

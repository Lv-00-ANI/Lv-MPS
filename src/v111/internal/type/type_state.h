/* lv-MPS v1.11: internal shared state for the M2 type system.
 *
 * NOT a public include/lvmps ABI. Shared by the type-system source files
 * (src/v111/kernel/type/type_system.c, type_view.c, type_snapshot.c) and by
 * the M2 tests where needed. The initial-material wrappers only include
 * type_internal.h.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_TYPE_STATE_H
#define LVMPS_INTERNAL_TYPE_STATE_H

#include "internal/type/type_internal.h"

#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/plugin/checker.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Bounded capacities. Buffers are one byte larger than the public caps so a
 * string of exactly LVMPS_TYPE_*_MAX bytes (plus NUL) is accepted and never
 * truncated. */
#define TS_ID_BUF (LVMPS_TYPE_ID_MAX + 1u)
#define TS_NAME_BUF (LVMPS_TYPE_NAME_MAX + 1u)
#define TS_TEXT_BUF (LVMPS_TYPE_TEXT_MAX + 1u)
#define TS_ITEM_BUF (LVMPS_TYPE_ITEM_MAX + 1u)
#define TS_MAX_LIST LVMPS_TYPE_LIST_MAX
#define TS_MAX_MEMBERS LVMPS_TYPE_MEMBER_MAX
#define TS_MAX_ACTIONS LVMPS_TYPE_ACTION_MAX
#define TS_MAX_DIMS 5u
#define TS_MAX_DEPS 16u
#define TS_MAX_CHECKERS 128u
#define TS_MAX_TYPES 128u
#define TS_MAX_VIEWS 512u
#define TS_REACH_MAX 128u
#define TS_LEGACY_ID_MAX 96u
#define TS_MAX_RETIRED 256u

/* ------------------------------------------------ incremental FNV-1a 64 */

typedef struct ts_hash {
    uint64_t h;
} ts_hash;

/* ------------------------------------------------------------- slot types */

typedef struct ts_checker_slot {
    _Atomic uint32_t used;
    uint32_t origin;
    uint32_t flags; /* LV_CHECKER_REF_FLAG_BASE_ROOT for base root */
    uint32_t path_class;
    uint32_t rooted;
    uint64_t root_type_id;
    uint64_t root_type_version;
    uint64_t root_checker_id_hash;
    uint32_t root_checker_version;
    uint32_t pad;
    /* Resolved dependency slot indices fixed at registration time. A later
     * checker version never rewrites an existing binding's closure. */
    uint32_t dep_resolved_index[TS_MAX_DEPS];
    lv_checker_ops ops_copy; /* registry-owned copy; caller ops is borrowed */
    uint64_t type_id;
    uint64_t type_version;
    lv_checker_record rec;
    lv_checker_dep deps[TS_MAX_DEPS];
    char dep_ids[TS_MAX_DEPS][TS_ID_BUF];
    char checker_id[TS_ID_BUF];
    char root_checker_id[TS_ID_BUF];
    /* Last live_refs observed by a retire request (M3 tombstone/retire audit). */
    uint64_t retire_live_refs;
} ts_checker_slot;

typedef struct ts_type_slot {
    _Atomic uint32_t used;
    _Atomic uint32_t status;
    uint32_t origin;
    uint32_t flags;
    uint32_t handle_type_tag;
    uint32_t checker_index;
    uint32_t depth;
    uint32_t member_count;
    uint64_t type_id;
    uint64_t type_version;
    uint64_t content_hash;
    uint64_t root_type_id;
    uint64_t root_type_version;
    uint64_t root_checker_id_hash;
    uint32_t root_checker_version;
    uint32_t model_len;
    uint8_t *model_bytes;
    /* CIC evidence triple captured from the registration judgement. */
    uint32_t cic_ev_kind;
    uint32_t cic_ev_version;
    uint64_t cic_ev_digest;
    uint32_t own_ext_present;
    uint32_t pad2;
    lv_type_record rec;
    lv_checker_binding binding;
    lv_type_composition comp;
    lv_type_ownership own;
    lv_type_ref members[TS_MAX_MEMBERS];
    char name[TS_NAME_BUF];
    char summary[TS_TEXT_BUF];
    char residual_note[TS_TEXT_BUF];
    char abs_items[TS_MAX_LIST][TS_ITEM_BUF];
    char res_items[TS_MAX_LIST][TS_ITEM_BUF];
    char obl_items[TS_MAX_LIST][TS_ITEM_BUF];
    char ctor_items[TS_MAX_LIST][TS_ITEM_BUF];
    char fld_items[TS_MAX_LIST][TS_ITEM_BUF];
    char proto_items[TS_MAX_LIST][TS_ITEM_BUF];
    char eff_items[TS_MAX_LIST][TS_ITEM_BUF];
    char default_owner[TS_TEXT_BUF];
    char tr_items[TS_MAX_LIST][TS_ITEM_BUF];
    char end_items[TS_MAX_LIST][TS_ITEM_BUF];
    char ob_items[TS_MAX_LIST][TS_ITEM_BUF];
    char dr_items[TS_MAX_LIST][TS_ITEM_BUF];
    /* M2 ownership extension storage. */
    lv_ownership_dim_decl dim_decls[TS_MAX_DIMS];
    char dim_holder[TS_MAX_DIMS][TS_TEXT_BUF];
    char dim_rule[TS_MAX_DIMS][TS_TEXT_BUF];
    lv_ownership_action_rule action_rules[TS_MAX_ACTIONS];
    char action_names[TS_MAX_ACTIONS][TS_ITEM_BUF];
    char effect_attr[TS_TEXT_BUF];
    uint32_t dim_decl_count;
    uint32_t action_rule_count;
    uint32_t has_effect_attr;
    uint32_t pad3;
    const char *abs_ptrs[TS_MAX_LIST];
    const char *res_ptrs[TS_MAX_LIST];
    const char *obl_ptrs[TS_MAX_LIST];
    const char *ctor_ptrs[TS_MAX_LIST];
    const char *fld_ptrs[TS_MAX_LIST];
    const char *proto_ptrs[TS_MAX_LIST];
    const char *eff_ptrs[TS_MAX_LIST];
    const char *tr_ptrs[TS_MAX_LIST];
    const char *end_ptrs[TS_MAX_LIST];
    const char *ob_ptrs[TS_MAX_LIST];
    const char *dr_ptrs[TS_MAX_LIST];
    /* Last live_refs observed by a retire request (M3 tombstone/retire audit). */
    uint64_t retire_live_refs;
} ts_type_slot;

typedef struct ts_view_slot {
    _Atomic uint32_t used;
    _Atomic uint32_t state;       /* lv_check_view_state */
    _Atomic uint32_t stale_reason;/* lv_reason when state != VALID */
    uint32_t pad;
    uint64_t view_id;
    uint64_t view_version;
    uint64_t view_epoch;
    uint64_t type_id;
    uint64_t type_version;
    uint64_t type_content_hash;
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t path_class;
    uint64_t checker_content_hash;
    lv_checker_budget budget;
    uint64_t model_content_hash;
    uint32_t model_format;
    uint32_t model_encoding_version;
    uint64_t closure_hash;
    uint32_t closure_count;
    uint32_t root_depth;
    uint64_t root_type_id;
    uint64_t root_type_version;
    uint32_t root_checker_version;
    uint32_t cic_evidence_kind;
    uint32_t cic_evidence_version;
    uint64_t cic_evidence_digest;
    uint64_t content_hash;
    uint64_t created_generation;
    uint64_t validated_generation;
    uint32_t checker_index;
    lv_err failure_status;
    lv_reason failure_reason;
    uint32_t failure_budget_kind;
    uint32_t pad2;
    char checker_id[TS_ID_BUF];
    char root_checker_id[TS_ID_BUF];
    lv_check_view_info info;
} ts_view_slot;

/* In-memory tombstone for a retired (type/checker id, version). The record
 * itself is retained for audit; the tombstone blocks re-registration, new
 * pins, view compilation and snapshot resurrection. Persistence of retirement
 * records is M6b's structure layer (lead ruling D-4); M3 defines in-memory
 * semantics only. */
typedef struct ts_retired_slot {
    _Atomic uint32_t used;
    uint32_t kind; /* LV_RETIRE_TARGET_TYPE / LV_RETIRE_TARGET_CHECKER */
    uint64_t type_id;
    uint64_t type_version;
    uint64_t content_hash;
    char checker_id[TS_ID_BUF];
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t pad;
    lv_mono_time retired_at;
} ts_retired_slot;

typedef struct ts_state {
    lv_type_system_ops ops; /* must be the first member: ops.ctx == state */
    lv_type_retire_ops retire_ops; /* M3 optional extension (ctx == state) */
    pthread_mutex_t lock;
    lv_judge *judge;
    lv_gate *gate;
    _Atomic uint32_t active;
    _Atomic uint32_t sealed;
    /* Instance lookup key for the internal type-service resolver (M10 WP-08
     * default assembly verifier). Guarded by the resolver's global lock. */
    const lv_cell_core *service_cells;
    struct ts_state *service_next;
    _Atomic uint64_t generation;
    _Atomic uint64_t rejected_checkers;
    _Atomic uint64_t rejected_types;
    _Atomic uint64_t cic_problem;
    _Atomic uint64_t cic_undecidable;
    _Atomic uint64_t view_compiles;
    _Atomic uint64_t view_compile_hits;
    _Atomic uint64_t view_invalidations;
    _Atomic uint64_t view_revalidations;
    _Atomic uint64_t view_revalidate_ok;
    _Atomic uint64_t view_recompiled;
    _Atomic uint64_t view_revalidate_failed;
    _Atomic uint64_t view_state_rejects;
    uint32_t checker_count;
    uint32_t type_count;
    uint32_t base_checker_count;
    uint32_t base_type_count;
    uint64_t next_view_id;
    uint64_t next_view_version;
    uint64_t view_epoch;
    ts_checker_slot checkers[TS_MAX_CHECKERS];
    ts_type_slot types[TS_MAX_TYPES];
    ts_view_slot views[TS_MAX_VIEWS];
    /* M3 retirement state (all fields below guarded by state->lock). */
    ts_retired_slot retired[TS_MAX_RETIRED];
    uint32_t retired_count;
    uint32_t retired_pad;
    uint64_t retire_calls;
    uint64_t types_retired;
    uint64_t checkers_retired;
    uint64_t already_retired;
    uint64_t rejected_refs;
    uint64_t rejected_type_bindings;
    uint64_t rejected_current;
    uint64_t rejected_kernel_material;
    uint64_t unknown_targets;
    uint64_t resurrect_rejects;
} ts_state;

/* ------------------------------------------------- type_system.c shared */

void ts_diag(lv_diag *diag, lv_err err, lv_reason reason,
             uint32_t budget_kind, const char *detail, uint32_t line);
lv_err ts_fail(lv_diag *diag, lv_err err, lv_reason reason,
               uint32_t budget_kind, const char *detail, uint32_t line);
lv_reason ts_pick_reason(lv_reason primary, lv_reason fallback);
int ts_state_active(const ts_state *state);
int ts_str_ok(const char *s);
int ts_str_fits(const char *s, size_t cap);
void ts_copy_str(char *dst, size_t cap, const char *src);
int ts_list_valid(const char *const *items, uint32_t count);
int ts_list_fits(const char *const *items, uint32_t count);
void ts_fill_list(char items[][TS_ITEM_BUF], const char **ptrs,
                  const char *const *src, uint32_t count);
const lv_base_type_entry *ts_base_catalog_find(uint64_t base_id);
const lvmps_base_root_entry *ts_base_root_find(uint64_t base_id);
int ts_is_base_checker_id(const char *id);
int ts_is_base_name(const char *name);
void ts_hash_bytes(ts_hash *x, const void *data, size_t len);
void ts_hash_u32(ts_hash *x, uint32_t v);
void ts_hash_u64(ts_hash *x, uint64_t v);
void ts_hash_str(ts_hash *x, const char *s);
void ts_hash_str_list(ts_hash *x, const char *const *items, uint32_t count);
ts_checker_slot *ts_find_checker_exact_locked(ts_state *state,
                                             const char *id,
                                             uint32_t version);
ts_checker_slot *ts_find_checker_best_locked(ts_state *state, const char *id,
                                             uint32_t min_version);
ts_type_slot *ts_find_type_locked(ts_state *state, uint64_t type_id,
                                  uint64_t type_version);
ts_type_slot *ts_find_type_by_tag_locked(ts_state *state,
                                         uint32_t handle_type_tag,
                                         uint64_t type_version);
void ts_copy_checker_record(const ts_checker_slot *slot,
                            lv_checker_record *out);
void ts_copy_type_record(const ts_type_slot *slot, lv_type_record *out);
lv_err ts_validate_scope(const lv_model_scope *scope, lv_diag *diag);
lv_err ts_validate_composition(const lv_type_composition *comp, lv_diag *diag);
lv_err ts_validate_ownership(const lv_type_ownership *own, lv_diag *diag);
uint64_t ts_type_content_hash(const lv_type_registration *reg,
                              const ts_checker_slot *cs,
                              const lv_checker_binding *binding);
lv_err ts_judge_model_ex(ts_state *state, const lv_cic_model_ref *model,
                         uint32_t *out_ev_kind, uint32_t *out_ev_version,
                         uint64_t *out_ev_digest, lv_diag *diag);
lv_err ts_judge_model(ts_state *state, const lv_model_scope *scope,
                      const lv_cic_model_ref *model, lv_diag *diag);
void ts_type_slot_rebind(ts_type_slot *slot, ts_checker_slot *cs);
void ts_type_slot_free_model(ts_type_slot *slot);

/* ---------------------------------------------------- type_view.c shared */

void ts_view_rebind(ts_view_slot *v);
void ts_view_copy_info(const ts_view_slot *v, lv_check_view_info *out);
ts_view_slot *ts_find_view_by_id_locked(ts_state *state, uint64_t view_id);
ts_view_slot *ts_find_latest_view_locked(ts_state *state, uint64_t type_id,
                                         uint64_t type_version);
lv_err ts_view_prepare_locked(ts_state *state, const ts_type_slot *tslot,
                              uint32_t ev_kind, uint32_t ev_version,
                              uint64_t ev_digest, ts_view_slot *tmp,
                              lv_diag *diag);
lv_err ts_view_publish_locked(ts_state *state, ts_type_slot *tslot,
                              uint32_t ev_kind, uint32_t ev_version,
                              uint64_t ev_digest, ts_view_slot **out_view,
                              lv_diag *diag);
lv_err ts_type_check_evaluate(void *ctx, const lv_gate_request *request,
                              lv_hook_decision *out);
lv_err ts_op_compile_check_view(void *ctx, const lv_check_view_spec *spec,
                                lv_check_view_info *out, lv_diag *diag);
lv_err ts_op_get_check_view(void *ctx, const lv_check_view_filter *filter,
                            lv_check_view_info *out, lv_diag *diag);
lv_err ts_op_invalidate_check_views(void *ctx,
                                    const lv_check_view_filter *filter,
                                    lv_reason reason,
                                    lv_check_view_result *result,
                                    lv_diag *diag);
lv_err ts_op_revalidate_check_views(void *ctx,
                                    const lv_check_view_filter *filter,
                                    lv_check_view_result *result,
                                    lv_diag *diag);
lv_err ts_op_check_view_stats(void *ctx, lv_check_view_stats *out,
                              lv_diag *diag);

/* -------------------------------------------------- type_retire.c shared */

ts_retired_slot *ts_retired_find_type_locked(const ts_state *state,
                                             uint64_t type_id,
                                             uint64_t type_version);
ts_retired_slot *ts_retired_find_checker_locked(const ts_state *state,
                                                const char *checker_id,
                                                uint32_t version);
int ts_type_is_retired_locked(const ts_state *state, uint64_t type_id,
                              uint64_t type_version);
int ts_checker_is_retired_locked(const ts_state *state, const char *checker_id,
                                 uint32_t version);
lv_err ts_op_retire_type(void *ctx, const lv_type_retire_request *request,
                         lv_type_retire_report *out, lv_diag *diag);
lv_err ts_op_retire_checker(void *ctx, const lv_type_retire_request *request,
                            lv_type_retire_report *out, lv_diag *diag);
lv_err ts_op_get_retire_state(void *ctx, const lv_retire_target *target,
                              lv_retire_state *out, lv_diag *diag);
lv_err ts_op_retire_stats(void *ctx, lv_type_retire_stats *out,
                          lv_diag *diag);

/* ------------------------------------------------- type_snapshot.c shared */

lv_err ts_export_snapshot(void *ctx, lv_bytes_out *out,
                          lv_type_snapshot_info *info, lv_diag *diag);
lv_err ts_import_snapshot(void *ctx, lv_bytes_in bytes,
                          const lv_type_snapshot_import *opts,
                          lv_type_snapshot_import_result *result,
                          lv_diag *diag);

/* M10 C3: read-only snapshot comparison against a validated anchor. */
lv_err ts_compare_snapshot(void *ctx, lv_bytes_in anchor,
                           lv_type_snapshot_diff *out, lv_diag *diag);

#endif /* LVMPS_INTERNAL_TYPE_STATE_H */

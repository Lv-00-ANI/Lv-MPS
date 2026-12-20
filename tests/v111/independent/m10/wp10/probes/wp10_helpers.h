/* WP-10 independent verification helpers (public ABI only; no implementation internals). */
#ifndef WP10_HELPERS_H
#define WP10_HELPERS_H
#include "wp10_fx.h"
#include <lvmps/kernel/ownership.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/plugin.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct wp10_env {
    m10_fx fx;
    const lv_ownership_ops *ops;
    uint64_t kplug_load_id;
    lv_ownership *own;
    lv_cell_id c1, c2, c3;
    lv_diag diag;
} wp10_env;
lv_err wp10_clock(void *ctx, lv_mono_time *out);
lv_err wp10_env_start(wp10_env *e, int open_default);
void wp10_env_stop(wp10_env *e);
lv_err wp10_open_own(wp10_env *e, uint32_t max_objects, uint32_t max_obligations,
                     uint32_t max_transfers, const lv_store_ops *store,
                     lv_store *store_handle, uint32_t required_durability,
                     uint64_t writer_id, const lv_type_system_ops *types,
                     lv_ownership **out, lv_diag *diag);
uint64_t wp10_hash_cell(lv_cell_id c);
lv_ownership_owner wp10_owner_cell(lv_cell_id c);
lv_ownership_owner wp10_owner_tag(uint32_t kind, const char *tag);
lv_ownership_owner wp10_owner_logical(const char *tag);
lv_ownership_owner wp10_owner_pool(const char *tag);
int wp10_owner_eq(const lv_ownership_owner *a, const lv_ownership_owner *b);
lv_evidence wp10_ev(const char *text);
lv_err wp10_op(wp10_env *e, lv_op_id *op);
lv_type_pin wp10_pin_of_record(const lv_type_record *rec);
lv_err wp10_base_pin(wp10_env *e, uint64_t base_type_id, lv_type_pin *out, lv_type_record *out_rec);
lv_ownership_key wp10_key(uint64_t object, uint64_t gen, uint32_t dim);
lv_ownership_acquire_request wp10_acq(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                     uint64_t object, uint64_t gen, uint32_t dim,
                                     lv_ownership_owner owner, lv_type_pin pin);
lv_ownership_derive_request wp10_derive(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                       uint64_t parent, uint64_t parent_gen, uint64_t exp_parent_gen,
                                       uint64_t child, uint64_t child_gen, uint32_t dim,
                                       lv_ownership_owner child_owner, lv_type_pin pin);
lv_ownership_transfer_request wp10_tbegin(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                         uint64_t object, uint64_t gen, uint32_t dim,
                                         uint64_t expected_gen, lv_ownership_owner receiver);
lv_ownership_transfer_confirm_request wp10_tconfirm(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                                    uint64_t transfer_id, uint64_t expected_gen,
                                                    uint32_t accept, const lv_ownership_resolution *res,
                                                    uint32_t nres);
lv_ownership_end_request wp10_end(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                  uint64_t object, uint64_t gen, uint32_t dim, uint32_t action,
                                  uint64_t expected_gen, lv_ownership_owner target);
lv_ownership_write_check wp10_wcheck(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                    uint64_t object, uint64_t gen, uint32_t dim, uint64_t own_gen);
lv_ownership_obligation_add_request wp10_oadd(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                              uint64_t object, uint64_t gen, uint32_t dim,
                                              uint32_t kind, uint64_t ref);
lv_ownership_resolution wp10_res(uint64_t obligation_id, uint32_t resolution,
                                 lv_ownership_owner new_responsible, const char *evidence);
lv_ownership_obligation_resolve_request wp10_oresolve(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                                      uint64_t obligation_id,
                                                      lv_ownership_resolution resolution);
int wp10_diag_is(const lv_diag *d, lv_err err, lv_reason reason, const char *detail);
void wp10_diag_str(const lv_diag *d, char *out, size_t cap);
lv_err wp10_open_store(const char *root, lv_store **out, lv_diag *diag);
lv_err wp10_verify_not_ready(void *ctx, const lv_type_pin *pin, lv_type_record *out, lv_diag *diag);
lv_err wp10_verify_unavailable(void *ctx, const lv_type_pin *pin, lv_type_record *out, lv_diag *diag);
#ifdef __cplusplus
}
#endif
#endif

/* lv-MPS v1.11 update ops table (internal provider). */
#include "internal/update/update_internal.h"

static lv_err op_open(void *ctx, const lv_update_config *cfg, lv_update **out, lv_diag *diag)
{ return lvmps_update_open(ctx, cfg, out, diag); }
static lv_err op_close(lv_update *u, lv_diag *diag) { return lvmps_update_close(u, diag); }
static lv_err op_stage(lv_update *u, const lv_update_stage_request *r, lv_update_attempt *o, lv_diag *d)
{ return upd_stage_impl(u, r, o, d); }
static lv_err op_a0(lv_update *u, const lv_update_a0_request *r, lv_update_check_result *o, lv_diag *d)
{ return upd_check_a0_impl(u, r, o, d); }
static lv_err op_a1(lv_update *u, const lv_update_a1_request *r, lv_update_check_result *o, lv_diag *d)
{ return upd_check_a1_impl(u, r, o, d); }
static lv_err op_a2(lv_update *u, const lv_update_a2_request *r, lv_update_check_result *o, lv_diag *d)
{ return upd_check_a2_impl(u, r, o, d); }
static lv_err op_a3(lv_update *u, const lv_update_a3_request *r, lv_update_check_result *o, lv_diag *d)
{ return upd_check_a3_impl(u, r, o, d); }
static lv_err op_compat(lv_update *u, const lv_update_compat_request *r, lv_update_compat_result *o, lv_diag *d)
{ return upd_compat_impl(u, r, o, d); }
static lv_err op_commit(lv_update *u, const lv_update_commit_request *r, lv_update_commit_result *o, lv_diag *d)
{ return upd_commit_impl(u, r, o, d); }
static lv_err op_abort(lv_update *u, const lv_update_abort_request *r, lv_update_abort_result *o, lv_diag *d)
{ return upd_abort_impl(u, r, o, d); }
static lv_err op_rollback(lv_update *u, const lv_update_rollback_request *r, lv_update_rollback_result *o, lv_diag *d)
{ return upd_rollback_impl(u, r, o, d); }
static lv_err op_release(lv_update *u, const lv_update_release_request *r, lv_update_release_result *o, lv_diag *d)
{ return upd_release_impl(u, r, o, d); }

static const lv_update_ops k_update_ops = {
    .api_version = LVMPS_UPDATE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_update_ops),
    .ctx = NULL,
    .open = op_open, .close = op_close, .stage = op_stage,
    .check_a0 = op_a0, .check_a1 = op_a1, .check_a2 = op_a2, .check_a3 = op_a3,
    .check_compat = op_compat,
    .commit = op_commit, .abort = op_abort, .rollback = op_rollback,
    .release_old = op_release,
    .status = lvmps_update_status,
    .list_generations = lvmps_update_list_generations,
    .get_active_generation = lvmps_update_get_active_generation,
    .get_evidence = lvmps_update_get_evidence
};

const lv_update_ops *lvmps_update_service_ops_v1(void)
{
    return &k_update_ops;
}

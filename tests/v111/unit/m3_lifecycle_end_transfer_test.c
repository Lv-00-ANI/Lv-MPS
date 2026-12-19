/* M3.C lifecycle END + transfer unit test: two-phase END (DECLARED ->
 * FINALIZING -> TERMINAL / FAILED), idempotency/conflicts, END != release,
 * destroy while END pending, both drain/END orderings, and same-generation
 * lifecycle-ownership transfer with pending-responsibility flags.
 */
#include "unit/m3_lifecycle_test_util.h"

#include <lvmps/kernel/lifecycle.h>
#include <lvmps/kernel/retire.h>

static void mk_release(lv_end_item_decl *d, uint64_t item_id, lv_op_id op)
{
    memset(d, 0, sizeof(*d));
    d->struct_size = (uint32_t)sizeof(*d);
    d->item_id = item_id;
    d->action = (uint32_t)LV_END_ACTION_RELEASE;
    d->op = op;
}

static void mk_pool(lv_end_item_decl *d, uint64_t item_id, lv_op_id op,
                    const char *key, uint64_t gen, uint32_t flags)
{
    memset(d, 0, sizeof(*d));
    d->struct_size = (uint32_t)sizeof(*d);
    d->flags = flags;
    d->item_id = item_id;
    d->action = (uint32_t)LV_END_ACTION_POOL;
    d->op = op;
    d->pool_key = key;
    d->pool_gen = gen;
}

static void mk_transfer(lv_end_item_decl *d, uint64_t item_id, lv_op_id op,
                        lv_cell_id receiver, lv_op_id confirm_op)
{
    memset(d, 0, sizeof(*d));
    d->struct_size = (uint32_t)sizeof(*d);
    d->item_id = item_id;
    d->action = (uint32_t)LV_END_ACTION_TRANSFER;
    d->op = op;
    d->receiver = receiver;
    d->receiver_confirm_op = confirm_op;
    d->receiver_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    d->receiver_evidence.version = 1u;
}

static void mk_result(lv_end_item_result *r, uint64_t item_id, uint32_t state,
                      uint32_t action, lv_op_id op, int with_evidence)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->item_id = item_id;
    r->state = state;
    r->action = action;
    r->op = op;
    if (with_evidence != 0) {
        r->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
        r->evidence.version = 1u;
    }
}

static lv_err do_end_begin(m3l_env *e, lv_cell_id cell,
                           const lv_end_item_decl *items, uint32_t n,
                           lv_end_record *out)
{
    lv_end_spec spec;
    lv_op_id op;
    lv_err err;

    err = m3l_op(e, &op);
    if (err != LV_OK) {
        return err;
    }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.cell = cell;
    spec.op = op;
    spec.actor = cell;
    spec.item_count = n;
    spec.items = items;
    spec.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    spec.evidence.version = 1u;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&e->diag);
    return e->ops->end_begin(e->ops->ctx, &spec, out, &e->diag);
}

static lv_err do_end_finish(m3l_env *e, uint64_t end_id,
                            const lv_end_item_result *results, uint32_t n,
                            lv_end_record *out)
{
    lv_end_finish_request req;
    lv_op_id op;
    lv_err err;

    err = m3l_op(e, &op);
    if (err != LV_OK) {
        return err;
    }
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.end_id = end_id;
    req.op = op;
    req.actor = (lv_cell_id){M3L_REALM, 1u, 1u};
    req.result_count = n;
    req.results = results;
    req.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req.evidence.version = 1u;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&e->diag);
    return e->ops->end_finish(e->ops->ctx, &req, out, &e->diag);
}

static lv_err do_transfer(m3l_env *e, lv_cell_id cell, lv_cell_id from,
                          lv_cell_id to, uint32_t flags, int with_evidence,
                          lv_owner_record *out)
{
    lv_transfer_request req;
    lv_op_id op;
    lv_op_id fc;
    lv_op_id tc;
    lv_err err;

    err = m3l_op(e, &op);
    if (err == LV_OK) {
        err = m3l_op(e, &fc);
    }
    if (err == LV_OK) {
        err = m3l_op(e, &tc);
    }
    if (err != LV_OK) {
        return err;
    }
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.flags = flags;
    req.cell = cell;
    req.from_owner = from;
    req.to_owner = to;
    req.from_confirm_op = fc;
    req.to_confirm_op = tc;
    req.from_confirm_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req.from_confirm_evidence.version = 1u;
    req.to_confirm_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req.to_confirm_evidence.version = 1u;
    req.op = op;
    req.actor = from;
    req.reason = LV_REASON_NONE;
    if (with_evidence != 0) {
        req.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
        req.evidence.version = 1u;
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&e->diag);
    return e->ops->transfer(e->ops->ctx, &req, out, &e->diag);
}

int main(void)
{
    m3l_result r;
    m3l_env e;
    lv_err err;
    lv_cell_id zero;
    lv_cell_id root;
    lv_cell_id a;
    lv_cell_id b;
    lv_cell_id c;
    lv_cell_id d;
    lv_cell_id recv;
    lv_cell_id p;
    lv_cell_id t;
    lv_cell_id r2;
    lv_cell_id r3;
    lv_cell_id tp;
    lv_cell_id k;
    lv_owner_record orc;
    lv_lifecycle_info li;
    lv_drain_state ds;
    lv_end_record er;
    lv_end_record er2;
    lv_end_item_decl items[3];
    lv_end_item_decl bad[3];
    lv_end_item_result res[3];
    lv_op_id op1;
    lv_op_id op2;
    lv_op_id op3;
    lv_op_id op4;
    lv_op_id op5;
    uint64_t end_a;
    uint64_t end_c;
    uint64_t end_d;
    uint64_t end_tp;

    memset(&r, 0, sizeof(r));
    memset(&zero, 0, sizeof(zero));

    err = m3l_start(&e, 1, 1);
    m3l_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3l_finish(&r, "m3_lifecycle_end_transfer_test");
    }
    err = m3l_make_cell(&e, zero, 1, &root);
    m3l_check(&r, "make_root", err == LV_OK, "err=%s", lvmps_err_name(err));
    (void)m3l_op(&e, &op1);
    (void)m3l_op(&e, &op2);
    (void)m3l_op(&e, &op3);
    (void)m3l_op(&e, &op4);
    (void)m3l_op(&e, &op5);

    /* ================= END path (a): drain before end_begin ================= */
    err = m3l_make_cell(&e, zero, 1, &a);
    if (err == LV_OK) {
        err = m3l_make_cell(&e, zero, 1, &recv);
    }
    if (err == LV_OK) {
        err = m3l_stop_req(&e, a, 0u, NULL);
    }
    if (err == LV_OK) {
        err = m3l_drain(&e, a, &ds);
    }
    m3l_check(&r, "end_a_drained", err == LV_OK &&
              ds.state == (uint32_t)LV_CELL_DRAINED,
              "err=%s state=%u", lvmps_err_name(err), ds.state);
    mk_release(&items[0], 1u, op1);
    mk_transfer(&items[1], 2u, op2, recv, op3);
    mk_pool(&items[2], 3u, op4, "pool.gpu", 7u,
            (uint32_t)LV_END_ITEM_FLAG_POOLABLE);
    m3l_obs_reset(&e.obs);
    err = do_end_begin(&e, a, items, 3u, &er);
    m3l_check(&r, "end_begin",
              err == LV_OK && er.state == (uint32_t)LV_END_STATE_DECLARED &&
                  er.item_count == 3u && er.pending_items == 3u &&
                  er.terminal_items == 0u && er.refused_items == 0u &&
                  er.residual_items == 0u && er.cleanup_ref != 0u &&
                  er.items != NULL && er.items[2].pool_key != NULL &&
                  strcmp(er.items[2].pool_key, "pool.gpu") == 0 &&
                  er.items[2].pool_gen == 7u &&
                  er.items[2].state == (uint32_t)LV_END_ITEM_PENDING &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_END_ISSUED) == 1u,
              "err=%s state=%u pending=%u detail=%s", lvmps_err_name(err),
              er.state, er.pending_items,
              e.diag.detail ? e.diag.detail : "?");
    end_a = er.end_id;
    memset(&er2, 0, sizeof(er2));
    er2.struct_size = (uint32_t)sizeof(er2);
    err = e.ops->get_end(e.ops->ctx, end_a, &er2, &e.diag);
    m3l_check(&r, "get_end",
              err == LV_OK && er2.end_id == end_a &&
                  er2.state == (uint32_t)LV_END_STATE_DECLARED,
              "err=%s", lvmps_err_name(err));
    err = m3l_get_info(&e, a, &li);
    m3l_check(&r, "end_begin_on_drained_stays_drained",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DRAINED &&
                  li.pending_end_items == 3u,
              "err=%s state=%u pend=%llu", lvmps_err_name(err), li.state,
              (unsigned long long)li.pending_end_items);

    /* partial finish -> FINALIZING; END_TERMINAL only when all terminal */
    mk_result(&res[0], 1u, (uint32_t)LV_END_ITEM_RELEASED,
              (uint32_t)LV_END_ACTION_RELEASE, op1, 1);
    mk_result(&res[1], 2u, (uint32_t)LV_END_ITEM_PENDING,
              (uint32_t)LV_END_ACTION_TRANSFER, op2, 0);
    mk_result(&res[2], 3u, (uint32_t)LV_END_ITEM_POOLED,
              (uint32_t)LV_END_ACTION_POOL, op4, 1);
    m3l_obs_reset(&e.obs);
    err = do_end_finish(&e, end_a, res, 3u, &er);
    m3l_check(&r, "end_finish_partial",
              err == LV_OK && er.state == (uint32_t)LV_END_STATE_FINALIZING &&
                  er.terminal_items == 2u && er.pending_items == 1u &&
                  er.terminal_at.ns == 0u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_END_TERMINAL) == 0u,
              "err=%s state=%u term=%u pend=%u detail=%s",
              lvmps_err_name(err), er.state, er.terminal_items,
              er.pending_items, e.diag.detail ? e.diag.detail : "?");

    /* conflict: different result for an already terminal item */
    mk_result(&res[0], 1u, (uint32_t)LV_END_ITEM_REFUSED,
              (uint32_t)LV_END_ACTION_RELEASE, op1, 0);
    err = do_end_finish(&e, end_a, res, 1u, &er2);
    m3l_check(&r, "end_finish_result_conflict",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* conflict: wrong op for a pending item */
    mk_result(&res[0], 2u, (uint32_t)LV_END_ITEM_TRANSFERRED,
              (uint32_t)LV_END_ACTION_TRANSFER, op5, 1);
    err = do_end_finish(&e, end_a, res, 1u, &er2);
    m3l_check(&r, "end_finish_op_conflict",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* destroy while END items pending is rejected with lifecycle.end */
    err = m3l_destroy(&e, a, &li);
    m3l_check(&r, "destroy_pending_end_rejected",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    err = m3l_get_info(&e, a, &li);
    m3l_check(&r, "pending_end_no_destroy_state",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DRAINED,
              "state=%u", li.state);

    /* terminal transfer completes the END */
    mk_result(&res[0], 2u, (uint32_t)LV_END_ITEM_TRANSFERRED,
              (uint32_t)LV_END_ACTION_TRANSFER, op2, 1);
    m3l_obs_reset(&e.obs);
    err = do_end_finish(&e, end_a, res, 1u, &er);
    m3l_check(&r, "end_terminal",
              err == LV_OK && er.state == (uint32_t)LV_END_STATE_TERMINAL &&
                  er.terminal_items == 3u && er.pending_items == 0u &&
                  er.terminal_at.ns != 0u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_END_TERMINAL) == 1u,
              "err=%s state=%u term=%u detail=%s", lvmps_err_name(err),
              er.state, er.terminal_items,
              e.diag.detail ? e.diag.detail : "?");
    /* END TERMINAL != memory release: destroy is a separate call */
    err = m3l_get_info(&e, a, &li);
    m3l_check(&r, "end_terminal_cell_still_drained",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DRAINED &&
                  li.pending_end_items == 0u,
              "state=%u pend=%llu", li.state,
              (unsigned long long)li.pending_end_items);
    err = m3l_destroy(&e, a, &li);
    m3l_check(&r, "destroy_after_end_terminal",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DESTROYED,
              "err=%s state=%u detail=%s", lvmps_err_name(err), li.state,
              e.diag.detail ? e.diag.detail : "?");
    /* idempotent replay of identical terminal results even after destroy */
    mk_result(&res[0], 1u, (uint32_t)LV_END_ITEM_RELEASED,
              (uint32_t)LV_END_ACTION_RELEASE, op1, 1);
    mk_result(&res[1], 2u, (uint32_t)LV_END_ITEM_TRANSFERRED,
              (uint32_t)LV_END_ACTION_TRANSFER, op2, 1);
    mk_result(&res[2], 3u, (uint32_t)LV_END_ITEM_POOLED,
              (uint32_t)LV_END_ACTION_POOL, op4, 1);
    m3l_obs_reset(&e.obs);
    err = do_end_finish(&e, end_a, res, 3u, &er);
    m3l_check(&r, "end_finish_terminal_idempotent",
              err == LV_OK && er.state == (uint32_t)LV_END_STATE_TERMINAL &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_END_TERMINAL) == 0u,
              "err=%s state=%u", lvmps_err_name(err), er.state);
    mk_result(&res[1], 2u, (uint32_t)LV_END_ITEM_RESIDUAL,
              (uint32_t)LV_END_ACTION_TRANSFER, op2, 0);
    err = do_end_finish(&e, end_a, &res[1], 1u, &er2);
    m3l_check(&r, "end_finish_terminal_conflict",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* ================= end_begin validation: flow (b) on a RUNNING cell ===== */
    err = m3l_make_cell(&e, zero, 1, &b);
    m3l_check(&r, "make_b", err == LV_OK, "err=%s", lvmps_err_name(err));
    /* duplicate item_id */
    mk_release(&bad[0], 1u, op1);
    mk_release(&bad[1], 1u, op2);
    err = do_end_begin(&e, b, bad, 2u, &er);
    m3l_check(&r, "end_begin_duplicate_item",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* duplicate op */
    mk_release(&bad[0], 1u, op1);
    mk_release(&bad[1], 2u, op1);
    err = do_end_begin(&e, b, bad, 2u, &er);
    m3l_check(&r, "end_begin_duplicate_op",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* transfer without receiver confirmation */
    memset(&bad[0], 0, sizeof(bad[0]));
    bad[0].struct_size = (uint32_t)sizeof(bad[0]);
    bad[0].item_id = 1u;
    bad[0].action = (uint32_t)LV_END_ACTION_TRANSFER;
    bad[0].op = op1;
    bad[0].receiver = recv;
    err = do_end_begin(&e, b, bad, 1u, &er);
    m3l_check(&r, "end_begin_transfer_unconfirmed",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* pool without key */
    memset(&bad[0], 0, sizeof(bad[0]));
    bad[0].struct_size = (uint32_t)sizeof(bad[0]);
    bad[0].item_id = 1u;
    bad[0].action = (uint32_t)LV_END_ACTION_POOL;
    bad[0].op = op1;
    err = do_end_begin(&e, b, bad, 1u, &er);
    m3l_check(&r, "end_begin_pool_no_key",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* release with receiver */
    memset(&bad[0], 0, sizeof(bad[0]));
    bad[0].struct_size = (uint32_t)sizeof(bad[0]);
    bad[0].item_id = 1u;
    bad[0].action = (uint32_t)LV_END_ACTION_RELEASE;
    bad[0].op = op1;
    bad[0].receiver = recv;
    err = do_end_begin(&e, b, bad, 1u, &er);
    m3l_check(&r, "end_begin_release_with_receiver",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* reserved item flag */
    mk_release(&bad[0], 1u, op1);
    bad[0].flags = 0x80u;
    err = do_end_begin(&e, b, bad, 1u, &er);
    m3l_check(&r, "end_begin_reserved_flag",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* none of the conflicts changed B or created an END record */
    err = m3l_get_info(&e, b, &li);
    m3l_check(&r, "end_begin_conflicts_no_side_effect",
              err == LV_OK && li.state == (uint32_t)LV_CELL_RUNNING &&
                  li.pending_end_items == 0u,
              "state=%u pend=%llu", li.state,
              (unsigned long long)li.pending_end_items);
    memset(&er2, 0, sizeof(er2));
    er2.struct_size = (uint32_t)sizeof(er2);
    err = e.ops->get_end(e.ops->ctx, UINT64_C(999999), &er2, &e.diag);
    m3l_check(&r, "end_begin_conflicts_no_record",
              err == LV_E_STALE_HANDLE &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_UNKNOWN),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* ---- flow (b): end_begin on RUNNING closes admission; drain -> DRAINED
     * even though END items are pending; then end_finish -> TERMINAL ---- */
    mk_release(&items[0], 11u, op1);
    m3l_obs_reset(&e.obs);
    err = do_end_begin(&e, b, items, 1u, &er);
    m3l_check(&r, "end_begin_from_running",
              err == LV_OK && er.state == (uint32_t)LV_END_STATE_DECLARED &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_END_ISSUED) == 1u,
              "err=%s state=%u detail=%s", lvmps_err_name(err), er.state,
              e.diag.detail ? e.diag.detail : "?");
    err = m3l_get_info(&e, b, &li);
    m3l_check(&r, "end_begin_closed_admission",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DRAINING,
              "state=%u", li.state);
    mk_result(&res[0], 11u, (uint32_t)LV_END_ITEM_RELEASED,
              (uint32_t)LV_END_ACTION_RELEASE, op1, 1);
    err = do_end_finish(&e, er.end_id, res, 1u, &er2);
    m3l_check(&r, "end_finish_not_drained",
              err == LV_E_NOT_READY &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PHASE),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    m3l_probe_reset(&e.probe);
    m3l_obs_reset(&e.obs);
    err = m3l_drain(&e, b, &ds);
    m3l_check(&r, "drain_end_pending_not_blocking",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINED &&
                  ds.pending_end_items == 1u &&
                  (ds.reasons & (uint32_t)LV_DRAIN_REASON_END_ITEMS) != 0u &&
                  ds.ready_to_destroy == 0u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_DRAINED) == 1u,
              "err=%s state=%u end=%llu reasons=0x%x ready=%u",
              lvmps_err_name(err), ds.state,
              (unsigned long long)ds.pending_end_items, ds.reasons,
              ds.ready_to_destroy);
    err = m3l_destroy(&e, b, &li);
    m3l_check(&r, "destroy_end_pending_after_drain",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    m3l_obs_reset(&e.obs);
    err = do_end_finish(&e, er.end_id, res, 1u, &er2);
    m3l_check(&r, "end_finish_after_drain_train",
              err == LV_OK &&
                  er2.state == (uint32_t)LV_END_STATE_TERMINAL &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_END_TERMINAL) == 1u,
              "err=%s state=%u detail=%s", lvmps_err_name(err), er2.state,
              e.diag.detail ? e.diag.detail : "?");
    err = m3l_destroy(&e, b, &li);
    m3l_check(&r, "destroy_after_end_terminal_b",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DESTROYED,
              "err=%s state=%u detail=%s", lvmps_err_name(err), li.state,
              e.diag.detail ? e.diag.detail : "?");

    /* ================= REFUSED / RESIDUAL keeps responsibility ============== */
    err = m3l_make_cell(&e, zero, 1, &c);
    m3l_check(&r, "make_c", err == LV_OK, "err=%s", lvmps_err_name(err));
    mk_release(&items[0], 21u, op1);
    mk_release(&items[1], 22u, op2);
    err = do_end_begin(&e, c, items, 2u, &er);
    m3l_check(&r, "end_begin_c", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    end_c = er.end_id;
    m3l_probe_reset(&e.probe);
    err = m3l_drain(&e, c, &ds);
    m3l_check(&r, "drain_c", err == LV_OK &&
              ds.state == (uint32_t)LV_CELL_DRAINED,
              "err=%s state=%u", lvmps_err_name(err), ds.state);
    mk_result(&res[0], 21u, (uint32_t)LV_END_ITEM_RELEASED,
              (uint32_t)LV_END_ACTION_RELEASE, op1, 1);
    mk_result(&res[1], 22u, (uint32_t)LV_END_ITEM_REFUSED,
              (uint32_t)LV_END_ACTION_RELEASE, op2, 0);
    res[1].diag.status = LV_E_OUT_OF_SCOPE;
    res[1].diag.reason = LV_REASON_OUT_OF_SCOPE;
    m3l_obs_reset(&e.obs);
    err = do_end_finish(&e, end_c, res, 2u, &er);
    m3l_check(&r, "end_refused_failed",
              err == LV_OK && er.state == (uint32_t)LV_END_STATE_FAILED &&
                  er.refused_items == 1u && er.terminal_items == 1u &&
                  er.pending_items == 0u && er.terminal_at.ns == 0u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_END_TERMINAL) == 0u,
              "err=%s state=%u refused=%u term=%u detail=%s",
              lvmps_err_name(err), er.state, er.refused_items,
              er.terminal_items, e.diag.detail ? e.diag.detail : "?");
    err = m3l_destroy(&e, c, &li);
    m3l_check(&r, "destroy_refused_end_rejected",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* refused outcome is final: a later terminal claim conflicts */
    mk_result(&res[1], 22u, (uint32_t)LV_END_ITEM_RELEASED,
              (uint32_t)LV_END_ACTION_RELEASE, op2, 1);
    err = do_end_finish(&e, end_c, &res[1], 1u, &er2);
    m3l_check(&r, "end_refused_final_conflict",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    memset(&er2, 0, sizeof(er2));
    er2.struct_size = (uint32_t)sizeof(er2);
    err = e.ops->get_end(e.ops->ctx, end_c, &er2, &e.diag);
    m3l_check(&r, "end_refused_preserved",
              err == LV_OK && er2.state == (uint32_t)LV_END_STATE_FAILED &&
                  er2.refused_items == 1u &&
                  (er2.items == NULL ||
                   er2.items[1].state == (uint32_t)LV_END_ITEM_REFUSED),
              "err=%s state=%u", lvmps_err_name(err), er2.state);

    /* residual outcome -> FAILED as well */
    err = m3l_make_cell(&e, zero, 1, &d);
    m3l_check(&r, "make_d", err == LV_OK, "err=%s", lvmps_err_name(err));
    mk_release(&items[0], 31u, op1);
    err = do_end_begin(&e, d, items, 1u, &er);
    end_d = er.end_id;
    m3l_probe_reset(&e.probe);
    err = m3l_drain(&e, d, &ds);
    mk_result(&res[0], 31u, (uint32_t)LV_END_ITEM_RESIDUAL,
              (uint32_t)LV_END_ACTION_RELEASE, op1, 0);
    err = do_end_finish(&e, end_d, res, 1u, &er2);
    m3l_check(&r, "end_residual_failed",
              err == LV_OK && er2.state == (uint32_t)LV_END_STATE_FAILED &&
                  er2.residual_items == 1u && er2.terminal_items == 0u,
              "err=%s state=%u residual=%u detail=%s", lvmps_err_name(err),
              er2.state, er2.residual_items,
              e.diag.detail ? e.diag.detail : "?");

    /* ================= same-generation transfer ============================ */
    err = m3l_make_cell(&e, zero, 1, &p);
    if (err == LV_OK) {
        err = m3l_make_cell(&e, p, 0, &t);
    }
    if (err == LV_OK) {
        err = m3l_make_cell(&e, zero, 1, &r2);
    }
    if (err == LV_OK) {
        err = m3l_make_cell(&e, zero, 1, &r3);
    }
    {
        lv_lifecycle_info tli;
        m3l_check(&r, "make_transfer_cells",
                  err == LV_OK && m3l_get_info(&e, t, &tli) == LV_OK &&
                      m3l_cell_eq(tli.parent, p),
                  "err=%s", lvmps_err_name(err));
    }
    {
        lv_lifecycle_info before;
        lv_lifecycle_info after;
        uint64_t gen_before = t.generation;
        (void)m3l_get_info(&e, t, &before);
        m3l_obs_reset(&e.obs);
        err = do_transfer(&e, t, p, r2, 0u, 0, &orc);
        m3l_check(&r, "transfer_success",
                  err == LV_OK && m3l_cell_eq(orc.lifecycle_owner, r2) &&
                      m3l_cell_eq(orc.previous_owner, p) &&
                      orc.owner_gen == 1u &&
                      m3l_obs_count(&e.obs,
                                    LV_LIFECYCLE_EVENT_OWNER_TRANSFERRED) ==
                          1u &&
                      m3l_obs_count(&e.obs,
                                    LV_LIFECYCLE_EVENT_REAUTH_REQUIRED) == 1u,
                  "err=%s gen=%llu detail=%s", lvmps_err_name(err),
                  (unsigned long long)orc.owner_gen,
                  e.diag.detail ? e.diag.detail : "?");
        (void)m3l_get_info(&e, t, &after);
        m3l_check(&r, "transfer_preserves_identity",
                  m3l_cell_eq(after.cell, t) && after.generation == gen_before &&
                      m3l_cell_eq(after.lifecycle_owner, r2),
                  "state=%u owner=(%llu,%llu)", after.state,
                  (unsigned long long)after.lifecycle_owner.instance,
                  (unsigned long long)after.lifecycle_owner.generation);
        {
            int ev_ok = 0;
            uint32_t i;
            for (i = 0u; i < e.obs.n; ++i) {
                if (e.obs.ev[i].kind ==
                    LV_LIFECYCLE_EVENT_OWNER_TRANSFERRED) {
                    ev_ok = (e.obs.ev[i].flags &
                             LV_LIFECYCLE_EVENT_FLAG_SAME_GENERATION) != 0u &&
                            m3l_cell_eq(e.obs.ev[i].old_owner, p) &&
                            m3l_cell_eq(e.obs.ev[i].new_owner, r2);
                }
            }
            m3l_check(&r, "transfer_event_fields", ev_ok != 0, "flags/owners");
        }
    }
    /* second transfer: owner_gen increments, previous_owner moves */
    err = do_transfer(&e, t, r2, r3, 0u, 0, &orc);
    m3l_check(&r, "transfer_second",
              err == LV_OK && m3l_cell_eq(orc.lifecycle_owner, r3) &&
                  m3l_cell_eq(orc.previous_owner, r2) &&
                  orc.owner_gen == 2u,
              "err=%s gen=%llu", lvmps_err_name(err),
              (unsigned long long)orc.owner_gen);
    /* wrong from_owner */
    err = do_transfer(&e, t, p, r2, 0u, 0, NULL);
    m3l_check(&r, "transfer_wrong_owner",
              err == LV_E_OUT_OF_SCOPE &&
                  e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_OWNER),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* unknown receiver */
    {
        lv_cell_id ghost;
        memset(&ghost, 0, sizeof(ghost));
        ghost.realm = M3L_REALM;
        ghost.instance = 7777u;
        ghost.generation = 1u;
        err = do_transfer(&e, t, r3, ghost, 0u, 0, NULL);
    }
    m3l_check(&r, "transfer_unknown_receiver",
              err == LV_E_STALE_HANDLE &&
                  e.diag.reason == LV_REASON_HANDLE_STALE &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_TRANSFER),
              "err=%s reason=%s detail=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason),
              e.diag.detail ? e.diag.detail : "?");
    /* self transfer */
    err = do_transfer(&e, t, r3, r3, 0u, 0, NULL);
    m3l_check(&r, "transfer_to_self",
              err == LV_E_OUT_OF_SCOPE &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_TRANSFER),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* receiver must be live: destroy r3 first? keep t owner r3; use dead cell */
    {
        lv_cell_id dead;
        err = m3l_make_cell(&e, zero, 1, &dead);
        if (err == LV_OK) {
            err = m3l_stop_req(&e, dead, 0u, NULL);
        }
        if (err == LV_OK) {
            err = m3l_drain(&e, dead, &ds);
        }
        if (err == LV_OK) {
            err = m3l_destroy(&e, dead, &li);
        }
        err = do_transfer(&e, t, r3, dead, 0u, 0, NULL);
    }
    m3l_check(&r, "transfer_dead_receiver",
              err == LV_E_OUT_OF_SCOPE &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_TRANSFER),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* reserved transfer flag */
    err = do_transfer(&e, t, r3, r2, 0x80u, 0, NULL);
    m3l_check(&r, "transfer_reserved_flag",
              err == LV_E_INTERNAL &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_ARGS),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* owner unchanged after all rejects */
    err = e.ops->get_owner(e.ops->ctx, t, &orc, &e.diag);
    m3l_check(&r, "transfer_reject_no_change",
              err == LV_OK && m3l_cell_eq(orc.lifecycle_owner, r3) &&
                  orc.owner_gen == 2u,
              "err=%s gen=%llu", lvmps_err_name(err),
              (unsigned long long)orc.owner_gen);

    /* ---- transfer with pending obligations/children/END ---- */
    err = m3l_make_cell(&e, p, 1, &tp);
    if (err == LV_OK) {
        err = m3l_make_cell(&e, tp, 0, &k);
    }
    m3l_check(&r, "make_tp", err == LV_OK, "err=%s", lvmps_err_name(err));
    mk_release(&items[0], 41u, op1);
    err = do_end_begin(&e, tp, items, 1u, &er);
    m3l_check(&r, "tp_end_begin", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    end_tp = er.end_id;
    m3l_probe_reset(&e.probe);
    e.probe.pending_writes = 1u;
    /* no flags -> rejected, nothing transferred */
    err = do_transfer(&e, tp, p, r2, 0u, 1, NULL);
    m3l_check(&r, "transfer_pending_no_flags",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_TRANSFER),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* only PENDING_OBLIGATIONS -> children/END missing */
    err = do_transfer(&e, tp, p, r2,
                      (uint32_t)LV_TRANSFER_PENDING_OBLIGATIONS, 1, NULL);
    m3l_check(&r, "transfer_missing_child_end_flags",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_TRANSFER),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* flags without evidence -> rejected */
    err = do_transfer(&e, tp, p, r2,
                      (uint32_t)(LV_TRANSFER_PENDING_OBLIGATIONS |
                                 LV_TRANSFER_CHILDREN |
                                 LV_TRANSFER_END_ITEMS),
                      0, NULL);
    m3l_check(&r, "transfer_flags_without_evidence",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_TRANSFER),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* all required flags + EFFECTS accepted with evidence */
    err = do_transfer(&e, tp, p, r2,
                      (uint32_t)(LV_TRANSFER_PENDING_OBLIGATIONS |
                                 LV_TRANSFER_CHILDREN |
                                 LV_TRANSFER_END_ITEMS |
                                 LV_TRANSFER_EFFECTS),
                      1, &orc);
    m3l_check(&r, "transfer_pending_explicit",
              err == LV_OK && m3l_cell_eq(orc.lifecycle_owner, r2) &&
                  orc.owner_gen == 1u,
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* END item still pending under the new owner; responsibility preserved */
    memset(&er2, 0, sizeof(er2));
    er2.struct_size = (uint32_t)sizeof(er2);
    err = e.ops->get_end(e.ops->ctx, end_tp, &er2, &e.diag);
    m3l_check(&r, "transfer_keeps_end_pending",
              err == LV_OK && er2.pending_items == 1u &&
                  er2.state == (uint32_t)LV_END_STATE_DECLARED,
              "err=%s state=%u pending=%u", lvmps_err_name(err), er2.state,
              er2.pending_items);
    err = m3l_get_info(&e, k, &li);
    m3l_check(&r, "transfer_child_owner_follows_parent",
              err == LV_OK && m3l_cell_eq(li.lifecycle_owner, tp),
              "owner instance=%llu", (unsigned long long)li.lifecycle_owner.instance);

    /* stats for this env */
    {
        lv_lifecycle_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m3l_check(&r, "end_transfer_stats",
                  err == LV_OK && st.transfers_done == 3u &&
                      st.transfer_rejects >= 6u && st.owner_rejects >= 1u &&
                      st.owner_rejects <= 2u && st.end_declares >= 5u &&
                      st.end_terminals == 2u && st.end_conflicts >= 4u &&
                      st.terminal_ends == 2u && st.active_ends >= 2u,
                  "err=%s done=%llu rej=%llu owner_rej=%llu declares=%llu "
                  "terminals=%llu conflicts=%llu active_ends=%u "
                  "terminal_ends=%u",
                  lvmps_err_name(err),
                  (unsigned long long)st.transfers_done,
                  (unsigned long long)st.transfer_rejects,
                  (unsigned long long)st.owner_rejects,
                  (unsigned long long)st.end_declares,
                  (unsigned long long)st.end_terminals,
                  (unsigned long long)st.end_conflicts, st.active_ends,
                  st.terminal_ends);
    }

    m3l_stop(&e);
    return m3l_finish(&r, "m3_lifecycle_end_transfer_test");
}

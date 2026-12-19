/* M3.C lifecycle adversarial test: callbacks outside the lock (probe/observe
 * re-enter stats()), DRAINED only by the three in-flight classes under
 * repeated probe lies, refs block destroy, malformed probe fail closed, END
 * result conflicts are atomic (no partial mutation), FAILED/TERMINAL state
 * machine, and single-owner transfer invariants under wrong/self transfers.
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

static lv_err begin_end(m3l_env *e, lv_cell_id cell,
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
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&e->diag);
    return e->ops->end_begin(e->ops->ctx, &spec, out, &e->diag);
}

static lv_err finish_end(m3l_env *e, uint64_t end_id,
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
                          lv_cell_id to, lv_owner_record *out)
{
    lv_transfer_request req;
    lv_op_id op;
    lv_op_id c1;
    lv_op_id c2;
    lv_err err;
    err = m3l_op(e, &op);
    if (err == LV_OK) {
        err = m3l_op(e, &c1);
    }
    if (err == LV_OK) {
        err = m3l_op(e, &c2);
    }
    if (err != LV_OK) {
        return err;
    }
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.cell = cell;
    req.from_owner = from;
    req.to_owner = to;
    req.from_confirm_op = c1;
    req.to_confirm_op = c2;
    req.from_confirm_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req.from_confirm_evidence.version = 1u;
    req.to_confirm_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req.to_confirm_evidence.version = 1u;
    req.op = op;
    req.actor = from;
    req.reason = LV_REASON_NONE;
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
    lv_cell_id t;
    lv_cell_id p;
    lv_cell_id ec;
    lv_cell_id pp;
    lv_cell_id c;
    lv_cell_id recv;
    lv_cell_id recv2;
    lv_cell_id dc;
    lv_lifecycle_info li;
    lv_owner_record orc;
    lv_stop_report sr;
    lv_drain_state ds;
    lv_end_record er;
    lv_end_record er2;
    lv_end_item_decl items[2];
    lv_end_item_result res[3];
    lv_op_id op1;
    lv_op_id op2;
    uint32_t i;
    int ok;

    memset(&r, 0, sizeof(r));
    memset(&zero, 0, sizeof(zero));
    err = m3l_start(&e, 1, 1);
    m3l_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3l_finish(&r, "m3_lifecycle_state_invariants");
    }
    /* callbacks must run outside the service lock: have both re-enter stats */
    e.obs.reenter_ops = e.ops;
    e.probe.reenter_ops = e.ops;
    err = m3l_make_cell(&e, zero, 1, &root);
    m3l_check(&r, "make_root", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* observe reentrancy while creating/activating a task */
    err = m3l_create_task(&e, root, &t, NULL);
    ok = err == LV_OK && e.obs.reentered >= 2 &&
         e.obs.reentered == e.obs.reenter_ok;
    m3l_check(&r, "observe_runs_outside_lock", ok,
              "err=%s reentered=%d ok=%d detail=%s", lvmps_err_name(err),
              e.obs.reentered, e.obs.reenter_ok,
              e.diag.detail ? e.diag.detail : "?");
    err = m3l_activate(&e, t, NULL);
    m3l_check(&r, "activate_with_observer", err == LV_OK &&
              e.obs.reentered == e.obs.reenter_ok,
              "err=%s reentered=%d ok=%d", lvmps_err_name(err),
              e.obs.reentered, e.obs.reenter_ok);

    /* ---- drain: repeated probe lies never reach DRAINED; 3 classes gate it */
    err = m3l_stop_req(&e, t, (uint32_t)LV_STOP_FLAG_CANCEL, &sr);
    m3l_check(&r, "stop_task", err == LV_OK && sr.work_stopped == 0u &&
              sr.cancel_requested == 1u, "err=%s", lvmps_err_name(err));
    m3l_obs_reset(&e.obs);
    m3l_probe_reset(&e.probe);
    e.probe.pending_writes = 1u;
    ok = 1;
    for (i = 0u; i < 3u; ++i) {
        err = m3l_drain(&e, t, &ds);
        ok = ok && err == LV_OK &&
             ds.state == (uint32_t)LV_CELL_DRAINING &&
             (ds.reasons & (uint32_t)LV_DRAIN_REASON_PENDING_WRITES) != 0u &&
             ds.ready_to_destroy == 0u;
    }
    m3l_check(&r, "drain_probe_lies_never_drained",
              ok && m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_DRAINED) == 0u,
              "state=%u reasons=0x%x", ds.state, ds.reasons);
    m3l_probe_reset(&e.probe);
    e.probe.background = 1u;
    err = m3l_drain(&e, t, &ds);
    m3l_check(&r, "drain_background_stays_draining",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINING &&
                  (ds.reasons & (uint32_t)LV_DRAIN_REASON_BACKGROUND) != 0u,
              "state=%u reasons=0x%x", ds.state, ds.reasons);
    m3l_probe_reset(&e.probe);
    e.probe.in_flight = 1u;
    err = m3l_drain(&e, t, &ds);
    m3l_check(&r, "drain_inflight_stays_draining",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINING &&
                  (ds.reasons & (uint32_t)LV_DRAIN_REASON_IN_FLIGHT) != 0u,
              "state=%u reasons=0x%x", ds.state, ds.reasons);
    m3l_probe_reset(&e.probe);
    err = m3l_drain(&e, t, &ds);
    m3l_check(&r, "drain_all_zero_once",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINED &&
                  ds.reasons == 0u && ds.ready_to_destroy == 1u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_DRAINED) == 1u &&
                  e.probe.reentered == e.probe.reenter_ok &&
                  e.probe.reentered > 0,
              "state=%u reasons=0x%x reentered=%d ok=%d", ds.state,
              ds.reasons, e.probe.reentered, e.probe.reenter_ok);
    /* refs reported after DRAINED block destroy until cleared */
    e.probe.refs = 1u;
    err = m3l_drain(&e, t, &ds);
    m3l_check(&r, "drain_after_drained_refs",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINED &&
                  (ds.reasons & (uint32_t)LV_DRAIN_REASON_REFS) != 0u &&
                  ds.ready_to_destroy == 0u,
              "state=%u reasons=0x%x", ds.state, ds.reasons);
    err = m3l_destroy(&e, t, &li);
    m3l_check(&r, "destroy_refs_blocked",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_DRAIN),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    m3l_probe_reset(&e.probe);
    err = m3l_drain(&e, t, &ds);
    err = m3l_destroy(&e, t, &li);
    m3l_check(&r, "destroy_after_refs_clear",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DESTROYED,
              "err=%s state=%u", lvmps_err_name(err), li.state);

    /* ---- malformed probe response fails closed ---- */
    err = m3l_make_cell(&e, zero, 1, &p);
    if (err == LV_OK) {
        err = m3l_stop_req(&e, p, 0u, NULL);
    }
    m3l_probe_reset(&e.probe);
    e.probe.bad_struct_size = 7u;
    err = m3l_drain(&e, p, &ds);
    ok = err == LV_E_TYPE_MISMATCH &&
         e.diag.reason == LV_REASON_ABI_INCOMPATIBLE &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PROBE);
    if (ok) {
        ok = m3l_get_info(&e, p, &li) == LV_OK &&
             li.state == (uint32_t)LV_CELL_DRAINING;
    }
    m3l_check(&r, "malformed_probe_fail_closed", ok, "err=%s detail=%s",
              lvmps_err_name(err), e.diag.detail ? e.diag.detail : "?");
    m3l_probe_reset(&e.probe);
    (void)m3l_drain(&e, p, &ds);
    (void)m3l_destroy(&e, p, &li);

    /* ---- END: conflicting multi-result call must not partially mutate ---- */
    err = m3l_make_cell(&e, zero, 1, &ec);
    if (err == LV_OK) {
        (void)m3l_op(&e, &op1);
        (void)m3l_op(&e, &op2);
        mk_release(&items[0], 1u, op1);
        mk_release(&items[1], 2u, op2);
        err = begin_end(&e, ec, items, 2u, &er);
    }
    m3l_check(&r, "end_begin_for_atomicity", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    m3l_probe_reset(&e.probe);
    err = m3l_drain(&e, ec, &ds);
    m3l_check(&r, "end_cell_drained", err == LV_OK &&
              ds.state == (uint32_t)LV_CELL_DRAINED &&
              ds.pending_end_items == 2u &&
              (ds.reasons & (uint32_t)LV_DRAIN_REASON_END_ITEMS) != 0u,
              "err=%s state=%u end=%llu", lvmps_err_name(err), ds.state,
              (unsigned long long)ds.pending_end_items);
    /* first result would apply, second conflicts on the same item */
    mk_result(&res[0], 1u, (uint32_t)LV_END_ITEM_RELEASED,
              (uint32_t)LV_END_ACTION_RELEASE, op1, 1);
    mk_result(&res[1], 1u, (uint32_t)LV_END_ITEM_REFUSED,
              (uint32_t)LV_END_ACTION_RELEASE, op1, 0);
    err = finish_end(&e, er.end_id, res, 2u, &er2);
    ok = err == LV_E_TYPE_MISMATCH &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END);
    if (ok) {
        memset(&er2, 0, sizeof(er2));
        er2.struct_size = (uint32_t)sizeof(er2);
        ok = e.ops->get_end(e.ops->ctx, er.end_id, &er2, &e.diag) == LV_OK &&
             er2.state == (uint32_t)LV_END_STATE_DECLARED &&
             er2.pending_items == 2u && er2.terminal_items == 0u &&
             er2.refused_items == 0u;
    }
    m3l_check(&r, "end_conflict_atomic_no_partial_mutation", ok,
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* one terminal -> FINALIZING; duplicate same result is idempotent */
    mk_result(&res[0], 1u, (uint32_t)LV_END_ITEM_RELEASED,
              (uint32_t)LV_END_ACTION_RELEASE, op1, 1);
    err = finish_end(&e, er.end_id, res, 1u, &er2);
    ok = err == LV_OK && er2.state == (uint32_t)LV_END_STATE_FINALIZING &&
         er2.terminal_items == 1u && er2.pending_items == 1u;
    err = finish_end(&e, er.end_id, res, 1u, &er2);
    ok = ok && err == LV_OK && er2.state == (uint32_t)LV_END_STATE_FINALIZING &&
         er2.terminal_items == 1u;
    m3l_check(&r, "end_finalizing_idempotent", ok, "err=%s state=%u",
              lvmps_err_name(err), er2.state);
    /* REFUSED on the remaining item -> FAILED and responsibility retained */
    mk_result(&res[0], 2u, (uint32_t)LV_END_ITEM_REFUSED,
              (uint32_t)LV_END_ACTION_RELEASE, op2, 0);
    err = finish_end(&e, er.end_id, res, 1u, &er2);
    ok = err == LV_OK && er2.state == (uint32_t)LV_END_STATE_FAILED &&
         er2.refused_items == 1u && er2.terminal_items == 1u;
    err = m3l_destroy(&e, ec, &li);
    ok = ok && err == LV_E_DRAINING &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END);
    m3l_check(&r, "end_failed_keeps_responsibility", ok,
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* ---- transfer: single owner, identity preserved, wrong/self rejected ---- */
    err = m3l_make_cell(&e, zero, 1, &pp);
    if (err == LV_OK) {
        err = m3l_make_cell(&e, pp, 0, &c);
    }
    if (err == LV_OK) {
        err = m3l_make_cell(&e, zero, 1, &recv);
    }
    if (err == LV_OK) {
        err = m3l_make_cell(&e, zero, 1, &recv2);
    }
    m3l_check(&r, "make_transfer_cells", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    err = do_transfer(&e, c, pp, pp, NULL);
    ok = err == LV_E_OUT_OF_SCOPE &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_TRANSFER);
    err = do_transfer(&e, c, recv, recv2, NULL);
    ok = ok && err == LV_E_OUT_OF_SCOPE &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_OWNER);
    memset(&orc, 0, sizeof(orc));
    orc.struct_size = (uint32_t)sizeof(orc);
    ok = ok && e.ops->get_owner(e.ops->ctx, c, &orc, &e.diag) == LV_OK &&
         m3l_cell_eq(orc.lifecycle_owner, pp) && orc.owner_gen == 0u;
    m3l_check(&r, "transfer_rejects_keep_single_owner", ok, "err=%s",
              lvmps_err_name(err));
    err = do_transfer(&e, c, pp, recv, &orc);
    ok = err == LV_OK && m3l_cell_eq(orc.lifecycle_owner, recv) &&
         orc.owner_gen == 1u && m3l_cell_eq(orc.previous_owner, pp);
    err = do_transfer(&e, c, pp, recv2, NULL);
    ok = ok && err == LV_E_OUT_OF_SCOPE &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_OWNER);
    {
        lv_owner_record after;
        memset(&after, 0, sizeof(after));
        after.struct_size = (uint32_t)sizeof(after);
        ok = ok && e.ops->get_owner(e.ops->ctx, c, &after, &e.diag) == LV_OK &&
             m3l_cell_eq(after.lifecycle_owner, recv) && after.owner_gen == 1u &&
             m3l_cell_eq(after.previous_owner, pp);
    }
    m3l_check(&r, "transfer_single_owner_gen", ok, "err=%s",
              lvmps_err_name(err));

    /* ---- create_task under a destroyed parent ---- */
    err = m3l_make_cell(&e, zero, 1, &dc);
    if (err == LV_OK) {
        err = m3l_stop_req(&e, dc, 0u, NULL);
    }
    if (err == LV_OK) {
        err = m3l_drain(&e, dc, &ds);
    }
    if (err == LV_OK) {
        err = m3l_destroy(&e, dc, &li);
    }
    err = m3l_create_task(&e, dc, &t, NULL);
    m3l_check(&r, "create_task_under_destroyed_parent",
              err == LV_E_DESTROYED &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PHASE),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    {
        lv_lifecycle_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m3l_check(&r, "state_invariant_stats",
                  err == LV_OK && st.phase_rejects > 0u &&
                      st.owner_rejects >= 2u && st.transfer_rejects >= 3u &&
                      st.end_conflicts >= 1u && st.drains_completed >= 3u,
                  "err=%s phase=%llu owner=%llu trej=%llu endconf=%llu "
                  "drains=%llu",
                  lvmps_err_name(err),
                  (unsigned long long)st.phase_rejects,
                  (unsigned long long)st.owner_rejects,
                  (unsigned long long)st.transfer_rejects,
                  (unsigned long long)st.end_conflicts,
                  (unsigned long long)st.drains_completed);
    }

    m3l_stop(&e);
    return m3l_finish(&r, "m3_lifecycle_state_invariants");
}

/* M3.B handover unit: abort paths. FENCED abort closes candidate admission,
 * waits for candidate in-flight/leases, revalidates once, republishes the old
 * provider at a NEW binding generation (old binding gen is never reused) and
 * records ABORTED. Pre-fence abort (DRAINING) republishes the old provider at
 * a new generation without candidate stop checks. Abort after commit/retire/
 * abort is rejected.
 */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    m3sh_result r;
    lv_err err;
    lv_cell_id olda;
    lv_cell_id canda;
    lv_cell_id oldb;
    lv_cell_id candb;
    lv_cell_id consumer;
    lv_cell_id controller;
    lv_slot_binding b1;
    lv_slot_binding b2;
    lv_slot_binding cur;
    lv_slot_lease lc;
    lv_slot_lease sold;
    lv_slot_lease lnew;
    lv_handover_info info;
    lv_handover_info info2;
    lv_handover_stats hs;
    uint64_t slot_a = 0u;
    uint64_t slot_b = 0u;
    uint64_t ha;
    uint64_t hb;
    lv_handover_abort ab;
    int detail_ok;

    memset(&r, 0, sizeof(r));
    memset(&b1, 0, sizeof(b1));
    memset(&b2, 0, sizeof(b2));
    memset(&cur, 0, sizeof(cur));
    memset(&info, 0, sizeof(info));
    memset(&info2, 0, sizeof(info2));
    memset(&hs, 0, sizeof(hs));
    err = m3sh_start(&e, 8u, 16u, 8u, 8u);
    m3sh_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3sh_finish(&r, "m3_handover_abort_test");
    }
    err = m3sh_make_cell(&e, &olda);
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &canda);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &oldb);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &candb);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &consumer);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &controller);
    }
    m3sh_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* ---------------- Part A: abort at FENCED ---------------- */
    err = m3sh_setup_direct(&e, "svc.abort.a", olda, &slot_a, &b1);
    m3sh_check(&r, "setup_a", err == LV_OK && b1.binding_gen == 1u, "err=%s",
               lvmps_err_name(err));
    err = m3sh_prepare(&e, &b1, canda,
                       (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS, m3sh_op(30u),
                       controller, NULL, &info);
    ha = info.handover_id;
    m3sh_check(&r, "prepare_a",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINING,
               "err=%s", lvmps_err_name(err));
    err = m3sh_drain(&e, ha, m3sh_op(31u), controller, &info);
    m3sh_check(&r, "drain_a",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINED,
               "err=%s phase=%u", lvmps_err_name(err), info.phase);
    err = m3sh_fence(&e, ha, m3sh_op(32u), controller, &info);
    m3sh_check(&r, "fence_a",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
                   info.new_binding_gen == 2u && e.hooks.reval_calls == 2,
               "err=%s phase=%u newgen=%llu reval=%d", lvmps_err_name(err),
               info.phase, (unsigned long long)info.new_binding_gen,
               e.hooks.reval_calls);
    /* A trial lease on the candidate is in-flight: abort must not proceed. */
    memset(&lc, 0, sizeof(lc));
    err = m3sh_acquire(&e, slot_a, consumer, 0u, 2u, 0u, &lc);
    m3sh_check(&r, "candidate_lease",
               err == LV_OK && lc.binding_gen == 2u &&
                   lc.binding_flags ==
                       (uint32_t)LV_SLOT_BINDING_FLAG_TRIAL_ONLY,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)lc.binding_gen);
    err = m3sh_abort(&e, ha, m3sh_op(33u), controller, &info);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_DRAIN) == 0;
    m3sh_check(&r, "abort_blocked_by_candidate_lease",
               err == LV_E_DRAINING && detail_ok &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
                   info.last_counts.new_in_flight == 1u &&
                   e.hooks.reval_calls == 2,
               "err=%s detail_ok=%d phase=%u inflight=%llu",
               lvmps_err_name(err), detail_ok, info.phase,
               (unsigned long long)info.last_counts.new_in_flight);
    /* Candidate admission is closed while the abort attempt is pending. */
    memset(&lnew, 0, sizeof(lnew));
    err = m3sh_acquire(&e, slot_a, consumer, 0u, 2u, 0u, &lnew);
    m3sh_check(&r, "candidate_admission_closed",
               err == LV_E_DRAINING && lnew.lease_id == 0u,
               "err=%s", lvmps_err_name(err));
    err = e.slots->release(e.slots->ctx, &lc, &e.diag);
    m3sh_check(&r, "release_candidate_lease", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    /* Now abort succeeds: revalidate(ABORT) once, old republished at gen 3. */
    err = m3sh_abort(&e, ha, m3sh_op(33u), controller, &info);
    m3sh_check(&r, "abort_fenced_ok",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_ABORTED &&
                   info.old_binding_gen == 1u && info.new_binding_gen == 2u &&
                   info.restored_binding_gen == 3u &&
                   info.abort_ctl.op.sequence == 33u &&
                   info.last_revalidate.verdict == LV_TRI_LEGAL &&
                   e.hooks.reval_calls == 3 &&
                   e.hooks.reval_points[2] ==
                       (uint32_t)LV_HANDOVER_POINT_ABORT,
               "err=%s phase=%u restored=%llu reval=%d", lvmps_err_name(err),
               info.phase, (unsigned long long)info.restored_binding_gen,
               e.hooks.reval_calls);
    memset(&cur, 0, sizeof(cur));
    err = e.slots->get_binding(e.slots->ctx, slot_a, &cur, &e.diag);
    m3sh_check(&r, "aborted_slot_binding",
               err == LV_OK && cur.state == (uint32_t)LV_SLOT_STATE_BOUND &&
                   cur.binding_gen == 3u && m3sh_cell_eq(cur.provider, olda) &&
                   cur.binding_flags == 0u && cur.slot_epoch == 1u,
               "err=%s state=%u gen=%llu provider_eq=%d flags=%u",
               lvmps_err_name(err), cur.state,
               (unsigned long long)cur.binding_gen,
               m3sh_cell_eq(cur.provider, olda), cur.binding_flags);
    {
        lv_slot_lease stale;
        memset(&stale, 0, sizeof(stale));
        err = m3sh_acquire(&e, slot_a, consumer, 0u, 2u, 0u, &stale);
        m3sh_check(&r, "candidate_gen_stale_after_abort",
                   err == LV_E_STALE_HANDLE &&
                       e.diag.reason == LV_REASON_BINDING_STALE &&
                       stale.lease_id == 0u,
                   "err=%s", lvmps_err_name(err));
    }
    memset(&lnew, 0, sizeof(lnew));
    err = m3sh_acquire(&e, slot_a, consumer, 0u, 3u, 0u, &lnew);
    m3sh_check(&r, "restored_gen_acquire_ok",
               err == LV_OK && lnew.binding_gen == 3u &&
                   m3sh_cell_eq(lnew.provider, olda),
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)lnew.binding_gen);
    if (err == LV_OK) {
        (void)e.slots->release(e.slots->ctx, &lnew, &e.diag);
    }
    err = m3sh_abort(&e, ha, m3sh_op(33u), controller, &info2);
    m3sh_check(&r, "abort_idempotent",
               err == LV_OK &&
                   info2.phase == (uint32_t)LV_HANDOVER_PHASE_ABORTED &&
                   e.hooks.reval_calls == 3,
               "err=%s reval=%d", lvmps_err_name(err), e.hooks.reval_calls);
    err = m3sh_abort(&e, ha, m3sh_op(34u), controller, &info2);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_PHASE) == 0;
    m3sh_check(&r, "abort_different_op_rejected",
               err == LV_E_NOT_READY && detail_ok, "err=%s detail_ok=%d",
               lvmps_err_name(err), detail_ok);
    err = m3sh_retire(&e, ha, m3sh_op(35u), controller, &info2);
    m3sh_check(&r, "retire_aborted_rejected",
               err == LV_E_NOT_READY &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_PHASE) == 0,
               "err=%s", lvmps_err_name(err));

    /* ---------------- Part B: abort at DRAINING (pre-fence) ---------------- */
    err = m3sh_setup_direct(&e, "svc.abort.b", oldb, &slot_b, &b2);
    m3sh_check(&r, "setup_b", err == LV_OK && b2.binding_gen == 1u, "err=%s",
               lvmps_err_name(err));
    memset(&sold, 0, sizeof(sold));
    err = m3sh_acquire(&e, slot_b, consumer, 0u, 1u, 0u, &sold);
    m3sh_check(&r, "old_lease_b", err == LV_OK, "err=%s", lvmps_err_name(err));
    err = m3sh_prepare(&e, &b2, candb,
                       (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS, m3sh_op(40u),
                       controller, NULL, &info);
    hb = info.handover_id;
    m3sh_check(&r, "prepare_b",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINING,
               "err=%s", lvmps_err_name(err));
    /* No drain; abort directly from DRAINING. No candidate stop evidence is
     * required before fence; the old provider is republished at gen 2. */
    memset(&ab, 0, sizeof(ab));
    ab.struct_size = (uint32_t)sizeof(ab);
    ab.control = m3sh_ctl(m3sh_op(41u), controller);
    ab.reason = LV_REASON_NOT_READY;
    ab.cleanup_evidence = m3sh_ev(UINT64_C(0xC1EA));
    memset(&info2, 0, sizeof(info2));
    err = e.handover->abort(e.handover->ctx, hb, &ab, &info2, &e.diag);
    m3sh_check(&r, "abort_draining_ok",
               err == LV_OK &&
                   info2.phase == (uint32_t)LV_HANDOVER_PHASE_ABORTED &&
                   info2.old_binding_gen == 1u && info2.new_binding_gen == 0u &&
                   info2.restored_binding_gen == 2u &&
                   e.hooks.reval_calls == 5 &&
                   e.hooks.reval_points[3] ==
                       (uint32_t)LV_HANDOVER_POINT_PREPARE &&
                   e.hooks.reval_points[4] ==
                       (uint32_t)LV_HANDOVER_POINT_ABORT,
               "err=%s phase=%u newgen=%llu restored=%llu reval=%d",
               lvmps_err_name(err), info2.phase,
               (unsigned long long)info2.new_binding_gen,
               (unsigned long long)info2.restored_binding_gen,
               e.hooks.reval_calls);
    memset(&cur, 0, sizeof(cur));
    err = e.slots->get_binding(e.slots->ctx, slot_b, &cur, &e.diag);
    m3sh_check(&r, "aborted_prefence_binding",
               err == LV_OK && cur.state == (uint32_t)LV_SLOT_STATE_BOUND &&
                   cur.binding_gen == 2u && m3sh_cell_eq(cur.provider, oldb) &&
                   cur.binding_flags == 0u && cur.lease_count == 0u,
               "err=%s state=%u gen=%llu lease=%llu",
               lvmps_err_name(err), cur.state,
               (unsigned long long)cur.binding_gen,
               (unsigned long long)cur.lease_count);
    /* The old-generation lease still pins the provider context: unbind is
     * refused until it is released. */
    {
        lv_slot_unbind_request ub;
        lv_slot_binding ubo;
        memset(&ub, 0, sizeof(ub));
        memset(&ubo, 0, sizeof(ubo));
        ub.struct_size = (uint32_t)sizeof(ub);
        ub.slot_id = slot_b;
        ub.op = m3sh_op(42u);
        ub.actor = controller;
        err = e.slots->unbind(e.slots->ctx, &ub, &ubo, &e.diag);
        m3sh_check(&r, "old_lease_blocks_unbind",
                   err == LV_E_DRAINING && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_LEASE) == 0,
                   "err=%s", lvmps_err_name(err));
    }
    err = e.slots->release(e.slots->ctx, &sold, &e.diag);
    m3sh_check(&r, "release_old_lease_b", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    memset(&lnew, 0, sizeof(lnew));
    err = m3sh_acquire(&e, slot_b, consumer, 0u, 2u, 0u, &lnew);
    m3sh_check(&r, "restored_gen_b_acquire_ok",
               err == LV_OK && lnew.binding_gen == 2u,
               "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        (void)e.slots->release(e.slots->ctx, &lnew, &e.diag);
    }
    m3sh_check(&r, "stateless_no_state_callbacks",
               e.hooks.restore_calls == 0 && e.hooks.export_calls == 0,
               "restore=%d export=%d", e.hooks.restore_calls,
               e.hooks.export_calls);
    memset(&hs, 0, sizeof(hs));
    err = e.handover->stats(e.handover->ctx, &hs, &e.diag);
    m3sh_check(&r, "stats",
               err == LV_OK && hs.aborted_total == 2u && hs.aborted == 2u &&
                   hs.isolated_total == 0u && hs.abort_rejects == 2u &&
                   hs.active == 0u,
               "err=%s aborted=%llu rejects=%llu isolated=%llu active=%u",
               lvmps_err_name(err), (unsigned long long)hs.aborted_total,
               (unsigned long long)hs.abort_rejects,
               (unsigned long long)hs.isolated_total, hs.active);
    m3sh_stop(&e);
    return m3sh_finish(&r, "m3_handover_abort_test");
}

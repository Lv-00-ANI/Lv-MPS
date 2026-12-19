/* M3.B handover unit: full commit flow (prepare -> drain -> fence -> commit
 * -> retire), drain gating on probe counts and live slot leases, revalidate
 * at prepare/fence/commit, TRIAL_ONLY visibility, old-generation admission
 * rejection, retire residual (retire_pending) and retry, idempotent replay of
 * the same operation id, and reentrant read-only callbacks (no lock held).
 */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    m3sh_result r;
    lv_err err;
    lv_cell_id oldp;
    lv_cell_id cand;
    lv_cell_id consumer;
    lv_cell_id controller;
    lv_slot_binding b;
    lv_slot_binding bind2;
    lv_slot_binding bind3;
    lv_slot_lease lold;
    lv_slot_lease lfenced;
    lv_slot_lease lcommit;
    lv_handover_prepare pspec;
    lv_handover_info info;
    lv_handover_info info2;
    lv_handover_info ginfo;
    lv_handover_stats sst;
    lv_bytes_out bout;
    uint8_t bbuf[8];
    uint64_t slot_id = 0u;
    uint64_t h_id;
    int ok;

    memset(&r, 0, sizeof(r));
    memset(&b, 0, sizeof(b));
    memset(&bind2, 0, sizeof(bind2));
    memset(&bind3, 0, sizeof(bind3));
    memset(&info, 0, sizeof(info));
    memset(&info2, 0, sizeof(info2));
    memset(&ginfo, 0, sizeof(ginfo));
    memset(&sst, 0, sizeof(sst));
    err = m3sh_start(&e, 8u, 16u, 8u, 8u);
    m3sh_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3sh_finish(&r, "m3_handover_commit_test");
    }
    err = m3sh_make_cell(&e, &oldp);
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &cand);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &consumer);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &controller);
    }
    m3sh_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));
    err = m3sh_setup_direct(&e, "svc.ho.commit", oldp, &slot_id, &b);
    m3sh_check(&r, "setup", err == LV_OK && b.binding_gen == 1u, "err=%s",
               lvmps_err_name(err));

    /* An old admission exists when prepare closes admission. */
    memset(&lold, 0, sizeof(lold));
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 1u, 0u, &lold);
    m3sh_check(&r, "old_lease", err == LV_OK, "err=%s", lvmps_err_name(err));
    memset(&pspec, 0, sizeof(pspec));
    err = m3sh_prepare(&e, &b, cand, (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                       m3sh_op(20u), controller, &pspec, &info);
    h_id = info.handover_id;
    m3sh_check(&r, "prepare",
               err == LV_OK && h_id != 0u &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINING &&
                   info.old_binding_gen == 1u && info.new_binding_gen == 0u &&
                   m3sh_cell_eq(info.old_provider, oldp) &&
                   m3sh_cell_eq(info.candidate, cand) &&
                   info.prepare_ctl.op.sequence == 20u &&
                   e.hooks.reval_calls == 1 &&
                   e.hooks.reval_points[0] ==
                       (uint32_t)LV_HANDOVER_POINT_PREPARE,
               "err=%s id=%llu phase=%u calls=%d", lvmps_err_name(err),
               (unsigned long long)h_id, info.phase, e.hooks.reval_calls);
    memset(&ginfo, 0, sizeof(ginfo));
    err = e.handover->get(e.handover->ctx, h_id, &ginfo, &e.diag);
    m3sh_check(&r, "get_after_prepare",
               err == LV_OK && ginfo.phase == info.phase &&
                   ginfo.prepare_ctl.op.sequence == 20u,
               "err=%s", lvmps_err_name(err));
    /* Repeating prepare with the same operation id returns the same handover
     * and does not call revalidate again; reusing it for a different handover
     * is a conflict. */
    {
        lv_handover_info again;
        lv_handover_info conflict;
        lv_handover_prepare other;
        memset(&again, 0, sizeof(again));
        memset(&conflict, 0, sizeof(conflict));
        other = pspec;
        err = e.handover->prepare(e.handover->ctx, &pspec, &again, &e.diag);
        m3sh_check(&r, "prepare_idempotent",
                   err == LV_OK && again.handover_id == h_id &&
                       again.phase ==
                           (uint32_t)LV_HANDOVER_PHASE_DRAINING &&
                       e.hooks.reval_calls == 1,
                   "err=%s id=%llu reval=%d", lvmps_err_name(err),
                   (unsigned long long)again.handover_id,
                   e.hooks.reval_calls);
        other.candidate = consumer; /* different candidate, same op id */
        err = e.handover->prepare(e.handover->ctx, &other, &conflict, &e.diag);
        m3sh_check(&r, "prepare_op_conflict",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_CONTROL) ==
                           0 &&
                       e.hooks.reval_calls == 1,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }
    {
        lv_slot_binding rb;
        lv_slot_lease al;
        memset(&rb, 0, sizeof(rb));
        memset(&al, 0, sizeof(al));
        err = e.slots->resolve(e.slots->ctx, M3SH_REALM, "svc.ho.commit", &rb,
                               &e.diag);
        m3sh_check(&r, "resolve_draining_rejected",
                   err == LV_E_DRAINING && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_STATE) == 0,
                   "err=%s", lvmps_err_name(err));
        err = m3sh_acquire(&e, slot_id, consumer, 0u, 0u, 0u, &al);
        m3sh_check(&r, "acquire_draining_rejected",
                   err == LV_E_DRAINING && al.lease_id == 0u &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_STATE) == 0,
                   "err=%s", lvmps_err_name(err));
    }

    /* Drain: probe reports delayed write first -> still DRAINING. */
    e.hooks.old_pending_writes = 1u;
    err = m3sh_drain(&e, h_id, m3sh_op(21u), controller, &info);
    m3sh_check(&r, "drain_pending_probe",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINING &&
                   info.last_counts.old_pending_writes == 1u &&
                   info.last_counts.old_in_flight == 1u,
               "err=%s phase=%u pending=%llu inflight=%llu",
               lvmps_err_name(err), info.phase,
               (unsigned long long)info.last_counts.old_pending_writes,
               (unsigned long long)info.last_counts.old_in_flight);
    /* Fence before DRAINED must fail closed. */
    {
        lv_handover_fence f;
        memset(&f, 0, sizeof(f));
        f.struct_size = (uint32_t)sizeof(f);
        f.control = m3sh_ctl(m3sh_op(22u), controller);
        f.takeover_evidence = m3sh_ev(UINT64_C(0x7A4E));
        memset(&info2, 0, sizeof(info2));
        err = e.handover->fence(e.handover->ctx, h_id, &f, &info2, &e.diag);
        m3sh_check(&r, "fence_while_draining_rejected",
                   err == LV_E_DRAINING && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_DRAIN) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }
    /* Probe reports zero but the old slot lease is still live -> not drained. */
    e.hooks.old_pending_writes = 0u;
    err = m3sh_drain(&e, h_id, m3sh_op(23u), controller, &info);
    m3sh_check(&r, "drain_counts_live_lease",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINING &&
                   info.last_counts.old_in_flight == 1u &&
                   info.last_counts.old_pending_writes == 0u,
               "err=%s phase=%u inflight=%llu", lvmps_err_name(err),
               info.phase,
               (unsigned long long)info.last_counts.old_in_flight);
    err = e.slots->release(e.slots->ctx, &lold, &e.diag);
    m3sh_check(&r, "release_old_lease", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    err = m3sh_drain(&e, h_id, m3sh_op(24u), controller, &info);
    m3sh_check(&r, "drain_complete",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINED &&
                   info.last_counts.old_in_flight == 0u &&
                   info.baseline_len == 0u &&
                   info.drain_ctl.op.sequence == 24u &&
                   e.hooks.probe_calls == 3,
               "err=%s phase=%u probe_calls=%d", lvmps_err_name(err),
               info.phase, e.hooks.probe_calls);
    /* Drain replay with the same op is idempotent and does not re-probe. */
    err = m3sh_drain(&e, h_id, m3sh_op(24u), controller, &info2);
    m3sh_check(&r, "drain_idempotent",
               err == LV_OK &&
                   info2.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINED &&
                   e.hooks.probe_calls == 3,
               "err=%s probe_calls=%d", lvmps_err_name(err),
               e.hooks.probe_calls);

    /* Reusing the prepare operation id for fence is a control conflict: it
     * must not transition and must not invoke revalidate. */
    {
        lv_handover_fence bad;
        lv_handover_info bi;
        memset(&bad, 0, sizeof(bad));
        memset(&bi, 0, sizeof(bi));
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.control = m3sh_ctl(m3sh_op(20u), controller);
        bad.takeover_evidence = m3sh_ev(UINT64_C(0x7A4E));
        err = e.handover->fence(e.handover->ctx, h_id, &bad, &bi, &e.diag);
        m3sh_check(&r, "fence_with_prepare_op_conflict",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_CONTROL) ==
                           0 &&
                       e.hooks.reval_calls == 1,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }
    /* Fence: reentrant read-only callbacks must not deadlock; old generation
     * becomes stale; new generation is BOUND with TRIAL_ONLY. */
    e.hooks.reentrant_reads = 1;
    err = m3sh_fence(&e, h_id, m3sh_op(25u), controller, &info);
    m3sh_check(&r, "fence",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
                   info.old_binding_gen == 1u && info.new_binding_gen == 2u &&
                   info.fence_ctl.op.sequence == 25u &&
                   e.hooks.reval_calls == 2 &&
                   e.hooks.reval_points[1] ==
                       (uint32_t)LV_HANDOVER_POINT_FENCE &&
                   e.hooks.reentrant_ok >= 2,
               "err=%s id=%llu phase=%u newgen=%llu reval=%d reentrant=%d",
               lvmps_err_name(err), (unsigned long long)h_id, info.phase,
               (unsigned long long)info.new_binding_gen, e.hooks.reval_calls,
               e.hooks.reentrant_ok);
    memset(&bind2, 0, sizeof(bind2));
    err = e.slots->get_binding(e.slots->ctx, slot_id, &bind2, &e.diag);
    m3sh_check(&r, "fenced_binding",
               err == LV_OK && bind2.state == (uint32_t)LV_SLOT_STATE_BOUND &&
                   bind2.binding_gen == 2u &&
                   m3sh_cell_eq(bind2.provider, cand) &&
                   bind2.binding_flags ==
                       (uint32_t)LV_SLOT_BINDING_FLAG_TRIAL_ONLY,
               "err=%s state=%u gen=%llu flags=%u", lvmps_err_name(err),
               bind2.state, (unsigned long long)bind2.binding_gen,
               bind2.binding_flags);
    {
        lv_slot_lease stale;
        memset(&stale, 0, sizeof(stale));
        err = m3sh_acquire(&e, slot_id, consumer, 0u, 1u, 0u, &stale);
        m3sh_check(&r, "old_gen_acquire_rejected_after_fence",
                   err == LV_E_STALE_HANDLE &&
                       e.diag.reason == LV_REASON_BINDING_STALE &&
                       stale.lease_id == 0u,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
    }
    memset(&lfenced, 0, sizeof(lfenced));
    err = m3sh_acquire(&e, slot_id, consumer,
                       (uint32_t)LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE, 2u, 0u,
                       &lfenced);
    m3sh_check(&r, "trial_lease_visible",
               err == LV_OK && lfenced.binding_gen == 2u &&
                   lfenced.binding_flags ==
                       (uint32_t)LV_SLOT_BINDING_FLAG_TRIAL_ONLY &&
                   m3sh_cell_eq(lfenced.provider, cand),
               "err=%s gen=%llu flags=%u", lvmps_err_name(err),
               (unsigned long long)lfenced.binding_gen,
               lfenced.binding_flags);
    err = m3sh_fence(&e, h_id, m3sh_op(25u), controller, &info2);
    m3sh_check(&r, "fence_idempotent",
               err == LV_OK &&
                   info2.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
                   e.hooks.reval_calls == 2,
               "err=%s reval=%d", lvmps_err_name(err), e.hooks.reval_calls);

    err = m3sh_commit(&e, h_id, m3sh_op(26u), controller, &info);
    m3sh_check(&r, "commit",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED &&
                   info.commit_ctl.op.sequence == 26u &&
                   info.decision_op.sequence == 1026u &&
                   info.last_revalidate.verdict == LV_TRI_LEGAL &&
                   e.hooks.reval_calls == 3 &&
                   e.hooks.reval_points[2] ==
                       (uint32_t)LV_HANDOVER_POINT_COMMIT,
               "err=%s phase=%u reval=%d", lvmps_err_name(err), info.phase,
               e.hooks.reval_calls);
    memset(&bind3, 0, sizeof(bind3));
    err = e.slots->get_binding(e.slots->ctx, slot_id, &bind3, &e.diag);
    m3sh_check(&r, "committed_binding_clears_trial",
               err == LV_OK && bind3.binding_flags == 0u &&
                   bind3.binding_gen == 2u,
               "err=%s flags=%u", lvmps_err_name(err), bind3.binding_flags);
    memset(&lcommit, 0, sizeof(lcommit));
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 2u, 0u, &lcommit);
    m3sh_check(&r, "commit_lease_no_trial",
               err == LV_OK && lcommit.binding_flags == 0u &&
                   lcommit.binding_gen == 2u,
               "err=%s flags=%u", lvmps_err_name(err), lcommit.binding_flags);
    err = m3sh_commit(&e, h_id, m3sh_op(26u), controller, &info2);
    m3sh_check(&r, "commit_idempotent",
               err == LV_OK &&
                   info2.phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED &&
                   e.hooks.reval_calls == 3,
               "err=%s reval=%d", lvmps_err_name(err), e.hooks.reval_calls);
    {
        lv_handover_abort a;
        lv_handover_info ai;
        memset(&a, 0, sizeof(a));
        memset(&ai, 0, sizeof(ai));
        a.struct_size = (uint32_t)sizeof(a);
        a.control = m3sh_ctl(m3sh_op(27u), controller);
        a.candidate_stopped_evidence = m3sh_ev(UINT64_C(0x5709));
        int detail_ok;
        (void)ai;
        err = e.handover->abort(e.handover->ctx, h_id, &a, &ai, &e.diag);
        detail_ok = e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_PHASE) == 0;
        memset(&ginfo, 0, sizeof(ginfo));
        (void)e.handover->get(e.handover->ctx, h_id, &ginfo, &e.diag);
        memset(&bind2, 0, sizeof(bind2));
        (void)e.slots->get_binding(e.slots->ctx, slot_id, &bind2, &e.diag);
        m3sh_check(&r, "abort_after_commit_rejected",
                   err == LV_E_NOT_READY && detail_ok &&
                       ginfo.phase ==
                           (uint32_t)LV_HANDOVER_PHASE_COMMITTED &&
                       bind2.binding_flags == 0u &&
                       bind2.binding_gen == 2u,
                   "err=%s detail_ok=%d phase=%u flags=%u",
                   lvmps_err_name(err), detail_ok, ginfo.phase,
                   bind2.binding_flags);
    }
    /* Retire: probe reports a residual old pending write -> retire_pending. */
    e.hooks.old_pending_writes = 2u;
    err = m3sh_retire(&e, h_id, m3sh_op(28u), controller, &info);
    m3sh_check(&r, "retire_residual",
               err == LV_E_DRAINING && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_RETIRE) == 0 &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED &&
                   info.retire_pending == 1u &&
                   info.residual_items == 1u &&
                   info.cleanup_ref == h_id &&
                   info.last_counts.old_pending_writes == 2u,
               "err=%s phase=%u pending=%u residual=%llu detail=%s",
               lvmps_err_name(err), info.phase, info.retire_pending,
               (unsigned long long)info.residual_items,
               e.diag.detail ? e.diag.detail : "?");
    /* Retry is allowed once the residual clears; the old generation never
     * reopens. */
    e.hooks.old_pending_writes = 0u;
    err = m3sh_retire(&e, h_id, m3sh_op(28u), controller, &info);
    m3sh_check(&r, "retire_retry_ok",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_RETIRED &&
                   info.retire_pending == 0u && info.residual_items == 0u &&
                   info.cleanup_ref == 0u &&
                   info.retire_ctl.op.sequence == 28u &&
                   e.hooks.reval_calls == 3,
               "err=%s phase=%u pending=%u reval=%d", lvmps_err_name(err),
               info.phase, info.retire_pending, e.hooks.reval_calls);
    memset(&bind3, 0, sizeof(bind3));
    err = e.slots->get_binding(e.slots->ctx, slot_id, &bind3, &e.diag);
    m3sh_check(&r, "slot_still_serves_after_retire",
               err == LV_OK && bind3.state == (uint32_t)LV_SLOT_STATE_BOUND &&
                   m3sh_cell_eq(bind3.provider, cand) &&
                   bind3.binding_gen == 2u,
               "err=%s state=%u", lvmps_err_name(err), bind3.state);
    memset(&lcommit, 0, sizeof(lcommit));
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 2u, 0u, &lcommit);
    m3sh_check(&r, "acquire_after_retire", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    {
        /* Service right handover never changes lifecycle ownership/states:
         * both provider Cells stay RUNNING. */
        lv_cell_info oi;
        lv_cell_info ci;
        memset(&oi, 0, sizeof(oi));
        memset(&ci, 0, sizeof(ci));
        m3sh_check(&r, "handover_does_not_change_cell_lifecycle",
                   lvmps_cell_core_get(e.cells, &oldp, &oi) == LV_OK &&
                       lvmps_cell_core_get(e.cells, &cand, &ci) == LV_OK &&
                       oi.state == (uint32_t)LV_CELL_RUNNING &&
                       ci.state == (uint32_t)LV_CELL_RUNNING &&
                       m3sh_cell_eq(oi.parent, (lv_cell_id){0u, 0u, 0u}),
                   "old=%u cand=%u", oi.state, ci.state);
    }
    if (err == LV_OK) {
        (void)e.slots->release(e.slots->ctx, &lcommit, &e.diag);
    }
    err = m3sh_retire(&e, h_id, m3sh_op(28u), controller, &info2);
    m3sh_check(&r, "retire_idempotent",
               err == LV_OK &&
                   info2.phase == (uint32_t)LV_HANDOVER_PHASE_RETIRED,
               "err=%s", lvmps_err_name(err));

    /* Stateless baseline export returns zero bytes. */
    memset(&bout, 0, sizeof(bout));
    bout.buf = bbuf;
    bout.cap = sizeof(bbuf);
    err = e.handover->export_baseline(e.handover->ctx, h_id, &bout, &e.diag);
    m3sh_check(&r, "stateless_baseline_empty",
               err == LV_OK && bout.len == 0u, "err=%s len=%zu",
               lvmps_err_name(err), bout.len);
    {
        lv_handover_info missing;
        memset(&missing, 0, sizeof(missing));
        err = e.handover->get(e.handover->ctx, 999u, &missing, &e.diag);
        m3sh_check(&r, "get_unknown_handover",
                   err == LV_E_STALE_HANDLE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_UNKNOWN) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }
    memset(&sst, 0, sizeof(sst));
    err = e.handover->stats(e.handover->ctx, &sst, &e.diag);
    ok = err == LV_OK && sst.prepared == 1u && sst.drained == 1u &&
         sst.fenced_total == 1u && sst.committed_total == 1u &&
         sst.retired_total == 1u && sst.active == 0u && sst.retired == 1u &&
         sst.revalidate_rejects == 0u && sst.fenced == 0u &&
         sst.committed == 0u && sst.drain_pending_observations >= 2u;
    m3sh_check(&r, "stats", ok,
               "err=%s prepared=%llu drained=%llu fenced=%llu committed=%llu "
               "retired=%llu active=%u pending_obs=%llu",
               lvmps_err_name(err), (unsigned long long)sst.prepared,
               (unsigned long long)sst.drained,
               (unsigned long long)sst.fenced_total,
               (unsigned long long)sst.committed_total,
               (unsigned long long)sst.retired_total, sst.active,
               (unsigned long long)sst.drain_pending_observations);
    m3sh_stop(&e);
    return m3sh_finish(&r, "m3_handover_commit_test");
}

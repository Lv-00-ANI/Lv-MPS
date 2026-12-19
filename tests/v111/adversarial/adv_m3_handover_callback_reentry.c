/* M3.B adversarial: callbacks run outside the handover/slots locks. A
 * revalidate hook that (a) performs read-only calls on the same service and
 * (b) attempts a conflicting mutation (commit during fence, fence during
 * abort) must neither deadlock nor corrupt state: the inner mutation is
 * rejected by the busy window and the outer transition completes.
 */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    m3sh_result r;
    lv_err err;
    lv_cell_id oldp;
    lv_cell_id cand;
    lv_cell_id controller;
    lv_slot_binding b;
    lv_slot_binding fb;
    lv_handover_info info;
    lv_handover_info cur;
    uint64_t slot_id = 0u;
    uint64_t h_id;

    memset(&r, 0, sizeof(r));
    memset(&b, 0, sizeof(b));
    memset(&fb, 0, sizeof(fb));
    memset(&info, 0, sizeof(info));
    memset(&cur, 0, sizeof(cur));
    err = m3sh_start(&e, 8u, 16u, 8u, 8u);
    m3sh_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3sh_finish(&r, "adv_m3_handover_callback_reentry");
    }
    err = m3sh_make_cell(&e, &oldp);
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &cand);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &controller);
    }
    m3sh_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));
    err = m3sh_setup_direct(&e, "svc.adv.reentry", oldp, &slot_id, &b);
    m3sh_check(&r, "setup", err == LV_OK, "err=%s", lvmps_err_name(err));
    err = m3sh_prepare(&e, &b, cand, (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                       m3sh_op(10u), controller, NULL, &info);
    h_id = info.handover_id;
    if (err == LV_OK) {
        err = m3sh_drain(&e, h_id, m3sh_op(11u), controller, &info);
    }
    m3sh_check(&r, "drained", err == LV_OK &&
                                  info.phase ==
                                      (uint32_t)LV_HANDOVER_PHASE_DRAINED,
               "err=%s phase=%u", lvmps_err_name(err), info.phase);

    /* Fence callback: reads succeed; an inner commit is rejected (busy). */
    e.hooks.reentrant_reads = 1;
    e.hooks.reentrant_mutation = 1;
    e.hooks.reentrant_mut_ret = LV_OK;
    err = m3sh_fence(&e, h_id, m3sh_op(12u), controller, &info);
    m3sh_check(&r, "fence_with_reentrant_callback",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
                   e.hooks.reentrant_mut_ret == LV_E_DRAINING &&
                   e.hooks.reentrant_ok >= 2 &&
                   e.hooks.reval_calls == 2,
               "err=%s phase=%u mut=%s reentrant_ok=%d reval=%d",
               lvmps_err_name(err), info.phase,
               lvmps_err_name(e.hooks.reentrant_mut_ret),
               e.hooks.reentrant_ok, e.hooks.reval_calls);
    {
        lv_handover_info g;
        memset(&g, 0, sizeof(g));
        err = e.handover->get(e.handover->ctx, h_id, &g, &e.diag);
        m3sh_check(&r, "inner_commit_not_recorded",
                   err == LV_OK &&
                       g.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
                       g.commit_ctl.op.sequence == 0u &&
                       g.fence_ctl.op.sequence == 12u,
                   "err=%s phase=%u commit_seq=%llu", lvmps_err_name(err),
                   g.phase, (unsigned long long)g.commit_ctl.op.sequence);
    }
    /* Abort callback: an inner fence is rejected; abort still restores. */
    e.hooks.reentrant_mutation = 2;
    e.hooks.reentrant_mut_ret = LV_OK;
    err = m3sh_abort(&e, h_id, m3sh_op(13u), controller, &info);
    m3sh_check(&r, "abort_with_reentrant_callback",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_ABORTED &&
                   info.restored_binding_gen == 3u &&
                   e.hooks.reentrant_mut_ret == LV_E_DRAINING &&
                   e.hooks.reentrant_ok >= 4 &&
                   e.hooks.reval_calls == 3,
               "err=%s phase=%u restored=%llu mut=%s reentrant_ok=%d",
               lvmps_err_name(err), info.phase,
               (unsigned long long)info.restored_binding_gen,
               lvmps_err_name(e.hooks.reentrant_mut_ret),
               e.hooks.reentrant_ok);
    memset(&cur, 0, sizeof(cur));
    err = e.handover->get(e.handover->ctx, h_id, &cur, &e.diag);
    m3sh_check(&r, "inner_fence_not_recorded",
               err == LV_OK &&
                   cur.phase == (uint32_t)LV_HANDOVER_PHASE_ABORTED &&
                   cur.fence_ctl.op.sequence == 12u &&
                   cur.abort_ctl.op.sequence == 13u &&
                   cur.new_binding_gen == 2u &&
                   cur.restored_binding_gen == 3u,
               "err=%s fence_seq=%llu abort_seq=%llu new=%llu restored=%llu",
               lvmps_err_name(err),
               (unsigned long long)cur.fence_ctl.op.sequence,
               (unsigned long long)cur.abort_ctl.op.sequence,
               (unsigned long long)cur.new_binding_gen,
               (unsigned long long)cur.restored_binding_gen);
    memset(&fb, 0, sizeof(fb));
    err = e.slots->get_binding(e.slots->ctx, slot_id, &fb, &e.diag);
    m3sh_check(&r, "final_binding",
               err == LV_OK && fb.binding_gen == 3u &&
                   m3sh_cell_eq(fb.provider, oldp) && fb.binding_flags == 0u,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)fb.binding_gen);
    m3sh_stop(&e);
    return m3sh_finish(&r, "adv_m3_handover_callback_reentry");
}

/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* M3.B handover negative: commit without a verifiable decision (missing
 * decision_op / decision evidence) is never guessed; it is rejected with
 * E_NOT_READY/handover.decision and the handover stays FENCED with the
 * candidate still TRIAL_ONLY and the old generation still not serving. */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    lv_err err;
    lv_cell_id oldp;
    lv_cell_id cand;
    lv_cell_id controller;
    lv_slot_binding b;
    lv_slot_binding after;
    lv_handover_info info;
    lv_handover_commit c;
    uint64_t slot_id = 0u;
    uint64_t h_id;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&after, 0, sizeof(after));
    memset(&info, 0, sizeof(info));
    memset(&c, 0, sizeof(c));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &oldp) != LV_OK ||
        m3sh_make_cell(&e, &cand) != LV_OK ||
        m3sh_make_cell(&e, &controller) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.decision", oldp, &slot_id, &b) !=
        LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_prepare(&e, &b, cand, (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                     m3sh_op(80u), controller, NULL, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    h_id = info.handover_id;
    if (m3sh_drain(&e, h_id, m3sh_op(81u), controller, &info) != LV_OK ||
        m3sh_fence(&e, h_id, m3sh_op(82u), controller, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    c.struct_size = (uint32_t)sizeof(c);
    c.control = m3sh_ctl(m3sh_op(83u), controller);
    c.decision_op = (lv_op_id){0u, 0u, 0u}; /* unknown decision */
    memset(&info, 0, sizeof(info));
    err = e.handover->commit(e.handover->ctx, h_id, &c, &info, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_DECISION) == 0;
    if (err == LV_E_NOT_READY && detail_ok) {
        lv_handover_info cur;
        lv_handover_stats hs;
        memset(&cur, 0, sizeof(cur));
        memset(&hs, 0, sizeof(hs));
        if (e.handover->get(e.handover->ctx, h_id, &cur, &e.diag) == LV_OK &&
            cur.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
            cur.commit_ctl.op.sequence == 0u &&
            e.handover->stats(e.handover->ctx, &hs, &e.diag) == LV_OK &&
            hs.committed_total == 0u && hs.fenced_total == 1u &&
            e.slots->get_binding(e.slots->ctx, slot_id, &after, &e.diag) ==
                LV_OK &&
            after.binding_flags ==
                (uint32_t)LV_SLOT_BINDING_FLAG_TRIAL_ONLY &&
            after.binding_gen == 2u && m3sh_cell_eq(after.provider, cand)) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

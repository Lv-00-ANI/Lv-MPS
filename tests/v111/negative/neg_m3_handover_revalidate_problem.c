/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M3.B handover negative: a PROBLEM verdict from the revalidate hook at fence
 * fails closed with E_OUT_OF_SCOPE/handover.revalidate; the phase stays
 * DRAINED, the old binding generation remains current and no candidate is
 * published. */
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
    lv_handover_info fi;
    uint64_t slot_id = 0u;
    uint64_t h_id;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&after, 0, sizeof(after));
    memset(&info, 0, sizeof(info));
    memset(&fi, 0, sizeof(fi));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &oldp) != LV_OK ||
        m3sh_make_cell(&e, &cand) != LV_OK ||
        m3sh_make_cell(&e, &controller) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.reval", oldp, &slot_id, &b) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_prepare(&e, &b, cand, (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                     m3sh_op(40u), controller, NULL, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    h_id = info.handover_id;
    if (m3sh_drain(&e, h_id, m3sh_op(41u), controller, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    m3sh_set_point(&e.hooks, (uint32_t)LV_HANDOVER_POINT_FENCE, LV_OK,
                   LV_TRI_PROBLEM, LV_OK, LV_REASON_OUT_OF_SCOPE);
    err = m3sh_fence(&e, h_id, m3sh_op(42u), controller, &fi);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_REVALIDATE) == 0;
    if (err == LV_E_OUT_OF_SCOPE && detail_ok) {
        lv_handover_info cur;
        lv_handover_stats hs;
        memset(&cur, 0, sizeof(cur));
        memset(&hs, 0, sizeof(hs));
        if (e.handover->get(e.handover->ctx, h_id, &cur, &e.diag) == LV_OK &&
            cur.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINED &&
            cur.new_binding_gen == 0u &&
            cur.last_revalidate.verdict == LV_TRI_PROBLEM &&
            cur.last_error == LV_E_OUT_OF_SCOPE &&
            e.handover->stats(e.handover->ctx, &hs, &e.diag) == LV_OK &&
            hs.revalidate_rejects == 1u && hs.fenced_total == 0u &&
            e.slots->get_binding(e.slots->ctx, slot_id, &after, &e.diag) ==
                LV_OK &&
            after.state == (uint32_t)LV_SLOT_STATE_DRAINED &&
            after.binding_gen == 1u && m3sh_cell_eq(after.provider, oldp)) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

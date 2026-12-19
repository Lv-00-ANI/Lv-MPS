/* LVMPS-NEG: reason=E_DRAINING exit=1 side_effect=0 */
/* M3.B handover negative: retire with unexpected old-side residual cleanup is
 * rejected with E_DRAINING/handover.retire and leaves retire_pending=1,
 * residual_items=1, cleanup_ref set, phase COMMITTED and the candidate bound. */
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
    lv_handover_info ri;
    uint64_t slot_id = 0u;
    uint64_t h_id;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&after, 0, sizeof(after));
    memset(&info, 0, sizeof(info));
    memset(&ri, 0, sizeof(ri));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &oldp) != LV_OK ||
        m3sh_make_cell(&e, &cand) != LV_OK ||
        m3sh_make_cell(&e, &controller) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.retire", oldp, &slot_id, &b) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_prepare(&e, &b, cand, (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                     m3sh_op(70u), controller, NULL, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    h_id = info.handover_id;
    if (m3sh_drain(&e, h_id, m3sh_op(71u), controller, &info) != LV_OK ||
        m3sh_fence(&e, h_id, m3sh_op(72u), controller, &info) != LV_OK ||
        m3sh_commit(&e, h_id, m3sh_op(73u), controller, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    e.hooks.old_background = 1u;
    err = m3sh_retire(&e, h_id, m3sh_op(74u), controller, &ri);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_RETIRE) == 0;
    if (err == LV_E_DRAINING && detail_ok &&
        ri.phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED &&
        ri.retire_pending == 1u && ri.residual_items == 1u &&
        ri.cleanup_ref == h_id &&
        ri.last_counts.old_background == 1u) {
        lv_handover_info cur;
        memset(&cur, 0, sizeof(cur));
        if (e.handover->get(e.handover->ctx, h_id, &cur, &e.diag) == LV_OK &&
            cur.phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED &&
            cur.retire_pending == 1u &&
            e.slots->get_binding(e.slots->ctx, slot_id, &after, &e.diag) ==
                LV_OK &&
            after.state == (uint32_t)LV_SLOT_STATE_BOUND &&
            after.binding_gen == 2u && m3sh_cell_eq(after.provider, cand) &&
            after.binding_flags == 0u) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

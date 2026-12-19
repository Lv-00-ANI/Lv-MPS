/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* M3.B handover negative: retire before COMMITTED is rejected with
 * E_NOT_READY/handover.phase; the FENCED candidate remains TRIAL_ONLY and the
 * baseline is not cleaned up. */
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
    lv_handover_retire r;
    uint64_t slot_id = 0u;
    uint64_t h_id;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&after, 0, sizeof(after));
    memset(&info, 0, sizeof(info));
    memset(&r, 0, sizeof(r));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &oldp) != LV_OK ||
        m3sh_make_cell(&e, &cand) != LV_OK ||
        m3sh_make_cell(&e, &controller) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.retirephase", oldp, &slot_id, &b) !=
        LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_prepare(&e, &b, cand, (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                     m3sh_op(110u), controller, NULL, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    h_id = info.handover_id;
    if (m3sh_drain(&e, h_id, m3sh_op(111u), controller, &info) != LV_OK ||
        m3sh_fence(&e, h_id, m3sh_op(112u), controller, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    r.struct_size = (uint32_t)sizeof(r);
    r.control = m3sh_ctl(m3sh_op(113u), controller);
    r.cleanup_evidence = m3sh_ev(UINT64_C(0xC1E4));
    err = e.handover->retire(e.handover->ctx, h_id, &r, &info, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_PHASE) == 0;
    if (err == LV_E_NOT_READY && detail_ok) {
        lv_handover_info cur;
        lv_handover_stats hs;
        memset(&cur, 0, sizeof(cur));
        memset(&hs, 0, sizeof(hs));
        if (e.handover->get(e.handover->ctx, h_id, &cur, &e.diag) == LV_OK &&
            cur.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
            cur.retire_pending == 0u &&
            e.handover->stats(e.handover->ctx, &hs, &e.diag) == LV_OK &&
            hs.retired_total == 0u &&
            e.slots->get_binding(e.slots->ctx, slot_id, &after, &e.diag) ==
                LV_OK &&
            after.binding_flags ==
                (uint32_t)LV_SLOT_BINDING_FLAG_TRIAL_ONLY &&
            after.binding_gen == 2u) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

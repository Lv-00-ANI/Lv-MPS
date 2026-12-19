/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* M3.B handover negative: abort after COMMITTED is rejected with
 * E_NOT_READY/handover.phase; the committed binding stays in force and no
 * old provider is republished. */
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
    lv_handover_info gi;
    uint64_t slot_id = 0u;
    uint64_t h_id;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&after, 0, sizeof(after));
    memset(&info, 0, sizeof(info));
    memset(&gi, 0, sizeof(gi));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &oldp) != LV_OK ||
        m3sh_make_cell(&e, &cand) != LV_OK ||
        m3sh_make_cell(&e, &controller) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.abortcommit", oldp, &slot_id, &b) !=
        LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_prepare(&e, &b, cand, (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                     m3sh_op(10u), controller, NULL, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    h_id = info.handover_id;
    if (m3sh_drain(&e, h_id, m3sh_op(11u), controller, &info) != LV_OK ||
        m3sh_fence(&e, h_id, m3sh_op(12u), controller, &info) != LV_OK ||
        m3sh_commit(&e, h_id, m3sh_op(13u), controller, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    err = m3sh_abort(&e, h_id, m3sh_op(14u), controller, &gi);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_PHASE) == 0;
    if (err == LV_E_NOT_READY && detail_ok) {
        lv_handover_info cur;
        memset(&cur, 0, sizeof(cur));
        if (e.handover->get(e.handover->ctx, h_id, &cur, &e.diag) == LV_OK &&
            cur.phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED &&
            e.slots->get_binding(e.slots->ctx, slot_id, &after, &e.diag) ==
                LV_OK &&
            after.binding_gen == 2u && m3sh_cell_eq(after.provider, cand) &&
            after.binding_flags == 0u) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M3.B handover negative: an ordinary handover that silently changes the type
 * pin is rejected with E_TYPE_MISMATCH/handover.compat before any callback or
 * admission close; the old binding remains BOUND at gen 1 and no handover is
 * created. */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    lv_err err;
    lv_cell_id oldp;
    lv_cell_id cand;
    lv_cell_id controller;
    lv_slot_binding b;
    lv_slot_binding after;
    lv_handover_prepare p;
    lv_handover_info info;
    uint64_t slot_id = 0u;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&after, 0, sizeof(after));
    memset(&info, 0, sizeof(info));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &oldp) != LV_OK ||
        m3sh_make_cell(&e, &cand) != LV_OK ||
        m3sh_make_cell(&e, &controller) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.compattype", oldp, &slot_id, &b) !=
        LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    memset(&p, 0, sizeof(p));
    m3sh_fill_prepare(&b, &p, cand, (uint32_t)LV_PROVIDER_DIRECT,
                      (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                      m3sh_ctl(m3sh_op(20u), controller));
    p.compat.new_type_pin.type_version = 2u;
    p.compat.new_type_pin.content_hash = UINT64_C(0xFEED);
    err = e.handover->prepare(e.handover->ctx, &p, &info, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_COMPAT) == 0;
    if (err == LV_E_TYPE_MISMATCH &&
        e.diag.reason == LV_REASON_TYPE_MISMATCH && detail_ok &&
        e.hooks.reval_calls == 0) {
        lv_handover_stats hs;
        memset(&hs, 0, sizeof(hs));
        if (e.handover->stats(e.handover->ctx, &hs, &e.diag) == LV_OK &&
            hs.prepared == 0u && hs.active == 0u &&
            e.slots->get_binding(e.slots->ctx, slot_id, &after, &e.diag) ==
                LV_OK &&
            after.state == (uint32_t)LV_SLOT_STATE_BOUND &&
            after.binding_gen == 1u && m3sh_cell_eq(after.provider, oldp)) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

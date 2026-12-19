/* LVMPS-NEG: reason=E_CONSTRAINT_CHANGED exit=1 side_effect=0 */
/* M3.B handover negative: an ordinary handover that changes an authorization
 * version without CONTROLLED_UPDATE is rejected with
 * E_CONSTRAINT_CHANGED/handover.compat; the old binding is untouched. */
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
    if (m3sh_setup_direct(&e, "svc.neg.auth", oldp, &slot_id, &b) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    memset(&p, 0, sizeof(p));
    m3sh_fill_prepare(&b, &p, cand, (uint32_t)LV_PROVIDER_DIRECT,
                      (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                      m3sh_ctl(m3sh_op(100u), controller));
    p.compat.new_auth_version = 99u;
    err = e.handover->prepare(e.handover->ctx, &p, &info, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_COMPAT) == 0;
    if (err == LV_E_CONSTRAINT_CHANGED &&
        e.diag.reason == LV_REASON_CONSTRAINT_CHANGED && detail_ok &&
        e.hooks.reval_calls == 0) {
        if (e.slots->get_binding(e.slots->ctx, slot_id, &after, &e.diag) ==
                LV_OK &&
            after.state == (uint32_t)LV_SLOT_STATE_BOUND &&
            after.binding_gen == 1u && m3sh_cell_eq(after.provider, oldp)) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_CONSTRAINT_CHANGED side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

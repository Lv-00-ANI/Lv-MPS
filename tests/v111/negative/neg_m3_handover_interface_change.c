/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M3.B handover negative: a changed required interface (interface_hash) is
 * rejected even under CONTROLLED_UPDATE: it needs reclassification and a new
 * assembly plan, not a handover. */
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
    if (m3sh_setup_direct(&e, "svc.neg.iface", oldp, &slot_id, &b) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    memset(&p, 0, sizeof(p));
    m3sh_fill_prepare(&b, &p, cand, (uint32_t)LV_PROVIDER_DIRECT,
                      (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                      m3sh_ctl(m3sh_op(30u), controller));
    p.compat.flags |=
        (uint32_t)(LV_HANDOVER_COMPAT_CONTROLLED_UPDATE |
                   LV_HANDOVER_COMPAT_DEFINITION_ADDITIVE);
    p.compat.controlled_update_op = m3sh_op(900u);
    p.compat.controlled_update_evidence = m3sh_ev(UINT64_C(0xC07));
    p.compat.new_protocol_version = 2u;
    p.compat.new_protocol_content_hash = UINT64_C(0x12345678);
    p.compat.new_protocol_interface_hash = UINT64_C(0x87654321);
    p.compat.definition_additive_evidence = m3sh_ev(UINT64_C(0xADD));
    err = e.handover->prepare(e.handover->ctx, &p, &info, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_COMPAT) == 0;
    if (err == LV_E_OUT_OF_SCOPE &&
        e.diag.reason == LV_REASON_OUT_OF_SCOPE && detail_ok &&
        e.hooks.reval_calls == 0) {
        if (e.slots->get_binding(e.slots->ctx, slot_id, &after, &e.diag) ==
                LV_OK &&
            after.binding_gen == 1u &&
            after.interface_hash == M3SH_PROTO_INTERFACE &&
            after.state == (uint32_t)LV_SLOT_STATE_BOUND) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

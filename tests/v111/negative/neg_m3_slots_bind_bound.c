/* LVMPS-NEG: reason=E_DRAINING exit=1 side_effect=0 */
/* M3.B slots negative: binding an already BOUND slot must be rejected with
 * E_DRAINING/slot.state; the current binding is unchanged (no replacement
 * outside handover). */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    lv_err err;
    lv_cell_id oldp;
    lv_cell_id other;
    lv_slot_binding b;
    lv_slot_binding after;
    uint64_t slot_id = 0u;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&after, 0, sizeof(after));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &oldp) != LV_OK ||
        m3sh_make_cell(&e, &other) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.bound", oldp, &slot_id, &b) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    err = m3sh_bind(&e, slot_id, other, (uint32_t)LV_PROVIDER_DIRECT,
                    (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS, 0u,
                    m3sh_op(20u), &after);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_STATE) == 0;
    if (err == LV_E_DRAINING && detail_ok) {
        lv_slot_binding cur;
        memset(&cur, 0, sizeof(cur));
        if (e.slots->get_binding(e.slots->ctx, slot_id, &cur, &e.diag) ==
                LV_OK &&
            cur.binding_gen == 1u && m3sh_cell_eq(cur.provider, oldp) &&
            cur.state == (uint32_t)LV_SLOT_STATE_BOUND) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

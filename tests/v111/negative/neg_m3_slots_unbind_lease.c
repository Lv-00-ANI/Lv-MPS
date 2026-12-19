/* LVMPS-NEG: reason=E_DRAINING exit=1 side_effect=0 */
/* M3.B slots negative: unbind with a live lease must be rejected with
 * E_DRAINING/slot.lease; the slot stays BOUND and the lease remains valid. */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    lv_err err;
    lv_cell_id provider;
    lv_cell_id consumer;
    lv_slot_binding b;
    lv_slot_binding after;
    lv_slot_lease lease;
    lv_slot_unbind_request ub;
    uint64_t slot_id = 0u;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&after, 0, sizeof(after));
    memset(&lease, 0, sizeof(lease));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &provider) != LV_OK ||
        m3sh_make_cell(&e, &consumer) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.unbind", provider, &slot_id, &b) !=
        LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_acquire(&e, slot_id, consumer, 0u, 1u, 0u, &lease) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    memset(&ub, 0, sizeof(ub));
    ub.struct_size = (uint32_t)sizeof(ub);
    ub.slot_id = slot_id;
    ub.op = m3sh_op(30u);
    ub.actor = consumer;
    err = e.slots->unbind(e.slots->ctx, &ub, &after, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_LEASE) == 0;
    if (err == LV_E_DRAINING && detail_ok) {
        lv_slot_binding cur;
        memset(&cur, 0, sizeof(cur));
        if (e.slots->get_binding(e.slots->ctx, slot_id, &cur, &e.diag) ==
                LV_OK &&
            cur.state == (uint32_t)LV_SLOT_STATE_BOUND &&
            cur.binding_gen == 1u && cur.lease_count == 1u &&
            e.slots->release(e.slots->ctx, &lease, &e.diag) == LV_OK) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

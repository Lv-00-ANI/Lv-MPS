/* LVMPS-NEG: reason=BINDING_STALE exit=1 side_effect=0 */
/* M3.B slots negative: acquire naming a stale binding generation (old ticket
 * / old binding_gen) is rejected with E_STALE_HANDLE/BINDING_STALE/slot.binding
 * and no lease is issued; the call is never retried under the new generation. */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    lv_err err;
    lv_cell_id provider;
    lv_cell_id consumer;
    lv_slot_binding b;
    lv_slot_lease lease;
    lv_slot_unbind_request ub;
    uint64_t slot_id = 0u;
    lv_slots_stats st;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&lease, 0, sizeof(lease));
    memset(&st, 0, sizeof(st));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &provider) != LV_OK ||
        m3sh_make_cell(&e, &consumer) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.stale", provider, &slot_id, &b) !=
        LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    memset(&ub, 0, sizeof(ub));
    ub.struct_size = (uint32_t)sizeof(ub);
    ub.slot_id = slot_id;
    ub.op = m3sh_op(40u);
    ub.actor = consumer;
    {
        lv_slot_binding ub_out;
        memset(&ub_out, 0, sizeof(ub_out));
        if (e.slots->unbind(e.slots->ctx, &ub, &ub_out, &e.diag) != LV_OK) {
            m3sh_stop(&e);
            return 2;
        }
    }
    if (m3sh_bind(&e, slot_id, provider, (uint32_t)LV_PROVIDER_DIRECT,
                  (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS, 1u, m3sh_op(41u),
                  &b) != LV_OK ||
        b.binding_gen != 2u) {
        m3sh_stop(&e);
        return 2;
    }
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 1u, 0u, &lease);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_BINDING) == 0;
    if (err == LV_E_STALE_HANDLE && e.diag.reason == LV_REASON_BINDING_STALE &&
        detail_ok && lease.lease_id == 0u) {
        lv_slot_binding cur;
        memset(&cur, 0, sizeof(cur));
        if (e.slots->get_binding(e.slots->ctx, slot_id, &cur, &e.diag) ==
                LV_OK &&
            cur.binding_gen == 2u && cur.lease_count == 0u &&
            e.slots->stats(e.slots->ctx, &st, &e.diag) == LV_OK &&
            st.stale_binding_rejects == 1u) {
            printf("LVMPS-NEG-RESULT exit=1 reason=BINDING_STALE side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

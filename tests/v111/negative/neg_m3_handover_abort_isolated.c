/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M3.B handover negative: when the abort revalidation fails, the handover
 * becomes ISOLATED (never a virtual rollback): the old provider is NOT
 * republished, the slot stops admitting (DRAINED), residual responsibility is
 * recorded and a retry cannot silently recover. */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    lv_err err;
    lv_cell_id oldp;
    lv_cell_id cand;
    lv_cell_id consumer;
    lv_cell_id controller;
    lv_slot_binding b;
    lv_slot_binding after;
    lv_slot_lease lease;
    lv_handover_info info;
    lv_handover_info ai;
    uint64_t slot_id = 0u;
    uint64_t h_id;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&after, 0, sizeof(after));
    memset(&lease, 0, sizeof(lease));
    memset(&info, 0, sizeof(info));
    memset(&ai, 0, sizeof(ai));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &oldp) != LV_OK ||
        m3sh_make_cell(&e, &cand) != LV_OK ||
        m3sh_make_cell(&e, &consumer) != LV_OK ||
        m3sh_make_cell(&e, &controller) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.isolate", oldp, &slot_id, &b) !=
        LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_prepare(&e, &b, cand, (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                     m3sh_op(60u), controller, NULL, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    h_id = info.handover_id;
    if (m3sh_drain(&e, h_id, m3sh_op(61u), controller, &info) != LV_OK ||
        m3sh_fence(&e, h_id, m3sh_op(62u), controller, &info) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    m3sh_set_point(&e.hooks, (uint32_t)LV_HANDOVER_POINT_ABORT, LV_OK,
                   LV_TRI_PROBLEM, LV_OK, LV_REASON_OUT_OF_SCOPE);
    err = m3sh_abort(&e, h_id, m3sh_op(63u), controller, &ai);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_ABORT) == 0;
    if (err == LV_E_OUT_OF_SCOPE && detail_ok) {
        lv_handover_info cur;
        memset(&cur, 0, sizeof(cur));
        if (e.handover->get(e.handover->ctx, h_id, &cur, &e.diag) == LV_OK &&
            cur.phase == (uint32_t)LV_HANDOVER_PHASE_ISOLATED &&
            cur.restored_binding_gen == 0u &&
            cur.residual_items == 1u && cur.cleanup_ref == h_id &&
            cur.last_revalidate.verdict == LV_TRI_PROBLEM &&
            e.slots->get_binding(e.slots->ctx, slot_id, &after, &e.diag) ==
                LV_OK &&
            after.state == (uint32_t)LV_SLOT_STATE_DRAINED &&
            after.binding_gen == 2u &&
            m3sh_cell_eq(after.provider, cand) &&
            m3sh_acquire(&e, slot_id, consumer, 0u, 0u, 0u, &lease) ==
                LV_E_DRAINING &&
            lease.lease_id == 0u) {
            /* A retry with the same op returns the recorded failure and does
             * not magically restore the old provider. */
            lv_handover_info retry;
            lv_err e2;
            memset(&retry, 0, sizeof(retry));
            e2 = m3sh_abort(&e, h_id, m3sh_op(63u), controller, &retry);
            if (e2 == LV_E_OUT_OF_SCOPE &&
                e.handover->get(e.handover->ctx, h_id, &cur, &e.diag) ==
                    LV_OK &&
                cur.phase == (uint32_t)LV_HANDOVER_PHASE_ISOLATED) {
                printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
                m3sh_stop(&e);
                return 1;
            }
        }
    }
    m3sh_stop(&e);
    return 2;
}

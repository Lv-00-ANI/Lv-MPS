/* LVMPS-NEG: reason=E_DRAINING exit=1 side_effect=0 */
/* M3.B slots negative: removing a broker backend that is pinned by an
 * identity-sensitive lease must be rejected with E_DRAINING/slot.broker; the
 * backend stays registered and the lease remains valid. */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    lv_err err;
    lv_cell_id broker;
    lv_cell_id backend;
    lv_cell_id consumer;
    lv_slot_binding b;
    lv_slot_lease lease;
    lv_broker_backend_spec bs;
    lv_broker_backend_record br;
    lv_broker_select_request sel;
    lv_broker_current cur;
    lv_broker_remove_request rr;
    lv_broker_backend_record list[4];
    uint64_t slot_id = 0u;
    size_t count = 0u;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&br, 0, sizeof(br));
    memset(&cur, 0, sizeof(cur));
    memset(&lease, 0, sizeof(lease));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &broker) != LV_OK ||
        m3sh_make_cell(&e, &backend) != LV_OK ||
        m3sh_make_cell(&e, &consumer) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_create_slot(&e, "svc.neg.broker", "m3.demo", &slot_id) != LV_OK ||
        m3sh_bind(&e, slot_id, broker, (uint32_t)LV_PROVIDER_BROKER,
                  (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS, 0u, m3sh_op(50u),
                  &b) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    memset(&bs, 0, sizeof(bs));
    bs.struct_size = (uint32_t)sizeof(bs);
    bs.broker = broker;
    bs.backend = backend;
    bs.protocol_version = M3SH_PROTO_VERSION;
    bs.content_hash = M3SH_PROTO_CONTENT;
    bs.weight = 1u;
    bs.op = m3sh_op(51u);
    bs.actor = broker;
    if (e.slots->broker_add_backend(e.slots->ctx, &bs, &br, &e.diag) !=
        LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    memset(&sel, 0, sizeof(sel));
    sel.struct_size = (uint32_t)sizeof(sel);
    sel.broker = broker;
    sel.backend = backend;
    sel.protocol_version = M3SH_PROTO_VERSION;
    sel.content_hash = M3SH_PROTO_CONTENT;
    sel.op = m3sh_op(52u);
    sel.actor = broker;
    if (e.slots->broker_select(e.slots->ctx, &sel, &cur, &e.diag) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_acquire(&e, slot_id, consumer,
                     (uint32_t)LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE, 0u, 0u,
                     &lease) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    memset(&rr, 0, sizeof(rr));
    rr.struct_size = (uint32_t)sizeof(rr);
    rr.broker = broker;
    rr.backend = backend;
    rr.protocol_version = M3SH_PROTO_VERSION;
    rr.content_hash = M3SH_PROTO_CONTENT;
    rr.op = m3sh_op(53u);
    rr.actor = broker;
    err = e.slots->broker_remove_backend(e.slots->ctx, &rr, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_BROKER) == 0;
    if (err == LV_E_DRAINING && detail_ok) {
        memset(list, 0, sizeof(list));
        count = 0u;
        if (e.slots->broker_list_backends(e.slots->ctx, broker,
                                          M3SH_PROTO_CONTENT, list, 4u,
                                          &count, &e.diag) == LV_OK &&
            count == 1u && list[0].pinned_leases == 1u &&
            e.slots->release(e.slots->ctx, &lease, &e.diag) == LV_OK) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

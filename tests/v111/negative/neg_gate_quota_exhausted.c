/* LVMPS-NEG: reason=E_POOL_FULL exit=1 side_effect=0 */
/* Quota=2: a second 2-unit admission must be rejected without oversubscription,
 * without a ticket, with the first reservation intact and a fault fact.
 */
#include "neg_gate_support.h"

int main(void) {
    neg_env e;
    neg_opts o = neg_opts_default();
    lv_gate_request req;
    lv_ticket t1;
    lv_ticket t2;
    lv_diag d;
    lv_gate_stats s;
    lv_cell_info ci;
    lv_fault_record fr;
    lv_finish_report rep;
    uint32_t fc = 0u;
    lv_err err;

    o.child_quota = 2u;
    o.child_max_inflight = 4u;
    NEG_CHECK(neg_env_init(&e, &o) == 0);
    NEG_CHECK(neg_req(&e, &req) == 0);
    req.reserved_units = 2u;
    memset(&t1, 0, sizeof(t1));
    NEG_ERR(lvmps_gate_admit(e.gate, &req, &t1, NULL), LV_OK);
    NEG_CHECK(t1.ticket_id != 0u);

    NEG_CHECK(neg_req(&e, &req) == 0);
    req.reserved_units = 2u;
    memset(&t2, 0xAA, sizeof(t2));
    err = lvmps_gate_admit(e.gate, &req, &t2, &d);
    NEG_ERR(err, LV_E_POOL_FULL);
    NEG_CHECK(d.status == LV_E_POOL_FULL);
    NEG_CHECK(d.reason == LV_REASON_CAPACITY);
    NEG_CHECK(t2.ticket_id == 0u);

    NEG_ERR(lvmps_gate_stats(e.gate, &s), LV_OK);
    NEG_CHECK(s.admitted == 1u && s.rejected == 1u);
    NEG_CHECK(s.in_flight == 1u && s.reserved_units == 2u);
    NEG_ERR(lvmps_cell_core_get(e.cells, &e.child, &ci), LV_OK);
    NEG_CHECK(ci.in_flight == 1u && ci.reserved_units == 2u);

    NEG_ERR(lvmps_fault_count(e.faults, &fc), LV_OK);
    NEG_CHECK(fc == 1u);
    NEG_ERR(lvmps_fault_get(e.faults, 0u, &fr), LV_OK);
    NEG_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED);
    NEG_CHECK(fr.reason == (uint32_t)LV_REASON_CAPACITY);
    NEG_CHECK(fr.default_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK);

    memset(&rep, 0, sizeof(rep));
    rep.outcome = LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    NEG_ERR(lvmps_gate_finish(e.gate, &t1, &rep, NULL), LV_OK);
    NEG_ERR(lvmps_gate_stats(e.gate, &s), LV_OK);
    NEG_CHECK(s.in_flight == 0u && s.reserved_units == 0u);
    NEG_ERR(lvmps_cell_core_get(e.cells, &e.child, &ci), LV_OK);
    NEG_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u);
    return neg_finish("1", "E_POOL_FULL", 1);
}

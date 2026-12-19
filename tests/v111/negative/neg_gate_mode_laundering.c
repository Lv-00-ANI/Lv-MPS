/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* An unrestricted target capability presented to a restricted actor must be
 * rejected before any hook/target runs; zero effect and a BLOCKED fault fact.
 */
#include "neg_gate_support.h"

int main(void) {
    neg_env e;
    neg_opts o = neg_opts_default();
    lv_handle_spec hs;
    lv_handle hun;
    lv_gate_request req;
    lv_finish_report rep;
    lv_diag d;
    lv_gate_stats s;
    lv_cell_info ci;
    lv_fault_record fr;
    uint32_t fc = 0u;
    int target_calls = 0;
    lv_err err;

    NEG_CHECK(neg_env_init(&e, &o) == 0);
    memset(&hs, 0, sizeof(hs));
    hs.owner = e.child;
    hs.type = 0x22u;
    hs.mode = LV_MODE_UNRESTRICTED;
    NEG_ERR(lvmps_handle_issue(e.handles, &hs, &hun), LV_OK);

    NEG_CHECK(neg_req(&e, &req) == 0);
    req.target = hun;
    req.mode = LV_MODE_UNRESTRICTED;
    memset(&rep, 0, sizeof(rep));
    err = lvmps_gate_invoke(e.gate, &req, neg_target_count, &target_calls,
                            &rep, &d);
    NEG_ERR(err, LV_E_OUT_OF_SCOPE);
    NEG_CHECK(d.status == LV_E_OUT_OF_SCOPE);
    NEG_CHECK(d.reason == LV_REASON_MODE_VIOLATION);
    NEG_CHECK(target_calls == 0);
    NEG_CHECK(rep.outcome == LV_FINISH_NOT_PERFORMED);

    NEG_ERR(lvmps_gate_stats(e.gate, &s), LV_OK);
    NEG_CHECK(s.admitted == 0u && s.rejected == 1u);
    NEG_CHECK(s.in_flight == 0u && s.reserved_units == 0u);
    NEG_CHECK(s.callbacks_invoked == 0u);
    NEG_ERR(lvmps_cell_core_get(e.cells, &e.child, &ci), LV_OK);
    NEG_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u);

    NEG_ERR(lvmps_fault_count(e.faults, &fc), LV_OK);
    NEG_CHECK(fc == 1u);
    NEG_ERR(lvmps_fault_get(e.faults, 0u, &fr), LV_OK);
    NEG_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED);
    NEG_CHECK(fr.reason == (uint32_t)LV_REASON_MODE_VIOLATION);
    NEG_CHECK(fr.default_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK);
    NEG_CHECK(fr.actual_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK);
    NEG_CHECK(fr.subject.realm == e.child.realm &&
              fr.subject.instance == e.child.instance &&
              fr.subject.generation == e.child.generation);
    NEG_CHECK(fr.mode == (uint32_t)LV_MODE_UNRESTRICTED);
    return neg_finish("1", "E_OUT_OF_SCOPE", 1);
}

/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* A check hook answering PROBLEM (with an explicit AUTH_DENIED reason) must
 * block the operation: target never invoked, nothing reserved, fault recorded.
 */
#include "neg_gate_support.h"

int main(void) {
    neg_env e;
    neg_opts o = neg_opts_default();
    neg_probe probe;
    lv_gate_hook h;
    lv_gate_request req;
    lv_finish_report rep;
    lv_diag d;
    lv_gate_stats s;
    lv_cell_info ci;
    lv_fault_record fr;
    uint32_t fc = 0u;
    int target_calls = 0;
    lv_err err;

    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    NEG_CHECK(neg_env_init(&e, &o) == 0);
    memset(&probe, 0, sizeof(probe));
    probe.verdict = LV_TRI_PROBLEM;
    probe.reason = LV_REASON_AUTH_DENIED;
    h = neg_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "neg.check",
                      &probe);
    NEG_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK);

    NEG_CHECK(neg_req(&e, &req) == 0);
    memset(&rep, 0, sizeof(rep));
    err = lvmps_gate_invoke(e.gate, &req, neg_target_count, &target_calls,
                            &rep, &d);
    NEG_ERR(err, LV_E_OUT_OF_SCOPE);
    NEG_CHECK(d.status == LV_E_OUT_OF_SCOPE);
    NEG_CHECK(d.reason == LV_REASON_AUTH_DENIED);
    NEG_CHECK((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u);
    NEG_CHECK(probe.calls == 1);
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
    NEG_CHECK(fr.reason == (uint32_t)LV_REASON_AUTH_DENIED);
    NEG_CHECK(fr.default_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK);
    NEG_CHECK(fr.actual_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK);
    return neg_finish("1", "E_OUT_OF_SCOPE", 1);
}

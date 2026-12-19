/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* STRICT_HOT gate with a registered slow hook must fail closed before the
 * slow hook is called; no target callback, no reservation, fault recorded.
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
    lv_fault_record fr;
    uint32_t fc = 0u;
    int target_calls = 0;
    lv_err err;

    o.gate_flags = LV_GATE_FLAG_STRICT_HOT;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    NEG_CHECK(neg_env_init(&e, &o) == 0);
    memset(&probe, 0, sizeof(probe));
    probe.verdict = LV_TRI_LEGAL;
    probe.reason = LV_REASON_NONE;
    h = neg_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_SLOW, "neg.slow",
                      &probe);
    NEG_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK);

    NEG_CHECK(neg_req(&e, &req) == 0);
    memset(&rep, 0, sizeof(rep));
    err = lvmps_gate_invoke(e.gate, &req, neg_target_count, &target_calls,
                            &rep, &d);
    NEG_ERR(err, LV_E_NOT_READY);
    NEG_CHECK(d.status == LV_E_NOT_READY);
    NEG_CHECK(d.reason == LV_REASON_SLOW_PATH_DISALLOWED);
    NEG_CHECK(probe.calls == 0);
    NEG_CHECK(target_calls == 0);
    NEG_CHECK(rep.outcome == LV_FINISH_NOT_PERFORMED);

    NEG_ERR(lvmps_gate_stats(e.gate, &s), LV_OK);
    NEG_CHECK(s.admitted == 0u && s.rejected == 1u);
    NEG_CHECK(s.slow_hook_calls == 0u && s.callbacks_invoked == 0u);
    NEG_CHECK(s.in_flight == 0u && s.reserved_units == 0u);

    NEG_ERR(lvmps_fault_count(e.faults, &fc), LV_OK);
    NEG_CHECK(fc == 1u);
    NEG_ERR(lvmps_fault_get(e.faults, 0u, &fr), LV_OK);
    NEG_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED);
    NEG_CHECK(fr.reason == (uint32_t)LV_REASON_SLOW_PATH_DISALLOWED);
    NEG_CHECK(fr.default_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK);
    return neg_finish("1", "E_NOT_READY", 1);
}

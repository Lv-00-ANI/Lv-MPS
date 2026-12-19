/* LVMPS-NEG: reason=OUT_OF_SCOPE exit=1 side_effect=0 */
/* M1.C negative: an explicit empty allow set (entry_count == 0) is a proven
 * out-of-scope denial (E_OUT_OF_SCOPE/OUT_OF_SCOPE), zero callback and a fault
 * fact; it must not be treated as an allow-all. */
#include "unit/m1_constraint_test_util.h"

int main(void) {
    m1cu_env e;
    lv_cell_id task;
    lv_handle target;
    lv_gate_request req;
    m1cu_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_allow_view_info view;
    lv_allow_binding binding;
    uint32_t f0;
    uint32_t f1;
    lv_err err;

    memset(&view, 0, sizeof(view));
    memset(&binding, 0, sizeof(binding));
    if (m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 64u) != LV_OK) {
        return 2;
    }
    err = m1cu_make_task(&e, 8u, 2u, &task);
    if (err == LV_OK) err = m1cu_compile(&e, NULL, 0u, &view);
    if (err == LV_OK) err = m1cu_install(&e, task, &view, &binding);
    if (err == LV_OK) {
        err = m1cu_set_versions(&e, task, binding.view_epoch,
                                binding.constraint_version);
    }
    if (err == LV_OK) err = m1cu_issue(&e, task, 0x3600u, &target);
    if (err == LV_OK) {
        err = m1cu_request(&e, task, target, 0x3600u,
                           (uint32_t)LV_EFFECT_NONE, 0u, &req);
    }
    if (err != LV_OK || binding.view_epoch == 0u) {
        return 2;
    }
    m1cu_fill_versions(&req, binding.view_epoch, binding.constraint_version);
    f0 = m1cu_fault_count(&e);
    err = m1cu_invoke(&e, &req, &obs, &report, &diag);
    f1 = m1cu_fault_count(&e);
    (void)m1cu_stop(&e);
    if (err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
        obs.calls == 0 && obs.effects == 0 && f1 == f0 + 1u &&
        report.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED) {
        printf("LVMPS-NEG-RESULT exit=1 reason=OUT_OF_SCOPE side_effect=0\n");
        return 1;
    }
    return 0;
}

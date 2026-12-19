/* LVMPS-NEG: reason=VERSION_MISMATCH exit=1 side_effect=0 */
/* M1.C negative: after reinstalling a newer view (new epoch), a request bound
 * to the old epoch is rejected by the CHECK hook with
 * E_UNJUDGED/VERSION_MISMATCH (gate tuple still equals the request), zero
 * callback and a fault fact. */
#include "unit/m1_constraint_test_util.h"

int main(void) {
    m1cu_env e;
    lv_cell_id task;
    lv_handle target;
    lv_gate_request req;
    m1cu_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_allow_entry entry1 = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3600u, 0u);
    lv_allow_entry entry2 = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3600u, 1u);
    lv_allow_view_info v1;
    lv_allow_view_info v2;
    lv_allow_binding b1;
    lv_allow_binding b2;
    uint32_t f0;
    uint32_t f1;
    lv_err err;

    memset(&v1, 0, sizeof(v1));
    memset(&v2, 0, sizeof(v2));
    memset(&b1, 0, sizeof(b1));
    memset(&b2, 0, sizeof(b2));
    if (m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 64u) != LV_OK) {
        return 2;
    }
    err = m1cu_make_task(&e, 8u, 2u, &task);
    if (err == LV_OK) err = m1cu_compile(&e, &entry1, 1u, &v1);
    if (err == LV_OK) err = m1cu_compile(&e, &entry2, 1u, &v2);
    if (err == LV_OK) err = m1cu_install(&e, task, &v1, &b1);
    if (err == LV_OK) {
        err = m1cu_set_versions(&e, task, b1.view_epoch, b1.constraint_version);
    }
    if (err == LV_OK) err = m1cu_install(&e, task, &v2, &b2);
    if (err == LV_OK) err = m1cu_issue(&e, task, 0x3600u, &target);
    if (err == LV_OK) {
        err = m1cu_request(&e, task, target, 0x3600u,
                           (uint32_t)LV_EFFECT_NONE, 0u, &req);
    }
    if (err != LV_OK || b1.view_epoch == 0u || b2.view_epoch == b1.view_epoch) {
        return 2;
    }
    m1cu_fill_versions(&req, b1.view_epoch, b1.constraint_version);
    f0 = m1cu_fault_count(&e);
    err = m1cu_invoke(&e, &req, &obs, &report, &diag);
    f1 = m1cu_fault_count(&e);
    (void)m1cu_stop(&e);
    if (err == LV_E_UNJUDGED && diag.reason == LV_REASON_VERSION_MISMATCH &&
        obs.calls == 0 && obs.effects == 0 && f1 == f0 + 1u &&
        report.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED) {
        printf("LVMPS-NEG-RESULT exit=1 reason=VERSION_MISMATCH side_effect=0\n");
        return 1;
    }
    return 0;
}

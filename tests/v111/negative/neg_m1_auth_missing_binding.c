/* LVMPS-NEG: reason=AUTH_MISSING exit=1 side_effect=0 */
/* M1.C negative: a restricted task with no explicit kernel-default binding
 * must be rejected by the AUTH hook with E_UNJUDGED/AUTH_MISSING, zero target
 * callback and a fault fact appended. */
#include "unit/m1_auth_test_util.h"

int main(void) {
    m1au_env e;
    lv_cell_id task;
    lv_handle target;
    lv_gate_request req;
    m1au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    uint32_t f0;
    uint32_t f1;
    lv_err err;

    if (m1au_start(&e, LV_GATE_REQUIRE_AUTH, 64u) != LV_OK) {
        return 2;
    }
    err = m1au_make_task(&e, 8u, 2u, &task);
    if (err == LV_OK) {
        err = m1au_set_versions(&e, task, 1u, 1u, 1u, 1u, 0u);
    }
    if (err == LV_OK) {
        err = m1au_issue(&e, task, 0x3600u, &target);
    }
    if (err == LV_OK) {
        err = m1au_request(&e, task, target, 0x3600u,
                           (uint32_t)LV_EFFECT_NONE, 0u, &req);
    }
    if (err != LV_OK) {
        return 2;
    }
    m1au_fill_versions(&req, 1u, 1u, 1u, 1u, 0u);
    f0 = m1au_fault_count(&e);
    err = m1au_invoke(&e, &req, &obs, &report, &diag);
    f1 = m1au_fault_count(&e);
    if (err == LV_E_UNJUDGED && diag.reason == LV_REASON_AUTH_MISSING &&
        obs.calls == 0 && obs.effects == 0 && f1 == f0 + 1u &&
        report.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED) {
        lv_kernel_auth_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        lv_err serr = e.ops->stats(e.ops->ctx, &st, &e.diag);
        (void)m1au_stop(&e);
        if (serr == LV_OK && st.bindings == 0u && st.undecidable == 1u) {
            printf("LVMPS-NEG-RESULT exit=1 reason=AUTH_MISSING side_effect=0\n");
            return 1;
        }
        return 0;
    }
    (void)m1au_stop(&e);
    return 0;
}

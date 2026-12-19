/* LVMPS-NEG: reason=AUTH_MISSING exit=1 side_effect=0 */
/* M1.C negative: after a rebind, the old auth_version tuple must no longer
 * pass even though the gate tuples were set to the old values; the hook fails
 * closed with E_UNJUDGED/AUTH_MISSING and zero callback. */
#include "unit/m1_auth_test_util.h"

int main(void) {
    m1au_env e;
    lv_cell_id task;
    lv_handle target;
    lv_gate_request req;
    m1au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_auth_binding_record b1;
    lv_auth_binding_record b2;
    uint32_t f0;
    uint32_t f1;
    lv_err err;

    memset(&b1, 0, sizeof(b1));
    memset(&b2, 0, sizeof(b2));
    if (m1au_start(&e, LV_GATE_REQUIRE_AUTH, 64u) != LV_OK) {
        return 2;
    }
    err = m1au_make_task(&e, 8u, 2u, &task);
    if (err == LV_OK) {
        err = m1au_bind(&e, task, 7u, 3u, 5u, &b1);
    }
    if (err == LV_OK) {
        err = m1au_bind(&e, task, 8u, 3u, 5u, &b2);
    }
    if (err == LV_OK) {
        err = m1au_set_versions(&e, task, 1u, 2u, 3u, 5u, b1.auth_version);
    }
    if (err == LV_OK) {
        err = m1au_issue(&e, task, 0x3600u, &target);
    }
    if (err == LV_OK) {
        err = m1au_request(&e, task, target, 0x3600u,
                           (uint32_t)LV_EFFECT_NONE, 0u, &req);
    }
    if (err != LV_OK || b2.auth_version <= b1.auth_version) {
        return 2;
    }
    m1au_fill_versions(&req, 1u, 2u, 3u, 5u, b1.auth_version);
    f0 = m1au_fault_count(&e);
    err = m1au_invoke(&e, &req, &obs, &report, &diag);
    f1 = m1au_fault_count(&e);
    if (err == LV_E_UNJUDGED && diag.reason == LV_REASON_AUTH_MISSING &&
        obs.calls == 0 && obs.effects == 0 && f1 == f0 + 1u) {
        lv_auth_binding_record g;
        memset(&g, 0, sizeof(g));
        lv_err ge = e.ops->get_binding(e.ops->ctx, &task, &g, &e.diag);
        (void)m1au_stop(&e);
        if (ge == LV_OK && g.auth_version == b2.auth_version) {
            printf("LVMPS-NEG-RESULT exit=1 reason=AUTH_MISSING side_effect=0\n");
            return 1;
        }
        return 0;
    }
    (void)m1au_stop(&e);
    return 0;
}

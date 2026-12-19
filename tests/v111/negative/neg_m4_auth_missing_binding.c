/* LVMPS-NEG: reason=AUTH_MISSING exit=1 side_effect=0 */
/* M4.A negative: a task with neither an M4 B nor an explicit M1 binding is
 * rejected by the AUTH hook (E_UNJUDGED/AUTH_MISSING), zero target callback,
 * one fault fact; model decide without B is UNDECIDABLE/AUTH_MISSING. */
#include "unit/m4_auth_test_util.h"

int main(void) {
    m4au_env e;
    lv_cell_id task;
    lv_handle target;
    m4au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    uint32_t f0, f1;
    lv_err err;
    lv_auth_query q;
    lv_auth_result res;
    m4au_query_opts o;
    uint8_t fbuf[256];

    if (m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH) != LV_OK) {
        return 2;
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 1024u, 8u, &e.root);
    if (err == LV_OK) {
        err = m4au_add_cell(&e, e.root, 256u, 4u, &task);
    }
    if (err == LV_OK) {
        err = m4au_issue(&e, task, 0x100u, &target);
    }
    if (err != LV_OK) {
        (void)m4au_stop(&e);
        return 2;
    }
    f0 = m4au_fault_count(&e);
    err = m4au_gate_admit(&e, task, target, 0x100u,
                          (uint32_t)LV_EFFECT_NONE, 1u, 1u, 1u, 1u, &obs,
                          &report, &diag);
    f1 = m4au_fault_count(&e);
    memset(&o, 0, sizeof(o));
    o.subject = task;
    o.binding_gen = 1u;
    o.task_gen = 1u;
    o.mode = (uint32_t)LV_MODE_RESTRICTED;
    o.effect_kind = (uint32_t)LV_EFFECT_NONE;
    o.target_type = 0x100u;
    o.units = 1u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    {
        lv_err derr = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        int ok = err == LV_E_UNJUDGED &&
                 diag.reason == LV_REASON_AUTH_MISSING && obs.calls == 0 &&
                 obs.effects == 0 && f1 == f0 + 1u &&
                 derr == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
                 res.reason == LV_REASON_AUTH_MISSING;
        (void)m4au_stop(&e);
        if (ok) {
            printf("LVMPS-NEG-RESULT exit=1 reason=AUTH_MISSING side_effect=0\n");
            return 1;
        }
    }
    return 0;
}

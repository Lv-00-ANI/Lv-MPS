/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M1.C negative: installing an unknown view id/version is rejected with
 * E_OUT_OF_SCOPE and leaves no task binding (get_binding -> E_NOT_READY). */
#include "unit/m1_constraint_test_util.h"

int main(void) {
    m1cu_env e;
    lv_cell_id task;
    lv_allow_binding binding;
    lv_allow_binding got;
    lv_err err;

    memset(&binding, 0, sizeof(binding));
    memset(&got, 0, sizeof(got));
    if (m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 64u) != LV_OK) {
        return 2;
    }
    err = m1cu_make_task(&e, 8u, 2u, &task);
    if (err != LV_OK) {
        return 2;
    }
    err = e.ops->install(e.ops->ctx, &task, UINT64_C(0xDEAD), 7u, &binding,
                         &e.diag);
    if (err == LV_E_OUT_OF_SCOPE) {
        lv_err ge = e.ops->get_binding(e.ops->ctx, &task, &got, &e.diag);
        (void)m1cu_stop(&e);
        if (ge == LV_E_NOT_READY) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
            return 1;
        }
        return 0;
    }
    (void)m1cu_stop(&e);
    return 0;
}

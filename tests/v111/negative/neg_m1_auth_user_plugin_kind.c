/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M1.C negative: LV_AUTH_BINDING_USER_PLUGIN is M4; in M1 bind must reject it
 * with E_OUT_OF_SCOPE and install no binding (no side effect). */
#include "unit/m1_auth_test_util.h"

int main(void) {
    m1au_env e;
    lv_cell_id task;
    lv_auth_binding_record in;
    lv_auth_binding_record out;
    lv_auth_binding_record got;
    lv_err err;

    if (m1au_start(&e, LV_GATE_REQUIRE_AUTH, 64u) != LV_OK) {
        return 2;
    }
    err = m1au_make_task(&e, 8u, 2u, &task);
    if (err != LV_OK) {
        return 2;
    }
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    memset(&got, 0, sizeof(got));
    in.struct_size = (uint32_t)sizeof(in);
    in.kind = (uint32_t)LV_AUTH_BINDING_USER_PLUGIN;
    in.task = task;
    in.policy_version = 1u;
    in.binding_gen = 1u;
    in.task_gen = 1u;
    err = e.ops->bind(e.ops->ctx, &in, &out, &e.diag);
    if (err == LV_E_OUT_OF_SCOPE) {
        lv_err ge = e.ops->get_binding(e.ops->ctx, &task, &got, &e.diag);
        lv_kernel_auth_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        lv_err se = e.ops->stats(e.ops->ctx, &st, &e.diag);
        (void)m1au_stop(&e);
        if (ge == LV_E_NOT_READY && se == LV_OK && st.bindings == 0u &&
            st.binds == 0u) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
            return 1;
        }
        return 0;
    }
    (void)m1au_stop(&e);
    return 0;
}

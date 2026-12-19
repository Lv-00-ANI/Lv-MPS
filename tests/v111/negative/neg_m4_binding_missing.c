/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* M4 binding negative: a missing AuthBinding is ABSENT (not implicit kernel
 * default): get_provider_binding -> E_NOT_READY/binding.absent and task_bind
 * -> E_NOT_READY/auth.binding_missing, no binding/B installed. */
#include "unit/m4_auth_test_util.h"

int main(void) {
    m4au_env e;
    lv_cell_id task;
    lv_binding_key key;
    lv_binding_record got;
    lv_auth_local_binding lb;
    lv_auth_model_stats st;
    lv_err err;

    if (m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH) != LV_OK) {
        return 2;
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 1024u, 8u, &e.root);
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 256u, 4u, &task) : err;
    if (err != LV_OK) {
        (void)m4au_stop(&e);
        return 2;
    }
    m4au_key_domain(&e, e.root.instance, &key);
    err = e.model->get_provider_binding(e.model->ctx, &key, &got, &e.diag);
    {
        lv_err get_err = err;
        int absent_ok = e.diag.detail != NULL &&
                        strcmp(e.diag.detail, LVMPS_BINDING_DETAIL_ABSENT) == 0;
        lv_err err2 = m4au_task_bind(&e, task, task, 1u, 1u, 0u, 0u, 0u,
                                     (uint64_t)LV_MODE_RESTRICTED, &lb);
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        (void)e.model->stats(e.model->ctx, &st, &e.diag);
        if (get_err == LV_E_NOT_READY && absent_ok &&
            err2 == LV_E_NOT_READY &&
            st.provider_bindings_active == 0u && st.task_binds == 0u) {
            (void)m4au_stop(&e);
            printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
            return 1;
        }
    }
    (void)m4au_stop(&e);
    return 0;
}
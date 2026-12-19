/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.B negative: a checker/type plugin authority declaring a mode grant must
 * be rejected with detail mode.plugin_declares and no stored record. */
#include "unit/m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    lv_cell_id root;
    lv_binding_key kd;
    lv_binding_record req, out;
    lv_mode_stats st;
    lv_err err;

    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        return 2;
    }
    if (m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root) != LV_OK) {
        return 2;
    }
    kd = m4mu_key_domain(M4MU_REALM, root.instance);
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_CHECKER_PLUGIN,
                    UINT64_C(0x22), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    if (err != LV_E_OUT_OF_SCOPE ||
        e.diag.reason != LV_REASON_OUT_OF_SCOPE ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_MODE_DETAIL_PLUGIN_DECLARES) != 0) {
        (void)m4mu_stop(&e);
        return 0;
    }
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_TYPE_PLUGIN,
                    UINT64_C(0x23), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    if (err != LV_E_OUT_OF_SCOPE || e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_MODE_DETAIL_PLUGIN_DECLARES) != 0) {
        (void)m4mu_stop(&e);
        return 0;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.ops->stats(e.ops->ctx, &st, &e.diag) != LV_OK ||
        st.grants_issued != 0u || st.active_grants != 0u ||
        st.plugin_declares_denied != 2u) {
        (void)m4mu_stop(&e);
        return 0;
    }
    if (e.ops->grant_get(e.ops->ctx, &kd, &out, &e.diag) != LV_E_NOT_READY) {
        (void)m4mu_stop(&e);
        return 0;
    }
    (void)m4mu_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

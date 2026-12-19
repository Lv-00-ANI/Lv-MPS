/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.B negative: a mode grant whose grantor is the subject Cell (self-grant)
 * must be rejected with E_OUT_OF_SCOPE/OUT_OF_SCOPE detail mode.self_grant,
 * with no grant stored and no Cell created. */
#include "unit/m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    lv_cell_id root;
    lv_binding_key kc;
    lv_binding_record req, out;
    lv_mode_stats st;
    lv_binding_validation val;
    lv_err err;

    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        return 2;
    }
    if (m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root) != LV_OK) {
        return 2;
    }
    kc = m4mu_key_cell(root, 0u);
    m4mu_fill_grant(&req, kc, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0x11), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    if (err != LV_E_OUT_OF_SCOPE ||
        e.diag.reason != LV_REASON_OUT_OF_SCOPE ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_MODE_DETAIL_SELF_GRANT) != 0) {
        (void)m4mu_stop(&e);
        return 0;
    }
    /* zero side effects: no grant record, no cell, no counter of issue */
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.ops->stats(e.ops->ctx, &st, &e.diag) != LV_OK ||
        st.grants_issued != 0u || st.active_grants != 0u ||
        st.self_grants_denied != 1u) {
        (void)m4mu_stop(&e);
        return 0;
    }
    memset(&out, 0, sizeof(out));
    if (e.ops->grant_get(e.ops->ctx, &kc, &out, &e.diag) != LV_E_NOT_READY) {
        (void)m4mu_stop(&e);
        return 0;
    }
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    if (lvmps_binding_validate(&out, NULL, &val, NULL) == LV_OK) {
        (void)m4mu_stop(&e);
        return 0;
    }
    (void)m4mu_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

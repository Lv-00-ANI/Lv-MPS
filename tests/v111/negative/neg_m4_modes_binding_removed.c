/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.B negative (L0-M4-09): when the domain AuthBinding backing a
 * DOMAIN_AUTH_PLUGIN ModeGrant is removed, the old grant is invalidated
 * (REVOKED generation); grant_check/cell_mode fail closed, a new gate
 * admission is rejected with zero target callbacks, and the CellCore mode tag
 * is unchanged (the grant, not the tag, is revoked). */
#include "unit/m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    lv_cell_id root, p, u;
    lv_binding_key kd;
    lv_binding_record out;
    lv_mode_check_result cr;
    lv_handle hu;
    lv_gate_request greq;
    m4mu_target_obs obs;
    lv_diag gd;
    lv_mode_stats st;
    uint64_t bind_hash = 0u;
    uint64_t pid = UINT64_C(0x1122334455667788);
    uint32_t f0;
    lv_err err;

    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        return 2;
    }
    if (m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root) != LV_OK ||
        m4mu_add_restricted(&e, root, &p) != LV_OK) {
        return 2;
    }
    kd = m4mu_key_domain(M4MU_REALM, root.instance);
    if (m4mu_install_plugin_binding(
            &e, root.instance, (uint32_t)LV_AUTH_M4_CAP_MODE_GRANT,
            (uint32_t)LV_BINDING_AUTH_USER_PLUGIN, pid, &bind_hash) != LV_OK) {
        return 2;
    }
    if (m4mu_issue_plugin_grant(&e, root.instance, 0u, 0u, 0u, &out) != LV_OK ||
        m4mu_add_unrestricted(&e, p, &kd, 1u, &u) != LV_OK ||
        m4mu_issue_handle(&e, u, 0x7301u, LV_MODE_UNRESTRICTED, &hu) != LV_OK ||
        m4mu_set_versions(&e, u) != LV_OK) {
        return 2;
    }
    /* remove the backing AuthBinding (provider gone) */
    e.binding_set = 0;
    err = m4mu_grant_check(&e, &kd, NULL, &cr);
    if (err != LV_E_OUT_OF_SCOPE ||
        e.diag.reason != LV_REASON_OUT_OF_SCOPE ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_MODE_DETAIL_GRANT_REVOKED) != 0 ||
        cr.state != LV_BINDING_STATE_REVOKED) {
        (void)m4mu_stop(&e);
        return 0;
    }
    err = m4mu_cell_mode(&e, u, &cr);
    if (err != LV_E_OUT_OF_SCOPE ||
        e.diag.reason != LV_REASON_MODE_VIOLATION ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_MODE_DETAIL_GRANT_REVOKED) != 0) {
        (void)m4mu_stop(&e);
        return 0;
    }
    m4mu_fill_request(&e, u, hu, LV_MODE_UNRESTRICTED, &greq);
    f0 = m4mu_fault_count(&e);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    if (err != LV_E_OUT_OF_SCOPE || obs.calls != 0 || obs.effects != 0 ||
        m4mu_fault_count(&e) != f0 + 1u) {
        (void)m4mu_stop(&e);
        return 0;
    }
    {
        lv_cell_info info;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        if (lvmps_cell_core_get(e.cells, &u, &info) != LV_OK ||
            info.mode != (uint32_t)LV_MODE_UNRESTRICTED ||
            e.ops->stats(e.ops->ctx, &st, &e.diag) != LV_OK ||
            st.grants_issued != 1u || st.grants_revoked != 1u ||
            st.cells_created_unrestricted != 1u) {
            (void)m4mu_stop(&e);
            return 0;
        }
    }
    (void)m4mu_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

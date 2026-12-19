/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.B negative: after the ModeGrant of an unrestricted Cell is revoked, a new
 * gate admission is rejected by the fast mode hook (E_OUT_OF_SCOPE /
 * MODE_VIOLATION), the target callback is never invoked, a fault fact is
 * appended and the CellCore mode tag is unchanged (revocation does not rewrite
 * the mode tag). */
#include "unit/m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    lv_cell_id root, p, u;
    lv_binding_key kd;
    lv_binding_record req, out;
    lv_binding_revoke_spec rs;
    lv_handle hu;
    lv_gate_request greq;
    m4mu_target_obs obs;
    lv_diag gd;
    lv_cell_info info;
    lv_mode_check_result cr;
    uint32_t f0, f1;
    lv_err err;

    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        return 2;
    }
    if (m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root) != LV_OK ||
        m4mu_add_restricted(&e, root, &p) != LV_OK) {
        return 2;
    }
    kd = m4mu_key_domain(M4MU_REALM, root.instance);
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    if (m4mu_issue(&e, &req, &out) != LV_OK) {
        return 2;
    }
    if (m4mu_add_unrestricted(&e, p, &kd, 1u, &u) != LV_OK ||
        m4mu_issue_handle(&e, u, 0x4101u, LV_MODE_UNRESTRICTED, &hu) != LV_OK ||
        m4mu_set_versions(&e, u) != LV_OK) {
        return 2;
    }
    m4mu_fill_revoke(&rs, UINT64_C(0xD0), root,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER);
    if (m4mu_revoke(&e, &kd, 1u, &rs) != LV_OK) {
        return 2;
    }
    /* mode tag unchanged by revocation */
    if (lvmps_cell_core_get(e.cells, &u, &info) != LV_OK ||
        info.mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        (void)m4mu_stop(&e);
        return 0;
    }
    if (m4mu_cell_mode(&e, u, &cr) != LV_E_OUT_OF_SCOPE ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_MODE_DETAIL_GRANT_REVOKED) != 0) {
        (void)m4mu_stop(&e);
        return 0;
    }
    m4mu_fill_request(&e, u, hu, LV_MODE_UNRESTRICTED, &greq);
    f0 = m4mu_fault_count(&e);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    f1 = m4mu_fault_count(&e);
    if (err != LV_E_OUT_OF_SCOPE || obs.calls != 0 || obs.effects != 0 ||
        f1 != f0 + 1u || gd.reason != LV_REASON_MODE_VIOLATION) {
        (void)m4mu_stop(&e);
        return 0;
    }
    (void)m4mu_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.B negative: passing an unrestricted capability into a restricted
 * destination (CAPABILITY_TRANSFER) is rejected as mode.capability_launder,
 * with zero effect and the launder counter incremented. */
#include "unit/m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    lv_cell_id root, p, u, dest;
    lv_binding_key kd;
    lv_binding_record req, out;
    lv_handle hu;
    lv_mode_cross_check cc;
    lv_mode_stats st;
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
    if (m4mu_issue(&e, &req, &out) != LV_OK ||
        m4mu_add_unrestricted(&e, p, &kd, 1u, &u) != LV_OK ||
        m4mu_add_restricted(&e, root, &dest) != LV_OK ||
        m4mu_issue_handle(&e, u, 0x4201u, LV_MODE_UNRESTRICTED, &hu) != LV_OK) {
        return 2;
    }
    memset(&cc, 0, sizeof(cc));
    cc.struct_size = (uint32_t)sizeof(cc);
    cc.actor = u;
    cc.actor_mode = (uint32_t)LV_MODE_UNRESTRICTED;
    cc.requested_mode = (uint32_t)LV_MODE_UNRESTRICTED;
    cc.target = hu;
    cc.target_mode = (uint32_t)LV_MODE_UNRESTRICTED;
    cc.effect_kind = (uint32_t)LV_EFFECT_NONE;
    cc.destination = dest;
    cc.destination_mode = (uint32_t)LV_MODE_RESTRICTED;
    cc.direction = (uint32_t)LV_MODE_CROSS_CAPABILITY_TRANSFER;
    lvmps_diag_clear(&e.diag);
    err = e.ops->cross_check(e.ops->ctx, &cc, &e.diag);
    if (err != LV_E_OUT_OF_SCOPE ||
        e.diag.reason != LV_REASON_MODE_VIOLATION ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_MODE_DETAIL_CAPABILITY_LAUNDER) != 0) {
        (void)m4mu_stop(&e);
        return 0;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.ops->stats(e.ops->ctx, &st, &e.diag) != LV_OK ||
        st.capability_launder_denied != 1u || st.cells_created_unrestricted != 1u) {
        (void)m4mu_stop(&e);
        return 0;
    }
    (void)m4mu_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

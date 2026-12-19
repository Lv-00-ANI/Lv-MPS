/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.B negative: a domain-bound user authorization plugin without the
 * LV_AUTH_M4_CAP_MODE_GRANT capability cannot authorize an unrestricted mode
 * grant; the service fails closed with mode.plugin_unsupported and stores
 * nothing. */
#include "unit/m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    lv_cell_id root;
    lv_binding_key kd;
    lv_binding_record out;
    lv_mode_stats st;
    uint64_t bind_hash = 0u;
    uint64_t pid = UINT64_C(0x1122334455667788);
    lv_err err;

    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        return 2;
    }
    if (m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root) != LV_OK) {
        return 2;
    }
    kd = m4mu_key_domain(M4MU_REALM, root.instance);
    /* user provider binding without CAP_MODE_GRANT (caps = 0) */
    err = m4mu_install_plugin_binding(&e, root.instance, 0u,
                                      (uint32_t)LV_BINDING_AUTH_USER_PLUGIN,
                                      pid, &bind_hash);
    if (err != LV_OK || bind_hash == 0u) {
        return 2;
    }
    err = m4mu_issue_plugin_grant(&e, root.instance, 0u, 0u, 0u, &out);
    if (err != LV_E_OUT_OF_SCOPE ||
        e.diag.reason != LV_REASON_MODE_VIOLATION ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED) != 0) {
        (void)m4mu_stop(&e);
        return 0;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.ops->stats(e.ops->ctx, &st, &e.diag) != LV_OK ||
        st.grants_issued != 0u || st.active_grants != 0u) {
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

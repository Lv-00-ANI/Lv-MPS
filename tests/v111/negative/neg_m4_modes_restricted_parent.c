/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.B negative: an unrestricted child whose grant is issued by its own
 * restricted parent (grantor == parent) must be rejected with
 * mode.restricted_parent; zero Cell is created (children count unchanged). */
#include "unit/m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    lv_cell_id root, p, cid = {0u, 0u, 0u};
    lv_cell_spec sp;
    lv_binding_key kd;
    lv_binding_record req, out;
    lv_mode_stats st;
    lv_cell_id chbuf[16];
    size_t before = 0u, after = 0u;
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
    if (lvmps_cell_core_children(e.cells, &root, chbuf, 16u, &before) !=
        LV_OK) {
        return 2;
    }
    memset(&sp, 0, sizeof(sp));
    sp.parent = root;
    sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    sp.max_inflight = 8u;
    sp.quota_units = 1000u;
    lvmps_diag_clear(&e.diag);
    err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &kd, 1u, &cid, &e.diag);
    if (err != LV_E_OUT_OF_SCOPE ||
        e.diag.reason != LV_REASON_MODE_VIOLATION ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_MODE_DETAIL_RESTRICTED_PARENT) != 0 ||
        cid.instance != 0u) {
        (void)m4mu_stop(&e);
        return 0;
    }
    if (lvmps_cell_core_children(e.cells, &root, chbuf, 16u, &after) != LV_OK ||
        after != before) {
        (void)m4mu_stop(&e);
        return 0;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.ops->stats(e.ops->ctx, &st, &e.diag) != LV_OK ||
        st.cells_created_unrestricted != 0u ||
        st.restricted_parent_denied != 1u || st.active_grants != 1u) {
        (void)m4mu_stop(&e);
        return 0;
    }
    (void)m4mu_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

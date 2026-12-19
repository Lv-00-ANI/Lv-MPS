/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.B negative (M0 preservation): the public CellCore add still rejects
 * LV_MODE_UNRESTRICTED for a restricted parent; only the governed mode-service
 * cell_add path with an explicit ModeGrant may create an unrestricted Cell. */
#include "unit/m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    lv_cell_id root, cid = {0u, 0u, 0u};
    lv_cell_spec sp;
    size_t before = 0u, after = 0u;
    lv_err err;

    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        return 2;
    }
    if (m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root) != LV_OK) {
        return 2;
    }
    if (lvmps_cell_core_children(e.cells, &root, NULL, 0u, &before) != LV_OK) {
        return 2;
    }
    memset(&sp, 0, sizeof(sp));
    sp.parent = root;
    sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    sp.max_inflight = 8u;
    sp.quota_units = 1000u;
    err = lvmps_cell_core_add(e.cells, &sp, &cid);
    if (err != LV_E_OUT_OF_SCOPE || cid.instance != 0u) {
        (void)m4mu_stop(&e);
        return 0;
    }
    if (lvmps_cell_core_children(e.cells, &root, NULL, 0u, &after) != LV_OK ||
        after != before) {
        (void)m4mu_stop(&e);
        return 0;
    }
    /* same for a root (parent zero) public add */
    memset(&sp, 0, sizeof(sp));
    sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    sp.max_inflight = 8u;
    sp.quota_units = 1000u;
    err = lvmps_cell_core_add(e.cells, &sp, &cid);
    if (err != LV_E_OUT_OF_SCOPE) {
        (void)m4mu_stop(&e);
        return 0;
    }
    (void)m4mu_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

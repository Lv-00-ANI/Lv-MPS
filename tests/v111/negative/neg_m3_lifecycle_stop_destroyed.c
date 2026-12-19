/* LVMPS-NEG: reason=E_DESTROYED exit=1 side_effect=0 */
/* DESTROYED is absorbing: stop on a destroyed Cell is rejected with
 * E_DESTROYED/lifecycle.phase and does not revive or change it. */
#include "unit/m3_lifecycle_test_util.h"

int main(void)
{
    m3l_env e;
    lv_cell_id zero;
    lv_cell_id cell;
    lv_stop_report sr;
    lv_lifecycle_info li;
    lv_drain_state ds;
    lv_err err;
    int ok;

    memset(&zero, 0, sizeof(zero));
    if (m3l_start(&e, 1, 0) != LV_OK) {
        return 2;
    }
    if (m3l_make_cell(&e, zero, 1, &cell) != LV_OK ||
        m3l_stop_req(&e, cell, 0u, NULL) != LV_OK ||
        m3l_drain(&e, cell, &ds) != LV_OK ||
        m3l_destroy(&e, cell, &li) != LV_OK ||
        li.state != (uint32_t)LV_CELL_DESTROYED) {
        m3l_stop(&e);
        return 2;
    }
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = m3l_stop_req(&e, cell, 0u, &sr);
    ok = err == LV_E_DESTROYED && e.diag.reason == LV_REASON_NOT_READY &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PHASE);
    if (ok) {
        ok = m3l_get_info(&e, cell, &li) == LV_OK &&
             li.state == (uint32_t)LV_CELL_DESTROYED;
    }
    m3l_stop(&e);
    if (!ok) {
        printf("FAIL stop on DESTROYED cell was not rejected\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_DESTROYED side_effect=0\n");
    return 1;
}

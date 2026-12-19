/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* Without a probe, drain fails closed (lifecycle.probe) and never claims
 * DRAINED; the Cell stays DRAINING. */
#include "unit/m3_lifecycle_test_util.h"

int main(void)
{
    m3l_env e;
    lv_cell_id zero;
    lv_cell_id cell;
    lv_drain_state ds;
    lv_lifecycle_info li;
    lv_err err;
    int ok;

    memset(&zero, 0, sizeof(zero));
    if (m3l_start(&e, 0, 0) != LV_OK) {
        return 2;
    }
    if (m3l_make_cell(&e, zero, 1, &cell) != LV_OK ||
        m3l_stop_req(&e, cell, 0u, NULL) != LV_OK) {
        m3l_stop(&e);
        return 2;
    }
    memset(&ds, 0, sizeof(ds));
    ds.struct_size = (uint32_t)sizeof(ds);
    err = m3l_drain(&e, cell, &ds);
    ok = err == LV_E_NOT_READY && e.diag.reason == LV_REASON_NOT_READY &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PROBE);
    if (ok) {
        ok = m3l_get_info(&e, cell, &li) == LV_OK &&
             li.state == (uint32_t)LV_CELL_DRAINING &&
             li.pending_end_items == 0u;
    }
    m3l_stop(&e);
    if (!ok) {
        printf("FAIL drain without probe did not fail closed\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    return 1;
}

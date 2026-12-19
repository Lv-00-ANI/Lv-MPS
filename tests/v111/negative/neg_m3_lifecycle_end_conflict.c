/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* Conflicting END declarations (duplicate item / wrong action fields) are
 * rejected before any effect: the Cell state and END table are unchanged. */
#include "unit/m3_lifecycle_test_util.h"

int main(void)
{
    m3l_env e;
    lv_cell_id zero;
    lv_cell_id cell;
    lv_end_spec spec;
    lv_end_item_decl items[2];
    lv_end_record er;
    lv_lifecycle_info li;
    lv_op_id op1;
    lv_op_id op2;
    lv_err err;
    int ok;

    memset(&zero, 0, sizeof(zero));
    if (m3l_start(&e, 1, 0) != LV_OK) {
        return 2;
    }
    if (m3l_make_cell(&e, zero, 1, &cell) != LV_OK) {
        m3l_stop(&e);
        return 2;
    }
    (void)m3l_op(&e, &op1);
    (void)m3l_op(&e, &op2);
    memset(items, 0, sizeof(items));
    items[0].struct_size = (uint32_t)sizeof(items[0]);
    items[0].item_id = 5u;
    items[0].action = (uint32_t)LV_END_ACTION_RELEASE;
    items[0].op = op1;
    items[1].struct_size = (uint32_t)sizeof(items[1]);
    items[1].item_id = 5u;
    items[1].action = (uint32_t)LV_END_ACTION_RELEASE;
    items[1].op = op2;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.cell = cell;
    spec.op = op1;
    spec.actor = cell;
    spec.item_count = 2u;
    spec.items = items;
    memset(&er, 0, sizeof(er));
    er.struct_size = (uint32_t)sizeof(er);
    err = e.ops->end_begin(e.ops->ctx, &spec, &er, &e.diag);
    ok = err == LV_E_TYPE_MISMATCH &&
         e.diag.reason == LV_REASON_TYPE_MISMATCH &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END);
    if (ok) {
        ok = m3l_get_info(&e, cell, &li) == LV_OK &&
             li.state == (uint32_t)LV_CELL_RUNNING &&
             li.pending_end_items == 0u;
    }
    if (ok) {
        err = e.ops->get_end(e.ops->ctx, 1u, &er, &e.diag);
        ok = err == LV_E_STALE_HANDLE;
    }
    m3l_stop(&e);
    if (!ok) {
        printf("FAIL conflicting END declaration was not rejected cleanly\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

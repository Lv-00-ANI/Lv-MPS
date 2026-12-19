/* LVMPS-NEG: reason=E_DRAINING exit=1 side_effect=0 */
/* A DRAINED Cell with a non-terminal END item cannot be destroyed: END
 * terminal is required first; the Cell stays DRAINED. */
#include "unit/m3_lifecycle_test_util.h"

int main(void)
{
    m3l_env e;
    lv_cell_id zero;
    lv_cell_id cell;
    lv_end_spec spec;
    lv_end_item_decl item;
    lv_end_record er;
    lv_drain_state ds;
    lv_lifecycle_info li;
    lv_op_id op;
    lv_err err;
    int ok;

    memset(&zero, 0, sizeof(zero));
    if (m3l_start(&e, 1, 0) != LV_OK) {
        return 2;
    }
    if (m3l_make_cell(&e, zero, 1, &cell) != LV_OK ||
        m3l_stop_req(&e, cell, 0u, NULL) != LV_OK ||
        m3l_drain(&e, cell, &ds) != LV_OK ||
        ds.state != (uint32_t)LV_CELL_DRAINED) {
        m3l_stop(&e);
        return 2;
    }
    (void)m3l_op(&e, &op);
    memset(&item, 0, sizeof(item));
    item.struct_size = (uint32_t)sizeof(item);
    item.item_id = 9u;
    item.action = (uint32_t)LV_END_ACTION_RELEASE;
    item.op = op;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.cell = cell;
    spec.op = op;
    spec.actor = cell;
    spec.item_count = 1u;
    spec.items = &item;
    memset(&er, 0, sizeof(er));
    er.struct_size = (uint32_t)sizeof(er);
    if (e.ops->end_begin(e.ops->ctx, &spec, &er, &e.diag) != LV_OK) {
        m3l_stop(&e);
        return 2;
    }
    err = m3l_destroy(&e, cell, &li);
    ok = err == LV_E_DRAINING && e.diag.reason == LV_REASON_NOT_READY &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_END);
    if (ok) {
        lv_end_record chk;
        ok = m3l_get_info(&e, cell, &li) == LV_OK &&
             li.state == (uint32_t)LV_CELL_DRAINED;
        memset(&chk, 0, sizeof(chk));
        chk.struct_size = (uint32_t)sizeof(chk);
        ok = ok &&
             e.ops->get_end(e.ops->ctx, er.end_id, &chk, &e.diag) == LV_OK &&
             chk.state == (uint32_t)LV_END_STATE_DECLARED &&
             chk.pending_items == 1u;
    }
    m3l_stop(&e);
    if (!ok) {
        printf("FAIL destroy with pending END item was not rejected\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0\n");
    return 1;
}

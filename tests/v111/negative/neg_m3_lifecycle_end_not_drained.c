/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* end_finish on a Cell that is not DRAINED is rejected; the END intent and
 * its pending item are unchanged. */
#include "unit/m3_lifecycle_test_util.h"

int main(void)
{
    m3l_env e;
    lv_cell_id zero;
    lv_cell_id cell;
    lv_end_spec spec;
    lv_end_item_decl item;
    lv_end_finish_request freq;
    lv_end_item_result res;
    lv_end_record er;
    lv_op_id op;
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
    (void)m3l_op(&e, &op);
    memset(&item, 0, sizeof(item));
    item.struct_size = (uint32_t)sizeof(item);
    item.item_id = 1u;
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
    err = e.ops->end_begin(e.ops->ctx, &spec, &er, &e.diag);
    if (err != LV_OK) {
        m3l_stop(&e);
        return 2;
    }
    /* end_begin closed admission: the Cell is DRAINING, not DRAINED. */
    (void)m3l_op(&e, &op);
    memset(&res, 0, sizeof(res));
    res.struct_size = (uint32_t)sizeof(res);
    res.item_id = 1u;
    res.action = (uint32_t)LV_END_ACTION_RELEASE;
    res.op = item.op;
    res.state = (uint32_t)LV_END_ITEM_RELEASED;
    res.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    res.evidence.version = 1u;
    memset(&freq, 0, sizeof(freq));
    freq.struct_size = (uint32_t)sizeof(freq);
    freq.end_id = er.end_id;
    freq.op = op;
    freq.actor = cell;
    freq.result_count = 1u;
    freq.results = &res;
    memset(&er, 0, sizeof(er));
    er.struct_size = (uint32_t)sizeof(er);
    err = e.ops->end_finish(e.ops->ctx, &freq, &er, &e.diag);
    ok = err == LV_E_NOT_READY && e.diag.reason == LV_REASON_NOT_READY &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PHASE);
    if (ok) {
        lv_end_record chk;
        memset(&chk, 0, sizeof(chk));
        chk.struct_size = (uint32_t)sizeof(chk);
        ok = e.ops->get_end(e.ops->ctx, freq.end_id, &chk, &e.diag) == LV_OK &&
             chk.state == (uint32_t)LV_END_STATE_DECLARED &&
             chk.pending_items == 1u && chk.terminal_items == 0u;
    }
    m3l_stop(&e);
    if (!ok) {
        printf("FAIL end_finish on non-DRAINED Cell was not rejected cleanly\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    return 1;
}

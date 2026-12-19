/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* Negative: EXECUTED with a flag claiming receipt verification but with no
 * receipt bytes is not CONFIRMED; a query COMPLETED without evidence is not
 * CONFIRMED either (unknown/unresolved is never completion). */
#include "unit/m6a_outbox_test_util.h"

int main(void)
{
    m6ao_env e;
    m6ao_adapter a;
    lv_outbox_record rec;
    lv_outbox_record armed;
    lv_outbox_send_result sres;
    lv_outbox_query_result qres;
    lv_diag d;
    lv_err err;
    if (!m6ao_start(&e, "negunkdone")) {
        return 2;
    }
    m6ao_adapter_init(&a, &e.clk, "test.adapter.negunk", 1u);
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 0;
    a.send_flags = (uint32_t)LV_OUTBOX_SEND_RESULT_FLAG_RECEIPT_VERIFIED;
    a.query_outcome = (uint32_t)LV_OUTBOX_QUERY_COMPLETED;
    a.query_evidence = 0;
    if (m6ao_register(&e, &a, 1, NULL) != LV_OK ||
        m6ao_submit(&e, &a, 802u, &rec) != LV_OK ||
        m6ao_arm(&e, &rec, 41u, &armed) != LV_OK) {
        m6ao_stop(&e);
        return 2;
    }
    err = m6ao_send(&e, &armed, 41u, armed.send_claim_id, &sres);
    if (err != LV_OK || sres.record.state != LV_OUTBOX_SENT ||
        (sres.flags & LV_OUTBOX_SEND_FLAG_CONFIRMED) != 0u ||
        (sres.record.flags & LV_OUTBOX_FLAG_RECEIPT_VERIFIED) != 0u ||
        sres.record.resolution != LV_RESOLUTION_UNKNOWN) {
        m6ao_stop(&e);
        return 2;
    }
    rec = sres.record;
    memset(&qres, 0, sizeof(qres));
    memset(&d, 0, sizeof(d));
    err = m6ao_query(&e, &rec, &qres);
    if (err != LV_E_NOT_READY || e.diag.reason != LV_REASON_UNKNOWN_OUTCOME ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_OUTBOX_DETAIL_QUERY_UNRESOLVED) != 0 ||
        qres.record.state != LV_OUTBOX_PENDING ||
        qres.record.resolution != LV_RESOLUTION_UNKNOWN ||
        (qres.flags & LV_OUTBOX_QUERY_FLAG_CONFIRMED) != 0u ||
        qres.record.pending_reason != LV_OUTBOX_PENDING_QUERY_UNRESOLVED) {
        m6ao_stop(&e);
        return 2;
    }
    m6ao_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    return 1;
}

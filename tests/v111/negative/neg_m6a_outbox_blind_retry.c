/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* Negative: not-queryable + non-idempotent UNKNOWN record must not be
 * replayed; blind retry is refused and stays PENDING(NON_IDEMPOTENT). */
#include "unit/m6a_outbox_test_util.h"

int main(void)
{
    m6ao_env e;
    m6ao_adapter a;
    lv_outbox_submit_request sr;
    lv_outbox_record rec;
    lv_outbox_record armed;
    lv_outbox_send_result sres;
    lv_outbox_retry_request rr;
    lv_outbox_retry_result rres;
    lv_diag d;
    lv_err err;
    if (!m6ao_start(&e, "negblind")) {
        return 2;
    }
    m6ao_adapter_init(&a, &e.clk, "test.adapter.negblind", 1u);
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    if (m6ao_register(&e, &a, 1, NULL) != LV_OK) {
        m6ao_stop(&e);
        return 2;
    }
    memset(&sr, 0, sizeof(sr));
    m6ao_submit_init(&e, &a, &sr, 801u);
    sr.idempotent = 0u;
    sr.queryable = 0u;
    sr.idempotency_scope = NULL;
    sr.dedup_key = NULL;
    memset(&d, 0, sizeof(d));
    if (lvmps_outbox_ops_v1()->submit(e.ob, &sr, &rec, &d) != LV_OK) {
        m6ao_stop(&e);
        return 2;
    }
    if (m6ao_arm(&e, &rec, 31u, &armed) != LV_OK) {
        m6ao_stop(&e);
        return 2;
    }
    if (m6ao_send(&e, &armed, 31u, armed.send_claim_id, &sres) !=
        LV_E_NOT_READY || sres.record.state != LV_OUTBOX_UNKNOWN) {
        m6ao_stop(&e);
        return 2;
    }
    memset(&rr, 0, sizeof(rr));
    memset(&rres, 0, sizeof(rres));
    memset(&d, 0, sizeof(d));
    m6ao_retry_req(&e, &sres.record, 32u, 0xA0700000000008A1u, M6AO_OWNER, &rr);
    err = lvmps_outbox_ops_v1()->retry(e.ob, &rr, &rres, &d);
    if (err != LV_E_OUT_OF_SCOPE || d.reason != LV_REASON_OUT_OF_SCOPE ||
        d.detail == NULL ||
        strcmp(d.detail, LVMPS_OUTBOX_DETAIL_BLIND_RETRY) != 0 ||
        rres.record.state != LV_OUTBOX_PENDING ||
        rres.record.pending_reason != LV_OUTBOX_PENDING_NON_IDEMPOTENT ||
        a.send_calls != 1 || (rres.flags & LV_OUTBOX_RETRY_FLAG_REFUSED) == 0u ||
        (rres.flags & LV_OUTBOX_RETRY_FLAG_REPLAYED) != 0u) {
        m6ao_stop(&e);
        return 2;
    }
    m6ao_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* Negative: a BLOCKED_ATTEMPT submit is rejected with zero record, zero
 * adapter calls and only a blocked-phase fault fact (blocked never enters). */
#include "unit/m6a_outbox_test_util.h"

int main(void)
{
    m6ao_env e;
    m6ao_adapter a;
    lv_outbox_submit_request sr;
    lv_outbox_record out;
    lv_outbox_stats st;
    lv_diag d;
    lv_err err;
    uint64_t facts;
    if (!m6ao_start(&e, "negblocked")) {
        return 2;
    }
    m6ao_adapter_init(&a, &e.clk, "test.adapter.negblocked", 1u);
    if (m6ao_register(&e, &a, 1, NULL) != LV_OK) {
        m6ao_stop(&e);
        return 2;
    }
    facts = m6ao_fact_count(&e);
    memset(&sr, 0, sizeof(sr));
    m6ao_submit_init(&e, &a, &sr, 800u);
    sr.flags = (uint32_t)LV_OUTBOX_SUBMIT_FLAG_BLOCKED_ATTEMPT;
    memset(&out, 0, sizeof(out));
    memset(&d, 0, sizeof(d));
    err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &out, &d);
    memset(&st, 0, sizeof(st));
    if (err != LV_E_OUT_OF_SCOPE || d.reason != LV_REASON_OUT_OF_SCOPE ||
        d.detail == NULL ||
        strcmp(d.detail, LVMPS_OUTBOX_DETAIL_BLOCKED_NOT_ALLOWED) != 0 ||
        out.record_id != 0u || a.send_calls != 0 ||
        m6ao_fact_count(&e) != facts + 1u ||
        lvmps_outbox_ops_v1()->stats(e.ob, &st, &d) != LV_OK ||
        st.records != 0u) {
        m6ao_stop(&e);
        return 2;
    }
    m6ao_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

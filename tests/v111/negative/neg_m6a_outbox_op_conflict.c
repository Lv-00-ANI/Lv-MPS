/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* Negative: same op id with different canonical content is rejected as an op
 * conflict and never overwrites or replays the existing record. */
#include "unit/m6a_outbox_test_util.h"

int main(void)
{
    m6ao_env e;
    m6ao_adapter a;
    lv_outbox_record rec;
    lv_outbox_submit_request sr;
    lv_outbox_record out;
    lv_outbox_record got;
    lv_outbox_stats st;
    lv_diag d;
    lv_err err;
    if (!m6ao_start(&e, "negopconflict")) {
        return 2;
    }
    m6ao_adapter_init(&a, &e.clk, "test.adapter.negop", 1u);
    if (m6ao_register(&e, &a, 1, NULL) != LV_OK ||
        m6ao_submit(&e, &a, 805u, &rec) != LV_OK) {
        m6ao_stop(&e);
        return 2;
    }
    memset(&sr, 0, sizeof(sr));
    memset(&out, 0, sizeof(out));
    memset(&d, 0, sizeof(d));
    m6ao_submit_init(&e, &a, &sr, 805u);
    sr.payload.ptr = (const uint8_t *)"different-payload";
    sr.payload.len = 17u;
    err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &out, &d);
    memset(&st, 0, sizeof(st));
    if (err != LV_E_TYPE_MISMATCH || d.reason != LV_REASON_OUT_OF_SCOPE ||
        d.detail == NULL ||
        strcmp(d.detail, LVMPS_OUTBOX_DETAIL_OP_CONFLICT) != 0 ||
        out.record_id != 0u ||
        m6ao_get(&e, rec.record_id, rec.op, &got) != LV_OK ||
        got.record_id != rec.record_id || got.record_generation != 1u ||
        got.payload_len != 12u ||
        memcmp(got.payload.ptr, "payload:test", 12u) != 0 ||
        lvmps_outbox_ops_v1()->stats(e.ob, &st, &d) != LV_OK ||
        st.records != 1u || st.submitted != 1u) {
        m6ao_stop(&e);
        return 2;
    }
    m6ao_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

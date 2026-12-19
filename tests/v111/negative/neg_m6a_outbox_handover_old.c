/* LVMPS-NEG: reason=E_OWNER_MISMATCH exit=1 side_effect=0 */
/* Negative: after a confirmed responsibility handover the old party's retry
 * is refused (not responsible) and no new send happens. */
#include "unit/m6a_outbox_test_util.h"

int main(void)
{
    m6ao_env e;
    m6ao_adapter a;
    lv_outbox_record rec;
    lv_outbox_record armed;
    lv_outbox_send_result sres;
    lv_outbox_handover_request hr;
    lv_outbox_handover_result hres;
    lv_outbox_record fresh;
    lv_outbox_retry_request rr;
    lv_outbox_retry_result rres;
    lv_diag d;
    lv_err err;
    if (!m6ao_start(&e, "neghandover")) {
        return 2;
    }
    m6ao_adapter_init(&a, &e.clk, "test.adapter.negh", 1u);
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    if (m6ao_register(&e, &a, 1, NULL) != LV_OK ||
        m6ao_submit(&e, &a, 804u, &rec) != LV_OK ||
        m6ao_arm(&e, &rec, 61u, &armed) != LV_OK ||
        m6ao_send(&e, &armed, 61u, armed.send_claim_id, &sres) !=
            LV_E_NOT_READY || sres.record.state != LV_OUTBOX_UNKNOWN) {
        m6ao_stop(&e);
        return 2;
    }
    memset(&hr, 0, sizeof(hr));
    memset(&hres, 0, sizeof(hres));
    memset(&d, 0, sizeof(d));
    hr.struct_size = (uint32_t)sizeof(hr);
    hr.scope = e.domain;
    hr.execution_generation = 62u;
    hr.old_responsible = M6AO_OWNER;
    hr.new_responsible = M6AO_OWNER_NEW;
    hr.old_control_generation = 1u;
    hr.new_control_generation = 2u;
    hr.required_durability = e.dur;
    hr.acceptance_ref = "accept:neg-handover";
    hr.now = (lv_mono_time){e.clk.ns, e.clk.boot};
    err = lvmps_outbox_ops_v1()->handover(e.ob, &hr, &hres, &d);
    if (err != LV_OK || hres.transferred != 1u) {
        m6ao_stop(&e);
        return 2;
    }
    if (m6ao_get(&e, rec.record_id, rec.op, &fresh) != LV_OK) {
        m6ao_stop(&e);
        return 2;
    }
    memset(&rr, 0, sizeof(rr));
    memset(&rres, 0, sizeof(rres));
    memset(&d, 0, sizeof(d));
    m6ao_retry_req(&e, &fresh, 61u, 0xA0700000000008B1u, M6AO_OWNER, &rr);
    err = lvmps_outbox_ops_v1()->retry(e.ob, &rr, &rres, &d);
    if (err != LV_E_OWNER_MISMATCH || d.reason != LV_REASON_OWNER_MISMATCH ||
        d.detail == NULL ||
        strcmp(d.detail, LVMPS_OUTBOX_DETAIL_NOT_RESPONSIBLE) != 0 ||
        a.send_calls != 1 ||
        (rres.flags & LV_OUTBOX_RETRY_FLAG_REPLAYED) != 0u) {
        m6ao_stop(&e);
        return 2;
    }
    m6ao_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OWNER_MISMATCH side_effect=0\n");
    return 1;
}

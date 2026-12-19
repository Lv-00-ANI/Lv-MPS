/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* Negative: conflicting backfill (ROLLED_BACK vs CONFIRMED) is isolated and
 * reported; the prior state/resolution are not overwritten. */
#include "unit/m6a_outbox_test_util.h"

int main(void)
{
    m6ao_env e;
    m6ao_adapter a;
    lv_outbox_record rec;
    lv_outbox_record armed;
    lv_outbox_send_result sres;
    lv_outbox_backfill bf;
    lv_outbox_backfill_result br;
    lv_diag d;
    lv_err err;
    static uint8_t evd[8] = "conflict";
    if (!m6ao_start(&e, "negbfconflict")) {
        return 2;
    }
    m6ao_adapter_init(&a, &e.clk, "test.adapter.negbf", 1u);
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 1;
    if (m6ao_register(&e, &a, 1, NULL) != LV_OK ||
        m6ao_submit(&e, &a, 803u, &rec) != LV_OK ||
        m6ao_arm(&e, &rec, 51u, &armed) != LV_OK ||
        m6ao_send(&e, &armed, 51u, armed.send_claim_id, &sres) != LV_OK ||
        sres.record.state != LV_OUTBOX_CONFIRMED) {
        m6ao_stop(&e);
        return 2;
    }
    memset(&bf, 0, sizeof(bf));
    memset(&br, 0, sizeof(br));
    memset(&d, 0, sizeof(d));
    bf.struct_size = (uint32_t)sizeof(bf);
    bf.record_id = sres.record.record_id;
    bf.op = sres.record.op;
    bf.target_ref = M6AO_TARGET;
    bf.expected_version = 3u;
    bf.resolution = (uint32_t)LV_RESOLUTION_ROLLED_BACK;
    bf.source = "external.conflict";
    bf.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    bf.evidence.version = 1u;
    bf.evidence.data = evd;
    bf.evidence.len = sizeof(evd) - 1u;
    bf.evidence.digest = lvmps_fnv1a64(evd, sizeof(evd) - 1u);
    err = lvmps_outbox_ops_v1()->backfill(e.ob, &bf, 1u, &br, &d);
    if (err != LV_E_TYPE_MISMATCH || d.reason != LV_REASON_VERSION_MISMATCH ||
        d.detail == NULL ||
        strcmp(d.detail, LVMPS_OUTBOX_DETAIL_BACKFILL_CONFLICT) != 0 ||
        br.conflicted != 1u || br.accepted != 0u ||
        (br.flags & LV_OUTBOX_BACKFILL_FLAG_CONFLICT_ISOLATED) == 0u ||
        m6ao_get(&e, sres.record.record_id, sres.record.op, &rec) != LV_OK ||
        rec.state != LV_OUTBOX_CONFIRMED ||
        rec.resolution != LV_RESOLUTION_COMMITTED ||
        rec.conflict_isolated != 1u ||
        (rec.flags & LV_OUTBOX_FLAG_CONFLICT_ISOLATED) == 0u) {
        m6ao_stop(&e);
        return 2;
    }
    m6ao_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

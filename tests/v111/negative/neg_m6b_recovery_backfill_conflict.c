/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* Negative: a conflicting backfill (different resolution/evidence for an
 * already resolved item) is isolated; the prior resolution and evidence stay. */
#include "unit/m6b_recovery_test_util.h"

int main(void)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_pending_item in;
    lv_pending_item out[2];
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    uint32_t count = 0u;
    lv_err err;

    memset(&in, 0, sizeof(in));
    if (!m6brec_start(&e, "negbfcon", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash) ||
        !m6brec_put_default_bindings(&e) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_pending_item(&in, 41u, "scope.neg", "res.neg", "disposition:neg", 5u,
                        &e.domain);
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    req.pending = &in;
    req.pending_count = 1u;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = lvmps_recovery_ops_v1()->run(e.rec, &req, &rep, &e.diag);
    if (err != LV_E_NOT_READY || rep.pending != 1u || rep.skipped != 1u) {
        m6brec_stop(&e);
        return 2;
    }

    {
        lv_recovery_backfill bf;
        lv_recovery_backfill_result bres;
        static const uint8_t ev1[2] = {1, 2};
        static const uint8_t ev2[2] = {3, 4};
        memset(&bf, 0, sizeof(bf));
        memset(&bres, 0, sizeof(bres));
        bf.struct_size = (uint32_t)sizeof(bf);
        bf.op.issuance_domain = M6BREC_REALM;
        bf.op.boot_generation = 1u;
        bf.op.sequence = 41u;
        bf.task = e.domain;
        bf.execution_generation = 1u;
        bf.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
        bf.target_ref = "res.neg";
        bf.expected_version = 5u;
        bf.source = "external.receipt";
        bf.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
        bf.evidence.digest = UINT64_C(0x11);
        bf.evidence.data = ev1;
        bf.evidence.len = sizeof(ev1);
        bres.struct_size = (uint32_t)sizeof(bres);
        if (lvmps_recovery_ops_v1()->backfill(e.rec, &bf, 1u, &bres, &e.diag) !=
            LV_OK) {
            m6brec_stop(&e);
            return 2;
        }
        bf.resolution = (uint32_t)LV_RESOLUTION_ROLLED_BACK;
        bf.evidence.digest = UINT64_C(0x22);
        bf.evidence.data = ev2;
        err = lvmps_recovery_ops_v1()->backfill(e.rec, &bf, 1u, &bres, &e.diag);
        if (err != LV_E_TYPE_MISMATCH ||
            e.diag.reason != LV_REASON_VERSION_MISMATCH ||
            e.diag.detail == NULL ||
            strcmp(e.diag.detail, LVMPS_RECOVERY_DETAIL_BACKFILL_CONFLICT) != 0 ||
            bres.conflicted != 1u || bres.accepted != 0u ||
            (bres.flags & LV_RECOVERY_BACKFILL_FLAG_CONFLICT_ISOLATED) == 0u ||
            bres.first_conflict_op.sequence != 41u ||
            lvmps_recovery_ops_v1()->list_pending(e.rec, out, 2u, &count,
                                                  &e.diag) != LV_OK ||
            count != 1u ||
            out[0].resolution != (uint32_t)LV_RESOLUTION_COMMITTED ||
            out[0].evidence.digest != UINT64_C(0x11)) {
            m6brec_stop(&e);
            return 2;
        }
    }
    m6brec_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

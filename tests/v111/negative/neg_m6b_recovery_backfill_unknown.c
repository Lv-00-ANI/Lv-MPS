/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* Negative: backfill naming an unknown op/target/generation rejects the whole
 * batch before any change; the pending item keeps its prior state. */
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
    if (!m6brec_start(&e, "negbfunk", (uint32_t)LV_AT2_MULTI_FILE) ||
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
        memset(&bf, 0, sizeof(bf));
        memset(&bres, 0, sizeof(bres));
        bf.struct_size = (uint32_t)sizeof(bf);
        bf.op.issuance_domain = M6BREC_REALM;
        bf.op.boot_generation = 1u;
        bf.op.sequence = 42u;
        bf.task = e.domain;
        bf.execution_generation = 1u;
        bf.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
        bf.target_ref = "res.neg";
        bf.expected_version = 5u;
        bf.source = "external.receipt";
        bres.struct_size = (uint32_t)sizeof(bres);
        err = lvmps_recovery_ops_v1()->backfill(e.rec, &bf, 1u, &bres, &e.diag);
        if (err != LV_E_OUT_OF_SCOPE ||
            e.diag.reason != LV_REASON_MISSING_COVERAGE ||
            e.diag.detail == NULL ||
            strcmp(e.diag.detail, LVMPS_RECOVERY_DETAIL_BACKFILL_UNKNOWN) != 0 ||
            bres.accepted != 0u || bres.conflicted != 0u ||
            lvmps_recovery_ops_v1()->list_pending(e.rec, out, 2u, &count,
                                                  &e.diag) != LV_OK ||
            count != 1u ||
            out[0].resolution != (uint32_t)LV_RESOLUTION_UNKNOWN) {
            m6brec_stop(&e);
            return 2;
        }
    }
    m6brec_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* Negative: re-exported snapshot bytes differ from the authoritative anchor
 * bytes; recovery isolates and reports the first differing offset instead of
 * silently choosing one version. */
#include "unit/m6b_recovery_test_util.h"

int main(void)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    uint8_t model[1024];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record trec;
    lv_err err;

    memset(&trec, 0, sizeof(trec));
    if (!m6brec_start(&e, "negsnap", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash)) {
        m6brec_stop(&e);
        return 2;
    }
    if (m2ty_model("extra", model, sizeof(model), &mlen, &mhash) != LV_OK ||
        m2ty_add_versioned_pair(&e.tgt, UINT64_C(0x9001), UINT64_C(0x9001),
                                "extra", 1u, UINT64_C(0x9001), NULL, model, mlen,
                                mhash, m1ty_check_legal, NULL, &trec) != LV_OK ||
        !m6brec_put_default_bindings(&e) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = lvmps_recovery_ops_v1()->run(e.rec, &req, &rep, &e.diag);
    if (err != LV_E_TYPE_MISMATCH || e.diag.reason != LV_REASON_TYPE_MISMATCH ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH) != 0 ||
        rep.state != (uint32_t)LV_RECOVERY_ISOLATED ||
        rep.first_diff_kind != (uint32_t)LV_RECOVERY_DIFF_SNAPSHOT ||
        rep.first_diff_offset == 0u) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

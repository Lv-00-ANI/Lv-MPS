/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M5.B negative: same governed op with different content is a conflict
 * (revocation.duplicate); the unique execution right keeps one record. */
#include "unit/m5_revocation_test_util.h"

int main(void)
{
    m5r_env e;
    lv_revocation_config cfg;
    lv_revocation_request q;
    lv_revocation_request q2;
    lv_revocation_report rep;
    lv_revocation_report rep2;
    lv_revocation_stats st;
    lv_diag d;
    lv_err err;
    lv_effect_begin_result ba;
    uint64_t ids[1];
    uint64_t id1 = 0u;
    int ok = 1;

    memset(&d, 0, sizeof(d));
    if (m5r_env_open(&e) != LV_OK || m5r_configure(&e, &cfg, &d) != LV_OK) {
        return 2;
    }
    if (m5r_contribute(&e, &e.t_in, &ba, NULL) == 0) {
        return 2;
    }
    ids[0] = ba.contribution_id;
    m5r_make_request(&e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e.seq++));
    memset(&rep, 0, sizeof(rep));
    err = lvmps_revocation_ops_v1()->begin(lvmps_revocation_ops_v1()->ctx, &q,
                                           &rep, &d);
    if (err != LV_OK) {
        printf("first begin failed: %u %s\n", (unsigned)err, m5r_detail(&d));
        return 2;
    }
    id1 = rep.revocation_id;
    /* Identical replay returns the same existing revocation (idempotent). */
    memset(&rep2, 0, sizeof(rep2));
    err = lvmps_revocation_ops_v1()->begin(lvmps_revocation_ops_v1()->ctx, &q,
                                           &rep2, &d);
    if (err != LV_OK || rep2.revocation_id != id1 ||
        rep2.phase != LV_REVOCATION_PHASE_REQUESTED) {
        printf("identical replay mismatch\n");
        return 2;
    }
    /* Same op, different content. */
    q2 = q;
    q2.actor = e.c_foreign;
    memset(&rep2, 0, sizeof(rep2));
    err = lvmps_revocation_ops_v1()->begin(lvmps_revocation_ops_v1()->ctx, &q2,
                                           &rep2, &d);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    {
        lv_diag d2;
        memset(&d2, 0, sizeof(d2));
        (void)lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx,
                                               &st, &d2);
    }
    if (err != LV_E_TYPE_MISMATCH || d.reason != LV_REASON_TYPE_MISMATCH ||
        d.detail == NULL ||
        strcmp(d.detail, LVMPS_REVOCATION_DETAIL_DUPLICATE) != 0 ||
        st.revocations != 1u || st.dispose_calls != 0u ||
        e.pc.real_inverse_calls != 0 || e.freeze_calls != 0) {
        ok = 0;
    }
    if (!ok) {
        printf("M5-REV-NEG-FAIL err=%u reason=%u detail=%s revocations=%u\n",
               (unsigned)err, (unsigned)d.reason, m5r_detail(&d), st.revocations);
        m5r_env_close(&e);
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    m5r_env_close(&e);
    return 1;
}

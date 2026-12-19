/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* M5.B negative: a corrupted exported revocation snapshot fails closed with
 * E_NOT_READY / NOT_READY / revocation.recovery_missing and changes nothing. */
#include "unit/m5_revocation_test_util.h"

int main(void)
{
    m5r_env e;
    lv_revocation_config cfg;
    lv_revocation_request q;
    lv_revocation_report rep;
    lv_revocation_stats st;
    lv_diag d;
    lv_err err;
    lv_bytes_out bo;
    lv_bytes_in bi;
    uint8_t *snap;
    size_t n;
    int ok = 1;

    memset(&d, 0, sizeof(d));
    if (m5r_env_open(&e) != LV_OK || m5r_configure(&e, &cfg, &d) != LV_OK) {
        return 2;
    }
    m5r_make_request(&e, &q, (uint32_t)LV_REVOCATION_SCOPE_TASK, e.c_owner, NULL,
                     0u, NULL, m5r_op(e.seq++));
    memset(&rep, 0, sizeof(rep));
    err = lvmps_revocation_ops_v1()->begin(lvmps_revocation_ops_v1()->ctx, &q,
                                           &rep, &d);
    if (err != LV_OK) {
        return 2;
    }
    memset(&bo, 0, sizeof(bo));
    (void)lvmps_revocation_ops_v1()->export_state(lvmps_revocation_ops_v1()->ctx,
                                                  rep.revocation_id, &bo, &d);
    n = bo.len;
    snap = (uint8_t *)malloc(n);
    bo.buf = snap;
    bo.cap = n;
    if (lvmps_revocation_ops_v1()->export_state(lvmps_revocation_ops_v1()->ctx,
                                                rep.revocation_id, &bo, &d) != LV_OK) {
        return 2;
    }
    snap[n - 1u] ^= 0xA5u;
    memset(&bi, 0, sizeof(bi));
    bi.ptr = snap;
    bi.len = n;
    memset(&rep, 0, sizeof(rep));
    err = lvmps_revocation_ops_v1()->resume(lvmps_revocation_ops_v1()->ctx, &bi,
                                            &rep, &d);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    {
        lv_diag d2;
        memset(&d2, 0, sizeof(d2));
        (void)lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx,
                                               &st, &d2);
    }
    if (err != LV_E_NOT_READY || d.reason != LV_REASON_NOT_READY ||
        d.detail == NULL ||
        strcmp(d.detail, LVMPS_REVOCATION_DETAIL_RECOVERY_MISSING) != 0 ||
        st.revocations != 1u || st.recovery_missing != 1u ||
        st.dispose_calls != 0u || e.pc.real_inverse_calls != 0) {
        ok = 0;
    }
    free(snap);
    if (!ok) {
        printf("M5-REV-NEG-FAIL err=%u reason=%u detail=%s rev=%u missing=%llu\n",
               (unsigned)err, (unsigned)d.reason, m5r_detail(&d), st.revocations,
               (unsigned long long)st.recovery_missing);
        m5r_env_close(&e);
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    m5r_env_close(&e);
    return 1;
}

/* LVMPS-NEG: reason=E_POOL_FULL exit=1 side_effect=0 */
/* M5.B negative: revocation capacity exhausted -> E_POOL_FULL / CAPACITY /
 * revocation.capacity; no second record and no work. */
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
    int ok = 1;

    memset(&d, 0, sizeof(d));
    if (m5r_env_open(&e) != LV_OK) {
        return 2;
    }
    m5r_fill_config(&e, &cfg);
    cfg.max_revocations = 1u;
    if (lvmps_revocation_ops_v1()->configure(lvmps_revocation_ops_v1()->ctx,
                                             &cfg, &d) != LV_OK) {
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
    m5r_make_request(&e, &q, (uint32_t)LV_REVOCATION_SCOPE_TASK, e.c_owner, NULL,
                     0u, NULL, m5r_op(e.seq++));
    memset(&rep, 0, sizeof(rep));
    err = lvmps_revocation_ops_v1()->begin(lvmps_revocation_ops_v1()->ctx, &q,
                                           &rep, &d);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    {
        lv_diag d2;
        memset(&d2, 0, sizeof(d2));
        (void)lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx,
                                               &st, &d2);
    }
    if (err != LV_E_POOL_FULL || d.reason != LV_REASON_CAPACITY ||
        d.detail == NULL ||
        strcmp(d.detail, LVMPS_REVOCATION_DETAIL_CAPACITY) != 0 ||
        st.revocations != 1u || st.capacity_rejects < 1u ||
        st.dispose_calls != 0u || e.freeze_calls != 0) {
        ok = 0;
    }
    if (!ok) {
        printf("M5-REV-NEG-FAIL err=%u reason=%u detail=%s revocations=%u cap=%llu\n",
               (unsigned)err, (unsigned)d.reason, m5r_detail(&d), st.revocations,
               (unsigned long long)st.capacity_rejects);
        m5r_env_close(&e);
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_POOL_FULL side_effect=0\n");
    m5r_env_close(&e);
    return 1;
}

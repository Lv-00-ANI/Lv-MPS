/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* MPS-21 negative: a root orchestrating two direct steps carrying the same
 * non-zero rule_id (one behavior rule defined at two points) is rejected at
 * analysis with unit.rule; rows are not written. */
#include "unit/m3_unit_test_util.h"

int main(void)
{
    m3u_env e;
    m3u_unit t1;
    m3u_unit t2;
    m3u_unit f;
    lv_unit_record r1;
    lv_unit_record r2;
    lv_unit_record rf;
    lv_unit_key key;
    lv_unit_analysis_row rows[2];
    lv_unit_analysis_report report;
    lv_unit_stats s0;
    lv_unit_stats s1;
    size_t rn = 7u;
    lv_err err;
    lv_diag ad;
    int ok;
    if (m3u_start(&e) != LV_OK) {
        return 0;
    }
    m3u_atomic(&t1, 7u, "T1", 1u, 1u, 0xABCu, "t1.op");
    m3u_atomic(&t2, 7u, "T2", 1u, 1u, 0xABCu, "t2.op");
    if (m3u_reg(&e, &t1, &r1) != LV_OK || m3u_reg(&e, &t2, &r2) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    m3u_flow(&f, 7u, "F.dup", 1u, 1u, "fd.root");
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "T1", 1u, 1u, 1u, 0u);
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "T2", 1u, 1u, 2u, 0u);
    m3u_done(&f);
    if (m3u_reg(&e, &f, &rf) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.unit_id = "F.dup";
    key.unit_version = 1u;
    memset(rows, 0, sizeof(rows));
    rows[0].layer = 0xDEADu;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    (void)m3u_stats(&e, &s0);
    err = m3u_analyze(&e, 7u, &key, 1u, rows, 2u, &rn, &report);
    ad = e.diag;
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_TYPE_MISMATCH &&
         ad.reason == LV_REASON_TYPE_MISMATCH && ad.detail != NULL &&
         strcmp(ad.detail, LVMPS_DETAIL_UNIT_RULE) == 0 && rn == 0u &&
         rows[0].layer == 0xDEADu &&
         report.result == (uint32_t)LV_E_TYPE_MISMATCH &&
         report.reason == (uint32_t)LV_REASON_TYPE_MISMATCH &&
         report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
         report.failed_unit_id != NULL &&
         strcmp(report.failed_unit_id, "F.dup") == 0 &&
         report.failed_face_id == 1u && report.failed_edge_index == 1u &&
         s1.units == 3u && s1.rule_rejects == 1u;
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_TYPE_MISMATCH");
}

/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* MPS-21 negative: a 3-unit cross-unit reference cycle is rejected before any
 * layer is assigned (unit.cycle); rows stay untouched and the registry is
 * unchanged. */
#include "unit/m3_unit_test_util.h"

int main(void)
{
    m3u_env e;
    m3u_unit u;
    lv_unit_record ra;
    lv_unit_record rb;
    lv_unit_record rc;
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
    m3u_atomic(&u, 7u, "A", 1u, 1u, 0xA1u, "a.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "B", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    if (m3u_reg(&e, &u, &ra) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    m3u_atomic(&u, 7u, "B", 1u, 1u, 0xA2u, "b.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "C", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    if (m3u_reg(&e, &u, &rb) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    m3u_atomic(&u, 7u, "C", 1u, 1u, 0xA3u, "c.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "A", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    if (m3u_reg(&e, &u, &rc) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.unit_id = "A";
    key.unit_version = 1u;
    memset(rows, 0, sizeof(rows));
    rows[0].layer = 0xDEADu;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    (void)m3u_stats(&e, &s0);
    err = m3u_analyze(&e, 7u, &key, 1u, rows, 2u, &rn, &report);
    ad = e.diag;
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_OUT_OF_SCOPE && ad.reason == LV_REASON_OUT_OF_SCOPE &&
         ad.detail != NULL &&
         strcmp(ad.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0 && rn == 0u &&
         rows[0].layer == 0xDEADu &&
         report.result == (uint32_t)LV_E_OUT_OF_SCOPE &&
         report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
         report.cycle_count > 0u && report.failed_unit_id != NULL &&
         s0.units == 3u && s1.units == 3u &&
         s1.registrations == s0.registrations;
    (void)ra;
    (void)rb;
    (void)rc;
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_OUT_OF_SCOPE");
}

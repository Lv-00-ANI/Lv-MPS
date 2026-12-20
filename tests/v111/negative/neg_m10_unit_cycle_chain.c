/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M10 WP-13 (MPS-20/21) negative: a 64-node cross-unit reference cycle is
 * still rejected fail-closed with E_OUT_OF_SCOPE/OUT_OF_SCOPE and legacy
 * detail unit.cycle even when the bounded 64-id cycle_chain prefix is
 * truncated (cycle_chain_truncated=1); no layer/rows/registry side effect. */
#include "unit/m3_unit_test_util.h"

int main(void)
{
    m3u_env e;
    m3u_unit u;
    lv_unit_record recs[64];
    lv_unit_analysis_row rows[64];
    lv_unit_analysis_report report;
    lv_unit_stats s0;
    lv_unit_stats s1;
    size_t rn = 7u;
    lv_err err = LV_OK;
    lv_diag ad;
    char ids[64][8];
    uint32_t i;
    int ok;

    if (m3u_start(&e) != LV_OK) {
        return 0;
    }
    /* Pre-fill all unit ids so edge target pointers are stable (all ids are
     * formatted before any declaration is registered). */
    for (i = 0u; i < 64u; ++i) {
        (void)snprintf(ids[i], sizeof(ids[i]), "m%02u", (unsigned)i);
    }
    for (i = 0u; i < 64u && err == LV_OK; ++i) {
        m3u_atomic(&u, 0x504u, ids[i], 1u, 1u, 0x400u + i, "op");
        (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES,
                       ids[(i + 1u) % 64u], 1u, 1u, 0u, 0u);
        m3u_done(&u);
        err = m3u_reg(&e, &u, &recs[i]);
    }
    if (err != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    memset(rows, 0, sizeof(rows));
    rows[0].layer = 0xDEADu;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    (void)m3u_stats(&e, &s0);
    err = m3u_analyze(&e, 0x504u, NULL, 0u, rows, 64u, &rn, &report);
    ad = e.diag;
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_OUT_OF_SCOPE && rn == 0u && rows[0].layer == 0xDEADu &&
         ad.reason == LV_REASON_OUT_OF_SCOPE && ad.detail != NULL &&
         strcmp(ad.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0 &&
         report.result == (uint32_t)LV_E_OUT_OF_SCOPE &&
         report.reason == (uint32_t)LV_REASON_OUT_OF_SCOPE &&
         report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
         report.failed_unit_id != NULL &&
         strcmp(report.failed_unit_id, "m63") == 0 &&
         report.failed_unit_version == 1u &&
         report.failed_content_hash == recs[63].content_hash &&
         report.failed_face_id == 1u && report.failed_edge_index == 0u &&
         report.cycle_count == 1u && report.unit_count == 64u &&
         report.edge_count == 64u && report.max_layer == 0u &&
         report.max_reachable == 0u && report.diag.detail != NULL &&
         strcmp(report.diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0 &&
         report.cycle_chain_len == LVMPS_UNIT_CYCLE_CHAIN_MAX &&
         report.cycle_chain_truncated == 1u &&
         report.cycle_chain[0] != NULL &&
         strcmp(report.cycle_chain[0], "m00") == 0 &&
         report.cycle_chain[63] != NULL &&
         strcmp(report.cycle_chain[63], "m63") == 0 && s0.units == 64u &&
         s1.units == 64u && s1.registrations == s0.registrations;
    m3u_stop(&e);
    if (ok) {
        printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
        return 1;
    }
    return 0;
}

/* LVMPS-NEG: reason=E_DEPTH_EXCEEDED exit=1 side_effect=0 */
/* MPS-21 negative: a reference chain whose layer reaches 65 (> 64) is
 * rejected with E_DEPTH_EXCEEDED / DEPTH_EXCEEDED / unit.depth; rows are not
 * written and the registry is unchanged. */
#include "unit/m3_unit_test_util.h"

#include <stdio.h>

static void chain_unit(m3u_unit *u, const char *id, const char *target)
{
    m3u_unit_init(u, 7u, id, 1u);
    (void)m3u_face(u, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC, (uint32_t)LV_UNIT_FACE_DOMAIN, 0x1001u, "op", "op");
    (void)m3u_entry(u, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    if (target != NULL) {
        (void)m3u_edge(u, (uint32_t)LV_UNIT_EDGE_REFERENCES, target, 1u, 1u, 0u, 0u);
    }
    m3u_done(u);
}

int main(void)
{
    m3u_env e;
    m3u_unit u;
    lv_unit_record rec;
    lv_unit_record top;
    lv_unit_key key;
    lv_unit_analysis_row rows[2];
    lv_unit_analysis_report report;
    lv_unit_stats s0;
    lv_unit_stats s1;
    char ids[66][8];
    size_t rn = 7u;
    uint32_t i;
    lv_err err = LV_OK;
    lv_diag ad;
    int ok;
    if (m3u_start(&e) != LV_OK) {
        return 0;
    }
    for (i = 0u; i < 66u; ++i) {
        (void)snprintf(ids[i], sizeof(ids[i]), "e%02u", i);
        chain_unit(&u, ids[i], (i == 0u) ? NULL : ids[i - 1u]);
        err = m3u_reg(&e, &u, &rec);
        if (err != LV_OK) {
            break;
        }
        if (i == 65u) {
            top = rec;
        }
    }
    if (err != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.unit_id = "e65";
    key.unit_version = 1u;
    memset(rows, 0, sizeof(rows));
    rows[0].layer = 0xDEADu;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    (void)m3u_stats(&e, &s0);
    err = m3u_analyze(&e, 7u, &key, 1u, rows, 2u, &rn, &report);
    ad = e.diag;
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_DEPTH_EXCEEDED &&
         ad.reason == LV_REASON_DEPTH_EXCEEDED && ad.detail != NULL &&
         strcmp(ad.detail, LVMPS_DETAIL_UNIT_DEPTH) == 0 && rn == 0u &&
         rows[0].layer == 0xDEADu &&
         report.result == (uint32_t)LV_E_DEPTH_EXCEEDED &&
         report.reason == (uint32_t)LV_REASON_DEPTH_EXCEEDED &&
         report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
         report.failed_unit_id != NULL &&
         strcmp(report.failed_unit_id, "e65") == 0 &&
         report.failed_unit_version == 1u &&
         report.failed_content_hash == top.content_hash &&
         report.cycle_count == 0u && s1.units == 66u &&
         s1.registrations == 66u && s1.depth_rejects == 1u;
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_DEPTH_EXCEEDED");
}

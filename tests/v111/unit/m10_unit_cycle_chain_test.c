/* M10 WP-13 (MPS-20/21) unit test: cross-unit reference-cycle reports expose
 * the concrete first simple cycle chain (A -> B -> A) with bounded capacity,
 * while preserving all legacy report fields/diag/cycle_count and failing
 * closed. Also covers legacy struct_size compatibility and pointer lifetime. */
#include "m3_unit_test_util.h"

static int chain_is(const lv_unit_analysis_report *rep, const char *const *want,
                    uint32_t n)
{
    uint32_t i;
    if (rep->cycle_chain_len != n) {
        return 0;
    }
    for (i = 0u; i < n; ++i) {
        if (rep->cycle_chain[i] == NULL ||
            strcmp(rep->cycle_chain[i], want[i]) != 0) {
            return 0;
        }
    }
    return 1;
}

int main(void)
{
    m3u_test t;
    m3u_env e;
    m3u_unit u;
    lv_unit_record ra, rb, rc;
    lv_unit_record recs[70];
    lv_unit_analysis_row rows[70];
    lv_unit_analysis_report report;
    lv_unit_record one;
    size_t rn;
    lv_err err;
    const char *held_a;
    const char *held_b;
    const char *held_c;
    uint64_t b501_hash;
    char ids[70][8];
    uint32_t i;

    m3u_test_init(&t, "m10_unit_cycle_chain_test");
    if (m3u_start(&e) != LV_OK) {
        printf("FAIL m10_unit_cycle_chain_test/start\n");
        return 1;
    }

    /* -- A -> B -> A (2-cycle) -- */
    m3u_atomic(&u, 0x501u, "A", 1u, 1u, 0x101u, "a.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "B", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    err = m3u_reg(&e, &u, &ra);
    m3u_atomic(&u, 0x501u, "B", 1u, 1u, 0x102u, "b.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "A", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    err = (err == LV_OK) ? m3u_reg(&e, &u, &rb) : err;
    m3u_check(&t, err == LV_OK, "two_cycle_reg", "err=%s",
              lvmps_err_name(err));
    b501_hash = rb.content_hash;
    memset(rows, 0, sizeof(rows));
    rows[0].layer = 0xDEADu;
    rn = 9u;
    err = m3u_analyze(&e, 0x501u, NULL, 0u, rows, 2u, &rn, &report);
    {
        const char *want[3] = {"A", "B", "A"};
        m3u_check(&t,
                  err == LV_E_OUT_OF_SCOPE && rn == 0u &&
                      rows[0].layer == 0xDEADu &&
                      e.diag.detail != NULL &&
                      strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0 &&
                      report.struct_size == (uint32_t)sizeof(report) &&
                      report.result == (uint32_t)LV_E_OUT_OF_SCOPE &&
                      report.reason == (uint32_t)LV_REASON_OUT_OF_SCOPE &&
                      report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                      report.failed_unit_id != NULL &&
                      strcmp(report.failed_unit_id, "B") == 0 &&
                      report.failed_unit_version == 1u &&
                      report.failed_content_hash == rb.content_hash &&
                      report.failed_face_id == 1u &&
                      report.failed_edge_index == 0u &&
                      report.cycle_count == 1u &&
                      report.unit_count == 2u && report.edge_count == 2u &&
                      report.max_layer == 0u && report.max_reachable == 0u &&
                      report.diag.detail != NULL &&
                      strcmp(report.diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0 &&
                      chain_is(&report, want, 3u) &&
                      report.cycle_chain_truncated == 0u &&
                      report.cycle_chain[2] == report.cycle_chain[0] &&
                      report.cycle_chain[3] == NULL,
                  "two_cycle_old_fields_and_chain_ABA",
                  "err=%s detail=%s failed=%s len=%u trunc=%u cyc=%llu",
                  lvmps_err_name(err),
                  e.diag.detail != NULL ? e.diag.detail : "?",
                  report.failed_unit_id != NULL ? report.failed_unit_id : "?",
                  report.cycle_chain_len, report.cycle_chain_truncated,
                  (unsigned long long)report.cycle_count);
    }
    held_a = report.cycle_chain[0];
    held_b = report.cycle_chain[1];
    held_c = report.cycle_chain[2];

    /* -- D -> E -> F -> D (3-cycle; ids unique across the service) -- */
    m3u_atomic(&u, 0x502u, "D", 1u, 1u, 0x201u, "d.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "E", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    err = m3u_reg(&e, &u, &ra);
    m3u_atomic(&u, 0x502u, "E", 1u, 1u, 0x202u, "e.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "F", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    err = (err == LV_OK) ? m3u_reg(&e, &u, &rb) : err;
    m3u_atomic(&u, 0x502u, "F", 1u, 1u, 0x203u, "f.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "D", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    err = (err == LV_OK) ? m3u_reg(&e, &u, &rc) : err;
    m3u_check(&t, err == LV_OK, "three_cycle_reg", "err=%s",
              lvmps_err_name(err));
    rn = 9u;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    err = m3u_analyze(&e, 0x502u, NULL, 0u, rows, 3u, &rn, &report);
    {
        const char *want[4] = {"D", "E", "F", "D"};
        m3u_check(&t,
                  err == LV_E_OUT_OF_SCOPE && rn == 0u &&
                      report.result == (uint32_t)LV_E_OUT_OF_SCOPE &&
                      report.failed_unit_id != NULL &&
                      strcmp(report.failed_unit_id, "F") == 0 &&
                      report.failed_face_id == 1u &&
                      report.failed_edge_index == 0u &&
                      report.cycle_count == 1u &&
                      report.unit_count == 3u && report.edge_count == 3u &&
                      chain_is(&report, want, 4u) &&
                      report.cycle_chain_truncated == 0u &&
                      report.cycle_chain[3] == report.cycle_chain[0] &&
                      report.cycle_chain[4] == NULL,
                  "three_cycle_chain_ABCA",
                  "err=%s failed=%s len=%u trunc=%u", lvmps_err_name(err),
                  report.failed_unit_id != NULL ? report.failed_unit_id : "?",
                  report.cycle_chain_len, report.cycle_chain_truncated);
    }
    (void)rc;

    /* -- 63-node cycle: 64 ids incl. closing id fits exactly (not truncated) */
    for (i = 0u; i < 63u; ++i) {
        (void)snprintf(ids[i], sizeof(ids[i]), "n%02u", (unsigned)i);
    }
    err = LV_OK;
    for (i = 0u; i < 63u && err == LV_OK; ++i) {
        m3u_atomic(&u, 0x503u, ids[i], 1u, 1u, 0x300u + i, "op");
        (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES,
                       ids[(i + 1u) % 63u], 1u, 1u, 0u, 0u);
        m3u_done(&u);
        err = m3u_reg(&e, &u, &recs[i]);
    }
    m3u_check(&t, err == LV_OK, "cycle_63_reg", "err=%s",
              lvmps_err_name(err));
    rn = 9u;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    err = m3u_analyze(&e, 0x503u, NULL, 0u, rows, 70u, &rn, &report);
    m3u_check(&t,
              err == LV_E_OUT_OF_SCOPE && rn == 0u &&
                  report.failed_unit_id != NULL &&
                  strcmp(report.failed_unit_id, "n62") == 0 &&
                  report.cycle_count == 1u && report.unit_count == 63u &&
                  report.edge_count == 63u &&
                  report.cycle_chain_len == 64u &&
                  report.cycle_chain_truncated == 0u &&
                  report.cycle_chain[0] != NULL &&
                  strcmp(report.cycle_chain[0], "n00") == 0 &&
                  strcmp(report.cycle_chain[1], "n01") == 0 &&
                  strcmp(report.cycle_chain[62], "n62") == 0 &&
                  strcmp(report.cycle_chain[63], "n00") == 0 &&
                  report.cycle_chain[63] == report.cycle_chain[0],
              "cycle_63_boundary_exact_fit",
              "err=%s failed=%s len=%u trunc=%u", lvmps_err_name(err),
              report.failed_unit_id != NULL ? report.failed_unit_id : "?",
              report.cycle_chain_len, report.cycle_chain_truncated);

    /* -- 64-node cycle: 65 ids > capacity -> bounded prefix + truncated=1 -- */
    for (i = 0u; i < 64u; ++i) {
        (void)snprintf(ids[i], sizeof(ids[i]), "m%02u", (unsigned)i);
    }
    err = LV_OK;
    for (i = 0u; i < 64u && err == LV_OK; ++i) {
        m3u_atomic(&u, 0x504u, ids[i], 1u, 1u, 0x400u + i, "op");
        (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES,
                       ids[(i + 1u) % 64u], 1u, 1u, 0u, 0u);
        m3u_done(&u);
        err = m3u_reg(&e, &u, &recs[i]);
    }
    m3u_check(&t, err == LV_OK, "cycle_64_reg", "err=%s",
              lvmps_err_name(err));
    rn = 9u;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    err = m3u_analyze(&e, 0x504u, NULL, 0u, rows, 70u, &rn, &report);
    m3u_check(&t,
              err == LV_E_OUT_OF_SCOPE && rn == 0u &&
                  report.result == (uint32_t)LV_E_OUT_OF_SCOPE &&
                  report.reason == (uint32_t)LV_REASON_OUT_OF_SCOPE &&
                  report.failed_unit_id != NULL &&
                  strcmp(report.failed_unit_id, "m63") == 0 &&
                  report.cycle_count == 1u && report.unit_count == 64u &&
                  report.edge_count == 64u &&
                  report.cycle_chain_len == LVMPS_UNIT_CYCLE_CHAIN_MAX &&
                  report.cycle_chain_truncated == 1u &&
                  report.cycle_chain[0] != NULL &&
                  strcmp(report.cycle_chain[0], "m00") == 0 &&
                  strcmp(report.cycle_chain[63], "m63") == 0,
              "cycle_64_truncated_fail_closed",
              "err=%s failed=%s len=%u trunc=%u", lvmps_err_name(err),
              report.failed_unit_id != NULL ? report.failed_unit_id : "?",
              report.cycle_chain_len, report.cycle_chain_truncated);
    m3u_check(&t,
              report.diag.detail != NULL &&
                  strcmp(report.diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0 &&
                  e.diag.detail != NULL &&
                  strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0,
              "cycle_64_legacy_diag_preserved", "detail=%s",
              report.diag.detail != NULL ? report.diag.detail : "?");

    /* -- acyclic success: appended fields zeroed; earlier pointers still valid */
    m3u_atomic(&u, 0x505u, "X", 1u, 1u, 0x501u, "x.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "Y", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    err = m3u_reg(&e, &u, &ra);
    m3u_atomic(&u, 0x505u, "Y", 1u, 1u, 0x502u, "y.op");
    m3u_done(&u);
    err = (err == LV_OK) ? m3u_reg(&e, &u, &rb) : err;
    rn = 9u;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    err = m3u_analyze(&e, 0x505u, NULL, 0u, rows, 4u, &rn, &report);
    m3u_check(&t,
              err == LV_OK && rn == 2u &&
                  report.result == LV_OK && report.reason == LV_REASON_NONE &&
                  report.cycle_count == 0u &&
                  report.cycle_chain_len == 0u &&
                  report.cycle_chain_truncated == 0u &&
                  report.cycle_chain[0] == NULL,
              "acyclic_report_new_fields_zeroed",
              "err=%s rn=%zu len=%u trunc=%u", lvmps_err_name(err), rn,
              report.cycle_chain_len, report.cycle_chain_truncated);
    /* Chain id pointers are service-owned and stay valid across later
     * analyze/get/list calls until the service is destroyed. */
    (void)m3u_get(&e, "X", 1u, &one);
    m3u_check(&t,
              held_a != NULL && held_b != NULL && held_c != NULL &&
                  strcmp(held_a, "A") == 0 && strcmp(held_b, "B") == 0 &&
                  strcmp(held_c, "A") == 0 && held_a == held_c,
              "cycle_chain_pointer_lifetime", "held=%s,%s,%s",
              held_a != NULL ? held_a : "?", held_b != NULL ? held_b : "?",
              held_c != NULL ? held_c : "?");

    /* -- legacy struct_size: old prefix populated, appended fields zeroed -- */
    memset(&report, 0xA5, sizeof(report));
    report.struct_size = (uint32_t)LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE;
    {
        lv_unit_analysis_request req;
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        req.realm = 0x501u;
        memset(rows, 0, sizeof(rows));
        rows[0].layer = 0xBEEFu;
        rn = 9u;
        err = e.ops->analyze_units(e.ops->ctx, &req, rows, 2u, &rn, &report,
                                   &e.diag);
    }
    m3u_check(&t,
              err == LV_E_OUT_OF_SCOPE && rn == 0u &&
                  rows[0].layer == 0xBEEFu &&
                  report.struct_size ==
                      (uint32_t)LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE &&
                  report.result == (uint32_t)LV_E_OUT_OF_SCOPE &&
                  report.reason == (uint32_t)LV_REASON_OUT_OF_SCOPE &&
                  report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                  report.failed_unit_id != NULL &&
                  strcmp(report.failed_unit_id, "B") == 0 &&
                  report.failed_content_hash == b501_hash &&
                  report.cycle_count == 1u && report.unit_count == 2u &&
                  report.edge_count == 2u &&
                  report.diag.detail != NULL &&
                  strcmp(report.diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0 &&
                  report.cycle_chain_len == 0u &&
                  report.cycle_chain_truncated == 0u &&
                  report.cycle_chain[0] == NULL &&
                  report.cycle_chain[63] == NULL,
              "legacy_struct_size_prefix_only",
              "err=%s size=%u failed=%s len=%u trunc=%u",
              lvmps_err_name(err), report.struct_size,
              report.failed_unit_id != NULL ? report.failed_unit_id : "?",
              report.cycle_chain_len, report.cycle_chain_truncated);
    m3u_check(&t, LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE < sizeof(report),
              "legacy_size_is_smaller", "old=%zu new=%zu",
              (size_t)LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE, sizeof(report));
    (void)m3u_get(&e, "A", 1u, &one);
    m3u_check(&t,
              e.diag.detail != NULL &&
                  strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0,
              "get_unit_cycle_diag_unchanged", "detail=%s",
              e.diag.detail != NULL ? e.diag.detail : "?");

    /* -- other non-zero struct_size still rejected as args -- */
    {
        lv_unit_analysis_request req;
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        req.realm = 0x501u;
        report.struct_size =
            (uint32_t)(LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE - 1u);
        rn = 9u;
        err = e.ops->analyze_units(e.ops->ctx, &req, rows, 2u, &rn, &report,
                                   &e.diag);
    }
    m3u_check(&t, err == LV_E_INTERNAL && e.diag.detail != NULL &&
                     strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
              "invalid_struct_size_rejected", "err=%s detail=%s",
              lvmps_err_name(err),
              e.diag.detail != NULL ? e.diag.detail : "?");

    m3u_stop(&e);
    return m3u_finish(&t);
}

/* M3.2 MPS-21 adversarial: mutation of caller-owned declaration buffers after
 * registration must not change stored immutable records; returned record
 * pointers are state-owned and stay stable across later registrations;
 * truncated list/analyze outputs and old versions remain consistent; a
 * destroyed and recreated instance shares no state with the old one.
 */
#include "unit/m3_unit_test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MUT_REALM UINT64_C(0x200)
#define FILL_UNITS 40u

static void fill_unit(m3u_unit *u, const char *id)
{
    m3u_unit_init(u, MUT_REALM, id, 1u);
    (void)m3u_face(u, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x900u, "fill.op", "fill.op");
    (void)m3u_entry(u, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    m3u_done(u);
}

int main(void)
{
    m3u_test t;
    m3u_env e;
    m3u_unit u;
    lv_unit_record r_base;
    lv_unit_record r_mut;
    lv_unit_record r_k1;
    lv_unit_record r_k2;
    lv_unit_record r_k3;
    lv_unit_record r_zz[5];
    lv_unit_record list[64];
    lv_unit_record got;
    lv_unit_analysis_row rows[64];
    lv_unit_analysis_report report;
    lv_unit_stats st;
    lv_unit_key filter;
    lv_unit_record saved_base;
    const lv_unit_face *saved_faces = NULL;
    const char *saved_id = NULL;
    m3u_reach base_reach[1];
    uint64_t base_hash;
    uint64_t mut_model;
    uint64_t k1_model;
    uint64_t k2_model;
    uint64_t k3_model;
    size_t n = 0u;
    size_t rn = 0u;
    uint32_t i;
    lv_err err;
    char m_name[24];
    char m_sig[24];
    char m_target[24];

    m3u_test_init(&t, "adv_m3_unit_mutation_retention");
    err = m3u_start(&e);
    m3u_check(&t, err == LV_OK, "start", "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3u_finish(&t);
    }

    /* ---- base + caller-owned buffers for mut ---- */
    m3u_atomic(&u, MUT_REALM, "base", 1u, 1u, 0x50u, "base.op");
    err = m3u_reg(&e, &u, &r_base);
    m3u_check(&t, err == LV_OK, "base_reg", "err=%s", lvmps_err_name(err));
    base_hash = r_base.content_hash;
    base_reach[0].id = "base";
    base_reach[0].ver = 1u;
    base_reach[0].hash = base_hash;

    (void)strcpy(m_name, "mut.op");
    (void)strcpy(m_sig, "mut.op.sig");
    (void)strcpy(m_target, "base");
    m3u_unit_init(&u, MUT_REALM, "mut", 1u);
    (void)m3u_face(&u, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x60u, m_name, m_sig);
    (void)m3u_entry(&u, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, m_target, 1u, 1u, 0u,
                   0u);
    m3u_done(&u);
    mut_model = m3u_model_content_hash(&u.decl);
    err = m3u_reg(&e, &u, &r_mut);
    m3u_check(&t, err == LV_OK && r_mut.content_hash == mut_model,
              "mut_reg", "err=%s hash=%llu model=%llu", lvmps_err_name(err),
              (unsigned long long)r_mut.content_hash,
              (unsigned long long)mut_model);

    /* Mutate the caller declaration buffers and fields after registration. */
    (void)strcpy(m_name, "HACKED.NAME");
    (void)strcpy(m_sig, "HACKED.SIG");
    (void)strcpy(m_target, "bogus");
    u.decl.expected_reachable_hash = 0xDEADBEEFu;
    u.decl.realm = 0xFFFFu;
    u.faces[0].face_id = 9u;
    u.faces[0].rule_id = 0xFFFFu;
    u.faces[0].name = "HACKED.PTR";
    u.edges[0].target_face_id = 7u;
    u.edges[0].target_unit_id = "bogus";
    m3u_done(&u);
    u.decl.unit_id = "HACKED.ID";

    err = m3u_get(&e, "mut", 1u, &got);
    m3u_check(&t, err == LV_OK && got.content_hash == mut_model &&
                    strcmp(got.unit_id, "mut") == 0 && got.realm == MUT_REALM &&
                    got.face_count == 1u && got.edge_count == 1u &&
                    got.faces[0].face_id == 1u &&
                    got.faces[0].rule_id == 0x60u &&
                    strcmp(got.faces[0].name, "mut.op") == 0 &&
                    strcmp(got.faces[0].signature, "mut.op.sig") == 0 &&
                    got.edges[0].target_face_id == 1u &&
                    strcmp(got.edges[0].target_unit_id, "base") == 0 &&
                    got.expected_reachable_hash == 0u && got.layer == 1u &&
                    got.reachable_count == 1u &&
                    got.reachable_hash == m3u_model_reachable_hash(base_reach, 1u),
              "mutated_caller_buffers_do_not_change_record",
              "err=%s hash=%llu/%llu name=%s target=%s layer=%u",
              lvmps_err_name(err), (unsigned long long)got.content_hash,
              (unsigned long long)mut_model,
              got.faces[0].name != NULL ? got.faces[0].name : "?",
              got.edges[0].target_unit_id != NULL ? got.edges[0].target_unit_id : "?",
              got.layer);
    err = m3u_get(&e, "HACKED.ID", 1u, &got);
    m3u_check(&t, err == LV_E_OUT_OF_SCOPE, "mutated_id_not_registered",
              "err=%s", lvmps_err_name(err));

    /* ---- old versions, pin and truncation ---- */
    m3u_atomic(&u, MUT_REALM, "keep", 1u, 1u, 0x70u, "keep.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "base", 1u, 1u, 0u,
                   0u);
    m3u_done(&u);
    k1_model = m3u_model_content_hash(&u.decl);
    err = m3u_reg(&e, &u, &r_k1);
    m3u_check(&t, err == LV_OK && r_k1.content_hash == k1_model, "keep_v1_reg",
              "err=%s", lvmps_err_name(err));
    m3u_atomic(&u, MUT_REALM, "keep", 2u, 1u, 0x70u, "keep.op");
    k2_model = m3u_model_content_hash(&u.decl);
    err = m3u_reg(&e, &u, &r_k2);
    m3u_check(&t, err == LV_OK && r_k2.content_hash == k2_model, "keep_v2_reg",
              "err=%s", lvmps_err_name(err));
    m3u_atomic(&u, MUT_REALM, "keep", 3u, 1u, 0x70u, "keep.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "base", 1u, 1u, 0u,
                   base_hash);
    m3u_done(&u);
    k3_model = m3u_model_content_hash(&u.decl);
    err = m3u_reg(&e, &u, &r_k3);
    m3u_check(&t, err == LV_OK && r_k3.content_hash == k3_model, "keep_v3_reg",
              "err=%s", lvmps_err_name(err));
    {
        char zid[16];
        for (i = 0u; i < 5u; ++i) {
            (void)snprintf(zid, sizeof(zid), "zz%u", i + 1u);
            m3u_atomic(&u, MUT_REALM, zid, 1u, 1u, 0x800u + i, zid);
            err = m3u_reg(&e, &u, &r_zz[i]);
            if (err != LV_OK) {
                break;
            }
        }
        m3u_check(&t, err == LV_OK, "zz_reg", "err=%s", lvmps_err_name(err));
    }
    /* Full analysis of the 10-unit realm. */
    err = m3u_analyze(&e, MUT_REALM, NULL, 0u, rows, 64u, &rn, &report);
    m3u_check(&t, err == LV_OK && rn == 10u && report.unit_count == 10u &&
                    report.edge_count == 3u && report.max_layer == 1u &&
                    report.max_reachable == 1u &&
                    report.flags == LV_UNIT_ANALYSIS_FLAG_MASK,
              "realm10_analyze", "err=%s rn=%zu uc=%llu ec=%llu",
              lvmps_err_name(err), rn,
              (unsigned long long)report.unit_count,
              (unsigned long long)report.edge_count);

    /* Truncated list: first 3 sorted = base, keep@1, keep@2. */
    err = m3u_list(&e, MUT_REALM, list, 3u, &n);
    m3u_check(&t, err == LV_E_ARENA_FULL && n == 10u &&
                    strcmp(list[0].unit_id, "base") == 0 &&
                    strcmp(list[1].unit_id, "keep") == 0 &&
                    list[1].unit_version == 1u &&
                    list[1].content_hash == k1_model &&
                    strcmp(list[2].unit_id, "keep") == 0 &&
                    list[2].unit_version == 2u &&
                    list[2].content_hash == k2_model &&
                    list[0].layer_valid == 0u && list[2].layer_valid == 0u,
              "truncated_list_fills_sorted_prefix",
              "err=%s n=%zu ids=%s/%s/%s", lvmps_err_name(err), n,
              list[0].unit_id != NULL ? list[0].unit_id : "?",
              list[1].unit_id != NULL ? list[1].unit_id : "?",
              list[2].unit_id != NULL ? list[2].unit_id : "?");
    /* Caller mutating the returned output copies must not touch the registry. */
    memset(list, 0, sizeof(list));
    list[0].layer = 99u;
    memset(list + 1, 0xAA, 3u * sizeof(list[0]));
    err = m3u_list(&e, MUT_REALM, list, 64u, &n);
    m3u_check(&t, err == LV_OK && n == 10u &&
                    strcmp(list[0].unit_id, "base") == 0 &&
                    list[0].content_hash == base_hash &&
                    list[0].layer == 0u && list[0].layer_valid == 0u,
              "output_copy_mutation_isolated", "err=%s n=%zu", lvmps_err_name(err),
              n);

    /* Old versions remain independently analyzable after v3 and truncation. */
    err = m3u_get(&e, "keep", 1u, &got);
    m3u_check(&t, err == LV_OK && got.content_hash == k1_model &&
                    got.layer == 1u && got.reachable_count == 1u &&
                    got.reachable_hash == m3u_model_reachable_hash(base_reach, 1u),
              "keep_v1_retained", "err=%s layer=%u", lvmps_err_name(err),
              got.layer);
    err = m3u_get(&e, "keep", 2u, &got);
    m3u_check(&t, err == LV_OK && got.content_hash == k2_model &&
                    got.layer == 0u && got.reachable_count == 0u &&
                    got.reachable_hash == LVMPS_UNIT_REACHABLE_HASH_EMPTY,
              "keep_v2_retained", "err=%s layer=%u", lvmps_err_name(err),
              got.layer);
    err = m3u_get(&e, "keep", 3u, &got);
    m3u_check(&t, err == LV_OK && got.content_hash == k3_model &&
                    got.layer == 1u && got.reachable_count == 1u &&
                    got.reachable_hash == m3u_model_reachable_hash(base_reach, 1u),
              "keep_v3_retained", "err=%s layer=%u", lvmps_err_name(err),
              got.layer);
    m3u_check(&t, k1_model != k2_model && k2_model != k3_model &&
                    k1_model != k3_model,
              "keep_versions_distinct_hashes", "%llu/%llu/%llu",
              (unsigned long long)k1_model, (unsigned long long)k2_model,
              (unsigned long long)k3_model);
    memset(&filter, 0, sizeof(filter));
    filter.struct_size = (uint32_t)sizeof(filter);
    filter.unit_id = "keep";
    filter.unit_version = 1u;
    err = m3u_analyze(&e, MUT_REALM, &filter, 1u, rows, 64u, &rn, &report);
    m3u_check(&t, err == LV_OK && rn == 2u && report.unit_count == 2u &&
                    strcmp(rows[0].unit_id, "base") == 0 &&
                    strcmp(rows[1].unit_id, "keep") == 0 &&
                    rows[1].unit_version == 1u && rows[1].layer == 1u &&
                    rows[1].content_hash == k1_model,
              "keep_v1_analyze_subgraph", "err=%s rn=%zu", lvmps_err_name(err),
              rn);

    /* ---- state-owned record pointer stability across later registrations --- */
    err = m3u_get(&e, "base", 1u, &saved_base);
    saved_faces = saved_base.faces;
    saved_id = saved_base.unit_id;
    if (err == LV_OK) {
        char fid[16];
        for (i = 0u; i < FILL_UNITS; ++i) {
            (void)snprintf(fid, sizeof(fid), "fill%02u", i);
            fill_unit(&u, fid);
            err = m3u_reg(&e, &u, &got);
            if (err != LV_OK) {
                break;
            }
        }
    }
    m3u_check(&t, err == LV_OK, "fill40_reg", "err=%s", lvmps_err_name(err));
    m3u_check(&t, saved_faces != NULL && saved_faces[0].face_id == 1u &&
                    strcmp(saved_faces[0].name, "base.op") == 0 &&
                    saved_id != NULL && strcmp(saved_id, "base") == 0,
              "state_owned_record_pointers_stable",
              "face=%s id=%s", saved_faces != NULL && saved_faces[0].name != NULL
                                   ? saved_faces[0].name : "?",
              saved_id != NULL ? saved_id : "?");
    err = m3u_get(&e, "base", 1u, &got);
    m3u_check(&t, err == LV_OK && got.content_hash == base_hash &&
                    got.layer == 0u,
              "base_still_ok_after_fill", "err=%s", lvmps_err_name(err));

    /* Whole realm now 50 units, 3 edges, max layer 1. */
    err = m3u_analyze(&e, MUT_REALM, NULL, 0u, rows, 64u, &rn, &report);
    m3u_check(&t, err == LV_OK && rn == 50u && report.unit_count == 50u &&
                    report.edge_count == 3u && report.max_layer == 1u &&
                    report.max_reachable == 1u && report.cycle_count == 0u,
              "realm50_analyze", "err=%s rn=%zu uc=%llu ec=%llu ml=%llu",
              lvmps_err_name(err), rn,
              (unsigned long long)report.unit_count,
              (unsigned long long)report.edge_count,
              (unsigned long long)report.max_layer);
    /* Mutating a copied report/rows does not affect a fresh analysis. */
    report.unit_count = 0u;
    rows[0].content_hash = 0u;
    rows[0].layer = 77u;
    err = m3u_analyze(&e, MUT_REALM, NULL, 0u, rows, 64u, &rn, &report);
    m3u_check(&t, err == LV_OK && rn == 50u && report.unit_count == 50u &&
                    strcmp(rows[0].unit_id, "base") == 0 &&
                    rows[0].content_hash == base_hash && rows[0].layer == 0u,
              "report_and_rows_copies_isolated", "err=%s rn=%zu uc=%llu",
              lvmps_err_name(err), rn,
              (unsigned long long)report.unit_count);

    err = m3u_stats(&e, &st);
    m3u_check(&t, err == LV_OK && st.units == 50u && st.realms == 1u &&
                    st.atomic_units == 50u && st.flow_units == 0u &&
                    st.registrations == 50u && st.analyses == 4u &&
                    st.analysis_units == 112u && st.duplicate_rejects == 0u &&
                    st.cycle_rejects == 0u && st.depth_rejects == 0u &&
                    st.capacity_rejects == 0u,
              "mutation_stats",
              "units=%u regs=%llu analyses=%llu aunits=%llu",
              st.units, (unsigned long long)st.registrations,
              (unsigned long long)st.analyses,
              (unsigned long long)st.analysis_units);

    /* ---- destroy and recreate: no residual state ---- */
    m3u_stop(&e);
    err = m3u_start(&e);
    m3u_check(&t, err == LV_OK, "restart", "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        err = m3u_stats(&e, &st);
        m3u_check(&t, err == LV_OK && st.units == 0u && st.realms == 0u &&
                        st.registrations == 0u && st.analyses == 0u,
                  "recreated_exposed_zero_state", "err=%s units=%u",
                  lvmps_err_name(err), st.units);
        err = m3u_get(&e, "base", 1u, &got);
        m3u_check(&t, err == LV_E_OUT_OF_SCOPE &&
                        e.diag.reason == LV_REASON_MISSING_COVERAGE,
                  "recreated_old_key_unknown", "err=%s", lvmps_err_name(err));
        /* Empty-realm analyze with rows=NULL/0 succeeds (0 required rows). */
        memset(&report, 0, sizeof(report));
        report.struct_size = (uint32_t)sizeof(report);
        rn = 9u;
        err = m3u_analyze(&e, MUT_REALM, NULL, 0u, NULL, 0u, &rn, &report);
        m3u_check(&t, err == LV_OK && rn == 0u && report.unit_count == 0u &&
                        report.edge_count == 0u && report.max_layer == 0u &&
                        report.max_reachable == 0u && report.cycle_count == 0u &&
                        report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                        report.result == (uint32_t)LV_OK,
                  "empty_realm_analyze_report_only", "err=%s rn=%zu uc=%llu",
                  lvmps_err_name(err), rn,
                  (unsigned long long)report.unit_count);
        m3u_stop(&e);
    }
    return m3u_finish(&t);
}

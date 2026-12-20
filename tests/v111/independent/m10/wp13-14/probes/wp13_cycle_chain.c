/* M10 WP-13 / MPS-21 cycle-chain truncation independent probe (task-78).
 *
 * Independent public-ABI probe for the append-only cycle observation surface:
 *  - 63-node simple cycle: 64 ids (closing repeated) => cycle_chain_len == 64,
 *    cycle_chain_truncated == 0, closed, DFS order c00..c62,c00;
 *  - 64-node simple cycle: 65 ids needed => cycle_chain_len == 64,
 *    cycle_chain_truncated == 1, stored prefix c00..c63 (closing dropped),
 *    still E_OUT_OF_SCOPE/unit.cycle/cycle_count>0/failed fields set.
 * Uses a fresh M3 fixture so the 127 registered units fit max_units=128.
 */
#include "m3_build.h"

#include <stdio.h>
#include <string.h>

static m3_fixture g_fx;
static m3_services g_svc;
static m3_ctx g_ctx;
static lv_diag g_diag;

static int reg_cycle(int n, char ids[][24], char sigs[][32], const char *prefix) {
    /* n nodes: i -> (i+1)%n via REFERENCES on public DOMAIN face 1. */
    for (int i = 0; i < n; i++) {
        (void)snprintf(ids[i], 24, "%s.%02d", prefix, i);
        (void)snprintf(sigs[i], 32, "%s_%02d()->u64", prefix, i);
    }
    for (int i = 0; i < n; i++) {
        m3_unit_buf b; lv_unit_record rec;
        m3_unit_init(&b, M3_FX_REALM, ids[i], 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN,
                               9000u + (uint64_t)(unsigned)i + (uint64_t)(unsigned)n * 100u,
                               ids[i], sigs[i]);
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_REFERENCES, "", 1u, 1u, 0u, 0u);
        b.edges[0].target_unit_id = (i + 1 < n) ? ids[i + 1] : ids[0];
        m3_unit_finalize(&b);
        lvmps_diag_clear(&g_diag);
        memset(&rec, 0, sizeof(rec));
        if (g_svc.unit->register_unit(g_svc.unit->ctx, &b.decl, &rec, &g_diag) != LV_OK)
            return i;
    }
    return n;
}

static lv_err analyze_first(const char *id, lv_unit_analysis_row *rows, size_t cap,
                            size_t *rn, lv_unit_analysis_report *rep) {
    lv_unit_analysis_request ar; lv_unit_key k;
    memset(&k, 0, sizeof(k)); k.struct_size = (uint32_t)sizeof(k);
    k.unit_id = id; k.unit_version = 1u;
    memset(&ar, 0, sizeof(ar)); ar.struct_size = (uint32_t)sizeof(ar);
    ar.realm = M3_FX_REALM; ar.filter_count = 1u; ar.filter = &k;
    memset(rep, 0, sizeof(*rep)); rep->struct_size = (uint32_t)sizeof(*rep);
    lvmps_diag_clear(&g_diag);
    return g_svc.unit->analyze_units(g_svc.unit->ctx, &ar, rows, cap, rn, rep, &g_diag);
}

int main(void) {
    static char ids63[63][24], sigs63[63][32];
    static char ids64[64][24], sigs64[64][32];
    lv_unit_analysis_row rows[96];
    lv_unit_analysis_report rep;
    size_t rn = 0;
    lv_err err;
    int made;

    m3_init(&g_ctx, "M10-WP13-CYCLECHAIN", "real-abi");
    lvmps_diag_clear(&g_diag);
    err = m3_fx_start(&g_fx, m3_plugin_dir(), &g_diag);
    m3_check(&g_ctx, "boot_initial_group_committed", err == LV_OK, "err=%s %s",
             lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
    if (err != LV_OK) return m3_finish(&g_ctx);
    err = m3_svc_load(&g_fx, &g_svc, &g_diag);
    if (err == LV_OK) err = m3_svc_cfg_unit(&g_svc, &g_diag);
    m3_check(&g_ctx, "unit_ops_loaded_configured", err == LV_OK && g_svc.unit != NULL,
             "err=%s %s", lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
    if (err != LV_OK || g_svc.unit == NULL) return m3_finish(&g_ctx);

    made = reg_cycle(63, ids63, sigs63, "cy63");
    m3_check(&g_ctx, "cycle63_63_units_registered", made == 63, "made=%d/63 err=%s %s",
             made, lvmps_err_name(g_diag.status), g_diag.detail ? g_diag.detail : "");
    if (made == 63) {
        memset(rows, 0, sizeof(rows)); rn = 0;
        err = analyze_first("cy63.00", rows, 96u, &rn, &rep);
#ifdef LVMPS_UNIT_CYCLE_CHAIN_MAX
        int ok = err == LV_E_OUT_OF_SCOPE && g_diag.detail != NULL &&
            strncmp(g_diag.detail, "unit.cycle", 10) == 0 && rep.cycle_count > 0u &&
            rep.failed_unit_id != NULL && rep.cycle_chain_len == 64u &&
            rep.cycle_chain_truncated == 0u;
        for (uint32_t i = 0; i < 63u && ok; i++) {
            if (rep.cycle_chain[i] == NULL || strcmp(rep.cycle_chain[i], ids63[i]) != 0) ok = 0;
        }
        if (ok && (rep.cycle_chain[63] == NULL || strcmp(rep.cycle_chain[63], ids63[0]) != 0)) ok = 0;
        m3_check(&g_ctx, "cycle63_64_ids_len64_not_truncated_closed_dfs_order", ok,
                 "err=%s detail=%s len=%u trunc=%u c0=%s c62=%s c63=%s cycles=%llu",
                 lvmps_err_name(err), g_diag.detail ? g_diag.detail : "",
                 rep.cycle_chain_len, rep.cycle_chain_truncated,
                 rep.cycle_chain_len > 0u && rep.cycle_chain[0] ? rep.cycle_chain[0] : "(null)",
                 rep.cycle_chain_len > 62u && rep.cycle_chain[62] ? rep.cycle_chain[62] : "(null)",
                 rep.cycle_chain_len > 63u && rep.cycle_chain[63] ? rep.cycle_chain[63] : "(null)",
                 (unsigned long long)rep.cycle_count);
#else
        m3_check(&g_ctx, "cycle63_64_ids_len64_not_truncated_closed_dfs_order", false,
                 "public header lacks cycle_chain observation fields");
#endif
    }

    made = reg_cycle(64, ids64, sigs64, "cy64");
    m3_check(&g_ctx, "cycle64_64_units_registered_total_127", made == 64, "made=%d/64 err=%s %s",
             made, lvmps_err_name(g_diag.status), g_diag.detail ? g_diag.detail : "");
    if (made == 64) {
        memset(rows, 0, sizeof(rows)); rn = 0;
        err = analyze_first("cy64.00", rows, 96u, &rn, &rep);
#ifdef LVMPS_UNIT_CYCLE_CHAIN_MAX
        int ok = err == LV_E_OUT_OF_SCOPE && g_diag.detail != NULL &&
            strncmp(g_diag.detail, "unit.cycle", 10) == 0 && rep.cycle_count > 0u &&
            rep.failed_unit_id != NULL && rep.cycle_chain_len == 64u &&
            rep.cycle_chain_truncated == 1u && rep.cycle_chain[0] != NULL &&
            rep.cycle_chain[63] != NULL && strcmp(rep.cycle_chain[0], ids64[0]) == 0 &&
            strcmp(rep.cycle_chain[63], ids64[63]) == 0 &&
            strcmp(rep.cycle_chain[63], ids64[0]) != 0;
        for (uint32_t i = 0; i < 64u && ok; i++) {
            if (rep.cycle_chain[i] == NULL || strcmp(rep.cycle_chain[i], ids64[i]) != 0) ok = 0;
        }
        m3_check(&g_ctx, "cycle64_65_ids_len64_truncated1_prefix_c00_to_c63", ok,
                 "err=%s detail=%s len=%u trunc=%u c0=%s c63=%s cycles=%llu failed=%s",
                 lvmps_err_name(err), g_diag.detail ? g_diag.detail : "",
                 rep.cycle_chain_len, rep.cycle_chain_truncated,
                 rep.cycle_chain_len > 0u && rep.cycle_chain[0] ? rep.cycle_chain[0] : "(null)",
                 rep.cycle_chain_len > 63u && rep.cycle_chain[63] ? rep.cycle_chain[63] : "(null)",
                 (unsigned long long)rep.cycle_count,
                 rep.failed_unit_id ? rep.failed_unit_id : "(null)");
#else
        m3_check(&g_ctx, "cycle64_65_ids_len64_truncated1_prefix_c00_to_c63", false,
                 "public header lacks cycle_chain observation fields");
#endif
    }

    return m3_finish(&g_ctx);
}

/* M10 WP-13 / MPS-21 structural boundary supplement independent probe.
 *
 * Independent oracle: layer(u) = 0 if no direct edges else 1 + max(layer(v))
 * over ORCHESTRATES+REFERENCES targets; atomic(u) = (no ROOT entry and no
 * ORCHESTRATES edges); compare public analysis rows and independently
 * recomputed canonical content/reachable hashes.
 * Supplements M3-P08 with deep reference chains, mixed multi-face units,
 * private-face mutation across immutable versions, root-orchestration removal
 * (malformed vs valid transition to atomic), multi-node reference cycles and
 * explicit observability of the concrete cycle chain (lead ruling).
 *
 * Public headers only; uses independent M3 fixture/services/unit oracle.
 */
#include "m3_build.h"
#include "m3_unit_model.h"

#include <stdio.h>
#include <string.h>

static m3_fixture g_fx;
static m3_services g_svc;
static m3_ctx g_ctx;
static lv_diag g_diag;

static int tok(const lv_diag *d, const char *t) {
    return d->detail != NULL && strncmp(d->detail, t, strlen(t)) == 0;
}

static lv_err reg(m3_unit_buf *b, lv_unit_record *out) {
    m3_unit_finalize(b);
    memset(out, 0, sizeof(*out));
    lvmps_diag_clear(&g_diag);
    return g_svc.unit->register_unit(g_svc.unit->ctx, &b->decl, out, &g_diag);
}

static lv_err analyze_one(const char *id, uint64_t ver,
                          lv_unit_analysis_row *rows, size_t cap, size_t *out_n,
                          lv_unit_analysis_report *rep) {
    lv_unit_analysis_request ar;
    lv_unit_key k;
    memset(&k, 0, sizeof(k));
    k.struct_size = (uint32_t)sizeof(k);
    k.unit_id = id; k.unit_version = ver;
    memset(&ar, 0, sizeof(ar));
    ar.struct_size = (uint32_t)sizeof(ar);
    ar.realm = M3_FX_REALM;
    ar.filter_count = 1u; ar.filter = &k;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    lvmps_diag_clear(&g_diag);
    return g_svc.unit->analyze_units(g_svc.unit->ctx, &ar, rows, cap, out_n, rep, &g_diag);
}

static lv_err analyze_two(const char *id1, uint64_t v1, const char *id2, uint64_t v2,
                          lv_unit_analysis_row *rows, size_t cap, size_t *out_n,
                          lv_unit_analysis_report *rep) {
    lv_unit_analysis_request ar;
    lv_unit_key k[2];
    memset(k, 0, sizeof(k));
    k[0].struct_size = (uint32_t)sizeof(k[0]); k[0].unit_id = id1; k[0].unit_version = v1;
    k[1].struct_size = (uint32_t)sizeof(k[1]); k[1].unit_id = id2; k[1].unit_version = v2;
    memset(&ar, 0, sizeof(ar));
    ar.struct_size = (uint32_t)sizeof(ar);
    ar.realm = M3_FX_REALM; ar.filter_count = 2u; ar.filter = k;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    lvmps_diag_clear(&g_diag);
    return g_svc.unit->analyze_units(g_svc.unit->ctx, &ar, rows, cap, out_n, rep, &g_diag);
}

static lv_err analyze_all(lv_unit_analysis_row *rows, size_t cap, size_t *out_n,
                          lv_unit_analysis_report *rep) {
    lv_unit_analysis_request ar;
    memset(&ar, 0, sizeof(ar));
    ar.struct_size = (uint32_t)sizeof(ar);
    ar.realm = M3_FX_REALM;
    ar.filter_count = 0u; ar.filter = NULL;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    lvmps_diag_clear(&g_diag);
    return g_svc.unit->analyze_units(g_svc.unit->ctx, &ar, rows, cap, out_n, rep, &g_diag);
}

static const lv_unit_analysis_row *find_row(const lv_unit_analysis_row *rows,
                                            size_t n, const char *id, uint64_t ver) {
    for (size_t i = 0; i < n; i++) {
        if (rows[i].unit_id != NULL && strcmp(rows[i].unit_id, id) == 0 &&
            rows[i].unit_version == ver) return &rows[i];
    }
    return NULL;
}

static int add_atom(m3_unit_buf *b, const char *id, uint64_t ver, uint64_t rule,
                    const char *sig) {
    m3_unit_init(b, M3_FX_REALM, id, ver);
    if (m3_unit_add_face(b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, rule,
                         id, sig) < 0) return 0;
    if (m3_unit_add_entry(b, 1u, LV_UNIT_ENTRY_ATOMIC) < 0) return 0;
    return 1;
}

/* Register; if local registration succeeds, analyze the unit and return that
 * status/token (mirrors the reject-at-either-stage oracle). */
static lv_err reg_then_analyze(m3_unit_buf *b, lv_unit_record *rec,
                               lv_unit_analysis_row *rows, size_t cap,
                               lv_unit_analysis_report *rep, size_t *rn) {
    lv_err err = reg(b, rec);
    if (err != LV_OK) return err;
    return analyze_one(b->decl.unit_id, b->decl.unit_version, rows, cap, rn, rep);
}

int main(void) {
    lv_unit_analysis_row rows[128];
    lv_unit_analysis_report rep;
    size_t rn = 0;
    lv_err err;

    m3_init(&g_ctx, "M10-WP13-UNIT", "real-abi");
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

    /* ===== A. A.4 layer change preserves atomic role ===== */
    {
        m3_unit_buf h0, p0, f0, h1, f1;
        lv_unit_record rh0, rp0, rf0, rh1, rf1;
        m3_unit_init(&h0, M3_FX_REALM, "wp13.h", 1u);
        (void)m3_unit_add_face(&h0, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 4001u, "hash", "hash()->h");
        (void)m3_unit_add_entry(&h0, 1u, LV_UNIT_ENTRY_ATOMIC);
        err = reg(&h0, &rh0);
        m3_check(&g_ctx, "a4_H0_registered_atomic_hash_matches_oracle",
                 err == LV_OK && rh0.atomic == 1u && rh0.root_face_id == 0u &&
                 rh0.content_hash == m3_um_content_hash(&h0.decl),
                 "err=%s atomic=%u root=%u hash=%llx want=%llx", lvmps_err_name(err),
                 rh0.atomic, rh0.root_face_id, (unsigned long long)rh0.content_hash,
                 (unsigned long long)m3_um_content_hash(&h0.decl));
        (void)add_atom(&p0, "wp13.p", 1u, 4002u, "param()->h");
        err = reg(&p0, &rp0);
        m3_check(&g_ctx, "a4_P0_registered_atomic", err == LV_OK && rp0.atomic == 1u,
                 "err=%s", lvmps_err_name(err));
        m3_unit_init(&f0, M3_FX_REALM, "wp13.f", 1u);
        (void)m3_unit_add_face(&f0, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "run", "run()->h");
        (void)m3_unit_add_entry(&f0, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_edge(&f0, LV_UNIT_EDGE_ORCHESTRATES, "wp13.h", 1u, 1u, 1u, 0u);
        (void)m3_unit_add_edge(&f0, LV_UNIT_EDGE_REFERENCES, "wp13.p", 1u, 1u, 0u, 0u);
        err = reg(&f0, &rf0);
        m3_check(&g_ctx, "a4_F0_flow_registered_root_unique",
                 err == LV_OK && rf0.atomic == 0u && rf0.root_face_id == 1u &&
                 rf0.orchestrates_count == 1u && rf0.reference_count == 1u,
                 "err=%s atomic=%u root=%u orch=%u ref=%u", lvmps_err_name(err),
                 rf0.atomic, rf0.root_face_id, rf0.orchestrates_count, rf0.reference_count);
        m3_unit_init(&h1, M3_FX_REALM, "wp13.h", 2u);
        (void)m3_unit_add_face(&h1, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 4001u, "hash", "hash()->h");
        (void)m3_unit_add_entry(&h1, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&h1, LV_UNIT_EDGE_REFERENCES, "wp13.p", 1u, 1u, 0u, 0u);
        err = reg(&h1, &rh1);
        m3_check(&g_ctx, "a4_H2_add_readonly_ref_registered_atomic",
                 err == LV_OK && rh1.atomic == 1u && rh1.root_face_id == 0u &&
                 rh1.content_hash != rh0.content_hash,
                 "err=%s atomic=%u root=%u hash=%llx v1=%llx", lvmps_err_name(err),
                 rh1.atomic, rh1.root_face_id, (unsigned long long)rh1.content_hash,
                 (unsigned long long)rh0.content_hash);
        m3_unit_init(&f1, M3_FX_REALM, "wp13.f", 2u);
        (void)m3_unit_add_face(&f1, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "run", "run()->h");
        (void)m3_unit_add_entry(&f1, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_edge(&f1, LV_UNIT_EDGE_ORCHESTRATES, "wp13.h", 2u, 1u, 1u, 0u);
        (void)m3_unit_add_edge(&f1, LV_UNIT_EDGE_REFERENCES, "wp13.p", 1u, 1u, 0u, 0u);
        err = reg(&f1, &rf1);
        m3_check(&g_ctx, "a4_F2_orchestrates_H2_order_preserved_registered_flow",
                 err == LV_OK && rf1.atomic == 0u && rf1.root_face_id == 1u &&
                 rf1.orchestrates_count == 1u,
                 "err=%s atomic=%u root=%u orch=%u", lvmps_err_name(err), rf1.atomic,
                 rf1.root_face_id, rf1.orchestrates_count);
        memset(rows, 0, sizeof(rows)); rn = 0;
        err = analyze_all(rows, 128u, &rn, &rep);
        const lv_unit_analysis_row *rh = find_row(rows, rn, "wp13.h", 2u);
        const lv_unit_analysis_row *rp = find_row(rows, rn, "wp13.p", 1u);
        const lv_unit_analysis_row *rf = find_row(rows, rn, "wp13.f", 2u);
        const lv_unit_analysis_row *rhold = find_row(rows, rn, "wp13.h", 1u);
        m3_check(&g_ctx, "a4_oracle_layers_H2_1_P0_0_F2_2_H1_0",
                 err == LV_OK && rep.result == LV_OK && rep.cycle_count == 0u &&
                 rh != NULL && rh->layer == 1u && rh->atomic == 1u && rh->root_face_id == 0u &&
                 rp != NULL && rp->layer == 0u && rp->atomic == 1u &&
                 rf != NULL && rf->layer == 2u && rf->atomic == 0u && rf->root_face_id == 1u &&
                 rhold != NULL && rhold->layer == 0u && rhold->atomic == 1u,
                 "err=%s rep=%s H2layer=%u H2atomic=%u F2layer=%u F2atomic=%u H1layer=%u",
                 lvmps_err_name(err), lvmps_err_name(rep.result),
                 rh ? rh->layer : 99u, rh ? rh->atomic : 9u, rf ? rf->layer : 99u,
                 rf ? rf->atomic : 9u, rhold ? rhold->layer : 99u);
    }

    /* ===== B. deep reference chain 64 legal / 65 depth-rejected ===== */
    {
        enum { N = 66 };
        static m3_unit_buf chain[N];
        static lv_unit_record rchain[N];
        static char ids[N][24];
        static char sigs[N][24];
        int ok = 1;
        for (int i = 0; i < N; i++) {
            (void)snprintf(ids[i], sizeof(ids[i]), "wp13.c.%02d", i);
            (void)snprintf(sigs[i], sizeof(sigs[i]), "c%d()->u64", i);
            m3_unit_init(&chain[i], M3_FX_REALM, ids[i], 1u);
            (void)m3_unit_add_face(&chain[i], 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN,
                                   5000u + (uint64_t)i, ids[i], sigs[i]);
            (void)m3_unit_add_entry(&chain[i], 1u, LV_UNIT_ENTRY_ATOMIC);
            if (i > 0) {
                (void)m3_unit_add_edge(&chain[i], LV_UNIT_EDGE_REFERENCES, ids[i - 1],
                                       1u, 1u, 0u, 0u);
            }
            err = reg(&chain[i], &rchain[i]);
            if (err != LV_OK) { ok = 0; break; }
        }
        m3_check(&g_ctx, "deep_chain_66_registered", ok == 1, "ok=%d err=%s %s", ok,
                 lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
        if (ok) {
            memset(rows, 0, sizeof(rows)); rn = 0;
            err = analyze_one("wp13.c.64", 1u, rows, 128u, &rn, &rep);
            int layers_ok = (err == LV_OK && rn == 65u);
            for (int i = 0; i < 65 && layers_ok; i++) {
                const lv_unit_analysis_row *rr = find_row(rows, rn, ids[i], 1u);
                if (rr == NULL || rr->layer != (uint32_t)i || rr->atomic != 1u) layers_ok = 0;
            }
            m3_check(&g_ctx, "deep_chain_layer_0_to_64_matches_oracle_atomic_units",
                     layers_ok && rep.max_layer == 64u,
                     "err=%s rows=%zu max_layer=%llu", lvmps_err_name(err), rn,
                     (unsigned long long)rep.max_layer);
            memset(rows, 0, sizeof(rows)); rn = 0;
            err = analyze_one("wp13.c.65", 1u, rows, 128u, &rn, &rep);
            m3_check(&g_ctx, "deep_chain_layer_65_rejected_depth_exceeded",
                     err == LV_E_DEPTH_EXCEEDED &&
                     g_diag.reason == LV_REASON_DEPTH_EXCEEDED && tok(&g_diag, "unit.depth"),
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(g_diag.reason), g_diag.detail ? g_diag.detail : "");
        }
    }

    /* ===== C. mixed 16-face units, AUX control, private faces ===== */
    {
        m3_unit_buf t1, t2, t3, t4, m, a;
        lv_unit_record rt1, rt2, rt3, rt4, rm, ra;
        (void)add_atom(&t1, "wp13.t1", 1u, 6101u, "t1()->u64"); err = reg(&t1, &rt1);
        if (err == LV_OK) { (void)add_atom(&t2, "wp13.t2", 1u, 6102u, "t2()->u64"); err = reg(&t2, &rt2); }
        if (err == LV_OK) { (void)add_atom(&t3, "wp13.t3", 1u, 6103u, "t3()->u64"); err = reg(&t3, &rt3); }
        if (err == LV_OK) { (void)add_atom(&t4, "wp13.t4", 1u, 6104u, "t4()->u64"); err = reg(&t4, &rt4); }
        m3_check(&g_ctx, "multi_face_targets_registered", err == LV_OK, "err=%s",
                 lvmps_err_name(err));
        static char mn[16][16], ms[16][32], an[16][16], as[16][32];
        m3_unit_init(&m, M3_FX_REALM, "wp13.m", 1u);
        (void)m3_unit_add_face(&m, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "run", "run()->u64");
        for (uint32_t f = 2u; f <= 16u; f++) {
            (void)snprintf(mn[f], sizeof(mn[f]), "mface%u", f);
            (void)snprintf(ms[f], sizeof(ms[f]), "mface%u()->u64", f);
        }
        for (uint32_t f = 2u; f <= 4u; f++) {
            (void)m3_unit_add_face(&m, f, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN,
                                   6200u + f, mn[f], ms[f]);
        }
        for (uint32_t f = 5u; f <= 8u; f++) {
            (void)m3_unit_add_face(&m, f, LV_UNIT_FACE_PRIVATE, LV_UNIT_FACE_DOMAIN,
                                   6200u + f, mn[f], ms[f]);
        }
        (void)m3_unit_add_face(&m, 9u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_CONTROL, 0u, mn[9], ms[9]);
        (void)m3_unit_add_face(&m, 10u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_CONTROL, 0u, mn[10], ms[10]);
        (void)m3_unit_add_face(&m, 11u, LV_UNIT_FACE_PRIVATE, LV_UNIT_FACE_CONTROL, 0u, mn[11], ms[11]);
        for (uint32_t f = 12u; f <= 16u; f++) {
            (void)m3_unit_add_face(&m, f, LV_UNIT_FACE_PRIVATE, LV_UNIT_FACE_DOMAIN,
                                   6200u + f, mn[f], ms[f]);
        }
        (void)m3_unit_add_entry(&m, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_entry(&m, 9u, LV_UNIT_ENTRY_AUX);
        (void)m3_unit_add_entry(&m, 10u, LV_UNIT_ENTRY_AUX);
        (void)m3_unit_add_edge(&m, LV_UNIT_EDGE_ORCHESTRATES, "wp13.t1", 1u, 1u, 1u, 0u);
        (void)m3_unit_add_edge(&m, LV_UNIT_EDGE_ORCHESTRATES, "wp13.t2", 1u, 1u, 2u, 0u);
        (void)m3_unit_add_edge(&m, LV_UNIT_EDGE_ORCHESTRATES, "wp13.t3", 1u, 1u, 3u, 0u);
        (void)m3_unit_add_edge(&m, LV_UNIT_EDGE_REFERENCES, "wp13.t4", 1u, 1u, 0u, 0u);
        err = reg(&m, &rm);
        m3_check(&g_ctx, "multi_face_16_faces_root_plus_2_aux_registered",
                 err == LV_OK && rm.face_count == 16u && rm.entry_count == 3u &&
                 rm.edge_count == 4u && rm.orchestrates_count == 3u &&
                 rm.reference_count == 1u && rm.atomic == 0u && rm.root_face_id == 1u &&
                 rm.content_hash == m3_um_content_hash(&m.decl),
                 "err=%s %s faces=%u entries=%u edges=%u", lvmps_err_name(err),
                 g_diag.detail ? g_diag.detail : "", rm.face_count, rm.entry_count, rm.edge_count);
        memset(rows, 0, sizeof(rows)); rn = 0;
        err = analyze_one("wp13.m", 1u, rows, 128u, &rn, &rep);
        const lv_unit_analysis_row *rmrow = find_row(rows, rn, "wp13.m", 1u);
        m3_check(&g_ctx, "multi_face_oracle_layer1_nonatomic",
                 err == LV_OK && rmrow != NULL && rmrow->layer == 1u &&
                 rmrow->atomic == 0u && rmrow->root_face_id == 1u,
                 "err=%s rep=%s layer=%u atomic=%u", lvmps_err_name(err),
                 lvmps_err_name(rep.result), rmrow ? rmrow->layer : 99u,
                 rmrow ? rmrow->atomic : 9u);
        m3_unit_init(&a, M3_FX_REALM, "wp13.a16", 1u);
        (void)m3_unit_add_face(&a, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 6301u, "ad", "ad()->u64");
        for (uint32_t f = 2u; f <= 14u; f++) {
            (void)snprintf(an[f], sizeof(an[f]), "aface%u", f);
            (void)snprintf(as[f], sizeof(as[f]), "aface%u()->u64", f);
            (void)m3_unit_add_face(&a, f, (f % 2u == 0u) ? LV_UNIT_FACE_PRIVATE : LV_UNIT_FACE_PUBLIC,
                                   LV_UNIT_FACE_DOMAIN, 6300u + f, an[f], as[f]);
        }
        (void)m3_unit_add_face(&a, 15u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_CONTROL, 0u, "aq", "aq()->u64");
        (void)m3_unit_add_face(&a, 16u, LV_UNIT_FACE_PRIVATE, LV_UNIT_FACE_CONTROL, 0u, "apq", "apq()->u64");
        (void)m3_unit_add_entry(&a, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_entry(&a, 15u, LV_UNIT_ENTRY_AUX);
        err = reg(&a, &ra);
        m3_check(&g_ctx, "atomic_16_faces_with_aux_control_registered_still_atomic",
                 err == LV_OK && ra.atomic == 1u && ra.root_face_id == 0u &&
                 ra.face_count == 16u && ra.entry_count == 2u,
                 "err=%s %s atomic=%u root=%u faces=%u", lvmps_err_name(err),
                 g_diag.detail ? g_diag.detail : "", ra.atomic, ra.root_face_id, ra.face_count);
    }

    /* ===== D. private-face mutation across immutable versions ===== */
    {
        m3_unit_buf x1, x2, x3, r1, r2, r3;
        lv_unit_record rx1, rx2, rx3, rr1, rr2, rr3;
        m3_unit_init(&x1, M3_FX_REALM, "wp13.x", 1u);
        (void)m3_unit_add_face(&x1, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 7101u, "pub", "pub()->u64");
        (void)m3_unit_add_face(&x1, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 7102u, "atom", "atom()->u64");
        (void)m3_unit_add_entry(&x1, 2u, LV_UNIT_ENTRY_ATOMIC);
        err = reg(&x1, &rx1);
        m3_check(&g_ctx, "private_mutation_X_v1_registered", err == LV_OK && rx1.atomic == 1u,
                 "err=%s %s", lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
        m3_unit_init(&r1, M3_FX_REALM, "wp13.r1", 1u);
        (void)m3_unit_add_face(&r1, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 7103u, "d", "d()->u64");
        (void)m3_unit_add_entry(&r1, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&r1, LV_UNIT_EDGE_REFERENCES, "wp13.x", 1u, 1u, 0u, 0u);
        err = reg(&r1, &rr1);
        memset(rows, 0, sizeof(rows)); rn = 0;
        if (err == LV_OK) err = analyze_one("wp13.r1", 1u, rows, 128u, &rn, &rep);
        m3_check(&g_ctx, "reference_to_public_face_v1_accepted", err == LV_OK &&
                 rep.result == LV_OK && find_row(rows, rn, "wp13.r1", 1u) != NULL &&
                 find_row(rows, rn, "wp13.r1", 1u)->layer == 1u,
                 "err=%s rep=%s detail=%s", lvmps_err_name(err), lvmps_err_name(rep.result),
                 g_diag.detail ? g_diag.detail : "");
        /* v2: face 1 becomes PRIVATE, face 2 stays PUBLIC atomic entry */
        m3_unit_init(&x2, M3_FX_REALM, "wp13.x", 2u);
        (void)m3_unit_add_face(&x2, 1u, LV_UNIT_FACE_PRIVATE, LV_UNIT_FACE_DOMAIN, 7101u, "pub", "pub()->u64");
        (void)m3_unit_add_face(&x2, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 7102u, "atom", "atom()->u64");
        (void)m3_unit_add_entry(&x2, 2u, LV_UNIT_ENTRY_ATOMIC);
        err = reg(&x2, &rx2);
        m3_check(&g_ctx, "private_mutation_X_v2_registered_immutable_version",
                 err == LV_OK && rx2.content_hash != rx1.content_hash && rx2.atomic == 1u,
                 "err=%s %s h2=%llx h1=%llx", lvmps_err_name(err),
                 g_diag.detail ? g_diag.detail : "", (unsigned long long)rx2.content_hash,
                 (unsigned long long)rx1.content_hash);
        /* new reference to v2 PRIVATE face 1 must be rejected at analysis */
        m3_unit_init(&r2, M3_FX_REALM, "wp13.r2", 1u);
        (void)m3_unit_add_face(&r2, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 7104u, "d", "d()->u64");
        (void)m3_unit_add_entry(&r2, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&r2, LV_UNIT_EDGE_REFERENCES, "wp13.x", 2u, 1u, 0u, 0u);
        memset(rows, 0, sizeof(rows)); rn = 0;
        err = reg_then_analyze(&r2, &rr2, rows, 128u, &rep, &rn);
        m3_check(&g_ctx, "neg_reference_to_new_private_face_rejected_unit_private_face",
                 err == LV_E_OUT_OF_SCOPE && (tok(&g_diag, "unit.private_face") ||
                 tok(&g_diag, "unit.face")), "err=%s detail=%s", lvmps_err_name(err),
                 g_diag.detail ? g_diag.detail : "");
        /* old v1 reference still valid; v2 public face 2 still referenceable */
        memset(rows, 0, sizeof(rows)); rn = 0;
        err = analyze_one("wp13.r1", 1u, rows, 128u, &rn, &rep);
        m3_check(&g_ctx, "old_reference_to_v1_public_face_still_valid_after_mutation",
                 err == LV_OK && rep.result == LV_OK &&
                 find_row(rows, rn, "wp13.x", 1u) != NULL &&
                 find_row(rows, rn, "wp13.x", 1u)->layer == 0u,
                 "err=%s rep=%s", lvmps_err_name(err), lvmps_err_name(rep.result));
        m3_unit_init(&r3, M3_FX_REALM, "wp13.r3", 1u);
        (void)m3_unit_add_face(&r3, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 7105u, "d", "d()->u64");
        (void)m3_unit_add_entry(&r3, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&r3, LV_UNIT_EDGE_REFERENCES, "wp13.x", 2u, 2u, 0u, 0u);
        err = reg(&r3, &rr3);
        memset(rows, 0, sizeof(rows)); rn = 0;
        if (err == LV_OK) err = analyze_one("wp13.r3", 1u, rows, 128u, &rn, &rep);
        m3_check(&g_ctx, "reference_to_v2_public_face2_accepted", err == LV_OK &&
                 rep.result == LV_OK && find_row(rows, rn, "wp13.r3", 1u) != NULL &&
                 find_row(rows, rn, "wp13.r3", 1u)->layer == 1u,
                 "err=%s rep=%s detail=%s", lvmps_err_name(err), lvmps_err_name(rep.result),
                 g_diag.detail ? g_diag.detail : "");
        (void)x3; (void)rx3;
    }

    /* ===== E. remove root orchestration: malformed vs valid atomic transition ===== */
    {
        m3_unit_buf fv, fnoroot, hidden, conv1, conv2;
        lv_unit_record rfv, rno, rnr, rhid, rc1, rc2;
        /* existing flow wp13.f v1 can be used as target-free base; create fresh flow */
        m3_unit_init(&fv, M3_FX_REALM, "wp13.flow", 1u);
        (void)m3_unit_add_face(&fv, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "run", "run()->u64");
        (void)m3_unit_add_entry(&fv, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_edge(&fv, LV_UNIT_EDGE_ORCHESTRATES, "wp13.t1", 1u, 1u, 1u, 0u);
        err = reg(&fv, &rfv);
        m3_check(&g_ctx, "root_removal_flow_v1_registered", err == LV_OK && rfv.atomic == 0u,
                 "err=%s %s", lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
        /* same id v2: ROOT entry kept but no ORCHESTRATES -> must be rejected */
        m3_unit_init(&fv, M3_FX_REALM, "wp13.flow", 2u);
        (void)m3_unit_add_face(&fv, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "run", "run()->u64");
        (void)m3_unit_add_entry(&fv, 1u, LV_UNIT_ENTRY_ROOT);
        memset(rows, 0, sizeof(rows)); rn = 0;
        err = reg_then_analyze(&fv, &rno, rows, 128u, &rep, &rn);
        m3_check(&g_ctx, "neg_flow_root_without_orchestrates_rejected_unit_root_empty",
                 err != LV_OK && (tok(&g_diag, "unit.root_empty") || tok(&g_diag, "unit.ec") ||
                                  tok(&g_diag, "unit.root")), "err=%s detail=%s",
                 lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
        /* new unit: ORCHESTRATES edge but ATOMIC entry, no ROOT -> root_missing */
        m3_unit_init(&fnoroot, M3_FX_REALM, "wp13.noroot", 1u);
        (void)m3_unit_add_face(&fnoroot, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 7201u, "d", "d()->u64");
        (void)m3_unit_add_entry(&fnoroot, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&fnoroot, LV_UNIT_EDGE_ORCHESTRATES, "wp13.t1", 1u, 1u, 1u, 0u);
        memset(rows, 0, sizeof(rows)); rn = 0;
        err = reg_then_analyze(&fnoroot, &rnr, rows, 128u, &rep, &rn);
        m3_check(&g_ctx, "neg_root_entry_removed_orchestrates_kept_rejected",
                 err != LV_OK && (tok(&g_diag, "unit.root_missing") ||
                                  tok(&g_diag, "unit.atomic_entry") || tok(&g_diag, "unit.root")),
                 "err=%s detail=%s", lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
        /* ORCHESTRATION face without ROOT binding = hidden second orchestration */
        m3_unit_init(&hidden, M3_FX_REALM, "wp13.hiddenorch", 1u);
        (void)m3_unit_add_face(&hidden, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "run", "run()->u64");
        (void)m3_unit_add_face(&hidden, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 7202u, "d", "d()->u64");
        (void)m3_unit_add_entry(&hidden, 2u, LV_UNIT_ENTRY_ATOMIC);
        memset(rows, 0, sizeof(rows)); rn = 0;
        err = reg_then_analyze(&hidden, &rhid, rows, 128u, &rep, &rn);
        m3_check(&g_ctx, "neg_unbound_orchestration_face_hidden_second_root_rejected",
                 err != LV_OK, "err=%s detail=%s", lvmps_err_name(err),
                 g_diag.detail ? g_diag.detail : "");
        /* valid transition: flow v1 -> atomic v2 (root orchestration removed) */
        m3_unit_init(&conv1, M3_FX_REALM, "wp13.conv", 1u);
        (void)m3_unit_add_face(&conv1, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "run", "run()->u64");
        (void)m3_unit_add_entry(&conv1, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_edge(&conv1, LV_UNIT_EDGE_ORCHESTRATES, "wp13.t2", 1u, 1u, 1u, 0u);
        err = reg(&conv1, &rc1);
        m3_check(&g_ctx, "root_removal_conversion_flow_v1_registered", err == LV_OK,
                 "err=%s %s", lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
        (void)add_atom(&conv2, "wp13.conv", 2u, 7301u, "atom()->u64");
        err = reg(&conv2, &rc2);
        m3_check(&g_ctx, "root_orchestration_removed_new_version_atomic_registered",
                 err == LV_OK && rc2.atomic == 1u && rc2.root_face_id == 0u &&
                 rc2.edge_count == 0u && rc2.entry_count == 1u,
                 "err=%s %s atomic=%u root=%u edges=%u entries=%u", lvmps_err_name(err),
                 g_diag.detail ? g_diag.detail : "", rc2.atomic, rc2.root_face_id,
                 rc2.edge_count, rc2.entry_count);
        memset(rows, 0, sizeof(rows)); rn = 0;
        err = analyze_two("wp13.conv", 1u, "wp13.conv", 2u, rows, 128u, &rn, &rep);
        const lv_unit_analysis_row *rcv2 = find_row(rows, rn, "wp13.conv", 2u);
        const lv_unit_analysis_row *rcv1 = find_row(rows, rn, "wp13.conv", 1u);
        m3_check(&g_ctx, "root_removal_old_flow_v1_retained_v2_atomic_layer0",
                 err == LV_OK && rcv2 != NULL && rcv2->atomic == 1u && rcv2->layer == 0u &&
                 rcv1 != NULL && rcv1->atomic == 0u && rcv1->layer == 1u,
                 "err=%s v2=%s v2layer=%u v2atomic=%u v1layer=%u v1atomic=%u",
                 lvmps_err_name(err), rcv2 ? "yes" : "no", rcv2 ? rcv2->layer : 99u,
                 rcv2 ? rcv2->atomic : 9u, rcv1 ? rcv1->layer : 99u, rcv1 ? rcv1->atomic : 9u);
    }

    /* ===== F. multi-node reference cycles + concrete chain report ===== */
    {
        m3_unit_buf a2, b2, a3, b3, c3;
        lv_unit_record ra2, rb2, ra3, rb3, rc3;
        m3_unit_init(&a2, M3_FX_REALM, "wp13.cy2.a", 1u);
        (void)m3_unit_add_face(&a2, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 8101u, "d", "d()->u64");
        (void)m3_unit_add_entry(&a2, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&a2, LV_UNIT_EDGE_REFERENCES, "wp13.cy2.b", 1u, 1u, 0u, 0u);
        m3_unit_init(&b2, M3_FX_REALM, "wp13.cy2.b", 1u);
        (void)m3_unit_add_face(&b2, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 8102u, "d", "d()->u64");
        (void)m3_unit_add_entry(&b2, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&b2, LV_UNIT_EDGE_REFERENCES, "wp13.cy2.a", 1u, 1u, 0u, 0u);
        err = reg(&a2, &ra2);
        if (err == LV_OK) err = reg(&b2, &rb2);
        m3_check(&g_ctx, "cycle2_units_registered_locally", err == LV_OK,
                 "err=%s %s", lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
        if (err == LV_OK) {
            memset(rows, 0, sizeof(rows)); rn = 0;
            err = analyze_one("wp13.cy2.a", 1u, rows, 128u, &rn, &rep);
            m3_check(&g_ctx, "cycle2_A_to_B_to_A_reported_unit_cycle_bounded",
                     err == LV_E_OUT_OF_SCOPE && tok(&g_diag, "unit.cycle") &&
                     rep.cycle_count > 0u && rep.failed_unit_id != NULL,
                     "err=%s detail=%s cycles=%llu failed=%s", lvmps_err_name(err),
                     g_diag.detail ? g_diag.detail : "",
                     (unsigned long long)rep.cycle_count,
                     rep.failed_unit_id ? rep.failed_unit_id : "(null)");
#ifdef LVMPS_UNIT_CYCLE_CHAIN_MAX
            int closed2 = rep.cycle_chain_len >= 2u && rep.cycle_chain != NULL &&
                rep.cycle_chain[0] != NULL && rep.cycle_chain[rep.cycle_chain_len - 1u] != NULL &&
                strcmp(rep.cycle_chain[0], rep.cycle_chain[rep.cycle_chain_len - 1u]) == 0;
            int members2 = 0;
            for (uint32_t i = 0; i < rep.cycle_chain_len && rep.cycle_chain[i] != NULL; i++) {
                if (strcmp(rep.cycle_chain[i], "wp13.cy2.a") == 0) members2++;
                if (strcmp(rep.cycle_chain[i], "wp13.cy2.b") == 0) members2++;
            }
            m3_check(&g_ctx, "cycle2_concrete_chain_A_B_A_observed",
                     closed2 && rep.cycle_chain_len == 3u && members2 == 3 &&
                     rep.cycle_chain_truncated == 0u,
                     "len=%u truncated=%u c0=%s c1=%s c2=%s close=%d members=%d",
                     rep.cycle_chain_len, rep.cycle_chain_truncated,
                     rep.cycle_chain_len > 0u && rep.cycle_chain[0] ? rep.cycle_chain[0] : "(null)",
                     rep.cycle_chain_len > 1u && rep.cycle_chain[1] ? rep.cycle_chain[1] : "(null)",
                     rep.cycle_chain_len > 2u && rep.cycle_chain[2] ? rep.cycle_chain[2] : "(null)",
                     closed2, members2);
#else
            m3_check(&g_ctx, "cycle2_concrete_chain_A_B_A_observed", false,
                     "public header has no cycle-chain observation fields (LVMPS_UNIT_CYCLE_CHAIN_MAX absent); current report only failed_unit_id=%s cycles=%llu",
                     rep.failed_unit_id ? rep.failed_unit_id : "(null)",
                     (unsigned long long)rep.cycle_count);
#endif
        }
        m3_unit_init(&a3, M3_FX_REALM, "wp13.cy3.a", 1u);
        (void)m3_unit_add_face(&a3, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 8201u, "d", "d()->u64");
        (void)m3_unit_add_entry(&a3, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&a3, LV_UNIT_EDGE_REFERENCES, "wp13.cy3.b", 1u, 1u, 0u, 0u);
        m3_unit_init(&b3, M3_FX_REALM, "wp13.cy3.b", 1u);
        (void)m3_unit_add_face(&b3, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 8202u, "d", "d()->u64");
        (void)m3_unit_add_entry(&b3, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&b3, LV_UNIT_EDGE_REFERENCES, "wp13.cy3.c", 1u, 1u, 0u, 0u);
        m3_unit_init(&c3, M3_FX_REALM, "wp13.cy3.c", 1u);
        (void)m3_unit_add_face(&c3, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 8203u, "d", "d()->u64");
        (void)m3_unit_add_entry(&c3, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&c3, LV_UNIT_EDGE_REFERENCES, "wp13.cy3.a", 1u, 1u, 0u, 0u);
        err = reg(&a3, &ra3);
        if (err == LV_OK) err = reg(&b3, &rb3);
        if (err == LV_OK) err = reg(&c3, &rc3);
        m3_check(&g_ctx, "cycle3_units_registered_locally", err == LV_OK,
                 "err=%s %s", lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
        if (err == LV_OK) {
            memset(rows, 0, sizeof(rows)); rn = 0;
            err = analyze_one("wp13.cy3.a", 1u, rows, 128u, &rn, &rep);
            m3_check(&g_ctx, "cycle3_A_to_B_to_C_to_A_reported_unit_cycle_bounded",
                     err == LV_E_OUT_OF_SCOPE && tok(&g_diag, "unit.cycle") &&
                     rep.cycle_count > 0u && rep.failed_unit_id != NULL,
                     "err=%s detail=%s cycles=%llu failed=%s", lvmps_err_name(err),
                     g_diag.detail ? g_diag.detail : "",
                     (unsigned long long)rep.cycle_count,
                     rep.failed_unit_id ? rep.failed_unit_id : "(null)");
#ifdef LVMPS_UNIT_CYCLE_CHAIN_MAX
            int closed3 = rep.cycle_chain_len >= 4u && rep.cycle_chain != NULL &&
                rep.cycle_chain[0] != NULL && rep.cycle_chain[rep.cycle_chain_len - 1u] != NULL &&
                strcmp(rep.cycle_chain[0], rep.cycle_chain[rep.cycle_chain_len - 1u]) == 0;
            int members3 = 0;
            for (uint32_t i = 0; i < rep.cycle_chain_len && rep.cycle_chain[i] != NULL; i++) {
                if (strcmp(rep.cycle_chain[i], "wp13.cy3.a") == 0) members3++;
                if (strcmp(rep.cycle_chain[i], "wp13.cy3.b") == 0) members3++;
                if (strcmp(rep.cycle_chain[i], "wp13.cy3.c") == 0) members3++;
            }
            m3_check(&g_ctx, "cycle3_concrete_chain_A_B_C_A_observed_closed",
                     closed3 && rep.cycle_chain_len == 4u && members3 == 4 &&
                     rep.cycle_chain_truncated == 0u,
                     "len=%u truncated=%u c0=%s c1=%s c2=%s c3=%s close=%d members=%d",
                     rep.cycle_chain_len, rep.cycle_chain_truncated,
                     rep.cycle_chain_len > 0u && rep.cycle_chain[0] ? rep.cycle_chain[0] : "(null)",
                     rep.cycle_chain_len > 1u && rep.cycle_chain[1] ? rep.cycle_chain[1] : "(null)",
                     rep.cycle_chain_len > 2u && rep.cycle_chain[2] ? rep.cycle_chain[2] : "(null)",
                     rep.cycle_chain_len > 3u && rep.cycle_chain[3] ? rep.cycle_chain[3] : "(null)",
                     closed3, members3);
#else
            m3_check(&g_ctx, "cycle3_concrete_chain_A_B_C_A_observed_closed", false,
                     "public header has no cycle-chain observation fields; only failed_unit_id=%s",
                     rep.failed_unit_id ? rep.failed_unit_id : "(null)");
#endif
        }
    }

    return m3_finish(&g_ctx);
}

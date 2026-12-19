/* M3-P08 MPS-21 units: atomicity vs reference depth, root orchestration,
 * public faces, direct edges, layers, reachable set, cycles, layer not priority
 * (EU8; MPS-21). Independent public-ABI probe. Oracle: O8 (D13 3.2/A.4).
 */
#include "m3_build.h"
#include "m3_unit_model.h"

#include <stdio.h>
#include <string.h>

static m3_fixture g_fx;
static m3_services g_svc;

static int rej(lv_err err, lv_reason rs, lv_err e, lv_reason r) {
    return err == e && (r == LV_REASON_NONE || rs == r);
}
static int tok(const lv_diag *d, const char *t) {
    return d->detail != NULL && strncmp(d->detail, t, strlen(t)) == 0;
}

static lv_err reg(m3_unit_buf *b, lv_unit_record *out, lv_diag *diag) {
    m3_unit_finalize(b);
    memset(out, 0, sizeof(*out));
    return g_svc.unit->register_unit(g_svc.unit->ctx, &b->decl, out, diag);
}
static lv_err analyze_all(lv_unit_analysis_row *rows, size_t cap, size_t *out_n,
                          lv_unit_analysis_report *rep, lv_diag *diag) {
    lv_unit_analysis_request ar;
    memset(&ar, 0, sizeof(ar));
    ar.struct_size = (uint32_t)sizeof(ar);
    ar.realm = M3_FX_REALM;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    return g_svc.unit->analyze_units(g_svc.unit->ctx, &ar, rows, cap, out_n, rep, diag);
}
static lv_err analyze_one(const char *id, uint64_t ver, lv_unit_analysis_row *rows,
                          size_t cap, size_t *out_n, lv_unit_analysis_report *rep,
                          lv_diag *diag) {
    lv_unit_analysis_request ar;
    lv_unit_key k;
    memset(&k, 0, sizeof(k));
    k.struct_size = (uint32_t)sizeof(k);
    k.unit_id = id;
    k.unit_version = ver;
    memset(&ar, 0, sizeof(ar));
    ar.struct_size = (uint32_t)sizeof(ar);
    ar.realm = M3_FX_REALM;
    ar.filter_count = 1u;
    ar.filter = &k;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    return g_svc.unit->analyze_units(g_svc.unit->ctx, &ar, rows, cap, out_n, rep, diag);
}
static const lv_unit_analysis_row *find_row(const lv_unit_analysis_row *rows, size_t n,
                                            const char *id, uint64_t ver) {
    for (size_t i = 0; i < n; i++) {
        if (rows[i].unit_id != NULL && strcmp(rows[i].unit_id, id) == 0 &&
            rows[i].unit_version == ver) return &rows[i];
    }
    return NULL;
}
static lv_err register_and_check_reject(m3_unit_buf *b, const char *detail,
                                        const char *name, m3_ctx *ctx) {
    lv_diag d;
    lv_unit_record rec;
    lv_err err;
    memset(&d, 0, sizeof(d));
    m3_unit_finalize(b);
    memset(&rec, 0, sizeof(rec));
    err = g_svc.unit->register_unit(g_svc.unit->ctx, &b->decl, &rec, &d);
    if (err == LV_OK) {
        lv_unit_analysis_row rows[64];
        size_t n = 0;
        lv_unit_analysis_report rep;
        lv_diag d2;
        memset(&d2, 0, sizeof(d2));
        err = analyze_one(b->decl.unit_id, b->decl.unit_version, rows, 64u, &n, &rep, &d2);
        d = d2;
    }
    m3_check(ctx, name, err != LV_OK && tok(&d, detail),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)d.reason,
             d.detail ? d.detail : "(null)");
    return err;
}

/* simple atomic unit: one PUBLIC DOMAIN face (rule) + ATOMIC entry */
static void atom_init(m3_unit_buf *b, const char *id, uint64_t ver, uint64_t rule,
                      const char *fname) {
    static char sigs[8][64];
    static int sigi = 0;
    char *sig = sigs[sigi++ % 8];
    (void)snprintf(sig, 64, "%s(bytes)->u64", fname);
    m3_unit_init(b, M3_FX_REALM, id, ver);
    (void)m3_unit_add_face(b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, rule, fname, sig);
    (void)m3_unit_add_entry(b, 1u, LV_UNIT_ENTRY_ATOMIC);
    m3_unit_finalize(b);
}

int main(void) {
    m3_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    m3_unit_buf bH, bC, bW, bL, bP, bF, bH2, bF2, bH3, bF3;
    lv_unit_record rH, rC, rW, rL, rP, rF, rH2, rF2, rH3, rF3, rtmp;
    lv_unit_analysis_row rows[256];
    size_t n = 0;
    lv_unit_analysis_report rep;
    m3_init(&ctx, "M3-P08", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);

    err = m3_fx_start(&g_fx, m3_plugin_dir(), &diag);
    m3_check(&ctx, "boot_initial_group_committed", err == LV_OK, "start err=%u (%s) %s",
             err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);
    err = m3_svc_load(&g_fx, &g_svc, &diag);
    m3_check(&ctx, "m3_kernel_plugins_loaded_and_ops_resolved", err == LV_OK,
             "load err=%u (%s) %s", err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) {
        m3_blocked(&ctx, "m3_services_available", "M3 ops not available: %s",
                   diag.detail ? diag.detail : "unknown");
        return m3_finish(&ctx);
    }
    err = m3_svc_cfg_unit(&g_svc, &diag);
    m3_check(&ctx, "unit_service_configured", err == LV_OK, "err=%u (%s) %s", err,
             lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);

    /* ---- A.4 base units H/Check/W/L/P ---- */
    atom_init(&bH, "m3v.h", 1u, 1u, "hash");
    atom_init(&bC, "m3v.check", 1u, 2u, "eq");
    atom_init(&bW, "m3v.w", 1u, 3u, "write");
    atom_init(&bL, "m3v.l", 1u, 4u, "log");
    atom_init(&bP, "m3v.p", 1u, 5u, "param");
    m3_check(&ctx, "a4_atomic_units_registered_content_hash_matches_model",
             reg(&bH, &rH, &diag) == LV_OK && rH.content_hash == m3_um_content_hash(&bH.decl) &&
             rH.atomic == 1u && rH.root_face_id == 0u && rH.layer_valid == 0u &&
             reg(&bC, &rC, &diag) == LV_OK && reg(&bW, &rW, &diag) == LV_OK &&
             reg(&bL, &rL, &diag) == LV_OK && reg(&bP, &rP, &diag) == LV_OK,
             "err=%u hash=%llx model=%llx atomic=%u", err,
             (unsigned long long)rH.content_hash, (unsigned long long)m3_um_content_hash(&bH.decl),
             rH.atomic);
    if (err != LV_OK) return m3_finish(&ctx);
    /* register_unit leaves layer_valid=0 (computed by get/analyze) */
    {
        lv_unit_key k;
        memset(&k, 0, sizeof(k));
        k.struct_size = (uint32_t)sizeof(k);
        k.unit_id = "m3v.h"; k.unit_version = 1u;
        memset(&rtmp, 0, sizeof(rtmp));
        err = g_svc.unit->get_unit(g_svc.unit->ctx, &k, &rtmp, &diag);
        m3_check(&ctx, "get_unit_computes_layer_and_keeps_atomic",
                 err == LV_OK && rtmp.layer_valid == 1u && rtmp.layer == 0u &&
                 rtmp.atomic == 1u && rtmp.root_face_id == 0u,
                 "err=%u layer=%u valid=%u atomic=%u", err, rtmp.layer, rtmp.layer_valid,
                 rtmp.atomic);
    }

    /* F: root orchestrates H,Check,W (order 1,2,3) and references L; no ATOMIC */
    m3_unit_init(&bF, M3_FX_REALM, "m3v.f", 1u);
    (void)m3_unit_add_face(&bF, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u,
                           "run", "run(bytes)->bytes");
    (void)m3_unit_add_face(&bF, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_CONTROL, 0u,
                           "status", "status()->u32");
    (void)m3_unit_add_entry(&bF, 1u, LV_UNIT_ENTRY_ROOT);
    (void)m3_unit_add_entry(&bF, 2u, LV_UNIT_ENTRY_AUX);
    (void)m3_unit_add_edge(&bF, LV_UNIT_EDGE_ORCHESTRATES, "m3v.h", 1u, 1u, 1u, rH.content_hash);
    (void)m3_unit_add_edge(&bF, LV_UNIT_EDGE_ORCHESTRATES, "m3v.check", 1u, 1u, 2u, rC.content_hash);
    (void)m3_unit_add_edge(&bF, LV_UNIT_EDGE_ORCHESTRATES, "m3v.w", 1u, 1u, 3u, rW.content_hash);
    (void)m3_unit_add_edge(&bF, LV_UNIT_EDGE_REFERENCES, "m3v.l", 1u, 1u, 0u, rL.content_hash);
    err = reg(&bF, &rF, &diag);
    rs = diag.reason;
    m3_check(&ctx, "flow_f_root_registered_atomic0_root_face1_orders_preserved",
             err == LV_OK && rF.atomic == 0u && rF.root_face_id == 1u &&
             rF.orchestrates_count == 3u && rF.reference_count == 1u &&
             rF.edge_count == 4u && rF.content_hash == m3_um_content_hash(&bF.decl),
             "err=%u (%s) reason=%d atomic=%u root=%u orch=%u ref=%u edges=%u detail=%s",
             err, lvmps_err_name(err), (int)rs, rF.atomic, rF.root_face_id,
             rF.orchestrates_count, rF.reference_count, rF.edge_count,
             diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);

    /* analyze graph: A.4 layers, reachable hash independently recomputed */
    memset(rows, 0, sizeof(rows));
    err = analyze_all(rows, 256u, &n, &rep, &diag);
    m3_check(&ctx, "analyze_a4_graph_ok_with_limitations_flags",
             err == LV_OK && rep.result == LV_OK && rep.cycle_count == 0u &&
             rep.max_layer == 1u &&
             (rep.flags & LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED) != 0u &&
             (rep.flags & LV_UNIT_ANALYSIS_FLAG_LAYER_STRUCTURAL_ONLY) != 0u &&
             (rep.flags & LV_UNIT_ANALYSIS_FLAG_FACE_BEHAVIOR_NOT_PROVEN) != 0u &&
             n == 6u,
             "err=%u result=%u n=%zu max_layer=%llu flags=0x%x", err, rep.result, n,
             (unsigned long long)rep.max_layer, rep.flags);
    if (err != LV_OK) return m3_finish(&ctx);
    {
        const lv_unit_analysis_row *rh = find_row(rows, n, "m3v.h", 1u);
        const lv_unit_analysis_row *rc = find_row(rows, n, "m3v.check", 1u);
        const lv_unit_analysis_row *rw = find_row(rows, n, "m3v.w", 1u);
        const lv_unit_analysis_row *rl = find_row(rows, n, "m3v.l", 1u);
        const lv_unit_analysis_row *rp = find_row(rows, n, "m3v.p", 1u);
        const lv_unit_analysis_row *rf = find_row(rows, n, "m3v.f", 1u);
        m3_reach_entry reach[4];
        reach[0].unit_id = "m3v.h"; reach[0].unit_version = 1u; reach[0].content_hash = rH.content_hash;
        reach[1].unit_id = "m3v.check"; reach[1].unit_version = 1u; reach[1].content_hash = rC.content_hash;
        reach[2].unit_id = "m3v.w"; reach[2].unit_version = 1u; reach[2].content_hash = rW.content_hash;
        reach[3].unit_id = "m3v.l"; reach[3].unit_version = 1u; reach[3].content_hash = rL.content_hash;
        uint64_t want_reach = m3_um_reachable_hash(reach, 4u);
        m3_check(&ctx, "a4_atomic_units_layer0_atomic1",
                 rh != NULL && rh->layer == 0u && rh->atomic == 1u && rh->root_face_id == 0u &&
                 rc != NULL && rc->layer == 0u && rc->atomic == 1u &&
                 rw != NULL && rw->layer == 0u && rw->atomic == 1u &&
                 rl != NULL && rl->layer == 0u && rl->atomic == 1u &&
                 rp != NULL && rp->layer == 0u && rp->atomic == 1u,
                 "h=%d c=%d w=%d l=%d p=%d", rh != NULL, rc != NULL, rw != NULL,
                 rl != NULL, rp != NULL);
        m3_check(&ctx, "a4_flow_f_layer1_nonatomic_reachable_hash_matches_independent_model",
                 rf != NULL && rf->layer == 1u && rf->atomic == 0u && rf->root_face_id == 1u &&
                 rf->reachable_count == 4u && rf->reachable_hash == want_reach &&
                 rf->orchestrates_count == 3u && rf->reference_count == 1u,
                 "f=%d layer=%d atomic=%d reach=%llu hash=%llx want=%llx", rf != NULL,
                 rf ? (int)rf->layer : -1, rf ? (int)rf->atomic : -1,
                 rf ? (unsigned long long)rf->reachable_count : 0ull,
                 rf ? (unsigned long long)rf->reachable_hash : 0ull,
                 (unsigned long long)want_reach);
    }

    /* ---- H adds read-only reference H->P (new version H2): layer changes, atomic stays ---- */
    m3_unit_init(&bH2, M3_FX_REALM, "m3v.h", 2u);
    (void)m3_unit_add_face(&bH2, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 1u,
                           "hash", "hash(bytes)->u64");
    (void)m3_unit_add_entry(&bH2, 1u, LV_UNIT_ENTRY_ATOMIC);
    (void)m3_unit_add_edge(&bH2, LV_UNIT_EDGE_REFERENCES, "m3v.p", 1u, 1u, 0u, rP.content_hash);
    err = reg(&bH2, &rH2, &diag);
    m3_check(&ctx, "h2_with_readonly_ref_registered_new_content_hash",
             err == LV_OK && rH2.content_hash == m3_um_content_hash(&bH2.decl) &&
             rH2.content_hash != rH.content_hash && rH2.atomic == 1u,
             "err=%u hash=%llx h1=%llx", err, (unsigned long long)rH2.content_hash,
             (unsigned long long)rH.content_hash);
    if (err != LV_OK) return m3_finish(&ctx);
    /* F2 references H2/Check/W with same orders and L */
    m3_unit_init(&bF2, M3_FX_REALM, "m3v.f", 2u);
    (void)m3_unit_add_face(&bF2, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u,
                           "run", "run(bytes)->bytes");
    (void)m3_unit_add_face(&bF2, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_CONTROL, 0u,
                           "status", "status()->u32");
    (void)m3_unit_add_entry(&bF2, 1u, LV_UNIT_ENTRY_ROOT);
    (void)m3_unit_add_entry(&bF2, 2u, LV_UNIT_ENTRY_AUX);
    (void)m3_unit_add_edge(&bF2, LV_UNIT_EDGE_ORCHESTRATES, "m3v.h", 2u, 1u, 1u, rH2.content_hash);
    (void)m3_unit_add_edge(&bF2, LV_UNIT_EDGE_ORCHESTRATES, "m3v.check", 1u, 1u, 2u, rC.content_hash);
    (void)m3_unit_add_edge(&bF2, LV_UNIT_EDGE_ORCHESTRATES, "m3v.w", 1u, 1u, 3u, rW.content_hash);
    (void)m3_unit_add_edge(&bF2, LV_UNIT_EDGE_REFERENCES, "m3v.l", 1u, 1u, 0u, rL.content_hash);
    err = reg(&bF2, &rF2, &diag);
    m3_check(&ctx, "f2_registered_with_same_work_orders", err == LV_OK &&
             rF2.orchestrates_count == 3u && rF2.atomic == 0u && rF2.root_face_id == 1u,
             "err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);
    {
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        /* analyze filter F2 -> rows for F2 + reachable set */
        memset(rows, 0, sizeof(rows));
        err = analyze_one("m3v.f", 2u, rows, 256u, &n, &rep, &diag);
        const lv_unit_analysis_row *rh2 = find_row(rows, n, "m3v.h", 2u);
        const lv_unit_analysis_row *rf2 = find_row(rows, n, "m3v.f", 2u);
        const lv_unit_analysis_row *rh1 = find_row(rows, n, "m3v.h", 1u);
        m3_check(&ctx, "h2_layer1_still_atomic_and_f2_layer2_still_nonatomic",
                 err == LV_OK && rh2 != NULL && rh2->layer == 1u && rh2->atomic == 1u &&
                 rh2->root_face_id == 0u && rf2 != NULL && rf2->layer == 2u &&
                 rf2->atomic == 0u && rf2->root_face_id == 1u &&
                 rh1 == NULL,
                 "err=%u h2=%d layer=%d atomic=%d f2=%d layer=%d atomic=%d",
                 err, rh2 != NULL, rh2 ? (int)rh2->layer : -1, rh2 ? (int)rh2->atomic : -1,
                 rf2 != NULL, rf2 ? (int)rf2->layer : -1, rf2 ? (int)rf2->atomic : -1);
        /* reachable set includes P through H2: 5 units */
        m3_check(&ctx, "f2_reachable_set_includes_p_transitively",
                 rf2 != NULL && rf2->reachable_count == 5u && rep.max_layer == 2u &&
                 rep.max_reachable == 5u,
                 "reach=%llu max_layer=%llu max_reach=%llu",
                 rf2 ? (unsigned long long)rf2->reachable_count : 0ull,
                 (unsigned long long)rep.max_layer,
                 (unsigned long long)rep.max_reachable);
        /* sorted rows by (unit_id, unit_version) */
        int sorted = 1;
        for (size_t i = 1; i < n; i++) {
            int c = strcmp(rows[i - 1].unit_id, rows[i].unit_id);
            if (c > 0 || (c == 0 && rows[i - 1].unit_version > rows[i].unit_version)) sorted = 0;
        }
        m3_check(&ctx, "analysis_rows_sorted_by_unit_id_version", sorted && n >= 6u,
                 "n=%zu sorted=%d", n, sorted);
        /* step order unchanged by layer change: F2 ORCHESTRATES orders are 1,2,3 */
        {
            lv_unit_key kf;
            memset(&kf, 0, sizeof(kf));
            kf.struct_size = (uint32_t)sizeof(kf);
            kf.unit_id = "m3v.f"; kf.unit_version = 2u;
            memset(&rtmp, 0, sizeof(rtmp));
            lv_err e2 = g_svc.unit->get_unit(g_svc.unit->ctx, &kf, &rtmp, &diag);
            int orders_ok = 0;
            if (e2 == LV_OK && rtmp.edges != NULL) {
                for (uint32_t i = 0; i < rtmp.edge_count; i++) {
                    const lv_unit_edge *e = &rtmp.edges[i];
                    if (e->kind == LV_UNIT_EDGE_ORCHESTRATES &&
                        ((strcmp(e->target_unit_id, "m3v.h") == 0 && e->order == 1u) ||
                         (strcmp(e->target_unit_id, "m3v.check") == 0 && e->order == 2u) ||
                         (strcmp(e->target_unit_id, "m3v.w") == 0 && e->order == 3u))) {
                        orders_ok++;
                    }
                }
            }
            m3_check(&ctx, "f2_work_order_unchanged_despite_layer_change",
                     e2 == LV_OK && orders_ok == 3, "e2=%u orders_ok=%d", e2, orders_ok);
        }
    }

    /* ---- remove H->P (new version H3/F3): layers recomputed, old retained ---- */
    atom_init(&bH3, "m3v.h", 3u, 1u, "hash");
    err = reg(&bH3, &rH3, &diag);
    if (err == LV_OK) {
        m3_unit_init(&bF3, M3_FX_REALM, "m3v.f", 3u);
        (void)m3_unit_add_face(&bF3, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u,
                               "run", "run(bytes)->bytes");
        (void)m3_unit_add_face(&bF3, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_CONTROL, 0u,
                               "status", "status()->u32");
        (void)m3_unit_add_entry(&bF3, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_entry(&bF3, 2u, LV_UNIT_ENTRY_AUX);
        (void)m3_unit_add_edge(&bF3, LV_UNIT_EDGE_ORCHESTRATES, "m3v.h", 3u, 1u, 1u, rH3.content_hash);
        (void)m3_unit_add_edge(&bF3, LV_UNIT_EDGE_ORCHESTRATES, "m3v.check", 1u, 1u, 2u, rC.content_hash);
        (void)m3_unit_add_edge(&bF3, LV_UNIT_EDGE_ORCHESTRATES, "m3v.w", 1u, 1u, 3u, rW.content_hash);
        (void)m3_unit_add_edge(&bF3, LV_UNIT_EDGE_REFERENCES, "m3v.l", 1u, 1u, 0u, rL.content_hash);
        err = reg(&bF3, &rF3, &diag);
    }
    m3_check(&ctx, "h3_without_ref_and_f3_registered", err == LV_OK, "err=%u", err);
    {
        lv_unit_key k;
        memset(&k, 0, sizeof(k));
        k.struct_size = (uint32_t)sizeof(k);
        k.unit_id = "m3v.h"; k.unit_version = 3u;
        memset(&rtmp, 0, sizeof(rtmp));
        lv_err e1 = g_svc.unit->get_unit(g_svc.unit->ctx, &k, &rtmp, &diag);
        int h3ok = (e1 == LV_OK && rtmp.layer == 0u && rtmp.atomic == 1u);
        memset(&rtmp, 0, sizeof(rtmp));
        k.unit_id = "m3v.f"; k.unit_version = 3u;
        lv_err e2 = g_svc.unit->get_unit(g_svc.unit->ctx, &k, &rtmp, &diag);
        int f3ok = (e2 == LV_OK && rtmp.layer == 1u && rtmp.atomic == 0u);
        memset(&rtmp, 0, sizeof(rtmp));
        k.unit_id = "m3v.h"; k.unit_version = 2u;
        lv_err e3 = g_svc.unit->get_unit(g_svc.unit->ctx, &k, &rtmp, &diag);
        int h2ok = (e3 == LV_OK && rtmp.layer == 1u && rtmp.atomic == 1u);
        memset(&rtmp, 0, sizeof(rtmp));
        k.unit_id = "m3v.f"; k.unit_version = 2u;
        lv_err e4 = g_svc.unit->get_unit(g_svc.unit->ctx, &k, &rtmp, &diag);
        int f2ok = (e4 == LV_OK && rtmp.layer == 2u && rtmp.atomic == 0u);
        m3_check(&ctx, "removing_readonly_ref_restores_h0_f1_old_versions_retained",
                 h3ok && f3ok && h2ok && f2ok,
                 "h3ok=%d f3ok=%d h2ok=%d f2ok=%d e=%u/%u/%u/%u", h3ok, f3ok, h2ok, f2ok,
                 e1, e2, e3, e4);
    }

    /* ---- independent content hash for reordered faces/entries/edges ---- */
    {
        m3_unit_buf x, y;
        lv_unit_record rx, ry;
        atom_init(&x, "m3v.order", 1u, 9u, "op");
        /* x has face 1; build y with same canonical content but entries/edges insertion
         * order different (single face: add two faces in reverse order) */
        m3_unit_init(&x, M3_FX_REALM, "m3v.order", 1u);
        (void)m3_unit_add_face(&x, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 9u, "op", "op(bytes)->u64");
        (void)m3_unit_add_face(&x, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_CONTROL, 0u, "q", "q()->u32");
        (void)m3_unit_add_entry(&x, 1u, LV_UNIT_ENTRY_ATOMIC);
        m3_unit_finalize(&x);
        m3_unit_init(&y, M3_FX_REALM, "m3v.order", 1u);
        (void)m3_unit_add_face(&y, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_CONTROL, 0u, "q", "q()->u32");
        (void)m3_unit_add_face(&y, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 9u, "op", "op(bytes)->u64");
        (void)m3_unit_add_entry(&y, 1u, LV_UNIT_ENTRY_ATOMIC);
        m3_unit_finalize(&y);
        uint64_t hx = m3_um_content_hash(&x.decl), hy = m3_um_content_hash(&y.decl);
        lv_err e1 = reg(&x, &rx, &diag);
        lv_err e2 = reg(&y, &ry, &diag);
        m3_check(&ctx, "reordered_faces_same_independent_content_hash_idempotent",
                 e1 == LV_OK && e2 == LV_OK && hx == hy && rx.content_hash == hx &&
                 ry.content_hash == hx,
                 "e1=%u e2=%u hx=%llx hy=%llx", e1, e2, (unsigned long long)hx,
                 (unsigned long long)hy);
    }

    /* ---- structural negatives ---- */
    {
        m3_unit_buf b;
        /* root missing: ORCHESTRATES edges, only ATOMIC entry */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.rootmiss", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 11u, "d", "d()->u32");
        (void)m3_unit_add_face(&b, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "r", "r()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_ORCHESTRATES, "m3v.h", 1u, 1u, 1u, rH.content_hash);
        (void)register_and_check_reject(&b, "unit.root_missing", "row_missing_rejected", &ctx);

        /* root duplicate */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.rootdup", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "r", "r()->u32");
        (void)m3_unit_add_face(&b, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "r2", "r2()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_entry(&b, 2u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_ORCHESTRATES, "m3v.h", 1u, 1u, 1u, rH.content_hash);
        (void)register_and_check_reject(&b, "unit.root_duplicate", "root_duplicate_rejected", &ctx);

        /* root empty: ROOT entry but no ORCHESTRATES step */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.rootempty", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "r", "r()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ROOT);
        (void)register_and_check_reject(&b, "unit.root_empty", "root_empty_rejected", &ctx);

        /* root on DOMAIN face */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.rootdomain", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 12u, "d", "d()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_ORCHESTRATES, "m3v.h", 1u, 1u, 1u, rH.content_hash);
        (void)register_and_check_reject(&b, "unit.root_domain", "root_on_domain_face_rejected", &ctx);

        /* atomic without ATOMIC entry (only AUX) */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.noatomic", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_CONTROL, 0u, "q", "q()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_AUX);
        (void)register_and_check_reject(&b, "unit.atomic_entry", "atomic_unit_without_atomic_entry_rejected", &ctx);

        /* two ATOMIC entries */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.twoatomic", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 13u, "d1", "d1()->u32");
        (void)m3_unit_add_face(&b, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 14u, "d2", "d2()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_entry(&b, 2u, LV_UNIT_ENTRY_ATOMIC);
        (void)register_and_check_reject(&b, "unit.atomic_entry", "two_atomic_entries_rejected", &ctx);

        /* AUX on DOMAIN face */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.auxdom", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 15u, "d", "d()->u32");
        (void)m3_unit_add_face(&b, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_CONTROL, 0u, "q", "q()->u32");
        (void)m3_unit_add_face(&b, 3u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "r", "r()->u32");
        (void)m3_unit_add_entry(&b, 3u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_AUX); /* AUX bound to DOMAIN face */
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_ORCHESTRATES, "m3v.h", 1u, 1u, 1u, rH.content_hash);
        (void)register_and_check_reject(&b, "unit.entry", "aux_on_non_control_face_rejected", &ctx);

        /* hidden second orchestration face not bound ROOT */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.hiddenorch", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "r", "r()->u32");
        (void)m3_unit_add_face(&b, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "r2", "r2()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_ORCHESTRATES, "m3v.h", 1u, 1u, 1u, rH.content_hash);
        (void)register_and_check_reject(&b, "unit.entry", "unbound_orchestration_face_rejected", &ctx);

        /* DOMAIN rule 0 */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.rule0", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 0u, "d", "d()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)register_and_check_reject(&b, "unit.rule", "domain_rule_zero_rejected", &ctx);

        /* duplicate DOMAIN rule within unit */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.ruledup", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 16u, "d1", "d1()->u32");
        (void)m3_unit_add_face(&b, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 16u, "d2", "d2()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)register_and_check_reject(&b, "unit.rule", "duplicate_domain_rule_id_rejected", &ctx);

        /* ORCHESTRATES order 0 / REFERENCES order non-zero / duplicate order */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.order0", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "r", "r()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_ORCHESTRATES, "m3v.h", 1u, 1u, 0u, rH.content_hash);
        (void)register_and_check_reject(&b, "unit.edge_order", "orchestrates_order_zero_rejected", &ctx);

        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.reforder", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 17u, "d", "d()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_REFERENCES, "m3v.p", 1u, 1u, 3u, rP.content_hash);
        (void)register_and_check_reject(&b, "unit.edge_order", "references_nonzero_order_rejected", &ctx);

        /* duplicate face id / bad face kind */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.face", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 18u, "d", "d()->u32");
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 19u, "d2", "d2()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)register_and_check_reject(&b, "unit.face", "duplicate_face_id_rejected", &ctx);

        /* edge target face missing in H (H has only face 1) */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.missingface", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "r", "r()->u32");
        (void)m3_unit_add_face(&b, 2u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 20u, "d", "d()->u32");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_ORCHESTRATES, "m3v.h", 1u, 9u, 1u, rH.content_hash);
        (void)register_and_check_reject(&b, "unit.face", "edge_target_missing_face_rejected", &ctx);

        /* unknown target unit */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.unknowntarget", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 21u, "d", "d()->u64");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_REFERENCES, "m3v.nosuch", 1u, 1u, 0u, 0u);
        (void)register_and_check_reject(&b, "unit.unknown_target", "edge_unknown_target_rejected", &ctx);

        /* content pin mismatch */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.pin", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 22u, "d", "d()->u64");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_REFERENCES, "m3v.h", 1u, 1u, 0u, 0xBADBADull);
        (void)register_and_check_reject(&b, "unit.edge", "edge_content_pin_mismatch_rejected", &ctx);
    }

    /* private face reference + CONTROL reference */
    {
        m3_unit_buf priv;
        lv_unit_record rpriv;
        m3_unit_init(&priv, M3_FX_REALM, "m3v.priv", 1u);
        (void)m3_unit_add_face(&priv, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 30u, "pub", "pub()->u64");
        (void)m3_unit_add_face(&priv, 2u, LV_UNIT_FACE_PRIVATE, LV_UNIT_FACE_DOMAIN, 31u, "hidden", "hidden()->u64");
        (void)m3_unit_add_entry(&priv, 1u, LV_UNIT_ENTRY_ATOMIC);
        err = reg(&priv, &rpriv, &diag);
        m3_check(&ctx, "unit_with_private_face_registered", err == LV_OK, "err=%u", err);
        if (err == LV_OK) {
            m3_unit_buf b;
            m3_unit_init(&b, M3_FX_REALM, "m3v.bad.privref", 1u);
            (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 32u, "d", "d()->u64");
            (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
            (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_REFERENCES, "m3v.priv", 1u, 2u, 0u, rpriv.content_hash);
            (void)register_and_check_reject(&b, "unit.private_face", "private_face_reference_rejected", &ctx);

            m3_unit_init(&b, M3_FX_REALM, "m3v.bad.ctrlref", 1u);
            (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 33u, "d", "d()->u64");
            (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
            (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_REFERENCES, "m3v.f", 1u, 2u, 0u, rF.content_hash);
            (void)register_and_check_reject(&b, "unit.face_kind", "control_face_reference_rejected", &ctx);
        }
    }

    /* ---- root may not orchestrate two direct steps with same rule_id ---- */
    {
        m3_unit_buf ra, rb, fl;
        lv_unit_record rra, rrb;
        atom_init(&ra, "m3v.ra", 1u, 77u, "ra");
        atom_init(&rb, "m3v.rb", 1u, 77u, "rb");
        m3_check(&ctx, "same_rule_units_registered",
                 reg(&ra, &rra, &diag) == LV_OK && reg(&rb, &rrb, &diag) == LV_OK, "err=%u", err);
        m3_unit_init(&fl, M3_FX_REALM, "m3v.bad.duprule", 1u);
        (void)m3_unit_add_face(&fl, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_ORCHESTRATION, 0u, "r", "r()->u32");
        (void)m3_unit_add_entry(&fl, 1u, LV_UNIT_ENTRY_ROOT);
        (void)m3_unit_add_edge(&fl, LV_UNIT_EDGE_ORCHESTRATES, "m3v.ra", 1u, 1u, 1u, rra.content_hash);
        (void)m3_unit_add_edge(&fl, LV_UNIT_EDGE_ORCHESTRATES, "m3v.rb", 1u, 1u, 2u, rrb.content_hash);
        (void)register_and_check_reject(&fl, "unit.rule", "root_duplicate_step_rule_rejected", &ctx);
    }

    /* ---- self-reference and cross-unit cycle ---- */
    {
        m3_unit_buf b;
        m3_unit_init(&b, M3_FX_REALM, "m3v.self", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 40u, "d", "d()->u64");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&b, LV_UNIT_EDGE_REFERENCES, "m3v.self", 1u, 1u, 0u, 0u);
        (void)register_and_check_reject(&b, "unit.cycle", "self_reference_cycle_rejected", &ctx);
    }
    {
        m3_unit_buf ba, bb;
        lv_unit_record rba, rbb;
        m3_unit_init(&ba, M3_FX_REALM, "m3v.cyc.a", 1u);
        (void)m3_unit_add_face(&ba, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 41u, "d", "d()->u64");
        (void)m3_unit_add_entry(&ba, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&ba, LV_UNIT_EDGE_REFERENCES, "m3v.cyc.b", 1u, 1u, 0u, 0u);
        m3_unit_init(&bb, M3_FX_REALM, "m3v.cyc.b", 1u);
        (void)m3_unit_add_face(&bb, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 42u, "d", "d()->u64");
        (void)m3_unit_add_entry(&bb, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&bb, LV_UNIT_EDGE_REFERENCES, "m3v.cyc.a", 1u, 1u, 0u, 0u);
        lv_err e1 = reg(&ba, &rba, &diag);
        lv_err e2 = reg(&bb, &rbb, &diag);
        m3_check(&ctx, "cycle_units_registered_locally", e1 == LV_OK && e2 == LV_OK,
                 "e1=%u e2=%u", e1, e2);
        if (e1 == LV_OK && e2 == LV_OK) {
            memset(rows, 0, sizeof(rows));
            err = analyze_one("m3v.cyc.a", 1u, rows, 256u, &n, &rep, &diag);
            rs = diag.reason;
            m3_check(&ctx, "cross_unit_cycle_detected_before_layers",
                     rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_NONE) &&
                     tok(&diag, "unit.cycle") && rep.cycle_count > 0u &&
                     rep.failed_unit_id != NULL,
                     "err=%u (%s) reason=%d detail=%s cycles=%llu failed=%s", err,
                     lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "",
                     (unsigned long long)rep.cycle_count,
                     rep.failed_unit_id ? rep.failed_unit_id : "(null)");
        }
    }

    /* ---- expected_reachable_hash: matching passes, mismatch rejected ---- */
    {
        m3_reach_entry re[1];
        m3_unit_buf good, bad;
        lv_unit_record rg;
        re[0].unit_id = "m3v.h"; re[0].unit_version = 1u; re[0].content_hash = rH.content_hash;
        uint64_t rh = m3_um_reachable_hash(re, 1u);
        m3_unit_init(&good, M3_FX_REALM, "m3v.reach.good", 1u);
        (void)m3_unit_add_face(&good, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 50u, "d", "d()->u64");
        (void)m3_unit_add_entry(&good, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&good, LV_UNIT_EDGE_REFERENCES, "m3v.h", 1u, 1u, 0u, rH.content_hash);
        good.decl.expected_reachable_hash = rh;
        m3_unit_finalize(&good);
        lv_err e1 = reg(&good, &rg, &diag);
        lv_unit_analysis_row rr[8];
        size_t rn = 0;
        lv_unit_analysis_report rep2;
        lv_err e2 = (e1 == LV_OK) ? analyze_one("m3v.reach.good", 1u, rr, 8u, &rn, &rep2, &diag) : e1;
        m3_check(&ctx, "expected_reachable_hash_correct_passes",
                 e1 == LV_OK && e2 == LV_OK && rg.content_hash == m3_um_content_hash(&good.decl),
                 "e1=%u e2=%u", e1, e2);
        m3_unit_init(&bad, M3_FX_REALM, "m3v.reach.bad", 1u);
        (void)m3_unit_add_face(&bad, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 51u, "d", "d()->u64");
        (void)m3_unit_add_entry(&bad, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)m3_unit_add_edge(&bad, LV_UNIT_EDGE_REFERENCES, "m3v.h", 1u, 1u, 0u, rH.content_hash);
        bad.decl.expected_reachable_hash = rh ^ 0x5555ull;
        (void)register_and_check_reject(&bad, "unit.reachable", "expected_reachable_hash_mismatch_rejected", &ctx);
    }

    /* ---- depth: chain max layer 64 legal; 65 rejected; cycle preferred over depth ---- */
    {
        static m3_unit_buf chain[66];
        static lv_unit_record recs[66];
        static char names[66][16];
        static char sigbuf[66][32];
        int ok = 1;
        for (int i = 0; i < 66; i++) {
            (void)snprintf(names[i], sizeof(names[i]), "m3v.chain.%02d", i);
            (void)snprintf(sigbuf[i], sizeof(sigbuf[i]), "c%d()->u64", i);
            m3_unit_init(&chain[i], M3_FX_REALM, names[i], 1u);
            (void)m3_unit_add_face(&chain[i], 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN,
                                    100u + (uint64_t)i, names[i], sigbuf[i]);
            (void)m3_unit_add_entry(&chain[i], 1u, LV_UNIT_ENTRY_ATOMIC);
            if (i > 0) {
                (void)m3_unit_add_edge(&chain[i], LV_UNIT_EDGE_REFERENCES, names[i - 1], 1u,
                                       1u, 0u, 0u);
            }
            m3_unit_finalize(&chain[i]);
            lv_diag d;
            memset(&d, 0, sizeof(d));
            memset(&recs[i], 0, sizeof(recs[i]));
            lv_err e = g_svc.unit->register_unit(g_svc.unit->ctx, &chain[i].decl, &recs[i], &d);
            if (e != LV_OK) { ok = 0; break; }
        }
        m3_check(&ctx, "chain_66_units_registered", ok == 1, "ok=%d", ok);
        if (ok) {
            /* chain.64 has layer 64 (u0..u64 = 65 units) */
            static lv_unit_analysis_row rr[140];
            size_t rn = 0;
            lv_unit_analysis_report rp;
            lv_err e = analyze_one("m3v.chain.64", 1u, rr, 140u, &rn, &rp, &diag);
            int layer64 = -1;
            const lv_unit_analysis_row *row64 = find_row(rr, rn, "m3v.chain.64", 1u);
            if (row64 != NULL) layer64 = (int)row64->layer;
            m3_check(&ctx, "chain_layer_64_is_legal",
                     e == LV_OK && layer64 == 64, "e=%u (%s) layer=%d rows=%zu", e,
                     lvmps_err_name(e), layer64, rn);
            /* chain.65 has layer 65 > MAX_LAYER 64 -> depth error */
            memset(rr, 0, sizeof(rr));
            rn = 0;
            e = analyze_one("m3v.chain.65", 1u, rr, 140u, &rn, &rp, &diag);
            lv_reason rs2 = diag.reason;
            m3_check(&ctx, "chain_layer_65_exceeds_max_depth_rejected",
                     rej(e, rs2, LV_E_DEPTH_EXCEEDED, LV_REASON_DEPTH_EXCEEDED) &&
                     tok(&diag, "unit.depth"),
                     "e=%u (%s) reason=%d detail=%s", e, lvmps_err_name(e), (int)rs2,
                     diag.detail ? diag.detail : "");
        }
    }

    /* ---- immutability / duplicate / unknown / list / malformed ---- */
    {
        m3_unit_buf b;
        lv_unit_record r1, r2;
        /* same key same content idempotent */
        atom_init(&b, "m3v.h", 1u, 1u, "hash"); /* identical to bH? bH registered with same face/sig/entry */
        err = reg(&b, &r1, &diag);
        m3_check(&ctx, "same_unit_key_same_content_idempotent",
                 err == LV_OK && r1.content_hash == rH.content_hash, "err=%u hash=%llx",
                 err, (unsigned long long)r1.content_hash);
        /* same key different content -> duplicate */
        atom_init(&b, "m3v.h", 1u, 99u, "hash");
        (void)register_and_check_reject(&b, "unit.duplicate", "same_unit_key_different_content_rejected", &ctx);
        /* unknown get */
        {
            lv_unit_key k;
            memset(&k, 0, sizeof(k));
            k.struct_size = (uint32_t)sizeof(k);
            k.unit_id = "m3v.nosuch"; k.unit_version = 1u;
            memset(&r2, 0, sizeof(r2));
            err = g_svc.unit->get_unit(g_svc.unit->ctx, &k, &r2, &diag);
            rs = diag.reason;
            m3_check(&ctx, "get_unknown_unit_rejected",
                     rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) &&
                     tok(&diag, "unit.unknown"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
        /* list_units: layer_valid=0 and short buffer convention */
        {
            lv_unit_record lrows[128];
            size_t cnt = 0;
            memset(lrows, 0, sizeof(lrows));
            err = g_svc.unit->list_units(g_svc.unit->ctx, M3_FX_REALM, lrows, 128u, &cnt, &diag);
            int lv0 = 1;
            for (size_t i = 0; i < cnt && i < 128u && err == LV_OK; i++) {
                if (lrows[i].struct_size != (uint32_t)sizeof(lrows[i]) ||
                    lrows[i].layer_valid != 0u || lrows[i].layer != 0u) lv0 = 0;
            }
            m3_check(&ctx, "list_units_reports_total_and_leaves_layer_unset",
                     err == LV_OK && cnt >= 10u && lv0 == 1, "err=%u cnt=%zu lv0=%d", err, cnt, lv0);
            memset(lrows, 0, sizeof(lrows));
            size_t cnt2 = 0;
            err = g_svc.unit->list_units(g_svc.unit->ctx, M3_FX_REALM, lrows, 2u, &cnt2, &diag);
            m3_check(&ctx, "list_units_short_buffer_arena_full_with_total",
                     err == LV_E_ARENA_FULL && cnt2 == cnt, "err=%u cnt=%zu total=%zu", err,
                     cnt2, cnt);
        }
        /* malformed: no faces / duplicate name / entry unknown face / bad signature */
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.nofaces", 1u);
        (void)register_and_check_reject(&b, "unit.args", "unit_without_faces_rejected", &ctx);
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.entryface", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 60u, "d", "d()->u64");
        (void)m3_unit_add_entry(&b, 5u, LV_UNIT_ENTRY_ATOMIC);
        (void)register_and_check_reject(&b, "unit.entry", "entry_referencing_missing_face_rejected", &ctx);
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.priventry", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PRIVATE, LV_UNIT_FACE_DOMAIN, 61u, "d", "d()->u64");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)register_and_check_reject(&b, "unit.entry", "private_face_as_entry_rejected", &ctx);
        m3_unit_init(&b, M3_FX_REALM, "m3v.bad.emptysig", 1u);
        (void)m3_unit_add_face(&b, 1u, LV_UNIT_FACE_PUBLIC, LV_UNIT_FACE_DOMAIN, 62u, "d", "");
        (void)m3_unit_add_entry(&b, 1u, LV_UNIT_ENTRY_ATOMIC);
        (void)register_and_check_reject(&b, "unit.args", "empty_signature_rejected", &ctx);
    }

    /* ---- layer is structural only: no priority/version/domain consumption ---- */
    {
        /* behavioral observation through public records: F (layer1) and F2 (layer2) have
         * identical root face/rule, identical step orders and same atomic role; only
         * layer/reachable differ. Realm identity/version are separate fields and match
         * neither layer nor priority. */
        lv_unit_key k1, k2;
        lv_unit_record f1r, f2r;
        memset(&k1, 0, sizeof(k1)); k1.struct_size = (uint32_t)sizeof(k1);
        k1.unit_id = "m3v.f"; k1.unit_version = 1u;
        memset(&k2, 0, sizeof(k2)); k2.struct_size = (uint32_t)sizeof(k2);
        k2.unit_id = "m3v.f"; k2.unit_version = 2u;
        memset(&f1r, 0, sizeof(f1r));
        memset(&f2r, 0, sizeof(f2r));
        lv_err e1 = g_svc.unit->get_unit(g_svc.unit->ctx, &k1, &f1r, &diag);
        lv_err e2 = g_svc.unit->get_unit(g_svc.unit->ctx, &k2, &f2r, &diag);
        m3_check(&ctx, "layer_not_priority_structural_roles_and_orders_invariant",
                 e1 == LV_OK && e2 == LV_OK && f1r.layer == 1u && f2r.layer == 2u &&
                 f1r.atomic == f2r.atomic && f1r.root_face_id == f2r.root_face_id &&
                 f1r.atomic == 0u && f1r.root_face_id == 1u &&
                 f1r.orchestrates_count == f2r.orchestrates_count &&
                 f1r.realm == f2r.realm &&
                 f1r.faces[0].rule_id == 0u && f2r.faces[0].rule_id == 0u &&
                 f1r.faces[0].kind == LV_UNIT_FACE_ORCHESTRATION &&
                 f2r.faces[0].kind == LV_UNIT_FACE_ORCHESTRATION,
                 "e1=%u e2=%u layer=%u/%u atomic=%u/%u root=%u/%u orch=%u/%u", e1, e2,
                 f1r.layer, f2r.layer, f1r.atomic, f2r.atomic, f1r.root_face_id,
                 f2r.root_face_id, f1r.orchestrates_count, f2r.orchestrates_count);
        /* H1 vs H2: layer changed 0->1, atomic/role/face-kind unchanged */
        memset(&k1, 0, sizeof(k1)); k1.struct_size = (uint32_t)sizeof(k1);
        k1.unit_id = "m3v.h"; k1.unit_version = 1u;
        memset(&k2, 0, sizeof(k2)); k2.struct_size = (uint32_t)sizeof(k2);
        k2.unit_id = "m3v.h"; k2.unit_version = 2u;
        memset(&f1r, 0, sizeof(f1r));
        memset(&f2r, 0, sizeof(f2r));
        e1 = g_svc.unit->get_unit(g_svc.unit->ctx, &k1, &f1r, &diag);
        e2 = g_svc.unit->get_unit(g_svc.unit->ctx, &k2, &f2r, &diag);
        m3_check(&ctx, "layer_changed_atomic_role_unchanged_h1_vs_h2",
                 e1 == LV_OK && e2 == LV_OK && f1r.layer == 0u && f2r.layer == 1u &&
                 f1r.atomic == 1u && f2r.atomic == 1u &&
                 f1r.root_face_id == 0u && f2r.root_face_id == 0u &&
                 f1r.entry_count == f2r.entry_count &&
                 f1r.entries[0].role == LV_UNIT_ENTRY_ATOMIC &&
                 f2r.entries[0].role == LV_UNIT_ENTRY_ATOMIC &&
                 f1r.faces[0].kind == LV_UNIT_FACE_DOMAIN &&
                 f2r.faces[0].kind == LV_UNIT_FACE_DOMAIN &&
                 f1r.faces[0].rule_id == f2r.faces[0].rule_id,
                 "e1=%u e2=%u layer=%u/%u atomic=%u/%u", e1, e2, f1r.layer, f2r.layer,
                 f1r.atomic, f2r.atomic);
    }

    /* ---- stats ---- */
    {
        lv_unit_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = g_svc.unit->stats(g_svc.unit->ctx, &st, &diag);
        m3_check(&ctx, "unit_stats_nonzero_and_reject_counters",
                 err == LV_OK && st.units >= 20u && st.atomic_units >= 8u &&
                 st.flow_units >= 2u && st.analyses >= 3u && st.cycle_rejects >= 1u &&
                 st.depth_rejects >= 1u && st.root_rejects >= 3u &&
                 st.atomic_entry_rejects >= 2u && st.face_rejects >= 2u &&
                 st.rule_rejects >= 3u && st.reachable_rejects >= 1u &&
                 st.target_rejects >= 2u && st.duplicate_rejects >= 1u,
                 "err=%u units=%u atomic=%u flow=%u analyses=%llu cycle=%llu depth=%llu root=%llu atom=%llu face=%llu rule=%llu reach=%llu target=%llu dup=%llu",
                 err, st.units, st.atomic_units, st.flow_units,
                 (unsigned long long)st.analyses, (unsigned long long)st.cycle_rejects,
                 (unsigned long long)st.depth_rejects, (unsigned long long)st.root_rejects,
                 (unsigned long long)st.atomic_entry_rejects,
                 (unsigned long long)st.face_rejects, (unsigned long long)st.rule_rejects,
                 (unsigned long long)st.reachable_rejects,
                 (unsigned long long)st.target_rejects,
                 (unsigned long long)st.duplicate_rejects);
    }

    return m3_finish(&ctx);
}

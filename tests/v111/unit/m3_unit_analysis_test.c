/* M3.2 MPS-21 analysis-time tests: target/realm/pin resolution, private and
 * CONTROL target faces, direct-step rule duplication, cross-unit cycles
 * (including cycle-before-depth), layer chain 0..64 and 65 rejection,
 * reachable-set hashing and expected_reachable_hash mismatches, failed_*
 * report fields and old-version pinning.
 */
#include "unit/m3_unit_test_util.h"

#include <stdint.h>
#include <string.h>

static void make_key(lv_unit_key *k, const char *id, uint64_t ver)
{
    memset(k, 0, sizeof(*k));
    k->struct_size = (uint32_t)sizeof(*k);
    k->unit_id = id;
    k->unit_version = ver;
}

static int expect_get_ok(m3u_test *t, m3u_env *e, const char *id,
                         uint64_t ver, uint32_t layer, uint32_t atomic,
                         uint32_t root_face, uint64_t reach_count,
                         const char *name)
{
    lv_unit_record rec;
    lv_err err = m3u_get(e, id, ver, &rec);
    return m3u_check(t, err == LV_OK && rec.layer_valid == 1u &&
                            rec.layer == layer && rec.atomic == atomic &&
                            rec.root_face_id == root_face &&
                            rec.reachable_count == reach_count,
                     name,
                     "err=%s layer=%u(valid=%u) atomic=%u root=%u reach=%llu",
                     lvmps_err_name(err), rec.layer, rec.layer_valid,
                     rec.atomic, rec.root_face_id,
                     (unsigned long long)rec.reachable_count);
}

static int expect_get_fail(m3u_test *t, m3u_env *e, const char *id,
                           uint64_t ver, uint64_t hash, lv_err xerr,
                           lv_reason xreason, const char *xdetail,
                           const char *name)
{
    lv_unit_record rec;
    lv_err err = m3u_get(e, id, ver, &rec);
    return m3u_check(t, err == xerr && e->diag.reason == xreason &&
                            e->diag.detail != NULL &&
                            strcmp(e->diag.detail, xdetail) == 0 &&
                            rec.layer_valid == 0u &&
                            rec.content_hash == hash &&
                            rec.unit_version == ver &&
                            rec.unit_id != NULL && strcmp(rec.unit_id, id) == 0,
                     name, "err=%s(want %s) reason=%s detail=%s valid=%u hash=%llu/%llu",
                     lvmps_err_name(err), lvmps_err_name(xerr),
                     lvmps_reason_name(e->diag.reason),
                     e->diag.detail != NULL ? e->diag.detail : "?",
                     rec.layer_valid, (unsigned long long)rec.content_hash,
                     (unsigned long long)hash);
}

typedef struct m3u_fail_expect {
    lv_err err;
    lv_reason reason;
    const char *detail;
    uint32_t face_id;
    uint32_t edge_index;
    uint64_t unit_count;
    uint64_t edge_count;
    uint64_t cycle_count; /* only meaningful for cycle failures */
} m3u_fail_expect;

/* Analyze the graph containing (id, ver) as the only filter and check the
 * complete failure report plus unchanged caller rows and zero out_row_count. */
static int expect_analyze_fail(m3u_test *t, m3u_env *e, uint64_t realm,
                               const char *id, uint64_t ver, uint64_t hash,
                               const m3u_fail_expect *x, const char *name)
{
    lv_unit_key key;
    lv_unit_analysis_row rows[2];
    lv_unit_analysis_report report;
    size_t rn = 99u;
    lv_err err;
    int ok;
    make_key(&key, id, ver);
    memset(rows, 0, sizeof(rows));
    rows[0].struct_size = 12345u;
    rows[0].layer = 0xDEADu;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    err = m3u_analyze(e, realm, &key, 1u, rows, 2u, &rn, &report);
    ok = err == x->err && e->diag.reason == x->reason &&
         e->diag.detail != NULL && strcmp(e->diag.detail, x->detail) == 0 &&
         rn == 0u && rows[0].struct_size == 12345u &&
         rows[0].layer == 0xDEADu && report.struct_size == (uint32_t)sizeof(report) &&
         report.result == (uint32_t)x->err &&
         report.reason == (uint32_t)x->reason &&
         report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
         report.realm == realm && report.failed_unit_id != NULL &&
         strcmp(report.failed_unit_id, id) == 0 &&
         report.failed_unit_version == ver &&
         report.failed_content_hash == hash &&
         report.failed_face_id == x->face_id &&
         report.failed_edge_index == x->edge_index &&
         report.unit_count == x->unit_count &&
         report.edge_count == x->edge_count &&
         report.cycle_count == x->cycle_count &&
         report.diag.status == (uint32_t)x->err &&
         report.diag.reason == (uint32_t)x->reason &&
         report.diag.detail != NULL &&
         strcmp(report.diag.detail, x->detail) == 0;
    return m3u_check(t, ok, name,
                     "err=%s(want %s) reason=%s detail=%s/%s rn=%zu "
                     "rep{result=%u reason=%u failed=%s/%llu face=%u edge=%u "
                     "units=%llu edges=%llu cycles=%llu flags=%u} want{%s face=%u edge=%u units=%llu edges=%llu}",
                     lvmps_err_name(err), lvmps_err_name(x->err),
                     lvmps_reason_name(e->diag.reason),
                     e->diag.detail != NULL ? e->diag.detail : "?", x->detail,
                     rn, report.result, report.reason,
                     report.failed_unit_id != NULL ? report.failed_unit_id : "?",
                     (unsigned long long)report.failed_unit_version,
                     report.failed_face_id, report.failed_edge_index,
                     (unsigned long long)report.unit_count,
                     (unsigned long long)report.edge_count,
                     (unsigned long long)report.cycle_count, report.flags,
                     x->detail, x->face_id, x->edge_index,
                     (unsigned long long)x->unit_count,
                     (unsigned long long)x->edge_count);
}

static int expect_cycle_fail(m3u_test *t, m3u_env *e, uint64_t realm,
                             const char *id, uint64_t ver, uint64_t hash,
                             uint64_t cycles, const char *failed_id,
                             uint64_t failed_ver, uint64_t failed_hash,
                             uint32_t face_id, uint32_t edge_index,
                             uint64_t units, uint64_t edges, const char *name)
{
    m3u_fail_expect x;
    lv_unit_key key;
    lv_unit_analysis_row rows[2];
    lv_unit_analysis_report report;
    size_t rn = 99u;
    lv_err err;
    int ok;
    make_key(&key, id, ver);
    memset(rows, 0, sizeof(rows));
    rows[0].layer = 0xDEADu;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    err = m3u_analyze(e, realm, &key, 1u, rows, 2u, &rn, &report);
    ok = err == LV_E_OUT_OF_SCOPE &&
         e->diag.reason == LV_REASON_OUT_OF_SCOPE && e->diag.detail != NULL &&
         strcmp(e->diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0 && rn == 0u &&
         rows[0].layer == 0xDEADu &&
         report.result == (uint32_t)LV_E_OUT_OF_SCOPE &&
         report.reason == (uint32_t)LV_REASON_OUT_OF_SCOPE &&
         report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
         report.cycle_count == cycles &&
         report.failed_unit_id != NULL &&
         strcmp(report.failed_unit_id, failed_id) == 0 &&
         report.failed_unit_version == failed_ver &&
         report.failed_content_hash == failed_hash &&
         report.failed_face_id == face_id &&
         report.failed_edge_index == edge_index &&
         report.unit_count == units && report.edge_count == edges &&
         report.diag.detail != NULL &&
         strcmp(report.diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0;
    (void)x;
    (void)hash;
    return m3u_check(t, ok, name,
                     "err=%s detail=%s rn=%zu failed=%s/%llu face=%u edge=%u "
                     "units=%llu edges=%llu cycles=%llu(want %llu fail %s/%llu)",
                     lvmps_err_name(err),
                     e->diag.detail != NULL ? e->diag.detail : "?", rn,
                     report.failed_unit_id != NULL ? report.failed_unit_id : "?",
                     (unsigned long long)report.failed_unit_version,
                     report.failed_face_id, report.failed_edge_index,
                     (unsigned long long)report.unit_count,
                     (unsigned long long)report.edge_count,
                     (unsigned long long)report.cycle_count,
                     (unsigned long long)cycles, failed_id,
                     (unsigned long long)failed_ver);
}

/* chain unit: leaf when target_id == NULL, else atomic with REFERENCES target.
 */
static void chain_unit(m3u_unit *u, uint64_t realm, const char *id,
                       uint64_t target_ver, const char *target_id)
{
    m3u_unit_init(u, realm, id, 1u);
    (void)m3u_face(u, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x1001u, "op", "op");
    (void)m3u_entry(u, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    if (target_id != NULL) {
        (void)m3u_edge(u, (uint32_t)LV_UNIT_EDGE_REFERENCES, target_id,
                       target_ver, 1u, 0u, 0u);
    }
    m3u_done(u);
}

/* --------------------------------------------------------- target errors */

static void test_targets(m3u_test *t)
{
    m3u_env e;
    m3u_unit tgt;
    m3u_unit src;
    m3u_unit src2;
    lv_unit_record rt;
    lv_unit_record rs;
    lv_unit_stats st0;
    lv_unit_stats st1;
    m3u_fail_expect x;
    lv_err err;

    err = m3u_start(&e);
    m3u_check(t, err == LV_OK, "targets_start", "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return;
    }

    memset(&x, 0, sizeof(x));

    /* -- private target face (realm 0x101) -- */
    m3u_unit_init(&tgt, 0x101u, "T.priv", 1u);
    (void)m3u_face(&tgt, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x11u, "tp.pub", "tp.pub");
    (void)m3u_face(&tgt, 2u, (uint32_t)LV_UNIT_FACE_PRIVATE,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x12u, "tp.hid", "tp.hid");
    (void)m3u_entry(&tgt, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    m3u_done(&tgt);
    err = m3u_reg(&e, &tgt, &rt);
    m3u_check(t, err == LV_OK, "targets_priv_tgt_reg", "err=%s",
              lvmps_err_name(err));
    m3u_atomic(&src, 0x101u, "S.priv", 1u, 1u, 0x13u, "sp.op");
    (void)m3u_edge(&src, (uint32_t)LV_UNIT_EDGE_REFERENCES, "T.priv", 1u, 2u,
                   0u, 0u);
    m3u_done(&src);
    err = m3u_reg(&e, &src, &rs);
    m3u_check(t, err == LV_OK, "targets_priv_src_reg_local_only", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "S.priv", 1u, rs.content_hash,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_DETAIL_UNIT_PRIVATE_FACE, "target_private_face_get");
    x.err = LV_E_OUT_OF_SCOPE;
    x.reason = LV_REASON_OUT_OF_SCOPE;
    x.detail = LVMPS_DETAIL_UNIT_PRIVATE_FACE;
    x.face_id = 2u;
    x.edge_index = 0u;
    x.unit_count = 1u;
    x.edge_count = 0u;
    x.cycle_count = 0u;
    (void)expect_analyze_fail(t, &e, 0x101u, "S.priv", 1u, rs.content_hash, &x,
                              "target_private_face_analyze");

    /* -- CONTROL target face (realm 0x102) -- */
    m3u_unit_init(&tgt, 0x102u, "T.ctl", 1u);
    (void)m3u_face(&tgt, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x21u, "tc.op", "tc.op");
    (void)m3u_face(&tgt, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_CONTROL, 0u, "tc.cancel",
                   "tc.cancel");
    (void)m3u_entry(&tgt, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    m3u_done(&tgt);
    err = m3u_reg(&e, &tgt, &rt);
    m3u_atomic(&src, 0x102u, "S.ctl", 1u, 1u, 0x23u, "sc.op");
    (void)m3u_edge(&src, (uint32_t)LV_UNIT_EDGE_REFERENCES, "T.ctl", 1u, 2u,
                   0u, 0u);
    m3u_done(&src);
    err = (err == LV_OK) ? m3u_reg(&e, &src, &rs) : err;
    m3u_check(t, err == LV_OK, "targets_ctl_src_reg", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "S.ctl", 1u, rs.content_hash,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_DETAIL_UNIT_FACE_KIND, "target_control_face_get");
    x.detail = LVMPS_DETAIL_UNIT_FACE_KIND;
    x.face_id = 2u;
    (void)expect_analyze_fail(t, &e, 0x102u, "S.ctl", 1u, rs.content_hash, &x,
                              "target_control_face_analyze");

    /* -- target face missing (realm 0x103) -- */
    m3u_atomic(&tgt, 0x103u, "T.miss", 1u, 1u, 0x31u, "tm.op");
    err = m3u_reg(&e, &tgt, &rt);
    m3u_atomic(&src, 0x103u, "S.miss", 1u, 1u, 0x33u, "sm.op");
    (void)m3u_edge(&src, (uint32_t)LV_UNIT_EDGE_REFERENCES, "T.miss", 1u, 9u,
                   0u, 0u);
    m3u_done(&src);
    err = (err == LV_OK) ? m3u_reg(&e, &src, &rs) : err;
    m3u_check(t, err == LV_OK, "targets_miss_src_reg", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "S.miss", 1u, rs.content_hash,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_DETAIL_UNIT_FACE, "target_face_missing_get");
    x.detail = LVMPS_DETAIL_UNIT_FACE;
    x.face_id = 9u;
    (void)expect_analyze_fail(t, &e, 0x103u, "S.miss", 1u, rs.content_hash, &x,
                              "target_face_missing_analyze");

    /* -- unknown target unit (realm 0x104) -- */
    m3u_atomic(&src, 0x104u, "S.ghost", 1u, 1u, 0x43u, "sg.op");
    (void)m3u_edge(&src, (uint32_t)LV_UNIT_EDGE_REFERENCES, "ghost", 3u, 5u,
                   0u, 0u);
    m3u_done(&src);
    err = m3u_reg(&e, &src, &rs);
    m3u_check(t, err == LV_OK, "targets_ghost_src_reg", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "S.ghost", 1u, rs.content_hash,
                          LV_E_NOT_READY, LV_REASON_NOT_READY,
                          LVMPS_DETAIL_UNIT_UNKNOWN_TARGET,
                          "target_unknown_get");
    x.err = LV_E_NOT_READY;
    x.reason = LV_REASON_NOT_READY;
    x.detail = LVMPS_DETAIL_UNIT_UNKNOWN_TARGET;
    x.face_id = 5u;
    x.edge_index = 0u;
    x.unit_count = 1u;
    x.edge_count = 0u;
    (void)expect_analyze_fail(t, &e, 0x104u, "S.ghost", 1u, rs.content_hash, &x,
                              "target_unknown_analyze");

    /* -- cross-realm target (source 0x105, target 0x106) -- */
    m3u_atomic(&tgt, 0x106u, "T.other", 1u, 1u, 0x51u, "to.op");
    err = m3u_reg(&e, &tgt, &rt);
    m3u_atomic(&src, 0x105u, "S.cross", 1u, 1u, 0x53u, "sx.op");
    (void)m3u_edge(&src, (uint32_t)LV_UNIT_EDGE_REFERENCES, "T.other", 1u, 1u,
                   0u, 0u);
    m3u_done(&src);
    err = (err == LV_OK) ? m3u_reg(&e, &src, &rs) : err;
    m3u_check(t, err == LV_OK, "targets_cross_src_reg", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "S.cross", 1u, rs.content_hash,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_DETAIL_UNIT_EDGE, "target_cross_realm_get");
    x.err = LV_E_OUT_OF_SCOPE;
    x.reason = LV_REASON_OUT_OF_SCOPE;
    x.detail = LVMPS_DETAIL_UNIT_EDGE;
    x.face_id = 1u;
    (void)expect_analyze_fail(t, &e, 0x105u, "S.cross", 1u, rs.content_hash, &x,
                              "target_cross_realm_analyze");

    /* -- content pin mismatch / match (realm 0x107) -- */
    m3u_atomic(&tgt, 0x107u, "T.pin", 1u, 1u, 0x61u, "tp2.op");
    err = m3u_reg(&e, &tgt, &rt);
    m3u_check(t, err == LV_OK, "targets_pin_tgt_reg", "err=%s",
              lvmps_err_name(err));
    m3u_atomic(&src, 0x107u, "S.pin.bad", 1u, 1u, 0x63u, "spb.op");
    (void)m3u_edge(&src, (uint32_t)LV_UNIT_EDGE_REFERENCES, "T.pin", 1u, 1u,
                   0u, rt.content_hash ^ 1u);
    m3u_done(&src);
    err = m3u_reg(&e, &src, &rs);
    m3u_check(t, err == LV_OK, "targets_pin_bad_reg", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "S.pin.bad", 1u, rs.content_hash,
                          LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LVMPS_DETAIL_UNIT_EDGE, "target_pin_mismatch_get");
    x.err = LV_E_TYPE_MISMATCH;
    x.reason = LV_REASON_TYPE_MISMATCH;
    x.detail = LVMPS_DETAIL_UNIT_EDGE;
    x.face_id = 1u;
    (void)expect_analyze_fail(t, &e, 0x107u, "S.pin.bad", 1u, rs.content_hash,
                              &x, "target_pin_mismatch_analyze");
    m3u_atomic(&src2, 0x107u, "S.pin.ok", 1u, 1u, 0x64u, "spo.op");
    (void)m3u_edge(&src2, (uint32_t)LV_UNIT_EDGE_REFERENCES, "T.pin", 1u, 1u,
                   0u, rt.content_hash);
    m3u_done(&src2);
    err = m3u_reg(&e, &src2, &rs);
    m3u_check(t, err == LV_OK, "targets_pin_ok_reg", "err=%s",
              lvmps_err_name(err));
    {
        lv_unit_record r;
        m3u_reach rr[1];
        lv_err g = m3u_get(&e, "S.pin.ok", 1u, &r);
        rr[0].id = "T.pin";
        rr[0].ver = 1u;
        rr[0].hash = rt.content_hash;
        m3u_check(t, g == LV_OK && r.layer == 1u && r.atomic == 1u &&
                        r.reachable_count == 1u &&
                        r.reachable_hash == m3u_model_reachable_hash(rr, 1u),
                  "target_pin_match_ok", "err=%s layer=%u", lvmps_err_name(g),
                  r.layer);
    }

    /* counters: target errors from get+analyze pairs. Each of unknown target,
     * cross-realm and pin mismatch increments target_rejects twice; each of
     * private/control/missing face increments face_rejects twice. */
    err = m3u_stats(&e, &st1);
    (void)st0;
    m3u_check(t, err == LV_OK && st1.target_rejects == 6u &&
                    st1.face_rejects == 6u && st1.cycle_rejects == 0u &&
                    st1.depth_rejects == 0u && st1.reachable_rejects == 0u &&
                    st1.rule_rejects == 0u && st1.units == 12u,
              "target_counters",
              "target=%llu face=%llu units=%u",
              (unsigned long long)st1.target_rejects,
              (unsigned long long)st1.face_rejects, st1.units);
    m3u_stop(&e);
}

/* ------------------------------------------------- direct-step rule dup */

static void test_step_rules(m3u_test *t)
{
    m3u_env e;
    m3u_unit t1;
    m3u_unit t2;
    m3u_unit t3;
    m3u_unit f;
    m3u_unit g;
    m3u_unit h;
    lv_unit_record r1;
    lv_unit_record r2;
    lv_unit_record r3;
    lv_unit_record rf;
    lv_unit_record rg;
    lv_unit_record rh;
    lv_unit_stats st;
    m3u_fail_expect x;
    lv_err err;

    err = m3u_start(&e);
    m3u_check(t, err == LV_OK, "rules_start", "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return;
    }
    m3u_atomic(&t1, 0x201u, "T1", 1u, 1u, 0xABCu, "t1.op");
    m3u_atomic(&t2, 0x201u, "T2", 1u, 1u, 0xABCu, "t2.op");
    m3u_atomic(&t3, 0x201u, "T3", 1u, 1u, 0xDEFu, "t3.op");
    err = m3u_reg(&e, &t1, &r1);
    err = (err == LV_OK) ? m3u_reg(&e, &t2, &r2) : err;
    err = (err == LV_OK) ? m3u_reg(&e, &t3, &r3) : err;
    m3u_check(t, err == LV_OK, "rules_targets_reg", "err=%s",
              lvmps_err_name(err));
    /* T1 and T2 share rule_id 0xABC across units; that alone is legal. */
    {
        lv_unit_record r;
        lv_err g1 = m3u_get(&e, "T1", 1u, &r);
        m3u_check(t, g1 == LV_OK && r.layer == 0u, "shared_rule_across_atoms_ok",
                  "err=%s", lvmps_err_name(g1));
    }
    /* F.dup orchestrates two steps carrying the same rule_id 0xABC. */
    m3u_flow(&f, 0x201u, "F.dup", 1u, 1u, "fd.root");
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "T1", 1u, 1u, 1u,
                   0u);
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "T2", 1u, 1u, 2u,
                   0u);
    m3u_done(&f);
    err = m3u_reg(&e, &f, &rf);
    m3u_check(t, err == LV_OK, "rules_dup_flow_reg_local_only", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "F.dup", 1u, rf.content_hash,
                          LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LVMPS_DETAIL_UNIT_RULE, "step_rule_dup_get");
    memset(&x, 0, sizeof(x));
    x.err = LV_E_TYPE_MISMATCH;
    x.reason = LV_REASON_TYPE_MISMATCH;
    x.detail = LVMPS_DETAIL_UNIT_RULE;
    x.face_id = 1u;     /* target face of the second offending step (T2) */
    x.edge_index = 1u;  /* second ORCHESTRATES edge in declaration order */
    x.unit_count = 3u;  /* F.dup + T1 + T2 */
    x.edge_count = 2u;
    (void)expect_analyze_fail(t, &e, 0x201u, "F.dup", 1u, rf.content_hash, &x,
                              "step_rule_dup_analyze");
    /* References to both same-rule atoms are legal: rule check covers only
     * direct orchestrated steps. */
    m3u_flow(&g, 0x201u, "F.ok", 1u, 1u, "fo.root");
    (void)m3u_edge(&g, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "T3", 1u, 1u, 1u,
                   0u);
    (void)m3u_edge(&g, (uint32_t)LV_UNIT_EDGE_REFERENCES, "T1", 1u, 1u, 0u, 0u);
    (void)m3u_edge(&g, (uint32_t)LV_UNIT_EDGE_REFERENCES, "T2", 1u, 1u, 0u, 0u);
    m3u_done(&g);
    err = m3u_reg(&e, &g, &rg);
    m3u_check(t, err == LV_OK, "rules_refs_same_rule_reg", "err=%s",
              lvmps_err_name(err));
    {
        lv_unit_record r;
        m3u_reach rr[3];
        lv_err g1 = m3u_get(&e, "F.ok", 1u, &r);
        rr[0].id = "T1";
        rr[0].ver = 1u;
        rr[0].hash = r1.content_hash;
        rr[1].id = "T2";
        rr[1].ver = 1u;
        rr[1].hash = r2.content_hash;
        rr[2].id = "T3";
        rr[2].ver = 1u;
        rr[2].hash = r3.content_hash;
        m3u_check(t, g1 == LV_OK && r.layer == 1u && r.atomic == 0u &&
                        r.orchestrates_count == 1u &&
                        r.reference_count == 2u && r.reachable_count == 3u &&
                        r.reachable_hash == m3u_model_reachable_hash(rr, 3u),
                  "rules_refs_same_rule_ok", "err=%s layer=%u reach=%llu",
                  lvmps_err_name(g1), r.layer,
                  (unsigned long long)r.reachable_count);
    }
    /* A nested flow may be an ORCHESTRATES target (ORCHESTRATION face has
     * rule_id 0, so no rule duplication with the other step). */
    m3u_flow(&h, 0x201u, "F.top", 1u, 1u, "ft.root");
    (void)m3u_edge(&h, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "F.ok", 1u, 1u, 1u,
                   0u);
    m3u_done(&h);
    err = m3u_reg(&e, &h, &rh);
    m3u_check(t, err == LV_OK, "rules_nested_flow_reg", "err=%s",
              lvmps_err_name(err));
    {
        lv_unit_record r;
        m3u_reach rr[4];
        lv_err g1 = m3u_get(&e, "F.top", 1u, &r);
        rr[0].id = "F.ok";
        rr[0].ver = 1u;
        rr[0].hash = rg.content_hash;
        rr[1].id = "T1";
        rr[1].ver = 1u;
        rr[1].hash = r1.content_hash;
        rr[2].id = "T2";
        rr[2].ver = 1u;
        rr[2].hash = r2.content_hash;
        rr[3].id = "T3";
        rr[3].ver = 1u;
        rr[3].hash = r3.content_hash;
        m3u_check(t, g1 == LV_OK && r.layer == 2u && r.atomic == 0u &&
                        r.reachable_count == 4u &&
                        r.reachable_hash == m3u_model_reachable_hash(rr, 4u),
                  "rules_nested_flow_layer2", "err=%s layer=%u reach=%llu",
                  lvmps_err_name(g1), r.layer,
                  (unsigned long long)r.reachable_count);
    }
    err = m3u_stats(&e, &st);
    m3u_check(t, err == LV_OK && st.rule_rejects == 2u && st.units == 6u,
              "rules_counter", "rule_rejects=%llu units=%u",
              (unsigned long long)st.rule_rejects, st.units);
    m3u_stop(&e);
}

/* ------------------------------------------------------------- cycles */

static void test_cycles(m3u_test *t)
{
    m3u_env e;
    m3u_unit a;
    m3u_unit b;
    m3u_unit c;
    m3u_unit u;
    lv_unit_record ra;
    lv_unit_record rb;
    lv_unit_record rc;
    lv_unit_stats st;
    lv_err err;

    err = m3u_start(&e);
    m3u_check(t, err == LV_OK, "cycles_start", "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return;
    }

    /* -- 3-cycle A -> B -> C -> A (realm 0x301) -- */
    m3u_atomic(&a, 0x301u, "A", 1u, 1u, 0xA1u, "a.op");
    (void)m3u_edge(&a, (uint32_t)LV_UNIT_EDGE_REFERENCES, "B", 1u, 1u, 0u, 0u);
    m3u_done(&a);
    m3u_atomic(&b, 0x301u, "B", 1u, 1u, 0xA2u, "b.op");
    (void)m3u_edge(&b, (uint32_t)LV_UNIT_EDGE_REFERENCES, "C", 1u, 1u, 0u, 0u);
    m3u_done(&b);
    m3u_atomic(&c, 0x301u, "C", 1u, 1u, 0xA3u, "c.op");
    (void)m3u_edge(&c, (uint32_t)LV_UNIT_EDGE_REFERENCES, "A", 1u, 1u, 0u, 0u);
    m3u_done(&c);
    err = m3u_reg(&e, &a, &ra);
    err = (err == LV_OK) ? m3u_reg(&e, &b, &rb) : err;
    err = (err == LV_OK) ? m3u_reg(&e, &c, &rc) : err;
    m3u_check(t, err == LV_OK, "cycles_3_reg_local_only", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "A", 1u, ra.content_hash, LV_E_OUT_OF_SCOPE,
                          LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_CYCLE,
                          "cycles_3_get_a");
    (void)expect_get_fail(t, &e, "B", 1u, rb.content_hash, LV_E_OUT_OF_SCOPE,
                          LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_CYCLE,
                          "cycles_3_get_b");
    /* Sorted A,B,C: DFS A->B->C->A; back edge C->A closes the cycle. */
    (void)expect_cycle_fail(t, &e, 0x301u, "A", 1u, ra.content_hash, 1u, "C",
                            1u, rc.content_hash, 1u, 0u, 3u, 3u,
                            "cycles_3_analyze");

    /* -- 2-cycle P <-> Q (realm 0x302) -- */
    m3u_atomic(&u, 0x302u, "P", 1u, 1u, 0xB1u, "p.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "Q", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    err = m3u_reg(&e, &u, &ra);
    m3u_atomic(&u, 0x302u, "Q", 1u, 1u, 0xB2u, "q.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "P", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    err = (err == LV_OK) ? m3u_reg(&e, &u, &rb) : err;
    m3u_check(t, err == LV_OK, "cycles_2_reg", "err=%s", lvmps_err_name(err));
    /* DFS P->Q->P; back edge Q->P. */
    (void)expect_cycle_fail(t, &e, 0x302u, "P", 1u, ra.content_hash, 1u, "Q",
                            1u, rb.content_hash, 1u, 0u, 2u, 2u,
                            "cycles_2_analyze");

    /* -- two disjoint cycles m.a<->m.b, m.c<->m.d (realm 0x303) -- */
    {
        static const char *const ids[4] = {"m.a", "m.b", "m.c", "m.d"};
        static const char *const tg[4] = {"m.b", "m.a", "m.d", "m.c"};
        lv_unit_record recs[4];
        uint32_t i;
        for (i = 0u; i < 4u; ++i) {
            m3u_atomic(&u, 0x303u, ids[i], 1u, 1u, 0xC1u + i, "m.op");
            (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, tg[i], 1u, 1u,
                           0u, 0u);
            m3u_done(&u);
            err = m3u_reg(&e, &u, &recs[i]);
            if (err != LV_OK) {
                break;
            }
        }
        m3u_check(t, err == LV_OK, "cycles_disjoint_reg", "err=%s",
                  lvmps_err_name(err));
        /* Whole realm: DFS from m.a closes m.b->m.a (1); then m.c closes
         * m.d->m.c (2). */
        {
            lv_unit_analysis_row rows[4];
            lv_unit_analysis_report report;
            size_t rn = 9u;
            lv_err e1;
            memset(rows, 0, sizeof(rows));
            rows[0].layer = 0xDEADu;
            memset(&report, 0, sizeof(report));
            report.struct_size = (uint32_t)sizeof(report);
            e1 = m3u_analyze(&e, 0x303u, NULL, 0u, rows, 4u, &rn, &report);
            m3u_check(t,
                      e1 == LV_E_OUT_OF_SCOPE && rn == 0u &&
                          rows[0].layer == 0xDEADu &&
                          e.diag.detail != NULL &&
                          strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0 &&
                          report.result == (uint32_t)LV_E_OUT_OF_SCOPE &&
                          report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                          report.failed_unit_id != NULL &&
                          strcmp(report.failed_unit_id, "m.b") == 0 &&
                          report.failed_unit_version == 1u &&
                          report.failed_content_hash == recs[1].content_hash &&
                          report.failed_face_id == 1u &&
                          report.failed_edge_index == 0u &&
                          report.cycle_count == 2u &&
                          report.unit_count == 4u && report.edge_count == 4u,
                      "cycles_disjoint_analyze",
                      "err=%s failed=%s cycles=%llu units=%llu edges=%llu",
                      lvmps_err_name(e1),
                      report.failed_unit_id != NULL ? report.failed_unit_id : "?",
                      (unsigned long long)report.cycle_count,
                      (unsigned long long)report.unit_count,
                      (unsigned long long)report.edge_count);
        }
    }

    /* -- cycle across versions of one unit: v1 <-> v2 (realm 0x304) -- */
    m3u_atomic(&u, 0x304u, "v", 1u, 1u, 0xD1u, "v.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "v", 2u, 1u, 0u, 0u);
    m3u_done(&u);
    err = m3u_reg(&e, &u, &ra);
    m3u_atomic(&u, 0x304u, "v", 2u, 1u, 0xD1u, "v.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "v", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    err = (err == LV_OK) ? m3u_reg(&e, &u, &rb) : err;
    m3u_check(t, err == LV_OK, "cycles_version_chain_reg", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "v", 1u, ra.content_hash, LV_E_OUT_OF_SCOPE,
                          LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_CYCLE,
                          "cycles_version_get_v1");
    /* DFS v1 -> v2 -> v1; back edge at v2. */
    (void)expect_cycle_fail(t, &e, 0x304u, "v", 1u, ra.content_hash, 1u, "v",
                            2u, rb.content_hash, 1u, 0u, 2u, 2u,
                            "cycles_version_analyze");

    /* -- cycle must win over a simultaneous depth overflow (realm 0x305) -- */
    {
        m3u_unit x;
        m3u_unit y;
        lv_unit_record rx;
        lv_unit_record ry;
        static char ids[66][8];
        lv_unit_record zr[66];
        uint32_t i;
        m3u_atomic(&x, 0x305u, "y.a", 1u, 1u, 0xE1u, "ya.op");
        (void)m3u_edge(&x, (uint32_t)LV_UNIT_EDGE_REFERENCES, "y.b", 1u, 1u, 0u,
                       0u);
        m3u_done(&x);
        m3u_atomic(&y, 0x305u, "y.b", 1u, 1u, 0xE2u, "yb.op");
        (void)m3u_edge(&y, (uint32_t)LV_UNIT_EDGE_REFERENCES, "y.a", 1u, 1u, 0u,
                       0u);
        m3u_done(&y);
        err = m3u_reg(&e, &x, &rx);
        err = (err == LV_OK) ? m3u_reg(&e, &y, &ry) : err;
        for (i = 0u; i < 66u; ++i) {
            (void)snprintf(ids[i], sizeof(ids[i]), "z%02u", i);
            if (i == 0u) {
                chain_unit(&u, 0x305u, ids[i], 0u, NULL);
            } else {
                chain_unit(&u, 0x305u, ids[i], 1u, ids[i - 1u]);
            }
            if (err == LV_OK) {
                err = m3u_reg(&e, &u, &zr[i]);
            }
        }
        m3u_check(t, err == LV_OK, "cycles_depth_realm_reg", "err=%s",
                  lvmps_err_name(err));
        /* Whole realm: sorted order visits y.a->y.b first -> cycle error even
         * though z65 has layer 65. */
        {
            lv_unit_analysis_row rows[80];
            lv_unit_analysis_report report;
            size_t rn = 99u;
            lv_err e1 = m3u_analyze(&e, 0x305u, NULL, 0u, rows, 80u, &rn,
                                    &report);
            m3u_check(t, e1 == LV_E_OUT_OF_SCOPE && rn == 0u &&
                            e.diag.detail != NULL &&
                            strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_CYCLE) == 0 &&
                            report.result == (uint32_t)LV_E_OUT_OF_SCOPE &&
                            report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                            report.failed_unit_id != NULL &&
                            strcmp(report.failed_unit_id, "y.b") == 0 &&
                            report.cycle_count == 1u &&
                            report.unit_count == 68u && report.edge_count == 67u,
                      "cycle_beats_depth_whole_realm",
                      "err=%s detail=%s failed=%s cycles=%llu units=%llu edges=%llu",
                      lvmps_err_name(e1),
                      e.diag.detail != NULL ? e.diag.detail : "?",
                      report.failed_unit_id != NULL ? report.failed_unit_id : "?",
                      (unsigned long long)report.cycle_count,
                      (unsigned long long)report.unit_count,
                      (unsigned long long)report.edge_count);
        }
        /* Filtering the z chain alone has no cycle: depth error for z65. */
        (void)expect_get_fail(t, &e, "z65", 1u, zr[65].content_hash,
                              LV_E_DEPTH_EXCEEDED, LV_REASON_DEPTH_EXCEEDED,
                              LVMPS_DETAIL_UNIT_DEPTH, "chain_z65_depth");
        {
            m3u_fail_expect fx;
            memset(&fx, 0, sizeof(fx));
            fx.err = LV_E_DEPTH_EXCEEDED;
            fx.reason = LV_REASON_DEPTH_EXCEEDED;
            fx.detail = LVMPS_DETAIL_UNIT_DEPTH;
            fx.face_id = 0u;
            fx.edge_index = 0u;
            fx.unit_count = 66u;
            fx.edge_count = 65u;
            (void)expect_analyze_fail(t, &e, 0x305u, "z65", 1u,
                                      zr[65].content_hash, &fx,
                                      "chain_z65_depth_analyze");
        }
        /* z64 (layer 64) remains analyzable inside the same realm. */
        {
            lv_unit_record r64;
            lv_err g = m3u_get(&e, "z64", 1u, &r64);
            m3u_check(t, g == LV_OK && r64.layer == 64u &&
                            r64.reachable_count == 64u,
                      "chain_z64_ok_in_cycle_realm", "err=%s layer=%u",
                      lvmps_err_name(g), r64.layer);
        }
    }

    err = m3u_stats(&e, &st);
    m3u_check(t, err == LV_OK && st.cycle_rejects == 8u &&
                    st.depth_rejects == 2u && st.units == 79u,
              "cycle_depth_counters", "cycle=%llu depth=%llu units=%u",
              (unsigned long long)st.cycle_rejects,
              (unsigned long long)st.depth_rejects, st.units);
    m3u_stop(&e);
}

/* -------------------------------------------------------------- depth */

static void test_depth(m3u_test *t)
{
    m3u_env e;
    m3u_unit u;
    lv_unit_record recs[66];
    lv_unit_analysis_row rows[66];
    lv_unit_analysis_report report;
    lv_unit_stats st;
    m3u_reach rr[64];
    size_t rn = 0u;
    uint32_t i;
    lv_err err;
    static char ids[66][8];

    err = m3u_start(&e);
    m3u_check(t, err == LV_OK, "depth_start", "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return;
    }
    /* Realm 0x401: chain 0..64 (65 units) -> max layer 64 legal. */
    for (i = 0u; i < 65u; ++i) {
        (void)snprintf(ids[i], sizeof(ids[i]), "d%02u", i);
        if (i == 0u) {
            chain_unit(&u, 0x401u, ids[i], 0u, NULL);
        } else {
            chain_unit(&u, 0x401u, ids[i], 1u, ids[i - 1u]);
        }
        err = m3u_reg(&e, &u, &recs[i]);
        if (err != LV_OK) {
            break;
        }
    }
    m3u_check(t, err == LV_OK, "depth_chain65_reg", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_ok(t, &e, "d00", 1u, 0u, 1u, 0u, 0u, "depth_d00_layer0");
    (void)expect_get_ok(t, &e, "d64", 1u, 64u, 1u, 0u, 64u, "depth_d64_layer64");
    for (i = 0u; i < 64u; ++i) {
        rr[i].id = ids[i];
        rr[i].ver = 1u;
        rr[i].hash = recs[i].content_hash;
    }
    {
        lv_unit_record r;
        lv_err g = m3u_get(&e, "d64", 1u, &r);
        m3u_check(t, g == LV_OK &&
                        r.reachable_hash == m3u_model_reachable_hash(rr, 64u),
                  "depth_d64_reachable_hash_model", "hash=%llu model=%llu",
                  (unsigned long long)r.reachable_hash,
                  (unsigned long long)m3u_model_reachable_hash(rr, 64u));
    }
    err = m3u_analyze(&e, 0x401u, NULL, 0u, rows, 66u, &rn, &report);
    m3u_check(t, err == LV_OK && rn == 65u && report.unit_count == 65u &&
                    report.edge_count == 64u && report.max_layer == 64u &&
                    report.max_reachable == 64u && report.cycle_count == 0u &&
                    report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                    rows[0].layer == 0u && rows[64].layer == 64u &&
                    rows[64].reachable_count == 64u &&
                    rows[64].reachable_hash == m3u_model_reachable_hash(rr, 64u) &&
                    rows[64].atomic == 1u && rows[64].root_face_id == 0u,
              "depth_chain65_analyze_ok",
              "err=%s rn=%zu max_layer=%llu max_reach=%llu", lvmps_err_name(err),
              rn, (unsigned long long)report.max_layer,
              (unsigned long long)report.max_reachable);
    /* short rows on the legal chain: E_ARENA_FULL with required total. */
    err = m3u_analyze(&e, 0x401u, NULL, 0u, rows, 10u, &rn, &report);
    m3u_check(t, err == LV_E_ARENA_FULL && rn == 65u &&
                    report.result == (uint32_t)LV_E_ARENA_FULL &&
                    report.unit_count == 65u && report.max_layer == 64u,
              "depth_chain65_rows_short", "err=%s rn=%zu", lvmps_err_name(err),
              rn);

    /* Realm 0x402: chain 0..65 (66 units) -> max layer 65 > 64 rejected. */
    for (i = 0u; i < 66u; ++i) {
        (void)snprintf(ids[i], sizeof(ids[i]), "e%02u", i);
        if (i == 0u) {
            chain_unit(&u, 0x402u, ids[i], 0u, NULL);
        } else {
            chain_unit(&u, 0x402u, ids[i], 1u, ids[i - 1u]);
        }
        err = m3u_reg(&e, &u, &recs[i]);
        if (err != LV_OK) {
            break;
        }
    }
    m3u_check(t, err == LV_OK, "depth_chain66_reg", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "e65", 1u, recs[65].content_hash,
                          LV_E_DEPTH_EXCEEDED, LV_REASON_DEPTH_EXCEEDED,
                          LVMPS_DETAIL_UNIT_DEPTH, "depth_e65_get");
    /* e64's own reachable subgraph has max layer 64: still legal. */
    (void)expect_get_ok(t, &e, "e64", 1u, 64u, 1u, 0u, 64u,
                        "depth_e64_legal_inside_overdeep_realm");
    {
        m3u_fail_expect fx;
        memset(&fx, 0, sizeof(fx));
        fx.err = LV_E_DEPTH_EXCEEDED;
        fx.reason = LV_REASON_DEPTH_EXCEEDED;
        fx.detail = LVMPS_DETAIL_UNIT_DEPTH;
        fx.face_id = 0u;
        fx.edge_index = 0u;
        fx.unit_count = 66u;
        fx.edge_count = 65u;
        (void)expect_analyze_fail(t, &e, 0x402u, "e65", 1u,
                                  recs[65].content_hash, &fx,
                                  "depth_e65_analyze");
    }
    /* Whole realm analyze also rejects with depth; failed unit is e65. */
    {
        lv_unit_analysis_row srows[66];
        lv_unit_analysis_report srep;
        size_t srn = 5u;
        lv_err e1;
        memset(srows, 0, sizeof(srows));
        srows[0].layer = 0xDEADu;
        memset(&srep, 0, sizeof(srep));
        srep.struct_size = (uint32_t)sizeof(srep);
        e1 = m3u_analyze(&e, 0x402u, NULL, 0u, srows, 66u, &srn, &srep);
        m3u_check(t, e1 == LV_E_DEPTH_EXCEEDED && srn == 0u &&
                        srows[0].layer == 0xDEADu &&
                        srep.result == (uint32_t)LV_E_DEPTH_EXCEEDED &&
                        srep.reason == (uint32_t)LV_REASON_DEPTH_EXCEEDED &&
                        srep.failed_unit_id != NULL &&
                        strcmp(srep.failed_unit_id, "e65") == 0 &&
                        srep.failed_unit_version == 1u &&
                        srep.failed_content_hash == recs[65].content_hash &&
                        srep.failed_face_id == 0u &&
                        srep.failed_edge_index == 0u &&
                        srep.unit_count == 66u && srep.edge_count == 65u &&
                        srep.cycle_count == 0u &&
                        srep.flags == LV_UNIT_ANALYSIS_FLAG_MASK,
                  "depth_whole_realm_analyze", "err=%s failed=%s rn=%zu",
                  lvmps_err_name(e1),
                  srep.failed_unit_id != NULL ? srep.failed_unit_id : "?", srn);
    }
    err = m3u_stats(&e, &st);
    m3u_check(t, err == LV_OK && st.depth_rejects == 3u &&
                    st.cycle_rejects == 0u && st.units == 131u &&
                    st.atomic_units == 131u && st.flow_units == 0u,
              "depth_counters", "depth=%llu cycle=%llu units=%u",
              (unsigned long long)st.depth_rejects,
              (unsigned long long)st.cycle_rejects, st.units);
    m3u_stop(&e);
}

/* ------------------------------------------------- reachable-set hash */

static void test_reachable(m3u_test *t)
{
    m3u_env e;
    m3u_unit r;
    m3u_unit p;
    m3u_unit q;
    m3u_unit f;
    m3u_unit x;
    m3u_unit ok1;
    m3u_unit ok2;
    m3u_unit r2;
    lv_unit_record rr;
    lv_unit_record rp;
    lv_unit_record rq;
    lv_unit_record rf;
    lv_unit_record rx;
    lv_unit_record rok1;
    lv_unit_record rok2;
    lv_unit_record rr2;
    lv_unit_analysis_report report;
    lv_unit_analysis_row rows[4];
    lv_unit_stats st;
    m3u_fail_expect fx;
    m3u_reach reach[3];
    size_t rn = 0u;
    lv_err err;

    err = m3u_start(&e);
    m3u_check(t, err == LV_OK, "reach_start", "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return;
    }
    /* Diamond: R leaf; P refs R; Q refs R; F orchestrates P and refs Q. */
    m3u_atomic(&r, 0x501u, "R", 1u, 1u, 0x501u, "r.op");
    m3u_atomic(&p, 0x501u, "P", 1u, 1u, 0x502u, "p.op");
    (void)m3u_edge(&p, (uint32_t)LV_UNIT_EDGE_REFERENCES, "R", 1u, 1u, 0u, 0u);
    m3u_done(&p);
    m3u_atomic(&q, 0x501u, "Q", 1u, 1u, 0x503u, "q.op");
    (void)m3u_edge(&q, (uint32_t)LV_UNIT_EDGE_REFERENCES, "R", 1u, 1u, 0u, 0u);
    m3u_done(&q);
    m3u_flow(&f, 0x501u, "F", 1u, 1u, "f.root");
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "P", 1u, 1u, 1u,
                   0u);
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_REFERENCES, "Q", 1u, 1u, 0u, 0u);
    m3u_done(&f);
    err = m3u_reg(&e, &r, &rr);
    err = (err == LV_OK) ? m3u_reg(&e, &p, &rp) : err;
    err = (err == LV_OK) ? m3u_reg(&e, &q, &rq) : err;
    err = (err == LV_OK) ? m3u_reg(&e, &f, &rf) : err;
    m3u_check(t, err == LV_OK, "reach_diamond_reg", "err=%s",
              lvmps_err_name(err));
    reach[0].id = "P";
    reach[0].ver = 1u;
    reach[0].hash = rp.content_hash;
    reach[1].id = "Q";
    reach[1].ver = 1u;
    reach[1].hash = rq.content_hash;
    reach[2].id = "R";
    reach[2].ver = 1u;
    reach[2].hash = rr.content_hash;
    err = m3u_get(&e, "F", 1u, &rf);
    m3u_check(t, err == LV_OK && rf.layer == 2u && rf.atomic == 0u &&
                    rf.reachable_count == 3u &&
                    rf.reachable_hash == m3u_model_reachable_hash(reach, 3u),
              "reach_diamond_layer2_hash",
              "err=%s layer=%u reach=%llu hash=%llu model=%llu",
              lvmps_err_name(err), rf.layer,
              (unsigned long long)rf.reachable_count,
              (unsigned long long)rf.reachable_hash,
              (unsigned long long)m3u_model_reachable_hash(reach, 3u));
    err = m3u_analyze(&e, 0x501u, NULL, 0u, rows, 4u, &rn, &report);
    m3u_check(t, err == LV_OK && rn == 4u && report.max_layer == 2u &&
                    report.max_reachable == 3u && report.unit_count == 4u &&
                    report.edge_count == 4u &&
                    strcmp(rows[0].unit_id, "F") == 0 &&
                    rows[0].layer == 2u &&
                    rows[0].reachable_hash ==
                        m3u_model_reachable_hash(reach, 3u) &&
                    rows[1].layer == 1u && rows[2].layer == 1u &&
                    rows[3].layer == 0u,
              "reach_diamond_analyze", "err=%s rn=%zu max_layer=%llu",
              lvmps_err_name(err), rn, (unsigned long long)report.max_layer);

    /* Wrong expected_reachable_hash on an atomic leaf. */
    m3u_atomic(&x, 0x502u, "X.bad", 1u, 1u, 0x511u, "xb.op");
    x.decl.expected_reachable_hash = 0x12345678u;
    m3u_done(&x);
    err = m3u_reg(&e, &x, &rx);
    m3u_check(t, err == LV_OK, "reach_bad_expected_reg_local_only", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "X.bad", 1u, rx.content_hash,
                          LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LVMPS_DETAIL_UNIT_REACHABLE, "reach_bad_expected_get");
    memset(&fx, 0, sizeof(fx));
    fx.err = LV_E_TYPE_MISMATCH;
    fx.reason = LV_REASON_TYPE_MISMATCH;
    fx.detail = LVMPS_DETAIL_UNIT_REACHABLE;
    fx.face_id = 0u;
    fx.edge_index = 0u;
    fx.unit_count = 1u;
    fx.edge_count = 0u;
    (void)expect_analyze_fail(t, &e, 0x502u, "X.bad", 1u, rx.content_hash, &fx,
                              "reach_bad_expected_analyze");

    /* Empty expected hash is the FNV offset basis: explicit value is legal. */
    m3u_atomic(&ok1, 0x501u, "OK.empty", 1u, 1u, 0x521u, "oe.op");
    ok1.decl.expected_reachable_hash = LVMPS_UNIT_REACHABLE_HASH_EMPTY;
    m3u_done(&ok1);
    err = m3u_reg(&e, &ok1, &rok1);
    m3u_check(t, err == LV_OK, "reach_empty_expected_reg", "err=%s",
              lvmps_err_name(err));
    {
        lv_unit_record rrec;
        lv_err g = m3u_get(&e, "OK.empty", 1u, &rrec);
        m3u_check(t, g == LV_OK && rrec.layer == 0u &&
                        rrec.reachable_count == 0u &&
                        rrec.reachable_hash == LVMPS_UNIT_REACHABLE_HASH_EMPTY,
                  "reach_empty_expected_ok", "err=%s hash=%llu",
                  lvmps_err_name(g), (unsigned long long)rrec.reachable_hash);
    }
    /* Correct non-empty expected hash (REFERENCES R). */
    m3u_atomic(&ok2, 0x501u, "OK.one", 1u, 1u, 0x522u, "oo.op");
    (void)m3u_edge(&ok2, (uint32_t)LV_UNIT_EDGE_REFERENCES, "R", 1u, 1u, 0u, 0u);
    m3u_done(&ok2);
    {
        m3u_reach one[1];
        one[0].id = "R";
        one[0].ver = 1u;
        one[0].hash = rr.content_hash;
        ok2.decl.expected_reachable_hash = m3u_model_reachable_hash(one, 1u);
        m3u_done(&ok2);
    }
    err = m3u_reg(&e, &ok2, &rok2);
    m3u_check(t, err == LV_OK, "reach_expected_match_reg", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_ok(t, &e, "OK.one", 1u, 1u, 1u, 0u, 1u,
                        "reach_expected_match_ok");

    /* Wrong expected hash on a flow: full graph is analyzed before mismatch. */
    m3u_flow(&f, 0x501u, "F.bad", 1u, 1u, "fb.root");
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "P", 1u, 1u, 1u,
                   0u);
    f.decl.expected_reachable_hash = 1u;
    m3u_done(&f);
    err = m3u_reg(&e, &f, &rf);
    m3u_check(t, err == LV_OK, "reach_flow_bad_reg", "err=%s",
              lvmps_err_name(err));
    (void)expect_get_fail(t, &e, "F.bad", 1u, rf.content_hash,
                          LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LVMPS_DETAIL_UNIT_REACHABLE, "reach_flow_bad_get");
    memset(&fx, 0, sizeof(fx));
    fx.err = LV_E_TYPE_MISMATCH;
    fx.reason = LV_REASON_TYPE_MISMATCH;
    fx.detail = LVMPS_DETAIL_UNIT_REACHABLE;
    fx.face_id = 0u;
    fx.edge_index = 0u;
    fx.unit_count = 3u; /* F.bad + P + R (P references R) */
    fx.edge_count = 2u;
    (void)expect_analyze_fail(t, &e, 0x501u, "F.bad", 1u, rf.content_hash, &fx,
                              "reach_flow_bad_analyze");

    /* Old version pinning: a new version of a referenced target does not
     * change an existing source's reachable set/hash or layer. */
    m3u_atomic(&r2, 0x501u, "R", 2u, 1u, 0x501u, "r.op2");
    err = m3u_reg(&e, &r2, &rr2);
    m3u_check(t, err == LV_OK, "reach_r2_reg", "err=%s", lvmps_err_name(err));
    {
        lv_unit_record rrec;
        m3u_reach old[3];
        lv_err g = m3u_get(&e, "F", 1u, &rrec);
        old[0].id = "P";
        old[0].ver = 1u;
        old[0].hash = rp.content_hash;
        old[1].id = "Q";
        old[1].ver = 1u;
        old[1].hash = rq.content_hash;
        old[2].id = "R";
        old[2].ver = 1u;
        old[2].hash = rr.content_hash;
        m3u_check(t, g == LV_OK && rrec.reachable_count == 3u &&
                        rrec.reachable_hash == m3u_model_reachable_hash(old, 3u) &&
                        rrec.layer == 2u,
                  "reach_new_target_version_does_not_repin",
                  "err=%s reach=%llu layer=%u", lvmps_err_name(g),
                  (unsigned long long)rrec.reachable_count, rrec.layer);
    }
    err = m3u_stats(&e, &st);
    m3u_check(t, err == LV_OK && st.reachable_rejects == 4u &&
                    st.cycle_rejects == 0u && st.units == 9u,
              "reach_counters", "reachable=%llu units=%u",
              (unsigned long long)st.reachable_rejects, st.units);
    (void)rr2;
    (void)rok1;
    (void)rok2;
    m3u_stop(&e);
}

int main(void)
{
    m3u_test t;
    m3u_test_init(&t, "m3_unit_analysis");
    test_targets(&t);
    test_step_rules(&t);
    test_cycles(&t);
    test_depth(&t);
    test_reachable(&t);
    return m3u_finish(&t);
}

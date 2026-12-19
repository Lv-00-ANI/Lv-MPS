/* M5.B unit: revocation flow integration with real effect service, real
 * dependency compensation host/fixture adapter and real dependency views:
 * dependency order/pause/cycle, cross-domain compensation-only, same-domain
 * forward compensation, skips/takeover, unknown -> evidence -> retry,
 * residual/refusal, scope refusal and export/resume. */
#include "unit/m5_revocation_test_util.h"

static void mk_policy(lv_revocation_policy *p, uint32_t ind, uint32_t sw,
                      uint32_t retry)
{
    memset(p, 0, sizeof(*p));
    p->struct_size = (uint32_t)sizeof(*p);
    p->independence_mode = ind;
    p->shared_write_mode = sw;
    p->retry_limit = retry;
}

static void section(m5r_result *r, const char *name)
{
    printf("---- %s\n", name);
    (void)r;
}

static lv_err begin_run(m5r_env *e, lv_revocation_request *q,
                        lv_revocation_report *rep, lv_diag *d)
{
    lv_err err = lvmps_revocation_ops_v1()->begin(lvmps_revocation_ops_v1()->ctx,
                                                  q, rep, d);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx,
                                          rep->revocation_id, m5r_now(), rep, d);
}

static int state_of(m5r_env *e, uint64_t cid, uint32_t *out_state)
{
    lv_contribution_record rec;
    lv_diag d;
    memset(&rec, 0, sizeof(rec));
    memset(&d, 0, sizeof(d));
    if (lvmps_effect_ops_v1()->get_contribution(e->fx, cid, &rec, &d) != LV_OK) {
        return 0;
    }
    *out_state = rec.state;
    return 1;
}

static int resolve_committed(m5r_env *e, uint64_t cid)
{
    lv_contribution_record rec;
    lv_effect_resolution rr;
    lv_effect_resolve_result rres;
    lv_diag d;
    static uint8_t evb[4] = {'E', 'X', 'T', '1'};
    memset(&rec, 0, sizeof(rec));
    memset(&d, 0, sizeof(d));
    if (lvmps_effect_ops_v1()->get_contribution(e->fx, cid, &rec, &d) != LV_OK) {
        return 0;
    }
    memset(&rr, 0, sizeof(rr));
    memset(&rres, 0, sizeof(rres));
    rr.struct_size = (uint32_t)sizeof(rr);
    rr.contribution_id = cid;
    rr.op = rec.op;
    rr.execution_generation = rec.execution_generation;
    rr.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
    rr.source = "external.query";
    rr.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    rr.evidence.version = 1u;
    rr.evidence.data = evb;
    rr.evidence.len = 4u;
    if (lvmps_effect_ops_v1()->resolve(e->fx, &rr, 1u, &rres, &d) != LV_OK) {
        printf("resolve failed: %s\n", m5r_detail(&d));
        return 0;
    }
    return 1;
}

static uint64_t dispose_calls(m5r_env *e)
{
    lv_revocation_stats st;
    lv_diag d;
    memset(&st, 0, sizeof(st));
    memset(&d, 0, sizeof(d));
    st.struct_size = (uint32_t)sizeof(st);
    (void)lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx, &st, &d);
    return st.dispose_calls;
}

static int item_of(m5r_env *e, uint64_t id, uint64_t cid, lv_revocation_item *out)
{
    uint32_t count = 0u;
    uint32_t i;
    lv_diag d;
    lv_revocation_item rows[16];
    memset(&d, 0, sizeof(d));
    memset(rows, 0, sizeof(rows));
    if (lvmps_revocation_ops_v1()->list_report_items(
            lvmps_revocation_ops_v1()->ctx, id, rows, 16u, &count, &d) != LV_OK) {
        printf("list_report_items failed: %s\n", m5r_detail(&d));
        return 0;
    }
    for (i = 0u; i < count && i < 16u; ++i) {
        if (rows[i].contribution_id == cid) {
            *out = rows[i];
            return 1;
        }
    }
    return 0;
}

static int basis_is(const lv_revocation_item *it, const char *token)
{
    return it->basis != NULL && strcmp(it->basis, token) == 0;
}

static int make_dep_contrib(m5r_env *e, uint64_t dep_id, uint32_t kind,
                            lv_effect_begin_result *br)
{
    lv_contribution_dep dep;
    int ok;
    memset(&dep, 0, sizeof(dep));
    dep.contribution_id = dep_id;
    dep.kind = kind;
    e->begin_deps = &dep;
    e->begin_dep_count = 1u;
    ok = m5r_contribute(e, &e->t_in, br, NULL);
    e->begin_deps = NULL;
    e->begin_dep_count = 0u;
    return ok;
}

static void test_dependency(m5r_env *e, m5r_result *r)
{
    lv_effect_begin_result by;
    lv_effect_begin_result bx;
    lv_effect_begin_result b1;
    lv_effect_begin_result b2;
    lv_revocation_request q;
    lv_revocation_report rep;
    lv_revocation_policy pol;
    lv_diag d;
    lv_err err;
    uint64_t ids[2];
    uint64_t d0;
    lv_revocation_item it;
    lv_effect_stats est;
    uint64_t predicted;
    section(r, "dependency ordering, pause and cycle");
    memset(&d, 0, sizeof(d));
    /* X depends on Y: X must be undone before Y. */
    m5r_check(r, "dep.contrib_y", m5r_contribute(e, &e->t_in, &by, NULL) != 0, "Y failed");
    m5r_check(r, "dep.contrib_x", make_dep_contrib(e, by.contribution_id,
                                                   LV_EFFECT_DEP_DEPENDS_ON, &bx) != 0,
              "X failed");
    ids[0] = bx.contribution_id;
    ids[1] = by.contribution_id;
    {
        uint32_t base = e->pc.order_n;
        m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                         (lv_cell_id){0, 0, 0}, ids, 2u, NULL, m5r_op(e->seq++));
        err = begin_run(e, &q, &rep, &d);
        m5r_check(r, "dep.order_complete", err == LV_OK &&
                                                rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                                rep.complete == 1u && rep.undone == 2u &&
                                                e->pc.order_n == base + 2u &&
                                                e->pc.order[base] == bx.contribution_id &&
                                                e->pc.order[base + 1u] == by.contribution_id,
                  "err=%u phase=%u order_n=%u", (unsigned)err, rep.phase, e->pc.order_n);
    }
    /* Dependent unknown -> prerequisite pauses (no unsafe undo). */
    m5r_check(r, "dep.contrib_y2", m5r_contribute(e, &e->t_in, &by, NULL) != 0, "Y2 failed");
    m5r_check(r, "dep.contrib_x2", make_dep_contrib(e, by.contribution_id,
                                                    LV_EFFECT_DEP_PREDECESSOR, &bx) != 0,
              "X2 failed");
    ids[0] = bx.contribution_id;
    ids[1] = by.contribution_id;
    mk_policy(&pol, 0u, 0u, 1u);
    e->pc.mode = 2;
    d0 = dispose_calls(e);
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 2u, &pol, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "dep.pause_pending", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_PENDING &&
                                           rep.verdict == LV_REVOCATION_VERDICT_PENDING &&
                                           rep.complete == 0u && rep.pending == 2u &&
                                           rep.undone == 0u && dispose_calls(e) == d0 + 1u &&
                                           item_of(e, rep.revocation_id, bx.contribution_id, &it) &&
                                           it.category == LV_REVOCATION_CAT_PENDING &&
                                           basis_is(&it, LVMPS_REVOCATION_BASIS_PENDING) &&
                                           item_of(e, rep.revocation_id, by.contribution_id, &it) &&
                                           it.category == LV_REVOCATION_CAT_PENDING &&
                                           basis_is(&it, LVMPS_REVOCATION_BASIS_DEPENDENCY_PENDING),
              "err=%u phase=%u pending=%u dispose_delta=%llu", (unsigned)err, rep.phase,
              rep.pending, (unsigned long long)(dispose_calls(e) - d0));
    e->pc.mode = 0;
    err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx,
                                         rep.revocation_id, m5r_now(), &rep, &d);
    m5r_check(r, "dep.pending_not_retried_without_evidence", err == LV_OK &&
                                                                  rep.phase == LV_REVOCATION_PHASE_PENDING &&
                                                                  dispose_calls(e) == d0 + 1u &&
                                                                  rep.complete == 0u,
              "err=%u phase=%u dispose_delta=%llu", (unsigned)err, rep.phase,
              (unsigned long long)(dispose_calls(e) - d0));
    m5r_check(r, "dep.resolve_x", resolve_committed(e, bx.contribution_id) != 0, "resolve failed");
    err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx,
                                         rep.revocation_id, m5r_now(), &rep, &d);
    m5r_check(r, "dep.pause_then_complete", err == LV_OK &&
                                                rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                                rep.complete == 1u && rep.undone == 2u &&
                                                rep.pending == 0u && dispose_calls(e) == d0 + 3u,
              "err=%u phase=%u undone=%u pending=%u dispose=%llu", (unsigned)err,
              rep.phase, rep.undone, rep.pending,
              (unsigned long long)dispose_calls(e));
    /* Dependent refused -> prerequisite refused dependency_not_restored. */
    m5r_check(r, "dep.contrib_y3", m5r_contribute(e, &e->t_in, &by, NULL) != 0, "Y3 failed");
    m5r_check(r, "dep.contrib_x3", make_dep_contrib(e, by.contribution_id,
                                                    LV_EFFECT_DEP_DEPENDS_ON, &bx) != 0,
              "X3 failed");
    ids[0] = bx.contribution_id;
    ids[1] = by.contribution_id;
    e->pc.mode = 1;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 2u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "dep.not_restored", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_FAILED &&
                                         rep.verdict == LV_REVOCATION_VERDICT_FAILED &&
                                         rep.refused == 2u && rep.undone == 0u &&
                                         item_of(e, rep.revocation_id, bx.contribution_id, &it) &&
                                         it.category == LV_REVOCATION_CAT_REFUSED &&
                                         basis_is(&it, LVMPS_REVOCATION_BASIS_REFUSED_EFFECT) &&
                                         item_of(e, rep.revocation_id, by.contribution_id, &it) &&
                                         it.category == LV_REVOCATION_CAT_REFUSED &&
                                         basis_is(&it, LVMPS_REVOCATION_BASIS_DEPENDENCY_NOT_RESTORED),
              "err=%u phase=%u refused=%u", (unsigned)err, rep.phase, rep.refused);
    e->pc.mode = 0;
    /* Cycle: X4 depends on the (predicted) next contribution id; Y4 depends on X4. */
    memset(&est, 0, sizeof(est));
    (void)lvmps_effect_ops_v1()->stats(e->fx, &est, NULL);
    predicted = est.contributions + 2u;
    m5r_check(r, "dep.contrib_x4", make_dep_contrib(e, predicted,
                                                    LV_EFFECT_DEP_DEPENDS_ON, &bx) != 0,
              "X4 failed");
    m5r_check(r, "dep.contrib_y4", make_dep_contrib(e, bx.contribution_id,
                                                    LV_EFFECT_DEP_DEPENDS_ON, &by) != 0,
              "Y4 failed");
    m5r_check(r, "dep.predicted_id", by.contribution_id == predicted,
              "predicted=%llu actual=%llu", (unsigned long long)predicted,
              (unsigned long long)by.contribution_id);
    ids[0] = bx.contribution_id;
    ids[1] = by.contribution_id;
    {
        uint64_t before = (uint64_t)e->pc.real_inverse_calls;
        m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                         (lv_cell_id){0, 0, 0}, ids, 2u, NULL, m5r_op(e->seq++));
        err = begin_run(e, &q, &rep, &d);
        m5r_check(r, "dep.cycle_refused", err == LV_OK &&
                                              rep.phase == LV_REVOCATION_PHASE_REFUSED &&
                                              rep.verdict == LV_REVOCATION_VERDICT_REFUSED &&
                                              rep.complete == 0u && rep.cycle_len == 2u &&
                                              rep.cycle_ids[0] != 0u && rep.cycle_ids[1] != 0u &&
                                              (uint64_t)e->pc.real_inverse_calls == before &&
                                              item_of(e, rep.revocation_id, bx.contribution_id, &it) &&
                                              it.category == LV_REVOCATION_CAT_REFUSED &&
                                              basis_is(&it, LVMPS_REVOCATION_BASIS_DEPENDENCY_CYCLE),
                  "err=%u phase=%u cycle_len=%u", (unsigned)err, rep.phase, rep.cycle_len);
    }
    /* Cycle with ISOLATE policy -> isolated. */
    memset(&est, 0, sizeof(est));
    (void)lvmps_effect_ops_v1()->stats(e->fx, &est, NULL);
    predicted = est.contributions + 2u;
    m5r_check(r, "dep.contrib_x5", make_dep_contrib(e, predicted,
                                                    LV_EFFECT_DEP_DEPENDS_ON, &bx) != 0,
              "X5 failed");
    m5r_check(r, "dep.contrib_y5", make_dep_contrib(e, bx.contribution_id,
                                                    LV_EFFECT_DEP_DEPENDS_ON, &by) != 0,
              "Y5 failed");
    ids[0] = bx.contribution_id;
    ids[1] = by.contribution_id;
    mk_policy(&pol, (uint32_t)LV_REVOCATION_INDEPENDENCE_ISOLATE, 0u, 0u);
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 2u, &pol, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "dep.cycle_isolate", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_ISOLATED &&
                                          rep.verdict == LV_REVOCATION_VERDICT_ISOLATED &&
                                          rep.complete == 0u && e->isolate_n == 2u &&
                                          e->isolate_mode_seen == LV_REVOCATION_ISOLATE_COMBINATION,
              "err=%u phase=%u isolate_n=%u", (unsigned)err, rep.phase, e->isolate_n);
    (void)b1;
    (void)b2;
}

static void test_compensation(m5r_env *e, m5r_result *r)
{
    lv_effect_begin_result bf;
    lv_revocation_request q;
    lv_revocation_report rep;
    lv_revocation_policy pol;
    lv_diag d;
    lv_err err;
    uint64_t ids[1];
    uint32_t st = 0u;
    lv_revocation_item it;
    lv_revocation_comp_item ci;
    uint32_t cnt = 0u;
    unsigned long long qc = 0u;
    unsigned long long cc = 0u;
    unsigned long long vc = 0u;
    section(r, "cross-domain compensation-only + same-domain forward");
    memset(&d, 0, sizeof(d));
    m5r_check(r, "comp.host_open", m5r_host_open(e, "m5_deps_ext_comp.so") != 0,
              "host open failed");
    /* Foreign (template target domain differs) -> adapter COMPENSATED. */
    m5r_host_mode(e, M5_EXT_MODE_OK);
    m5r_check(r, "comp.foreign_contrib", m5r_contribute(e, &e->t_foreign, &bf, NULL) != 0,
              "foreign contrib failed");
    ids[0] = bf.contribution_id;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "comp.foreign_compensated", err == LV_OK &&
                                                  rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                                  rep.verdict == LV_REVOCATION_VERDICT_COMPLETE &&
                                                  rep.complete == 1u && rep.compensated == 1u &&
                                                  rep.undone == 0u && rep.pending == 0u &&
                                                  state_of(e, bf.contribution_id, &st) &&
                                                  st == LV_CONTRIBUTION_APPLIED &&
                                                  item_of(e, rep.revocation_id, bf.contribution_id, &it) &&
                                                  it.category == LV_REVOCATION_CAT_COMPENSATED &&
                                                  basis_is(&it, LVMPS_REVOCATION_BASIS_COMPENSATED) &&
                                                  it.evidence.len > 0u &&
                                                  (it.flags & LV_REVOCATION_ITEM_FLAG_COMPENSATION_ROUTE) != 0u &&
                                                  (it.flags & LV_REVOCATION_ITEM_FLAG_CROSS_DOMAIN) != 0u,
              "err=%u phase=%u compensated=%u undone=%u pending=%u %s", (unsigned)err,
              rep.phase, rep.compensated, rep.undone, rep.pending, m5r_detail(&d));
    memset(&ci, 0, sizeof(ci));
    memset(&d, 0, sizeof(d));
    m5r_check(r, "comp.list_row", lvmps_revocation_ops_v1()->list_compensations(
                                       lvmps_revocation_ops_v1()->ctx, rep.revocation_id,
                                       &ci, 1u, &cnt, &d) == LV_OK &&
                                       cnt == 1u && ci.struct_size == (uint32_t)sizeof(ci) &&
                                       ci.state == LV_COMPENSATION_STATE_COMPENSATED &&
                                       ci.evidence.len > 0u &&
                                       ci.contribution_id == bf.contribution_id,
              "cnt=%u state=%u", cnt, ci.state);
    if (e->plugin.get_counts != NULL) {
        e->plugin.get_counts(&qc, &cc, &vc);
    }
    m5r_check(r, "comp.adapter_called", cc >= 1u, "compensate count=%llu", cc);
    /* Pending -> later query COMPENSATED (bounded retry, no blind retry). */
    m5r_host_mode(e, M5_EXT_MODE_PENDING);
    m5r_check(r, "comp.pending_contrib", m5r_contribute(e, &e->t_foreign, &bf, NULL) != 0,
              "foreign2 contrib failed");
    ids[0] = bf.contribution_id;
    mk_policy(&pol, 0u, 0u, 2u);
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, &pol, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "comp.pending", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_PENDING &&
                                     rep.verdict == LV_REVOCATION_VERDICT_PENDING &&
                                     rep.complete == 0u && rep.pending == 1u &&
                                     rep.compensated == 0u && rep.undone == 0u &&
                                     item_of(e, rep.revocation_id, bf.contribution_id, &it) &&
                                     it.category == LV_REVOCATION_CAT_PENDING &&
                                     basis_is(&it, LVMPS_REVOCATION_BASIS_COMPENSATION_PENDING),
              "err=%u phase=%u pending=%u compensated=%u", (unsigned)err, rep.phase,
              rep.pending, rep.compensated);
    {
        int qbefore = e->query_calls;
        m5r_host_mode(e, M5_EXT_MODE_ALREADY);
        err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx,
                                             rep.revocation_id, m5r_now(), &rep, &d);
        m5r_check(r, "comp.query_resolves", err == LV_OK &&
                                                rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                                rep.complete == 1u && rep.compensated == 1u &&
                                                rep.pending == 0u && rep.retry_attempts >= 1u &&
                                                e->query_calls == qbefore + 1 &&
                                                item_of(e, rep.revocation_id, bf.contribution_id, &it) &&
                                                it.category == LV_REVOCATION_CAT_COMPENSATED,
                  "err=%u phase=%u comp=%u pending=%u qbefore=%d qafter=%d %s",
                  (unsigned)err, rep.phase, rep.compensated, rep.pending, qbefore,
                  e->query_calls, m5r_detail(&d));
    }
    /* REFUSED adapter outcome -> item refused, overall FAILED. */
    m5r_host_mode(e, M5_EXT_MODE_REFUSED);
    m5r_check(r, "comp.refused_contrib", m5r_contribute(e, &e->t_foreign, &bf, NULL) != 0,
              "foreign3 contrib failed");
    ids[0] = bf.contribution_id;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "comp.refused", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_FAILED &&
                                     rep.verdict == LV_REVOCATION_VERDICT_FAILED &&
                                     rep.refused == 1u && rep.complete == 0u &&
                                     item_of(e, rep.revocation_id, bf.contribution_id, &it) &&
                                     it.category == LV_REVOCATION_CAT_REFUSED &&
                                     basis_is(&it, LVMPS_REVOCATION_BASIS_COMPENSATION_REFUSED),
              "err=%u phase=%u refused=%u", (unsigned)err, rep.phase, rep.refused);
    /* FAILED adapter outcome -> residual, overall FAILED. */
    m5r_host_mode(e, M5_EXT_MODE_FAILED);
    m5r_check(r, "comp.failed_contrib", m5r_contribute(e, &e->t_foreign, &bf, NULL) != 0,
              "foreign4 contrib failed");
    ids[0] = bf.contribution_id;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "comp.failed_residual", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_FAILED &&
                                             rep.residual == 1u && rep.complete == 0u &&
                                             item_of(e, rep.revocation_id, bf.contribution_id, &it) &&
                                             it.category == LV_REVOCATION_CAT_RESIDUAL,
              "err=%u phase=%u residual=%u", (unsigned)err, rep.phase, rep.residual);
    /* Same-domain OUT_OF_BOUND goes through effects->dispose forward compensation. */
    m5r_host_mode(e, M5_EXT_MODE_OK);
    m5r_check(r, "comp.oob_contrib", m5r_contribute(e, &e->t_out, &bf, NULL) != 0,
              "oob contrib failed");
    ids[0] = bf.contribution_id;
    {
        int fbefore = e->pc.forward_calls;
        int ibefore = e->pc.real_inverse_calls;
        m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                         (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
        err = begin_run(e, &q, &rep, &d);
        m5r_check(r, "comp.oob_forward", err == LV_OK &&
                                             rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                             rep.complete == 1u && rep.compensated == 1u &&
                                             rep.undone == 0u &&
                                             e->pc.forward_calls == fbefore + 1 &&
                                             e->pc.real_inverse_calls == ibefore &&
                                             state_of(e, bf.contribution_id, &st) &&
                                             st == LV_CONTRIBUTION_COMPENSATED &&
                                             item_of(e, rep.revocation_id, bf.contribution_id, &it) &&
                                             it.category == LV_REVOCATION_CAT_COMPENSATED &&
                                             (it.flags & LV_REVOCATION_ITEM_FLAG_OUT_OF_BOUND) != 0u &&
                                             (it.flags & LV_REVOCATION_ITEM_FLAG_IN_BOUND) == 0u,
                  "err=%u phase=%u comp=%u undone=%u forward=%d inverse=%d fb=%d fc=%d st=%u cat=%u flags=%u %s",
                  (unsigned)err, rep.phase, rep.compensated, rep.undone,
                  e->pc.forward_calls - fbefore, e->pc.real_inverse_calls - ibefore,
                  fbefore, e->pc.forward_calls, (unsigned)st, (unsigned)it.category,
                  (unsigned)it.flags, m5r_detail(&d));
    }
    /* External effect kind -> adapter route (never in-bound inverse). */
    m5r_host_mode(e, M5_EXT_MODE_OK);
    m5r_check(r, "comp.ext_contrib", m5r_contribute(e, &e->t_ext, &bf, NULL) != 0,
              "ext contrib failed");
    ids[0] = bf.contribution_id;
    {
        int ibefore = e->pc.real_inverse_calls;
        m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                         (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
        err = begin_run(e, &q, &rep, &d);
        m5r_check(r, "comp.ext_adapter", err == LV_OK &&
                                             rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                             rep.compensated == 1u && rep.undone == 0u &&
                                             e->pc.real_inverse_calls == ibefore &&
                                             item_of(e, rep.revocation_id, bf.contribution_id, &it) &&
                                             (it.flags & LV_REVOCATION_ITEM_FLAG_EXTERNAL) != 0u &&
                                             it.category == LV_REVOCATION_CAT_COMPENSATED,
                  "err=%u phase=%u comp=%u", (unsigned)err, rep.phase, rep.compensated);
    }
}

static void test_skips(m5r_env *e, m5r_result *r)
{
    lv_effect_begin_result ba;
    lv_revocation_request q;
    lv_revocation_report rep;
    lv_diag d;
    lv_err err;
    uint64_t ids[1];
    uint32_t st = 0u;
    lv_revocation_item it;
    int ibefore;
    section(r, "skips, takeover, repeated revocation, terminal idempotence");
    memset(&d, 0, sizeof(d));
    /* REGISTERED (never applied) -> skipped unpublished with record evidence. */
    e->begin_only = 1;
    m5r_check(r, "skip.unpub_contrib", m5r_contribute(e, &e->t_in, &ba, NULL) != 0,
              "registered contrib failed");
    e->begin_only = 0;
    ids[0] = ba.contribution_id;
    ibefore = e->pc.real_inverse_calls;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "skip.unpublished", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                         rep.complete == 1u && rep.skipped == 1u &&
                                         rep.undone == 0u && rep.refused == 0u &&
                                         e->pc.real_inverse_calls == ibefore &&
                                         item_of(e, rep.revocation_id, ba.contribution_id, &it) &&
                                         it.category == LV_REVOCATION_CAT_SKIPPED &&
                                         basis_is(&it, LVMPS_REVOCATION_BASIS_UNPUBLISHED) &&
                                         it.evidence.len > 0u,
              "err=%u phase=%u skipped=%u", (unsigned)err, rep.phase, rep.skipped);
    /* Transferred contribution -> skipped takeover, never re-disposed. */
    m5r_check(r, "skip.takeover_contrib", m5r_contribute(e, &e->t_in, &ba, NULL) != 0,
              "takeover contrib failed");
    {
        lv_effect_transfer tr;
        lv_effect_transfer_result tres;
        static uint8_t tev[4] = {'T', 'A', 'K', 'E'};
        memset(&tr, 0, sizeof(tr));
        memset(&tres, 0, sizeof(tres));
        tr.struct_size = (uint32_t)sizeof(tr);
        tr.scope = e->c_owner;
        tr.domain_id = e->dom.domain_id;
        tr.execution_generation = 1u;
        tr.old_responsible = M5R_RESP;
        tr.new_responsible = "m5-new-owner";
        tr.old_control_generation = 1u;
        tr.new_control_generation = 2u;
        tr.contribution_ids = &ba.contribution_id;
        tr.contribution_count = 1u;
        tr.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
        tr.acceptance_ref = "accept.m5r";
        tr.takeover_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
        tr.takeover_evidence.version = 1u;
        tr.takeover_evidence.data = tev;
        tr.takeover_evidence.len = 4u;
        tr.now = m5r_now();
        m5r_check(r, "skip.transfer", lvmps_effect_ops_v1()->transfer_responsibility(
                                          e->fx, &tr, &tres, &d) == LV_OK,
                  "transfer failed: %s", m5r_detail(&d));
    }
    ids[0] = ba.contribution_id;
    ibefore = e->pc.real_inverse_calls;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "skip.takeover", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                      rep.complete == 1u && rep.skipped == 1u &&
                                      rep.undone == 0u &&
                                      e->pc.real_inverse_calls == ibefore &&
                                      state_of(e, ba.contribution_id, &st) &&
                                      st == LV_CONTRIBUTION_APPLIED &&
                                      item_of(e, rep.revocation_id, ba.contribution_id, &it) &&
                                      it.category == LV_REVOCATION_CAT_SKIPPED &&
                                      basis_is(&it, LVMPS_REVOCATION_BASIS_TAKEOVER) &&
                                      it.handover_ref != 0u && it.evidence.len > 0u,
              "err=%u phase=%u skipped=%u inverse_delta=%d", (unsigned)err, rep.phase,
              rep.skipped, e->pc.real_inverse_calls - ibefore);
    /* Repeated revocation of an already undone contribution: skipped, not re-run. */
    m5r_check(r, "skip.again_contrib", m5r_contribute(e, &e->t_in, &ba, NULL) != 0,
              "again contrib failed");
    ids[0] = ba.contribution_id;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "skip.first_undo", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                        rep.undone == 1u && rep.complete == 1u,
              "err=%u phase=%u undone=%u", (unsigned)err, rep.phase, rep.undone);
    ibefore = e->pc.real_inverse_calls;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "skip.already_settled", err == LV_OK &&
                                              rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                              rep.complete == 1u && rep.skipped == 1u &&
                                              rep.undone == 0u &&
                                              e->pc.real_inverse_calls == ibefore &&
                                              item_of(e, rep.revocation_id, ba.contribution_id, &it) &&
                                              it.category == LV_REVOCATION_CAT_SKIPPED &&
                                              basis_is(&it, LVMPS_REVOCATION_BASIS_ALREADY_SETTLED) &&
                                              it.evidence.len > 0u,
              "err=%u phase=%u skipped=%u undone=%u", (unsigned)err, rep.phase,
              rep.skipped, rep.undone);
    /* Terminal run is a report-only no-op. */
    err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx,
                                         rep.revocation_id, m5r_now(), &rep, &d);
    m5r_check(r, "skip.terminal_noop", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                            rep.complete == 1u &&
                                            e->pc.real_inverse_calls == ibefore,
              "err=%u phase=%u", (unsigned)err, rep.phase);
}

static void test_unknown(m5r_env *e, m5r_result *r)
{
    lv_effect_begin_result ba;
    lv_revocation_request q;
    lv_revocation_report rep;
    lv_diag d;
    lv_err err;
    uint64_t ids[1];
    uint64_t d0;
    lv_revocation_item it;
    section(r, "unknown/pending, evidence resolve, residual and refusal");
    memset(&d, 0, sizeof(d));
    m5r_check(r, "unk.contrib", m5r_contribute(e, &e->t_in, &ba, NULL) != 0, "contrib failed");
    ids[0] = ba.contribution_id;
    e->pc.mode = 2;
    d0 = dispose_calls(e);
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "unk.pending", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_PENDING &&
                                    rep.verdict == LV_REVOCATION_VERDICT_PENDING &&
                                    rep.complete == 0u && rep.pending == 1u &&
                                    rep.undone == 0u && rep.residual == 0u &&
                                    dispose_calls(e) == d0 + 1u &&
                                    item_of(e, rep.revocation_id, ba.contribution_id, &it) &&
                                    it.category == LV_REVOCATION_CAT_PENDING &&
                                    basis_is(&it, LVMPS_REVOCATION_BASIS_PENDING) &&
                                    it.attempts == 1u,
              "err=%u phase=%u pending=%u residual=%u %s", (unsigned)err, rep.phase,
              rep.pending, rep.residual, m5r_detail(&d));
    e->pc.mode = 0;
    err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx,
                                         rep.revocation_id, m5r_now(), &rep, &d);
    m5r_check(r, "unk.no_blind_retry", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_PENDING &&
                                          rep.complete == 0u && dispose_calls(e) == d0 + 1u,
              "err=%u phase=%u dispose_delta=%llu", (unsigned)err, rep.phase,
              (unsigned long long)(dispose_calls(e) - d0));
    m5r_check(r, "unk.resolve", resolve_committed(e, ba.contribution_id) != 0, "resolve failed");
    err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx,
                                         rep.revocation_id, m5r_now(), &rep, &d);
    m5r_check(r, "unk.after_evidence_complete", err == LV_OK &&
                                                    rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                                    rep.complete == 1u && rep.undone == 1u &&
                                                    rep.pending == 0u &&
                                                    dispose_calls(e) == d0 + 2u,
              "err=%u phase=%u undone=%u dispose_delta=%llu", (unsigned)err, rep.phase,
              rep.undone, (unsigned long long)(dispose_calls(e) - d0));
    /* Partial / residual inverse -> RESIDUAL, FAILED. */
    m5r_check(r, "res.contrib", m5r_contribute(e, &e->t_in, &ba, NULL) != 0, "contrib failed");
    ids[0] = ba.contribution_id;
    e->pc.mode = 3;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "res.partial_residual", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_FAILED &&
                                             rep.verdict == LV_REVOCATION_VERDICT_FAILED &&
                                             rep.residual == 1u && rep.complete == 0u &&
                                             item_of(e, rep.revocation_id, ba.contribution_id, &it) &&
                                             it.category == LV_REVOCATION_CAT_RESIDUAL &&
                                             basis_is(&it, LVMPS_REVOCATION_BASIS_RESIDUAL),
              "err=%u phase=%u residual=%u", (unsigned)err, rep.phase, rep.residual);
    /* FAILED inverse (effect maps to UNKNOWN+RESIDUAL) -> residual, never complete. */
    m5r_check(r, "fail.contrib", m5r_contribute(e, &e->t_in, &ba, NULL) != 0, "contrib failed");
    ids[0] = ba.contribution_id;
    e->pc.mode = 4;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "fail.residual_not_complete", err == LV_OK &&
                                                   rep.phase == LV_REVOCATION_PHASE_FAILED &&
                                                   rep.complete == 0u &&
                                                   (rep.residual == 1u || rep.pending == 1u) &&
                                                   rep.undone == 0u,
              "err=%u phase=%u residual=%u pending=%u", (unsigned)err, rep.phase,
              rep.residual, rep.pending);
    /* Refused inverse -> REFUSED, FAILED. */
    m5r_check(r, "ref.contrib", m5r_contribute(e, &e->t_in, &ba, NULL) != 0, "contrib failed");
    ids[0] = ba.contribution_id;
    e->pc.mode = 1;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "ref.refused_effect", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_FAILED &&
                                           rep.refused == 1u && rep.undone == 0u &&
                                           item_of(e, rep.revocation_id, ba.contribution_id, &it) &&
                                           it.category == LV_REVOCATION_CAT_REFUSED &&
                                           basis_is(&it, LVMPS_REVOCATION_BASIS_REFUSED_EFFECT),
              "err=%u phase=%u refused=%u", (unsigned)err, rep.phase, rep.refused);
    e->pc.mode = 0;
}

static void test_scope(m5r_env *e, m5r_result *r)
{
    lv_effect_begin_result ba;
    lv_revocation_request q;
    lv_revocation_report rep;
    lv_diag d;
    lv_err err;
    lv_revocation_item it;
    uint64_t before;
    section(r, "responsibility scope incomplete / mismatched");
    memset(&d, 0, sizeof(d));
    m5r_check(r, "scope.contrib", m5r_contribute(e, &e->t_in, &ba, NULL) != 0, "contrib failed");
    e->collect_ids[0] = ba.contribution_id;
    e->collect_n = 1u;
    e->collect_complete = 0;
    before = (uint64_t)e->pc.real_inverse_calls;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_TASK, e->c_owner,
                     NULL, 0u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "scope.incomplete_refused", err == LV_OK &&
                                                 rep.phase == LV_REVOCATION_PHASE_REFUSED &&
                                                 rep.verdict == LV_REVOCATION_VERDICT_REFUSED &&
                                                 rep.scope_incomplete == 1u &&
                                                 rep.scope_complete == 0u && rep.complete == 0u &&
                                                 rep.items_total == 0u && rep.undone == 0u &&
                                                 (uint64_t)e->pc.real_inverse_calls == before,
              "err=%u phase=%u incomplete=%u items=%u", (unsigned)err, rep.phase,
              rep.scope_incomplete, rep.items_total);
    /* collect over capacity -> refused, not a partial set. */
    e->collect_err = LV_E_ARENA_FULL;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_TASK, e->c_owner,
                     NULL, 0u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "scope.arena_full_refused", err == LV_OK &&
                                                 rep.phase == LV_REVOCATION_PHASE_REFUSED &&
                                                 rep.scope_incomplete == 1u &&
                                                 (uint64_t)e->pc.real_inverse_calls == before,
              "err=%u phase=%u incomplete=%u", (unsigned)err, rep.phase,
              rep.scope_incomplete);
    e->collect_err = 0;
    e->collect_complete = 1;
    /* collect claims complete but the contribution record is unknown. */
    e->collect_ids[0] = 987654321ull;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_TASK, e->c_owner,
                     NULL, 0u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "scope.unknown_id_refused", err == LV_OK &&
                                                 rep.phase == LV_REVOCATION_PHASE_REFUSED &&
                                                 rep.scope_incomplete == 1u &&
                                                 rep.items_total == 1u && rep.refused == 1u &&
                                                 rep.undone == 0u &&
                                                 item_of(e, rep.revocation_id, 987654321ull, &it) &&
                                                 it.category == LV_REVOCATION_CAT_REFUSED &&
                                                 basis_is(&it, LVMPS_REVOCATION_BASIS_SCOPE_MISMATCH) &&
                                                 (uint64_t)e->pc.real_inverse_calls == before,
              "err=%u phase=%u items=%u refused=%u", (unsigned)err, rep.phase,
              rep.items_total, rep.refused);
    /* collect hook failure propagates. */
    e->collect_ids[0] = ba.contribution_id;
    e->collect_err = LV_E_NOT_READY;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_TASK, e->c_owner,
                     NULL, 0u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "scope.collect_hook_error", err == LV_E_NOT_READY &&
                                                  d.detail != NULL &&
                                                  strcmp(d.detail, LVMPS_REVOCATION_DETAIL_SCOPE) == 0,
              "err=%u detail=%s", (unsigned)err, m5r_detail(&d));
    e->collect_err = 0;
    /* INIT_CANCEL requires an execution generation. */
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_INIT_CANCEL, e->c_owner,
                     NULL, 0u, NULL, m5r_op(e->seq++));
    q.execution_generation = 0u;
    err = lvmps_revocation_ops_v1()->begin(lvmps_revocation_ops_v1()->ctx, &q,
                                           &rep, &d);
    m5r_check(r, "scope.init_cancel_gen_required", err == LV_E_INTERNAL &&
                                                        d.detail != NULL &&
                                                        strcmp(d.detail, LVMPS_REVOCATION_DETAIL_ARGS) == 0,
              "err=%u detail=%s", (unsigned)err, m5r_detail(&d));
}

static uint64_t rd64le(const uint8_t *p)
{
    uint64_t v = 0u;
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

static void test_export_resume(m5r_env *e, m5r_result *r)
{
    lv_effect_begin_result ba;
    lv_revocation_request q;
    lv_revocation_report rep;
    lv_revocation_config cfg;
    lv_diag d;
    lv_err err;
    uint64_t ids[1];
    uint64_t id;
    uint8_t *snap = NULL;
    uint8_t *tamper = NULL;
    size_t snap_len = 0u;
    lv_bytes_out bo;
    lv_bytes_in bi;
    lv_revocation_stats stt;
    uint64_t inv_before;
    section(r, "export / resume");
    memset(&d, 0, sizeof(d));
    m5r_check(r, "resume.contrib", m5r_contribute(e, &e->t_in, &ba, NULL) != 0, "contrib failed");
    ids[0] = ba.contribution_id;
    e->collect_ids[0] = ba.contribution_id;
    e->collect_n = 1u;
    e->collect_complete = 1;
    e->probe_in_flight = 1u;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_TASK, e->c_owner,
                     NULL, 0u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "resume.freezing", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_FREEZING,
              "err=%u phase=%u", (unsigned)err, rep.phase);
    id = rep.revocation_id;
    memset(&bo, 0, sizeof(bo));
    err = lvmps_revocation_ops_v1()->export_state(lvmps_revocation_ops_v1()->ctx, id,
                                                  &bo, &d);
    m5r_check(r, "resume.export_short", err == LV_E_ARENA_FULL && bo.len > 48u &&
                                            d.detail != NULL &&
                                            strcmp(d.detail, LVMPS_REVOCATION_DETAIL_LIST) == 0 &&
                                            d.reason == LV_REASON_CAPACITY,
              "err=%u len=%zu detail=%s", (unsigned)err, bo.len, m5r_detail(&d));
    snap_len = bo.len;
    snap = (uint8_t *)malloc(snap_len);
    memset(snap, 0, snap_len);
    bo.buf = snap;
    bo.cap = snap_len;
    bo.len = 0u;
    err = lvmps_revocation_ops_v1()->export_state(lvmps_revocation_ops_v1()->ctx, id,
                                                  &bo, &d);
    m5r_check(r, "resume.export", err == LV_OK && bo.len == snap_len &&
                                      memcmp(snap, LVMPS_REVOCATION_STATE_MAGIC, 8u) == 0 &&
                                      snap[8] == 1u && snap[12] == 1u &&
                                      lvmps_fnv1a64(snap + 48u, snap_len - 48u) ==
                                          rd64le(snap + 40u) &&
                                      rd64le(snap + 24u) == (uint64_t)snap_len,
              "err=%u len=%zu", (unsigned)err, bo.len);
    /* Simulated restart: reset the service, reconfigure, resume from bytes. */
    lvmps_revocation_internal_reset();
    e->probe_in_flight = 0u;
    memset(&d, 0, sizeof(d));
    err = m5r_configure(e, &cfg, &d);
    m5r_check(r, "resume.reconfigure", err == LV_OK, "reconfigure failed: %s",
              m5r_detail(&d));
    memset(&bi, 0, sizeof(bi));
    bi.ptr = snap;
    bi.len = snap_len;
    memset(&rep, 0, sizeof(rep));
    err = lvmps_revocation_ops_v1()->resume(lvmps_revocation_ops_v1()->ctx, &bi,
                                            &rep, &d);
    m5r_check(r, "resume.restore", err == LV_OK && rep.revocation_id == id &&
                                       rep.phase == LV_REVOCATION_PHASE_FREEZING &&
                                       rep.scope == LV_REVOCATION_SCOPE_TASK &&
                                       rep.complete == 0u && rep.items_total == 0u,
              "err=%u phase=%u id=%llu %s", (unsigned)err, rep.phase,
              (unsigned long long)rep.revocation_id, m5r_detail(&d));
    /* Resume again on the active id: report only, no second execution. */
    memset(&rep, 0, sizeof(rep));
    err = lvmps_revocation_ops_v1()->resume(lvmps_revocation_ops_v1()->ctx, &bi,
                                            &rep, &d);
    m5r_check(r, "resume.active_idempotent", err == LV_OK && rep.revocation_id == id &&
                                                 rep.phase == LV_REVOCATION_PHASE_FREEZING,
              "err=%u phase=%u", (unsigned)err, rep.phase);
    /* Corrupted snapshot fails closed with recovery_missing and changes nothing. */
    tamper = (uint8_t *)malloc(snap_len);
    memcpy(tamper, snap, snap_len);
    tamper[snap_len - 1u] ^= 0x5Au;
    memset(&bi, 0, sizeof(bi));
    bi.ptr = tamper;
    bi.len = snap_len;
    memset(&rep, 0, sizeof(rep));
    err = lvmps_revocation_ops_v1()->resume(lvmps_revocation_ops_v1()->ctx, &bi,
                                            &rep, &d);
    {
        lv_diag d2;
        memset(&d2, 0, sizeof(d2));
        memset(&stt, 0, sizeof(stt));
        stt.struct_size = (uint32_t)sizeof(stt);
        (void)lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx, &stt, &d2);
    }
    m5r_check(r, "resume.corrupt_missing", err == LV_E_NOT_READY &&
                                               d.reason == LV_REASON_NOT_READY &&
                                               d.detail != NULL &&
                                               strcmp(d.detail, LVMPS_REVOCATION_DETAIL_RECOVERY_MISSING) == 0 &&
                                               stt.recovery_missing == 1u && stt.revocations == 1u,
              "err=%u detail=%s rev=%u missing=%llu", (unsigned)err, m5r_detail(&d),
              stt.revocations, (unsigned long long)stt.recovery_missing);
    free(tamper);
    tamper = NULL;
    /* Advance the restored record to COMPLETED. */
    inv_before = (uint64_t)e->pc.real_inverse_calls;
    err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx, id,
                                         m5r_now(), &rep, &d);
    m5r_check(r, "resume.advance_complete", err == LV_OK &&
                                                rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                                rep.complete == 1u && rep.undone == 1u &&
                                                (uint64_t)e->pc.real_inverse_calls == inv_before + 1u,
              "err=%u phase=%u undone=%u", (unsigned)err, rep.phase, rep.undone);
    /* Old snapshot conflicts with the progressed active record. */
    memset(&bi, 0, sizeof(bi));
    bi.ptr = snap;
    bi.len = snap_len;
    err = lvmps_revocation_ops_v1()->resume(lvmps_revocation_ops_v1()->ctx, &bi,
                                            &rep, &d);
    memset(&stt, 0, sizeof(stt));
    stt.struct_size = (uint32_t)sizeof(stt);
    {
        lv_diag d2;
        memset(&d2, 0, sizeof(d2));
        (void)lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx, &stt, &d2);
    }
    m5r_check(r, "resume.conflict", err == LV_E_TYPE_MISMATCH &&
                                        d.reason == LV_REASON_VERSION_MISMATCH &&
                                        d.detail != NULL &&
                                        strcmp(d.detail, LVMPS_REVOCATION_DETAIL_RECOVERY_CONFLICT) == 0 &&
                                        stt.recovery_conflict == 1u,
              "err=%u detail=%s conflicts=%llu", (unsigned)err, m5r_detail(&d),
              (unsigned long long)stt.recovery_conflict);
    free(snap);
    snap = NULL;
    /* Pending resume: PENDING items are re-read; no blind re-execution. */
    lvmps_revocation_internal_reset();
    memset(&d, 0, sizeof(d));
    err = m5r_configure(e, &cfg, &d);
    m5r_check(r, "resume2.reconfigure", err == LV_OK, "reconfigure failed");
    m5r_check(r, "resume2.contrib", m5r_contribute(e, &e->t_in, &ba, NULL) != 0, "contrib failed");
    ids[0] = ba.contribution_id;
    e->pc.mode = 2;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, &d);
    m5r_check(r, "resume2.pending", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_PENDING &&
                                         rep.pending == 1u && rep.complete == 0u,
              "err=%u phase=%u pending=%u", (unsigned)err, rep.phase, rep.pending);
    id = rep.revocation_id;
    memset(&bo, 0, sizeof(bo));
    (void)lvmps_revocation_ops_v1()->export_state(lvmps_revocation_ops_v1()->ctx, id, &bo, &d);
    snap_len = bo.len;
    snap = (uint8_t *)malloc(snap_len);
    bo.buf = snap;
    bo.cap = snap_len;
    err = lvmps_revocation_ops_v1()->export_state(lvmps_revocation_ops_v1()->ctx, id, &bo, &d);
    m5r_check(r, "resume2.export", err == LV_OK && bo.len == snap_len, "export failed");
    lvmps_revocation_internal_reset();
    memset(&d, 0, sizeof(d));
    (void)m5r_configure(e, &cfg, &d);
    memset(&bi, 0, sizeof(bi));
    bi.ptr = snap;
    bi.len = snap_len;
    memset(&rep, 0, sizeof(rep));
    err = lvmps_revocation_ops_v1()->resume(lvmps_revocation_ops_v1()->ctx, &bi,
                                            &rep, &d);
    m5r_check(r, "resume2.restore_pending", err == LV_OK &&
                                                rep.phase == LV_REVOCATION_PHASE_PENDING &&
                                                rep.pending == 1u && rep.complete == 0u,
              "err=%u phase=%u pending=%u %s", (unsigned)err, rep.phase, rep.pending,
              m5r_detail(&d));
    e->pc.mode = 0;
    err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx, id,
                                         m5r_now(), &rep, &d);
    memset(&stt, 0, sizeof(stt));
    stt.struct_size = (uint32_t)sizeof(stt);
    (void)lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx, &stt, &d);
    m5r_check(r, "resume2.pending_no_blind_retry", err == LV_OK &&
                                                       rep.phase == LV_REVOCATION_PHASE_PENDING &&
                                                       rep.complete == 0u && stt.dispose_calls == 0u,
              "err=%u phase=%u dispose=%llu", (unsigned)err, rep.phase,
              (unsigned long long)stt.dispose_calls);
    m5r_check(r, "resume2.resolve", resolve_committed(e, ba.contribution_id) != 0, "resolve failed");
    err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx, id,
                                         m5r_now(), &rep, &d);
    memset(&stt, 0, sizeof(stt));
    stt.struct_size = (uint32_t)sizeof(stt);
    (void)lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx, &stt, &d);
    m5r_check(r, "resume2.complete_after_evidence", err == LV_OK &&
                                                       rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                                       rep.complete == 1u && rep.undone == 1u &&
                                                       stt.dispose_calls == 1u,
              "err=%u phase=%u undone=%u dispose=%llu", (unsigned)err, rep.phase,
              rep.undone, (unsigned long long)stt.dispose_calls);
    free(snap);
}

int main(void)
{
    m5r_env e;
    m5r_result r;
    lv_revocation_config cfg;
    lv_diag d;
    memset(&r, 0, sizeof(r));
    memset(&d, 0, sizeof(d));
    if (m5r_env_open(&e) != LV_OK) {
        printf("env open failed\n");
        return 1;
    }
    if (m5r_configure(&e, &cfg, &d) != LV_OK) {
        printf("configure failed: %u %s\n", (unsigned)d.status, m5r_detail(&d));
        return 1;
    }
    test_dependency(&e, &r);
    test_compensation(&e, &r);
    test_skips(&e, &r);
    test_unknown(&e, &r);
    test_scope(&e, &r);
    test_export_resume(&e, &r);
    m5r_env_close(&e);
    return m5r_finish(&r, "m5_revocation_flow_test");
}

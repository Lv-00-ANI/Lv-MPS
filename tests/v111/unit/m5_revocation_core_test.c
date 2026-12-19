/* M5.B unit: selective revocation orchestration with the real M6a effect
 * service, real M5 deps/view service and the real dependency compensation
 * host/fixture adapter. Covers: configure contract, responsibility scope with
 * deps-driven drain, selective independence proof/deny/isolate, shared-write
 * policy, dependency order/pause/cycle, cross-domain compensation-only route,
 * same-domain forward compensation, skip/takeover/unpublished, unknown ->
 * evidence -> retry, residual/refusal and export/resume. */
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
                        lv_revocation_report *rep, uint64_t *out_id,
                        lv_diag *d)
{
    lv_err err = lvmps_revocation_ops_v1()->begin(lvmps_revocation_ops_v1()->ctx,
                                                  q, rep, d);
    if (err != LV_OK) {
        return err;
    }
    if (out_id != NULL) {
        *out_id = rep->revocation_id;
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

__attribute__((unused)) static int resolve_committed(m5r_env *e, uint64_t cid)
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
    rr.disposal_record_id = 0u;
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

static int item_at(m5r_env *e, uint64_t id, uint32_t idx, lv_revocation_item *it)
{
    uint32_t count = 0u;
    lv_diag d;
    lv_revocation_item rows[16];
    memset(&d, 0, sizeof(d));
    memset(rows, 0, sizeof(rows));
    if (lvmps_revocation_ops_v1()->list_report_items(
            lvmps_revocation_ops_v1()->ctx, id, rows, 16u, &count, &d) != LV_OK ||
        idx >= count || count > 16u) {
        printf("list_report_items failed: count=%u %s\n", count, m5r_detail(&d));
        return 0;
    }
    *it = rows[idx];
    return 1;
}

static void test_configure(m5r_env *e, m5r_result *r)
{
    lv_revocation_config cfg;
    lv_revocation_config good;
    lv_diag d;
    lv_err err;
    section(r, "configure");
    memset(&d, 0, sizeof(d));
    err = lvmps_revocation_ops_v1()->configure(lvmps_revocation_ops_v1()->ctx,
                                               NULL, &d);
    m5r_check(r, "cfg.null", err == LV_E_INTERNAL &&
                                 d.detail != NULL &&
                                 strcmp(d.detail, LVMPS_REVOCATION_DETAIL_ARGS) == 0,
              "err=%u detail=%s", (unsigned)err, m5r_detail(&d));
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    err = lvmps_revocation_ops_v1()->configure(lvmps_revocation_ops_v1()->ctx,
                                               &cfg, &d);
    m5r_check(r, "cfg.no_effects", err == LV_E_NOT_READY && d.detail != NULL &&
                                       strcmp(d.detail, LVMPS_REVOCATION_DETAIL_CONFIG) == 0,
              "err=%u detail=%s", (unsigned)err, m5r_detail(&d));
    m5r_fill_config(e, &cfg);
    cfg.authorize = NULL;
    err = lvmps_revocation_ops_v1()->configure(lvmps_revocation_ops_v1()->ctx,
                                               &cfg, &d);
    m5r_check(r, "cfg.no_authorize", err == LV_E_NOT_READY && d.detail != NULL &&
                                         strcmp(d.detail, LVMPS_REVOCATION_DETAIL_CONFIG) == 0,
              "err=%u detail=%s", (unsigned)err, m5r_detail(&d));
    m5r_fill_config(e, &cfg);
    cfg.max_retries = 9u;
    err = lvmps_revocation_ops_v1()->configure(lvmps_revocation_ops_v1()->ctx,
                                               &cfg, &d);
    m5r_check(r, "cfg.bounds", err == LV_E_INTERNAL && d.detail != NULL &&
                                   strcmp(d.detail, LVMPS_REVOCATION_DETAIL_ARGS) == 0,
              "err=%u detail=%s", (unsigned)err, m5r_detail(&d));
    err = m5r_configure(e, &good, &d);
    m5r_check(r, "cfg.ok", err == LV_OK, "configure failed: %u %s",
              (unsigned)d.status, m5r_detail(&d));
    err = lvmps_revocation_ops_v1()->configure(lvmps_revocation_ops_v1()->ctx,
                                               &good, &d);
    m5r_check(r, "cfg.twice", err == LV_E_NOT_READY && d.detail != NULL &&
                                  strcmp(d.detail, LVMPS_REVOCATION_DETAIL_CONFIG) == 0,
              "err=%u detail=%s", (unsigned)err, m5r_detail(&d));
}

static void test_responsibility(m5r_env *e, m5r_result *r)
{
    lv_effect_begin_result ba;
    lv_effect_begin_result bb;
    lv_contribution_record ra;
    lv_contribution_record rb;
    lv_revocation_request q;
    lv_revocation_report rep;
    lv_diag d;
    lv_err err;
    uint64_t id = 0u;
    uint64_t ids[2];
    uint32_t st = 0u;
    lv_revocation_item it;
    lv_revocation_stats stt;
    lv_view_info vi;
    section(r, "responsibility scope + real deps drain");
    m5r_check(r, "resp.deps_setup", m5r_deps_setup(e) == LV_OK, "deps setup failed");
    m5r_check(r, "resp.deps_view", e->deps->get_view(e->deps->ctx, e->c_cons, &vi, &d) == LV_OK &&
                                        vi.epoch == 1u && vi.committed_count == 1u,
              "view epoch=%llu count=%u detail=%s", (unsigned long long)vi.epoch,
              vi.committed_count, m5r_detail(&d));
    m5r_check(r, "resp.contrib_a", m5r_contribute(e, &e->t_in, &ba, &ra) != 0, "A failed");
    m5r_check(r, "resp.contrib_b", m5r_contribute(e, &e->t_in, &bb, &rb) != 0, "B failed");
    memset(&d, 0, sizeof(d));
    e->collect_ids[0] = ba.contribution_id;
    e->collect_ids[1] = bb.contribution_id;
    e->collect_n = 2u;
    e->collect_complete = 1;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_TASK, e->c_owner,
                     NULL, 0u, NULL, m5r_op(e->seq++));
    memset(&rep, 0, sizeof(rep));
    err = lvmps_revocation_ops_v1()->begin(lvmps_revocation_ops_v1()->ctx, &q,
                                           &rep, &d);
    m5r_check(r, "resp.begin", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_REQUESTED &&
                                   rep.revocation_id != 0u && rep.items_total == 0u,
              "err=%u phase=%u", (unsigned)err, rep.phase);
    id = rep.revocation_id;
    err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx, id,
                                         m5r_now(), &rep, &d);
    m5r_check(r, "resp.freezing", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_FREEZING &&
                                      rep.drain_counts.in_flight == 1u &&
                                      rep.drain_counts.delayed_writes == 0u &&
                                      rep.drain_counts.background == 0u,
              "err=%u phase=%u in_flight=%llu", (unsigned)err, rep.phase,
              (unsigned long long)rep.drain_counts.in_flight);
    m5r_check(r, "resp.freezing_no_inverse", e->pc.real_inverse_calls == 0 &&
                                                 rep.items_total == 0u &&
                                                 e->collect_calls == 0,
              "inverse=%d items=%u collect=%d", e->pc.real_inverse_calls,
              rep.items_total, e->collect_calls);
    m5r_check(r, "resp.deps_drain", m5r_deps_drain(e) == LV_OK, "drain failed");
    err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx, id,
                                         m5r_now(), &rep, &d);
    m5r_check(r, "resp.complete", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                      rep.verdict == LV_REVOCATION_VERDICT_COMPLETE &&
                                      rep.complete == 1u && rep.items_total == 2u &&
                                      rep.undone == 2u && rep.skipped == 0u &&
                                      rep.refused == 0u && rep.residual == 0u &&
                                      rep.compensated == 0u && rep.pending == 0u,
              "err=%u phase=%u verdict=%u complete=%u total=%u undone=%u refused=%u residual=%u pending=%u",
              (unsigned)err, rep.phase, rep.verdict, rep.complete, rep.items_total,
              rep.undone, rep.refused, rep.residual, rep.pending);
    m5r_check(r, "resp.inverse_once_each", e->pc.real_inverse_calls == 2,
              "inverse=%d", e->pc.real_inverse_calls);
    m5r_check(r, "resp.effect_state", state_of(e, ba.contribution_id, &st) && st == LV_CONTRIBUTION_UNDONE &&
                                          state_of(e, bb.contribution_id, &st) && st == LV_CONTRIBUTION_UNDONE,
              "effect state not UNDONE");
    m5r_check(r, "resp.digest", rep.frozen_digest != 0u && rep.scope_complete == 1u &&
                                    rep.scope_incomplete == 0u && rep.frozen_at.ns != 0u &&
                                    rep.evidence.len > 0u,
              "digest=%llu scope_complete=%u evlen=%zu",
              (unsigned long long)rep.frozen_digest, rep.scope_complete,
              rep.evidence.len);
    m5r_check(r, "resp.item0", item_at(e, id, 0u, &it) &&
                                   it.category == LV_REVOCATION_CAT_UNDONE &&
                                   it.basis != NULL &&
                                   strcmp(it.basis, LVMPS_REVOCATION_BASIS_UNDONE) == 0 &&
                                   it.evidence.len > 0u && it.attempts >= 1u &&
                                   it.contribution_id == ba.contribution_id &&
                                   (it.flags & LV_REVOCATION_ITEM_FLAG_IN_BOUND) != 0u,
              "item0 bad");
    memset(&stt, 0, sizeof(stt));
    stt.struct_size = (uint32_t)sizeof(stt);
    m5r_check(r, "resp.stats", lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx,
                                                               &stt, &d) == LV_OK &&
                                   stt.revocations >= 1u && stt.completed >= 1u &&
                                   stt.items >= 2u && stt.undone >= 2u &&
                                   stt.dispose_calls >= 2u && stt.isolates == 0u,
              "stats rev=%u comp=%u items=%llu undone=%llu dispose=%llu",
              stt.revocations, stt.completed, (unsigned long long)stt.items,
              (unsigned long long)stt.undone, (unsigned long long)stt.dispose_calls);
    (void)ids;
}

static void test_selective(m5r_env *e, m5r_result *r)
{
    lv_effect_begin_result ba;
    lv_effect_begin_result bb;
    lv_effect_begin_result bc;
    lv_contribution_record ra;
    lv_contribution_record rb;
    lv_contribution_record rc;
    lv_revocation_request q;
    lv_revocation_report rep;
    lv_revocation_policy pol;
    lv_diag d;
    lv_err err;
    uint64_t ids[1];
    uint32_t st = 0u;
    int before;
    lv_revocation_item it;
    section(r, "selective CONTRIBUTIONS independence");
    m5r_check(r, "sel.contribs", m5r_contribute(e, &e->t_in, &ba, &ra) != 0 &&
                                      m5r_contribute(e, &e->t_in, &bb, &rb) != 0 &&
                                      m5r_contribute(e, &e->t_in, &bc, &rc) != 0,
              "contributions failed");
    ids[0] = ba.contribution_id;
    e->indep_other_n = 2u;
    e->indep_other_ids[0] = bb.contribution_id;
    e->indep_other_ids[1] = bc.contribution_id;
    e->indep_variant = 0;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    memset(&d, 0, sizeof(d));
    memset(&rep, 0, sizeof(rep));
    before = e->pc.real_inverse_calls;
    err = begin_run(e, &q, &rep, NULL, &d);
    m5r_check(r, "sel.proven_complete", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                             rep.complete == 1u && rep.undone == 1u &&
                                             rep.independence_status == LV_INDEPENDENCE_PROVEN &&
                                             rep.items_total == 1u && e->independence_calls >= 1,
              "err=%u phase=%u complete=%u undone=%u indep=%u %s", (unsigned)err,
              rep.phase, rep.complete, rep.undone, rep.independence_status,
              m5r_detail(&d));
    m5r_check(r, "sel.only_b_undone", e->pc.real_inverse_calls == before + 1 &&
                                          state_of(e, ba.contribution_id, &st) && st == LV_CONTRIBUTION_UNDONE &&
                                          state_of(e, bb.contribution_id, &st) && st == LV_CONTRIBUTION_APPLIED &&
                                          state_of(e, bc.contribution_id, &st) && st == LV_CONTRIBUTION_APPLIED,
              "inverse delta=%d", e->pc.real_inverse_calls - before);
    /* DENY (default): no evidence -> refused, zero execution. */
    m5r_check(r, "sel.contribs2", m5r_contribute(e, &e->t_in, &ba, &ra) != 0 &&
                                      m5r_contribute(e, &e->t_in, &bb, &rb) != 0 &&
                                      m5r_contribute(e, &e->t_in, &bc, &rc) != 0,
              "contributions failed");
    ids[0] = ba.contribution_id;
    e->indep_other_ids[0] = bb.contribution_id;
    e->indep_other_ids[1] = bc.contribution_id;
    e->indep_variant = 1;
    before = e->pc.real_inverse_calls;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, NULL, &d);
    m5r_check(r, "sel.deny_refused", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_REFUSED &&
                                         rep.verdict == LV_REVOCATION_VERDICT_REFUSED &&
                                         rep.complete == 0u && rep.undone == 0u &&
                                         rep.refused == 1u && rep.items_total == 1u &&
                                         rep.independence_status == LV_INDEPENDENCE_NOT_PROVEN &&
                                         e->pc.real_inverse_calls == before,
              "err=%u phase=%u verdict=%u refused=%u indep=%u", (unsigned)err,
              rep.phase, rep.verdict, rep.refused, rep.independence_status);
    m5r_check(r, "sel.deny_item_basis", item_at(e, rep.revocation_id, 0u, &it) &&
                                            it.category == LV_REVOCATION_CAT_REFUSED &&
                                            it.basis != NULL &&
                                            strcmp(it.basis, LVMPS_REVOCATION_BASIS_INDEPENDENCE_UNPROVEN) == 0,
              "basis bad");
    /* CONFLICT evidence. */
    m5r_check(r, "sel.contribs3", m5r_contribute(e, &e->t_in, &ba, &ra) != 0 &&
                                      m5r_contribute(e, &e->t_in, &bb, &rb) != 0,
              "contributions failed");
    ids[0] = ba.contribution_id;
    e->indep_other_n = 1u;
    e->indep_other_ids[0] = bb.contribution_id;
    e->indep_variant = 2;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, NULL, &d);
    m5r_check(r, "sel.conflict_refused", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_REFUSED &&
                                             rep.independence_status == LV_INDEPENDENCE_CONFLICT &&
                                             item_at(e, rep.revocation_id, 0u, &it) &&
                                             it.basis != NULL &&
                                             strcmp(it.basis, LVMPS_REVOCATION_BASIS_INDEPENDENCE_CONFLICT) == 0,
              "err=%u phase=%u indep=%u", (unsigned)err, rep.phase,
              rep.independence_status);
    /* Missing mandatory flag also means not proven. */
    m5r_check(r, "sel.contribs4", m5r_contribute(e, &e->t_in, &ba, &ra) != 0 &&
                                      m5r_contribute(e, &e->t_in, &bb, &rb) != 0,
              "contributions failed");
    ids[0] = ba.contribution_id;
    e->indep_other_ids[0] = bb.contribution_id;
    e->indep_variant = 3;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, NULL, &d);
    m5r_check(r, "sel.missing_flag_refused", err == LV_OK &&
                                                 rep.phase == LV_REVOCATION_PHASE_REFUSED &&
                                                 rep.independence_status == LV_INDEPENDENCE_NOT_PROVEN,
              "phase=%u indep=%u", rep.phase, rep.independence_status);
    /* ISOLATE mode replaces independent undo. */
    e->indep_variant = 1;
    mk_policy(&pol, (uint32_t)LV_REVOCATION_INDEPENDENCE_ISOLATE,
              (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE, 0u);
    before = e->pc.real_inverse_calls;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, &pol, m5r_op(e->seq++));
    {
        int iso_before = e->isolate_calls;
        err = begin_run(e, &q, &rep, NULL, &d);
        m5r_check(r, "sel.isolate", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_ISOLATED &&
                                        rep.verdict == LV_REVOCATION_VERDICT_ISOLATED &&
                                        rep.complete == 0u && rep.undone == 0u &&
                                        e->isolate_calls == iso_before + 1 &&
                                        e->isolate_mode_seen == LV_REVOCATION_ISOLATE_COMBINATION &&
                                        rep.isolation_mode == LV_REVOCATION_ISOLATE_COMBINATION &&
                                        e->pc.real_inverse_calls == before &&
                                        item_at(e, rep.revocation_id, 0u, &it) &&
                                        it.category == LV_REVOCATION_CAT_REFUSED &&
                                        it.basis != NULL &&
                                        strcmp(it.basis, LVMPS_REVOCATION_BASIS_ISOLATED) == 0,
                  "err=%u phase=%u iso_calls=%d mode=%u", (unsigned)err, rep.phase,
                  e->isolate_calls, e->isolate_mode_seen);
    }
    /* ISOLATE hook failure -> FAILED and propagated error. */
    m5r_check(r, "sel.contribs5", m5r_contribute(e, &e->t_in, &ba, &ra) != 0 &&
                                      m5r_contribute(e, &e->t_in, &bb, &rb) != 0,
              "contributions failed");
    ids[0] = ba.contribution_id;
    e->indep_other_ids[0] = bb.contribution_id;
    e->indep_variant = 1;
    e->isolate_fail = 1;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, &pol, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, NULL, &d);
    m5r_check(r, "sel.isolate_fail", err == LV_E_NOT_READY &&
                                         d.detail != NULL &&
                                         strcmp(d.detail, LVMPS_REVOCATION_DETAIL_ISOLATE) == 0 &&
                                         rep.phase == LV_REVOCATION_PHASE_FAILED &&
                                         rep.verdict == LV_REVOCATION_VERDICT_FAILED &&
                                         item_at(e, rep.revocation_id, 0u, &it) &&
                                         it.basis != NULL &&
                                         strcmp(it.basis, LVMPS_REVOCATION_BASIS_ISOLATE_UNAVAILABLE) == 0,
              "err=%u detail=%s phase=%u", (unsigned)err, m5r_detail(&d), rep.phase);
    e->isolate_fail = 0;
    e->indep_other_n = 0u;
}

static void test_shared_write(m5r_env *e, m5r_result *r)
{
    lv_effect_begin_result ba;
    lv_contribution_record ra;
    lv_revocation_request q;
    lv_revocation_report rep;
    lv_revocation_policy pol;
    lv_diag d;
    lv_err err;
    uint64_t ids[1];
    uint32_t st = 0u;
    lv_revocation_item it;
    int before;
    int iso_before;
    section(r, "shared-write / alias policy");
    /* REFUSE (default) */
    e->begin_flags = (uint32_t)LV_EFFECT_BEGIN_FLAG_SHARED_WRITE;
    m5r_check(r, "sw.contrib", m5r_contribute(e, &e->t_in, &ba, &ra) != 0, "contrib failed");
    e->begin_flags = 0u;
    ids[0] = ba.contribution_id;
    before = e->pc.real_inverse_calls;
    memset(&d, 0, sizeof(d));
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, NULL, &d);
    m5r_check(r, "sw.refuse", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_FAILED &&
                                   rep.verdict == LV_REVOCATION_VERDICT_FAILED &&
                                   rep.complete == 0u && rep.refused == 1u &&
                                   rep.undone == 0u &&
                                   e->pc.real_inverse_calls == before &&
                                   item_at(e, rep.revocation_id, 0u, &it) &&
                                   it.category == LV_REVOCATION_CAT_REFUSED &&
                                   it.basis != NULL &&
                                   strcmp(it.basis, LVMPS_REVOCATION_BASIS_SHARED_WRITE) == 0 &&
                                   it.attempts == 0u &&
                                   (it.flags & LV_REVOCATION_ITEM_FLAG_SHARED_WRITE) != 0u,
              "err=%u phase=%u refused=%u", (unsigned)err, rep.phase, rep.refused);
    /* ISOLATE */
    e->begin_flags = (uint32_t)LV_EFFECT_BEGIN_FLAG_SHARED_WRITE;
    m5r_check(r, "sw.contrib2", m5r_contribute(e, &e->t_in, &ba, &ra) != 0, "contrib failed");
    e->begin_flags = 0u;
    ids[0] = ba.contribution_id;
    mk_policy(&pol, 0u, (uint32_t)LV_REVOCATION_SHARED_WRITE_ISOLATE, 0u);
    iso_before = e->isolate_calls;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, &pol, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, NULL, &d);
    m5r_check(r, "sw.isolate", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_ISOLATED &&
                                    rep.verdict == LV_REVOCATION_VERDICT_ISOLATED &&
                                    rep.complete == 0u && e->isolate_calls == iso_before + 1 &&
                                    e->isolate_mode_seen == LV_REVOCATION_ISOLATE_COMBINATION &&
                                    rep.isolation_mode == LV_REVOCATION_ISOLATE_COMBINATION &&
                                    e->pc.real_inverse_calls == before,
              "err=%u phase=%u iso=%d mode=%u", (unsigned)err, rep.phase,
              e->isolate_calls, e->isolate_mode_seen);
    /* SEQUENTIAL_REBUILD */
    e->begin_flags = (uint32_t)LV_EFFECT_BEGIN_FLAG_SHARED_WRITE;
    m5r_check(r, "sw.contrib3", m5r_contribute(e, &e->t_in, &ba, &ra) != 0, "contrib failed");
    e->begin_flags = 0u;
    ids[0] = ba.contribution_id;
    mk_policy(&pol, 0u, (uint32_t)LV_REVOCATION_SHARED_WRITE_SEQUENTIAL_REBUILD, 0u);
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, &pol, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, NULL, &d);
    m5r_check(r, "sw.sequential_rebuild", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_ISOLATED &&
                                              e->isolate_mode_seen == LV_REVOCATION_ISOLATE_SEQUENTIAL_REBUILD &&
                                              rep.isolation_mode == LV_REVOCATION_ISOLATE_SEQUENTIAL_REBUILD &&
                                              rep.complete == 0u,
              "phase=%u mode=%u", rep.phase, e->isolate_mode_seen);
    /* Shared write WITH exclusive recovery right is disposed through M6a. */
    e->begin_flags = (uint32_t)(LV_EFFECT_BEGIN_FLAG_SHARED_WRITE |
                                LV_EFFECT_BEGIN_FLAG_EXCLUSIVE_RECOVERY_RIGHT);
    m5r_check(r, "sw.contrib4", m5r_contribute(e, &e->t_in, &ba, &ra) != 0, "contrib failed");
    e->begin_flags = 0u;
    ids[0] = ba.contribution_id;
    before = e->pc.real_inverse_calls;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, NULL, &d);
    m5r_check(r, "sw.exclusive_undo", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                          rep.complete == 1u && rep.undone == 1u &&
                                          e->pc.real_inverse_calls == before + 1 &&
                                          item_at(e, rep.revocation_id, 0u, &it) &&
                                          (it.flags & LV_REVOCATION_ITEM_FLAG_EXCLUSIVE_RECOVERY) != 0u,
              "err=%u phase=%u undone=%u", (unsigned)err, rep.phase, rep.undone);
    /* Aliased without exclusive right follows shared-write refusal. */
    e->begin_flags = (uint32_t)LV_EFFECT_BEGIN_FLAG_ALIASED;
    m5r_check(r, "sw.contrib5", m5r_contribute(e, &e->t_in, &ba, &ra) != 0, "contrib failed");
    e->begin_flags = 0u;
    ids[0] = ba.contribution_id;
    before = e->pc.real_inverse_calls;
    m5r_make_request(e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e->seq++));
    err = begin_run(e, &q, &rep, NULL, &d);
    m5r_check(r, "sw.alias_refuse", err == LV_OK && rep.phase == LV_REVOCATION_PHASE_FAILED &&
                                       rep.refused == 1u && rep.undone == 0u &&
                                       e->pc.real_inverse_calls == before &&
                                       item_at(e, rep.revocation_id, 0u, &it) &&
                                       (it.flags & LV_REVOCATION_ITEM_FLAG_ALIASED) != 0u &&
                                       it.basis != NULL &&
                                       strcmp(it.basis, LVMPS_REVOCATION_BASIS_SHARED_WRITE) == 0,
              "err=%u phase=%u refused=%u", (unsigned)err, rep.phase, rep.refused);
    (void)st;
}

int main(void)
{
    m5r_env e;
    m5r_result r;
    memset(&r, 0, sizeof(r));
    if (m5r_env_open(&e) != LV_OK) {
        printf("env open failed\n");
        return 1;
    }
    test_configure(&e, &r);
    test_responsibility(&e, &r);
    test_selective(&e, &r);
    test_shared_write(&e, &r);
    m5r_env_close(&e);
    return m5r_finish(&r, "m5_revocation_core_test");
}

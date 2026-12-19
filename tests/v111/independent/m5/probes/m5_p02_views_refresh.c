/* M5-P02 independent probe: per-Cell views/epoch, committed freeze, retiring,
 * actual refs, release evidence, change-key refresh closure/dedup, stable proxy,
 * identity sensitivity and waiting cycles (O2). */
#define _POSIX_C_SOURCE 200809L
#include "m5_probe_common.h"
#include "m5_model.h"
#include "m5_deps_fixture.h"

#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/fixed_point.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define H1 UINT64_C(0x1111222233334444)

static lv_dep_provider_publication mk_direct(lv_cell_id provider, uint64_t realm,
                                             const char *key, const char *pid,
                                             uint64_t hash, uint64_t gen,
                                             uint64_t seq) {
    lv_dep_provider_publication p;
    memset(&p, 0, sizeof(p));
    p.struct_size = (uint32_t)sizeof(p);
    p.realm = realm;
    p.service_key = key;
    p.protocol = m5_proto(pid, 1u, hash, 0u);
    p.provider_kind = (uint32_t)LV_DEP_PROVIDER_DIRECT;
    p.provider = provider;
    p.provider_gen = gen;
    p.op = m5_op(UINT64_C(0x4d355601), seq);
    p.actor = provider;
    p.evidence = m5_evidence(LV_EVIDENCE_POLICY, "m5v-announce");
    return p;
}

static bool has_cell(const lv_cell_id *arr, uint32_t n, lv_cell_id c) {
    for (uint32_t i = 0; i < n; i++) {
        if (m5_cell_eq(arr[i], c)) {
            return true;
        }
    }
    return false;
}

static lv_err declare_req(m5_deps_fx *fx, lv_cell_id consumer, uint64_t realm,
                          const char *key, const char *role, const char *pid,
                          uint64_t flags, uint64_t *out_edge) {
    lv_dep_edge e = m5_edge(consumer, realm, key, role, pid, H1, flags);
    lv_dep_edge o;
    lv_err err = m5_deps_declare(fx, &e, &o);
    if (err == LV_OK && out_edge != NULL) {
        *out_edge = o.edge_id;
    }
    return err;
}

static lv_err refresh_with_affected(m5_deps_fx *fx, const lv_dep_change *ch,
                                    uint32_t n, uint32_t flags,
                                    lv_dep_refresh_result *rr,
                                    lv_cell_id *affected, size_t cap) {
    lv_dep_refresh_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.flags = flags;
    req.changes = ch;
    req.change_count = n;
    req.op = m5_op(UINT64_C(0x4d355603), 9u);
    memset(rr, 0, sizeof(*rr));
    rr->struct_size = (uint32_t)sizeof(*rr);
    lvmps_diag_clear(&fx->diag);
    return fx->ops->refresh(fx->ops->ctx, &req, rr, affected, cap, &fx->diag);
}

int main(void) {
    const char *backend = getenv("M5_BACKEND");
    m5_ctx c;
    m5_deps_fx fx;
    const lv_cell_id P1 = m5_cell(101u, 40u, 1u);
    const lv_cell_id P2 = m5_cell(101u, 41u, 1u);
    const lv_cell_id CB1 = m5_cell(101u, 43u, 1u);
    const lv_cell_id CEMPTY = m5_cell(101u, 44u, 1u);
    const lv_cell_id P4 = m5_cell(101u, 45u, 1u);
    const lv_cell_id P5 = m5_cell(101u, 46u, 1u);
    const lv_cell_id CPAR = m5_cell(101u, 47u, 1u);
    const lv_cell_id CCH = m5_cell(101u, 48u, 1u);
    const lv_cell_id D1 = m5_cell(202u, 50u, 1u);
    const lv_cell_id D2 = m5_cell(202u, 51u, 1u);
    const lv_cell_id D3 = m5_cell(202u, 55u, 1u);
    const lv_cell_id E1 = m5_cell(202u, 52u, 1u);
    const lv_cell_id PAA = m5_cell(202u, 53u, 1u);
    const lv_cell_id PBB = m5_cell(202u, 54u, 1u);
    const lv_cell_id BR = m5_cell(303u, 1u, 1u);
    const lv_cell_id BK1 = m5_cell(303u, 2u, 1u);
    const lv_cell_id BK2 = m5_cell(303u, 3u, 1u);
    const lv_cell_id S1 = m5_cell(303u, 4u, 1u);
    const lv_cell_id S2 = m5_cell(303u, 5u, 1u);
    const lv_cell_id S3 = m5_cell(303u, 6u, 1u);
    const lv_cell_id U = m5_cell(404u, 1u, 1u);
    const lv_cell_id V = m5_cell(404u, 2u, 1u);
    lv_view_info vi, vi2;
    lv_view_publish_result pr;
    lv_dep_refresh_result rr;
    lv_view_entry ve;
    bool found = false;
    lv_err err;
    lv_dep_provider_publication pout;

    m5_init(&c, "M5-P02", backend != NULL ? backend : "real-abi");
    if (m5_deps_open(&fx, 128u, 64u, 64u) != 0) {
        m5_blocked(&c, "p02.fixture", "cannot load kplug_deps.so");
        return m5_finish(&c);
    }

    /* A. empty view vs declared-not-refreshed */
    err = m5_deps_get_view(&fx, CEMPTY, &vi);
    m5_check(&c, "view.empty_cell_no_failure",
             err == LV_OK && vi.epoch == 0u && vi.status == (uint32_t)LV_VIEW_STATUS_EMPTY &&
                 vi.desired_status == (uint32_t)LV_VIEW_STATUS_EMPTY &&
                 vi.declared_edges == 0u && vi.desired_count == 0u &&
                 vi.desired_round == 0u && vi.committed_count == 0u,
             "err=%u st=%u dst=%u de=%u", err, vi.status, vi.desired_status,
             vi.declared_edges);
    {
        uint64_t cb1_edge = 0u;
        lv_dep_provider_publication pub = mk_direct(P1, M5_REALM_A, "k1", "p1", H1, 1u, 1u);
        err = m5_deps_announce(&fx, &pub, &pout);
        m5_check(&c, "view.announce_p1", err == LV_OK, "err=%u detail=%s", err,
                 fx.diag.detail != NULL ? fx.diag.detail : "");
        err = declare_req(&fx, CB1, M5_REALM_A, "k1", "r1", "p1",
                          LV_DEP_EDGE_FLAG_REQUIRED, &cb1_edge);
        err = m5_deps_get_view(&fx, CB1, &vi);
        m5_check(&c, "view.declared_not_refreshed",
                 err == LV_OK && vi.declared_edges == 1u && vi.epoch == 0u &&
                     vi.desired_round == 0u && vi.desired_count == 0u &&
                     vi.desired_status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED &&
                     vi.status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED,
                 "err=%u de=%u dr=%llu dc=%u ds=%u cs=%u", err, vi.declared_edges,
                 (unsigned long long)vi.desired_round, vi.desired_count,
                 vi.desired_status, vi.status);

        /* B. refresh updates desired only; publish is the only switch */
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_get_view(&fx, CB1, &vi);
        m5_check(&c, "view.refresh_only_desired",
                 err == LV_OK && rr.round > 0u && vi.desired_count == 1u &&
                     vi.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                     vi.desired_round == rr.round && vi.epoch == 0u &&
                     vi.committed_count == 0u &&
                     vi.status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED,
                 "err=%u round=%llu dc=%u ds=%u ep=%llu cc=%u cs=%u", err,
                 (unsigned long long)rr.round, vi.desired_count, vi.desired_status,
                 (unsigned long long)vi.epoch, vi.committed_count, vi.status);
        err = m5_deps_get_entry(&fx, CB1, (uint32_t)LV_VIEW_KIND_DESIRED, cb1_edge, &ve, &found);
        m5_check(&c, "view.desired_entry_fields",
                 err == LV_OK && found && ve.kind == (uint32_t)LV_VIEW_KIND_DESIRED &&
                     ve.view_epoch == 0u && ve.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                     ve.resolution.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                     ve.resolution.resolution_id != 0u &&
                     ve.resolution.binding_gen >= 1u &&
                     ve.resolution.round == rr.round &&
                     m5_cell_eq(ve.resolution.provider, P1) &&
                     ve.resolution.provider_gen == 1u,
                 "found=%d rid=%llu bg=%llu round=%llu gen=%llu", found,
                 (unsigned long long)ve.resolution.resolution_id,
                 (unsigned long long)ve.resolution.binding_gen,
                 (unsigned long long)ve.resolution.round,
                 (unsigned long long)ve.resolution.provider_gen);
        err = m5_deps_publish(&fx, CB1, 0u, 0u, &pr);
        m5_check(&c, "publish.epoch_switch",
                 err == LV_OK && pr.published == 1u && pr.old_epoch == 0u &&
                     pr.new_epoch == 1u && pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                     pr.retired_added == 0u,
                 "err=%u pub=%u old=%llu new=%llu st=%u ra=%u detail=%s", err,
                 pr.published, (unsigned long long)pr.old_epoch,
                 (unsigned long long)pr.new_epoch, pr.status, pr.retired_added,
                 fx.diag.detail != NULL ? fx.diag.detail : "");
        {
            uint64_t old_rid = ve.resolution.resolution_id;
            uint64_t old_bg = ve.resolution.binding_gen;
            lv_view_entry ce;
            bool cfound = false;
            err = m5_deps_get_view(&fx, CB1, &vi);
            m5_check(&c, "publish.committed_frozen_epoch1",
                     err == LV_OK && vi.epoch == 1u && vi.committed_count == 1u &&
                         vi.status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                         vi.committed_round == rr.round,
                     "ep=%llu cc=%u cs=%u", (unsigned long long)vi.epoch,
                     vi.committed_count, vi.status);
            err = m5_deps_get_entry(&fx, CB1, (uint32_t)LV_VIEW_KIND_COMMITTED, cb1_edge, &ce,
                                   &cfound);
            m5_check(&c, "publish.committed_entry",
                     cfound && ce.kind == (uint32_t)LV_VIEW_KIND_COMMITTED &&
                         ce.view_epoch == 1u && ce.resolution.resolution_id == old_rid &&
                         m5_cell_eq(ce.resolution.provider, P1),
                     "cfound=%d kind=%u epoch=%llu", cfound, ce.kind,
                     (unsigned long long)ce.view_epoch);
            err = m5_deps_publish(&fx, CB1, 1u, 0u, &pr);
            m5_check(&c, "publish.noop_same_round",
                     err == LV_OK && pr.published == 0u && pr.new_epoch == 1u &&
                         pr.old_epoch == 1u && pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
                     "err=%u pub=%u ep=%llu st=%u", err, pr.published,
                     (unsigned long long)pr.new_epoch, pr.status);

            /* C. desired changes while committed stays frozen */
            pub = mk_direct(P2, M5_REALM_A, "k1", "p1", H1, 2u, 2u);
            err = m5_deps_announce(&fx, &pub, &pout);
            err = m5_deps_refresh_all(&fx, &rr);
            {
                lv_view_entry de;
                bool dfound = false;
                err = m5_deps_get_entry(&fx, CB1, (uint32_t)LV_VIEW_KIND_DESIRED, cb1_edge, &de,
                                       &dfound);
                m5_check(&c, "freeze.desired_new_binding",
                         err == LV_OK && dfound &&
                             de.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                             m5_cell_eq(de.resolution.provider, P2) &&
                             de.resolution.provider_gen == 2u &&
                             de.resolution.resolution_id != old_rid &&
                             de.resolution.binding_gen > old_bg,
                         "dfound=%d rid_changed=%d bg=%llu->%llu pgen=%llu", dfound,
                         dfound ? (de.resolution.resolution_id != old_rid) : 0,
                         (unsigned long long)old_bg,
                         (unsigned long long)(dfound ? de.resolution.binding_gen : 0u),
                         (unsigned long long)(dfound ? de.resolution.provider_gen : 0u));
                err = m5_deps_get_entry(&fx, CB1, (uint32_t)LV_VIEW_KIND_COMMITTED, cb1_edge, &ce,
                                       &cfound);
                m5_check(&c, "freeze.committed_unchanged_before_publish",
                         err == LV_OK && cfound && ce.view_epoch == 1u &&
                             ce.resolution.resolution_id == old_rid &&
                             ce.resolution.binding_gen == old_bg &&
                             m5_cell_eq(ce.resolution.provider, P1) &&
                             ce.resolution.provider_gen == 1u,
                         "cfound=%d epoch=%llu pgen=%llu rid_same=%d", cfound,
                         (unsigned long long)ce.view_epoch,
                         (unsigned long long)ce.resolution.provider_gen,
                         ce.resolution.resolution_id == old_rid ? 1 : 0);
            }
            /* expose frozen old committed while desired new -> actual_refs(P2) before publish */
            {
                lv_dep_actual_ref ar[8];
                size_t acnt = 0u;
                err = m5_deps_actual(&fx, P2, 2u, ar, 8u, &acnt);
                m5_check(&c, "actual_refs.desired_not_yet_actual",
                         err == LV_OK && acnt == 0u,
                         "err=%u count=%zu (desired-only provider must not be in actual refs)",
                         err, acnt);
            }
            /* D. publish epoch 2 -> old entry enters retiring */
            err = m5_deps_publish(&fx, CB1, 1u, 0u, &pr);
            m5_check(&c, "publish.epoch2_retires_old_provider",
                     err == LV_OK && pr.published == 1u && pr.old_epoch == 1u &&
                         pr.new_epoch == 2u && pr.retired_added >= 1u &&
                         pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
                     "err=%u pub=%u ep=%llu ra=%u dropped=%u detail=%s", err, pr.published,
                     (unsigned long long)pr.new_epoch, pr.retired_added, pr.retired_dropped,
                     fx.diag.detail != NULL ? fx.diag.detail : "");
            {
                lv_view_entry ret[8];
                size_t rcnt = 0u;
                lvmps_diag_clear(&fx.diag);
                err = fx.ops->list_view_entries(fx.ops->ctx, CB1, (uint32_t)LV_VIEW_KIND_RETIRING,
                                                ret, 8u, &rcnt, &fx.diag);
                m5_check(&c, "retiring.old_generation_preserved",
                         err == LV_OK && rcnt == 1u &&
                             ret[0].kind == (uint32_t)LV_VIEW_KIND_RETIRING &&
                             ret[0].state == (uint32_t)LV_DEP_STATE_RETIRING &&
                             ret[0].view_epoch == 1u &&
                             ret[0].resolution.resolution_id == old_rid &&
                             ret[0].resolution.binding_gen == old_bg &&
                             m5_cell_eq(ret[0].resolution.provider, P1) &&
                             ret[0].resolution.provider_gen == 1u,
                         "err=%u cnt=%zu kind=%u st=%u ep=%llu pgen=%llu rid_same=%d", err,
                         rcnt, rcnt ? ret[0].kind : 0u, rcnt ? ret[0].state : 0u,
                         (unsigned long long)(rcnt ? ret[0].view_epoch : 0u),
                         (unsigned long long)(rcnt ? ret[0].resolution.provider_gen : 0u),
                         rcnt ? (ret[0].resolution.resolution_id == old_rid) : 0);
                /* actual refs: old provider includes retiring; new provider committed */
                {
                    lv_dep_actual_ref ar[8];
                    size_t acnt = 0u;
                    err = m5_deps_actual(&fx, P1, 1u, ar, 8u, &acnt);
                    m5_check(&c, "actual_refs.old_provider_includes_retiring",
                             err == LV_OK && acnt == 1u &&
                                 ar[0].placement == (uint32_t)LV_VIEW_KIND_RETIRING &&
                                 ar[0].state == (uint32_t)LV_DEP_STATE_RETIRING &&
                                 m5_cell_eq(ar[0].provider, P1) && ar[0].provider_gen == 1u &&
                                 ar[0].resolution_id == old_rid && ar[0].binding_gen == old_bg &&
                                 m5_cell_eq(ar[0].consumer, CB1),
                             "err=%u cnt=%zu placement=%u pgen=%llu", err, acnt,
                             acnt ? ar[0].placement : 0u,
                             (unsigned long long)(acnt ? ar[0].provider_gen : 0u));
                    acnt = 0u;
                    err = m5_deps_actual(&fx, P2, 2u, ar, 8u, &acnt);
                    m5_check(&c, "actual_refs.new_provider_committed",
                             err == LV_OK && acnt == 1u &&
                                 ar[0].placement == (uint32_t)LV_VIEW_KIND_COMMITTED &&
                                 ar[0].state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                                 m5_cell_eq(ar[0].provider, P2) && ar[0].provider_gen == 2u,
                             "err=%u cnt=%zu placement=%u", err, acnt,
                             acnt ? ar[0].placement : 0u);
                    lvmps_diag_clear(&fx.diag);
                    err = m5_deps_actual(&fx, P1, 0u, ar, 8u, &acnt);
                    m5_check(&c, "actual_refs.zero_generation_rejected",
                             err == LV_E_INTERNAL && fx.diag.reason == LV_REASON_INTERNAL &&
                                 m5_detail_is(&fx.diag, LVMPS_DEP_DETAIL_ARGS),
                             "err=%u reason=%u detail=%s", err, fx.diag.reason,
                             fx.diag.detail != NULL ? fx.diag.detail : "");
                }
                /* E. release_retiring evidence + binding_gen CAS + one-time */
                {
                    lv_deps_release_retiring rq;
                    memset(&rq, 0, sizeof(rq));
                    rq.struct_size = (uint32_t)sizeof(rq);
                    rq.cell = CB1;
                    rq.resolution_id = old_rid;
                    rq.expected_binding_gen = old_bg;
                    rq.op = m5_op(UINT64_C(0x4d355606), 1u);
                    rq.actor = CB1;
                    rq.evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-cleanup");
                    lvmps_diag_clear(&fx.diag);
                    err = fx.ops->release_retiring(fx.ops->ctx, &rq, &fx.diag);
                    m5_check(&c, "retiring.release_requires_cleanup_verified",
                             err == LV_E_OUT_OF_SCOPE &&
                                 fx.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                                 m5_detail_is(&fx.diag, LVMPS_DEP_DETAIL_CLEANUP_UNVERIFIED),
                             "err=%u reason=%u detail=%s", err, fx.diag.reason,
                             fx.diag.detail != NULL ? fx.diag.detail : "");
                    rq.flags = LV_DEPS_RELEASE_CLEANUP_VERIFIED;
                    rq.expected_binding_gen = old_bg + 7u;
                    lvmps_diag_clear(&fx.diag);
                    err = fx.ops->release_retiring(fx.ops->ctx, &rq, &fx.diag);
                    m5_check(&c, "retiring.release_wrong_binding_gen_rejected",
                             err != LV_OK,
                             "err=%u detail=%s", err,
                             fx.diag.detail != NULL ? fx.diag.detail : "");
                    (void)m5_deps_get_view(&fx, CB1, &vi);
                    m5_check(&c, "retiring.rejected_release_keeps_entry",
                             err != LV_OK && vi.retiring_count == 1u,
                             "retiring_count=%u", vi.retiring_count);
                    rq.expected_binding_gen = old_bg;
                    lvmps_diag_clear(&fx.diag);
                    err = fx.ops->release_retiring(fx.ops->ctx, &rq, &fx.diag);
                    (void)m5_deps_get_view(&fx, CB1, &vi2);
                    m5_check(&c, "retiring.release_verified_succeeds",
                             err == LV_OK && vi2.retiring_count == 0u,
                             "err=%u retiring=%u detail=%s", err, vi2.retiring_count,
                             fx.diag.detail != NULL ? fx.diag.detail : "");
                    lvmps_diag_clear(&fx.diag);
                    err = fx.ops->release_retiring(fx.ops->ctx, &rq, &fx.diag);
                    m5_check(&c, "retiring.release_twice_resolution_unknown",
                             err == LV_E_STALE_HANDLE &&
                                 fx.diag.reason == LV_REASON_HANDLE_STALE &&
                                 m5_detail_is(&fx.diag, LVMPS_DEP_DETAIL_RESOLUTION_UNKNOWN),
                             "err=%u reason=%u detail=%s", err, fx.diag.reason,
                             fx.diag.detail != NULL ? fx.diag.detail : "");
                }
            }
        }
    }

    /* F. parent/child independent views and epochs */
    {
        uint64_t epar = 0u, ech = 0u;
        lv_dep_provider_publication pub = mk_direct(P4, M5_REALM_A, "kpar", "p1", H1, 1u, 30u);
        err = m5_deps_announce(&fx, &pub, &pout);
        err = declare_req(&fx, CPAR, M5_REALM_A, "kpar", "rp", "p1",
                          LV_DEP_EDGE_FLAG_REQUIRED, &epar);
        err = declare_req(&fx, CCH, M5_REALM_A, "kpar", "rc", "p1",
                          LV_DEP_EDGE_FLAG_REQUIRED, &ech);
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_publish(&fx, CPAR, 0u, 0u, &pr);
        (void)m5_deps_get_view(&fx, CCH, &vi);
        m5_check(&c, "epoch.parent_publish_does_not_set_child",
                 err == LV_OK && vi.epoch == 0u && vi.committed_count == 0u &&
                     vi.status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED &&
                     vi.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
                 "err=%u child_ep=%llu child_cc=%u child_cs=%u child_ds=%u", err,
                 (unsigned long long)vi.epoch, vi.committed_count, vi.status,
                 vi.desired_status);
        err = m5_deps_publish(&fx, CCH, 0u, 0u, &pr);
        (void)m5_deps_get_view(&fx, CCH, &vi);
        m5_check(&c, "epoch.child_own_publish",
                 err == LV_OK && vi.epoch == 1u && vi.committed_count == 1u,
                 "err=%u child_ep=%llu", err, (unsigned long long)vi.epoch);
        /* change provider and publish parent only -> child's committed stays old */
        pub = mk_direct(P5, M5_REALM_A, "kpar", "p1", H1, 2u, 31u);
        err = m5_deps_announce(&fx, &pub, &pout);
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_publish(&fx, CPAR, 1u, 0u, &pr);
        {
            lv_view_entry ce;
            bool cf = false;
            err = m5_deps_publish(&fx, CCH, 1u, 0u, &pr);
            (void)m5_deps_get_entry(&fx, CCH, (uint32_t)LV_VIEW_KIND_COMMITTED, ech, &ce, &cf);
            m5_check(&c, "epoch.parent_change_never_overwrites_child_committed",
                     err == LV_OK && cf && m5_cell_eq(ce.resolution.provider, P5) &&
                         ce.view_epoch == 2u,
                     "err=%u cf=%d prov_p5=%d epoch=%llu", err, cf,
                     cf ? m5_cell_eq(ce.resolution.provider, P5) : 0,
                     (unsigned long long)(cf ? ce.view_epoch : 0u));
        }
    }

    /* G/H. change-key dedup, affected closure, unaffected cell intact, retiring actual-ref seed */
    {
        uint64_t e1 = 0u, e2 = 0u, eb = 0u;
        lv_dep_provider_publication pub = mk_direct(PAA, M5_REALM_B, "a", "pa", H1, 1u, 40u);
        lv_dep_provider_publication pubb = mk_direct(PBB, M5_REALM_B, "b", "pb", H1, 1u, 41u);
        lv_dep_change chg[2];
        lv_cell_id aff[16];
        uint64_t e1_rid = 0u;
        uint64_t e1_round = 0u;
        uint64_t e1_bg = 0u;
        err = m5_deps_announce(&fx, &pub, &pout);
        err = m5_deps_announce(&fx, &pubb, &pout);
        err = declare_req(&fx, D1, M5_REALM_B, "a", "rd1", "pa", LV_DEP_EDGE_FLAG_REQUIRED, &e1);
        err = declare_req(&fx, D2, M5_REALM_B, "a", "rd2", "pa", LV_DEP_EDGE_FLAG_REQUIRED, &e2);
        err = declare_req(&fx, E1, M5_REALM_B, "b", "reb", "pb", LV_DEP_EDGE_FLAG_REQUIRED, &eb);
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_publish(&fx, D1, 0u, 0u, &pr);
        err = m5_deps_publish(&fx, D2, 0u, 0u, &pr);
        err = m5_deps_publish(&fx, E1, 0u, 0u, &pr);
        err = m5_deps_get_entry(&fx, E1, (uint32_t)LV_VIEW_KIND_DESIRED, eb, &ve, &found);
        e1_rid = ve.resolution.resolution_id;
        e1_bg = ve.resolution.binding_gen;
        e1_round = vi.desired_round;
        err = m5_deps_get_view(&fx, E1, &vi);
        e1_round = vi.desired_round;
        /* new generation PAA gen2 + two identical PROVIDER change keys */
        pub = mk_direct(PAA, M5_REALM_B, "a", "pa", H1, 2u, 42u);
        err = m5_deps_announce(&fx, &pub, &pout);
        memset(chg, 0, sizeof(chg));
        for (int i = 0; i < 2; i++) {
            chg[i].struct_size = (uint32_t)sizeof(chg[i]);
            chg[i].kind = (uint32_t)LV_DEP_CHANGE_PROVIDER;
            chg[i].realm = M5_REALM_B;
            chg[i].service_key = "a";
            chg[i].provider = PAA;
            chg[i].provider_gen = 2u;
        }
        err = refresh_with_affected(&fx, chg, 2u, 0u, &rr, aff, 16u);
        m5_check(&c, "refresh.dedup_counts",
                 err == LV_OK && rr.changes_received == 2u && rr.changes_unique == 1u &&
                     rr.changes_collapsed == 1u && rr.round > 0u,
                 "err=%u recv=%u uniq=%u collapsed=%u round=%llu detail=%s", err,
                 rr.changes_received, rr.changes_unique, rr.changes_collapsed,
                 (unsigned long long)rr.round, fx.diag.detail != NULL ? fx.diag.detail : "");
        m5_check(&c, "refresh.closure_waiters_included_unrelated_excluded",
                 rr.affected_returned == rr.affected_count && has_cell(aff, rr.affected_count, D1) &&
                     has_cell(aff, rr.affected_count, D2) &&
                     !has_cell(aff, rr.affected_count, E1),
                 "affected_count=%u returned=%u hasD1=%d hasD2=%d hasE1=%d",
                 rr.affected_count, rr.affected_returned,
                 has_cell(aff, rr.affected_count, D1) ? 1 : 0,
                 has_cell(aff, rr.affected_count, D2) ? 1 : 0,
                 has_cell(aff, rr.affected_count, E1) ? 1 : 0);
        err = m5_deps_get_view(&fx, E1, &vi);
        (void)m5_deps_get_entry(&fx, E1, (uint32_t)LV_VIEW_KIND_DESIRED, eb, &ve, &found);
        m5_check(&c, "refresh.unaffected_cell_kept",
                 err == LV_OK && vi.desired_round == e1_round && found &&
                     ve.resolution.resolution_id == e1_rid &&
                     ve.resolution.binding_gen == e1_bg,
                 "round=%llu expected=%llu rid_same=%d bg_same=%d",
                 (unsigned long long)vi.desired_round, (unsigned long long)e1_round,
                 ve.resolution.resolution_id == e1_rid ? 1 : 0,
                 ve.resolution.binding_gen == e1_bg ? 1 : 0);
        err = m5_deps_get_entry(&fx, D1, (uint32_t)LV_VIEW_KIND_DESIRED, e1, &ve, &found);
        m5_check(&c, "refresh.replacement_advances_binding",
                 found && ve.resolution.provider_gen == 2u &&
                     m5_cell_eq(ve.resolution.provider, PAA),
                 "found=%d pgen=%llu", found,
                 (unsigned long long)(found ? ve.resolution.provider_gen : 0u));
        /* short affected buffer still applies all updates and returns LV_OK */
        pub = mk_direct(PAA, M5_REALM_B, "a", "pa", H1, 3u, 43u);
        err = m5_deps_announce(&fx, &pub, &pout);
        memset(&chg[0], 0, sizeof(chg[0]));
        chg[0].struct_size = (uint32_t)sizeof(chg[0]);
        chg[0].kind = (uint32_t)LV_DEP_CHANGE_PROVIDER;
        chg[0].realm = M5_REALM_B;
        chg[0].service_key = "a";
        chg[0].provider = PAA;
        chg[0].provider_gen = 3u;
        {
            lv_cell_id one[1];
            err = refresh_with_affected(&fx, chg, 1u, 0u, &rr, one, 1u);
            m5_check(&c, "refresh.short_affected_not_error",
                     err == LV_OK && rr.affected_count >= 2u &&
                         rr.affected_returned == 1u,
                     "err=%u count=%u returned=%u detail=%s", err, rr.affected_count,
                     rr.affected_returned, fx.diag.detail != NULL ? fx.diag.detail : "");
            err = m5_deps_get_entry(&fx, D2, (uint32_t)LV_VIEW_KIND_DESIRED, e2, &ve, &found);
            m5_check(&c, "refresh.short_buffer_still_applied_all",
                     err == LV_OK && found && ve.resolution.provider_gen == 3u,
                     "found=%d pgen=%llu", found,
                     (unsigned long long)(found ? ve.resolution.provider_gen : 0u));
        }
        /* no change and no REFRESH_ALL -> args */
        {
            lv_dep_refresh_request req;
            memset(&req, 0, sizeof(req));
            req.struct_size = (uint32_t)sizeof(req);
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = (uint32_t)sizeof(rr);
            lvmps_diag_clear(&fx.diag);
            err = fx.ops->refresh(fx.ops->ctx, &req, &rr, NULL, 0u, &fx.diag);
            m5_check(&c, "refresh.empty_changes_rejected",
                     err == LV_E_INTERNAL && fx.diag.reason == LV_REASON_INTERNAL &&
                         m5_detail_is(&fx.diag, LVMPS_DEP_DETAIL_ARGS),
                     "err=%u reason=%u detail=%s", err, fx.diag.reason,
                     fx.diag.detail != NULL ? fx.diag.detail : "");
        }
        /* retiring actual-reference seed: publish D1 epoch2 -> old gen1 in retiring;
         * then a PROVIDER change key naming provider PAA/gen1 with no realm/key
         * must pull D1 (retiring ref) but not D2 (no gen1 ref). */
        err = m5_deps_publish(&fx, D1, 1u, 0u, &pr);
        m5_check(&c, "retiring.d1_epoch2_published",
                 err == LV_OK && pr.new_epoch == 2u && pr.retired_added >= 1u,
                 "err=%u ep=%llu ra=%u", err, (unsigned long long)pr.new_epoch,
                 pr.retired_added);
        {
            lv_dep_change only_ref;
            uint64_t d3_round_before = 0u;
            uint64_t d3_rid_before = 0u;
            uint64_t d3_bg_before = 0u;
            uint64_t e3 = 0u;
            err = declare_req(&fx, D3, M5_REALM_B, "a", "rd3", "pa",
                              LV_DEP_EDGE_FLAG_REQUIRED, &e3);
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_publish(&fx, D3, 0u, 0u, &pr);
            m5_check(&c, "retiring.d3_baseline_published",
                     err == LV_OK && pr.new_epoch == 1u && pr.published == 1u,
                     "err=%u ep=%llu", err, (unsigned long long)pr.new_epoch);
            err = m5_deps_get_view(&fx, D3, &vi);
            d3_round_before = vi.desired_round;
            (void)m5_deps_get_entry(&fx, D3, (uint32_t)LV_VIEW_KIND_DESIRED, e3, &ve, &found);
            d3_rid_before = ve.resolution.resolution_id;
            d3_bg_before = ve.resolution.binding_gen;
            memset(&only_ref, 0, sizeof(only_ref));
            only_ref.struct_size = (uint32_t)sizeof(only_ref);
            only_ref.kind = (uint32_t)LV_DEP_CHANGE_PROVIDER;
            only_ref.realm = M5_REALM_B;
            only_ref.provider = PAA;
            only_ref.provider_gen = 1u;
            err = refresh_with_affected(&fx, &only_ref, 1u, 0u, &rr, aff, 16u);
            m5_check(&c, "refresh.actual_ref_retiring_seed_pulls_exiting_consumer",
                     err == LV_OK && has_cell(aff, rr.affected_count, D1) &&
                         !has_cell(aff, rr.affected_count, D3),
                     "err=%u count=%u hasD1=%d hasD3=%d detail=%s", err,
                     rr.affected_count, has_cell(aff, rr.affected_count, D1) ? 1 : 0,
                     has_cell(aff, rr.affected_count, D3) ? 1 : 0,
                     fx.diag.detail != NULL ? fx.diag.detail : "");
            err = m5_deps_get_view(&fx, D3, &vi);
            (void)m5_deps_get_entry(&fx, D3, (uint32_t)LV_VIEW_KIND_DESIRED, e3, &ve, &found);
            m5_check(&c, "refresh.retiring_seed_leaves_other_consumer_untouched",
                     err == LV_OK && vi.desired_round == d3_round_before &&
                         ve.resolution.resolution_id == d3_rid_before &&
                         ve.resolution.binding_gen == d3_bg_before,
                     "round=%llu->%llu rid_same=%d bg_same=%d",
                     (unsigned long long)d3_round_before,
                     (unsigned long long)vi.desired_round,
                     ve.resolution.resolution_id == d3_rid_before ? 1 : 0,
                     ve.resolution.binding_gen == d3_bg_before ? 1 : 0);
        }
        /* no-match refresh: round stays 0 */
        {
            lv_dep_change nomatch;
            memset(&nomatch, 0, sizeof(nomatch));
            nomatch.struct_size = (uint32_t)sizeof(nomatch);
            nomatch.kind = (uint32_t)LV_DEP_CHANGE_REALM_MAPPING;
            nomatch.realm = UINT64_C(999);
            err = refresh_with_affected(&fx, &nomatch, 1u, 0u, &rr, aff, 16u);
            m5_check(&c, "refresh.no_match_round_zero",
                     err == LV_OK && rr.affected_count == 0u && rr.round == 0u,
                     "err=%u count=%u round=%llu", err, rr.affected_count,
                     (unsigned long long)rr.round);
        }
    }

    /* I. stable broker proxy vs identity-sensitive vs pinned backend */
    {
        lv_dep_provider_publication pub = mk_direct(BR, 303u, "br", "p.br", H1, 1u, 60u);
        uint64_t es1 = 0u, es2 = 0u, es3 = 0u;
        lv_view_entry v1, v2, v3;
        bool f1 = false, f2 = false, f3 = false;
        uint64_t rid1, bg1, rid2, bg2;
        pub.provider_kind = (uint32_t)LV_DEP_PROVIDER_BROKER;
        pub.backend = BK1;
        pub.backend_gen = 1u;
        pub.backend_visible = 1u;
        err = m5_deps_announce(&fx, &pub, &pout);
        m5_check(&c, "proxy.announce_visible_broker",
                 err == LV_OK && pout.backend_visible == 1u &&
                     m5_cell_eq(pout.backend, BK1) && pout.backend_gen == 1u,
                 "err=%u gen=%llu detail=%s", err, (unsigned long long)pout.backend_gen,
                 fx.diag.detail != NULL ? fx.diag.detail : "");
        err = declare_req(&fx, S1, 303u, "br", "rs1", "p.br",
                          LV_DEP_EDGE_FLAG_REQUIRED, &es1);
        err = declare_req(&fx, S2, 303u, "br", "rs2", "p.br",
                          LV_DEP_EDGE_FLAG_REQUIRED | LV_DEP_EDGE_FLAG_IDENTITY_SENSITIVE, &es2);
        {
            lv_dep_edge e3 = m5_edge(S3, 303u, "br", "rs3", "p.br", H1,
                                     LV_DEP_EDGE_FLAG_REQUIRED | LV_DEP_EDGE_FLAG_PIN_BACKEND);
            lv_dep_edge o3;
            e3.required_backend = BK1;
            e3.required_backend_gen = 1u;
            err = m5_deps_declare(&fx, &e3, &o3);
            es3 = o3.edge_id;
        }
        err = m5_deps_refresh_all(&fx, &rr);
        (void)m5_deps_get_entry(&fx, S1, (uint32_t)LV_VIEW_KIND_DESIRED, es1, &v1, &f1);
        (void)m5_deps_get_entry(&fx, S2, (uint32_t)LV_VIEW_KIND_DESIRED, es2, &v2, &f2);
        (void)m5_deps_get_entry(&fx, S3, (uint32_t)LV_VIEW_KIND_DESIRED, es3, &v3, &f3);
        rid1 = v1.resolution.resolution_id;
        bg1 = v1.resolution.binding_gen;
        rid2 = v2.resolution.resolution_id;
        bg2 = v2.resolution.binding_gen;
        m5_check(&c, "proxy.initial_resolutions_satisfied",
                 f1 && f2 && f3 && v1.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                     v2.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                     v3.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                     m5_cell_eq(v1.resolution.backend, BK1) &&
                     v1.resolution.backend_visible == 1u &&
                     m5_cell_eq(v2.resolution.backend, BK1) &&
                     v2.resolution.backend_visible == 1u &&
                     m5_cell_eq(v3.resolution.backend, BK1)
                 , "f=%d/%d/%d states=%u/%u/%u", f1, f2, f3, v1.state, v2.state, v3.state);
        err = m5_deps_publish(&fx, S1, 0u, 0u, &pr);
        err = m5_deps_publish(&fx, S2, 0u, 0u, &pr);
        err = m5_deps_publish(&fx, S3, 0u, 0u, &pr);
        /* broker switches backend BK1 -> BK2 keeping provider_gen=1 */
        pub = mk_direct(BR, 303u, "br", "p.br", H1, 1u, 61u);
        pub.provider_kind = (uint32_t)LV_DEP_PROVIDER_BROKER;
        pub.backend = BK2;
        pub.backend_gen = 2u;
        pub.backend_visible = 1u;
        pub.flags = LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED;
        pub.evidence = m5_evidence(LV_EVIDENCE_POLICY, "m5v-revalidated");
        err = m5_deps_announce(&fx, &pub, &pout);
        m5_check(&c, "proxy.switch_backend_keeps_provider_gen",
                 err == LV_OK && pout.provider_gen == 1u &&
                     m5_cell_eq(pout.backend, BK2) && pout.backend_gen == 2u,
                 "err=%u pgen=%llu bgen=%llu detail=%s", err,
                 (unsigned long long)pout.provider_gen,
                 (unsigned long long)pout.backend_gen,
                 fx.diag.detail != NULL ? fx.diag.detail : "");
        err = m5_deps_refresh_all(&fx, &rr);
        (void)m5_deps_get_entry(&fx, S1, (uint32_t)LV_VIEW_KIND_DESIRED, es1, &v1, &f1);
        (void)m5_deps_get_entry(&fx, S2, (uint32_t)LV_VIEW_KIND_DESIRED, es2, &v2, &f2);
        (void)m5_deps_get_entry(&fx, S3, (uint32_t)LV_VIEW_KIND_DESIRED, es3, &v3, &f3);
        m5_check(&c, "proxy.non_sensitive_keeps_binding_across_backend_switch",
                 f1 && v1.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                     v1.resolution.resolution_id == rid1 &&
                     v1.resolution.binding_gen == bg1 &&
                     m5_cell_eq(v1.resolution.provider, BR) &&
                     v1.resolution.provider_gen == 1u &&
                     m5_cell_eq(v1.resolution.backend, BK2) &&
                     v1.resolution.backend_gen == 2u &&
                     (v1.resolution.flags & LV_RESOLUTION_FLAG_STABLE_PROXY) != 0u,
                 "state=%u rid_same=%d bg_same=%d backend_gen=%llu", v1.state,
                 v1.resolution.resolution_id == rid1 ? 1 : 0,
                 v1.resolution.binding_gen == bg1 ? 1 : 0,
                 (unsigned long long)v1.resolution.backend_gen);
        m5_check(&c, "proxy.identity_sensitive_gets_new_binding",
                 f2 && v2.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                     v2.resolution.resolution_id != rid2 &&
                     v2.resolution.binding_gen > bg2 &&
                     m5_cell_eq(v2.resolution.backend, BK2) &&
                     v2.resolution.backend_gen == 2u &&
                     v2.resolution.provider_gen == 1u &&
                     (v2.resolution.flags & LV_RESOLUTION_FLAG_IDENTITY_SENSITIVE) != 0u,
                 "state=%u rid_changed=%d bg=%llu->%llu bgen=%llu", v2.state,
                 v2.resolution.resolution_id != rid2 ? 1 : 0,
                 (unsigned long long)bg2,
                 (unsigned long long)v2.resolution.binding_gen,
                 (unsigned long long)v2.resolution.backend_gen);
        m5_check(&c, "proxy.pinned_backend_conflict_after_switch",
                 f3 && v3.state == (uint32_t)LV_DEP_STATE_CONFLICT &&
                     v3.resolution.last_error == LV_E_TYPE_MISMATCH &&
                     v3.resolution.last_reason == (uint32_t)LV_REASON_TYPE_MISMATCH &&
                     v3.resolution.state_detail != NULL &&
                     strcmp(v3.resolution.state_detail, LVMPS_DEP_DETAIL_BACKEND_PIN_CONFLICT) == 0,
                 "f=%d state=%u detail=%s", f3, v3.state,
                 v3.resolution.state_detail != NULL ? v3.resolution.state_detail : "NULL");
        /* committed entries for S1/S2 stay on old backend until publish */
        {
            lv_view_entry c1;
            bool cf1 = false;
            (void)m5_deps_get_entry(&fx, S1, (uint32_t)LV_VIEW_KIND_COMMITTED, es1, &c1, &cf1);
            m5_check(&c, "proxy.committed_frozen_old_backend",
                     cf1 && m5_cell_eq(c1.resolution.backend, BK1) &&
                         c1.resolution.backend_gen == 1u &&
                         c1.resolution.resolution_id == rid1,
                     "cf=%d bgen=%llu", cf1,
                     (unsigned long long)(cf1 ? c1.resolution.backend_gen : 0u));
            err = m5_deps_publish(&fx, S1, 1u, 0u, &pr);
            (void)m5_deps_get_entry(&fx, S1, (uint32_t)LV_VIEW_KIND_COMMITTED, es1, &c1, &cf1);
            m5_check(&c, "proxy.publish_keeps_resolution_updates_backend",
                     err == LV_OK && cf1 && c1.view_epoch == 2u &&
                         m5_cell_eq(c1.resolution.backend, BK2) &&
                         c1.resolution.resolution_id == rid1 &&
                         c1.resolution.binding_gen == bg1,
                     "cf=%d epoch=%llu rid_same=%d bg_same=%d", cf1,
                     (unsigned long long)(cf1 ? c1.view_epoch : 0u),
                     cf1 ? (c1.resolution.resolution_id == rid1) : 0,
                     cf1 ? (c1.resolution.binding_gen == bg1) : 0);
        }
    }

    /* J. waiting cycle U <-> V, concrete chain, stable under repeat refresh, then break */
    {
        uint64_t eu = 0u, ev = 0u;
        lv_dep_provider_publication pu = mk_direct(U, 404u, "ku", "pu", H1, 1u, 70u);
        lv_dep_provider_publication pv = mk_direct(V, 404u, "kv", "pv", H1, 1u, 71u);
        err = m5_deps_announce(&fx, &pu, &pout);
        err = m5_deps_announce(&fx, &pv, &pout);
        err = declare_req(&fx, U, 404u, "kv", "ru", "pv", LV_DEP_EDGE_FLAG_REQUIRED, &eu);
        err = declare_req(&fx, V, 404u, "ku", "rv", "pu", LV_DEP_EDGE_FLAG_REQUIRED, &ev);
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_get_view(&fx, U, &vi);
        m5_check(&c, "cycle.chain_reported",
                 err == LV_OK && vi.desired_status == (uint32_t)LV_VIEW_STATUS_CYCLE &&
                     vi.cycle_len == 2u && vi.cycle_source == (uint32_t)LV_VIEW_KIND_DESIRED &&
                     has_cell(vi.cycle_cells, vi.cycle_len, U) &&
                     has_cell(vi.cycle_cells, vi.cycle_len, V) &&
                     vi.cycle_edge_ids[0] != 0u && vi.cycle_edge_ids[1] != 0u,
                 "ds=%u clen=%u src=%u cells=%llu,%llu edges=%llu,%llu",
                 vi.desired_status, vi.cycle_len, vi.cycle_source,
                 (unsigned long long)vi.cycle_cells[0].instance,
                 (unsigned long long)vi.cycle_cells[1].instance,
                 (unsigned long long)vi.cycle_edge_ids[0],
                 (unsigned long long)vi.cycle_edge_ids[1]);
        (void)m5_deps_get_entry(&fx, U, (uint32_t)LV_VIEW_KIND_DESIRED, eu, &ve, &found);
        m5_check(&c, "cycle.edge_state_cycle_static_detail",
                 found && ve.resolution.state == (uint32_t)LV_DEP_STATE_CYCLE &&
                     ve.resolution.state_detail != NULL &&
                     strcmp(ve.resolution.state_detail, LVMPS_DEP_DETAIL_CYCLE) == 0 &&
                     m5_cell_eq(ve.resolution.provider, V),
                 "found=%d state=%u detail=%s", found, ve.resolution.state,
                 ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL");
        /* repeat refresh stays CYCLE (no infinite retry / no flip) */
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_get_view(&fx, U, &vi);
        m5_check(&c, "cycle.stable_on_repeat_refresh",
                 err == LV_OK && vi.desired_status == (uint32_t)LV_VIEW_STATUS_CYCLE &&
                     vi.desired_count == 1u && vi.cycle_len == 2u,
                 "ds=%u dc=%u clen=%u", vi.desired_status, vi.desired_count, vi.cycle_len);
        /* break: withdraw V's dependency on U; V now ready (own committed empty but
         * no declared required edge) -> U resolves to V */
        {
            lv_dep_edge_withdraw w;
            lv_dep_edge wo;
            memset(&wo, 0, sizeof(wo));
            wo.struct_size = (uint32_t)sizeof(wo);
            memset(&w, 0, sizeof(w));
            w.struct_size = (uint32_t)sizeof(w);
            w.edge_id = ev;
            w.expected_edge_gen = 1u;
            w.reason = LV_REASON_NONE;
            w.op = m5_op(UINT64_C(0x4d355605), 70u);
            w.actor = V;
            err = fx.ops->withdraw_edge(fx.ops->ctx, &w, &wo, &fx.diag);
            m5_check(&c, "cycle.break_withdraw", err == LV_OK, "err=%u detail=%s", err,
                     fx.diag.detail != NULL ? fx.diag.detail : "");
        }
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_get_view(&fx, U, &vi);
        (void)m5_deps_get_entry(&fx, U, (uint32_t)LV_VIEW_KIND_DESIRED, eu, &ve, &found);
        m5_check(&c, "cycle.breaks_when_independent_provider_ready",
                 err == LV_OK && vi.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                     found && ve.resolution.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                     m5_cell_eq(ve.resolution.provider, V),
                 "ds=%u state=%u found=%d", vi.desired_status, ve.resolution.state, found);
    }

    m5_deps_close(&fx);
    return m5_finish(&c);
}

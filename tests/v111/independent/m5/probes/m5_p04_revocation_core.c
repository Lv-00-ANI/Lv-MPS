/* M5-P04 independent probe: revocation configure/begin/unique right,
 * freeze-drain-collect barrier, independence evidence policy and shared-write
 * policy (O4). Effect boundary is the probe double (see m5_effect_double.h). */
#define _POSIX_C_SOURCE 200809L
#include "m5_probe_common.h"
#include "m5_model.h"
#include "m5_rev_fixture.h"

#include <lvmps/kernel/revocation.h>
#include <lvmps/kernel/effect.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DCELL_I 10u
#define DOMAIN_ID UINT64_C(8000)
#define EXECGEN UINT64_C(7)
#define T_IN UINT64_C(1000)

static lv_cell_id g_dom;

static lv_err add_item(m5_rev *rv, uint64_t id, uint32_t state, uint32_t flags,
                       uint64_t handover) {
    m5_ed_item_spec s;
    memset(&s, 0, sizeof(s));
    s.id = id;
    s.domain_id = DOMAIN_ID;
    s.execgen = EXECGEN;
    s.domain = g_dom;
    s.task = m5_cell(0u, 0u, 0u);
    s.instance = g_dom;
    s.resource_owner = g_dom;
    s.template_id = T_IN;
    s.template_version = 1u;
    s.op = m5_op(UINT64_C(0x4d355710), id);
    s.target = "m5v-target";
    s.dedup = "m5v-dedup";
    s.flags = flags;
    s.state = state;
    s.handover_ref = handover;
    return m5_ed_add_item(&rv->ed, &s);
}

static int report_item(m5_rev *rv, uint64_t rev_id, uint64_t cid,
                       lv_revocation_item *out) {
    lv_revocation_item arr[96];
    uint32_t n = 0u;
    lv_diag d;
    lv_err err;
    memset(arr, 0, sizeof(arr));
    for (int i = 0; i < 96; i++) {
        arr[i].struct_size = (uint32_t)sizeof(arr[i]);
    }
    lvmps_diag_clear(&d);
    err = rv->ops->list_report_items(rv->ops->ctx, rev_id, arr, 96u, &n, &d);
    if (err != LV_OK) {
        return -2;
    }
    for (uint32_t i = 0u; i < n && i < 96u; i++) {
        if (arr[i].contribution_id == cid) {
            *out = arr[i];
            return 0;
        }
    }
    return -1;
}

static lv_err begin_sel(m5_rev *rv, const uint64_t *sel, uint32_t n,
                        const lv_revocation_policy *pol, uint64_t seq,
                        lv_revocation_report *rep, lv_diag *d) {
    lv_revocation_request req;
    m5_rev_req_init(rv, &req, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS, seq);
    req.contributions = sel;
    req.contribution_count = n;
    req.policy = pol;
    return m5_rev_begin(rv, &req, rep, d);
}

static lv_err begin_task(m5_rev *rv, uint64_t seq, lv_revocation_report *rep,
                         lv_diag *d) {
    lv_revocation_request req;
    m5_rev_req_init(rv, &req, (uint32_t)LV_REVOCATION_SCOPE_TASK, seq);
    return m5_rev_begin(rv, &req, rep, d);
}

static void set_indep_valid(m5_rev *rv, uint64_t a, uint64_t b) {
    memset(rv->indep, 0, sizeof(rv->indep));
    m5_ev_set(&rv->indep[0], a, b, DOMAIN_ID, EXECGEN);
    rv->indep_n = 1u;
    rv->indep_out_count = 1u;
    rv->indep_remaining = 1u;
    rv->indep_required = 1u;
    rv->indep_covered = 1u;
    rv->independence_err = LV_OK;
}

int main(void) {
    const char *backend = getenv("M5_BACKEND");
    m5_ctx c;
    m5_rev rv;
    lv_revocation_report rep;
    lv_diag d;
    lv_err err;
    uint64_t id1 = 0u, id_task = 0u, rid = 0u;
    lv_revocation_stats st;

    m5_init(&c, "M5-P04", backend != NULL ? backend : "real-abi");
    m5_rev_init(&rv);
    g_dom = m5_cell(600u, DCELL_I, 1u);
    m5_check(&c, "rev.ops_exported",
             rv.ops != NULL && rv.ops->api_version == LVMPS_REVOCATION_API_VERSION &&
                 rv.ops->struct_size == (uint32_t)sizeof(lv_revocation_ops) &&
                 rv.ops->configure != NULL && rv.ops->begin != NULL &&
                 rv.ops->run != NULL && rv.ops->get != NULL &&
                 rv.ops->list_report_items != NULL &&
                 rv.ops->list_compensations != NULL && rv.ops->export_state != NULL &&
                 rv.ops->resume != NULL && rv.ops->stats != NULL,
             "ops=%p", (const void *)rv.ops);
    if (rv.ops == NULL) {
        m5_blocked(&c, "p04.ops", "lvmps_revocation_ops_v1 absent");
        return m5_finish(&c);
    }

    /* ---- A. unconfigured / bad configuration fail closed ---- */
    {
        lv_revocation_report r0;
        memset(&r0, 0, sizeof(r0));
        r0.struct_size = (uint32_t)sizeof(r0);
        lvmps_diag_clear(&d);
        err = rv.ops->get(rv.ops->ctx, 1u, &r0, &d);
        m5_check(&c, "config.unconfigured_get_rejected",
                 err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_CONFIG),
                 "err=%u reason=%u detail=%s", err, d.reason,
                 d.detail != NULL ? d.detail : "");
    }
    {
        static const char *names[7] = {"authorize", "freeze", "probe", "collect",
                                       "collect_independence", "effects",
                                       "effects_handle"};
        for (int omit = 0; omit <= 6; omit++) {
            lv_err e = m5_rev_configure_custom(&rv, 8u, 32u, 2u, 8u, omit);
            char nm[80];
            (void)snprintf(nm, sizeof(nm), "config.missing_%s_rejected", names[omit]);
            m5_check(&c, nm,
                     e == LV_E_NOT_READY && rv.diag.reason == LV_REASON_NOT_READY &&
                         m5_detail_is(&rv.diag, LVMPS_REVOCATION_DETAIL_CONFIG),
                     "err=%u reason=%u detail=%s", e, rv.diag.reason,
                     rv.diag.detail != NULL ? rv.diag.detail : "");
        }
    }
    {
        lv_err e = m5_rev_configure_custom(&rv, 33u, 32u, 2u, 8u, -1);
        m5_check(&c, "config.bounds_over_limit_args",
                 e == LV_E_INTERNAL && rv.diag.reason == LV_REASON_INTERNAL &&
                     m5_detail_is(&rv.diag, LVMPS_REVOCATION_DETAIL_ARGS),
                 "err=%u reason=%u detail=%s", e, rv.diag.reason,
                 rv.diag.detail != NULL ? rv.diag.detail : "");
    }
    err = m5_rev_configure(&rv);
    m5_check(&c, "config.valid_configure", err == LV_OK,
             "err=%u detail=%s", err,
             rv.diag.detail != NULL ? rv.diag.detail : "");
    if (err != LV_OK) {
        return m5_finish(&c);
    }
    err = m5_rev_configure(&rv);
    m5_check(&c, "config.configure_twice_rejected",
             err == LV_E_NOT_READY && rv.diag.reason == LV_REASON_NOT_READY &&
                 m5_detail_is(&rv.diag, LVMPS_REVOCATION_DETAIL_CONFIG),
             "err=%u detail=%s", err,
             rv.diag.detail != NULL ? rv.diag.detail : "");

    /* ---- B. fixtures ---- */
    m5_check(&c, "fx.template_in_bound",
             m5_ed_add_template(&rv.ed, T_IN, 1u, (uint32_t)LV_EFFECT_IN_BOUND,
                                (uint32_t)LV_EFFECT_DISPOSAL_INVERSE,
                                (uint32_t)LV_EFFECT_STATE, m5_cell(0u, 0u, 0u)) == LV_OK,
             "template add");
    {
        struct { uint64_t id; uint32_t state; uint32_t flags; uint64_t ho; } base[] = {
            {1u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {2u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {3u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {4u, LV_CONTRIBUTION_APPLIED, LV_CONTRIBUTION_FLAG_SHARED_WRITE, 0u},
            {5u, LV_CONTRIBUTION_APPLIED,
             LV_CONTRIBUTION_FLAG_SHARED_WRITE | LV_CONTRIBUTION_FLAG_EXCLUSIVE_RECOVERY_RIGHT, 0u},
            {6u, LV_CONTRIBUTION_UNDONE, 0u, 0u},
            {7u, LV_CONTRIBUTION_APPLIED, LV_CONTRIBUTION_FLAG_TRANSFERRED, 42u},
            {8u, LV_CONTRIBUTION_REGISTERED, 0u, 0u},
            {9u, LV_CONTRIBUTION_UNKNOWN, 0u, 0u},
            {10u, LV_CONTRIBUTION_COMPENSATED, 0u, 0u},
            {11u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {12u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {13u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {14u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {20u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {21u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {22u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {23u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {24u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {25u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {26u, LV_CONTRIBUTION_APPLIED, LV_CONTRIBUTION_FLAG_ALIASED, 0u},
            {27u, LV_CONTRIBUTION_APPLIED, 0u, 0u},
            {28u, LV_CONTRIBUTION_APPLIED,
             LV_CONTRIBUTION_FLAG_SHARED_WRITE | LV_CONTRIBUTION_FLAG_EXCLUSIVE_RECOVERY_RIGHT, 0u},
        };
        bool all_ok = true;
        for (size_t i = 0; i < sizeof(base) / sizeof(base[0]); i++) {
            if (add_item(&rv, base[i].id, base[i].state, base[i].flags, base[i].ho) != LV_OK) {
                all_ok = false;
            }
        }
        m5_check(&c, "fx.items_created", all_ok, "%zu items", sizeof(base) / sizeof(base[0]));
    }

    /* ---- C. begin: authorization, args, idempotency, unique right ---- */
    {
        uint64_t sel[2] = {1u, 2u};
        lv_revocation_request req;
        lv_revocation_report r1, r2, r3, r4;
        lv_err e;
        uint32_t acalls;
        rv.auth_verdict = LV_TRI_PROBLEM;
        rv.auth_status = LV_OK;
        e = begin_sel(&rv, sel, 2u, NULL, 9001u, &r1, &d);
        m5_check(&c, "begin.authorize_problem_fails_closed",
                 e == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_UNAUTHORIZED),
                 "err=%u reason=%u detail=%s", e, d.reason,
                 d.detail != NULL ? d.detail : "");
        rv.auth_verdict = LV_TRI_UNDECIDABLE;
        e = begin_sel(&rv, sel, 2u, NULL, 9002u, &r1, &d);
        m5_check(&c, "begin.authorize_undecidable_fails_closed",
                 e == LV_E_UNJUDGED && d.reason == LV_REASON_UNDECIDABLE &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_UNAUTHORIZED),
                 "err=%u reason=%u detail=%s", e, d.reason,
                 d.detail != NULL ? d.detail : "");
        rv.auth_verdict = LV_TRI_LEGAL;
        rv.auth_status = LV_E_NOT_READY;
        rv.auth_reason = LV_REASON_AUTH_UNAVAILABLE;
        e = begin_sel(&rv, sel, 2u, NULL, 9003u, &r1, &d);
        m5_check(&c, "begin.authorize_nonok_propagates_unavailable",
                 e == LV_E_NOT_READY &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_AUTHORIZE_UNAVAILABLE),
                 "err=%u detail=%s", e, d.detail != NULL ? d.detail : "");
        rv.auth_status = LV_OK;
        rv.auth_hook_err = LV_E_NOT_READY;
        e = begin_sel(&rv, sel, 2u, NULL, 9004u, &r1, &d);
        m5_check(&c, "begin.authorize_hook_error_unavailable",
                 e != LV_OK &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_AUTHORIZE_UNAVAILABLE),
                 "err=%u detail=%s", e, d.detail != NULL ? d.detail : "");
        rv.auth_hook_err = LV_OK;
        {
            lv_revocation_stats s;
            (void)m5_rev_stats(&rv, &s);
            m5_check(&c, "begin.failed_authorization_creates_no_record",
                     s.revocations == 0u && rv.ed.dispose_total == 0u,
                     "revocations=%u dispose=%d", s.revocations, rv.ed.dispose_total);
        }
        /* invalid args do not even call authorize */
        m5_rev_req_init(&rv, &req, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS, 9005u);
        req.contributions = sel;
        req.contribution_count = 2u;
        req.struct_size = 7u;
        acalls = rv.auth_calls;
        e = m5_rev_begin(&rv, &req, &r1, &d);
        m5_check(&c, "begin.bad_struct_args_zero_authorize",
                 e == LV_E_INTERNAL && d.reason == LV_REASON_INTERNAL &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_ARGS) &&
                     rv.auth_calls == acalls,
                 "err=%u detail=%s auth_calls_delta=%u", e,
                 d.detail != NULL ? d.detail : "", rv.auth_calls - acalls);
        m5_rev_req_init(&rv, &req, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS, 9006u);
        e = m5_rev_begin(&rv, &req, &r1, &d);
        m5_check(&c, "begin.contributions_empty_args",
                 e == LV_E_INTERNAL &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_ARGS),
                 "err=%u detail=%s", e, d.detail != NULL ? d.detail : "");
        {
            uint64_t dup[2] = {1u, 1u};
            e = begin_sel(&rv, dup, 2u, NULL, 9007u, &r1, &d);
            m5_check(&c, "begin.contributions_duplicate_args",
                     e == LV_E_INTERNAL &&
                         m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_ARGS),
                     "err=%u detail=%s", e, d.detail != NULL ? d.detail : "");
        }
        {
            lv_revocation_policy bad = m5_rev_policy(7u, 1u, 0u);
            e = begin_sel(&rv, sel, 2u, &bad, 9008u, &r1, &d);
            m5_check(&c, "begin.invalid_policy_args",
                     e == LV_E_INTERNAL &&
                         m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_ARGS),
                     "err=%u detail=%s", e, d.detail != NULL ? d.detail : "");
        }
        /* valid begin + never executes */
        m5_rev_req_init(&rv, &req, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS, 9010u);
        req.contributions = sel;
        req.contribution_count = 2u;
        e = m5_rev_begin(&rv, &req, &r1, &d);
        id1 = r1.revocation_id;
        m5_check(&c, "begin.valid_record_requested_state",
                 e == LV_OK && id1 != 0u &&
                     r1.scope == (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS &&
                     r1.complete == 0u && rv.ed.dispose_total == 0u,
                 "err=%u id=%llu phase=%u complete=%u", e,
                 (unsigned long long)id1, r1.phase, r1.complete);
        acalls = rv.auth_calls;
        e = m5_rev_begin(&rv, &req, &r2, &d);
        m5_check(&c, "begin.same_op_same_content_idempotent",
                 e == LV_OK && r2.revocation_id == id1 && rv.auth_calls == acalls,
                 "err=%u id=%llu auth_delta=%u", e,
                 (unsigned long long)r2.revocation_id, rv.auth_calls - acalls);
        {
            uint64_t sel3[1] = {3u};
            e = begin_sel(&rv, sel3, 1u, NULL, 9010u, &r3, &d);
            m5_check(&c, "begin.same_op_different_content_duplicate",
                     e == LV_E_TYPE_MISMATCH && d.reason == LV_REASON_TYPE_MISMATCH &&
                         m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_DUPLICATE),
                     "err=%u reason=%u detail=%s", e, d.reason,
                     d.detail != NULL ? d.detail : "");
        }
        {
            lv_revocation_stats s;
            (void)m5_rev_stats(&rv, &s);
            m5_check(&c, "begin.duplicate_leaves_one_record",
                     s.revocations == 1u, "revocations=%u", s.revocations);
        }
        /* unknown revocation id */
        e = m5_rev_get(&rv, UINT64_C(0xdeadbeef), &r4, &d);
        m5_check(&c, "error.unknown_revocation_get",
                 e == LV_E_STALE_HANDLE && d.reason == LV_REASON_HANDLE_STALE &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_UNKNOWN),
                 "err=%u detail=%s", e, d.detail != NULL ? d.detail : "");
        e = m5_rev_run(&rv, UINT64_C(0xdeadbeef), &r4, &d);
        m5_check(&c, "error.unknown_revocation_run",
                 e == LV_E_STALE_HANDLE &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_UNKNOWN),
                 "err=%u detail=%s", e, d.detail != NULL ? d.detail : "");

        /* ---- D. simple selective success: valid natural-proof (no remaining) ---- */
        rv.indep_remaining = 0u;
        rv.indep_required = 0u;
        rv.indep_covered = 0u;
        rv.indep_n = 0u;
        rv.indep_out_count = 0u;
        e = m5_rev_run(&rv, id1, &r1, &d);
        m5_check(&c, "run.selective_success_complete",
                 e == LV_OK && r1.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                     r1.verdict == (uint32_t)LV_REVOCATION_VERDICT_COMPLETE &&
                     r1.complete == 1u && r1.undone == 2u && r1.skipped == 0u &&
                     r1.refused == 0u && r1.residual == 0u && r1.compensated == 0u &&
                     r1.pending == 0u && r1.items_total == 2u,
                 "err=%u phase=%u verdict=%u complete=%u total=%u undone=%u skipped=%u refused=%u residual=%u pending=%u detail=%s",
                 e, r1.phase, r1.verdict, r1.complete, r1.items_total, r1.undone,
                 r1.skipped, r1.refused, r1.residual, r1.pending,
                 d.detail != NULL ? d.detail : "");
        {
            lv_revocation_item it;
            int rc = report_item(&rv, id1, 1u, &it);
            m5_check(&c, "report.undone_item_evidence_and_state",
                     rc == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_UNDONE &&
                         it.state == (uint32_t)LV_CONTRIBUTION_UNDONE &&
                         it.evidence.len > 0u && it.attempts >= 1u &&
                         it.basis != NULL &&
                         (strcmp(it.basis, LVMPS_REVOCATION_BASIS_UNDONE) == 0 ||
                          strcmp(it.basis, "revocation.basis_undone") == 0),
                     "rc=%d cat=%u state=%u evlen=%zu attempts=%u basis=%s", rc,
                     rc == 0 ? it.category : 0u, rc == 0 ? it.state : 0u,
                     rc == 0 ? it.evidence.len : 0u, rc == 0 ? it.attempts : 0u,
                     rc == 0 && it.basis != NULL ? it.basis : "N/A");
        }
        {
            lv_err e2 = m5_rev_run(&rv, id1, &r2, &d);
            m5_check(&c, "run.terminal_no_reexecution",
                     e2 == LV_OK && r2.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                         m5_ed_calls(&rv.ed, 1u) == 1 && m5_ed_calls(&rv.ed, 2u) == 1,
                     "err=%u calls1=%d calls2=%d", e2, m5_ed_calls(&rv.ed, 1u),
                     m5_ed_calls(&rv.ed, 2u));
        }
    }

    /* ---- E. freeze / drain / collect barrier ---- */
    {
        rv.collect_ids[0] = 11u;
        rv.collect_ids[1] = 12u;
        rv.collect_n = 2u;
        rv.collect_complete = 1u;
        rv.collect_err = LV_OK;
        rv.freeze_err = LV_OK;
        rv.probe_err = LV_OK;
        rv.probe_inflight = 2u;
        rv.probe_delayed = 1u;
        rv.probe_background = 0u;
        rv.auth_verdict = LV_TRI_LEGAL;
        rv.auth_status = LV_OK;
        int dispose_base = rv.ed.dispose_total;
        err = begin_task(&rv, 9100u, &rep, &d);
        id_task = rep.revocation_id;
        m5_check(&c, "barrier.task_begin", err == LV_OK && id_task != 0u,
                 "err=%u phase=%u", err, rep.phase);
        err = m5_rev_run(&rv, id_task, &rep, &d);
        m5_check(&c, "barrier.nonzero_counts_stay_freezing",
                 err == LV_OK && rep.phase == (uint32_t)LV_REVOCATION_PHASE_FREEZING &&
                     rep.complete == 0u && rep.drain_counts.in_flight == 2u &&
                     rep.drain_counts.delayed_writes == 1u && rv.collect_calls == 0u &&
                     rv.ed.dispose_total == dispose_base,
                 "err=%u phase=%u inflight=%llu delayed=%llu bg=%llu collect=%llu dispose=%d",
                 err, rep.phase, (unsigned long long)rep.drain_counts.in_flight,
                 (unsigned long long)rep.drain_counts.delayed_writes,
                 (unsigned long long)rep.drain_counts.background,
                 (unsigned long long)rv.collect_calls, rv.ed.dispose_total);
        rv.probe_inflight = 0u;
        rv.probe_delayed = 1u;
        rv.probe_background = 0u;
        err = m5_rev_run(&rv, id_task, &rep, &d);
        m5_check(&c, "barrier.delayed_writes_alone_block",
                 err == LV_OK && rep.phase == (uint32_t)LV_REVOCATION_PHASE_FREEZING &&
                     rep.drain_counts.delayed_writes == 1u && rv.collect_calls == 0u &&
                     rv.ed.dispose_total == dispose_base,
                 "phase=%u delayed=%llu collect=%llu dispose=%d", rep.phase,
                 (unsigned long long)rep.drain_counts.delayed_writes,
                 (unsigned long long)rv.collect_calls, rv.ed.dispose_total);
        rv.probe_inflight = 0u;
        rv.probe_delayed = 0u;
        rv.probe_background = 3u;
        err = m5_rev_run(&rv, id_task, &rep, &d);
        m5_check(&c, "barrier.background_alone_block",
                 err == LV_OK && rep.phase == (uint32_t)LV_REVOCATION_PHASE_FREEZING &&
                     rep.drain_counts.background == 3u && rv.collect_calls == 0u &&
                     rv.ed.dispose_total == dispose_base,
                 "phase=%u bg=%llu collect=%llu dispose=%d", rep.phase,
                 (unsigned long long)rep.drain_counts.background,
                 (unsigned long long)rv.collect_calls, rv.ed.dispose_total);
        rv.probe_inflight = 0u;
        rv.probe_delayed = 0u;
        rv.probe_background = 0u;
        err = m5_rev_run(&rv, id_task, &rep, &d);
        m5_check(&c, "barrier.all_zero_then_collect_and_complete",
                 err == LV_OK && rep.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                     rep.complete == 1u && rep.undone == 2u && rep.items_total == 2u &&
                     rv.collect_calls == 1u && m5_ed_calls(&rv.ed, 11u) == 1 &&
                     m5_ed_calls(&rv.ed, 12u) == 1,
                 "err=%u phase=%u complete=%u undone=%u collect=%llu calls=%d/%d",
                 err, rep.phase, rep.complete, rep.undone,
                 (unsigned long long)rv.collect_calls, m5_ed_calls(&rv.ed, 11u),
                 m5_ed_calls(&rv.ed, 12u));
    }

    /* ---- F. scope completeness / hook failures leave zero execution ---- */
    {
        int rc;
        rv.collect_ids[0] = 13u;
        rv.collect_ids[1] = 14u;
        rv.collect_n = 2u;
        rv.collect_complete = 0u;
        err = begin_task(&rv, 9110u, &rep, &d);
        rid = rep.revocation_id;
        err = m5_rev_run(&rv, rid, &rep, &d);
        m5_check(&c, "scope.incomplete_refused_zero_execution",
                 err == LV_OK && rep.phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED &&
                     rep.verdict == (uint32_t)LV_REVOCATION_VERDICT_REFUSED &&
                     rep.complete == 0u && rep.scope_incomplete == 1u &&
                     rep.undone == 0u && m5_ed_calls(&rv.ed, 13u) == 0 &&
                     m5_ed_calls(&rv.ed, 14u) == 0,
                 "err=%u phase=%u verdict=%u complete=%u incomplete=%u calls=%d",
                 err, rep.phase, rep.verdict, rep.complete, rep.scope_incomplete,
                 m5_ed_calls(&rv.ed, 13u));
        {
            lv_revocation_item i13;
            rc = report_item(&rv, rid, 13u, &i13);
            m5_check(&c, "scope.incomplete_rows_refused_no_undo",
                     rc == -1 || (rc == 0 &&
                         i13.category == (uint32_t)LV_REVOCATION_CAT_REFUSED),
                     "rc=%d cat=%u (no row or refused row; never undone)", rc,
                     rc == 0 ? i13.category : 0u);
        }
        /* over-capacity collect count */
        rv.collect_complete = 1u;
        rv.collect_n = 70u;
        err = begin_task(&rv, 9111u, &rep, &d);
        rid = rep.revocation_id;
        err = m5_rev_run(&rv, rid, &rep, &d);
        m5_check(&c, "scope.over_capacity_refused",
                 err == LV_OK && rep.phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED &&
                     rep.scope_incomplete == 1u && rep.undone == 0u &&
                     rv.ed.dispose_total >= 0 && m5_ed_calls(&rv.ed, 13u) == 0,
                 "err=%u phase=%u incomplete=%u", err, rep.phase, rep.scope_incomplete);
        /* duplicate ids */
        rv.collect_n = 2u;
        rv.collect_ids[0] = 13u;
        rv.collect_ids[1] = 13u;
        err = begin_task(&rv, 9112u, &rep, &d);
        rid = rep.revocation_id;
        err = m5_rev_run(&rv, rid, &rep, &d);
        m5_check(&c, "scope.duplicate_ids_refused",
                 err == LV_OK && rep.phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED &&
                     rep.scope_incomplete == 1u && m5_ed_calls(&rv.ed, 13u) == 0,
                 "err=%u phase=%u incomplete=%u", err, rep.phase, rep.scope_incomplete);
        /* zero id */
        rv.collect_ids[0] = 0u;
        rv.collect_ids[1] = 14u;
        err = begin_task(&rv, 9113u, &rep, &d);
        rid = rep.revocation_id;
        err = m5_rev_run(&rv, rid, &rep, &d);
        m5_check(&c, "scope.zero_id_refused",
                 err == LV_OK && rep.phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED &&
                     rep.scope_incomplete == 1u && m5_ed_calls(&rv.ed, 14u) == 0,
                 "err=%u phase=%u incomplete=%u", err, rep.phase, rep.scope_incomplete);
        /* collect hook error */
        rv.collect_ids[0] = 13u;
        rv.collect_ids[1] = 14u;
        rv.collect_err = LV_E_NOT_READY;
        err = begin_task(&rv, 9114u, &rep, &d);
        rid = rep.revocation_id;
        err = m5_rev_run(&rv, rid, &rep, &d);
        m5_check(&c, "scope.collect_hook_error_propagates_no_exec",
                 err == LV_E_NOT_READY &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_SCOPE) &&
                     m5_ed_calls(&rv.ed, 13u) == 0 && m5_ed_calls(&rv.ed, 14u) == 0,
                 "err=%u detail=%s", err, d.detail != NULL ? d.detail : "");
        rv.collect_err = LV_OK;
        /* freeze hook error */
        rv.freeze_err = LV_E_NOT_READY;
        err = begin_task(&rv, 9115u, &rep, &d);
        rid = rep.revocation_id;
        err = m5_rev_run(&rv, rid, &rep, &d);
        m5_check(&c, "barrier.freeze_hook_error_no_exec",
                 err == LV_E_NOT_READY &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_FREEZE) &&
                     m5_ed_calls(&rv.ed, 13u) == 0,
                 "err=%u detail=%s", err, d.detail != NULL ? d.detail : "");
        rv.freeze_err = LV_OK;
        /* probe hook error */
        rv.probe_err = LV_E_NOT_READY;
        err = begin_task(&rv, 9116u, &rep, &d);
        rid = rep.revocation_id;
        err = m5_rev_run(&rv, rid, &rep, &d);
        m5_check(&c, "barrier.probe_hook_error_no_exec",
                 err == LV_E_NOT_READY &&
                     m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_PROBE) &&
                     m5_ed_calls(&rv.ed, 13u) == 0,
                 "err=%u detail=%s", err, d.detail != NULL ? d.detail : "");
        rv.probe_err = LV_OK;
        rv.freeze_calls = 0u;
        rv.probe_calls = 0u;
    }

    /* ---- G. independence evidence validation (CONTRIBUTIONS, default DENY) ---- */
    {
        uint64_t sel[1] = {20u};
        lv_revocation_report pr;
        lv_diag pd;
        lv_revocation_policy deny;
        const char *unproven = LVMPS_REVOCATION_BASIS_INDEPENDENCE_UNPROVEN;
        const char *confl = LVMPS_REVOCATION_BASIS_INDEPENDENCE_CONFLICT;
        memset(&deny, 0, sizeof(deny));
        deny.struct_size = (uint32_t)sizeof(deny);
        deny.independence_mode = (uint32_t)LV_REVOCATION_INDEPENDENCE_DENY;
        #define CHECK_DENY(tag, seq) do { \
            lv_err be = begin_sel(&rv, sel, 1u, &deny, (seq), &rep, &d); \
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd); \
            lv_revocation_item it; int irc = report_item(&rv, rep.revocation_id, 20u, &it); \
            bool basis_ok = (irc == 0 && it.basis != NULL && \
                (strcmp(it.basis, unproven) == 0 || strcmp(it.basis, confl) == 0)); \
            m5_check(&c, tag, be == LV_OK && re == LV_OK && \
                     pr.phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED && \
                     pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_REFUSED && \
                     pr.complete == 0u && pr.undone == 0u && pr.refused >= 1u && \
                     irc == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_REFUSED && \
                     basis_ok && m5_ed_calls(&rv.ed, 20u) == 0 && rv.isolate_calls == 0u, \
                 "be=%u re=%u phase=%u verdict=%u cat=%u basis=%s calls=%d iso=%llu", \
                 be, re, pr.phase, pr.verdict, irc == 0 ? it.category : 0u, \
                 irc == 0 && it.basis != NULL ? it.basis : "N/A", \
                 m5_ed_calls(&rv.ed, 20u), (unsigned long long)rv.isolate_calls); \
        } while (0)
        set_indep_valid(&rv, 20u, 21u);
        rv.indep[0].status = (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
        CHECK_DENY("indep.not_proven_denies", 9201u);
        set_indep_valid(&rv, 20u, 21u);
        rv.indep[0].status = (uint32_t)LV_INDEPENDENCE_CONFLICT;
        CHECK_DENY("indep.conflict_denies", 9202u);
        set_indep_valid(&rv, 20u, 21u);
        rv.indep[0].flags &= ~(uint32_t)LV_INDEPENDENCE_FLAG_LOCAL_RESULTS_UNCHANGED;
        CHECK_DENY("indep.missing_mandatory_flag_denies", 9203u);
        set_indep_valid(&rv, 20u, 21u);
        rv.indep[0].forward_commutative = 0u;
        CHECK_DENY("indep.flag_field_contradiction_denies", 9204u);
        set_indep_valid(&rv, 20u, 21u);
        rv.indep[0].alias_detected = 1u;
        CHECK_DENY("indep.alias_detected_denies", 9205u);
        set_indep_valid(&rv, 20u, 21u);
        rv.indep[0].shared_write = 1u;
        rv.indep[0].flags |= (uint32_t)LV_INDEPENDENCE_FLAG_SHARED_WRITE;
        rv.indep[0].exclusive_recovery_right = 0u;
        CHECK_DENY("indep.shared_write_without_exclusive_denies", 9206u);
        set_indep_valid(&rv, 20u, 21u);
        rv.indep_covered = 0u;
        CHECK_DENY("indep.covered_pairs_short_denies", 9208u);
        set_indep_valid(&rv, 20u, 21u);
        rv.indep_out_count = 2u;
        CHECK_DENY("indep.out_count_mismatch_denies", 9209u);
        set_indep_valid(&rv, 20u, 21u);
        memset(&rv.indep[0].evidence, 0, sizeof(rv.indep[0].evidence));
        CHECK_DENY("indep.empty_evidence_denies", 9211u);
        set_indep_valid(&rv, 20u, 21u);
        /* both sides selected: selected {20,24}, other 21 -> one evidence invalid */
        set_indep_valid(&rv, 20u, 21u);
        rv.indep_n = 2u;
        rv.indep[1] = rv.indep[0];
        m5_ev_set(&rv.indep[1], 24u, 20u, DOMAIN_ID, EXECGEN);
        rv.indep_out_count = 2u;
        rv.indep_remaining = 1u;
        rv.indep_required = 2u;
        rv.indep_covered = 2u;
        {
            uint64_t sel2[2] = {20u, 24u};
            lv_err be = begin_sel(&rv, sel2, 2u, &deny, 9214u, &rep, &d);
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "indep.both_sides_selected_denies",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED &&
                         pr.complete == 0u && pr.undone == 0u &&
                         m5_ed_calls(&rv.ed, 20u) == 0 && m5_ed_calls(&rv.ed, 24u) == 0,
                     "be=%u re=%u phase=%u undone=%u", be, re, pr.phase, pr.undone);
        }
        /* hook error / over-capacity -> not proven (or hook error propagated, no exec) */
        {
            set_indep_valid(&rv, 20u, 21u);
            rv.independence_err = LV_E_NOT_READY;
            lv_err be = begin_sel(&rv, sel, 1u, &deny, 9215u, &rep, &d);
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "indep.hook_error_no_execution_never_complete",
                     be == LV_OK && (re != LV_OK ||
                         (pr.phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED &&
                          pr.complete == 0u)) ,
                     "re=%u phase=%u complete=%u", re, pr.phase, pr.complete);
            rv.independence_err = LV_OK;
            /* over-capacity evidence count */
            set_indep_valid(&rv, 20u, 21u);
            rv.indep_out_count = 17u;
            be = begin_sel(&rv, sel, 1u, &deny, 9216u, &rep, &d);
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "indep.over_capacity_treated_unproven_no_exec",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED &&
                         pr.complete == 0u && m5_ed_calls(&rv.ed, 20u) == 0,
                     "re=%u phase=%u complete=%u calls=%d", re, pr.phase, pr.complete,
                     m5_ed_calls(&rv.ed, 20u));
        }
        #undef CHECK_DENY
        /* ISOLATE policy */
        {
            lv_revocation_policy iso = m5_rev_policy(
                (uint32_t)LV_REVOCATION_INDEPENDENCE_ISOLATE,
                (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE, 0u);
            uint64_t calls_before = rv.isolate_calls;
            set_indep_valid(&rv, 20u, 21u);
            rv.indep[0].status = (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
            lv_err be = begin_sel(&rv, sel, 1u, &iso, 9220u, &rep, &d);
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "indep.isolate_policy_isolates_no_undo",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_ISOLATED &&
                         pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_ISOLATED &&
                         pr.complete == 0u && pr.undone == 0u &&
                         pr.isolation_mode == LV_REVOCATION_ISOLATE_COMBINATION &&
                         rv.isolate_calls == calls_before + 1u &&
                         rv.isolate_mode == LV_REVOCATION_ISOLATE_COMBINATION &&
                         m5_ed_calls(&rv.ed, 20u) == 0,
                     "re=%u phase=%u verdict=%u iso_mode=%u iso_calls=%llu calls20=%d",
                     re, pr.phase, pr.verdict, pr.isolation_mode,
                     (unsigned long long)rv.isolate_calls, m5_ed_calls(&rv.ed, 20u));
            {
                lv_revocation_item it;
                int irc = report_item(&rv, rep.revocation_id, 20u, &it);
                m5_check(&c, "indep.isolated_item_not_undone",
                         irc == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                             it.basis != NULL &&
                             strcmp(it.basis, LVMPS_REVOCATION_BASIS_ISOLATED) == 0,
                         "irc=%d cat=%u basis=%s", irc, irc == 0 ? it.category : 0u,
                         irc == 0 && it.basis != NULL ? it.basis : "N/A");
            }
            /* isolate hook error propagates, not ISOLATED success */
            rv.isolate_err = LV_E_NOT_READY;
            be = begin_sel(&rv, sel, 1u, &iso, 9221u, &rep, &d);
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "indep.isolate_hook_error_fails_not_success",
                     be == LV_OK && re != LV_OK &&
                         pd.detail != NULL &&
                         strcmp(pd.detail, LVMPS_REVOCATION_DETAIL_ISOLATE) == 0 &&
                         pr.phase != (uint32_t)LV_REVOCATION_PHASE_ISOLATED &&
                         m5_ed_calls(&rv.ed, 20u) == 0,
                     "re=%u phase=%u detail=%s calls20=%d", re, pr.phase,
                     pd.detail != NULL ? pd.detail : "", m5_ed_calls(&rv.ed, 20u));
            rv.isolate_err = LV_OK;
            /* isolate OK but empty evidence is not ISOLATED success */
            rv.isolate_empty_ev = 1;
            be = begin_sel(&rv, sel, 1u, &iso, 9222u, &rep, &d);
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "indep.isolate_empty_evidence_failed",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                         pr.complete == 0u && pr.undone == 0u &&
                         m5_ed_calls(&rv.ed, 20u) == 0,
                     "re=%u phase=%u complete=%u", re, pr.phase, pr.complete);
            rv.isolate_empty_ev = 0;
        }
        /* valid proof last: selected {22}, other {23} -> COMPLETED */
        {
            uint64_t selok[1] = {22u};
            set_indep_valid(&rv, 22u, 23u);
            lv_err be = begin_sel(&rv, selok, 1u, &deny, 9230u, &rep, &d);
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "indep.valid_evidence_allows_selective_undo",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                         pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_COMPLETE &&
                         pr.complete == 1u && pr.undone == 1u &&
                         m5_ed_calls(&rv.ed, 22u) == 1,
                     "be=%u re=%u phase=%u verdict=%u complete=%u undone=%u calls22=%d",
                     be, re, pr.phase, pr.verdict, pr.complete, pr.undone,
                     m5_ed_calls(&rv.ed, 22u));
        }
    }

    /* ---- H. shared-write / alias policy ---- */
    {
        lv_revocation_report pr;
        lv_diag pd;
        lv_err be, re;
        rv.indep_remaining = 0u;
        rv.indep_required = 0u;
        rv.indep_covered = 0u;
        rv.indep_n = 0u;
        rv.indep_out_count = 0u;
        /* default REFUSE, mixed with independent item */
        {
            uint64_t sel[2] = {4u, 25u};
            be = begin_sel(&rv, sel, 2u, NULL, 9301u, &rep, &d);
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            lv_revocation_item i4;
            int rc = report_item(&rv, rep.revocation_id, 4u, &i4);
            m5_check(&c, "shared.refuse_item_no_dispose_independent_continues",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                         pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_FAILED &&
                         pr.complete == 0u && pr.refused == 1u && pr.undone == 1u &&
                         rc == 0 && i4.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                         i4.basis != NULL &&
                         strcmp(i4.basis, LVMPS_REVOCATION_BASIS_SHARED_WRITE) == 0 &&
                         i4.attempts == 0u && m5_ed_calls(&rv.ed, 4u) == 0 &&
                         m5_ed_calls(&rv.ed, 25u) == 1,
                     "re=%u phase=%u verdict=%u complete=%u refused=%u undone=%u i4cat=%u i4basis=%s att=%u calls4=%d calls25=%d",
                     re, pr.phase, pr.verdict, pr.complete, pr.refused, pr.undone,
                     rc == 0 ? i4.category : 0u,
                     rc == 0 && i4.basis != NULL ? i4.basis : "N/A",
                     rc == 0 ? i4.attempts : 0u, m5_ed_calls(&rv.ed, 4u),
                     m5_ed_calls(&rv.ed, 25u));
        }
        /* aliased item alone -> shared_write refusal */
        {
            uint64_t sel[1] = {26u};
            be = begin_sel(&rv, sel, 1u, NULL, 9302u, &rep, &d);
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            lv_revocation_item i26;
            int rc = report_item(&rv, rep.revocation_id, 26u, &i26);
            m5_check(&c, "shared.aliased_without_exclusive_refused",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                         pr.complete == 0u && rc == 0 &&
                         i26.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                         i26.basis != NULL &&
                         strcmp(i26.basis, LVMPS_REVOCATION_BASIS_SHARED_WRITE) == 0 &&
                         m5_ed_calls(&rv.ed, 26u) == 0,
                     "re=%u phase=%u cat=%u basis=%s calls26=%d", re, pr.phase,
                     rc == 0 ? i26.category : 0u,
                     rc == 0 && i26.basis != NULL ? i26.basis : "N/A",
                     m5_ed_calls(&rv.ed, 26u));
        }
        /* ISOLATE shared mode */
        {
            uint64_t sel[1] = {4u};
            lv_revocation_policy pol = m5_rev_policy(1u,
                (uint32_t)LV_REVOCATION_SHARED_WRITE_ISOLATE, 0u);
            uint64_t before = rv.isolate_calls;
            be = begin_sel(&rv, sel, 1u, &pol, 9303u, &rep, &d);
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "shared.isolate_mode_isolates_no_dispose",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_ISOLATED &&
                         pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_ISOLATED &&
                         pr.complete == 0u && pr.undone == 0u &&
                         pr.isolation_mode == LV_REVOCATION_ISOLATE_COMBINATION &&
                         rv.isolate_calls == before + 1u &&
                         rv.isolate_mode == LV_REVOCATION_ISOLATE_COMBINATION &&
                         m5_ed_calls(&rv.ed, 4u) == 0,
                     "re=%u phase=%u verdict=%u iso_mode=%u iso_calls=%llu calls4=%d",
                     re, pr.phase, pr.verdict, pr.isolation_mode,
                     (unsigned long long)rv.isolate_calls, m5_ed_calls(&rv.ed, 4u));
        }
        /* SEQUENTIAL_REBUILD mode */
        {
            uint64_t sel[1] = {4u};
            lv_revocation_policy pol = m5_rev_policy(1u,
                (uint32_t)LV_REVOCATION_SHARED_WRITE_SEQUENTIAL_REBUILD, 0u);
            uint64_t before = rv.isolate_calls;
            be = begin_sel(&rv, sel, 1u, &pol, 9304u, &rep, &d);
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "shared.sequential_rebuild_isolates_with_mode2",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_ISOLATED &&
                         pr.isolation_mode == LV_REVOCATION_ISOLATE_SEQUENTIAL_REBUILD &&
                         rv.isolate_calls == before + 1u &&
                         rv.isolate_mode == LV_REVOCATION_ISOLATE_SEQUENTIAL_REBUILD &&
                         m5_ed_calls(&rv.ed, 4u) == 0,
                     "re=%u phase=%u iso_mode=%u hook_mode=%u calls4=%d", re, pr.phase,
                     pr.isolation_mode, rv.isolate_mode, m5_ed_calls(&rv.ed, 4u));
        }
        /* exclusive recovery right delegates to effect dispose */
        {
            uint64_t sel[1] = {5u};
            be = begin_sel(&rv, sel, 1u, NULL, 9305u, &rep, &d);
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "shared.exclusive_recovery_right_delegates_to_dispose",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                         pr.complete == 1u && pr.undone == 1u &&
                         m5_ed_calls(&rv.ed, 5u) == 1,
                     "re=%u phase=%u complete=%u undone=%u calls5=%d", re, pr.phase,
                     pr.complete, pr.undone, m5_ed_calls(&rv.ed, 5u));
        }
        /* exclusive but effect refuses -> REFUSED/failed, never success */
        {
            uint64_t sel[1] = {28u};
            m5_ed_set_mode(&rv.ed, 28u, M5_ED_REFUSED);
            be = begin_sel(&rv, sel, 1u, NULL, 9306u, &rep, &d);
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            lv_revocation_item i28;
            int rc = report_item(&rv, rep.revocation_id, 28u, &i28);
            m5_check(&c, "shared.effect_refusal_propagates_to_failed",
                     be == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                         pr.complete == 0u && pr.refused == 1u && rc == 0 &&
                         i28.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                         i28.basis != NULL &&
                         strcmp(i28.basis, LVMPS_REVOCATION_BASIS_REFUSED_EFFECT) == 0,
                     "re=%u phase=%u complete=%u refused=%u cat=%u basis=%s", re,
                     pr.phase, pr.complete, pr.refused, rc == 0 ? i28.category : 0u,
                     rc == 0 && i28.basis != NULL ? i28.basis : "N/A");
        }
    }

    /* ---- I. stats consistency ---- */
    {
        err = m5_rev_stats(&rv, &st);
        m5_check(&c, "stats.counter_consistency",
                 err == LV_OK && st.dispose_calls == (uint64_t)rv.ed.dispose_total &&
                     st.compensation_calls == rv.comp_calls &&
                     st.query_calls == rv.query_calls &&
                     st.isolates >= 1u && st.isolates <= rv.isolate_calls &&
                     st.independence_checks == rv.independence_calls,
                 "err=%u dispose=%llu/%d comp=%llu/%llu query=%llu/%llu iso=%llu/%llu indep=%llu/%llu",
                 err, (unsigned long long)st.dispose_calls, rv.ed.dispose_total,
                 (unsigned long long)st.compensation_calls,
                 (unsigned long long)rv.comp_calls, (unsigned long long)st.query_calls,
                 (unsigned long long)rv.query_calls, (unsigned long long)st.isolates,
                 (unsigned long long)rv.isolate_calls,
                 (unsigned long long)st.independence_checks,
                 (unsigned long long)rv.independence_calls);
    }

    return m5_finish(&c);
}

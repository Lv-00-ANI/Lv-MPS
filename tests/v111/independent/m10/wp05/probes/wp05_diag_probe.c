/* WP-05 MPS-16 independent diagnostics/evidence-envelope probe.
 * Public headers only: lvmps/common.h, kernel/judge.h, kernel/fixed_point.h.
 * Oracle: D13 v1.11 section 13; judged decider rules in judge.h. */
#include "wp05_probe_common.h"

#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t k_evbuf[4] = {'E', 'V', 'I', 'D'};
static const uint8_t k_view[4] = {'V', 'I', 'E', 'W'};
static const uint8_t k_facts[5] = {'F', 'A', 'C', 'T', 'S'};

static lv_judge_request req_of(uint32_t kind) {
    lv_judge_request q;
    memset(&q, 0, sizeof(q));
    q.judge_kind = kind;
    q.view_codec = 1u;
    q.view.ptr = k_view;
    q.view.len = sizeof(k_view);
    q.facts_codec = 1u;
    q.mode = (uint32_t)LV_MODE_RESTRICTED;
    q.facts.ptr = k_facts;
    q.facts.len = sizeof(k_facts);
    q.budget.steps = 100u;
    q.budget.bytes = 1024u;
    q.budget.depth = 4u;
    q.op.issuance_domain = 1u;
    q.op.boot_generation = lvmps_boot_generation();
    q.op.sequence = 7u;
    q.subject.realm = 1u;
    q.subject.instance = 2u;
    q.subject.generation = 1u;
    return q;
}

static lv_err dec_error(void *ctx, const lv_judge_request *rq, lv_verdict *out) {
    (void)ctx; (void)rq;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL; /* buggy decider: must not survive judge fail-closed */
    out->status = LV_E_INTERNAL;
    out->reason = LV_REASON_INTERNAL;
    out->diag.status = LV_E_INTERNAL;
    out->diag.reason = LV_REASON_INTERNAL;
    return LV_E_INTERNAL;
}

static lv_err dec_invalid_verdict(void *ctx, const lv_judge_request *rq, lv_verdict *out) {
    (void)ctx; (void)rq;
    memset(out, 0, sizeof(*out));
    out->verdict = (lv_tri)99; /* invalid enumerator */
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

static lv_err dec_budget(void *ctx, const lv_judge_request *rq, lv_verdict *out) {
    (void)ctx; (void)rq;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_OK;
    out->reason = LV_REASON_BUDGET_EXHAUSTED;
    out->diag.status = LV_OK;
    out->diag.reason = LV_REASON_BUDGET_EXHAUSTED;
    out->diag.budget_kind = (uint32_t)LV_BUDGET_STEPS;
    return LV_OK;
}

static lv_err dec_legal(void *ctx, const lv_judge_request *rq, lv_verdict *out) {
    (void)ctx; (void)rq;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    out->evidence.version = 7u;
    out->evidence.data = k_evbuf;
    out->evidence.len = sizeof(k_evbuf);
    out->evidence.digest = lvmps_fnv1a64(k_evbuf, sizeof(k_evbuf));
    out->diag.status = LV_OK;
    out->diag.reason = LV_REASON_NONE;
    return LV_OK;
}

static int bind_one(lv_judge *j, const char *id, lv_err (*fn)(void *, const lv_judge_request *, lv_verdict *)) {
    lv_decider d;
    lv_diag dg;
    memset(&d, 0, sizeof(d));
    memset(&dg, 0, sizeof(dg));
    d.api_version = LVMPS_DECIDER_API_VERSION;
    d.judge_kind = (uint32_t)LV_JUDGE_TYPE;
    d.version = 3u;
    d.id = id;
    d.id_hash = lvmps_fnv1a64(id, strlen(id));
    d.decide = fn;
    return lvmps_judge_bind(j, &d, &dg) == LV_OK;
}

int main(void) {
    wp05_ctx c;
    const size_t arena_bytes = 8u * 1024u * 1024u;
    uint8_t *mem;
    lv_arena *arena = NULL;
    lv_judge *j_no = NULL, *j_err = NULL, *j_inv = NULL, *j_bud = NULL, *j_leg = NULL;
    lv_verdict v;
    lv_diag dg;
    lv_err err;
    int ok;

    wp05_init(&c, "wp05-diag", "diagnostics");
    mem = aligned_alloc(64u, arena_bytes);
    if (mem == NULL || lvmps_arena_create(mem, arena_bytes, &arena) != LV_OK) {
        wp05_block(&c, "diagnostics.arena", "D13-13:result-envelope", "arena",
                   "environment_error", "arena init failed");
        return wp05_finish(&c);
    }

    /* --- tri-state lattice and name table (common.h) --- */
    ok = lvmps_tri_and(LV_TRI_LEGAL, LV_TRI_LEGAL) == LV_TRI_LEGAL &&
         lvmps_tri_and(LV_TRI_LEGAL, LV_TRI_PROBLEM) == LV_TRI_PROBLEM &&
         lvmps_tri_and(LV_TRI_PROBLEM, LV_TRI_LEGAL) == LV_TRI_PROBLEM &&
         lvmps_tri_and(LV_TRI_LEGAL, LV_TRI_UNDECIDABLE) == LV_TRI_UNDECIDABLE &&
         lvmps_tri_and(LV_TRI_UNDECIDABLE, LV_TRI_LEGAL) == LV_TRI_UNDECIDABLE &&
         lvmps_tri_and(LV_TRI_PROBLEM, LV_TRI_UNDECIDABLE) == LV_TRI_PROBLEM &&
         lvmps_tri_and(LV_TRI_UNDECIDABLE, LV_TRI_PROBLEM) == LV_TRI_PROBLEM &&
         lvmps_tri_and(LV_TRI_PROBLEM, LV_TRI_PROBLEM) == LV_TRI_PROBLEM &&
         lvmps_tri_and(LV_TRI_UNDECIDABLE, LV_TRI_UNDECIDABLE) == LV_TRI_UNDECIDABLE &&
         lvmps_tri_and((lv_tri)7, LV_TRI_LEGAL) == LV_TRI_UNDECIDABLE &&
         lvmps_tri_and(LV_TRI_LEGAL, (lv_tri)7) == LV_TRI_UNDECIDABLE;
    wp05_check(&c, "diag.tri_lattice", ok, "D13-13:three-state-is-evidence",
               "lvmps_tri_and", "tri_lattice_mismatch", "tri-state conjunction truth table");

    ok = strcmp(lvmps_tri_name(LV_TRI_UNDECIDABLE), "UNDECIDABLE") == 0 &&
         strcmp(lvmps_reason_name(LV_REASON_CHECKER_UNAVAILABLE), "CHECKER_UNAVAILABLE") == 0 &&
         strcmp(lvmps_reason_name(LV_REASON_BUDGET_EXHAUSTED), "BUDGET_EXHAUSTED") == 0 &&
         strcmp(lvmps_err_name(LV_E_UNJUDGED), "E_UNJUDGED") == 0 &&
         strcmp(lvmps_reason_name(LV_REASON_CHECKER_UNAVAILABLE),
                lvmps_reason_name(LV_REASON_BUDGET_EXHAUSTED)) != 0;
    wp05_check(&c, "diag.named_reason_distinct", ok, "D13-13:named-reason",
               "lvmps_reason_name", "reason_names_collide", "reason tokens distinct");

    /* --- missing decider: fail closed, named reason, undecidable --- */
    memset(&dg, 0, sizeof(dg));
    memset(&v, 0, sizeof(v));
    err = lvmps_judge_create(arena, &j_no);
    if (err == LV_OK) {
        lv_judge_request q = req_of((uint32_t)LV_JUDGE_TYPE);
        err = lvmps_judge_decide(j_no, &q, &v, &dg);
        ok = err == LV_E_UNJUDGED && v.verdict == LV_TRI_UNDECIDABLE &&
             v.status == LV_E_UNJUDGED && v.reason == LV_REASON_CHECKER_UNAVAILABLE &&
             dg.status == LV_E_UNJUDGED && dg.reason == LV_REASON_CHECKER_UNAVAILABLE;
        wp05_check(&c, "diag.missing_checker_fails_closed", ok,
                   "T5:MPS-16:fault_checker_missing", "lvmps_judge_decide",
                   "missing_checker_passed",
                   "err=%u verdict=%d vstatus=%u vreason=%u dstatus=%u dreason=%u detail=%s",
                   (unsigned)err, (int)v.verdict, (unsigned)v.status, (unsigned)v.reason,
                   (unsigned)dg.status, (unsigned)dg.reason,
                   dg.detail != NULL ? dg.detail : "NULL");

        /* bind only TYPE, request CONSTRAINT: missing per-kind decider is still not a pass */
        ok = bind_one(j_no, "wp05.decider.legal", dec_legal);
        memset(&dg, 0, sizeof(dg));
        memset(&v, 0, sizeof(v));
        {
            lv_judge_request qc = req_of((uint32_t)LV_JUDGE_CONSTRAINT);
            err = lvmps_judge_decide(j_no, &qc, &v, &dg);
        }
        ok = ok && err == LV_E_UNJUDGED && v.verdict == LV_TRI_UNDECIDABLE &&
             v.reason == LV_REASON_CHECKER_UNAVAILABLE &&
             dg.reason == LV_REASON_CHECKER_UNAVAILABLE;
        wp05_check(&c, "diag.missing_kind_checker_fails_closed", ok,
                   "D13-13:checker-missing-not-pass", "lvmps_judge_decide",
                   "unbound_kind_passed",
                   "err=%u verdict=%d reason=%u dreason=%u", (unsigned)err,
                   (int)v.verdict, (unsigned)v.reason, (unsigned)dg.reason);
    } else {
        wp05_block(&c, "diag.missing_checker_fails_closed", "T5:MPS-16:fault_checker_missing",
                   "lvmps_judge_create", "fixture_error", "judge_create failed");
    }

    /* --- decider returning error with (buggy) LEGAL must fail closed --- */
    memset(&dg, 0, sizeof(dg));
    memset(&v, 0, sizeof(v));
    err = lvmps_judge_create(arena, &j_err);
    if (err == LV_OK && bind_one(j_err, "wp05.decider.error", dec_error)) {
        lv_judge_request q = req_of((uint32_t)LV_JUDGE_TYPE);
        err = lvmps_judge_decide(j_err, &q, &v, &dg);
        ok = err != LV_OK && v.verdict == LV_TRI_UNDECIDABLE &&
             v.verdict != LV_TRI_LEGAL;
        wp05_check(&c, "diag.decider_error_never_legal", ok,
                   "D13-13:error-never-legal", "lvmps_judge_decide",
                   "error_treated_as_legal",
                   "err=%u verdict=%d vstatus=%u vreason=%u dstatus=%u dreason=%u",
                   (unsigned)err, (int)v.verdict, (unsigned)v.status, (unsigned)v.reason,
                   (unsigned)dg.status, (unsigned)dg.reason);
    } else {
        wp05_block(&c, "diag.decider_error_never_legal", "D13-13:error-never-legal",
                   "lvmps_judge_bind", "fixture_error", "judge create/bind failed");
    }

    /* --- invalid verdict enum must fail closed --- */
    memset(&dg, 0, sizeof(dg));
    memset(&v, 0, sizeof(v));
    err = lvmps_judge_create(arena, &j_inv);
    if (err == LV_OK && bind_one(j_inv, "wp05.decider.invalid", dec_invalid_verdict)) {
        lv_judge_request q = req_of((uint32_t)LV_JUDGE_TYPE);
        err = lvmps_judge_decide(j_inv, &q, &v, &dg);
        ok = err == LV_E_UNJUDGED && v.verdict == LV_TRI_UNDECIDABLE &&
             dg.status == LV_E_UNJUDGED;
        wp05_check(&c, "diag.invalid_verdict_fails_closed", ok,
                   "D13-13:invalid-verdict-not-legal", "lvmps_judge_decide",
                   "invalid_verdict_accepted",
                   "err=%u verdict=%d dstatus=%u dreason=%u", (unsigned)err,
                   (int)v.verdict, (unsigned)dg.status, (unsigned)dg.reason);
    } else {
        wp05_block(&c, "diag.invalid_verdict_fails_closed", "D13-13:invalid-verdict-not-legal",
                   "lvmps_judge_bind", "fixture_error", "judge create/bind failed");
    }

    /* --- budget exhaustion: UNDECIDABLE + BUDGET_EXHAUSTED preserved --- */
    memset(&dg, 0, sizeof(dg));
    memset(&v, 0, sizeof(v));
    err = lvmps_judge_create(arena, &j_bud);
    if (err == LV_OK && bind_one(j_bud, "wp05.decider.budget", dec_budget)) {
        lv_judge_request q = req_of((uint32_t)LV_JUDGE_TYPE);
        q.budget.steps = 1u;
        err = lvmps_judge_decide(j_bud, &q, &v, &dg);
        ok = err == LV_OK && v.verdict == LV_TRI_UNDECIDABLE &&
             v.reason == LV_REASON_BUDGET_EXHAUSTED &&
             dg.reason == LV_REASON_BUDGET_EXHAUSTED;
        wp05_check(&c, "diag.budget_undecidable_preserved", ok,
                   "D13-13:budget-undecidable-not-upgraded", "lvmps_judge_decide",
                   "budget_upgraded", "err=%u verdict=%d reason=%u dreason=%u",
                   (unsigned)err, (int)v.verdict, (unsigned)v.reason, (unsigned)dg.reason);
    } else {
        wp05_block(&c, "diag.budget_undecidable_preserved",
                   "D13-13:budget-undecidable-not-upgraded", "lvmps_judge_bind",
                   "fixture_error", "judge create/bind failed");
    }

    /* --- legal verdict carries evidence envelope digest intact --- */
    memset(&dg, 0, sizeof(dg));
    memset(&v, 0, sizeof(v));
    err = lvmps_judge_create(arena, &j_leg);
    if (err == LV_OK && bind_one(j_leg, "wp05.decider.legal2", dec_legal)) {
        lv_judge_request q = req_of((uint32_t)LV_JUDGE_TYPE);
        err = lvmps_judge_decide(j_leg, &q, &v, &dg);
        ok = err == LV_OK && v.verdict == LV_TRI_LEGAL &&
             v.evidence.kind == (uint32_t)LV_EVIDENCE_VERDICT && v.evidence.version == 7u &&
             v.evidence.len == sizeof(k_evbuf) && v.evidence.data != NULL &&
             memcmp(v.evidence.data, k_evbuf, sizeof(k_evbuf)) == 0 &&
             v.evidence.digest == lvmps_fnv1a64(k_evbuf, sizeof(k_evbuf));
        wp05_check(&c, "diag.legal_evidence_digest_intact", ok,
                   "D13-13:evidence-envelope-traceability", "lv_verdict.evidence",
                   "evidence_digest_lost", "err=%u verdict=%d len=%zu digest=%llu",
                   (unsigned)err, (int)v.verdict, v.evidence.len,
                   (unsigned long long)v.evidence.digest);
    } else {
        wp05_block(&c, "diag.legal_evidence_digest_intact",
                   "D13-13:evidence-envelope-traceability", "lvmps_judge_bind",
                   "fixture_error", "judge create/bind failed");
    }

    /* --- diag helper clear and FNV contract --- */
    memset(&dg, 0x5a, sizeof(dg));
    lvmps_diag_clear(&dg);
    ok = dg.status == LV_OK && dg.reason == LV_REASON_NONE && dg.flags == 0u;
    wp05_check(&c, "diag.clear_helper_resets", ok, "D13-13:diag-envelope",
               "lvmps_diag_clear", "diag_not_cleared",
               "status=%u reason=%u flags=%u", (unsigned)dg.status,
               (unsigned)dg.reason, (unsigned)dg.flags);

    ok = lvmps_fnv1a64("abc", 3u) == UINT64_C(0xe71fa2190541574b) &&
         lvmps_fnv1a64("", 0u) == UINT64_C(0xcbf29ce484222325) &&
         lvmps_fnv1a64(NULL, 5u) == 0u;
    wp05_check(&c, "diag.fnv_contract", ok, "D13-13:evidence-digest",
               "lvmps_fnv1a64", "fnv_contract_mismatch", "fnv1a64 known vectors");

    free(mem);
    return wp05_finish(&c);
}

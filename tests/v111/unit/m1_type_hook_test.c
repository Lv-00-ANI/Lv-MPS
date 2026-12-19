/* lv-MPS v1.11 unit test (M1.B): type system fast CHECK hook through the
 * real gate. Verifies LEGAL/PROBLEM/UNDECIDABLE/error/invalid-verdict mapping,
 * query envelope (type version, registration content hash, declared budget,
 * view epoch, empty M1 facts), unknown type/version fail-closed and zero
 * callback on every rejection. */
#include "unit/m1_type_test_util.h"

static int fault_count(m1ty_env *e, uint32_t *out) {
    return lvmps_fault_count(e->faults, out) == LV_OK;
}

static lv_err invoke(m1ty_env *e, const m1ty_task *task, uint32_t tag,
                     m1ty_target_obs *tobs, int *out_faults_added,
                     lv_diag *diag) {
    lv_gate_request req;
    lv_finish_report rep;
    uint32_t before = 0u;
    uint32_t after = 0u;
    lv_err err;
    memset(&req, 0, sizeof(req));
    memset(&rep, 0, sizeof(rep));
    memset(tobs, 0, sizeof(*tobs));
    (void)fault_count(e, &before);
    err = m1ty_fill_request(e, task, tag, &req);
    if (err == LV_OK) {
        err = lvmps_gate_invoke(e->gate, &req, m1ty_target_count, tobs, &rep,
                                diag);
    }
    (void)fault_count(e, &after);
    if (out_faults_added != NULL) {
        *out_faults_added = (int)(after - before);
    }
    return err;
}

static void expect_reject(m1ty_result *tc, m1ty_env *e, const char *name,
                          const m1ty_task *task, uint32_t tag,
                          lv_err want_err, int want_reason, int want_fault) {
    m1ty_target_obs tobs;
    int faults = 0;
    lv_diag diag;
    lv_err err;
    lvmps_diag_clear(&diag);
    err = invoke(e, task, tag, &tobs, &faults, &diag);
    m1ty_check(tc, name,
               err == want_err &&
                   (want_reason < 0 || diag.reason == (lv_reason)want_reason) &&
                   tobs.calls == 0 && tobs.effects == 0 &&
                   (want_fault < 0 || faults == want_fault),
               "err=%s(want %s) reason=%s calls=%d faults=%d",
               lvmps_err_name(err), lvmps_err_name(want_err),
               lvmps_reason_name(diag.reason), tobs.calls, faults);
}

int main(void) {
    m1ty_result tc;
    m1ty_env e;
    lv_err err;
    m1ty_obs legal_obs;
    m1ty_pair legal;
    m1ty_task task;
    m1ty_target_obs tobs;
    int faults = 0;
    memset(&tc, 0, sizeof(tc));
    memset(&legal_obs, 0, sizeof(legal_obs));

    err = m1ty_env_start(&e, 1, 1);
    m1ty_check(&tc, "fixture_start", err == LV_OK && e.ts != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m1_type_hook_test");
    }

    err = m1ty_add_pair(&e, UINT64_C(0x3400), 0x3400u, "legal",
                        m1ty_check_legal, &legal_obs, &legal);
    if (err == LV_OK) {
        err = m1ty_make_task(&e, 8u, 4u, 1u, &task);
    }
    m1ty_check(&tc, "fixture_pair_and_task", err == LV_OK &&
                   legal.type.content_hash != 0u,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return m1ty_finish(&tc, "m1_type_hook_test");
    }

    /* --- LEGAL: exactly one callback; query carries the full envelope ----- */
    {
        lv_gate_request req;
        lv_finish_report rep;
        lv_err e1;
        memset(&req, 0, sizeof(req));
        memset(&rep, 0, sizeof(rep));
        memset(&tobs, 0, sizeof(tobs));
        {
            uint32_t fc = 0u;
            (void)fault_count(&e, &fc);
        }
        e1 = m1ty_fill_request(&e, &task, 0x3400u, &req);
        if (e1 == LV_OK) {
            e1 = lvmps_gate_invoke(e.gate, &req, m1ty_target_count, &tobs,
                                   &rep, &e.diag);
        }
        m1ty_check(&tc, "legal_invokes_target_once_and_checker_once",
                   e1 == LV_OK && tobs.calls == 1 && tobs.effects == 1 &&
                       rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
                       legal_obs.calls == 1 && legal_obs.type_id == 0x3400u &&
                       legal_obs.type_version == 1u &&
                       legal_obs.content_hash == legal.type.content_hash &&
                       legal_obs.budget_steps ==
                           legal.checker.budget.steps &&
                       legal_obs.budget_bytes ==
                           legal.checker.budget.bytes &&
                       legal_obs.budget_depth ==
                           legal.checker.budget.depth &&
                       legal_obs.mode == (uint32_t)LV_MODE_RESTRICTED,
                   "err=%s calls=%d checker_calls=%d type=0x%llx hash_ok=%d "
                   "budget=%llu/%llu/%u",
                   lvmps_err_name(e1), tobs.calls, legal_obs.calls,
                   (unsigned long long)legal_obs.type_id,
                   legal_obs.content_hash == legal.type.content_hash ? 1 : 0,
                   (unsigned long long)legal_obs.budget_steps,
                   (unsigned long long)legal_obs.budget_bytes,
                   legal_obs.budget_depth);
    }

    /* --- tri-state / error / invalid verdict mapping ---------------------- */
    {
        struct {
            const char *name;
            uint64_t id;
            uint32_t tag;
            lv_err (*check)(void *, const lv_checker_query *, lv_verdict *);
            lv_err want_err;
            int want_reason;
        } cases[6] = {
            {"problem", UINT64_C(0x3401), 0x3401u, m1ty_check_problem,
             LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE},
            {"undecidable", UINT64_C(0x3402), 0x3402u, m1ty_check_undecidable,
             LV_E_UNJUDGED, LV_REASON_UNDECIDABLE},
            {"budget", UINT64_C(0x3403), 0x3403u, m1ty_check_budget,
             LV_E_UNJUDGED, LV_REASON_BUDGET_EXHAUSTED},
            {"error", UINT64_C(0x3404), 0x3404u, m1ty_check_error,
             LV_E_INTERNAL, LV_REASON_CHECKER_FAILED},
            {"invalid", UINT64_C(0x3405), 0x3405u, m1ty_check_invalid,
             LV_E_UNJUDGED, -1},
            {"legal-control", UINT64_C(0x3406), 0x3406u, m1ty_check_legal,
             LV_OK, -1}
        };
        uint32_t i;
        for (i = 0u; i < 6u; ++i) {
            m1ty_obs obs;
            m1ty_pair pair;
            m1ty_task ct;
            m1ty_target_obs o;
            lv_err se;
            memset(&obs, 0, sizeof(obs));
            memset(&o, 0, sizeof(o));
            se = m1ty_add_pair(&e, cases[i].id, cases[i].tag, cases[i].name,
                               cases[i].check, &obs, &pair);
            if (se == LV_OK) {
                se = m1ty_make_task(&e, 4u, 4u, 1u, &ct);
            }
            if (se != LV_OK) {
                m1ty_check(&tc, cases[i].name, 0, "setup err=%s",
                           lvmps_err_name(se));
                continue;
            }
            if (cases[i].want_err == LV_OK) {
                lv_err e1 = invoke(&e, &ct, cases[i].tag, &o, &faults,
                                   &e.diag);
                m1ty_check(&tc, "legal_control_after_rejections",
                           e1 == LV_OK && o.calls == 1 && obs.calls == 1,
                           "err=%s calls=%d checker_calls=%d",
                           lvmps_err_name(e1), o.calls, obs.calls);
            } else {
                expect_reject(&tc, &e, cases[i].name, &ct, cases[i].tag,
                              cases[i].want_err, cases[i].want_reason, 1);
                m1ty_check(&tc, "checker_invoked_once_for_mapped_verdict",
                           obs.calls == 1, "checker_calls=%d", obs.calls);
            }
        }
    }

    /* --- unknown type version / unknown tag fail closed -------------------- */
    {
        m1ty_task t99;
        lv_err se = m1ty_make_task(&e, 4u, 4u, 99u, &t99);
        if (se != LV_OK) {
            m1ty_check(&tc, "unknown_type_version_fails_closed", 0,
                       "task err=%s", lvmps_err_name(se));
        } else {
            expect_reject(&tc, &e, "unknown_type_version_fails_closed", &t99,
                          0x3400u, LV_E_UNJUDGED, LV_REASON_MISSING_COVERAGE,
                          1);
        }
        {
            m1ty_task tknown;
            lv_err se2 = m1ty_make_task(&e, 4u, 4u, 1u, &tknown);
            if (se2 != LV_OK) {
                m1ty_check(&tc, "unknown_target_type_fails_closed", 0,
                           "task err=%s", lvmps_err_name(se2));
            } else {
                expect_reject(&tc, &e, "unknown_target_type_fails_closed",
                              &tknown, 0x3FFFu, LV_E_UNJUDGED,
                              LV_REASON_MISSING_COVERAGE, 1);
            }
        }
    }

    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "m1_type_hook_test");
}

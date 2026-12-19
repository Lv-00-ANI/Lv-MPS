/* lv-MPS v1.11 adversarial test (M1.B): forged/buggy checker verdicts and
 * forged request type tags cannot pass the fast CHECK hook. Error status with
 * a LEGAL-looking verdict, invalid verdict enumerators and non-OK status all
 * fail closed with zero target callback; handle type-tag forgery is rejected
 * by the gate before the hook. */
#include "unit/m1_type_test_util.h"

static lv_err forged_legal_with_error_status(void *ctx,
                                             const lv_checker_query *q,
                                             lv_verdict *out) {
    if (ctx != NULL) {
        ((m1ty_obs *)ctx)->calls++;
    }
    (void)q;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_E_OUT_OF_SCOPE;
    out->reason = LV_REASON_AUTH_DENIED;
    return LV_OK;
}

static void expect_zero_callback(m1ty_result *tc, m1ty_env *e,
                                 const char *name, const m1ty_task *task,
                                 uint32_t tag, lv_err want_err) {
    m1ty_target_obs tobs;
    lv_gate_request req;
    lv_finish_report rep;
    lv_diag diag;
    lv_err err;
    memset(&tobs, 0, sizeof(tobs));
    memset(&rep, 0, sizeof(rep));
    lvmps_diag_clear(&diag);
    err = m1ty_fill_request(e, task, tag, &req);
    if (err == LV_OK) {
        err = lvmps_gate_invoke(e->gate, &req, m1ty_target_count, &tobs, &rep,
                                &diag);
    }
    m1ty_check(tc, name,
               err == want_err && tobs.calls == 0 && tobs.effects == 0 &&
                   rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED,
               "err=%s(want %s) reason=%s calls=%d", lvmps_err_name(err),
               lvmps_err_name(want_err), lvmps_reason_name(diag.reason),
               tobs.calls);
}

int main(void) {
    m1ty_result tc;
    m1ty_env e;
    m1ty_obs obs;
    m1ty_pair pair;
    m1ty_task task;
    lv_err err;
    memset(&tc, 0, sizeof(tc));
    memset(&obs, 0, sizeof(obs));

    err = m1ty_env_start(&e, 1, 1);
    m1ty_check(&tc, "fixture_start", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "adv_m1_type_verdict_forgery");
    }

    /* LEGAL-looking verdict with error status: never a pass. */
    err = m1ty_add_pair(&e, UINT64_C(0x3A00), 0x3A00u, "errlegal",
                        m1ty_check_error, &obs, &pair);
    if (err == LV_OK) {
        err = m1ty_make_task(&e, 4u, 4u, 1u, &task);
    }
    m1ty_check(&tc, "error_verdict_fixture", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        expect_zero_callback(&tc, &e, "legal_verdict_with_error_status_fails",
                             &task, 0x3A00u, LV_E_INTERNAL);
        m1ty_check(&tc, "error_checker_invoked_zero_target",
                   obs.calls == 1 && pair.type.content_hash != 0u,
                   "checker_calls=%d", obs.calls);
    }

    /* Invalid verdict enumerator: fail closed as unjudged. */
    memset(&obs, 0, sizeof(obs));
    err = m1ty_add_pair(&e, UINT64_C(0x3A01), 0x3A01u, "invalid",
                        m1ty_check_invalid, &obs, &pair);
    if (err == LV_OK) {
        err = m1ty_make_task(&e, 4u, 4u, 1u, &task);
    }
    m1ty_check(&tc, "invalid_verdict_fixture", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        expect_zero_callback(&tc, &e, "invalid_verdict_enumerator_fails",
                             &task, 0x3A01u, LV_E_UNJUDGED);
        m1ty_check(&tc, "invalid_checker_invoked_zero_target", obs.calls == 1,
                   "checker_calls=%d", obs.calls);
    }

    /* LEGAL verdict with non-OK status and a denial reason: rejected. */
    memset(&obs, 0, sizeof(obs));
    err = m1ty_add_pair(&e, UINT64_C(0x3A02), 0x3A02u, "forgedstatus",
                        forged_legal_with_error_status, &obs, &pair);
    if (err == LV_OK) {
        err = m1ty_make_task(&e, 4u, 4u, 1u, &task);
    }
    m1ty_check(&tc, "forged_status_fixture", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        expect_zero_callback(&tc, &e, "legal_verdict_nonok_status_fails",
                             &task, 0x3A02u, LV_E_OUT_OF_SCOPE);
        m1ty_check(&tc, "forged_status_checker_invoked_zero_target",
                   obs.calls == 1, "checker_calls=%d", obs.calls);
    }

    /* Control: LEGAL + LV_OK executes exactly once. */
    memset(&obs, 0, sizeof(obs));
    err = m1ty_add_pair(&e, UINT64_C(0x3A03), 0x3A03u, "legalctl",
                        m1ty_check_legal, &obs, &pair);
    if (err == LV_OK) {
        err = m1ty_make_task(&e, 4u, 4u, 1u, &task);
    }
    m1ty_check(&tc, "legal_control_fixture", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        m1ty_target_obs tobs;
        lv_gate_request req;
        lv_finish_report rep;
        memset(&tobs, 0, sizeof(tobs));
        memset(&rep, 0, sizeof(rep));
        err = m1ty_fill_request(&e, &task, 0x3A03u, &req);
        if (err == LV_OK) {
            err = lvmps_gate_invoke(e.gate, &req, m1ty_target_count, &tobs,
                                    &rep, &e.diag);
        }
        m1ty_check(&tc, "legal_control_executes_once_after_forgeries",
                   err == LV_OK && tobs.calls == 1 && obs.calls == 1 &&
                       rep.outcome == (uint32_t)LV_FINISH_PERFORMED,
                   "err=%s calls=%d checker_calls=%d", lvmps_err_name(err),
                   tobs.calls, obs.calls);

        /* Request target_type=0: the hook must resolve the target handle's
         * real type tag and still check it. */
        memset(&tobs, 0, sizeof(tobs));
        memset(&rep, 0, sizeof(rep));
        err = m1ty_fill_request(&e, &task, 0x3A03u, &req);
        if (err == LV_OK) {
            req.target_type = 0u;
            err = lvmps_gate_invoke(e.gate, &req, m1ty_target_count, &tobs,
                                    &rep, &e.diag);
        }
        m1ty_check(&tc, "target_type_zero_still_type_checked",
                   err == LV_OK && tobs.calls == 1 && obs.calls == 2,
                   "err=%s calls=%d checker_calls=%d", lvmps_err_name(err),
                   tobs.calls, obs.calls);

        /* Forged target_type (base tag) on a user-type handle is rejected by
         * the gate before the hook; zero callback. */
        {
            m1ty_target_obs ft;
            lv_finish_report frep;
            lv_gate_request freq;
            memset(&ft, 0, sizeof(ft));
            memset(&frep, 0, sizeof(frep));
            err = m1ty_fill_request(&e, &task, 0x3A03u, &freq);
            if (err == LV_OK) {
                freq.target_type = (uint32_t)LV_BASE_TYPE_MEMORY;
                err = lvmps_gate_invoke(e.gate, &freq, m1ty_target_count, &ft,
                                        &frep, &e.diag);
            }
            m1ty_check(&tc, "forged_target_type_tag_rejected_zero_callback",
                       err == LV_E_TYPE_MISMATCH && ft.calls == 0 &&
                           frep.outcome ==
                               (uint32_t)LV_FINISH_NOT_PERFORMED,
                       "err=%s calls=%d", lvmps_err_name(err), ft.calls);
        }
    }

    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "adv_m1_type_verdict_forgery");
}

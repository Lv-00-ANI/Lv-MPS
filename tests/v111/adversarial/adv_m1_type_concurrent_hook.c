/* lv-MPS v1.11 adversarial test (M1.B): concurrent type registration while
 * the fast CHECK hook is serving gate admissions. The hook reads immutable
 * published slots lock-free; registrations (including CIC validation) must not
 * corrupt or block admissions of already-registered types. */
#include "unit/m1_type_test_util.h"

#define ADV_N 24u
#define ADV_INVOKES 40u

typedef struct adv_worker {
    m1ty_env env;
    uint64_t ids[ADV_N];
    lv_err errs[ADV_N];
    int done;
} adv_worker;

static void *adv_worker_main(void *p) {
    adv_worker *w = (adv_worker *)p;
    uint32_t i;
    for (i = 0u; i < ADV_N; ++i) {
        m1ty_pair pair;
        char tag_name[16];
        (void)snprintf(tag_name, sizeof(tag_name), "c%u", i);
        w->errs[i] = m1ty_add_pair(&w->env, w->ids[i], (uint32_t)w->ids[i],
                                   tag_name, m1ty_check_legal, NULL, &pair);
    }
    w->done = 1;
    return NULL;
}

int main(void) {
    m1ty_result tc;
    m1ty_env e;
    m1ty_obs legal_obs;
    m1ty_pair legal;
    m1ty_task task;
    adv_worker w;
    pthread_t th;
    lv_err err;
    uint32_t i;
    memset(&tc, 0, sizeof(tc));
    memset(&legal_obs, 0, sizeof(legal_obs));
    memset(&w, 0, sizeof(w));

    err = m1ty_env_start(&e, 1, 1);
    m1ty_check(&tc, "fixture_start", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "adv_m1_type_concurrent_hook");
    }
    err = m1ty_add_pair(&e, UINT64_C(0x3900), 0x3900u, "concbase",
                        m1ty_check_legal, &legal_obs, &legal);
    if (err == LV_OK) {
        err = m1ty_make_task(&e, 64u, 8u, 1u, &task);
    }
    m1ty_check(&tc, "fixture_pair_and_task", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return m1ty_finish(&tc, "adv_m1_type_concurrent_hook");
    }

    w.env = e;
    lvmps_diag_clear(&w.env.diag);
    for (i = 0u; i < ADV_N; ++i) {
        w.ids[i] = UINT64_C(0x3910) + (uint64_t)i;
    }
    if (pthread_create(&th, NULL, adv_worker_main, &w) != 0) {
        m1ty_check(&tc, "worker_started", 0, "pthread_create failed");
        m1ty_env_stop(&e);
        return m1ty_finish(&tc, "adv_m1_type_concurrent_hook");
    }

    {
        m1ty_target_obs tobs;
        int ok = 1;
        uint32_t n;
        memset(&tobs, 0, sizeof(tobs));
        for (n = 0u; n < ADV_INVOKES; ++n) {
            lv_gate_request req;
            lv_finish_report rep;
            lv_err ie;
            memset(&req, 0, sizeof(req));
            memset(&rep, 0, sizeof(rep));
            ie = m1ty_fill_request(&e, &task, 0x3900u, &req);
            if (ie == LV_OK) {
                ie = lvmps_gate_invoke(e.gate, &req, m1ty_target_count, &tobs,
                                       &rep, &e.diag);
            }
            if (ie != LV_OK || rep.outcome != (uint32_t)LV_FINISH_PERFORMED) {
                ok = 0;
                printf("FAIL invoke_%u: err=%s outcome=%u\n", n,
                       lvmps_err_name(ie), rep.outcome);
                break;
            }
        }
        (void)pthread_join(th, NULL);
        m1ty_check(&tc, "admissions_during_registration_all_succeed",
                   ok && w.done == 1 && tobs.calls == (int)ADV_INVOKES &&
                       tobs.effects == (int)ADV_INVOKES &&
                       legal_obs.calls == (int)ADV_INVOKES,
                   "ok=%d calls=%d checker_calls=%d", ok, tobs.calls,
                   legal_obs.calls);
    }

    {
        int all_ok = 1;
        lv_type_system_stats st;
        for (i = 0u; i < ADV_N; ++i) {
            if (w.errs[i] != LV_OK) {
                all_ok = 0;
            }
        }
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        (void)e.ts->stats(e.ts->ctx, &st, &e.diag);
        m1ty_check(&tc, "all_concurrent_registrations_visible",
                   all_ok && st.type_count == 11u + 1u + ADV_N &&
                       st.sealed == 1u,
                   "all_ok=%d type_count=%u (want %u)", all_ok,
                   st.type_count, 11u + 1u + ADV_N);
        {
            lv_type_record rec;
            lv_err g;
            memset(&rec, 0, sizeof(rec));
            rec.struct_size = (uint32_t)sizeof(rec);
            g = e.ts->get_type(e.ts->ctx, w.ids[ADV_N - 1u], 1u, &rec, &e.diag);
            m1ty_check(&tc, "last_concurrent_type_retrievable",
                       g == LV_OK && rec.type_id == w.ids[ADV_N - 1u] &&
                           rec.checker.checker_id != NULL,
                       "err=%s", lvmps_err_name(g));
        }
    }

    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "adv_m1_type_concurrent_hook");
}

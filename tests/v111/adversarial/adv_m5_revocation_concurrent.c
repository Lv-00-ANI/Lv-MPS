/* M5.B adversarial: concurrent begin with the same governed op/content
 * yields one unique revocation and one id; concurrent run() on that id executes
 * the inverse exactly once (single-flight) and converges to COMPLETED. */
#include "unit/m5_revocation_test_util.h"

#include <pthread.h>

typedef struct worker {
    m5r_env *e;
    lv_revocation_request *q;
    uint64_t id;
    lv_err err;
    lv_revocation_report rep;
    lv_diag d;
} worker;

static void *begin_worker(void *arg)
{
    worker *w = (worker *)arg;
    memset(&w->d, 0, sizeof(w->d));
    memset(&w->rep, 0, sizeof(w->rep));
    w->err = lvmps_revocation_ops_v1()->begin(lvmps_revocation_ops_v1()->ctx,
                                              w->q, &w->rep, &w->d);
    w->id = w->rep.revocation_id;
    return NULL;
}

static void *run_worker(void *arg)
{
    worker *w = (worker *)arg;
    memset(&w->d, 0, sizeof(w->d));
    memset(&w->rep, 0, sizeof(w->rep));
    w->err = lvmps_revocation_ops_v1()->run(lvmps_revocation_ops_v1()->ctx, w->id,
                                            m5r_now(), &w->rep, &w->d);
    return NULL;
}

int main(void)
{
    enum { NTHREADS = 4 };
    m5r_env e;
    m5r_result r;
    lv_revocation_config cfg;
    lv_revocation_request q;
    lv_revocation_request q2;
    lv_revocation_report final;
    lv_revocation_stats st;
    lv_diag d;
    worker w[NTHREADS];
    pthread_t th[NTHREADS];
    lv_effect_begin_result ba;
    uint64_t ids[1];
    uint64_t id0 = 0u;
    int i;

    memset(&r, 0, sizeof(r));
    memset(&d, 0, sizeof(d));
    if (m5r_env_open(&e) != LV_OK || m5r_configure(&e, &cfg, &d) != LV_OK) {
        printf("env/config failed\n");
        return 1;
    }
    if (m5r_contribute(&e, &e.t_in, &ba, NULL) == 0) {
        printf("contribution failed\n");
        return 1;
    }
    ids[0] = ba.contribution_id;
    m5r_make_request(&e, &q, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS,
                     (lv_cell_id){0, 0, 0}, ids, 1u, NULL, m5r_op(e.seq++));
    memset(w, 0, sizeof(w));
    for (i = 0; i < NTHREADS; ++i) {
        w[i].e = &e;
        w[i].q = &q;
        (void)pthread_create(&th[i], NULL, begin_worker, &w[i]);
    }
    for (i = 0; i < NTHREADS; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    for (i = 0; i < NTHREADS; ++i) {
        if (w[i].err != LV_OK) {
            m5r_check(&r, "adv.begin_ok", 0, "thread %d err=%u %s", i,
                      (unsigned)w[i].err, m5r_detail(&w[i].d));
        } else if (id0 == 0u) {
            id0 = w[i].id;
        }
    }
    for (i = 0; i < NTHREADS; ++i) {
        m5r_check(&r, "adv.begin_same_id", w[i].err == LV_OK && w[i].id != 0u &&
                                               w[i].id == id0,
                  "thread %d err=%u id=%llu expected=%llu", i, (unsigned)w[i].err,
                  (unsigned long long)w[i].id, (unsigned long long)id0);
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    (void)lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx, &st, &d);
    m5r_check(&r, "adv.one_record", st.revocations == 1u && st.items == 0u &&
                                       st.dispose_calls == 0u,
              "revocations=%u items=%llu dispose=%llu", st.revocations,
              (unsigned long long)st.items, (unsigned long long)st.dispose_calls);
    /* Concurrent run on the same id. */
    for (i = 0; i < NTHREADS; ++i) {
        w[i].id = id0;
        (void)pthread_create(&th[i], NULL, run_worker, &w[i]);
    }
    for (i = 0; i < NTHREADS; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    for (i = 0; i < NTHREADS; ++i) {
        m5r_check(&r, "adv.run_ok", w[i].err == LV_OK,
                  "thread %d err=%u %s", i, (unsigned)w[i].err, m5r_detail(&w[i].d));
    }
    memset(&final, 0, sizeof(final));
    memset(&d, 0, sizeof(d));
    m5r_check(&r, "adv.get_complete", lvmps_revocation_ops_v1()->get(
                                          lvmps_revocation_ops_v1()->ctx, id0,
                                          &final, &d) == LV_OK &&
                                          final.phase == LV_REVOCATION_PHASE_COMPLETED &&
                                          final.complete == 1u && final.undone == 1u &&
                                          final.refused == 0u && final.pending == 0u &&
                                          final.residual == 0u,
              "phase=%u complete=%u undone=%u", final.phase, final.complete,
              final.undone);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    (void)lvmps_revocation_ops_v1()->stats(lvmps_revocation_ops_v1()->ctx, &st, &d);
    m5r_check(&r, "adv.inverse_once", e.pc.real_inverse_calls == 1 &&
                                        st.dispose_calls == 1u,
              "inverse=%d dispose_calls=%llu", e.pc.real_inverse_calls,
              (unsigned long long)st.dispose_calls);
    /* Same op with different content after completion -> duplicate conflict. */
    q2 = q;
    q2.actor = e.c_foreign;
    memset(&final, 0, sizeof(final));
    m5r_check(&r, "adv.duplicate_conflict", lvmps_revocation_ops_v1()->begin(
                                                lvmps_revocation_ops_v1()->ctx,
                                                &q2, &final, &d) == LV_E_TYPE_MISMATCH &&
                                                d.detail != NULL &&
                                                strcmp(d.detail, LVMPS_REVOCATION_DETAIL_DUPLICATE) == 0,
              "detail=%s", m5r_detail(&d));
    m5r_env_close(&e);
    return m5r_finish(&r, "adv_m5_revocation_concurrent");
}

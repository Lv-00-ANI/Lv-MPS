/* lv-MPS v1.11 adversarial test: concurrent decisions through one judge and
 * one CIC decider (single serialized workspace).
 *
 * 4 threads x 100 decisions, mixing LEGAL and PROBLEM models. Every verdict
 * must be deterministic and correct, statistics must equal the exact totals,
 * and there must be no crash or lost/duplicated decision.
 *
 * Exit 0 = no counterexample. */
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "cic/cic.h"
#include "unit/cic_test_util.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CIC_THREADS 4
#define CIC_ITERS 100

static cic_test_env g_env;
static uint8_t g_legal_a[LVCIC_MODEL_MAX_BYTES];
static uint8_t g_legal_b[LVCIC_MODEL_MAX_BYTES];
static uint8_t g_problem[LVCIC_MODEL_MAX_BYTES];
static size_t g_legal_a_len, g_legal_b_len, g_problem_len;
static atomic_int g_failures;

typedef struct worker_arg {
    uint32_t id;
} worker_arg;

static void *worker(void *argp)
{
    const worker_arg *wa = (const worker_arg *)argp;
    int legal = (wa->id % 2u) == 0u;
    const uint8_t *bytes = legal
                               ? ((wa->id == 0u) ? g_legal_a : g_legal_b)
                               : g_problem;
    size_t len = legal ? ((wa->id == 0u) ? g_legal_a_len : g_legal_b_len)
                       : g_problem_len;
    lv_tri want = legal ? LV_TRI_LEGAL : LV_TRI_PROBLEM;
    int i;

    for (i = 0; i < CIC_ITERS; i++) {
        lv_verdict v;
        lv_diag diag;
        lv_err rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE,
                                          bytes, len, NULL, &v, &diag);
        if (rc != LV_OK || v.status != LV_OK || v.verdict != want ||
            v.evidence.digest != lvmps_fnv1a64(bytes, len)) {
            atomic_fetch_add(&g_failures, 1);
            return NULL;
        }
        if (legal) {
            if (v.reason != LV_REASON_NONE) {
                atomic_fetch_add(&g_failures, 1);
                return NULL;
            }
        } else if (v.reason != LV_REASON_TYPE_MISMATCH) {
            atomic_fetch_add(&g_failures, 1);
            return NULL;
        }
    }
    return NULL;
}

int main(void)
{
    static lv_cic_model m;
    pthread_t th[CIC_THREADS];
    worker_arg args[CIC_THREADS];
    lv_cic_stats st;
    uint32_t i;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);

    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, g_legal_a, sizeof(g_legal_a),
                                 &g_legal_a_len) == LV_OK);
    CIC_CHECK(cic_test_model_letin(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, g_legal_b, sizeof(g_legal_b),
                                 &g_legal_b_len) == LV_OK);
    CIC_CHECK(cic_test_model_problem(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, g_problem, sizeof(g_problem),
                                 &g_problem_len) == LV_OK);
    CIC_CHECK(g_legal_a_len > 0u && g_legal_b_len > 0u && g_problem_len > 0u);

    atomic_init(&g_failures, 0);
    for (i = 0u; i < CIC_THREADS; i++) {
        args[i].id = i;
        CIC_CHECK(pthread_create(&th[i], NULL, worker, &args[i]) == 0);
    }
    for (i = 0u; i < CIC_THREADS; i++) {
        CIC_CHECK(pthread_join(th[i], NULL) == 0);
    }
    CIC_CHECK(atomic_load(&g_failures) == 0);

    CIC_CHECK(lvmps_cic_decider_stats_get(&g_env.dec_type, &st) == LV_OK);
    CIC_CHECK(st.decisions == (uint64_t)(CIC_THREADS * CIC_ITERS));
    CIC_CHECK(st.legal == (uint64_t)(CIC_THREADS / 2 * CIC_ITERS));
    CIC_CHECK(st.problem == (uint64_t)(CIC_THREADS / 2 * CIC_ITERS));
    CIC_CHECK(st.undecidable == 0u);
    CIC_CHECK(st.errors == 0u);
    CIC_CHECK(st.steps_used > 0u);
    /* one initial workspace reset at decider init + one per decision */
    CIC_CHECK(st.workspace_resets == st.decisions + 1u);
    CIC_CHECK(st.obligations_checked == st.decisions);
    /* per decision: id=1 decl, letin=2 decls, problem=1 decl; 100 each of
     * (id, problem, letin, problem) => 500 declaration checks. */
    CIC_CHECK(st.declarations_checked == 500u);

    cic_test_env_fini(&g_env);
    printf("PASS adv_cic_concurrency\n");
    return 0;
}

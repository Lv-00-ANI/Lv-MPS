/* lv-MPS v1.11 (M2.2) adversarial: verdict-cache isolation and concurrency.
 *
 * Determinism:
 *   - key isolation (budget / model identity) and the warm-up of all four
 *     models are single-threaded, so all cache counters for that phase are
 *     exact;
 *   - the concurrent cached phase is barrier-synchronised and all four models
 *     are already cached, so every concurrent decision is a hit and the hit /
 *     miss / store / entry counters are exact and scheduling-independent;
 *   - the concurrent first-miss phase uses one fresh uncached model from four
 *     threads; how many threads miss before the first store is scheduling
 *     dependent (1..4), so that phase asserts only stable relations
 *     (entries/evictions/errors/verdicts and hits+misses == decisions,
 *     stores == misses) and never a fixed miss count;
 *   - invalidation then forces exactly one recomputation of a known key.
 * No assertion is relaxed to hide a cache defect: every cached verdict is
 * checked for exact tri-state/reason/token/evidence, and the keyed returns
 * prove a LEGAL under one budget is never served for another budget.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "cic/cic.h"
#include "unit/cic_m2_test_util.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ADV_THREADS 4
#define ADV_ITERS 40
#define ADV_MODELS 4

typedef struct adv_shared {
    const uint8_t *bytes[ADV_MODELS];
    size_t len[ADV_MODELS];
    uint64_t hash[ADV_MODELS];
    lv_tri tri[ADV_MODELS];
    lv_reason reason[ADV_MODELS];
    const char *detail[ADV_MODELS];
    lv_cic_runtime *rt;
    pthread_barrier_t barrier;
} adv_shared;

typedef struct adv_arg {
    adv_shared *sh;
    int tid;
    int iters;
    int failed;
} adv_arg;

static void *adv_worker(void *p)
{
    adv_arg *a = (adv_arg *)p;
    const lv_decider *view = lvmps_cic_runtime_decider(a->sh->rt);
    int i;

    if (view == NULL) {
        a->failed = 1;
        return NULL;
    }
    (void)pthread_barrier_wait(&a->sh->barrier);
    for (i = 0; i < a->iters; i++) {
        int k = (a->tid + i) % ADV_MODELS;
        lv_judge_request req;
        lv_verdict v;
        lv_err rc;

        memset(&req, 0, sizeof(req));
        req.judge_kind = (uint32_t)LV_JUDGE_TYPE;
        req.view_codec = LVMPS_CIC_MODEL_CODEC_VERSION;
        req.view.ptr = a->sh->bytes[k];
        req.view.len = a->sh->len[k];
        req.facts_codec = LVCIC_FACTS_CODEC_VERSION;
        req.mode = (uint32_t)LV_MODE_RESTRICTED;
        req.budget.steps = 200000u;
        req.budget.bytes = 65536u;
        req.budget.depth = 128u;
        rc = view->decide(view->ctx, &req, &v);
        if (rc != LV_OK || v.status != LV_OK || v.verdict != a->sh->tri[k] ||
            v.reason != a->sh->reason[k]) {
            a->failed = 1;
            break;
        }
        if (a->sh->detail[k] != NULL &&
            (v.diag.detail == NULL ||
             strcmp(v.diag.detail, a->sh->detail[k]) != 0)) {
            a->failed = 1;
            break;
        }
        if (v.evidence.kind != LV_EVIDENCE_CIC || v.evidence.version != 2u ||
            v.evidence.data != a->sh->bytes[k] ||
            v.evidence.len != a->sh->len[k] ||
            v.evidence.digest != a->sh->hash[k]) {
            a->failed = 1;
            break;
        }
    }
    return NULL;
}

static lv_err decide_once(lv_cic_runtime *rt, const uint8_t *bytes, size_t len,
                          uint64_t steps, lv_verdict *v)
{
    const lv_decider *view = lvmps_cic_runtime_decider(rt);
    lv_judge_request req;

    memset(&req, 0, sizeof(req));
    req.judge_kind = (uint32_t)LV_JUDGE_TYPE;
    req.view_codec = LVMPS_CIC_MODEL_CODEC_VERSION;
    req.view.ptr = bytes;
    req.view.len = len;
    req.facts_codec = LVCIC_FACTS_CODEC_VERSION;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    req.budget.steps = steps;
    req.budget.bytes = 65536u;
    req.budget.depth = 128u;
    return view->decide(view->ctx, &req, v);
}

static lv_err load_model(adv_shared *sh, int k, const lv_cic_model *m,
                         uint8_t *store, size_t cap)
{
    size_t len = 0u;
    lv_err rc;

    rc = lvcic_model_encode(m, store, cap, &len);
    if (rc != LV_OK) {
        return rc;
    }
    sh->bytes[k] = store;
    sh->len[k] = len;
    sh->hash[k] = lvmps_fnv1a64(store, len);
    return LV_OK;
}

static int run_threads(adv_shared *sh, int iters, const char *what)
{
    adv_arg args[ADV_THREADS];
    pthread_t threads[ADV_THREADS];
    int i;

    for (i = 0; i < ADV_THREADS; i++) {
        args[i].sh = sh;
        args[i].tid = i;
        args[i].iters = iters;
        args[i].failed = 0;
        if (pthread_create(&threads[i], NULL, adv_worker, &args[i]) != 0) {
            fprintf(stderr, "FAIL %s: pthread_create %d\n", what, i);
            return 1;
        }
    }
    for (i = 0; i < ADV_THREADS; i++) {
        if (pthread_join(threads[i], NULL) != 0 || args[i].failed != 0) {
            fprintf(stderr, "FAIL %s: worker %d failed\n", what, i);
            return 1;
        }
    }
    return 0;
}

int main(void)
{
    static lv_cic_model models[ADV_MODELS];
    static lv_cic_model id2;
    static lv_cic_model q_model;
    static uint8_t store[ADV_MODELS][LVCIC_MODEL_MAX_BYTES];
    static uint8_t id_bytes[LVCIC_MODEL_MAX_BYTES];
    static uint8_t id2_bytes[LVCIC_MODEL_MAX_BYTES];
    static uint8_t q_bytes[LVCIC_MODEL_MAX_BYTES];
    adv_shared sh;
    adv_shared miss_sh;
    lv_cic_runtime *rt = NULL;
    lv_cic_runtime_config cfg;
    const lv_cic_decider_ops *ops;
    lv_cic_stats st;
    lv_cic_pool_stats ps;
    lv_cic_cache_stats cs;
    lv_cic_cache_filter flt;
    lv_cic_invalidate_result inv;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;
    size_t id_len = 0u, id2_len = 0u, q_len = 0u;
    uint64_t misses_before;
    int i;

    memset(&cfg, 0, sizeof(cfg));
    cfg.api_version = LVMPS_CIC_API_VERSION;
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.pool.instances = 4u;
    cfg.pool.queue_max = 2u;
    cfg.cache.enabled = 1u;
    cfg.cache.capacity = 8u;
    CIC_CHECK(lvmps_cic_runtime_create(&rt, (uint32_t)LV_JUDGE_TYPE, &cfg,
                                       &diag) == LV_OK);
    ops = lvmps_cic_runtime_ops(rt);
    CIC_CHECK(ops != NULL);

    /* Build the model set. */
    CIC_CHECK(cic_test_model_id(&models[0]) == LV_OK);
    CIC_CHECK(cic_test_model_problem(&models[1]) == LV_OK);
    CIC_CHECK(cic_test_model_fix(&models[2]) == LV_OK);
    CIC_CHECK(cic_m2_model_indexed(&models[3]) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&models[0], id_bytes, sizeof(id_bytes),
                                 &id_len) == LV_OK);
    id2 = models[0];
    CIC_CHECK(lvcic_model_set_meta(&id2, "test.id2", "none", "none") == LV_OK);
    CIC_CHECK(lvcic_model_encode(&id2, id2_bytes, sizeof(id2_bytes),
                                 &id2_len) == LV_OK);
    CIC_CHECK(cic_test_model_q_to_p(&q_model, 1) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&q_model, q_bytes, sizeof(q_bytes),
                                 &q_len) == LV_OK);

    memset(&sh, 0, sizeof(sh));
    sh.rt = rt;
    sh.tri[0] = LV_TRI_LEGAL;
    sh.reason[0] = LV_REASON_NONE;
    sh.detail[0] = NULL;
    sh.tri[1] = LV_TRI_PROBLEM;
    sh.reason[1] = LV_REASON_TYPE_MISMATCH;
    sh.detail[1] = NULL;
    sh.tri[2] = LV_TRI_UNDECIDABLE;
    sh.reason[2] = LV_REASON_MISSING_COVERAGE;
    sh.detail[2] = LVMPS_CIC_DETAIL_FIX_WELLFOUNDED;
    sh.tri[3] = LV_TRI_UNDECIDABLE;
    sh.reason[3] = LV_REASON_MISSING_COVERAGE;
    sh.detail[3] = LVMPS_CIC_DETAIL_INDEXED_POSITIVITY;
    for (i = 0; i < ADV_MODELS; i++) {
        CIC_CHECK(load_model(&sh, i, &models[i], store[i],
                             sizeof(store[i])) == LV_OK);
    }
    memset(&miss_sh, 0, sizeof(miss_sh));
    miss_sh.rt = rt;
    for (i = 0; i < ADV_MODELS; i++) {
        miss_sh.bytes[i] = q_bytes;
        miss_sh.len[i] = q_len;
        miss_sh.hash[i] = lvmps_fnv1a64(q_bytes, q_len);
        miss_sh.tri[i] = LV_TRI_LEGAL;
        miss_sh.reason[i] = LV_REASON_NONE;
        miss_sh.detail[i] = NULL;
    }
    CIC_CHECK(pthread_barrier_init(&sh.barrier, NULL, ADV_THREADS) == 0);
    CIC_CHECK(pthread_barrier_init(&miss_sh.barrier, NULL, ADV_THREADS) == 0);

    /* 1. Single-threaded key isolation (exact counters).
     * Budget: a cached LEGAL must not answer a tighter budget. */
    rc = decide_once(rt, id_bytes, id_len, 200000u, &v);
    CIC_CHECK(rc == LV_OK && v.verdict == LV_TRI_LEGAL);
    rc = decide_once(rt, id_bytes, id_len, 1u, &v);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK &&
              v.verdict == LV_TRI_UNDECIDABLE &&
              v.reason == LV_REASON_BUDGET_EXHAUSTED);
    rc = decide_once(rt, id_bytes, id_len, 200000u, &v);
    CIC_CHECK(rc == LV_OK && v.verdict == LV_TRI_LEGAL);
    /* Model identity: a different canonical model (scope change) is its own
     * key. */
    rc = decide_once(rt, id2_bytes, id2_len, 200000u, &v);
    CIC_CHECK(rc == LV_OK && v.verdict == LV_TRI_LEGAL);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.entries == 3u && cs.hits == 1u && cs.misses == 3u &&
              cs.stores == 3u && cs.evictions == 0u && cs.inc_entries == 1u);

    /* 2. Deterministic warm-up of the remaining models (PROBLEM, Fix and
     * indexed boundaries): each misses exactly once and is cached. */
    rc = decide_once(rt, sh.bytes[1], sh.len[1], 200000u, &v);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK &&
              v.verdict == LV_TRI_PROBLEM &&
              v.reason == LV_REASON_TYPE_MISMATCH);
    rc = decide_once(rt, sh.bytes[2], sh.len[2], 200000u, &v);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK &&
              v.verdict == LV_TRI_UNDECIDABLE &&
              v.reason == LV_REASON_MISSING_COVERAGE &&
              v.diag.detail != NULL &&
              strcmp(v.diag.detail, LVMPS_CIC_DETAIL_FIX_WELLFOUNDED) == 0);
    rc = decide_once(rt, sh.bytes[3], sh.len[3], 200000u, &v);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK &&
              v.verdict == LV_TRI_UNDECIDABLE &&
              v.reason == LV_REASON_MISSING_COVERAGE &&
              v.diag.detail != NULL &&
              strcmp(v.diag.detail, LVMPS_CIC_DETAIL_INDEXED_POSITIVITY) == 0);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.entries == 6u && cs.hits == 1u && cs.misses == 6u &&
              cs.stores == 6u && cs.evictions == 0u && cs.inc_entries == 3u);

    /* 3. Barrier-synchronised concurrent cached phase: all 4 models are
     * cached, so 4 threads x 40 decisions are all hits; exact counters and
     * exact verdict mix. */
    CIC_CHECK(run_threads(&sh, ADV_ITERS, "cached concurrent") == 0);
    CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
    CIC_CHECK(ps.decisions == 7u + ADV_THREADS * ADV_ITERS);
    CIC_CHECK(ps.completed == ps.decisions && ps.failed == 0u);
    CIC_CHECK(ps.queue_rejected == 0u && ps.waiting == 0u && ps.busy == 0u);
    CIC_CHECK(ps.drift_failures == 0u && ps.quarantined == 0u);
    CIC_CHECK(lvmps_cic_runtime_stats_get(rt, &st) == LV_OK);
    CIC_CHECK(st.decisions == 7u + ADV_THREADS * ADV_ITERS);
    CIC_CHECK(st.decisions == st.legal + st.problem + st.undecidable);
    CIC_CHECK(st.errors == 0u);
    CIC_CHECK(st.legal == 43u && st.problem == 41u && st.undecidable == 83u);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.entries == 6u && cs.evictions == 0u);
    CIC_CHECK(cs.hits == 1u + ADV_THREADS * ADV_ITERS);
    CIC_CHECK(cs.misses == 6u && cs.stores == 6u);
    CIC_CHECK(cs.hits + cs.misses == st.decisions);
    CIC_CHECK(cs.inc_entries == 3u);

    /* 4. Barrier-synchronised concurrent first-miss phase: one fresh uncached
     * model from four threads. How many threads miss before the first store is
     * scheduling dependent (1..4); assert only stable relations. */
    CIC_CHECK(run_threads(&miss_sh, 1, "first-miss concurrent") == 0);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.entries == 7u && cs.evictions == 0u && cs.inc_entries == 3u);
    CIC_CHECK(cs.misses >= 7u && cs.misses <= 10u);
    CIC_CHECK(cs.stores == cs.misses);
    CIC_CHECK(cs.hits + cs.misses == st.decisions + ADV_THREADS);
    CIC_CHECK(lvmps_cic_runtime_stats_get(rt, &st) == LV_OK);
    CIC_CHECK(st.decisions == 7u + ADV_THREADS * ADV_ITERS + ADV_THREADS);
    CIC_CHECK(st.legal == 47u && st.problem == 41u && st.undecidable == 83u);
    CIC_CHECK(st.errors == 0u);
    CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
    CIC_CHECK(ps.decisions == st.decisions && ps.completed == st.decisions &&
              ps.failed == 0u && ps.queue_rejected == 0u);

    /* 5. Invalidation forces exactly one recomputation of a known key. */
    misses_before = cs.misses;
    memset(&flt, 0, sizeof(flt));
    flt.struct_size = (uint32_t)sizeof(flt);
    flt.scope = LV_CIC_CACHE_INVALIDATE_ALL;
    CIC_CHECK(ops->invalidate_cache(ops->ctx, &flt, &inv, &diag) == LV_OK);
    CIC_CHECK(inv.matched == 7u && inv.invalidated == 7u && inv.remaining == 0u);
    rc = decide_once(rt, id_bytes, id_len, 200000u, &v);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK && v.verdict == LV_TRI_LEGAL);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.entries == 1u);
    CIC_CHECK(cs.misses == misses_before + 1u);
    CIC_CHECK(cs.stores == cs.misses);
    CIC_CHECK(lvmps_cic_runtime_stats_get(rt, &st) == LV_OK);
    CIC_CHECK(st.decisions == 7u + ADV_THREADS * ADV_ITERS + ADV_THREADS + 1u);
    CIC_CHECK(st.legal == 48u && st.errors == 0u);

    (void)pthread_barrier_destroy(&sh.barrier);
    (void)pthread_barrier_destroy(&miss_sh.barrier);
    lvmps_cic_runtime_destroy(rt);
    printf("PASS adv_cic_m2_cache_isolation\n");
    return 0;
}

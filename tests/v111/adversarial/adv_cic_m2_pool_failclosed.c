/* lv-MPS v1.11 (M2.2) adversarial: judgement-pool saturation, bounded queue
 * and fail-closed behaviour.
 *
 * Uses the module-internal runtime state to hold the single worker (simulating
 * a long-running judgement) so queue-full and queue-wait are deterministic:
 *   - queue_max=0 and the only worker busy  -> LV_E_POOL_FULL / CAPACITY /
 *     "cic.pool_full", verdict UNDECIDABLE, zero verdict side effects;
 *   - queue_max=1, one waiter               -> the waiter blocks, is served
 *     when the worker is released, and the decision is still correct;
 *   - no healthy worker (fault injection)   -> LV_E_UNJUDGED /
 *     CHECKER_UNAVAILABLE / "cic.pool_unavailable", verdict UNDECIDABLE.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "cic/cic.h"
#include "internal/cic/cic_runtime_internal.h"
#include "unit/cic_m2_test_util.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef struct wait_arg {
    lv_cic_runtime *rt;
    const uint8_t *bytes;
    size_t len;
    lv_err rc;
    lv_verdict v;
    int done;
} wait_arg;

static lv_err decide_bytes(lv_cic_runtime *rt, const uint8_t *bytes, size_t len,
                           lv_verdict *v)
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
    req.budget.steps = 200000u;
    req.budget.bytes = 65536u;
    req.budget.depth = 128u;
    return view->decide(view->ctx, &req, v);
}

static void *wait_fn(void *p)
{
    wait_arg *a = (wait_arg *)p;
    a->rc = decide_bytes(a->rt, a->bytes, a->len, &a->v);
    a->done = 1;
    return NULL;
}

static void sleep_ms(long ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    (void)nanosleep(&ts, NULL);
}

int main(void)
{
    static lv_cic_model m;
    static uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    lv_cic_runtime *rt = NULL;
    lv_cic_runtime_config cfg;
    const lv_cic_decider_ops *ops;
    lv_cic_pool_stats ps;
    lv_cic_stats st;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;
    uint32_t held = 0u;

    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);

    /* 1. queue_max=0: busy single worker => pool full, fail closed. */
    memset(&cfg, 0, sizeof(cfg));
    cfg.api_version = LVMPS_CIC_API_VERSION;
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.pool.instances = 1u;
    cfg.pool.queue_max = 0u;
    cfg.cache.enabled = 0u;
    CIC_CHECK(lvmps_cic_runtime_create(&rt, (uint32_t)LV_JUDGE_TYPE, &cfg,
                                       &diag) == LV_OK);
    ops = lvmps_cic_runtime_ops(rt);
    CIC_CHECK(ops != NULL);
    CIC_CHECK(lvcic_pool_acquire(&rt->pool, &held) == 0);
    rc = decide_bytes(rt, bytes, len, &v);
    CIC_CHECK(rc == LV_E_POOL_FULL && v.status == LV_E_POOL_FULL);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_CAPACITY);
    CIC_CHECK(v.diag.detail != NULL &&
              strcmp(v.diag.detail, "cic.pool_full") == 0);
    CIC_CHECK(v.evidence.kind == LV_EVIDENCE_NONE);
    CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
    CIC_CHECK(ps.queue_rejected == 1u && ps.decisions == 1u &&
              ps.failed == 1u && ps.completed == 0u && ps.busy == 1u);
    CIC_CHECK(lvmps_cic_runtime_stats_get(rt, &st) == LV_OK);
    CIC_CHECK(st.decisions == 1u && st.undecidable == 1u && st.errors == 1u &&
              st.legal == 0u);
    lvcic_pool_release(&rt->pool, held, 1);
    rc = decide_bytes(rt, bytes, len, &v);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK && v.verdict == LV_TRI_LEGAL);
    CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
    CIC_CHECK(ps.decisions == 2u && ps.completed == 1u && ps.failed == 1u &&
              ps.queue_rejected == 1u && ps.busy == 0u && ps.waiting == 0u);
    lvmps_cic_runtime_destroy(rt);
    rt = NULL;

    /* 2. queue_max=1: a waiter is queued and served after release. */
    memset(&cfg, 0, sizeof(cfg));
    cfg.api_version = LVMPS_CIC_API_VERSION;
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.pool.instances = 1u;
    cfg.pool.queue_max = 1u;
    CIC_CHECK(lvmps_cic_runtime_create(&rt, (uint32_t)LV_JUDGE_TYPE, &cfg,
                                       &diag) == LV_OK);
    ops = lvmps_cic_runtime_ops(rt);
    CIC_CHECK(ops != NULL);
    {
        wait_arg wa;
        pthread_t th;
        uint32_t i;
        int saw_waiting = 0;

        CIC_CHECK(lvcic_pool_acquire(&rt->pool, &held) == 0);
        memset(&wa, 0, sizeof(wa));
        wa.rt = rt;
        wa.bytes = bytes;
        wa.len = len;
        wa.rc = LV_E_INTERNAL;
        CIC_CHECK(pthread_create(&th, NULL, wait_fn, &wa) == 0);
        for (i = 0u; i < 2000u; i++) {
            CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
            if (ps.waiting == 1u && ps.queue_depth == 1u) {
                saw_waiting = 1;
                break;
            }
            sleep_ms(1);
        }
        CIC_CHECK(saw_waiting == 1);
        CIC_CHECK(ps.busy == 1u && ps.queue_peak >= 1u);
        /* A second request would now be rejected: queue is full. */
        rc = decide_bytes(rt, bytes, len, &v);
        CIC_CHECK(rc == LV_E_POOL_FULL && v.verdict == LV_TRI_UNDECIDABLE &&
                  v.reason == LV_REASON_CAPACITY);
        lvcic_pool_release(&rt->pool, held, 1);
        CIC_CHECK(pthread_join(th, NULL) == 0);
        CIC_CHECK(wa.done == 1 && wa.rc == LV_OK && wa.v.status == LV_OK &&
                  wa.v.verdict == LV_TRI_LEGAL);
        CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
        CIC_CHECK(ps.decisions == 2u && ps.completed == 1u && ps.failed == 1u &&
                  ps.queue_rejected == 1u && ps.waiting == 0u &&
                  ps.busy == 0u && ps.queue_peak == 1u);
    }

    /* 3. Fault injection: no healthy worker => pool unavailable, fail closed. */
    {
        lv_cic_cache_stats cs;
        rt->pool.workers[0].healthy = 0u;
        rc = decide_bytes(rt, bytes, len, &v);
        CIC_CHECK(rc == LV_E_UNJUDGED && v.status == LV_E_UNJUDGED);
        CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
        CIC_CHECK(v.reason == LV_REASON_CHECKER_UNAVAILABLE);
        CIC_CHECK(v.diag.detail != NULL &&
                  strcmp(v.diag.detail, "cic.pool_unavailable") == 0);
        CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
        CIC_CHECK(ps.decisions == 3u && ps.completed == 1u && ps.failed == 2u);
        CIC_CHECK(lvmps_cic_runtime_stats_get(rt, &st) == LV_OK);
        CIC_CHECK(st.decisions == 3u && st.legal == 1u && st.undecidable == 2u &&
                  st.errors == 2u);
        CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
        CIC_CHECK(cs.entries == 0u);
    }
    lvmps_cic_runtime_destroy(rt);
    printf("PASS adv_cic_m2_pool_failclosed\n");
    return 0;
}

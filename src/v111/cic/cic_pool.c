/* lv-MPS v1.11 (M2.2): bounded CIC judgement pool.
 *
 * Each worker owns an independent lv_cic_decider (own workspace/arena/pool/
 * kernel and translation table; no CIC handle or mutable state is shared).
 * A request takes one worker exclusively; excess requests wait in a bounded
 * queue or are rejected fail-closed. Workers run a fixed self-check at
 * creation and periodically while serving (drift check); a failing worker is
 * quarantined, never yields a verdict, and new requests fall back to healthy
 * workers or fail closed. No allocation happens on the decide path once the
 * pool is created; the only heap memory is the per-worker workspace.
 */
#include "internal/cic/cic_runtime_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void pool_set_diag(lv_diag *out_diag, lv_err status, lv_reason reason,
                          const char *detail)
{
    if (out_diag == NULL) {
        return;
    }
    lvmps_diag_clear(out_diag);
    out_diag->status = status;
    out_diag->reason = reason;
    out_diag->component = "kplug.decider_cic";
    out_diag->component_version = LVCIC_DECIDER_VERSION;
    out_diag->detail = detail;
    out_diag->location = "lvcic_pool";
}

static int pool_config_valid(const lv_cic_pool_config *cfg)
{
    if (cfg == NULL || cfg->flags != 0u || cfg->reserved != 0u ||
        cfg->limits.reserved != 0u) {
        return 0;
    }
    if (cfg->instances < 1u || cfg->instances > LVMPS_CIC_MAX_INSTANCES) {
        return 0;
    }
    if (cfg->queue_max > LVMPS_CIC_MAX_QUEUE) {
        return 0;
    }
    if (cfg->limits.term_cap != 0u &&
        (cfg->limits.term_cap < LVMPS_CIC_TERM_CAP_MIN ||
         cfg->limits.term_cap > LVMPS_CIC_TERM_CAP_MAX)) {
        return 0;
    }
    if (cfg->limits.pool_cap != 0u &&
        (cfg->limits.pool_cap < LVMPS_CIC_POOL_CAP_MIN ||
         cfg->limits.pool_cap > LVMPS_CIC_POOL_CAP_MAX)) {
        return 0;
    }
    if (cfg->limits.theta_cap != 0u &&
        (cfg->limits.theta_cap < LVMPS_CIC_THETA_CAP_MIN ||
         cfg->limits.theta_cap > LVMPS_CIC_THETA_CAP_MAX)) {
        return 0;
    }
    return 1;
}

static void pool_limits_resolve(const lv_cic_pool_limits *in, lv_cic_limits *out)
{
    lvcic_limits_default(out);
    if (in->term_cap != 0u) {
        out->term_cap = in->term_cap;
    }
    if (in->pool_cap != 0u) {
        out->pool_cap = in->pool_cap;
    }
    if (in->theta_cap != 0u) {
        out->theta_cap = in->theta_cap;
    }
}

lv_err lvcic_pool_init(lv_cic_pool *pool, uint32_t judge_kind,
                       const lv_cic_pool_config *cfg, uint64_t config_digest,
                       lv_diag *out_diag)
{
    uint32_t i;
    lv_err rc = LV_OK;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (pool == NULL || cfg == NULL || config_digest == 0u) {
        pool_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      "pool or config is NULL");
        return LV_E_INTERNAL;
    }
    memset(pool, 0, sizeof(*pool));
    if (!pool_config_valid(cfg)) {
        pool_set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                      "cic.config");
        return LV_E_TYPE_MISMATCH;
    }
    pool_limits_resolve(&cfg->limits, &pool->limits);
    if (lvcic_limits_validate(&pool->limits) != LV_OK) {
        pool_set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                      "cic.config");
        return LV_E_TYPE_MISMATCH;
    }
    pool->instance_count = cfg->instances;
    pool->queue_max = cfg->queue_max;
    pool->judge_kind = judge_kind;
    pool->config_digest = config_digest;
    pool->workers = (lv_cic_worker *)calloc((size_t)pool->instance_count,
                                            sizeof(lv_cic_worker));
    if (pool->workers == NULL) {
        pool_set_diag(out_diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                      "pool worker allocation failed");
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&pool->lock, NULL) != 0) {
        free(pool->workers);
        memset(pool, 0, sizeof(*pool));
        pool_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      "pool mutex initialization failed");
        return LV_E_INTERNAL;
    }
    if (pthread_cond_init(&pool->cond, NULL) != 0) {
        (void)pthread_mutex_destroy(&pool->lock);
        free(pool->workers);
        memset(pool, 0, sizeof(*pool));
        pool_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      "pool condition variable initialization failed");
        return LV_E_INTERNAL;
    }
    pool->lock_ready = 1u;

    for (i = 0u; i < pool->instance_count; i++) {
        lv_cic_worker *w = &pool->workers[i];
        lv_cic_decider_config dcfg;
        lv_diag diag;
        size_t ws_bytes;
        lv_err werr = LV_OK;
        void *mem = NULL;

        ws_bytes = lvcic_workspace_bytes(&pool->limits, &werr);
        if (werr != LV_OK || ws_bytes == 0u) {
            rc = LV_E_INTERNAL;
            pool_set_diag(out_diag, rc, LV_REASON_INTERNAL,
                          "pool workspace size is invalid");
            break;
        }
        if (posix_memalign(&mem, LVCIC_WS_ALIGN, ws_bytes) != 0 ||
            mem == NULL) {
            rc = LV_E_ARENA_FULL;
            pool_set_diag(out_diag, rc, LV_REASON_CAPACITY,
                          "pool workspace allocation failed");
            break;
        }
        memset(mem, 0, ws_bytes);
        w->ws_mem = (unsigned char *)mem;
        w->ws_bytes = ws_bytes;
        memset(&dcfg, 0, sizeof(dcfg));
        dcfg.api_version = LVCIC_DECIDER_API_VERSION;
        dcfg.judge_kind = judge_kind;
        dcfg.limits = pool->limits;
        dcfg.workspace = w->ws_mem;
        dcfg.workspace_bytes = ws_bytes;
        lvmps_diag_clear(&diag);
        rc = lvmps_cic_decider_init(&w->dec, &dcfg, &diag);
        if (rc != LV_OK) {
            pool_set_diag(out_diag, rc, diag.reason,
                          diag.detail != NULL ? diag.detail
                                              : "pool worker initialization failed");
            break;
        }
        /* Fixed self-check at creation: known positive + negative samples. */
        w->self_checks += 1u;
        pool->self_checks += 1u;
        if (lvcic_selfcheck_worker(&w->dec, config_digest) == LV_OK) {
            w->healthy = 1u;
        } else {
            w->healthy = 0u;
            pool->quarantined += 1u;
        }
        w->since_check = 0u;
    }
    if (rc != LV_OK) {
        lvcic_pool_fini(pool);
        return rc;
    }
    return LV_OK;
}

void lvcic_pool_fini(lv_cic_pool *pool)
{
    uint32_t i;

    if (pool == NULL) {
        return;
    }
    if (pool->lock_ready != 0u) {
        if (pthread_mutex_lock(&pool->lock) == 0) {
            pool->shutting_down = 1u;
            (void)pthread_cond_broadcast(&pool->cond);
            (void)pthread_mutex_unlock(&pool->lock);
        }
        (void)pthread_cond_destroy(&pool->cond);
        (void)pthread_mutex_destroy(&pool->lock);
        pool->lock_ready = 0u;
    }
    if (pool->workers != NULL) {
        for (i = 0u; i < pool->instance_count; i++) {
            lv_cic_worker *w = &pool->workers[i];
            lvmps_cic_decider_fini(&w->dec);
            free(w->ws_mem);
            w->ws_mem = NULL;
        }
        free(pool->workers);
    }
    memset(pool, 0, sizeof(*pool));
}

int lvcic_pool_acquire(lv_cic_pool *pool, uint32_t *out_idx)
{
    if (pool == NULL || out_idx == NULL || pool->lock_ready == 0u) {
        return 2;
    }
    if (pthread_mutex_lock(&pool->lock) != 0) {
        return 2;
    }
    for (;;) {
        uint32_t i;
        uint32_t healthy = 0u;

        if (pool->shutting_down != 0u) {
            (void)pthread_mutex_unlock(&pool->lock);
            return 2;
        }
        for (i = 0u; i < pool->instance_count; i++) {
            lv_cic_worker *w = &pool->workers[i];
            if (w->healthy == 0u) {
                continue;
            }
            healthy += 1u;
            if (w->in_use == 0u) {
                w->in_use = 1u;
                pool->busy += 1u;
                *out_idx = i;
                (void)pthread_mutex_unlock(&pool->lock);
                return 0;
            }
        }
        if (healthy == 0u) {
            (void)pthread_mutex_unlock(&pool->lock);
            return 2;
        }
        if (pool->waiting >= pool->queue_max) {
            pool->queue_rejected += 1u;
            (void)pthread_mutex_unlock(&pool->lock);
            return 1;
        }
        pool->waiting += 1u;
        pool->queue_depth = pool->waiting;
        if (pool->waiting > pool->queue_peak) {
            pool->queue_peak = pool->waiting;
        }
        (void)pthread_cond_wait(&pool->cond, &pool->lock);
        pool->waiting -= 1u;
        pool->queue_depth = pool->waiting;
    }
}

void lvcic_pool_release(lv_cic_pool *pool, uint32_t idx, int healthy)
{
    lv_cic_worker *w;

    if (pool == NULL || pool->lock_ready == 0u || idx >= pool->instance_count) {
        return;
    }
    if (pthread_mutex_lock(&pool->lock) != 0) {
        return;
    }
    w = &pool->workers[idx];
    if (w->in_use != 0u) {
        w->in_use = 0u;
        if (pool->busy > 0u) {
            pool->busy -= 1u;
        }
    }
    if (healthy == 0 && w->healthy != 0u) {
        w->healthy = 0u;
        pool->quarantined += 1u;
    }
    (void)pthread_cond_broadcast(&pool->cond);
    (void)pthread_mutex_unlock(&pool->lock);
}

void lvcic_pool_note_decision(lv_cic_pool *pool, int status_ok)
{
    if (pool == NULL || pool->lock_ready == 0u) {
        return;
    }
    if (pthread_mutex_lock(&pool->lock) != 0) {
        return;
    }
    pool->decisions += 1u;
    if (status_ok != 0) {
        pool->completed += 1u;
    } else {
        pool->failed += 1u;
    }
    (void)pthread_mutex_unlock(&pool->lock);
}

void lvcic_pool_note_self_check(lv_cic_pool *pool, int is_drift, int ok)
{
    if (pool == NULL || pool->lock_ready == 0u) {
        return;
    }
    if (pthread_mutex_lock(&pool->lock) != 0) {
        return;
    }
    if (is_drift != 0) {
        pool->drift_checks += 1u;
        if (ok == 0) {
            pool->drift_failures += 1u;
        }
    } else {
        pool->self_checks += 1u;
    }
    (void)pthread_mutex_unlock(&pool->lock);
}

lv_err lvcic_pool_stats_get(lv_cic_pool *pool, lv_cic_pool_stats *out)
{
    if (pool == NULL || out == NULL || pool->lock_ready == 0u) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&pool->lock) != 0) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->instance_count = pool->instance_count;
    out->busy = pool->busy;
    out->waiting = pool->waiting;
    out->queue_depth = pool->queue_depth;
    out->queue_peak = pool->queue_peak;
    out->queue_max = pool->queue_max;
    out->queue_rejected = pool->queue_rejected;
    out->drift_checks = pool->drift_checks;
    out->drift_failures = pool->drift_failures;
    out->self_checks = pool->self_checks;
    out->decisions = pool->decisions;
    out->completed = pool->completed;
    out->failed = pool->failed;
    out->quarantined = pool->quarantined;
    out->replaced = pool->replaced;
    (void)pthread_mutex_unlock(&pool->lock);
    return LV_OK;
}

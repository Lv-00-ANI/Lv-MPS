/* lv-MPS v1.11 (M2.2): CIC judgement runtime (pool + cache + ops).
 *
 * This unit glues the bounded worker pool and the in-memory verdict cache to
 * the lv_decider / lv_cic_decider_ops public surfaces. It performs no CIC
 * work itself: cache hits reuse same-key evidence; misses run one worker and
 * store the public verdict metadata. Nothing CIC-internal (handle/pointer/
 * arena) crosses this boundary, and no allocation happens in a decide call.
 */
#include "internal/cic/cic_runtime_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/type.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static lv_err ops_get_config_info(void *ctx, lv_cic_config_info *out,
                                  lv_diag *diag);
static lv_err ops_configure(void *ctx, const lv_cic_runtime_config *cfg,
                            lv_diag *diag);
static lv_err ops_get_pool_stats(void *ctx, lv_cic_pool_stats *out,
                                 lv_diag *diag);
static lv_err ops_get_cache_stats(void *ctx, lv_cic_cache_stats *out,
                                  lv_diag *diag);
static lv_err ops_invalidate_cache(void *ctx, const lv_cic_cache_filter *filter,
                                   lv_cic_invalidate_result *out,
                                   lv_diag *diag);

static void rt_diag(lv_diag *out_diag, lv_err status, lv_reason reason,
                    const char *detail, const char *location)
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
    out_diag->location = location;
}

static void fill_plain_error(lv_verdict *out, lv_err status, lv_reason reason,
                             const char *detail)
{
    lv_diag diag;

    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = status;
    out->reason = reason;
    out->evidence.kind = LV_EVIDENCE_NONE;
    lvmps_diag_clear(&diag);
    diag.status = status;
    diag.reason = reason;
    diag.component = "kplug.decider_cic";
    diag.component_version = LVCIC_DECIDER_VERSION;
    diag.detail = detail;
    diag.location = "lvcic_decide";
    out->diag = diag;
}

static void default_runtime_config(lv_cic_runtime_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->api_version = LVMPS_CIC_API_VERSION;
    cfg->struct_size = (uint32_t)sizeof(*cfg);
    cfg->pool.instances = LVMPS_CIC_DEFAULT_INSTANCES;
    cfg->pool.queue_max = LVMPS_CIC_DEFAULT_QUEUE;
    cfg->cache.enabled = 0u;
    cfg->cache.capacity = 0u;
}

static lv_err validate_runtime_config(const lv_cic_runtime_config *cfg,
                                      lv_diag *out_diag)
{
    if (cfg == NULL) {
        rt_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "cic.args", "lvcic_configure");
        return LV_E_INTERNAL;
    }
    if (cfg->api_version != LVMPS_CIC_API_VERSION) {
        rt_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_ABI_INCOMPATIBLE,
                "cic.args",
                "lvcic_configure");
        return LV_E_TYPE_MISMATCH;
    }
    if (cfg->struct_size != (uint32_t)sizeof(*cfg)) {
        rt_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "cic.args",
                "lvcic_configure");
        return LV_E_INTERNAL;
    }
    if (cfg->flags != 0u || cfg->reserved != 0u || cfg->pool.flags != 0u ||
        cfg->pool.reserved != 0u || cfg->pool.limits.reserved != 0u ||
        cfg->cache.flags != 0u || cfg->cache.reserved != 0u) {
        rt_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "cic.args",
                "lvcic_configure");
        return LV_E_INTERNAL;
    }
    if (cfg->pool.instances < 1u ||
        cfg->pool.instances > LVMPS_CIC_MAX_INSTANCES ||
        cfg->pool.queue_max > LVMPS_CIC_MAX_QUEUE ||
        cfg->cache.enabled > 1u ||
        cfg->cache.capacity > LVMPS_CIC_MAX_CACHE_ENTRIES ||
        (cfg->cache.enabled != 0u && cfg->cache.capacity == 0u) ||
        (cfg->pool.limits.term_cap != 0u &&
         (cfg->pool.limits.term_cap < LVMPS_CIC_TERM_CAP_MIN ||
          cfg->pool.limits.term_cap > LVMPS_CIC_TERM_CAP_MAX)) ||
        (cfg->pool.limits.pool_cap != 0u &&
         (cfg->pool.limits.pool_cap < LVMPS_CIC_POOL_CAP_MIN ||
          cfg->pool.limits.pool_cap > LVMPS_CIC_POOL_CAP_MAX)) ||
        (cfg->pool.limits.theta_cap != 0u &&
         (cfg->pool.limits.theta_cap < LVMPS_CIC_THETA_CAP_MIN ||
          cfg->pool.limits.theta_cap > LVMPS_CIC_THETA_CAP_MAX))) {
        rt_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                "cic.config",
                "lvcic_configure");
        return LV_E_TYPE_MISMATCH;
    }
    return LV_OK;
}

static void cache_key_from_request(const lv_cic_runtime *rt,
                                   const lv_judge_request *request,
                                   const uint8_t *model, size_t len,
                                   lv_cic_cache_key *key)
{
    memset(key, 0, sizeof(*key));
    key->model_hash = lvmps_fnv1a64(model, len);
    key->model_format = (uint32_t)LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    key->model_encoding = (uint32_t)LVMPS_CIC_MODEL_ENCODING_VERSION;
    key->model_schema = (uint32_t)LVMPS_TYPE_SCHEMA_VERSION;
    key->view_codec = request->view_codec;
    key->facts_codec = request->facts_codec;
    key->facts_hash = request->facts.len > 0u && request->facts.ptr != NULL
                          ? lvmps_fnv1a64(request->facts.ptr, request->facts.len)
                          : 0u;
    key->steps = request->budget.steps;
    key->bytes = request->budget.bytes;
    key->depth = request->budget.depth;
    key->judge_kind = request->judge_kind;
    key->evidence_version = rt->info.evidence_version;
    key->cache_format = rt->info.cache_format;
    key->key_version = rt->info.cache_key_version;
    key->config_digest = rt->info.config_digest;
    key->cic_config_digest = rt->info.cic_config_digest;
}

static int request_cacheable(const lv_cic_runtime *rt,
                             const lv_judge_request *request)
{
    if (request == NULL || request->judge_kind != rt->judge_kind ||
        request->view_codec != LVCIC_MODEL_CODEC_VERSION ||
        request->facts_codec != LVCIC_FACTS_CODEC_VERSION ||
        request->facts.len != 0u || request->view.ptr == NULL ||
        request->view.len == 0u ||
        request->view.len > (size_t)LVCIC_MODEL_MAX_BYTES ||
        request->budget.steps == 0u || request->budget.bytes == 0u ||
        request->budget.depth == 0u) {
        return 0;
    }
    return 1;
}

static void fill_cached_verdict(const lv_cic_cache_value *val,
                                const lv_cic_cache_key *key,
                                const lv_judge_request *request,
                                lv_verdict *out)
{
    lv_diag diag;

    memset(out, 0, sizeof(*out));
    out->verdict = val->tri;
    out->status = LV_OK;
    out->reason = val->reason;
    out->flags = 0u;
    out->evidence.kind = LV_EVIDENCE_CIC;
    out->evidence.version = LVCIC_DECIDER_VERSION;
    out->evidence.data = request->view.ptr;
    out->evidence.len = request->view.len;
    out->evidence.digest = key->model_hash;
    out->evidence.flags = 0u;
    lvmps_diag_clear(&diag);
    diag.status = LV_OK;
    diag.reason = val->reason;
    diag.budget_kind = val->budget_kind;
    diag.component = "kplug.decider_cic";
    diag.component_version = LVCIC_DECIDER_VERSION;
    diag.detail = val->detail;
    diag.location = "lvcic_decide";
    out->diag = diag;
}

/* Add worker stat deltas into the aggregate runtime stats (under state_lock). */
static void stats_add_worker(lv_cic_runtime *rt, const lv_cic_stats *before,
                             const lv_cic_stats *after)
{
    if (pthread_mutex_lock(&rt->state_lock) != 0) {
        return;
    }
    rt->stats.decisions += after->decisions - before->decisions;
    rt->stats.legal += after->legal - before->legal;
    rt->stats.problem += after->problem - before->problem;
    rt->stats.undecidable += after->undecidable - before->undecidable;
    rt->stats.errors += after->errors - before->errors;
    rt->stats.steps_used += after->steps_used - before->steps_used;
    rt->stats.obligations_checked +=
        after->obligations_checked - before->obligations_checked;
    rt->stats.declarations_checked +=
        after->declarations_checked - before->declarations_checked;
    rt->stats.workspace_resets = after->workspace_resets;
    rt->stats.last_cut = after->last_cut;
    rt->stats.last_cic_err = after->last_cic_err;
    rt->stats.last_reason = after->last_reason;
    if (after->last_model_depth != 0u) {
        rt->stats.last_model_depth = after->last_model_depth;
    }
    if (after->last_model_hash != 0u) {
        rt->stats.last_model_hash = after->last_model_hash;
    }
    (void)pthread_mutex_unlock(&rt->state_lock);
}

static void stats_note_cache_hit(lv_cic_runtime *rt,
                                 const lv_cic_cache_value *val)
{
    if (pthread_mutex_lock(&rt->state_lock) != 0) {
        return;
    }
    rt->stats.decisions += 1u;
    if (val->tri == LV_TRI_LEGAL) {
        rt->stats.legal += 1u;
    } else if (val->tri == LV_TRI_PROBLEM) {
        rt->stats.problem += 1u;
    } else {
        rt->stats.undecidable += 1u;
    }
    rt->stats.last_cut = val->cut;
    rt->stats.last_cic_err = val->cic_err;
    rt->stats.last_reason = (uint32_t)val->reason;
    if (val->model_depth != 0u) {
        rt->stats.last_model_depth = val->model_depth;
    }
    if (val->model_hash != 0u) {
        rt->stats.last_model_hash = val->model_hash;
    }
    (void)pthread_mutex_unlock(&rt->state_lock);
}

static void stats_note_rejection(lv_cic_runtime *rt, lv_reason reason)
{
    if (pthread_mutex_lock(&rt->state_lock) != 0) {
        return;
    }
    rt->stats.decisions += 1u;
    rt->stats.undecidable += 1u;
    rt->stats.errors += 1u;
    rt->stats.last_reason = (uint32_t)reason;
    (void)pthread_mutex_unlock(&rt->state_lock);
}

static lv_err runtime_decide(void *ctx, const lv_judge_request *request,
                             lv_verdict *out)
{
    lv_cic_runtime *rt = (lv_cic_runtime *)ctx;
    lv_cic_cache_key key;
    lv_cic_cache_value cached;
    lv_cic_cache_value val;
    lv_cic_stats before;
    lv_cic_stats after;
    uint32_t idx = UINT32_MAX;
    uint32_t attempt;
    uint32_t max_attempts;
    int cacheable = 0;
    int got_worker = 0;
    int hit = 0;
    lv_err rc;
    lv_cic_worker *worker;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    if (rt == NULL || rt->magic != LVCIC_RUNTIME_MAGIC || rt->active == 0u) {
        fill_plain_error(out, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "CIC runtime is not active");
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&rt->state_lock) != 0) {
        fill_plain_error(out, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "CIC runtime state lock failed");
        return LV_E_INTERNAL;
    }
    if (rt->active == 0u) {
        (void)pthread_mutex_unlock(&rt->state_lock);
        fill_plain_error(out, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "CIC runtime is not active");
        return LV_E_INTERNAL;
    }
    rt->has_decided = 1u;
    (void)pthread_mutex_unlock(&rt->state_lock);

    if (rt->cache.capacity > 0u) {
        cacheable = request_cacheable(rt, request);
        if (cacheable != 0) {
            cache_key_from_request(rt, request, request->view.ptr,
                                   request->view.len, &key);
            hit = lvcic_cache_lookup(&rt->cache, &key, request->view.ptr,
                                     request->view.len, &cached);
            if (hit != 0) {
                fill_cached_verdict(&cached, &key, request, out);
                stats_note_cache_hit(rt, &cached);
                lvcic_pool_note_decision(&rt->pool, 1);
                return LV_OK;
            }
        }
    }

    max_attempts = rt->pool.instance_count + 1u;
    for (attempt = 0u; attempt < max_attempts; attempt++) {
        int ar = lvcic_pool_acquire(&rt->pool, &idx);
        if (ar == 1) {
            fill_plain_error(out, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                             "cic.pool_full");
            stats_note_rejection(rt, LV_REASON_CAPACITY);
            lvcic_pool_note_decision(&rt->pool, 0);
            return LV_E_POOL_FULL;
        }
        if (ar == 2) {
            fill_plain_error(out, LV_E_UNJUDGED,
                             LV_REASON_CHECKER_UNAVAILABLE,
                             "cic.pool_unavailable");
            stats_note_rejection(rt, LV_REASON_CHECKER_UNAVAILABLE);
            lvcic_pool_note_decision(&rt->pool, 0);
            return LV_E_UNJUDGED;
        }
        worker = &rt->pool.workers[idx];
        if (worker->since_check >= LVCIC_DRIFT_INTERVAL) {
            int ok = (lvcic_selfcheck_worker(&worker->dec,
                                             rt->info.config_digest) == LV_OK);
            lvcic_pool_note_self_check(&rt->pool, 1, ok);
            if (ok == 0) {
                lvcic_pool_release(&rt->pool, idx, 0);
                idx = UINT32_MAX;
                continue;
            }
            worker->since_check = 0u;
        }
        got_worker = 1;
        break;
    }
    if (got_worker == 0) {
        fill_plain_error(out, LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                         "cic.pool_unavailable");
        stats_note_rejection(rt, LV_REASON_CHECKER_UNAVAILABLE);
        lvcic_pool_note_decision(&rt->pool, 0);
        return LV_E_UNJUDGED;
    }

    (void)lvmps_cic_decider_stats_get(&worker->dec, &before);
    rc = worker->dec.view.decide(worker->dec.view.ctx, request, out);
    (void)lvmps_cic_decider_stats_get(&worker->dec, &after);
    worker->since_check += 1u;
    stats_add_worker(rt, &before, &after);

    if (cacheable != 0 && out->status == LV_OK) {
        memset(&val, 0, sizeof(val));
        val.tri = out->verdict;
        val.reason = out->reason;
        val.budget_kind = out->diag.budget_kind;
        val.detail = out->diag.detail;
        val.spent = (uint32_t)(after.steps_used - before.steps_used);
        val.cut = after.last_cut;
        val.cic_err = after.last_cic_err;
        val.model_depth = after.last_model_depth;
        val.model_hash = key.model_hash;
        lvcic_cache_store(&rt->cache, &key, &val, request->view.ptr,
                          request->view.len);
    }
    lvcic_pool_release(&rt->pool, idx, 1);
    lvcic_pool_note_decision(&rt->pool, out->status == LV_OK ? 1 : 0);
    return rc;
}

/* -------------------------------------------------------------- lifecycle */

lv_err lvmps_cic_runtime_create(lv_cic_runtime **out, uint32_t judge_kind,
                                const lv_cic_runtime_config *config,
                                lv_diag *out_diag)
{
    lv_cic_runtime *rt;
    lv_cic_runtime_config cfg;
    lv_err rc;
    const char *id;
    uint64_t id_hash;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (out == NULL) {
        rt_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "runtime output is NULL (cic.args)", "lvcic_runtime_create");
        return LV_E_INTERNAL;
    }
    *out = NULL;
    if (judge_kind == (uint32_t)LV_JUDGE_TYPE) {
        id = LVCIC_DECIDER_ID_TYPE;
    } else if (judge_kind == (uint32_t)LV_JUDGE_CONSTRAINT) {
        id = LVCIC_DECIDER_ID_CONSTRAINT;
    } else {
        rt_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "unsupported judge kind (cic.args)", "lvcic_runtime_create");
        return LV_E_INTERNAL;
    }
    if (config != NULL) {
        cfg = *config;
    } else {
        default_runtime_config(&cfg);
    }
    rc = validate_runtime_config(&cfg, out_diag);
    if (rc != LV_OK) {
        return rc;
    }
    rt = (lv_cic_runtime *)calloc(1u, sizeof(*rt));
    if (rt == NULL) {
        rt_diag(out_diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                "runtime allocation failed", "lvcic_runtime_create");
        return LV_E_ARENA_FULL;
    }
    rt->judge_kind = judge_kind;
    rc = lvcic_config_identity_compute(&rt->info);
    if (rc != LV_OK) {
        free(rt);
        rt_diag(out_diag, rc, LV_REASON_INTERNAL,
                "CIC config identity computation failed",
                "lvcic_runtime_create");
        return rc;
    }
    if (pthread_mutex_init(&rt->state_lock, NULL) != 0) {
        free(rt);
        rt_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "runtime state mutex initialization failed",
                "lvcic_runtime_create");
        return LV_E_INTERNAL;
    }
    rt->lock_ready = 1u;
    rc = lvcic_pool_init(&rt->pool, judge_kind, &cfg.pool,
                         rt->info.config_digest, out_diag);
    if (rc != LV_OK) {
        (void)pthread_mutex_destroy(&rt->state_lock);
        free(rt);
        return rc;
    }
    rc = lvcic_cache_init(&rt->cache, &cfg.cache, out_diag);
    if (rc != LV_OK) {
        lvcic_pool_fini(&rt->pool);
        (void)pthread_mutex_destroy(&rt->state_lock);
        free(rt);
        return rc;
    }
    rt->current_cfg = cfg;
    rt->configured_once = 0u;
    rt->has_decided = 0u;
    rt->active = 1u;
    rt->magic = LVCIC_RUNTIME_MAGIC;
    id_hash = lvmps_fnv1a64(id, strlen(id));
    rt->view.api_version = LVMPS_DECIDER_API_VERSION;
    rt->view.judge_kind = judge_kind;
    rt->view.version = LVCIC_DECIDER_VERSION;
    rt->view.flags = 0u;
    rt->view.id = id;
    rt->view.id_hash = id_hash;
    rt->view.ctx = rt;
    rt->view.decide = runtime_decide;
    rt->ops.api_version = LVMPS_CIC_API_VERSION;
    rt->ops.struct_size = (uint32_t)sizeof(rt->ops);
    rt->ops.ctx = rt;
    rt->ops.get_config_info = ops_get_config_info;
    rt->ops.configure = ops_configure;
    rt->ops.get_pool_stats = ops_get_pool_stats;
    rt->ops.get_cache_stats = ops_get_cache_stats;
    rt->ops.invalidate_cache = ops_invalidate_cache;
    *out = rt;
    return LV_OK;
}

void lvmps_cic_runtime_destroy(lv_cic_runtime *runtime)
{
    if (runtime == NULL) {
        return;
    }
    if (runtime->lock_ready != 0u) {
        if (pthread_mutex_lock(&runtime->state_lock) == 0) {
            runtime->active = 0u;
            (void)pthread_mutex_unlock(&runtime->state_lock);
        }
    }
    lvcic_pool_fini(&runtime->pool);
    lvcic_cache_fini(&runtime->cache);
    if (runtime->lock_ready != 0u) {
        (void)pthread_mutex_destroy(&runtime->state_lock);
        runtime->lock_ready = 0u;
    }
    runtime->magic = 0u;
    free(runtime);
}

lv_err lvmps_cic_runtime_configure(lv_cic_runtime *runtime,
                                   const lv_cic_runtime_config *config,
                                   lv_diag *out_diag)
{
    lv_cic_runtime_config cfg;
    lv_cic_pool new_pool;
    lv_cic_cache new_cache;
    lv_err rc;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (runtime == NULL || runtime->magic != LVCIC_RUNTIME_MAGIC ||
        runtime->active == 0u || runtime->lock_ready == 0u) {
        rt_diag(out_diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                "CIC runtime is not active", "lvcic_configure");
        return LV_E_NOT_READY;
    }
    if (config == NULL) {
        rt_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "cic.args", "lvcic_configure");
        return LV_E_INTERNAL;
    }
    cfg = *config;
    if (pthread_mutex_lock(&runtime->state_lock) != 0) {
        rt_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "runtime state lock failed", "lvcic_configure");
        return LV_E_INTERNAL;
    }
    if (runtime->configured_once != 0u || runtime->has_decided != 0u) {
        (void)pthread_mutex_unlock(&runtime->state_lock);
        rt_diag(out_diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                "cic.configure_order",
                "lvcic_configure");
        return LV_E_NOT_READY;
    }
    rc = validate_runtime_config(&cfg, out_diag);
    if (rc != LV_OK) {
        (void)pthread_mutex_unlock(&runtime->state_lock);
        return rc;
    }
    memset(&new_pool, 0, sizeof(new_pool));
    memset(&new_cache, 0, sizeof(new_cache));
    rc = lvcic_pool_init(&new_pool, runtime->judge_kind, &cfg.pool,
                         runtime->info.config_digest, out_diag);
    if (rc != LV_OK) {
        (void)pthread_mutex_unlock(&runtime->state_lock);
        return rc;
    }
    rc = lvcic_cache_init(&new_cache, &cfg.cache, out_diag);
    if (rc != LV_OK) {
        lvcic_pool_fini(&new_pool);
        (void)pthread_mutex_unlock(&runtime->state_lock);
        return rc;
    }
    lvcic_pool_fini(&runtime->pool);
    runtime->pool = new_pool;
    lvcic_cache_fini(&runtime->cache);
    runtime->cache = new_cache;
    runtime->current_cfg = cfg;
    runtime->configured_once = 1u;
    (void)pthread_mutex_unlock(&runtime->state_lock);
    return LV_OK;
}

const lv_decider *lvmps_cic_runtime_decider(lv_cic_runtime *runtime)
{
    if (runtime == NULL || runtime->magic != LVCIC_RUNTIME_MAGIC ||
        runtime->active == 0u) {
        return NULL;
    }
    return &runtime->view;
}

const lv_cic_decider_ops *lvmps_cic_runtime_ops(lv_cic_runtime *runtime)
{
    if (runtime == NULL || runtime->magic != LVCIC_RUNTIME_MAGIC ||
        runtime->active == 0u) {
        return NULL;
    }
    return &runtime->ops;
}

lv_err lvmps_cic_runtime_stats_get(lv_cic_runtime *runtime, lv_cic_stats *out)
{
    if (runtime == NULL || out == NULL ||
        runtime->magic != LVCIC_RUNTIME_MAGIC || runtime->active == 0u) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&runtime->state_lock) != 0) {
        return LV_E_INTERNAL;
    }
    *out = runtime->stats;
    (void)pthread_mutex_unlock(&runtime->state_lock);
    return LV_OK;
}

/* --------------------------------------------------------------- ops view */

static lv_err ops_get_config_info(void *ctx, lv_cic_config_info *out,
                                  lv_diag *diag)
{
    lv_cic_runtime *rt = (lv_cic_runtime *)ctx;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (rt == NULL || rt->magic != LVCIC_RUNTIME_MAGIC ||
        rt->active == 0u || out == NULL) {
        rt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "invalid config query arguments (cic.args)", "lvcic_ops");
        return LV_E_INTERNAL;
    }
    *out = rt->info;
    out->struct_size = (uint32_t)sizeof(*out);
    return LV_OK;
}

static lv_err ops_configure(void *ctx, const lv_cic_runtime_config *cfg,
                            lv_diag *diag)
{
    lv_cic_runtime *rt = (lv_cic_runtime *)ctx;

    if (rt == NULL || rt->magic != LVCIC_RUNTIME_MAGIC) {
        rt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                "CIC runtime is not active", "lvcic_ops");
        return LV_E_NOT_READY;
    }
    return lvmps_cic_runtime_configure(rt, cfg, diag);
}

static lv_err ops_get_pool_stats(void *ctx, lv_cic_pool_stats *out,
                                 lv_diag *diag)
{
    lv_cic_runtime *rt = (lv_cic_runtime *)ctx;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (rt == NULL || rt->magic != LVCIC_RUNTIME_MAGIC ||
        rt->active == 0u || out == NULL) {
        rt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "invalid pool stats query arguments (cic.args)", "lvcic_ops");
        return LV_E_INTERNAL;
    }
    return lvcic_pool_stats_get(&rt->pool, out);
}

static lv_err ops_get_cache_stats(void *ctx, lv_cic_cache_stats *out,
                                  lv_diag *diag)
{
    lv_cic_runtime *rt = (lv_cic_runtime *)ctx;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (rt == NULL || rt->magic != LVCIC_RUNTIME_MAGIC ||
        rt->active == 0u || out == NULL) {
        rt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "invalid cache stats query arguments (cic.args)", "lvcic_ops");
        return LV_E_INTERNAL;
    }
    return lvcic_cache_stats_get(&rt->cache, out);
}

static lv_err ops_invalidate_cache(void *ctx, const lv_cic_cache_filter *filter,
                                   lv_cic_invalidate_result *out,
                                   lv_diag *diag)
{
    lv_cic_runtime *rt = (lv_cic_runtime *)ctx;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (rt == NULL || rt->magic != LVCIC_RUNTIME_MAGIC ||
        rt->active == 0u) {
        rt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                "CIC runtime is not active", "lvcic_ops");
        return LV_E_NOT_READY;
    }
    return lvcic_cache_invalidate(&rt->cache, filter,
                                  rt->info.config_digest, out, diag);
}

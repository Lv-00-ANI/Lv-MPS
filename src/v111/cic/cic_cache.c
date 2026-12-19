/* lv-MPS v1.11 (M2.2): bounded in-memory CIC verdict cache.
 *
 * Derived cache only: every hit is validated against the complete key and the
 * canonical model bytes; a hit reuses evidence for the same key and never
 * replaces type/checker binding, compiled-view or gate validation (those are
 * type-side). No CIC handle/pointer/cached arena state is stored; entries hold
 * only public verdict metadata, a static detail token and the canonical model
 * bytes for byte-for-byte comparison.
 */
#include "internal/cic/cic_runtime_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_u64(uint8_t *p, uint64_t v)
{
    put_u32(p, (uint32_t)(v & 0xFFFFFFFFu));
    put_u32(p + 4u, (uint32_t)((v >> 32) & 0xFFFFFFFFu));
}

uint64_t lvcic_cache_key_digest(const lv_cic_cache_key *key)
{
    uint8_t buf[128];
    size_t pos = 0u;
    uint32_t head[8];
    uint64_t h;

    if (key == NULL) {
        return 0u;
    }
    head[0] = key->model_format;
    head[1] = key->model_encoding;
    head[2] = key->model_schema;
    head[3] = key->view_codec;
    head[4] = key->facts_codec;
    head[5] = key->depth;
    head[6] = key->judge_kind;
    head[7] = key->evidence_version;
    put_u64(buf + pos, key->model_hash);
    pos += 8u;
    {
        uint32_t i;
        for (i = 0u; i < 8u; i++) {
            put_u32(buf + pos, head[i]);
            pos += 4u;
        }
    }
    put_u64(buf + pos, key->facts_hash);
    pos += 8u;
    put_u64(buf + pos, key->steps);
    pos += 8u;
    put_u64(buf + pos, key->bytes);
    pos += 8u;
    put_u32(buf + pos, key->cache_format);
    pos += 4u;
    put_u32(buf + pos, key->key_version);
    pos += 4u;
    put_u64(buf + pos, key->config_digest);
    pos += 8u;
    put_u64(buf + pos, key->cic_config_digest);
    pos += 8u;
    h = lvmps_fnv1a64(buf, pos);
    return h != 0u ? h : UINT64_C(1);
}

static int key_equal(const lv_cic_cache_key *a, const lv_cic_cache_key *b)
{
    return a->model_hash == b->model_hash &&
           a->model_format == b->model_format &&
           a->model_encoding == b->model_encoding &&
           a->model_schema == b->model_schema &&
           a->view_codec == b->view_codec &&
           a->facts_codec == b->facts_codec &&
           a->facts_hash == b->facts_hash && a->steps == b->steps &&
           a->bytes == b->bytes && a->depth == b->depth &&
           a->judge_kind == b->judge_kind &&
           a->evidence_version == b->evidence_version &&
           a->cache_format == b->cache_format &&
           a->key_version == b->key_version &&
           a->config_digest == b->config_digest &&
           a->cic_config_digest == b->cic_config_digest;
}

static void cache_set_diag(lv_diag *out_diag, lv_err status, lv_reason reason,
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
    out_diag->location = "lvcic_cache";
}

lv_err lvcic_cache_init(lv_cic_cache *cache, const lv_cic_cache_config *cfg,
                        lv_diag *out_diag)
{
    size_t need;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (cache == NULL || cfg == NULL) {
        cache_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "cache or config is NULL");
        return LV_E_INTERNAL;
    }
    memset(cache, 0, sizeof(*cache));
    if (cfg->flags != 0u || cfg->reserved != 0u) {
        cache_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "non-zero flags/reserved in cache config");
        return LV_E_INTERNAL;
    }
    if (cfg->enabled > 1u ||
        cfg->capacity > (uint32_t)LVMPS_CIC_MAX_CACHE_ENTRIES ||
        (cfg->enabled != 0u && cfg->capacity == 0u)) {
        cache_set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       "cache config is out of range");
        return LV_E_TYPE_MISMATCH;
    }
    cache->cfg = *cfg;
    cache->capacity = cfg->enabled != 0u ? cfg->capacity : 0u;
    cache->stride = (size_t)LVCIC_MODEL_MAX_BYTES;
    cache->stats.capacity = cache->capacity;
    if (cache->capacity > 0u) {
        need = (size_t)cache->capacity * cache->stride;
        cache->entries = (lv_cic_cache_entry *)calloc(
            (size_t)cache->capacity, sizeof(lv_cic_cache_entry));
        cache->model_store = (uint8_t *)calloc(1u, need);
        if (cache->entries == NULL || cache->model_store == NULL) {
            free(cache->entries);
            free(cache->model_store);
            memset(cache, 0, sizeof(*cache));
            cache_set_diag(out_diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           "cache storage allocation failed");
            return LV_E_ARENA_FULL;
        }
    }
    if (pthread_mutex_init(&cache->lock, NULL) != 0) {
        free(cache->entries);
        free(cache->model_store);
        memset(cache, 0, sizeof(*cache));
        cache_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "cache mutex initialization failed");
        return LV_E_INTERNAL;
    }
    cache->lock_ready = 1u;
    return LV_OK;
}

void lvcic_cache_fini(lv_cic_cache *cache)
{
    if (cache == NULL) {
        return;
    }
    if (cache->lock_ready != 0u) {
        (void)pthread_mutex_destroy(&cache->lock);
        cache->lock_ready = 0u;
    }
    free(cache->entries);
    free(cache->model_store);
    memset(cache, 0, sizeof(*cache));
}

void lvcic_cache_store(lv_cic_cache *cache, const lv_cic_cache_key *key,
                       const lv_cic_cache_value *val, const uint8_t *model,
                       size_t len)
{
    uint32_t i;
    uint32_t victim = UINT32_MAX;
    uint64_t oldest = UINT64_MAX;
    int replaced = 0;

    if (cache == NULL || cache->lock_ready == 0u || cache->capacity == 0u ||
        key == NULL || val == NULL || model == NULL || len == 0u ||
        len > cache->stride) {
        return;
    }
    if (pthread_mutex_lock(&cache->lock) != 0) {
        return;
    }
    /* Same key + same bytes: refresh in place. */
    for (i = 0u; i < cache->capacity; i++) {
        lv_cic_cache_entry *e = &cache->entries[i];
        const uint8_t *stored;

        if (e->used == 0u) {
            continue;
        }
        stored = cache->model_store + (size_t)i * cache->stride;
        if (key_equal(&e->key, key) && e->model_len == (uint32_t)len &&
            memcmp(stored, model, len) == 0) {
            if (e->val.tri == LV_TRI_UNDECIDABLE) {
                cache->stats.inc_entries -= 1u;
            }
            e->val = *val;
            e->last_use = ++cache->clock;
            if (val->tri == LV_TRI_UNDECIDABLE) {
                cache->stats.inc_entries += 1u;
            }
            cache->stats.stores += 1u;
            cache->stats.last_key_digest = lvcic_cache_key_digest(key);
            (void)pthread_mutex_unlock(&cache->lock);
            return;
        }
    }
    /* Free slot, else least-recently-used. */
    for (i = 0u; i < cache->capacity; i++) {
        lv_cic_cache_entry *e = &cache->entries[i];
        if (e->used == 0u) {
            victim = i;
            replaced = 0;
            break;
        }
        if (e->last_use < oldest) {
            oldest = e->last_use;
            victim = i;
        }
    }
    if (victim == UINT32_MAX) {
        (void)pthread_mutex_unlock(&cache->lock);
        return;
    }
    if (cache->entries[victim].used != 0u) {
        replaced = 1;
        if (cache->entries[victim].val.tri == LV_TRI_UNDECIDABLE) {
            cache->stats.inc_entries -= 1u;
        }
    }
    {
        lv_cic_cache_entry *e = &cache->entries[victim];
        memset(e, 0, sizeof(*e));
        e->used = 1u;
        e->model_len = (uint32_t)len;
        e->key = *key;
        e->val = *val;
        e->last_use = ++cache->clock;
        memcpy(cache->model_store + (size_t)victim * cache->stride, model, len);
        if (val->tri == LV_TRI_UNDECIDABLE) {
            cache->stats.inc_entries += 1u;
        }
        if (cache->stats.entries < cache->capacity && replaced == 0) {
            cache->stats.entries += 1u;
        }
        if (replaced != 0) {
            cache->stats.evictions += 1u;
        }
        cache->stats.stores += 1u;
        cache->stats.last_key_digest = lvcic_cache_key_digest(key);
    }
    (void)pthread_mutex_unlock(&cache->lock);
}

int lvcic_cache_lookup(lv_cic_cache *cache, const lv_cic_cache_key *key,
                       const uint8_t *model, size_t len,
                       lv_cic_cache_value *out)
{
    uint32_t i;
    int hit = 0;

    if (cache == NULL || cache->lock_ready == 0u || key == NULL ||
        model == NULL || len == 0u || out == NULL) {
        return 0;
    }
    if (pthread_mutex_lock(&cache->lock) != 0) {
        return 0;
    }
    cache->stats.last_key_digest = lvcic_cache_key_digest(key);
    if (cache->capacity == 0u) {
        cache->stats.misses += 1u;
        (void)pthread_mutex_unlock(&cache->lock);
        return 0;
    }
    for (i = 0u; i < cache->capacity; i++) {
        lv_cic_cache_entry *e = &cache->entries[i];
        const uint8_t *stored;

        if (e->used == 0u || e->key.model_hash != key->model_hash) {
            continue;
        }
        stored = cache->model_store + (size_t)i * cache->stride;
        if (e->model_len != (uint32_t)len ||
            memcmp(stored, model, len) != 0) {
            /* Same hash, different bytes: hash collision/stale entry; never
             * trusted as a hit. */
            cache->stats.verify_failures += 1u;
            cache->stats.stale_rejects += 1u;
            continue;
        }
        if (!key_equal(&e->key, key)) {
            /* Same model bytes, different key (budget/config/facts/...):
             * legitimate miss; counted as a stale rejection of the entry. */
            cache->stats.stale_rejects += 1u;
            continue;
        }
        e->last_use = ++cache->clock;
        *out = e->val;
        cache->stats.hits += 1u;
        hit = 1;
        break;
    }
    if (hit == 0) {
        cache->stats.misses += 1u;
    }
    (void)pthread_mutex_unlock(&cache->lock);
    return hit;
}

lv_err lvcic_cache_invalidate(lv_cic_cache *cache,
                              const lv_cic_cache_filter *filter,
                              uint64_t current_config_digest,
                              lv_cic_invalidate_result *out,
                              lv_diag *out_diag)
{
    uint32_t scope;
    uint32_t invalidated = 0u;
    uint32_t i;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (cache == NULL || filter == NULL || out == NULL ||
        cache->lock_ready == 0u) {
        cache_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "cic.args");
        return LV_E_INTERNAL;
    }
    if (filter->struct_size != (uint32_t)sizeof(*filter) ||
        filter->flags != 0u || filter->reserved != 0u) {
        cache_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "cic.args");
        return LV_E_INTERNAL;
    }
    scope = filter->scope;
    if (scope != (uint32_t)LV_CIC_CACHE_INVALIDATE_ALL &&
        scope != (uint32_t)LV_CIC_CACHE_INVALIDATE_BY_MODEL_HASH &&
        scope != (uint32_t)LV_CIC_CACHE_INVALIDATE_BY_KEY_DIGEST &&
        scope != (uint32_t)LV_CIC_CACHE_INVALIDATE_BY_CONFIG) {
        cache_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "cic.args");
        return LV_E_INTERNAL;
    }
    if (scope == (uint32_t)LV_CIC_CACHE_INVALIDATE_BY_MODEL_HASH &&
        filter->model_hash == 0u) {
        cache_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "cic.args");
        return LV_E_INTERNAL;
    }
    if (scope == (uint32_t)LV_CIC_CACHE_INVALIDATE_BY_KEY_DIGEST &&
        filter->key_digest == 0u) {
        cache_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "cic.args");
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&cache->lock) != 0) {
        cache_set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "cache lock failed");
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < cache->capacity; i++) {
        lv_cic_cache_entry *e = &cache->entries[i];
        int match = 0;

        if (e->used == 0u) {
            continue;
        }
        if (scope == (uint32_t)LV_CIC_CACHE_INVALIDATE_ALL) {
            match = 1;
        } else if (scope == (uint32_t)LV_CIC_CACHE_INVALIDATE_BY_MODEL_HASH) {
            match = e->key.model_hash == filter->model_hash;
        } else if (scope == (uint32_t)LV_CIC_CACHE_INVALIDATE_BY_KEY_DIGEST) {
            match = lvcic_cache_key_digest(&e->key) == filter->key_digest;
        } else {
            /* BY_CONFIG: zero or the current config digest invalidates all
             * entries; otherwise entries not matching the given identity. */
            if (filter->config_digest == 0u ||
                filter->config_digest == current_config_digest) {
                match = 1;
            } else {
                match = e->key.config_digest != filter->config_digest;
            }
        }
        if (match != 0) {
            if (e->val.tri == LV_TRI_UNDECIDABLE) {
                cache->stats.inc_entries -= 1u;
            }
            memset(e, 0, sizeof(*e));
            cache->stats.entries -= 1u;
            invalidated += 1u;
        }
    }
    cache->stats.invalidations += (uint64_t)invalidated;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->matched = invalidated;
    out->invalidated = invalidated;
    out->remaining = (uint64_t)cache->stats.entries;
    out->config_digest = current_config_digest;
    (void)pthread_mutex_unlock(&cache->lock);
    return LV_OK;
}

lv_err lvcic_cache_stats_get(lv_cic_cache *cache, lv_cic_cache_stats *out)
{
    if (cache == NULL || out == NULL || cache->lock_ready == 0u) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&cache->lock) != 0) {
        return LV_E_INTERNAL;
    }
    *out = cache->stats;
    out->struct_size = (uint32_t)sizeof(*out);
    out->capacity = cache->capacity;
    (void)pthread_mutex_unlock(&cache->lock);
    return LV_OK;
}

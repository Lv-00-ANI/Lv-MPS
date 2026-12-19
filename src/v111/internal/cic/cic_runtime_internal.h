/* lv-MPS v1.11 (M2.2): CIC runtime (pool + cache) internal declarations.
 *
 * Not a public ABI. This header includes no CIC (lz2_*) header: cache/pool are
 * pure lv-MPS data, and the only CIC-touching unit is the existing adapter
 * (cic_decode/translate + kplug). The public observation types live in
 * <lvmps/kernel/cic.h>.
 */
#ifndef LVMPS_INTERNAL_CIC_RUNTIME_H
#define LVMPS_INTERNAL_CIC_RUNTIME_H

#include "cic/cic.h"

#include <lvmps/kernel/cic.h>

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVCIC_RUNTIME_MAGIC UINT32_C(0x43494352) /* "CICR" */

/* How often a worker runs its self-check while serving decisions. */
#define LVCIC_DRIFT_INTERVAL 64u

/* ------------------------------------------------------------ config */

/* Compute the configuration/version identity (digests stable for a build). */
lv_err lvcic_config_identity_compute(lv_cic_config_info *out);
/* Recompute the combined config digest from current build constants (used by
 * self-checks to detect identity drift). */
uint64_t lvcic_config_digest_now(void);

/* ------------------------------------------------------------- cache */

typedef struct lv_cic_cache_key {
    uint64_t model_hash;
    uint32_t model_format;
    uint32_t model_encoding;
    uint32_t model_schema;
    uint32_t view_codec;
    uint32_t facts_codec;
    uint64_t facts_hash;
    uint64_t steps;
    uint64_t bytes;
    uint32_t depth;
    uint32_t judge_kind;
    uint32_t evidence_version;
    uint32_t cache_format;
    uint32_t key_version;
    uint64_t config_digest;
    uint64_t cic_config_digest;
} lv_cic_cache_key;

typedef struct lv_cic_cache_value {
    lv_tri tri;
    lv_reason reason;
    uint32_t budget_kind;
    const char *detail; /* static string owned by the decider unit */
    uint32_t spent;
    uint32_t cut;
    uint32_t cic_err;
    uint32_t model_depth;
    uint64_t model_hash;
} lv_cic_cache_value;

typedef struct lv_cic_cache_entry {
    uint32_t used;
    uint32_t model_len;
    lv_cic_cache_key key;
    lv_cic_cache_value val;
    uint64_t last_use;
} lv_cic_cache_entry;

typedef struct lv_cic_cache {
    lv_cic_cache_config cfg;
    uint32_t capacity;
    uint32_t lock_ready;
    lv_cic_cache_entry *entries;
    uint8_t *model_store; /* capacity * LVCIC_MODEL_MAX_BYTES */
    size_t stride;
    pthread_mutex_t lock;
    uint64_t clock;
    lv_cic_cache_stats stats;
} lv_cic_cache;

uint64_t lvcic_cache_key_digest(const lv_cic_cache_key *key);
lv_err lvcic_cache_init(lv_cic_cache *cache, const lv_cic_cache_config *cfg,
                        lv_diag *out_diag);
void lvcic_cache_fini(lv_cic_cache *cache);
/* Returns 1 on a fully validated hit (fills *out); 0 on miss. */
int lvcic_cache_lookup(lv_cic_cache *cache, const lv_cic_cache_key *key,
                       const uint8_t *model, size_t len,
                       lv_cic_cache_value *out);
void lvcic_cache_store(lv_cic_cache *cache, const lv_cic_cache_key *key,
                       const lv_cic_cache_value *val, const uint8_t *model,
                       size_t len);
lv_err lvcic_cache_invalidate(lv_cic_cache *cache,
                              const lv_cic_cache_filter *filter,
                              uint64_t current_config_digest,
                              lv_cic_invalidate_result *out,
                              lv_diag *out_diag);
lv_err lvcic_cache_stats_get(lv_cic_cache *cache, lv_cic_cache_stats *out);

/* -------------------------------------------------------------- pool */

typedef struct lv_cic_worker {
    lv_cic_decider dec;
    unsigned char *ws_mem;
    size_t ws_bytes;
    uint32_t healthy;
    uint32_t in_use;
    uint32_t since_check;
    uint32_t reserved;
    uint64_t self_checks;
} lv_cic_worker;

typedef struct lv_cic_pool {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    uint32_t lock_ready;
    uint32_t instance_count;
    uint32_t queue_max;
    uint32_t judge_kind;
    lv_cic_limits limits;
    uint64_t config_digest;
    lv_cic_worker *workers;
    uint32_t busy;
    uint32_t waiting;
    uint32_t queue_depth;
    uint32_t queue_peak;
    uint32_t shutting_down;
    uint32_t reserved;
    uint64_t queue_rejected;
    uint64_t drift_checks;
    uint64_t drift_failures;
    uint64_t self_checks;
    uint64_t quarantined;
    uint64_t replaced;
    uint64_t decisions;
    uint64_t completed;
    uint64_t failed;
} lv_cic_pool;

lv_err lvcic_pool_init(lv_cic_pool *pool, uint32_t judge_kind,
                       const lv_cic_pool_config *cfg, uint64_t config_digest,
                       lv_diag *out_diag);
void lvcic_pool_fini(lv_cic_pool *pool);
/* Acquire an exclusive worker: 0 = acquired (*out_idx set), 1 = pool full,
 * 2 = no healthy instance. */
int lvcic_pool_acquire(lv_cic_pool *pool, uint32_t *out_idx);
void lvcic_pool_release(lv_cic_pool *pool, uint32_t idx, int healthy);
/* Record the outcome of one decide call (cache hit or pool execution). */
void lvcic_pool_note_decision(lv_cic_pool *pool, int status_ok);
void lvcic_pool_note_self_check(lv_cic_pool *pool, int is_drift, int ok);
lv_err lvcic_pool_stats_get(lv_cic_pool *pool, lv_cic_pool_stats *out);

/* Worker self-check (positive + negative canonical models). Returns LV_OK
 * when the worker returns LEGAL for the positive model and PROBLEM for the
 * negative one, and the recomputed config digest matches expected. */
lv_err lvcic_selfcheck_worker(lv_cic_decider *decider, uint64_t expected_digest);

/* ----------------------------------------------------------- runtime */

struct lv_cic_runtime {
    uint32_t magic;
    uint32_t judge_kind;
    uint32_t active;
    uint32_t configured_once;
    uint32_t has_decided;
    uint32_t lock_ready;
    lv_cic_config_info info;
    lv_cic_runtime_config current_cfg;
    lv_cic_pool pool;
    lv_cic_cache cache;
    pthread_mutex_t state_lock;
    lv_cic_stats stats;
    lv_cic_decider_ops ops;
    lv_decider view;
};

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_CIC_RUNTIME_H */

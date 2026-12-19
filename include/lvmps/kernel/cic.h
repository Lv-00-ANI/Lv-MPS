/* lv-MPS v1.11 public contract: CIC decider runtime surface (kernel material).
 *
 * Layer: kernel (kernel plugin kplug.decider_cic; the CIC adapter/front end is
 * lv-MPS-owned and external/level-cic-kernel remains read-only). Maturity:
 * M2 public observation/configuration surface for the CIC judgement pool,
 * verdict cache, configuration/version identity and boundary capabilities.
 * The M1 decider ABI (lvmps/decider_cic_v1 -> const lv_decider *) and the
 * fixed-point judge interface (kernel/judge.h) are unchanged.
 *
 * No CIC (lz2_*) type, handle, pointer or error code appears in any public
 * header or in any public value. The CIC adapter translates at its boundary;
 * model bytes are the canonical lv-MPS representation (lvcic-model v1,
 * LVMPS_CIC_MODEL_CODEC_VERSION); CIC terms/arenas are temporary per-decision
 * state and are never persisted, cached or exposed.
 *
 * Symbols exported by kplug.decider_cic (resolved with
 * lvmps_plugin_loader_resolve after the plugin is ACTIVE):
 *   lvmps_decider_cic_v1()      -> const lv_decider *          (M1, unchanged)
 *   lvmps_decider_cic_ops_v1()  -> const lv_cic_decider_ops *  (M2, optional)
 * The ops view and the decider view refer to the same plugin instance/config.
 * A plugin that does not export the M2 ops symbol is M1-compatible: only the
 * single-instance decider without pool/cache configuration exists, and M2
 * pool/cache observation is unavailable (not an error for M1 callers).
 *
 * CIC configuration and evidence identity:
 *   - LVMPS_CIC_ADAPTER_VERSION versions the lv-MPS adapter/front end;
 *     LVMPS_CIC_MODEL_CODEC_VERSION/ENCODING_VERSION version lvcic-model;
 *     LVMPS_CIC_CACHE_FORMAT_V1/LVMPS_CIC_CACHE_KEY_V1 version the verdict
 *     cache entry/key; LVMPS_CIC_EVIDENCE_VERSION is the value the decider
 *     reports in lv_verdict.evidence.version for LV_EVIDENCE_CIC judgements
 *     (M1 reported 1). It identifies the decider/adapter/CIC configuration
 *     that produced a verdict and MUST change whenever CIC commit, effective
 *     CIC build constants, adapter representation or decider semantics change;
 *     the type system binds this triple (kind/version/digest) into a compiled
 *     check view and revalidates against it.
 *   - get_config_info reports adapter/decider/codec/cache versions, the pinned
 *     CIC commit hash (FNV-1a 64 over the pinned commit string), the effective
 *     CIC build/config digest (FNV-1a 64 over the effective CIC constants such
 *     as LZ2_MAX_STRUCT_DEPTH, arena/table capacities and layout sizes), a
 *     combined config_digest over those canonical fields and the capability/
 *     boundary flags. All digests are non-zero, stable for an unchanged build
 *     and change when any covered input changes; FNV is traceability, not a
 *     security primitive.
 *   - CIC capability boundary (advertised, never overstated):
 *       IND / CONSTRUCT / CASE / LETIN        SUPPORTED (translated and judged)
 *       FIX                                   translated, judgement BOUNDARY:
 *                                             CIC has no WellFounded environment;
 *                                             a Fix obligation is never LEGAL
 *       indexed inductive positivity          BOUNDARY
 *       nested inductive positivity           BOUNDARY
 *     cap_flags advertises the constructs; boundary_flags advertises the
 *     limitations; the matching detail tokens
 *     LVMPS_CIC_DETAIL_FIX_WELLFOUNDED / INDEXED_POSITIVITY /
 *     NESTED_POSITIVITY are reported when such a model cannot be judged.
 *     A boundary/unsupported construct must never yield LEGAL: unsupported
 *     translation -> E_OUT_OF_SCOPE / MISSING_COVERAGE; translated but not
 *     decidable -> UNDECIDABLE / MISSING_COVERAGE (or BUDGET_* /
 *     DEPTH_EXCEEDED if the budget was exhausted first). This is a registered limitation,
 *     not a pass.
 *
 * Pool configuration (ops.configure):
 *   - configure may be called once, before the first decision on the
 *     instance. Defaults (M1-compatible, used when never configured):
 *     instances=1, queue_max=8, cache disabled, default workspace limits.
 *     Calling configure after the first decision returns LV_E_NOT_READY /
 *     LV_NOT_READY (detail LVMPS_CIC_DETAIL_CONFIGURE_ORDER); reconfiguration
 *     at runtime is not supported (CIC configuration that changes verdict
 *     semantics is a new build/program image, and old caches must not be
 *     reused).
 *   - instances: 1..LVMPS_CIC_MAX_INSTANCES independent CIC workspaces.
 *     A request takes one instance exclusively; concurrent requests wait in a
 *     bounded queue (queue_max 0 = no queue) or are rejected fail-closed.
 *   - limits: zeros select the defaults (term 1536, pool 16, theta 64);
 *     valid ranges 64..16384, 2..256, 4..128. Each instance owns an
 *     independent arena/pool/kernel/translation table; no handle, term or
 *     mutable CIC state is shared across instances, and nothing crosses
 *     threads except canonical model bytes and public verdicts.
 *   - instance health: each instance runs a fixed self-check at creation;
 *     an instance whose self-check or configuration identity fails is
 *     quarantined (stops taking new requests, drained) and counted; a
 *     quarantined instance never yields a verdict. If no healthy instance can
 *     accept a request, decide fails closed with LV_E_UNJUDGED /
 *     CHECKER_UNAVAILABLE (detail LVMPS_CIC_DETAIL_POOL_UNAVAILABLE), verdict
 *     UNDECIDABLE. Queue exhaustion fails closed with LV_E_POOL_FULL /
 *     CAPACITY (detail LVMPS_CIC_DETAIL_POOL_FULL), verdict UNDECIDABLE.
 *   - configure errors: invalid args/struct_size -> E_INTERNAL (cic.args);
 *     api_version mismatch -> E_TYPE_MISMATCH/ABI_INCOMPATIBLE (cic.args);
 *     out-of-range values -> E_TYPE_MISMATCH/MISSING_COVERAGE (cic.config);
 *     configure after a decision -> E_NOT_READY/NOT_READY
 *     (cic.configure_order); service not active -> E_NOT_READY/NOT_READY.
 *
 * Verdict cache (in-memory derived cache; M2):
 *   - Disabled by default / when cache.enabled == 0. When enabled, capacity
 *     is 1..LVMPS_CIC_MAX_CACHE_ENTRIES entries; eviction never changes a
 *     verdict, only whether a later request misses.
 *   - Key (LVMPS_CIC_CACHE_KEY_V1): canonical model bytes digest (FNV-1a 64)
 *     and byte-for-byte model comparison, model format/encoding/schema, view
 *     codec, operation-facts codec and facts digest, full judgement budget
 *     (steps, bytes, depth), judge kind, decider/adapter/CIC config identity
 *     (evidence version, cic_config_digest, config_digest) and cache format/
 *     key versions. A cache entry stores the verdict, reason, evidence digest,
 *     budget spent/kind and the full key identity. A lookup hits ONLY when the
 *     complete key matches and the entry validates; any mismatch is a miss/
 *     stale rejection and is recomputed. UNDECIDABLE (INC) results are cached
 *     only under the exact budget key; they are never treated as "permanently
 *     undecidable", and a different budget simply misses. A cache hit returns
 *     exactly the verdict evidence that a recomputation would produce for the
 *     same key; it never short-circuits type/checker binding, root, compiled
 *     check view or gate validation, and it never turns a non-LEGAL result
 *     into LEGAL.
 *   - Binding identity (type/checker/view_epoch) is NOT part of the CIC cache
 *     key: CIC judges the canonical model under a budget, and the type system
 *     layers type/checker binding, dependency closure, view_epoch and
 *     gate-version validation in its compiled check view (M2). A binding or
 *     view_epoch change causes type-side revalidation and a rejected/stale
 *     view (E_CONSTRAINT_CHANGED), not a CIC cache hit that bypasses the
 *     binding. A CIC config/decider change changes evidence.version/config
 *     digest, so old entries cannot hit; the type system detects the changed
 *     evidence triple on revalidation.
 *   - Cache corruption/inconsistency (defensive): an entry that fails key or
 *     format validation is rejected (stale_rejects/verify_failures), never
 *     used. Persistent cache storage, recovery, and cross-process cache
 *     verification belong to M6b; M2 provides only the in-memory cache and
 *     its observation/invalidation surface.
 *   - invalidate_cache scopes:
 *       ALL            clear every entry (matched = invalidated = entries)
 *       BY_MODEL_HASH  clear entries whose model content hash equals
 *                      filter.model_hash (non-zero required)
 *       BY_KEY_DIGEST  clear the entry whose key digest equals
 *                      filter.key_digest (non-zero required)
 *       BY_CONFIG      clear entries whose config identity differs from
 *                      the current config_digest (or all entries when
 *                      filter.config_digest is zero/current)
 *     Bad filter/args -> E_INTERNAL (cic.args); no match -> LV_OK with
 *     matched=0/invalidated=0. Invalidation never changes verdicts already
 *     returned; it only forces later requests to recompute.
 *
 * Observation/diagnostic detail tokens (stable, for independent probes):
 *   "cic.args", "cic.config", "cic.configure_order", "cic.pool_full",
 *   "cic.pool_unavailable", "cic.invalidated", "cic.fix_wellfounded",
 *   "cic.indexed_positivity", "cic.nested_positivity".
 * The closed error set (common.h) and lv_reason set are unchanged; M2 adds no
 * error/reason values.
 */
#ifndef LVMPS_KERNEL_CIC_H
#define LVMPS_KERNEL_CIC_H

#include <lvmps/common.h>
#include <lvmps/kernel/judge.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_CIC_API_VERSION 1u
#define LVMPS_DECIDER_CIC_OPS_SYMBOL "lvmps_decider_cic_ops_v1"
#define LVMPS_CIC_ADAPTER_VERSION 1u
#define LVMPS_CIC_MODEL_CODEC_VERSION 1u
#define LVMPS_CIC_MODEL_ENCODING_VERSION 1u
#define LVMPS_CIC_MODEL_SCHEMA_VERSION 1u
#define LVMPS_CIC_CACHE_FORMAT_V1 1u
#define LVMPS_CIC_CACHE_KEY_V1 1u
#define LVMPS_CIC_EVIDENCE_VERSION 2u

#define LVMPS_CIC_MAX_INSTANCES 8u
#define LVMPS_CIC_DEFAULT_INSTANCES 1u
#define LVMPS_CIC_DEFAULT_QUEUE 8u
#define LVMPS_CIC_MAX_QUEUE 64u
#define LVMPS_CIC_MAX_CACHE_ENTRIES 64u

#define LVMPS_CIC_TERM_CAP_MIN 64u
#define LVMPS_CIC_TERM_CAP_MAX 16384u
#define LVMPS_CIC_TERM_CAP_DEFAULT 1536u
#define LVMPS_CIC_POOL_CAP_MIN 2u
#define LVMPS_CIC_POOL_CAP_MAX 256u
#define LVMPS_CIC_POOL_CAP_DEFAULT 16u
#define LVMPS_CIC_THETA_CAP_MIN 4u
#define LVMPS_CIC_THETA_CAP_MAX 128u
#define LVMPS_CIC_THETA_CAP_DEFAULT 64u

/* Capability and boundary flags (see the header comment). */
enum {
    LV_CIC_CAP_IND = 1u << 0,
    LV_CIC_CAP_CONSTRUCT = 1u << 1,
    LV_CIC_CAP_CASE = 1u << 2,
    LV_CIC_CAP_LETIN = 1u << 3,
    LV_CIC_CAP_FIX_TRANSLATE = 1u << 4,
    LV_CIC_CAP_RESERVED_MASK = ~0x1Fu
};

enum {
    LV_CIC_BOUNDARY_FIX_WELLFOUNDED = 1u << 0,
    LV_CIC_BOUNDARY_INDEXED_POSITIVITY = 1u << 1,
    LV_CIC_BOUNDARY_NESTED_POSITIVITY = 1u << 2,
    LV_CIC_BOUNDARY_RESERVED_MASK = ~0x7u
};

#define LVMPS_CIC_DETAIL_FIX_WELLFOUNDED "cic.fix_wellfounded"
#define LVMPS_CIC_DETAIL_INDEXED_POSITIVITY "cic.indexed_positivity"
#define LVMPS_CIC_DETAIL_NESTED_POSITIVITY "cic.nested_positivity"

/* Per-instance CIC workspace bounds; zero selects the default value. */
typedef struct lv_cic_pool_limits {
    uint32_t term_cap;  /* 64..16384, 0 = 1536 */
    uint32_t pool_cap;  /* 2..256, 0 = 16 */
    uint32_t theta_cap; /* 4..128, 0 = 64 */
    uint32_t reserved;  /* must be 0 */
} lv_cic_pool_limits;

/* Pool configuration. instances 1..LVMPS_CIC_MAX_INSTANCES; queue_max
 * 0..LVMPS_CIC_MAX_QUEUE (0 = no queue); limits zero fields = defaults; flags
 * and reserved must be 0. */
typedef struct lv_cic_pool_config {
    uint32_t instances;
    uint32_t queue_max;
    lv_cic_pool_limits limits;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
} lv_cic_pool_config;

/* Cache configuration. enabled must be 0 or 1; capacity 0..MAX (when enabled
 * capacity must be >= 1); flags/reserved must be 0. */
typedef struct lv_cic_cache_config {
    uint32_t enabled;
    uint32_t capacity;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
} lv_cic_cache_config;

/* Runtime configuration delivered to ops.configure. api_version must equal
 * LVMPS_CIC_API_VERSION and struct_size sizeof(lv_cic_runtime_config); flags
 * and reserved must be 0. */
typedef struct lv_cic_runtime_config {
    uint32_t api_version; /* LVMPS_CIC_API_VERSION */
    uint32_t struct_size;
    lv_cic_pool_config pool;
    lv_cic_cache_config cache;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
} lv_cic_runtime_config;

/* Configuration/version identity. All digests non-zero. max_limits reports the
 * implementation maxima (a requested value above a maximum is rejected). */
typedef struct lv_cic_config_info {
    uint32_t struct_size;
    uint32_t adapter_version;        /* LVMPS_CIC_ADAPTER_VERSION */
    uint32_t decider_version;        /* evidence.version of this build */
    uint32_t model_codec_version;    /* LVMPS_CIC_MODEL_CODEC_VERSION */
    uint32_t model_encoding_version; /* LVMPS_CIC_MODEL_ENCODING_VERSION */
    uint32_t model_schema_version;   /* LVMPS_CIC_MODEL_SCHEMA_VERSION */
    uint32_t cache_format;           /* LVMPS_CIC_CACHE_FORMAT_V1 */
    uint32_t cache_key_version;      /* LVMPS_CIC_CACHE_KEY_V1 */
    uint32_t evidence_version;       /* LVMPS_CIC_EVIDENCE_VERSION */
    uint32_t capabilities;           /* LV_CIC_CAP_* */
    uint32_t boundaries;             /* LV_CIC_BOUNDARY_* */
    uint32_t max_instances;
    uint32_t max_queue;
    uint32_t max_cache_entries;
    uint32_t max_model_bytes;
    uint32_t reserved;
    uint64_t cic_commit_hash;
    uint64_t cic_config_digest;
    uint64_t config_digest;
    lv_cic_pool_limits max_limits;
} lv_cic_config_info;

typedef struct lv_cic_pool_stats {
    uint32_t struct_size;
    uint32_t instance_count;
    uint32_t busy;
    uint32_t waiting;
    uint32_t queue_depth;
    uint32_t queue_peak;
    uint32_t queue_max;
    uint32_t reserved;
    uint64_t queue_rejected;
    uint64_t drift_checks;
    uint64_t drift_failures;
    uint64_t self_checks;
    uint64_t decisions;
    uint64_t completed;
    uint64_t failed;
    uint64_t quarantined;
    uint64_t replaced;
} lv_cic_pool_stats;

typedef struct lv_cic_cache_stats {
    uint32_t struct_size;
    uint32_t capacity;
    uint32_t entries;
    uint32_t stale_rejects;
    uint32_t verify_failures;
    uint32_t reserved;
    uint64_t hits;
    uint64_t misses;
    uint64_t stores;
    uint64_t evictions;
    uint64_t invalidations;
    uint64_t inc_entries;
    uint64_t last_key_digest;
} lv_cic_cache_stats;

enum {
    LV_CIC_CACHE_INVALIDATE_ALL = 0,
    LV_CIC_CACHE_INVALIDATE_BY_MODEL_HASH = 1,
    LV_CIC_CACHE_INVALIDATE_BY_KEY_DIGEST = 2,
    LV_CIC_CACHE_INVALIDATE_BY_CONFIG = 3
};

typedef struct lv_cic_cache_filter {
    uint32_t struct_size;
    uint32_t scope;
    uint64_t model_hash;    /* BY_MODEL_HASH */
    uint64_t key_digest;    /* BY_KEY_DIGEST */
    uint64_t config_digest; /* BY_CONFIG: 0/current = entries not matching current */
    uint32_t flags;         /* must be 0 */
    uint32_t reserved;
} lv_cic_cache_filter;

typedef struct lv_cic_invalidate_result {
    uint32_t struct_size;
    uint32_t flags; /* 0 */
    uint32_t matched;
    uint32_t invalidated;
    uint64_t remaining;
    uint64_t config_digest;
    uint64_t reserved;
} lv_cic_invalidate_result;

/* CIC runtime ops (M2, optional plugin export lvmps_decider_cic_ops_v1). ctx is
 * plugin-private. These operations observe/configure; they never judge a
 * model themselves and never bypass the decider/judge path. */
typedef struct lv_cic_decider_ops {
    uint32_t api_version; /* LVMPS_CIC_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*get_config_info)(void *ctx, lv_cic_config_info *out,
                              lv_diag *diag);
    lv_err (*configure)(void *ctx, const lv_cic_runtime_config *cfg,
                        lv_diag *diag);
    lv_err (*get_pool_stats)(void *ctx, lv_cic_pool_stats *out,
                             lv_diag *diag);
    lv_err (*get_cache_stats)(void *ctx, lv_cic_cache_stats *out,
                              lv_diag *diag);
    lv_err (*invalidate_cache)(void *ctx, const lv_cic_cache_filter *filter,
                               lv_cic_invalidate_result *out, lv_diag *diag);
} lv_cic_decider_ops;

/* Entry symbol exported by kplug.decider_cic (M2). Optional for M1-compatible
 * plugins. */
typedef const lv_cic_decider_ops *(*lv_cic_decider_ops_entry_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_CIC_H */

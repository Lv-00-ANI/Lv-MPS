/* lv-MPS v1.11 (M2.2): CIC configuration/version identity and worker
 * self-check.
 *
 * Digests are FNV-1a 64 over canonical little-endian field encodings; they are
 * traceability/cache-key identities, not security primitives. The CIC commit
 * is the pinned owner-maintained revision (CIC-001); CIC build/config digest
 * covers the effective compile-time/structural constants of the read-only CIC
 * kernel. Nothing here writes to external/ or links CIC state across calls.
 */
#include "internal/cic/cic_internal.h"
#include "internal/cic/cic_runtime_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>

#include <stdint.h>
#include <string.h>

/* Pinned external CIC commit (CIC-001; read-only). Must change when the
 * kernel pin changes; evidence.version/config_digest then change with it. */
static const char k_cic_commit[] = "3f81a322b1881086e651fc4f9873e602d112b9a3";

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

static uint64_t non_zero_hash(const uint8_t *p, size_t n)
{
    uint64_t h = lvmps_fnv1a64(p, n);
    return h != 0u ? h : UINT64_C(1);
}

static uint64_t cic_config_digest_compute(void)
{
    uint8_t buf[128];
    size_t pos = 0u;
    uint32_t vals[16];
    size_t i;

    vals[0] = (uint32_t)LZ2_MAX_STRUCT_DEPTH;
    vals[1] = (uint32_t)LZ2_TABLE_ARENA_CAP;
    vals[2] = (uint32_t)LZ2_THETA_MAX_BYTES;
    vals[3] = (uint32_t)NE_MAX_DELTA;
    vals[4] = (uint32_t)LZ2_MAX_RPI_DEPTH;
    vals[5] = (uint32_t)NE_MAX_BINDINGS;
    vals[6] = (uint32_t)NE_MAX_APP_ARGS;
    vals[7] = (uint32_t)sizeof(lz2_term);
    vals[8] = (uint32_t)sizeof(struct lz2_tnode);
    vals[9] = (uint32_t)lz2_kernel_sizeof();
    vals[10] = (uint32_t)lz2_obj_pool_sizeof();
    vals[11] = (uint32_t)LZ2_ARENA_MIN(64);
    vals[12] = (uint32_t)LZ2_ARENA_MIN(1536);
    vals[13] = (uint32_t)LZ2_ARENA_MIN(16384);
    vals[14] = (uint32_t)LZ2_TABLE_MAX_BYTES;
    vals[15] = 0u;
    for (i = 0u; i < 16u; i++) {
        put_u32(buf + pos, vals[i]);
        pos += 4u;
    }
    return non_zero_hash(buf, pos);
}

static uint64_t config_digest_compute(const lv_cic_config_info *info)
{
    uint8_t buf[192];
    size_t pos = 0u;
    uint32_t head[18];
    uint32_t i;

    head[0] = info->adapter_version;
    head[1] = info->decider_version;
    head[2] = info->model_codec_version;
    head[3] = info->model_encoding_version;
    head[4] = info->model_schema_version;
    head[5] = info->cache_format;
    head[6] = info->cache_key_version;
    head[7] = info->evidence_version;
    head[8] = info->capabilities;
    head[9] = info->boundaries;
    head[10] = info->max_instances;
    head[11] = info->max_queue;
    head[12] = info->max_cache_entries;
    head[13] = info->max_model_bytes;
    head[14] = info->max_limits.term_cap;
    head[15] = info->max_limits.pool_cap;
    head[16] = info->max_limits.theta_cap;
    head[17] = info->max_limits.reserved;
    for (i = 0u; i < 18u; i++) {
        put_u32(buf + pos, head[i]);
        pos += 4u;
    }
    put_u64(buf + pos, info->cic_commit_hash);
    pos += 8u;
    put_u64(buf + pos, info->cic_config_digest);
    pos += 8u;
    return non_zero_hash(buf, pos);
}

lv_err lvcic_config_identity_compute(lv_cic_config_info *out)
{
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->adapter_version = LVMPS_CIC_ADAPTER_VERSION;
    out->decider_version = LVCIC_DECIDER_VERSION;
    out->model_codec_version = LVMPS_CIC_MODEL_CODEC_VERSION;
    out->model_encoding_version = LVMPS_CIC_MODEL_ENCODING_VERSION;
    out->model_schema_version = (uint32_t)LVMPS_TYPE_SCHEMA_VERSION;
    out->cache_format = LVMPS_CIC_CACHE_FORMAT_V1;
    out->cache_key_version = LVMPS_CIC_CACHE_KEY_V1;
    out->evidence_version = LVMPS_CIC_EVIDENCE_VERSION;
    out->capabilities = LV_CIC_CAP_IND | LV_CIC_CAP_CONSTRUCT | LV_CIC_CAP_CASE |
                        LV_CIC_CAP_LETIN | LV_CIC_CAP_FIX_TRANSLATE;
    out->boundaries = LV_CIC_BOUNDARY_FIX_WELLFOUNDED |
                      LV_CIC_BOUNDARY_INDEXED_POSITIVITY |
                      LV_CIC_BOUNDARY_NESTED_POSITIVITY;
    out->max_instances = LVMPS_CIC_MAX_INSTANCES;
    out->max_queue = LVMPS_CIC_MAX_QUEUE;
    out->max_cache_entries = LVMPS_CIC_MAX_CACHE_ENTRIES;
    out->max_model_bytes = LVCIC_MODEL_MAX_BYTES;
    out->max_limits.term_cap = LVMPS_CIC_TERM_CAP_MAX;
    out->max_limits.pool_cap = LVMPS_CIC_POOL_CAP_MAX;
    out->max_limits.theta_cap = LVMPS_CIC_THETA_CAP_MAX;
    out->max_limits.reserved = 0u;
    out->cic_commit_hash =
        non_zero_hash((const uint8_t *)k_cic_commit, sizeof(k_cic_commit) - 1u);
    out->cic_config_digest = cic_config_digest_compute();
    out->config_digest = config_digest_compute(out);
    return LV_OK;
}

uint64_t lvcic_config_digest_now(void)
{
    lv_cic_config_info info;

    if (lvcic_config_identity_compute(&info) != LV_OK) {
        return 0u;
    }
    return info.config_digest;
}

/* ------------------------------------------------------------ self-check */

static lv_err selfcheck_build_positive(lv_cic_model *m)
{
    uint32_t s0 = 0u, c0 = 0u, c1 = 0u;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "cic.selfcheck.positive", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &s0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &c0);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, s0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 1u, &c1);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, c0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    /* obligation p : P, with p := Const(1) */
    return lvcic_model_add_obligation(m, c0, c1, NULL);
}

static lv_err selfcheck_build_negative(lv_cic_model *m)
{
    uint32_t s0 = 0u, c0 = 0u, c1 = 0u, v0 = 0u, lam = 0u;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "cic.selfcheck.negative", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &s0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &c0);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, s0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 1u, &c1);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, c0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, c0, v0, &lam);
    if (rc != LV_OK) return rc;
    /* obligation (lam x:P. x) : P  => P -> P is not P => PROBLEM */
    return lvcic_model_add_obligation(m, c0, lam, NULL);
}

static lv_err selfcheck_once(lv_cic_decider *decider, const lv_cic_model *m,
                             lv_tri want)
{
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    lv_judge_request req;
    lv_verdict v;
    lv_err rc;

    rc = lvcic_model_encode(m, bytes, sizeof(bytes), &len);
    if (rc != LV_OK) {
        return rc;
    }
    memset(&req, 0, sizeof(req));
    req.judge_kind = decider->judge_kind;
    req.view_codec = LVCIC_MODEL_CODEC_VERSION;
    req.view.ptr = bytes;
    req.view.len = len;
    req.facts_codec = LVCIC_FACTS_CODEC_VERSION;
    req.facts.ptr = NULL;
    req.facts.len = 0u;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    req.budget.steps = 200000u;
    req.budget.bytes = 65536u;
    req.budget.depth = 128u;
    req.budget.flags = 0u;
    rc = decider->view.decide(decider->view.ctx, &req, &v);
    if (rc != LV_OK || v.status != LV_OK || v.verdict != want) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

lv_err lvcic_selfcheck_worker(lv_cic_decider *decider, uint64_t expected_digest)
{
    lv_cic_model pos;
    lv_cic_model neg;
    lv_cic_stats saved;
    lv_err rc;

    if (decider == NULL || decider->magic != LVCIC_DECIDER_MAGIC) {
        return LV_E_INTERNAL;
    }
    if (expected_digest == 0u || lvcic_config_digest_now() != expected_digest) {
        return LV_E_INTERNAL;
    }
    saved = decider->stats;
    rc = selfcheck_build_positive(&pos);
    if (rc == LV_OK) {
        rc = selfcheck_once(decider, &pos, LV_TRI_LEGAL);
    }
    if (rc == LV_OK) {
        rc = selfcheck_build_negative(&neg);
    }
    if (rc == LV_OK) {
        rc = selfcheck_once(decider, &neg, LV_TRI_PROBLEM);
    }
    decider->stats = saved;
    return rc;
}

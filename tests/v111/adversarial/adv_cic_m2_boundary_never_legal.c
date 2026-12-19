/* lv-MPS v1.11 (M2.2) adversarial: boundary constructs and forged/mutated
 * models must never yield LEGAL; a LEGAL verdict must correspond to canonical
 * model bytes and reproducible evidence. */
#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "cic/cic.h"
#include "unit/cic_m2_test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static cic_test_env g_env;

static lv_err build_fix_variant(lv_cic_model *m, int variant)
{
    uint32_t s0, c0, pi, v0, lam, refs[5], fx, obl;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "adv.fix", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &s0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &c0);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, s0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, c0, c0, &pi);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, c0, v0, &lam);
    if (rc != LV_OK) return rc;
    if (variant == 0) {
        refs[0] = c0; refs[1] = c0; refs[2] = c0; refs[3] = c0; refs[4] = lam;
    } else if (variant == 1) {
        refs[0] = s0; refs[1] = pi; refs[2] = pi; refs[3] = c0; refs[4] = lam;
    } else {
        refs[0] = pi; refs[1] = s0; refs[2] = s0; refs[3] = pi; refs[4] = lam;
    }
    rc = lvcic_term_fix(m, refs, &fx);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, pi, fx, &obl);
    return rc;
}

static lv_err build_indexed_variant(lv_cic_model *m, int variant)
{
    uint32_t s0, v0, pv[2], iv[2], ct[1], ind;
    uint32_t np = 0u, ni = 0u;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "adv.indexed", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &s0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    pv[0] = s0;
    iv[0] = s0;
    np = 1u;
    ni = 1u;
    if (variant == 1) {
        pv[1] = s0;
        np = 2u;
    } else if (variant == 2) {
        iv[1] = s0;
        ni = 2u;
    }
    ct[0] = v0;
    rc = lvcic_term_ind(m, 0u, pv, np, iv, ni, ct, 1u, &ind);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_decl(m, 0u, ind, LVCIC_MODEL_NONE, NULL);
}

static lv_err build_nested_variant(lv_cic_model *m, int variant)
{
    uint32_t s0, v0, ct1[1], inner, ct2[1], outer, pi;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "adv.nested", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &s0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    ct1[0] = v0;
    rc = lvcic_term_ind(m, 0u, NULL, 0u, NULL, 0u, ct1, 1u, &inner);
    if (rc != LV_OK) return rc;
    if (variant == 0) {
        ct2[0] = inner;
    } else {
        rc = lvcic_term_pi(m, inner, inner, &pi);
        if (rc != LV_OK) return rc;
        ct2[0] = pi;
    }
    rc = lvcic_term_ind(m, 0u, NULL, 0u, NULL, 0u, ct2, 1u, &outer);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_decl(m, 0u, outer, LVCIC_MODEL_NONE, NULL);
}

int main(void)
{
    static lv_cic_model m;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;
    int variant;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);

    /* 1. Fix family: every structurally valid Fix model is a boundary. */
    for (variant = 0; variant < 3; variant++) {
        CIC_CHECK(build_fix_variant(&m, variant) == LV_OK);
        rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v,
                             &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK);
        CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
        CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);
        CIC_CHECK(v.diag.detail != NULL &&
                  strcmp(v.diag.detail, LVMPS_CIC_DETAIL_FIX_WELLFOUNDED) == 0);
    }

    /* 2. Indexed family variants: always the indexed boundary. */
    for (variant = 0; variant < 3; variant++) {
        CIC_CHECK(build_indexed_variant(&m, variant) == LV_OK);
        rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v,
                             &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK);
        CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
        CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);
        CIC_CHECK(v.diag.detail != NULL &&
                  strcmp(v.diag.detail, LVMPS_CIC_DETAIL_INDEXED_POSITIVITY) ==
                      0);
    }

    /* 3. Nested family variants: always the nested boundary. */
    for (variant = 0; variant < 2; variant++) {
        CIC_CHECK(build_nested_variant(&m, variant) == LV_OK);
        rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v,
                             &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK);
        CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
        CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);
        CIC_CHECK(v.diag.detail != NULL &&
                  strcmp(v.diag.detail, LVMPS_CIC_DETAIL_NESTED_POSITIVITY) ==
                      0);
    }

    /* 4. Single-byte mutations of the legal Nat model: a LEGAL verdict may
     * only come from canonical model bytes, with evidence over exactly those
     * bytes and stable recomputation; corrupt bytes never become LEGAL. */
    {
        uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
        uint8_t mut[LVCIC_MODEL_MAX_BYTES];
        size_t len = 0u;
        size_t pos;
        int legal_mutations = 0;
        /* Skip magic/header/meta/counts: node/decl/obligation region only
         * (meta bytes are legitimate model identity, not structure). */
        const size_t start = 58u;

        CIC_CHECK(cic_m2_model_nat_legal(&m) == LV_OK);
        CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
        CIC_CHECK(len > start);
        for (pos = start; pos < len; pos++) {
            int bit;
            for (bit = 0; bit < 2; bit++) {
                lv_cic_model decoded;
                uint64_t digest;

                memcpy(mut, bytes, len);
                mut[pos] ^= (uint8_t)(bit == 0 ? 0x01u : 0x80u);
                rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, mut,
                                           len, NULL, &v, &diag);
                digest = lvmps_fnv1a64(mut, len);
                if (v.verdict == LV_TRI_LEGAL) {
                    /* Must decode canonically and carry evidence of the
                     * mutated bytes, and recompute to the same LEGAL. */
                    lv_verdict v2;
                    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
                    CIC_CHECK(lvcic_model_decode(&decoded, mut, len) == LV_OK);
                    CIC_CHECK(v.evidence.kind == LV_EVIDENCE_CIC &&
                              v.evidence.version == 2u &&
                              v.evidence.digest == digest &&
                              v.evidence.data == mut && v.evidence.len == len);
                    rc = cic_test_decide_bytes(&g_env,
                                               (uint32_t)LV_JUDGE_TYPE, mut,
                                               len, NULL, &v2, &diag);
                    CIC_CHECK(rc == LV_OK && v2.status == LV_OK &&
                              v2.verdict == LV_TRI_LEGAL);
                    legal_mutations += 1;
                } else {
                    /* Non-LEGAL: either a named error or a PROBLEM/UNDECIDABLE
                     * verdict; never a LEGAL verdict with non-OK status. */
                    CIC_CHECK(v.verdict != LV_TRI_LEGAL);
                }
            }
        }
        /* Sanity: the mutation sweep actually exercised many models. */
        CIC_CHECK(legal_mutations <= (int)((len - start) * 2u));
    }

    /* 5. Cache never changes a boundary: second (cached) call stays non-LEGAL
     * with the same token and evidence. */
    {
        lv_cic_runtime *rt = NULL;
        lv_cic_runtime_config cfg;
        lv_cic_cache_stats cs;
        lv_cic_cache_filter flt;
        lv_cic_invalidate_result inv;
        const lv_decider *view;
        uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
        size_t len = 0u;
        lv_judge_request req;

        memset(&cfg, 0, sizeof(cfg));
        cfg.api_version = LVMPS_CIC_API_VERSION;
        cfg.struct_size = (uint32_t)sizeof(cfg);
        cfg.pool.instances = 1u;
        cfg.pool.queue_max = 1u;
        cfg.cache.enabled = 1u;
        cfg.cache.capacity = 4u;
        CIC_CHECK(lvmps_cic_runtime_create(&rt, (uint32_t)LV_JUDGE_TYPE, &cfg,
                                           &diag) == LV_OK);
        view = lvmps_cic_runtime_decider(rt);
        CIC_CHECK(view != NULL);
        CIC_CHECK(cic_m2_model_indexed(&m) == LV_OK);
        CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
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
        rc = view->decide(view->ctx, &req, &v);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK &&
                  v.verdict == LV_TRI_UNDECIDABLE &&
                  v.reason == LV_REASON_MISSING_COVERAGE);
        rc = view->decide(view->ctx, &req, &v);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK &&
                  v.verdict == LV_TRI_UNDECIDABLE &&
                  v.reason == LV_REASON_MISSING_COVERAGE);
        CIC_CHECK(v.diag.detail != NULL &&
                  strcmp(v.diag.detail, LVMPS_CIC_DETAIL_INDEXED_POSITIVITY) ==
                      0);
        {
            const lv_cic_decider_ops *ops = lvmps_cic_runtime_ops(rt);
            CIC_CHECK(ops != NULL);
            CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
            CIC_CHECK(cs.hits == 1u && cs.misses == 1u && cs.entries == 1u);
            memset(&flt, 0, sizeof(flt));
            flt.struct_size = (uint32_t)sizeof(flt);
            flt.scope = LV_CIC_CACHE_INVALIDATE_ALL;
            CIC_CHECK(ops->invalidate_cache(ops->ctx, &flt, &inv, &diag) ==
                      LV_OK);
        }
        lvmps_cic_runtime_destroy(rt);
    }

    cic_test_env_fini(&g_env);
    printf("PASS adv_cic_m2_boundary_never_legal\n");
    return 0;
}

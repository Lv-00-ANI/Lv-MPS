/* lv-MPS v1.11 unit test: kplug.decider_cic end-to-end through the frozen
 * judge API (lvmps_judge_create/bind/decide). Covers three-state mapping,
 * budget/depth/byte limits, evidence, stats and fail-closed behaviour. */
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "cic/cic.h"
#include "unit/cic_test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static cic_test_env g_env;

static int expect_tri(const lv_verdict *v, lv_tri tri, const char *what)
{
    if (v->verdict != tri) {
        fprintf(stderr, "FAIL %s: verdict=%s expected=%s reason=%s\n", what,
                lvmps_tri_name(v->verdict), lvmps_tri_name(tri),
                lvmps_reason_name(v->reason));
        return 1;
    }
    return 0;
}

int main(void)
{
    static lv_cic_model m;
    lv_cic_model empty;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;
    lv_judge_budget budget;

    CIC_CHECK(cic_test_env_init(&g_env, 3u, NULL) == LV_OK);
    cic_test_budget(&budget);

    /* 1. Valid proof: (lam p:P. p) : P -> P => LEGAL, evidence = view bytes. */
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    { uint8_t bytes[LVCIC_MODEL_MAX_BYTES]; size_t len = 0u; uint64_t h;
      CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
      CIC_CHECK(lvcic_model_hash(&m, &h) == LV_OK);
      rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len,
                                 &budget, &v, &diag);
      CIC_CHECK(rc == LV_OK && v.status == LV_OK);
      CIC_CHECK(expect_tri(&v, LV_TRI_LEGAL, "id") == 0);
      CIC_CHECK(v.reason == LV_REASON_NONE);
      CIC_CHECK(v.evidence.kind == LV_EVIDENCE_CIC);
      CIC_CHECK(v.evidence.version == LVCIC_DECIDER_VERSION);
      CIC_CHECK(v.evidence.data == bytes && v.evidence.len == len);
      CIC_CHECK(v.evidence.digest == h && h == lvmps_fnv1a64(bytes, len));
      CIC_CHECK(v.diag.component != NULL &&
                strcmp(v.diag.component, "kplug.decider_cic") == 0);
      CIC_CHECK(v.diag.detail != NULL && v.diag.detail[0] != '\0');
      CIC_CHECK(diag.status == LV_OK && diag.reason == LV_REASON_NONE);
    }

    /* 2. Same model under the CONSTRAINT judge kind (bound second decider). */
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_CONSTRAINT, &m, &budget,
                         &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_LEGAL, "constraint id") == 0);

    /* 3. Minimal declaration-only model: TYPE LEGAL; CONSTRAINT needs an
     * obligation (no empty-loop pass). */
    CIC_CHECK(lvcic_model_build_minimal(&m, "base.memory", "none", "none") == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_LEGAL, "minimal type") == 0);
    CIC_CHECK(v.reason == LV_REASON_NONE);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_CONSTRAINT, &m, &budget,
                         &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "minimal constraint") == 0);
    CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);

    /* 4. Empty model: nothing to judge => UNDECIDABLE / MISSING_COVERAGE. */
    lvcic_model_reset(&empty);
    CIC_CHECK(lvcic_model_set_meta(&empty, "none", "none", "none") == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &empty, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "empty") == 0);
    CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);

    /* 5. Dependent product / universe example => LEGAL. */
    CIC_CHECK(cic_test_model_poly_id(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_LEGAL, "poly id") == 0);

    /* 6. LetIn zeta example => LEGAL. */
    CIC_CHECK(cic_test_model_letin(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_LEGAL, "letin") == 0);

    /* 7. Delta unfolding: transparent Q := P gives LEGAL; opaque Q gives
     * PROBLEM (NO), proving the environment hooks are wired and non-trivial. */
    CIC_CHECK(cic_test_model_q_to_p(&m, 1) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_LEGAL, "transparent Q") == 0);
    CIC_CHECK(cic_test_model_q_to_p(&m, 0) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_PROBLEM, "opaque Q") == 0);
    CIC_CHECK(v.reason == LV_REASON_TYPE_MISMATCH);

    /* 8. Wrong proof => PROBLEM; ill-formed declaration => PROBLEM. */
    CIC_CHECK(cic_test_model_problem(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_PROBLEM, "wrong proof") == 0);
    CIC_CHECK(v.reason == LV_REASON_TYPE_MISMATCH);
    CIC_CHECK(v.diag.status == LV_OK && v.diag.reason == LV_REASON_TYPE_MISMATCH);

    CIC_CHECK(cic_test_model_ill_formed_decl(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_PROBLEM, "ill-formed decl") == 0);
    CIC_CHECK(v.reason == LV_REASON_TYPE_MISMATCH);

    /* 9. Missing declaration => UNDECIDABLE / MISSING_COVERAGE (never LEGAL). */
    CIC_CHECK(cic_test_model_missing_const(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "missing const") == 0);
    CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);

    /* 10. Unsupported constructors (Fix, Ind) => UNDECIDABLE / MISSING_COVERAGE. */
    CIC_CHECK(cic_test_model_fix(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "fix") == 0);
    CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);
    CIC_CHECK(cic_test_model_ind(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "ind") == 0);
    CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);

    /* 11. Step budget: zero and one step are UNDECIDABLE/BUDGET_EXHAUSTED. */
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    budget = (lv_judge_budget){0u, 65536u, 128u, 0u};
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "steps=0") == 0);
    CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);
    CIC_CHECK(v.diag.budget_kind == LV_BUDGET_STEPS);

    budget = (lv_judge_budget){1u, 65536u, 128u, 0u};
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "steps=1") == 0);
    CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);
    CIC_CHECK(v.diag.budget_kind == LV_BUDGET_STEPS);

    /* 12. Depth budget: model depth 8 with depth=4 => UNDECIDABLE/DEPTH_EXCEEDED;
     * with depth=128 the same model is LEGAL. */
    CIC_CHECK(cic_test_model_deep(&m, 8u) == LV_OK);
    budget = (lv_judge_budget){200000u, 65536u, 4u, 0u};
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "depth budget") == 0);
    CIC_CHECK(v.reason == LV_REASON_DEPTH_EXCEEDED);
    CIC_CHECK(v.diag.budget_kind == LV_BUDGET_DEPTH);
    cic_test_budget(&budget);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_LEGAL, "deep legal") == 0);
    budget = (lv_judge_budget){200000u, 65536u, 0u, 0u};
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "depth=0") == 0);
    CIC_CHECK(v.reason == LV_REASON_DEPTH_EXCEEDED);

    /* 13. Byte budget: below workspace + view => UNDECIDABLE/BUDGET_EXHAUSTED;
     * exact minimum byte budget (with ample steps/depth) is accepted. */
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    {
        uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
        size_t len = 0u;
        lv_judge_budget minb;
        CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
        CIC_CHECK(lvmps_cic_decider_min_budget(&g_env.dec_type, len, &minb) == LV_OK);
        CIC_CHECK(minb.steps == 1u && minb.depth == 1u && minb.flags == 0u);
        CIC_CHECK(minb.bytes > len);
        budget = (lv_judge_budget){200000u, 1024u, 128u, 0u};
        rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len,
                                   &budget, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK);
        CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "bytes small") == 0);
        CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);
        CIC_CHECK(v.diag.budget_kind == LV_BUDGET_BYTES);

        budget = (lv_judge_budget){200000u, minb.bytes - 1u, 128u, 0u};
        rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len,
                                   &budget, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK);
        CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "bytes min-1") == 0);
        CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);

        budget = (lv_judge_budget){200000u, minb.bytes, 128u, 0u};
        rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len,
                                   &budget, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK);
        CIC_CHECK(expect_tri(&v, LV_TRI_LEGAL, "bytes min") == 0);
        budget = (lv_judge_budget){200000u, 0u, 128u, 0u};
        rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len,
                                   &budget, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK);
        CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "bytes=0") == 0);
        CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);
    }

    /* 14. Request/codec/version/facts failures (fail closed, no LEGAL). */
    {
        uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
        size_t len = 0u;
        lv_judge_request req;
        cic_test_budget(&budget);
        CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);

        memset(&req, 0, sizeof(req));
        req.judge_kind = (uint32_t)LV_JUDGE_TYPE;
        req.view_codec = 2u;
        req.view.ptr = bytes; req.view.len = len;
        req.facts_codec = 0u;
        req.mode = (uint32_t)LV_MODE_RESTRICTED;
        req.budget = budget;
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
        CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "bad view codec") == 0);
        CIC_CHECK(v.reason == LV_REASON_VERSION_MISMATCH);

        req.view_codec = LVCIC_MODEL_CODEC_VERSION;
        req.facts_codec = 7u;
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
        CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "bad facts codec") == 0);
        CIC_CHECK(v.reason == LV_REASON_VERSION_MISMATCH);

        req.facts_codec = LVCIC_FACTS_CODEC_VERSION;
        req.facts.ptr = bytes;
        req.facts.len = 4u;
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc == LV_E_OUT_OF_SCOPE && v.status == LV_E_OUT_OF_SCOPE);
        CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "facts non-empty") == 0);
        CIC_CHECK(v.reason == LV_REASON_OUT_OF_SCOPE);

        /* Truncated model bytes. */
        req.facts.ptr = NULL; req.facts.len = 0u;
        req.view.ptr = bytes; req.view.len = len - 1u;
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
        CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "truncated") == 0);
        CIC_CHECK(v.reason == LV_REASON_TYPE_MISMATCH);

        /* Non-canonical bytes (duplicate unreachable node). */
        {
            uint8_t nc[512];
            size_t nclen = cic_test_build_noncanonical_minimal(nc);
            req.view.ptr = nc; req.view.len = nclen;
            rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
            CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
            CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "noncanonical") == 0);
        }

        /* Empty view. */
        req.view.ptr = bytes; req.view.len = 0u;
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
        CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "empty view") == 0);

        /* Wrong judge kind passed directly to the TYPE decider callback. */
        memset(&req, 0, sizeof(req));
        req.judge_kind = (uint32_t)LV_JUDGE_CONSTRAINT;
        req.view_codec = LVCIC_MODEL_CODEC_VERSION;
        req.view.ptr = bytes; req.view.len = len;
        req.facts_codec = 0u;
        req.mode = (uint32_t)LV_MODE_RESTRICTED;
        req.budget = budget;
        rc = g_env.dec_type.view.decide(g_env.dec_type.view.ctx, &req, &v);
        CIC_CHECK(rc == LV_E_OUT_OF_SCOPE && v.status == LV_E_OUT_OF_SCOPE);
        CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "wrong kind direct") == 0);
        CIC_CHECK(v.reason == LV_REASON_OUT_OF_SCOPE);
    }

    /* 15. Judge with no decider bound => E_UNJUDGED / CHECKER_UNAVAILABLE. */
    {
        static cic_test_env plain;
        CIC_CHECK(cic_test_env_init(&plain, 0u, NULL) == LV_OK);
        CIC_CHECK(cic_test_model_id(&m) == LV_OK);
        rc = cic_test_decide(&plain, (uint32_t)LV_JUDGE_TYPE, &m, &budget, &v, &diag);
        CIC_CHECK(rc == LV_E_UNJUDGED && v.status == LV_E_UNJUDGED);
        CIC_CHECK(expect_tri(&v, LV_TRI_UNDECIDABLE, "no decider") == 0);
        CIC_CHECK(v.diag.reason == LV_REASON_CHECKER_UNAVAILABLE);
        cic_test_env_fini(&plain);
    }

    /* 16. Statistics: counts consistent and steps accounted. */
    {
        lv_cic_stats st;
        CIC_CHECK(lvmps_cic_decider_stats_get(&g_env.dec_type, &st) == LV_OK);
        CIC_CHECK(st.decisions > 0u);
        CIC_CHECK(st.legal + st.problem + st.undecidable == st.decisions);
        CIC_CHECK(st.errors > 0u);
        CIC_CHECK(st.decisions == st.legal + st.problem + st.undecidable);
        CIC_CHECK(st.steps_used > 0u);
        CIC_CHECK(st.obligations_checked > 0u);
        CIC_CHECK(st.declarations_checked > 0u);
        CIC_CHECK(st.workspace_resets > 0u);
        CIC_CHECK(st.last_model_depth >= 1u);
        CIC_CHECK(lvmps_cic_decider_stats_get(&g_env.dec_type, NULL) == LV_E_INTERNAL);
    }

    cic_test_env_fini(&g_env);
    printf("PASS cic_decider_test\n");
    return 0;
}

/* lv-MPS v1.11 adversarial test: can a forged/tampered model or request
 * obtain LEGAL without a valid CIC proof?
 *
 * Checks:
 *   - every single-byte mutation of the proof node and of the obligation
 *     references is rejected or non-LEGAL (no forged LEGAL);
 *   - every truncation is rejected;
 *   - malformed request fields fail closed;
 *   - aggregates with a PROBLEM and an UNDECIDABLE obligation are PROBLEM
 *     regardless of order (PROBLEM absorbs);
 *   - no cross-decision leakage of declarations/unfolding between models.
 *
 * Exit 0 = no counterexample found. */
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "cic/cic.h"
#include "unit/cic_test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static cic_test_env g_env;

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int uses_list(uint32_t kind, uint32_t slot)
{
    if (kind == LVCIC_KIND_IND)
        return slot < 3u;
    if (kind == LVCIC_KIND_CONSTRUCT || kind == LVCIC_KIND_CASE ||
        kind == LVCIC_KIND_FIX)
        return slot == 0u;
    return 0;
}

typedef struct layout {
    uint32_t decl_count, node_count, obl_count;
    size_t node_off[LVCIC_MODEL_MAX_TERMS];
    size_t decl_off;
    size_t obl_off;
    size_t end;
} layout;

static int parse_layout(const uint8_t *b, size_t len, layout *lo)
{
    size_t pos = 20u; /* magic + codec + schema + flags */
    uint32_t k, i, l;

    for (k = 0u; k < 3u; k++) {
        uint32_t slen;
        if (pos + 4u > len) return 0;
        slen = rd32(b + pos);
        pos += 4u + slen;
        if (pos > len) return 0;
    }
    if (pos + 12u > len) return 0;
    lo->decl_count = rd32(b + pos);
    lo->node_count = rd32(b + pos + 4u);
    lo->obl_count = rd32(b + pos + 8u);
    pos += 12u;
    if (lo->node_count > LVCIC_MODEL_MAX_TERMS) return 0;
    for (i = 0u; i < lo->node_count; i++) {
        uint32_t kind;
        if (pos + 32u > len) return 0;
        lo->node_off[i] = pos;
        kind = (uint32_t)b[pos];
        pos += 32u;
        for (l = 0u; l < 3u; l++) {
            if (uses_list(kind, l)) {
                uint32_t n = rd32(b + lo->node_off[i] + 20u + 4u * l);
                pos += (size_t)n * 4u;
                if (pos > len) return 0;
            }
        }
    }
    lo->decl_off = pos;
    pos += (size_t)lo->decl_count * 12u;
    lo->obl_off = pos;
    pos += (size_t)lo->obl_count * 8u;
    lo->end = pos;
    return (pos == len) ? 1 : 0;
}

/* Decide and demand "not LEGAL"; returns 0 on counterexample. */
static int must_not_be_legal(const uint8_t *b, size_t len, const char *what)
{
    lv_verdict v;
    lv_diag diag;
    lv_err rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, b, len,
                                      NULL, &v, &diag);
    if (v.verdict == LV_TRI_LEGAL) {
        fprintf(stderr, "COUNTEREXAMPLE: %s obtained LEGAL (rc=%u)\n", what, rc);
        return 0;
    }
    if (rc == LV_OK && (v.verdict != LV_TRI_PROBLEM &&
                        v.verdict != LV_TRI_UNDECIDABLE)) {
        fprintf(stderr, "bad verdict for %s\n", what);
        return 0;
    }
    if (rc != LV_OK) {
        if (v.status != rc || v.verdict != LV_TRI_UNDECIDABLE) {
            fprintf(stderr, "inconsistent error mapping for %s\n", what);
            return 0;
        }
    }
    /* Evidence must always describe the bytes actually judged (empty view:
     * no evidence bytes). */
    if (len == 0u) {
        if (v.evidence.kind != LV_EVIDENCE_NONE) {
            fprintf(stderr, "unexpected evidence for empty view (%s)\n", what);
            return 0;
        }
    } else if (v.evidence.kind != LV_EVIDENCE_CIC || v.evidence.len != len ||
               v.evidence.data != b ||
               v.evidence.digest != lvmps_fnv1a64(b, len)) {
        fprintf(stderr, "evidence mismatch for %s\n", what);
        return 0;
    }
    return 1;
}

int main(void)
{
    static lv_cic_model idm, trm, opm, aggm, agg2;
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    uint8_t work[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    layout lo;
    uint32_t proof_node, prop_node;
    size_t i;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);

    /* 1. Build the id model and parse the canonical layout. */
    CIC_CHECK(cic_test_model_id(&idm) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&idm, bytes, sizeof(bytes), &len) == LV_OK);
    CIC_CHECK(parse_layout(bytes, len, &lo));
    CIC_CHECK(lo.obl_count == 1u && lo.obl_off + 8u == lo.end);
    CIC_CHECK(lo.end == len);
    prop_node = rd32(bytes + lo.obl_off);
    proof_node = rd32(bytes + lo.obl_off + 4u);
    CIC_CHECK(prop_node < lo.node_count && proof_node < lo.node_count);
    CIC_CHECK(bytes[lo.node_off[proof_node]] == (uint8_t)LVCIC_KIND_LAM);

    /* Control: unmodified model is LEGAL. */
    {
        lv_verdict v;
        lv_diag diag;
        CIC_CHECK(cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes,
                                        len, NULL, &v, &diag) == LV_OK);
        CIC_CHECK(v.status == LV_OK && v.verdict == LV_TRI_LEGAL);
        CIC_CHECK(v.evidence.digest == lvmps_fnv1a64(bytes, len));
    }

    /* 2. Mutate every byte of the proof node (two bit patterns). No mutation
     * may obtain LEGAL: structural fields reject, changed term is no longer a
     * proof of P -> P. */
    {
        size_t pstart = lo.node_off[proof_node];
        size_t pend = (proof_node + 1u < lo.node_count)
                          ? lo.node_off[proof_node + 1u]
                          : lo.decl_off;
        CIC_CHECK(pstart < pend && pend <= len);
        for (i = pstart; i < pend; i++) {
            static const uint8_t masks[2] = {0x01u, 0x80u};
            uint32_t m;
            for (m = 0u; m < 2u; m++) {
                memcpy(work, bytes, len);
                work[i] ^= masks[m];
                if (!must_not_be_legal(work, len, "proof-node byte mutation")) {
                    return 1;
                }
            }
        }
    }

    /* 3. Mutate the obligation references (prop/proof node indices). */
    for (i = 0u; i < 8u; i++) {
        static const uint8_t masks[2] = {0x01u, 0x80u};
        uint32_t m;
        for (m = 0u; m < 2u; m++) {
            memcpy(work, bytes, len);
            work[lo.obl_off + i] ^= masks[m];
            if (!must_not_be_legal(work, len, "obligation ref mutation")) {
                return 1;
            }
        }
    }

    /* 4. Every truncation (including empty) must be rejected/non-LEGAL. */
    for (i = 0u; i < len; i++) {
        if (!must_not_be_legal(bytes, i, "truncated view")) {
            return 1;
        }
    }

    /* 5. Malformed request fields via the judge. */
    {
        lv_judge_request req;
        lv_verdict v;
        lv_diag diag;
        lv_err rc;

        memset(&req, 0, sizeof(req));
        req.judge_kind = (uint32_t)LV_JUDGE_TYPE;
        req.view_codec = LVCIC_MODEL_CODEC_VERSION;
        req.view.ptr = bytes;
        req.view.len = len;
        req.facts_codec = LVCIC_FACTS_CODEC_VERSION;
        req.mode = (uint32_t)LV_MODE_RESTRICTED;
        cic_test_budget(&req.budget);

        req.reserved = 1u;
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc != LV_OK && v.verdict != LV_TRI_LEGAL);
        req.reserved = 0u;

        req.mode = 7u;
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc != LV_OK && v.verdict != LV_TRI_LEGAL);
        req.mode = (uint32_t)LV_MODE_RESTRICTED;

        req.view.ptr = NULL;
        req.view.len = len;
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc != LV_OK && v.verdict != LV_TRI_LEGAL);
        req.view.ptr = bytes;

        req.view.len = (size_t)LVCIC_MODEL_MAX_BYTES + 1u;
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc == LV_E_ARENA_FULL && v.status == LV_E_ARENA_FULL);
        CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE &&
                  v.reason == LV_REASON_CAPACITY);
        req.view.len = len;

        req.budget.depth = 1u; /* model depth 2 */
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.verdict == LV_TRI_UNDECIDABLE &&
                  v.reason == LV_REASON_DEPTH_EXCEEDED);
        req.budget.depth = 128u;

        req.budget.steps = 0u;
        rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.verdict == LV_TRI_UNDECIDABLE &&
                  v.reason == LV_REASON_BUDGET_EXHAUSTED);
        req.budget.steps = 200000u;

        /* Direct callback with malformed reserved field is not relied on:
         * judge is the only entry; but a direct NULL request must not crash. */
        rc = g_env.dec_type.view.decide(g_env.dec_type.view.ctx, NULL, &v);
        CIC_CHECK(rc == LV_E_INTERNAL && v.verdict == LV_TRI_UNDECIDABLE);
    }

    /* 6. Aggregate: PROBLEM absorbs UNDECIDABLE in either obligation order. */
    {
        uint32_t sort0, cstr, pi_pp, pi_p2, v0, lam, unk, unk_lam, p1, p2;

        /* Build model: P:Sort0; obligation A = missing const (UNDECIDABLE);
         * obligation B = wrong proof (PROBLEM). */
        for (int variant = 0; variant < 2; variant++) {
            lv_cic_model *am = variant == 0 ? &aggm : &agg2;
            lv_verdict v;
            lv_diag diag;

            lvcic_model_reset(am);
            CIC_CHECK(lvcic_model_set_meta(am, "test.agg", "none", "none") == LV_OK);
            CIC_CHECK(lvcic_term_sort(am, 0u, &sort0) == LV_OK);
            CIC_CHECK(lvcic_term_const(am, 0u, &cstr) == LV_OK);
            CIC_CHECK(lvcic_model_add_decl(am, 0u, sort0, LVCIC_MODEL_NONE, NULL) == LV_OK);
            CIC_CHECK(lvcic_term_pi(am, cstr, cstr, &pi_pp) == LV_OK);
            CIC_CHECK(lvcic_term_pi(am, cstr, pi_pp, &pi_p2) == LV_OK);
            CIC_CHECK(lvcic_term_var(am, 0u, &v0) == LV_OK);
            CIC_CHECK(lvcic_term_lam(am, cstr, v0, &lam) == LV_OK);
            CIC_CHECK(lvcic_term_const(am, 7u, &unk) == LV_OK);
            CIC_CHECK(lvcic_term_lam(am, unk, v0, &unk_lam) == LV_OK);
            if (variant == 0) {
                CIC_CHECK(lvcic_model_add_obligation(am, unk, unk_lam, &p1) == LV_OK);
                CIC_CHECK(lvcic_model_add_obligation(am, pi_p2, lam, &p2) == LV_OK);
            } else {
                CIC_CHECK(lvcic_model_add_obligation(am, pi_p2, lam, &p1) == LV_OK);
                CIC_CHECK(lvcic_model_add_obligation(am, unk, unk_lam, &p2) == LV_OK);
            }
            CIC_CHECK(cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, am, NULL,
                                      &v, &diag) == LV_OK);
            CIC_CHECK(v.status == LV_OK && v.verdict == LV_TRI_PROBLEM);
            CIC_CHECK(v.reason == LV_REASON_TYPE_MISMATCH);
        }
    }

    /* 7. No cross-decision leakage: transparent Q:=P (LEGAL), then opaque
     * Q:=P (PROBLEM), then transparent again (LEGAL). */
    {
        lv_verdict v;
        lv_diag diag;
        CIC_CHECK(cic_test_model_q_to_p(&trm, 1) == LV_OK);
        CIC_CHECK(cic_test_model_q_to_p(&opm, 0) == LV_OK);
        CIC_CHECK(cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &trm, NULL,
                                  &v, &diag) == LV_OK);
        CIC_CHECK(v.verdict == LV_TRI_LEGAL);
        CIC_CHECK(cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &opm, NULL,
                                  &v, &diag) == LV_OK);
        CIC_CHECK(v.verdict == LV_TRI_PROBLEM);
        CIC_CHECK(cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &trm, NULL,
                                  &v, &diag) == LV_OK);
        CIC_CHECK(v.verdict == LV_TRI_LEGAL);
    }

    cic_test_env_fini(&g_env);
    printf("PASS adv_cic_forged_verdict\n");
    return 0;
}

/* lv-MPS v1.11 tests: shared helpers for CIC adapter tests (implementation side).
 *
 * Not a public contract. Builds lvcic-model examples and drives the decider
 * through the frozen judge API (lvmps_judge_*); only the module header
 * src/v111/cic/cic.h is used here (no CIC/lz2 types).
 */
#ifndef LVMPS_CIC_TEST_UTIL_H
#define LVMPS_CIC_TEST_UTIL_H

#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "cic/cic.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CIC_TEST_BUDGET_STEPS 200000u
#define CIC_TEST_BUDGET_BYTES 65536u
#define CIC_TEST_BUDGET_DEPTH 128u

#define CIC_CHECK(cond)                                                       \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__,  \
                    #cond);                                                   \
            return 1;                                                         \
        }                                                                     \
    } while (0)

/* Negative-test protocol: emit the single result line and exit with the
 * declared rejection code (1). Only a normal exit with this line counts. */
#define CIC_NEG_RESULT(token)                                                 \
    do {                                                                      \
        printf("LVMPS-NEG-RESULT exit=1 reason=%s side_effect=0\n", token);  \
        return 1;                                                             \
    } while (0)

typedef struct cic_test_env {
    unsigned char ws_type[65536] __attribute__((aligned(16)));
    unsigned char ws_constraint[65536] __attribute__((aligned(16)));
    lv_cic_decider dec_type;
    lv_cic_decider dec_constraint;
    unsigned char arena_mem[16384] __attribute__((aligned(64)));
    lv_arena *arena;
    lv_judge *judge;
    uint32_t kind_mask;
    int inited;
} cic_test_env;

static inline void cic_test_budget(lv_judge_budget *b)
{
    b->steps = CIC_TEST_BUDGET_STEPS;
    b->bytes = CIC_TEST_BUDGET_BYTES;
    b->depth = CIC_TEST_BUDGET_DEPTH;
    b->flags = 0u;
}

static inline lv_err cic_test_env_init(cic_test_env *env, uint32_t kind_mask,
                                       const lv_cic_limits *limits_in)
{
    lv_err rc;
    lv_diag diag;
    lv_cic_decider_config cfg;

    memset(env, 0, sizeof(*env));
    env->kind_mask = kind_mask;
    rc = lvmps_arena_create(env->arena_mem, sizeof(env->arena_mem),
                            &env->arena);
    if (rc != LV_OK) {
        return rc;
    }
    rc = lvmps_judge_create(env->arena, &env->judge);
    if (rc != LV_OK) {
        return rc;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.api_version = LVCIC_DECIDER_API_VERSION;
    cfg.judge_kind = (uint32_t)LV_JUDGE_TYPE;
    if (limits_in != NULL) {
        cfg.limits = *limits_in;
    } else {
        lvcic_limits_default(&cfg.limits);
    }
    if ((kind_mask & 1u) != 0u) {
        cfg.workspace = env->ws_type;
        cfg.workspace_bytes = sizeof(env->ws_type);
        rc = lvmps_cic_decider_init(&env->dec_type, &cfg, &diag);
        if (rc != LV_OK) {
            return rc;
        }
        rc = lvmps_judge_bind(env->judge, lvmps_cic_decider_view(&env->dec_type),
                              &diag);
        if (rc != LV_OK) {
            lvmps_cic_decider_fini(&env->dec_type);
            return rc;
        }
    }
    if ((kind_mask & 2u) != 0u) {
        cfg.judge_kind = (uint32_t)LV_JUDGE_CONSTRAINT;
        cfg.workspace = env->ws_constraint;
        cfg.workspace_bytes = sizeof(env->ws_constraint);
        rc = lvmps_cic_decider_init(&env->dec_constraint, &cfg, &diag);
        if (rc != LV_OK) {
            return rc;
        }
        rc = lvmps_judge_bind(env->judge,
                              lvmps_cic_decider_view(&env->dec_constraint),
                              &diag);
        if (rc != LV_OK) {
            lvmps_cic_decider_fini(&env->dec_constraint);
            return rc;
        }
    }
    env->inited = 1;
    return LV_OK;
}

static inline void cic_test_env_fini(cic_test_env *env)
{
    if (env->inited == 0) {
        return;
    }
    lvmps_cic_decider_fini(&env->dec_type);
    lvmps_cic_decider_fini(&env->dec_constraint);
    env->inited = 0;
}

static inline lv_err cic_test_decide_bytes(cic_test_env *env, uint32_t kind,
                                           const uint8_t *bytes, size_t len,
                                           const lv_judge_budget *budget,
                                           lv_verdict *verdict, lv_diag *diag)
{
    lv_judge_request req;

    memset(&req, 0, sizeof(req));
    req.judge_kind = kind;
    req.view_codec = LVCIC_MODEL_CODEC_VERSION;
    req.view.ptr = bytes;
    req.view.len = len;
    req.facts_codec = LVCIC_FACTS_CODEC_VERSION;
    req.facts.ptr = NULL;
    req.facts.len = 0u;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    if (budget != NULL) {
        req.budget = *budget;
    } else {
        cic_test_budget(&req.budget);
    }
    return lvmps_judge_decide(env->judge, &req, verdict, diag);
}

static inline lv_err cic_test_decide(cic_test_env *env, uint32_t kind,
                                     const lv_cic_model *model,
                                     const lv_judge_budget *budget,
                                     lv_verdict *verdict, lv_diag *diag)
{
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    lv_err rc;

    rc = lvcic_model_encode(model, bytes, sizeof(bytes), &len);
    if (rc != LV_OK) {
        return rc;
    }
    return cic_test_decide_bytes(env, kind, bytes, len, budget, verdict, diag);
}

/* ------------------------------------------------------------ model builders */

/* Decl 0: opaque P : Sort 0. Obligation: (lam p:P. p) : P -> P  => LEGAL. */
static inline lv_err cic_test_model_id(lv_cic_model *m)
{
    uint32_t sort0, cstr, pi_pp, v0, lam, obl;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.id", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &sort0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &cstr);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, cstr, cstr, &pi_pp);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, cstr, v0, &lam);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, pi_pp, lam, &obl);
    return rc;
}

/* Same declarations; proof of P->P checked against P->(P->P) => PROBLEM. */
static inline lv_err cic_test_model_problem(lv_cic_model *m)
{
    uint32_t sort0, cstr, pi_pp, pi_p_p, v0, lam, obl;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.problem", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &sort0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &cstr);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, cstr, cstr, &pi_pp);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, cstr, pi_pp, &pi_p_p);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, cstr, v0, &lam);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, pi_p_p, lam, &obl);
    return rc;
}

/* Decl 0: P : Sort 0 opaque. Decl 1: Q := P (body Const P), transparent per flag.
 * Obligation: (lam q:Q. q) : Q -> P. Transparent => LEGAL, opaque => PROBLEM. */
static inline lv_err cic_test_model_q_to_p(lv_cic_model *m, int transparent)
{
    uint32_t sort0, cstrP, cstrQ, q_to_p, v0, lam, obl;
    uint32_t flags = LVCIC_DECL_HAS_BODY |
                     (transparent ? (uint32_t)LVCIC_DECL_TRANSPARENT : 0u);
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.q_to_p", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &sort0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &cstrP);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, flags, sort0, cstrP, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 1u, &cstrQ);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, cstrQ, cstrP, &q_to_p);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, cstrQ, v0, &lam);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, q_to_p, lam, &obl);
    return rc;
}

/* Declaration with a free variable type (Var 0): ill-formed model => PROBLEM. */
static inline lv_err cic_test_model_ill_formed_decl(lv_cic_model *m)
{
    uint32_t v0;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.ill_decl", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, v0, LVCIC_MODEL_NONE, NULL);
    return rc;
}

/* Obligation references an undeclared constant (decl index 7): CIC env MISSING
 * => BAD_REF => UNDECIDABLE / MISSING_COVERAGE. */
static inline lv_err cic_test_model_missing_const(lv_cic_model *m)
{
    uint32_t sort0, unk, v0, lam, obl;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.missing", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &sort0);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 7u, &unk);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, unk, v0, &lam);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, unk, lam, &obl);
    return rc;
}

/* Fix node in the proof: encoded/hashed, but translation v1 rejects it
 * => UNDECIDABLE / MISSING_COVERAGE. */
static inline lv_err cic_test_model_fix(lv_cic_model *m)
{
    uint32_t sort0, cstr, pi_pp, v0, lam, fix, refs[5], obl;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.fix", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &sort0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &cstr);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, cstr, cstr, &pi_pp);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, cstr, v0, &lam);
    if (rc != LV_OK) return rc;
    refs[0] = cstr;
    refs[1] = cstr;
    refs[2] = cstr;
    refs[3] = cstr;
    refs[4] = lam;
    rc = lvcic_term_fix(m, refs, &fix);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, pi_pp, fix, &obl);
    return rc;
}

/* Non-recursive inductive node (ctor table = [Var self]): encoded, but
 * translation v1 rejects inductive constructors => UNDECIDABLE. */
static inline lv_err cic_test_model_ind(lv_cic_model *m)
{
    uint32_t sort0, v0, ctors[1], ind, obl;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.ind", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &sort0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    ctors[0] = v0;
    rc = lvcic_term_ind(m, 0u, NULL, 0u, NULL, 0u, ctors, 1u, &ind);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, ind, ind, &obl);
    (void)sort0;
    return rc;
}

/* Polymorphic identity: (lam A:Type0. lam x:A. x) : Pi A:Type0. Pi x:A. A.
 * No declarations; exercises universes and dependent products => LEGAL. */
static inline lv_err cic_test_model_poly_id(lv_cic_model *m)
{
    uint32_t ty0, vA, vx, pi_xA, pty, lam_in, lam_out, obl;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.poly", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 1u, &ty0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &vA);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 1u, &vx);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, vA, vx, &pi_xA);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, ty0, pi_xA, &pty);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &vA);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, vA, vA, &lam_in);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, ty0, lam_in, &lam_out);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, pty, lam_out, &obl);
    return rc;
}

/* LetIn: P : Sort 0, p : P (both opaque); let x:P := p in x : P => LEGAL. */
static inline lv_err cic_test_model_letin(lv_cic_model *m)
{
    uint32_t sort0, cstrP, cstrp, v0, letx, obl;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.letin", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &sort0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &cstrP);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &cstrP);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, cstrP, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 1u, &cstrp);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_letin(m, cstrP, cstrp, v0, &letx);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, cstrP, letx, &obl);
    return rc;
}

/* Deep model: decl 0 P : Sort 0; decl 1 D : <nested Pi chain of height
 * build_depth>; obligation (lam p:P. p) : P -> P. */
static inline lv_err cic_test_model_deep(lv_cic_model *m, uint32_t build_depth)
{
    uint32_t sort0, prop_type, i, cstr, pi_pp, v0, lam, obl;
    lv_err rc;

    if (build_depth < 2u) {
        build_depth = 2u;
    }
    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.deep", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &sort0);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &prop_type);
    if (rc != LV_OK) return rc;
    for (i = 1u; i < build_depth; i++) {
        uint32_t pi = 0u;
        rc = lvcic_term_pi(m, prop_type, prop_type, &pi);
        if (rc != LV_OK) return rc;
        prop_type = pi;
    }
    rc = lvcic_model_add_decl(m, 0u, prop_type, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &cstr);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, cstr, cstr, &pi_pp);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, cstr, v0, &lam);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, pi_pp, lam, &obl);
    return rc;
}

/* Many-term model for arena/term capacity tests: decl 0 P:Sort0, decl 1 p:P;
 * proof = ((lam x:P. x) p) applied app_count times; property P. Needs
 * ~app_count + 8 terms. */
static inline lv_err cic_test_model_many_terms(lv_cic_model *m,
                                               uint32_t app_count)
{
    uint32_t sort0, cstrP, cstrp, v0, id_lam, expr, i, obl;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "test.many", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &sort0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &cstrP);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &cstrP);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, cstrP, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 0u, &cstrP);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, cstrP, v0, &id_lam);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_const(m, 1u, &cstrp);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_app(m, id_lam, cstrp, &expr);
    if (rc != LV_OK) return rc;
    for (i = 1u; i < app_count; i++) {
        uint32_t next = 0u;
        rc = lvcic_term_app(m, expr, cstrp, &next);
        if (rc != LV_OK) return rc;
        expr = next;
    }
    rc = lvcic_model_add_obligation(m, cstrP, expr, &obl);
    return rc;
}

/* Minimal non-canonical model bytes: same semantics as
 * lvcic_model_build_minimal ("P : Sort 0") but with a duplicated unreachable
 * Sort0 node (node_count=2), which a canonical encoder never emits. */
static inline void cic_test_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline size_t cic_test_build_noncanonical_minimal(uint8_t *out)
{
    size_t pos = 0u;
    static const uint8_t magic[8] = {'L', 'V', 'C', 'I', 'C', 'M', 'O', 'D'};
    static const char scope[] = "t";
    static const char abs_s[] = "n";
    static const char res[] = "n";

    memcpy(out + pos, magic, 8u);
    pos += 8u;
    cic_test_put32(out + pos, LVCIC_MODEL_CODEC_VERSION);
    pos += 4u;
    cic_test_put32(out + pos, 1u); /* LVMPS_TYPE_SCHEMA_VERSION */
    pos += 4u;
    cic_test_put32(out + pos, 0u);
    pos += 4u;
    cic_test_put32(out + pos, (uint32_t)strlen(scope));
    pos += 4u;
    memcpy(out + pos, scope, strlen(scope));
    pos += strlen(scope);
    cic_test_put32(out + pos, (uint32_t)strlen(abs_s));
    pos += 4u;
    memcpy(out + pos, abs_s, strlen(abs_s));
    pos += strlen(abs_s);
    cic_test_put32(out + pos, (uint32_t)strlen(res));
    pos += 4u;
    memcpy(out + pos, res, strlen(res));
    pos += strlen(res);
    cic_test_put32(out + pos, 1u); /* decl_count */
    pos += 4u;
    cic_test_put32(out + pos, 2u); /* node_count: duplicate Sort0 nodes */
    pos += 4u;
    cic_test_put32(out + pos, 0u); /* obligation_count */
    pos += 4u;
    memset(out + pos, 0, 32u);
    out[pos] = (uint8_t)LVCIC_KIND_SORT;
    pos += 32u;
    memset(out + pos, 0, 32u);
    out[pos] = (uint8_t)LVCIC_KIND_SORT;
    pos += 32u;
    cic_test_put32(out + pos, 0u); /* decl flags */
    pos += 4u;
    cic_test_put32(out + pos, 0u); /* decl type -> node 0 */
    pos += 4u;
    cic_test_put32(out + pos, LVCIC_MODEL_NONE);
    pos += 4u;
    return pos;
}

#endif /* LVMPS_CIC_TEST_UTIL_H */

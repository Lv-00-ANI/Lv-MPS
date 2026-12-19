/* lv-MPS v1.11 (M2.2) unit test: IND / CONSTRUCT / CASE translation and
 * judgement, and the registered Fix / indexed / nested / negative-positivity
 * capability boundaries (implementation-side module test).
 *
 * Model recipes (lvcic-model v1; see src/v111/cic/README.md §M2):
 *   Nat := Ind(self=0, ctors=[Var0, Pi(Var0, Var1)])  -- backfilled self form
 *   O = Construct(Nat, 0, []), S O = App(Construct(Nat, 1, []), O)
 *   Case(motive, O, [Sort0, Lam(Nat, Sort0)])
 * The self free-variable convention uses Var(self + binder_depth) inside
 * constructor types; the adapter substitutes the reserved Ind handle.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "cic/cic.h"
#include "internal/cic/cic_internal.h"
#include "unit/cic_test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static cic_test_env g_env;

typedef struct nat_terms {
    uint32_t sort0, v0, v1, pi, ind, o, s, so, sort1, mot, brs, cs, target;
} nat_terms;

static lv_err build_nat_core(lv_cic_model *m, nat_terms *t)
{
    uint32_t ctors[2];
    uint32_t branches[2];
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "m2.nat", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &t->sort0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &t->v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 1u, &t->v1);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, t->v0, t->v1, &t->pi);
    if (rc != LV_OK) return rc;
    ctors[0] = t->v0;
    ctors[1] = t->pi;
    rc = lvcic_term_ind(m, 0u, NULL, 0u, NULL, 0u, ctors, 2u, &t->ind);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_construct(m, t->ind, 0u, NULL, 0u, &t->o);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_construct(m, t->ind, 1u, NULL, 0u, &t->s);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_app(m, t->s, t->o, &t->so);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 1u, &t->sort1);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_lam(m, t->ind, t->sort1, &t->mot);
    if (rc != LV_OK) return rc;
    branches[0] = t->sort0;
    rc = lvcic_term_lam(m, t->ind, t->sort0, &branches[1]);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_case(m, t->mot, t->o, branches, 2u, &t->cs);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_app(m, t->mot, t->o, &t->target);
    return rc;
}

/* Nat declared as an inductive type (decl type = Ind) + three obligations:
 * O : Nat, S O : Nat, Case O : App(motive, O). */
static lv_err build_nat_legal(lv_cic_model *m)
{
    nat_terms t;
    lv_err rc;

    rc = build_nat_core(m, &t);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, t.ind, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, t.ind, t.o, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, t.ind, t.so, NULL);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_obligation(m, t.target, t.cs, NULL);
}

/* Same Nat, but an obligation claims Sort 0 : Nat => PROBLEM. */
static lv_err build_nat_problem(lv_cic_model *m)
{
    nat_terms t;
    lv_err rc;

    rc = build_nat_core(m, &t);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, t.ind, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_obligation(m, t.ind, t.sort0, NULL);
}

/* Nat with a Case branch whose count does not match the constructors
 * (one branch for two constructors): CIC BAD_REF, structural => PROBLEM. */
static lv_err build_nat_bad_case(lv_cic_model *m)
{
    nat_terms t;
    uint32_t one[1];
    uint32_t bad_case;
    lv_err rc;

    rc = build_nat_core(m, &t);
    if (rc != LV_OK) return rc;
    one[0] = t.sort0;
    rc = lvcic_term_case(m, t.mot, t.o, one, 1u, &bad_case);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, t.ind, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_obligation(m, t.target, bad_case, NULL);
}

/* Nat with a constructor index out of range (ctor 2 for a 2-ctor family). */
static lv_err build_nat_bad_ctor(lv_cic_model *m)
{
    nat_terms t;
    uint32_t bad;
    lv_err rc;

    rc = build_nat_core(m, &t);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_construct(m, t.ind, 2u, NULL, 0u, &bad);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, t.ind, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_obligation(m, t.ind, bad, NULL);
}

/* Indexed inductive: params=[Sort0], indices=[Sort0], ctors=[Var self].
 * Decodable/translatable structure, but positivity is UNKNOWN (indexed)
 * => UNDECIDABLE / MISSING_COVERAGE boundary "cic.indexed_positivity". */
static lv_err build_indexed(lv_cic_model *m)
{
    uint32_t s0, v0, pv[1], iv[1], ct[1], ind;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "m2.indexed", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &s0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    pv[0] = s0;
    iv[0] = s0;
    ct[0] = v0;
    rc = lvcic_term_ind(m, 0u, pv, 1u, iv, 1u, ct, 1u, &ind);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_decl(m, 0u, ind, LVCIC_MODEL_NONE, NULL);
}

/* Negative occurrence: Bad := Ind(ctors=[(T -> Sort0) -> Sort0]).  The
 * constructor's parameter type is (T -> Sort0), where T occurs in the domain
 * of an arrow (negative); CIC positivity returns NEGATIVE => PROBLEM. */
static lv_err build_negative_positivity(lv_cic_model *m)
{
    uint32_t s0, v0, inner, outer, ct[1], ind;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "m2.negative", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &s0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, v0, s0, &inner); /* T -> Sort0 */
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, inner, s0, &outer); /* (T -> Sort0) -> Sort0 */
    if (rc != LV_OK) return rc;
    ct[0] = outer;
    rc = lvcic_term_ind(m, 0u, NULL, 0u, NULL, 0u, ct, 1u, &ind);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_decl(m, 0u, ind, LVCIC_MODEL_NONE, NULL);
}

/* Nested inductive: Outer := Ind(ctors=[Inner]) where Inner := Ind(ctors=[Var self]).
 * The inner Ind inside a constructor type is the registered nested-positivity
 * boundary => UNDECIDABLE / MISSING_COVERAGE "cic.nested_positivity". */
static lv_err build_nested(lv_cic_model *m)
{
    uint32_t s0, v0, ct1[1], inner, ct2[1], outer;
    lv_err rc;

    lvcic_model_reset(m);
    rc = lvcic_model_set_meta(m, "m2.nested", "none", "none");
    if (rc != LV_OK) return rc;
    rc = lvcic_term_sort(m, 0u, &s0);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_var(m, 0u, &v0);
    if (rc != LV_OK) return rc;
    ct1[0] = v0;
    rc = lvcic_term_ind(m, 0u, NULL, 0u, NULL, 0u, ct1, 1u, &inner);
    if (rc != LV_OK) return rc;
    ct2[0] = inner;
    rc = lvcic_term_ind(m, 0u, NULL, 0u, NULL, 0u, ct2, 1u, &outer);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_decl(m, 0u, outer, LVCIC_MODEL_NONE, NULL);
}

static int expect(lv_err rc, const lv_verdict *v, lv_tri tri,
                  lv_reason reason, const char *what)
{
    if (rc != LV_OK || v->status != LV_OK || v->verdict != tri ||
        v->reason != reason) {
        fprintf(stderr,
                "FAIL %s: rc=%u status=%u verdict=%s reason=%s detail=%s dstatus=%u dreason=%s ddetail=%s\n",
                what, (unsigned)rc, (unsigned)v->status,
                lvmps_tri_name(v->verdict), lvmps_reason_name(v->reason),
                v->diag.detail != NULL ? v->diag.detail : "(null)",
                (unsigned)v->diag.status, lvmps_reason_name(v->diag.reason),
                v->diag.detail != NULL ? v->diag.detail : "(null)");
        return 1;
    }
    return 0;
}

int main(void)
{
    static lv_cic_model m;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);

    /* 1. Legal Nat: O : Nat, S O : Nat, Case O : App(motive, O). */
    CIC_CHECK(build_nat_legal(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(expect(rc, &v, LV_TRI_LEGAL, LV_REASON_NONE, "nat legal") == 0);
    CIC_CHECK(v.evidence.kind == LV_EVIDENCE_CIC &&
              v.evidence.version == LVMPS_CIC_EVIDENCE_VERSION);
    CIC_CHECK(v.evidence.version == 2u);

    /* 2. Wrong proof (Sort 0 : Nat) => PROBLEM / TYPE_MISMATCH. */
    CIC_CHECK(build_nat_problem(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(expect(rc, &v, LV_TRI_PROBLEM, LV_REASON_TYPE_MISMATCH,
                     "nat problem") == 0);

    /* 3. Structural malformations in an inductive model => PROBLEM. */
    CIC_CHECK(build_nat_bad_case(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(expect(rc, &v, LV_TRI_PROBLEM, LV_REASON_TYPE_MISMATCH,
                     "nat bad case branch count") == 0);

    CIC_CHECK(build_nat_bad_ctor(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(expect(rc, &v, LV_TRI_PROBLEM, LV_REASON_TYPE_MISMATCH,
                     "nat bad ctor index") == 0);

    /* 4. Negative positivity => PROBLEM (never UNDECIDABLE/LEGAL). */
    CIC_CHECK(build_negative_positivity(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(expect(rc, &v, LV_TRI_PROBLEM, LV_REASON_TYPE_MISMATCH,
                     "negative positivity") == 0);

    /* 5. Indexed positivity boundary => UNDECIDABLE/MISSING_COVERAGE. */
    CIC_CHECK(build_indexed(&m) == LV_OK);
    {
        uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
        size_t len = 0u;
        /* Boundary must survive budgets that are not exhausted; a tiny byte
         * budget still reports BUDGET_EXHAUSTED first (budget precedes). */
        lv_judge_budget tiny;
        CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
        tiny = (lv_judge_budget){1u, 1u, 128u, 0u};
        rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len,
                                   &tiny, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK &&
                  v.verdict == LV_TRI_UNDECIDABLE &&
                  v.reason == LV_REASON_BUDGET_EXHAUSTED);
    }
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(expect(rc, &v, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
                     "indexed boundary") == 0);
    CIC_CHECK(v.diag.detail != NULL &&
              strcmp(v.diag.detail, LVMPS_CIC_DETAIL_INDEXED_POSITIVITY) == 0);

    /* 6. Nested positivity boundary => UNDECIDABLE/MISSING_COVERAGE. */
    CIC_CHECK(build_nested(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(expect(rc, &v, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
                     "nested boundary") == 0);
    CIC_CHECK(v.diag.detail != NULL &&
              strcmp(v.diag.detail, LVMPS_CIC_DETAIL_NESTED_POSITIVITY) == 0);

    /* 7. Fix boundary => UNDECIDABLE/MISSING_COVERAGE + token; budget/depth
     * precede the boundary when exhausted first. */
    CIC_CHECK(cic_test_model_fix(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(expect(rc, &v, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
                     "fix boundary") == 0);
    CIC_CHECK(v.diag.detail != NULL &&
              strcmp(v.diag.detail, LVMPS_CIC_DETAIL_FIX_WELLFOUNDED) == 0);
    {
        lv_judge_budget zero = {0u, 65536u, 128u, 0u};
        rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &zero, &v,
                             &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK &&
                  v.verdict == LV_TRI_UNDECIDABLE &&
                  v.reason == LV_REASON_BUDGET_EXHAUSTED);
    }

    /* 8. Direct translation: IND/CONSTRUCT/CASE are built; FIX translates to a
     * CIC Fix node (judgement boundary is decided before installation). */
    {
        static lv_cic_workspace ws;
        unsigned char wmem[65536] __attribute__((aligned(16)));
        lv_cic_limits lim;
        struct lv_cic_ws_impl *impl;
        uint32_t i;
        int saw_ind = 0, saw_construct = 0, saw_case = 0, saw_fix = 0;

        lvcic_limits_default(&lim);
        CIC_CHECK(lvcic_workspace_init(&ws, &lim, wmem, sizeof(wmem)) == LV_OK);
        CIC_CHECK(build_nat_legal(&m) == LV_OK);
        CIC_CHECK(lvcic_ws_install_ext(&ws, &m, 16u, &diag) == LV_OK);
        impl = lvcic_ws_impl(&ws);
        CIC_CHECK(impl != NULL);
        for (i = 0u; i < m.term_count; i++) {
            if (m.terms[i].kind == (uint8_t)LVCIC_KIND_IND) {
                CIC_CHECK(lz2_is_ind(&impl->arena, impl->term_map[i]) == 1);
                saw_ind = 1;
            }
            if (m.terms[i].kind == (uint8_t)LVCIC_KIND_CONSTRUCT) {
                CIC_CHECK(lz2_is_construct(&impl->arena, impl->term_map[i]) == 1);
                saw_construct = 1;
            }
            if (m.terms[i].kind == (uint8_t)LVCIC_KIND_CASE) {
                CIC_CHECK(lz2_is_case(&impl->arena, impl->term_map[i]) == 1);
                saw_case = 1;
            }
        }
        CIC_CHECK(saw_ind == 1 && saw_construct == 1 && saw_case == 1);
        CIC_CHECK(lvcic_ws_install_ext(&ws, &m, 16u, &diag) == LV_OK);

        CIC_CHECK(cic_test_model_fix(&m) == LV_OK);
        CIC_CHECK(lvcic_ws_install_ext(&ws, &m, 16u, &diag) == LV_OK);
        impl = lvcic_ws_impl(&ws);
        for (i = 0u; i < m.term_count; i++) {
            if (m.terms[i].kind == (uint8_t)LVCIC_KIND_FIX) {
                CIC_CHECK(lz2_is_fix(&impl->arena, impl->term_map[i]) == 1);
                saw_fix = 1;
            }
        }
        CIC_CHECK(saw_fix == 1);

        /* The frozen M1 entry still rejects IND/FIX (M1 test contract). */
        CIC_CHECK(lvcic_ws_install(&ws, &m, 16u, &diag) == LV_E_OUT_OF_SCOPE);
        lvcic_workspace_fini(&ws);
    }

    cic_test_env_fini(&g_env);
    printf("PASS cic_m2_inductive_test\n");
    return 0;
}

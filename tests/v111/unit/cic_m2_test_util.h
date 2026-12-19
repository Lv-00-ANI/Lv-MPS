/* lv-MPS v1.11 (M2.2) tests: shared lvcic-model builders for IND / CONSTRUCT /
 * CASE / FIX and the registered capability boundaries.
 *
 * Not a public contract; uses only module headers. The recipes here are the
 * verified minimum vectors documented in src/v111/cic/README.md and the M2 CIC
 * report (see also tests/v111/unit/cic_m2_inductive_test.c).
 */
#ifndef LVMPS_CIC_M2_TEST_UTIL_H
#define LVMPS_CIC_M2_TEST_UTIL_H

#include "cic/cic.h"
#include "unit/cic_test_util.h"

#include <stdint.h>

typedef struct cic_m2_nat {
    uint32_t sort0, v0, v1, pi, ind, o, s, so, sort1, mot, brs, cs, target;
} cic_m2_nat;

/* Nat := Ind(self=0, ctors=[Var0, Pi(Var0, Var1)]); O; S; S O; motive
 * lam(Nat, Sort1); branches [Sort0, lam(Nat,Sort0)]; Case O; App(motive,O). */
static inline lv_err cic_m2_build_nat_core(lv_cic_model *m, cic_m2_nat *t)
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
    return lvcic_term_app(m, t->mot, t->o, &t->target);
}

/* Legal: Nat declared as Ind + O:Nat, S O:Nat, Case O : App(motive,O). */
static inline lv_err cic_m2_model_nat_legal(lv_cic_model *m)
{
    cic_m2_nat t;
    lv_err rc;

    rc = cic_m2_build_nat_core(m, &t);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, t.ind, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, t.ind, t.o, NULL);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_obligation(m, t.ind, t.so, NULL);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_obligation(m, t.target, t.cs, NULL);
}

/* PROBLEM: obligation claims Sort 0 : Nat. */
static inline lv_err cic_m2_model_nat_problem(lv_cic_model *m)
{
    cic_m2_nat t;
    lv_err rc;

    rc = cic_m2_build_nat_core(m, &t);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, t.ind, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_obligation(m, t.ind, t.sort0, NULL);
}

/* PROBLEM: Case with one branch for a two-constructor family (BAD_REF). */
static inline lv_err cic_m2_model_nat_bad_case(lv_cic_model *m)
{
    cic_m2_nat t;
    uint32_t one[1];
    uint32_t bad_case;
    lv_err rc;

    rc = cic_m2_build_nat_core(m, &t);
    if (rc != LV_OK) return rc;
    one[0] = t.sort0;
    rc = lvcic_term_case(m, t.mot, t.o, one, 1u, &bad_case);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, t.ind, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_obligation(m, t.target, bad_case, NULL);
}

/* PROBLEM: constructor index 2 for a two-constructor family (BAD_REF). */
static inline lv_err cic_m2_model_nat_bad_ctor(lv_cic_model *m)
{
    cic_m2_nat t;
    uint32_t bad;
    lv_err rc;

    rc = cic_m2_build_nat_core(m, &t);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_construct(m, t.ind, 2u, NULL, 0u, &bad);
    if (rc != LV_OK) return rc;
    rc = lvcic_model_add_decl(m, 0u, t.ind, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_obligation(m, t.ind, bad, NULL);
}

/* PROBLEM: negative occurrence Bad := Ind(ctors=[(T -> Sort0) -> Sort0]). */
static inline lv_err cic_m2_model_negative_positivity(lv_cic_model *m)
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
    rc = lvcic_term_pi(m, v0, s0, &inner);
    if (rc != LV_OK) return rc;
    rc = lvcic_term_pi(m, inner, s0, &outer);
    if (rc != LV_OK) return rc;
    ct[0] = outer;
    rc = lvcic_term_ind(m, 0u, NULL, 0u, NULL, 0u, ct, 1u, &ind);
    if (rc != LV_OK) return rc;
    return lvcic_model_add_decl(m, 0u, ind, LVCIC_MODEL_NONE, NULL);
}

/* BOUNDARY: indexed Ind (params=[Sort0], indices=[Sort0], ctors=[Var0]). */
static inline lv_err cic_m2_model_indexed(lv_cic_model *m)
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

/* BOUNDARY: nested Ind inside a constructor type. */
static inline lv_err cic_m2_model_nested(lv_cic_model *m)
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

#endif /* LVMPS_CIC_M2_TEST_UTIL_H */

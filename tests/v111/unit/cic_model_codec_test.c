/* lv-MPS v1.11 unit test: lvcic-model canonical codec, hash and validation.
 * Pure model unit (no CIC kernel calls), driven through the module header. */
#include <lvmps/common.h>

#include "cic/cic.h"
#include "unit/cic_test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int model_equal(const lv_cic_model *a, const lv_cic_model *b)
{
    return memcmp(a->scope, b->scope, sizeof(a->scope)) == 0 &&
           memcmp(a->abstractions, b->abstractions, sizeof(a->abstractions)) == 0 &&
           memcmp(a->residuals, b->residuals, sizeof(a->residuals)) == 0 &&
           a->term_count == b->term_count &&
           memcmp(a->terms, b->terms, sizeof(a->terms[0]) * a->term_count) == 0 &&
           a->list_count == b->list_count &&
           memcmp(a->lists, b->lists, sizeof(a->lists[0]) * a->list_count) == 0 &&
           a->decl_count == b->decl_count &&
           memcmp(a->decls, b->decls, sizeof(a->decls[0]) * a->decl_count) == 0 &&
           a->obligation_count == b->obligation_count &&
           memcmp(a->obligations, b->obligations,
                  sizeof(a->obligations[0]) * a->obligation_count) == 0;
}

/* Equivalent to cic_test_model_id but built with a different term ordering,
 * duplicated subtrees and an unreachable node. Canonical bytes must match. */
static void build_id_alt(lv_cic_model *m)
{
    uint32_t unreachable_sort1, sort0, c1, c2, pi_pp, v0, lam, obl;

    lvcic_model_reset(m);
    (void)lvcic_model_set_meta(m, "test.id", "none", "none");
    (void)lvcic_term_sort(m, 1u, &unreachable_sort1);
    (void)lvcic_term_sort(m, 0u, &sort0);
    (void)lvcic_term_const(m, 0u, &c1);
    (void)lvcic_term_const(m, 0u, &c2); /* duplicate of c1 */
    (void)lvcic_term_pi(m, c2, c1, &pi_pp);
    (void)lvcic_term_var(m, 0u, &v0);
    (void)lvcic_term_lam(m, c2, v0, &lam);
    (void)lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL);
    (void)lvcic_model_add_obligation(m, pi_pp, lam, &obl);
    (void)unreachable_sort1;
}

int main(void)
{
    static lv_cic_model m;
    static lv_cic_model m2;
    static lv_cic_model dec;
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    uint8_t bytes2[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u, len2 = 0u;
    uint64_t h1 = 0u, h2 = 0u, hf = 0u;
    lv_err rc;

    /* 1. Minimal model: validate, encode, hash, decode round trip. */
    rc = lvcic_model_build_minimal(&m, "base.memory", "none", "none");
    CIC_CHECK(rc == LV_OK);
    CIC_CHECK(lvcic_model_validate(&m) == LV_OK);
    rc = lvcic_model_encode(&m, bytes, sizeof(bytes), &len);
    CIC_CHECK(rc == LV_OK && len > 20u && len < LVCIC_MODEL_MAX_BYTES);
    rc = lvcic_model_hash(&m, &h1);
    CIC_CHECK(rc == LV_OK);
    hf = lvmps_fnv1a64(bytes, len);
    CIC_CHECK(h1 == hf && h1 != 0u);
    rc = lvcic_model_decode(&dec, bytes, len);
    CIC_CHECK(rc == LV_OK);
    CIC_CHECK(dec.decl_count == 1u && dec.obligation_count == 0u);
    CIC_CHECK(dec.terms[0].kind == (uint8_t)LVCIC_KIND_SORT && dec.terms[0].a == 0u);
    rc = lvcic_model_encode(&dec, bytes2, sizeof(bytes2), &len2);
    CIC_CHECK(rc == LV_OK && len2 == len && memcmp(bytes, bytes2, len) == 0);

    /* 2. Canonical invariance: different construction graph, same bytes. */
    rc = cic_test_model_id(&m);
    CIC_CHECK(rc == LV_OK);
    build_id_alt(&m2);
    CIC_CHECK(lvcic_model_validate(&m2) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m2, bytes2, sizeof(bytes2), &len2) == LV_OK);
    CIC_CHECK(len == len2 && memcmp(bytes, bytes2, len) == 0);
    CIC_CHECK(lvcic_model_hash(&m, &h1) == LV_OK);
    CIC_CHECK(lvcic_model_hash(&m2, &h2) == LV_OK);
    CIC_CHECK(h1 == h2);

    /* 3. Hash sensitivity: metadata, declaration flags, proof, level, order. */
    {
        lv_cic_model a, b;
        uint64_t ha = 0u, hb = 0u;

        CIC_CHECK(cic_test_model_id(&a) == LV_OK);
        CIC_CHECK(lvcic_model_hash(&a, &ha) == LV_OK);
        /* metadata residual change */
        CIC_CHECK(cic_test_model_id(&b) == LV_OK);
        CIC_CHECK(lvcic_model_set_meta(&b, "test.id", "none", "residual:r1") == LV_OK);
        CIC_CHECK(lvcic_model_hash(&b, &hb) == LV_OK);
        CIC_CHECK(ha != hb);
        /* scope change */
        CIC_CHECK(lvcic_model_set_meta(&b, "test.id2", "none", "none") == LV_OK);
        CIC_CHECK(lvcic_model_hash(&b, &hb) == LV_OK);
        CIC_CHECK(ha != hb);
        /* proof change (wrong proof) */
        CIC_CHECK(cic_test_model_problem(&b) == LV_OK);
        CIC_CHECK(lvcic_model_hash(&b, &hb) == LV_OK);
        CIC_CHECK(ha != hb);
        /* level change in a minimal model */
        CIC_CHECK(lvcic_model_build_minimal(&a, "base.memory", "none", "none") == LV_OK);
        CIC_CHECK(lvcic_model_hash(&a, &ha) == LV_OK);
        CIC_CHECK(lvcic_model_build_minimal(&b, "base.memory", "none", "none") == LV_OK);
        CIC_CHECK(b.terms[0].kind == (uint8_t)LVCIC_KIND_SORT);
        b.terms[0].a = 1u;
        CIC_CHECK(lvcic_model_hash(&b, &hb) == LV_OK);
        CIC_CHECK(ha != hb);
    }

    /* 4. Obligation order is part of the canonical encoding. */
    {
        lv_cic_model a, b;
        uint32_t sort0, cstr, pi_pp, pi_p_p, v0, lam, obl0, obl1;
        uint64_t ha = 0u, hb = 0u;

        CIC_CHECK(cic_test_model_id(&a) == LV_OK);
        /* a already has obligation 0 (id : P->P). Add obligation 1: id : P->(P->P) */
        cstr = a.terms[1].a; /* not used; rebuild explicitly below */
        (void)cstr;
        CIC_CHECK(lvcic_term_sort(&a, 0u, &sort0) == LV_OK);
        CIC_CHECK(lvcic_term_const(&a, 0u, &cstr) == LV_OK);
        CIC_CHECK(lvcic_term_pi(&a, cstr, cstr, &pi_pp) == LV_OK);
        CIC_CHECK(lvcic_term_pi(&a, cstr, pi_pp, &pi_p_p) == LV_OK);
        CIC_CHECK(lvcic_term_var(&a, 0u, &v0) == LV_OK);
        CIC_CHECK(lvcic_term_lam(&a, cstr, v0, &lam) == LV_OK);
        CIC_CHECK(lvcic_model_add_obligation(&a, pi_p_p, lam, &obl1) == LV_OK);
        (void)obl0;
        CIC_CHECK(lvcic_model_hash(&a, &ha) == LV_OK);
        /* b: same terms but obligations swapped */
        b = a;
        {
            lv_cic_obligation tmp = b.obligations[0];
            b.obligations[0] = b.obligations[1];
            b.obligations[1] = tmp;
        }
        CIC_CHECK(lvcic_model_hash(&b, &hb) == LV_OK);
        CIC_CHECK(ha != hb);
    }

    /* 5. Builder/validation refusals. */
    CIC_CHECK(lvcic_model_set_meta(&m, "", "none", "none") == LV_E_TYPE_MISMATCH);
    CIC_CHECK(lvcic_model_set_meta(&m, "x", NULL, "none") == LV_E_INTERNAL);
    {
        char longstr[LVCIC_MODEL_MAX_STR + 2u];
        memset(longstr, 'a', sizeof(longstr) - 1u);
        longstr[sizeof(longstr) - 1u] = '\0';
        CIC_CHECK(lvcic_model_set_meta(&m, longstr, "none", "none") == LV_E_ARENA_FULL);
    }
    {
        lv_cic_model bad;
        uint32_t sort0, cstr, v0, lam, ival;

        lvcic_model_reset(&bad);
        CIC_CHECK(lvcic_model_encode(&bad, bytes, sizeof(bytes), &len) == LV_E_TYPE_MISMATCH);
        CIC_CHECK(lvcic_model_set_meta(&bad, "bad", "none", "none") == LV_OK);
        CIC_CHECK(lvcic_term_sort(&bad, 0u, &sort0) == LV_OK);
        CIC_CHECK(lvcic_term_const(&bad, 0u, &cstr) == LV_OK);
        /* transparent without body refused */
        CIC_CHECK(lvcic_model_add_decl(&bad, LVCIC_DECL_TRANSPARENT, sort0,
                                       LVCIC_MODEL_NONE, NULL) == LV_E_TYPE_MISMATCH);
        /* body without HAS_BODY refused */
        CIC_CHECK(lvcic_model_add_decl(&bad, 0u, sort0, cstr, NULL) == LV_E_TYPE_MISMATCH);
        /* body with HAS_BODY but NONE refused */
        CIC_CHECK(lvcic_model_add_decl(&bad, LVCIC_DECL_HAS_BODY, sort0,
                                       LVCIC_MODEL_NONE, NULL) == LV_E_TYPE_MISMATCH);
        CIC_CHECK(lvcic_model_add_decl(&bad, 0u, sort0, LVCIC_MODEL_NONE, &ival) == LV_OK);
        /* out-of-range term refs refused by builders */
        CIC_CHECK(lvcic_term_pi(&bad, sort0, 99u, &ival) == LV_E_TYPE_MISMATCH);
        CIC_CHECK(lvcic_term_var(&bad, 0u, &v0) == LV_OK);
        CIC_CHECK(lvcic_term_lam(&bad, 99u, v0, &lam) == LV_E_TYPE_MISMATCH);
        CIC_CHECK(lvcic_term_fix(&bad, NULL, &ival) == LV_E_INTERNAL);
    }
    {
        lv_cic_model bad;
        uint32_t sort0;

        /* Unknown kind / cycle / bad list are rejected by validate. */
        CIC_CHECK(cic_test_model_id(&bad) == LV_OK);
        CIC_CHECK(lvcic_model_validate(&bad) == LV_OK);
        bad.terms[0].kind = 99u;
        CIC_CHECK(lvcic_model_validate(&bad) == LV_E_TYPE_MISMATCH);
        CIC_CHECK(cic_test_model_id(&bad) == LV_OK);
        /* self cycle: Pi node referencing itself as domain */
        CIC_CHECK(lvcic_term_sort(&bad, 0u, &sort0) == LV_OK);
        {
            uint32_t pi = 0u;
            CIC_CHECK(lvcic_term_pi(&bad, sort0, sort0, &pi) == LV_OK);
            bad.terms[pi].child[0] = pi;
            CIC_CHECK(lvcic_model_validate(&bad) == LV_E_TYPE_MISMATCH);
        }
        CIC_CHECK(cic_test_model_id(&bad) == LV_OK);
        CIC_CHECK(bad.terms[0].kind == (uint8_t)LVCIC_KIND_SORT);
        bad.terms[0].child[0] = 1u; /* unused child field must be zero */
        CIC_CHECK(lvcic_model_validate(&bad) == LV_E_TYPE_MISMATCH);
    }

    /* 6. Encode capacity: no partial write, required length reported. */
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    {
        uint8_t small[LVCIC_MODEL_MAX_BYTES];
        size_t need = 0u;
        memset(small, 0xA5, sizeof(small));
        rc = lvcic_model_encode(&m, small, len - 1u, &need);
        CIC_CHECK(rc == LV_E_ARENA_FULL);
        CIC_CHECK(need == len);
        CIC_CHECK(small[0] == 0xA5 && small[len - 1u] == 0xA5);
    }

    /* 7. Decode strictness: truncation, trailing bytes, magic/version, duplicate. */
    CIC_CHECK(lvcic_model_decode(&dec, bytes, len - 1u) == LV_E_TYPE_MISMATCH);
    {
        uint8_t extra[LVCIC_MODEL_MAX_BYTES];
        memcpy(extra, bytes, len);
        extra[len] = 0u;
        CIC_CHECK(lvcic_model_decode(&dec, extra, len + 1u) == LV_E_TYPE_MISMATCH);
    }
    {
        uint8_t bad[LVCIC_MODEL_MAX_BYTES];
        memcpy(bad, bytes, len);
        bad[0] = 'X';
        CIC_CHECK(lvcic_model_decode(&dec, bad, len) == LV_E_TYPE_MISMATCH);
        memcpy(bad, bytes, len);
        bad[8] = 2u; /* codec version */
        CIC_CHECK(lvcic_model_decode(&dec, bad, len) == LV_E_TYPE_MISMATCH);
        memcpy(bad, bytes, len);
        bad[12] = 2u; /* schema version */
        CIC_CHECK(lvcic_model_decode(&dec, bad, len) == LV_E_TYPE_MISMATCH);
    }
    {
        uint8_t nc[512];
        size_t nclen = cic_test_build_noncanonical_minimal(nc);
        CIC_CHECK(lvcic_model_decode(&dec, nc, nclen) == LV_E_TYPE_MISMATCH);
    }

    /* 8. Max depth: leaf = 1; id model height = 2 (Pi over Const) vs proof 3. */
    {
        uint32_t d = 0u;
        CIC_CHECK(lvcic_model_max_depth(&m, &d) == LV_OK);
        CIC_CHECK(d >= 2u && d <= 8u);
        CIC_CHECK(lvcic_model_build_minimal(&m, "base.cpu", "none", "none") == LV_OK);
        CIC_CHECK(lvcic_model_max_depth(&m, &d) == LV_OK);
        CIC_CHECK(d == 1u);
        CIC_CHECK(lvcic_model_max_depth(NULL, &d) == LV_E_INTERNAL);
        CIC_CHECK(lvcic_model_max_depth(&m, NULL) == LV_E_INTERNAL);
    }

    /* 9. Model equality helper sanity: decoded model equals encoded source. */
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    CIC_CHECK(lvcic_model_decode(&dec, bytes, len) == LV_OK);
    CIC_CHECK(model_equal(&m, &dec));

    printf("PASS cic_model_codec_test\n");
    return 0;
}

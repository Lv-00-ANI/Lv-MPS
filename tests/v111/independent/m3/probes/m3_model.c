/* Independent lvcic-model v1 canonical encoder (probe side). */
#include "m3_model.h"

#include <string.h>

static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

typedef struct m3_node {
    uint8_t kind;
    uint8_t flags;
    uint32_t a;
    uint32_t child[3];
    uint32_t list_len[3];
    uint32_t list[8];
} m3_node;

typedef struct m3_builder {
    m3_node nodes[256];
    uint32_t count;
    uint32_t decls[8][3]; /* flags, type, body */
    uint32_t dcount;
    uint32_t obls[8][2]; /* prop, proof */
    uint32_t ocount;
} m3_builder;

static int put_str(uint8_t *out, size_t cap, size_t *pos, const char *s) {
    size_t n;
    if (s == NULL) s = "none";
    n = strlen(s);
    if (n > 95u) return 0;
    if (*pos + 4u + n > cap) return 0;
    put_u32(out + *pos, (uint32_t)n);
    *pos += 4u;
    memcpy(out + *pos, s, n);
    *pos += n;
    return 1;
}

static int add_sort(m3_builder *b, uint32_t level) {
    m3_node *n;
    if (b->count >= 256u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 0u; /* SORT */
    n->a = level;
    return (int)(b->count++);
}

static int add_const(m3_builder *b, uint32_t decl_idx) {
    m3_node *n;
    if (b->count >= 256u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 2u; /* CONST */
    n->a = decl_idx;
    return (int)(b->count++);
}

static int add_pi(m3_builder *b, uint32_t dom, uint32_t cod) {
    m3_node *n;
    if (b->count >= 256u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 3u; /* PI */
    n->child[0] = dom;
    n->child[1] = cod;
    return (int)(b->count++);
}

static int emit_model(uint8_t *out, size_t cap, const m3_builder *b,
                      const char *scope, const char *abstractions,
                      const char *residuals, size_t *out_len) {
    size_t pos = 0u, need;
    uint32_t i, l, c;
    static const uint8_t magic[8] = {'L', 'V', 'C', 'I', 'C', 'M', 'O', 'D'};

    need = 8u + 12u;
    need += 4u + strlen(scope);
    need += 4u + strlen(abstractions);
    need += 4u + strlen(residuals);
    need += 12u;
    need += (size_t)b->count * 32u;
    for (i = 0u; i < b->count; i++) {
        for (l = 0u; l < 3u; l++) need += (size_t)b->nodes[i].list_len[l] * 4u;
    }
    need += (size_t)b->dcount * 12u;
    need += (size_t)b->ocount * 8u;
    if (need > cap || need > M3_MODEL_MAX_BYTES || out == NULL) return 0;

    memcpy(out + pos, magic, 8u);
    pos += 8u;
    put_u32(out + pos, 1u); /* model codec version */
    pos += 4u;
    put_u32(out + pos, 1u); /* type schema version (LVMPS_TYPE_SCHEMA_VERSION) */
    pos += 4u;
    put_u32(out + pos, 0u);
    pos += 4u;
    if (!put_str(out, cap, &pos, scope)) return 0;
    if (!put_str(out, cap, &pos, abstractions)) return 0;
    if (!put_str(out, cap, &pos, residuals)) return 0;
    put_u32(out + pos, b->dcount);
    pos += 4u;
    put_u32(out + pos, b->count);
    pos += 4u;
    put_u32(out + pos, b->ocount);
    pos += 4u;
    for (i = 0u; i < b->count; i++) {
        const m3_node *n = &b->nodes[i];
        out[pos + 0u] = n->kind;
        out[pos + 1u] = n->flags;
        out[pos + 2u] = 0u;
        out[pos + 3u] = 0u;
        put_u32(out + pos + 4u, n->a);
        put_u32(out + pos + 8u, n->child[0]);
        put_u32(out + pos + 12u, n->child[1]);
        put_u32(out + pos + 16u, n->child[2]);
        put_u32(out + pos + 20u, n->list_len[0]);
        put_u32(out + pos + 24u, n->list_len[1]);
        put_u32(out + pos + 28u, n->list_len[2]);
        pos += 32u;
        {
            uint32_t off = 0u;
            for (l = 0u; l < 3u; l++) {
                for (c = 0u; c < n->list_len[l]; c++) {
                    put_u32(out + pos, n->list[off + c]);
                    pos += 4u;
                }
                off += n->list_len[l];
            }
        }
    }
    for (i = 0u; i < b->dcount; i++) {
        put_u32(out + pos, b->decls[i][0]);
        put_u32(out + pos + 4u, b->decls[i][1]);
        put_u32(out + pos + 8u, b->decls[i][2]);
        pos += 12u;
    }
    for (i = 0u; i < b->ocount; i++) {
        put_u32(out + pos, b->obls[i][0]);
        put_u32(out + pos + 4u, b->obls[i][1]);
        pos += 8u;
    }
    *out_len = pos;
    return 1;
}


/* ---------------------------------------------------------- M3 builders */

static int add_var(m3_builder *b, uint32_t index) {
    m3_node *n;
    if (b->count >= 256u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 1u; /* VAR */
    n->a = index;
    return (int)(b->count++);
}

static int __attribute__((unused)) add_app(m3_builder *b, uint32_t fn, uint32_t arg) {
    m3_node *n;
    if (b->count >= 256u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 5u; /* APP */
    n->child[0] = fn;
    n->child[1] = arg;
    return (int)(b->count++);
}

static int add_ind(m3_builder *b, uint32_t self_id, const uint32_t *params,
                   uint32_t nparams, const uint32_t *indices, uint32_t nindices,
                   const uint32_t *ctors, uint32_t nctors) {
    m3_node *n;
    uint32_t i, total = nparams + nindices + nctors;
    if (b->count >= 256u || nctors == 0u || total > 8u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 6u; /* IND */
    n->a = self_id;
    n->list_len[0] = nparams;
    n->list_len[1] = nindices;
    n->list_len[2] = nctors;
    for (i = 0u; i < nparams; i++) n->list[i] = params[i];
    for (i = 0u; i < nindices; i++) n->list[nparams + i] = indices[i];
    for (i = 0u; i < nctors; i++) n->list[nparams + nindices + i] = ctors[i];
    return (int)(b->count++);
}

static int add_construct(m3_builder *b, uint32_t ind, uint32_t ctor_index,
                         const uint32_t *args, uint32_t nargs) {
    m3_node *n;
    uint32_t i;
    if (b->count >= 256u || nargs > 8u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 7u; /* CONSTRUCT */
    n->a = ctor_index;
    n->child[0] = ind;
    n->list_len[0] = nargs;
    for (i = 0u; i < nargs; i++) n->list[i] = args[i];
    return (int)(b->count++);
}

static int __attribute__((unused)) add_case(m3_builder *b, uint32_t motive, uint32_t scrut,
                    const uint32_t *branches, uint32_t nbranches) {
    m3_node *n;
    uint32_t i;
    if (b->count >= 256u || nbranches > 8u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 8u; /* CASE */
    n->child[0] = motive;
    n->child[1] = scrut;
    n->list_len[0] = nbranches;
    for (i = 0u; i < nbranches; i++) n->list[i] = branches[i];
    return (int)(b->count++);
}

static int add_fix(m3_builder *b, const uint32_t refs[5]) {
    m3_node *n;
    uint32_t i;
    if (b->count >= 256u || refs == NULL) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 9u; /* FIX */
    n->list_len[0] = 5u;
    for (i = 0u; i < 5u; i++) n->list[i] = refs[i];
    return (int)(b->count++);
}

/* add_lam: LAM node (child[0]=domain, child[1]=body). */
static int __attribute__((unused)) add_lam(m3_builder *b, uint32_t dom, uint32_t bod) {
    m3_node *n;
    if (b->count >= 256u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 4u; /* LAM */
    n->child[0] = dom;
    n->child[1] = bod;
    return (int)(b->count++);
}

/* Validated Nat + CASE recipe (m2-cic vectors; independent canonical encoding).
 * Node table is in canonical emission order (reachable post-order, deduped):
 *   0 VAR(0), 1 VAR(1), 2 PI(0,1), 3 IND(a=0, params=[], indices=[], ctors=[0,2]),
 *   4 CONSTRUCT(a=0, ind=3, args=[]), 5 CONSTRUCT(a=1, ind=3, args=[]),
 *   6 APP(5,4), 7 SORT(1), 8 LAM(3,7), 9 APP(8,4),
 *  10 SORT(0), 11 LAM(3,10), 12 CASE(motive=8, scrut=4, branches=[10,11])
 * decls=[{flags=0,type=3,body=NONE}]
 * obligations=[{prop=3,proof=4},{prop=3,proof=6},{prop=9,proof=12}]
 * Expected LEGAL (O:Nat, S O:Nat, Case O : App(motive,O)). */
size_t m3_model_nat_legal(uint8_t *out, size_t cap, const char *scope,
                          const char *abstractions, const char *residuals) {
    m3_builder b;
    int n0, n1, n2, n3, n4, n5, n6, n7, n8, n9, n10, n11, n12;
    uint32_t ctors[2];
    uint32_t branches[2];
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    n0 = add_var(&b, 0u);                         /* self at depth 0 */
    n1 = add_var(&b, 1u);                         /* self at depth 1 */
    n2 = add_pi(&b, (uint32_t)n0, (uint32_t)n1);  /* Nat -> Nat */
    ctors[0] = (uint32_t)n0;                      /* O : Nat */
    ctors[1] = (uint32_t)n2;                      /* S : Nat -> Nat */
    n3 = add_ind(&b, 0u, NULL, 0u, NULL, 0u, ctors, 2u);
    n4 = add_construct(&b, (uint32_t)n3, 0u, NULL, 0u);
    n5 = add_construct(&b, (uint32_t)n3, 1u, NULL, 0u);
    n6 = add_app(&b, (uint32_t)n5, (uint32_t)n4);
    n7 = add_sort(&b, 1u);
    n8 = add_lam(&b, (uint32_t)n3, (uint32_t)n7); /* motive = lam(Nat, Sort1) */
    n9 = add_app(&b, (uint32_t)n8, (uint32_t)n4); /* target = motive O */
    n10 = add_sort(&b, 0u);
    n11 = add_lam(&b, (uint32_t)n3, (uint32_t)n10); /* S-branch */
    branches[0] = (uint32_t)n10;
    branches[1] = (uint32_t)n11;
    n12 = add_case(&b, (uint32_t)n8, (uint32_t)n4, branches, 2u);
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)n3;
    b.decls[0][2] = M3_MODEL_NONE;
    b.dcount = 1u;
    b.obls[0][0] = (uint32_t)n3;
    b.obls[0][1] = (uint32_t)n4;
    b.obls[1][0] = (uint32_t)n3;
    b.obls[1][1] = (uint32_t)n6;
    b.obls[2][0] = (uint32_t)n9;
    b.obls[2][1] = (uint32_t)n12;
    b.ocount = 3u;
    if (n0 < 0 || n1 < 0 || n2 < 0 || n3 < 0 || n4 < 0 || n5 < 0 || n6 < 0 ||
        n7 < 0 || n8 < 0 || n9 < 0 || n10 < 0 || n11 < 0 || n12 < 0) return 0;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

/* Nat recipe with a wrong proof: obligation {prop=Nat, proof=Sort0} -> PROBLEM. */
size_t m3_model_nat_wrong_proof(uint8_t *out, size_t cap, const char *scope,
                                const char *abstractions, const char *residuals) {
    m3_builder b;
    int n0, n1, n2, n3, n4, n5, n6, n7, n8, n9, n10, n11, n12;
    uint32_t ctors[2];
    uint32_t branches[2];
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    n0 = add_var(&b, 0u);
    n1 = add_var(&b, 1u);
    n2 = add_pi(&b, (uint32_t)n0, (uint32_t)n1);
    ctors[0] = (uint32_t)n0;
    ctors[1] = (uint32_t)n2;
    n3 = add_ind(&b, 0u, NULL, 0u, NULL, 0u, ctors, 2u);
    n4 = add_construct(&b, (uint32_t)n3, 0u, NULL, 0u);
    n5 = add_construct(&b, (uint32_t)n3, 1u, NULL, 0u);
    n6 = add_app(&b, (uint32_t)n5, (uint32_t)n4);
    n7 = add_sort(&b, 1u);
    n8 = add_lam(&b, (uint32_t)n3, (uint32_t)n7);
    n9 = add_app(&b, (uint32_t)n8, (uint32_t)n4);
    n10 = add_sort(&b, 0u);
    n11 = add_lam(&b, (uint32_t)n3, (uint32_t)n10);
    branches[0] = (uint32_t)n10;
    branches[1] = (uint32_t)n11;
    n12 = add_case(&b, (uint32_t)n8, (uint32_t)n4, branches, 2u);
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)n3;
    b.decls[0][2] = M3_MODEL_NONE;
    b.dcount = 1u;
    b.obls[0][0] = (uint32_t)n3;
    b.obls[0][1] = (uint32_t)n4;
    b.obls[1][0] = (uint32_t)n3;
    b.obls[1][1] = (uint32_t)n6;
    b.obls[2][0] = (uint32_t)n9;
    b.obls[2][1] = (uint32_t)n12;
    /* wrong proof: SORT0 : Nat */
    b.obls[3][0] = (uint32_t)n3;
    b.obls[3][1] = (uint32_t)n10;
    b.ocount = 4u;
    if (n0 < 0 || n1 < 0 || n2 < 0 || n3 < 0 || n4 < 0 || n5 < 0 || n6 < 0 ||
        n7 < 0 || n8 < 0 || n9 < 0 || n10 < 0 || n11 < 0 || n12 < 0) return 0;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

/* Nat recipe with out-of-range constructor index 2 -> PROBLEM. */
size_t m3_model_nat_bad_ctor_index(uint8_t *out, size_t cap, const char *scope,
                                   const char *abstractions, const char *residuals) {
    m3_builder b;
    int n0, n1, n2, n3, n4, n5, n6, n7, n8, n9, n10, n11, n12, bad;
    uint32_t ctors[2];
    uint32_t branches[2];
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    n0 = add_var(&b, 0u);
    n1 = add_var(&b, 1u);
    n2 = add_pi(&b, (uint32_t)n0, (uint32_t)n1);
    ctors[0] = (uint32_t)n0;
    ctors[1] = (uint32_t)n2;
    n3 = add_ind(&b, 0u, NULL, 0u, NULL, 0u, ctors, 2u);
    n4 = add_construct(&b, (uint32_t)n3, 0u, NULL, 0u);
    n5 = add_construct(&b, (uint32_t)n3, 1u, NULL, 0u);
    n6 = add_app(&b, (uint32_t)n5, (uint32_t)n4);
    n7 = add_sort(&b, 1u);
    n8 = add_lam(&b, (uint32_t)n3, (uint32_t)n7);
    n9 = add_app(&b, (uint32_t)n8, (uint32_t)n4);
    n10 = add_sort(&b, 0u);
    n11 = add_lam(&b, (uint32_t)n3, (uint32_t)n10);
    branches[0] = (uint32_t)n10;
    branches[1] = (uint32_t)n11;
    n12 = add_case(&b, (uint32_t)n8, (uint32_t)n4, branches, 2u);
    bad = add_construct(&b, (uint32_t)n3, 2u, NULL, 0u); /* index beyond ctors */
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)n3;
    b.decls[0][2] = M3_MODEL_NONE;
    b.dcount = 1u;
    b.obls[0][0] = (uint32_t)n3;
    b.obls[0][1] = (uint32_t)n4;
    b.obls[1][0] = (uint32_t)n3;
    b.obls[1][1] = (uint32_t)n6;
    b.obls[2][0] = (uint32_t)n9;
    b.obls[2][1] = (uint32_t)n12;
    b.obls[3][0] = (uint32_t)n3;
    b.obls[3][1] = (uint32_t)bad;
    b.ocount = 4u;
    if (n0 < 0 || n1 < 0 || n2 < 0 || n3 < 0 || n4 < 0 || n5 < 0 || n6 < 0 ||
        n7 < 0 || n8 < 0 || n9 < 0 || n10 < 0 || n11 < 0 || n12 < 0 || bad < 0) return 0;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

/* Nat recipe with a CASE having only one branch (missing S branch) -> PROBLEM. */
size_t m3_model_nat_bad_case_branches(uint8_t *out, size_t cap, const char *scope,
                                      const char *abstractions, const char *residuals) {
    m3_builder b;
    int n0, n1, n2, n3, n4, n5, n6, n7, n8, n9, n10, n11;
    uint32_t ctors[2];
    uint32_t branches[1];
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    n0 = add_var(&b, 0u);
    n1 = add_var(&b, 1u);
    n2 = add_pi(&b, (uint32_t)n0, (uint32_t)n1);
    ctors[0] = (uint32_t)n0;
    ctors[1] = (uint32_t)n2;
    n3 = add_ind(&b, 0u, NULL, 0u, NULL, 0u, ctors, 2u);
    n4 = add_construct(&b, (uint32_t)n3, 0u, NULL, 0u);
    n5 = add_construct(&b, (uint32_t)n3, 1u, NULL, 0u);
    n6 = add_app(&b, (uint32_t)n5, (uint32_t)n4);
    n7 = add_sort(&b, 1u);
    n8 = add_lam(&b, (uint32_t)n3, (uint32_t)n7);
    n9 = add_app(&b, (uint32_t)n8, (uint32_t)n4);
    n10 = add_sort(&b, 0u);
    branches[0] = (uint32_t)n10;
    n11 = add_case(&b, (uint32_t)n8, (uint32_t)n4, branches, 1u); /* missing S branch */
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)n3;
    b.decls[0][2] = M3_MODEL_NONE;
    b.dcount = 1u;
    b.obls[0][0] = (uint32_t)n3;
    b.obls[0][1] = (uint32_t)n4;
    b.obls[1][0] = (uint32_t)n3;
    b.obls[1][1] = (uint32_t)n6;
    b.obls[2][0] = (uint32_t)n9;
    b.obls[2][1] = (uint32_t)n11;
    b.ocount = 3u;
    if (n0 < 0 || n1 < 0 || n2 < 0 || n3 < 0 || n4 < 0 || n5 < 0 || n6 < 0 ||
        n7 < 0 || n8 < 0 || n9 < 0 || n10 < 0 || n11 < 0) return 0;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

/* Negative positivity (validated semantics, canonical order):
 * VAR(0), SORT(0), PI(VAR0, SORT0), PI(PI(...), SORT0), IND(ctors=[3]).
 * Expected PROBLEM / TYPE_MISMATCH. */
size_t m3_model_nat_bad_positivity(uint8_t *out, size_t cap, const char *scope,
                                   const char *abstractions, const char *residuals) {
    m3_builder b;
    int sort0, self0, inner, outer, ind;
    uint32_t ctors[1];
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    self0 = add_var(&b, 0u);
    sort0 = add_sort(&b, 0u);
    inner = add_pi(&b, (uint32_t)self0, (uint32_t)sort0);
    outer = add_pi(&b, (uint32_t)inner, (uint32_t)sort0);
    ctors[0] = (uint32_t)outer;
    ind = add_ind(&b, 0u, NULL, 0u, NULL, 0u, ctors, 1u);
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)ind;
    b.decls[0][2] = M3_MODEL_NONE;
    b.dcount = 1u;
    if (sort0 < 0 || self0 < 0 || inner < 0 || outer < 0 || ind < 0) return 0;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

/* Indexed inductive boundary (params=[Sort0], indices=[Sort0], ctors=[VAR0]):
 * canonical order SORT0, VAR0, IND. Expected UNDECIDABLE/MISSING_COVERAGE with
 * detail cic.indexed_positivity (never LEGAL). */
size_t m3_model_nat_indexed_boundary(uint8_t *out, size_t cap, const char *scope,
                                     const char *abstractions, const char *residuals) {
    m3_builder b;
    int sort0, self0, ind;
    uint32_t params[1], indices[1], ctors[1];
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    sort0 = add_sort(&b, 0u);
    self0 = add_var(&b, 0u);
    params[0] = (uint32_t)sort0;
    indices[0] = (uint32_t)sort0;
    ctors[0] = (uint32_t)self0;
    ind = add_ind(&b, 0u, params, 1u, indices, 1u, ctors, 1u);
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)ind;
    b.decls[0][2] = M3_MODEL_NONE;
    b.dcount = 1u;
    if (sort0 < 0 || self0 < 0 || ind < 0) return 0;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

/* Nested inductive boundary: inner IND(ctors=[VAR0]) inside outer
 * IND(ctors=[inner]). Canonical order VAR0, inner, outer. Expected
 * UNDECIDABLE/MISSING_COVERAGE with detail cic.nested_positivity. */
size_t m3_model_nat_nested_boundary(uint8_t *out, size_t cap, const char *scope,
                                    const char *abstractions, const char *residuals) {
    m3_builder b;
    int self0, inner, outer;
    uint32_t ctors_inner[1], ctors_outer[1];
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    self0 = add_var(&b, 0u);
    ctors_inner[0] = (uint32_t)self0;
    inner = add_ind(&b, 0u, NULL, 0u, NULL, 0u, ctors_inner, 1u);
    ctors_outer[0] = (uint32_t)inner;
    outer = add_ind(&b, 0u, NULL, 0u, NULL, 0u, ctors_outer, 1u);
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)outer;
    b.decls[0][2] = M3_MODEL_NONE;
    b.dcount = 1u;
    if (self0 < 0 || inner < 0 || outer < 0) return 0;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

/* FIX boundary: a model containing a well-formed Fix node. CIC has no
 * WellFounded environment; expected UNDECIDABLE/MISSING_COVERAGE with detail
 * cic.fix_wellfounded (never LEGAL). */
size_t m3_model_fix_boundary(uint8_t *out, size_t cap, const char *scope,
                             const char *abstractions, const char *residuals) {
    m3_builder b;
    int sort0, pconst, fix;
    uint32_t refs[5];
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    sort0 = add_sort(&b, 0u);
    pconst = add_const(&b, 0u);
    refs[0] = (uint32_t)sort0;
    refs[1] = (uint32_t)sort0;
    refs[2] = (uint32_t)sort0;
    refs[3] = (uint32_t)sort0;
    refs[4] = (uint32_t)sort0;
    fix = add_fix(&b, refs);
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)sort0;
    b.decls[0][2] = M3_MODEL_NONE;
    b.dcount = 1u;
    b.obls[0][0] = (uint32_t)pconst;
    b.obls[0][1] = (uint32_t)fix;
    b.ocount = 1u;
    if (sort0 < 0 || pconst < 0 || fix < 0) return 0;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

size_t m3_model_empty(uint8_t *out, size_t cap, const char *scope,
                      const char *abstractions, const char *residuals) {
    m3_builder b;
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

size_t m3_model_minimal(uint8_t *out, size_t cap, const char *scope,
                        const char *abstractions, const char *residuals) {
    m3_builder b;
    int sort0;
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    sort0 = add_sort(&b, 0u);
    if (sort0 < 0) return 0;
    b.decls[0][0] = 1u; /* HAS_BODY? no: P : Sort 0 is an opaque constant */
    b.decls[0][0] = 0u; /* opaque declaration (no body) */
    b.decls[0][1] = (uint32_t)sort0;
    b.decls[0][2] = M3_MODEL_NONE;
    b.dcount = 1u;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

size_t m3_model_bad_obligation(uint8_t *out, size_t cap, const char *scope,
                               const char *abstractions, const char *residuals) {
    m3_builder b;
    int sort0, pconst;
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    sort0 = add_sort(&b, 0u);
    if (sort0 < 0) return 0;
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)sort0;
    b.decls[0][2] = M3_MODEL_NONE;
    b.dcount = 1u;
    pconst = add_const(&b, 0u);
    if (pconst < 0) return 0;
    b.obls[0][0] = (uint32_t)pconst; /* prop = P */
    b.obls[0][1] = (uint32_t)pconst; /* proof = P (P : Sort 0, not P) */
    b.ocount = 1u;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

size_t m3_model_deep(uint8_t *out, size_t cap, const char *scope,
                     const char *abstractions, const char *residuals,
                     uint32_t depth) {
    m3_builder b;
    int sort0, prev, node;
    uint32_t i;
    size_t len = 0u;
    if (depth == 0u || depth > 240u) return 0;
    memset(&b, 0, sizeof(b));
    sort0 = add_sort(&b, 0u);
    if (sort0 < 0) return 0;
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)sort0;
    b.decls[0][2] = M3_MODEL_NONE;
    prev = sort0;
    for (i = 0u; i < depth; i++) {
        node = add_pi(&b, (uint32_t)sort0, (uint32_t)prev);
        if (node < 0) return 0;
        prev = node;
    }
    b.decls[1][0] = 0u;
    b.decls[1][1] = (uint32_t)prev;
    b.decls[1][2] = M3_MODEL_NONE;
    b.dcount = 2u;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

size_t m3_model_bad_magic(uint8_t *out, size_t cap, const uint8_t *src,
                          size_t len) {
    if (out == NULL || src == NULL || len == 0u || len > cap) return 0;
    memcpy(out, src, len);
    out[0] = 'X';
    return len;
}

size_t m3_model_trailing(uint8_t *out, size_t cap, const uint8_t *src,
                         size_t len) {
    if (out == NULL || src == NULL || len == 0u || len + 1u > cap) return 0;
    memcpy(out, src, len);
    out[len] = 0x55u;
    return len + 1u;
}
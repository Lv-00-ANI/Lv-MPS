/* Independent lvcic-model v1 canonical encoder (probe side). */
#include "m1_model.h"

#include <string.h>

static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

typedef struct m1_node {
    uint8_t kind;
    uint8_t flags;
    uint32_t a;
    uint32_t child[3];
    uint32_t list_len[3];
    uint32_t list[8];
} m1_node;

typedef struct m1_builder {
    m1_node nodes[256];
    uint32_t count;
    uint32_t decls[8][3]; /* flags, type, body */
    uint32_t dcount;
    uint32_t obls[8][2]; /* prop, proof */
    uint32_t ocount;
} m1_builder;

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

static int add_sort(m1_builder *b, uint32_t level) {
    m1_node *n;
    if (b->count >= 256u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 0u; /* SORT */
    n->a = level;
    return (int)(b->count++);
}

static int add_const(m1_builder *b, uint32_t decl_idx) {
    m1_node *n;
    if (b->count >= 256u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 2u; /* CONST */
    n->a = decl_idx;
    return (int)(b->count++);
}

static int add_pi(m1_builder *b, uint32_t dom, uint32_t cod) {
    m1_node *n;
    if (b->count >= 256u) return -1;
    n = &b->nodes[b->count];
    memset(n, 0, sizeof(*n));
    n->kind = 3u; /* PI */
    n->child[0] = dom;
    n->child[1] = cod;
    return (int)(b->count++);
}

static int emit_model(uint8_t *out, size_t cap, const m1_builder *b,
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
    if (need > cap || need > M1_MODEL_MAX_BYTES || out == NULL) return 0;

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
        const m1_node *n = &b->nodes[i];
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
        for (l = 0u; l < 3u; l++) {
            for (c = 0u; c < n->list_len[l]; c++) {
                put_u32(out + pos, n->list[c]);
                pos += 4u;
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

size_t m1_model_minimal(uint8_t *out, size_t cap, const char *scope,
                        const char *abstractions, const char *residuals) {
    m1_builder b;
    int sort0;
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    sort0 = add_sort(&b, 0u);
    if (sort0 < 0) return 0;
    b.decls[0][0] = 1u; /* HAS_BODY? no: P : Sort 0 is an opaque constant */
    b.decls[0][0] = 0u; /* opaque declaration (no body) */
    b.decls[0][1] = (uint32_t)sort0;
    b.decls[0][2] = M1_MODEL_NONE;
    b.dcount = 1u;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

size_t m1_model_bad_obligation(uint8_t *out, size_t cap, const char *scope,
                               const char *abstractions, const char *residuals) {
    m1_builder b;
    int sort0, pconst;
    size_t len = 0u;
    memset(&b, 0, sizeof(b));
    sort0 = add_sort(&b, 0u);
    if (sort0 < 0) return 0;
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)sort0;
    b.decls[0][2] = M1_MODEL_NONE;
    b.dcount = 1u;
    pconst = add_const(&b, 0u);
    if (pconst < 0) return 0;
    b.obls[0][0] = (uint32_t)pconst; /* prop = P */
    b.obls[0][1] = (uint32_t)pconst; /* proof = P (P : Sort 0, not P) */
    b.ocount = 1u;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

size_t m1_model_deep(uint8_t *out, size_t cap, const char *scope,
                     const char *abstractions, const char *residuals,
                     uint32_t depth) {
    m1_builder b;
    int sort0, prev, node;
    uint32_t i;
    size_t len = 0u;
    if (depth == 0u || depth > 240u) return 0;
    memset(&b, 0, sizeof(b));
    sort0 = add_sort(&b, 0u);
    if (sort0 < 0) return 0;
    b.decls[0][0] = 0u;
    b.decls[0][1] = (uint32_t)sort0;
    b.decls[0][2] = M1_MODEL_NONE;
    prev = sort0;
    for (i = 0u; i < depth; i++) {
        node = add_pi(&b, (uint32_t)sort0, (uint32_t)prev);
        if (node < 0) return 0;
        prev = node;
    }
    b.decls[1][0] = 0u;
    b.decls[1][1] = (uint32_t)prev;
    b.decls[1][2] = M1_MODEL_NONE;
    b.dcount = 2u;
    if (!emit_model(out, cap, &b, scope, abstractions, residuals, &len)) return 0;
    return len;
}

size_t m1_model_bad_magic(uint8_t *out, size_t cap, const uint8_t *src,
                          size_t len) {
    if (out == NULL || src == NULL || len == 0u || len > cap) return 0;
    memcpy(out, src, len);
    out[0] = 'X';
    return len;
}

size_t m1_model_trailing(uint8_t *out, size_t cap, const uint8_t *src,
                         size_t len) {
    if (out == NULL || src == NULL || len == 0u || len + 1u > cap) return 0;
    memcpy(out, src, len);
    out[len] = 0x55u;
    return len + 1u;
}
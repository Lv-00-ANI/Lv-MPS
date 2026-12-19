/* M3.2 MPS-21 unit service test helpers (test-local; no implementation
 * internals beyond the host entry lvmps_unit_service_create). Provides a
 * minimal check harness, service fixture, unit declaration builder and
 * independent canonical/reachable hashing models for recomputation.
 *
 * Included by tests/v111/{unit,negative,adversarial}/...m3_unit*.c.
 * ASCII-only.
 */
#ifndef M3U_TEST_UTIL_H
#define M3U_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/unit.h>

#include "internal/unit/unit_internal.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------- check harness */

typedef struct m3u_test {
    int checks;
    int passed;
    int failed;
    const char *suite;
} m3u_test;

static inline void m3u_test_init(m3u_test *t, const char *suite)
{
    memset(t, 0, sizeof(*t));
    t->suite = suite;
}

static inline int m3u_check(m3u_test *t, int cond, const char *name,
                            const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static inline int m3u_check(m3u_test *t, int cond, const char *name,
                            const char *fmt, ...)
{
    t->checks++;
    if (cond) {
        t->passed++;
        return 1;
    }
    t->failed++;
    printf("FAIL %s/%s: ", t->suite != NULL ? t->suite : "?", name);
    {
        va_list ap;
        va_start(ap, fmt);
        vprintf(fmt, ap);
        va_end(ap);
    }
    printf("\n");
    return 0;
}

static inline int m3u_finish(m3u_test *t)
{
    if (t->failed == 0) {
        printf("M3U_UNIT PASS: %s checks=%d\n",
               t->suite != NULL ? t->suite : "?", t->checks);
        return 0;
    }
    printf("M3U_UNIT FAIL: %s failed=%d/%d\n",
           t->suite != NULL ? t->suite : "?", t->failed, t->checks);
    return 1;
}

/* Negative-suite result helper: print the single result line and return the
 * declared exit code (1) only when the exact expected rejection was observed;
 * otherwise return 0 without a result line (runner treats it as a failure). */
static inline int m3u_neg_result(int ok, const char *reason)
{
    if (!ok) {
        return 0;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=%s side_effect=0\n", reason);
    return 1;
}

/* ----------------------------------------------------------- fixture */

#define M3U_ARENA_BYTES 4096u

typedef struct m3u_env {
    _Alignas(64) unsigned char storage[M3U_ARENA_BYTES];
    lv_arena *arena;
    void *state;
    const lv_unit_ops *ops;
    lv_diag diag;
} m3u_env;

static inline lv_err m3u_start_max(m3u_env *e, uint32_t max_units)
{
    lv_unit_config cfg;
    lv_err err;
    memset(e, 0, sizeof(*e));
    err = lvmps_arena_create(e->storage, sizeof(e->storage), &e->arena);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_unit_service_create(&e->state, &e->ops);
    if (err != LV_OK) {
        return err;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e->arena;
    cfg.max_units = max_units;
    return e->ops->configure(e->ops->ctx, &cfg, &e->diag);
}

static inline lv_err m3u_start(m3u_env *e)
{
    return m3u_start_max(e, 0u);
}

static inline void m3u_stop(m3u_env *e)
{
    if (e->state != NULL) {
        lvmps_unit_service_destroy(e->state);
    }
    e->state = NULL;
    e->ops = NULL;
}

/* ------------------------------------------------- unit declaration builder */

#define M3U_MAX_FACES 16u
#define M3U_MAX_ENTRIES 8u
#define M3U_MAX_EDGES 32u

typedef struct m3u_unit {
    lv_unit_declaration decl;
    lv_unit_face faces[M3U_MAX_FACES];
    lv_unit_entry_binding entries[M3U_MAX_ENTRIES];
    lv_unit_edge edges[M3U_MAX_EDGES];
    uint32_t nf;
    uint32_t ne;
    uint32_t nx;
} m3u_unit;

static inline void m3u_unit_init(m3u_unit *u, uint64_t realm, const char *id,
                                 uint64_t ver)
{
    memset(u, 0, sizeof(*u));
    u->decl.struct_size = (uint32_t)sizeof(lv_unit_declaration);
    u->decl.realm = realm;
    u->decl.unit_id = id;
    u->decl.unit_version = ver;
}

static inline lv_unit_face *m3u_face(m3u_unit *u, uint32_t face_id,
                                     uint32_t visibility, uint32_t kind,
                                     uint64_t rule_id, const char *name,
                                     const char *signature)
{
    lv_unit_face *f;
    if (u->nf >= M3U_MAX_FACES) {
        return NULL;
    }
    f = &u->faces[u->nf++];
    memset(f, 0, sizeof(*f));
    f->struct_size = (uint32_t)sizeof(*f);
    f->face_id = face_id;
    f->visibility = visibility;
    f->kind = kind;
    f->rule_id = rule_id;
    f->name = name;
    f->signature = signature;
    return f;
}

static inline lv_unit_entry_binding *m3u_entry(m3u_unit *u, uint32_t face_id,
                                               uint32_t role)
{
    lv_unit_entry_binding *e;
    if (u->ne >= M3U_MAX_ENTRIES) {
        return NULL;
    }
    e = &u->entries[u->ne++];
    memset(e, 0, sizeof(*e));
    e->struct_size = (uint32_t)sizeof(*e);
    e->face_id = face_id;
    e->role = role;
    return e;
}

static inline lv_unit_edge *m3u_edge(m3u_unit *u, uint32_t kind,
                                     const char *target_id,
                                     uint64_t target_version,
                                     uint32_t target_face_id, uint32_t order,
                                     uint64_t target_content_hash)
{
    lv_unit_edge *e;
    if (u->nx >= M3U_MAX_EDGES) {
        return NULL;
    }
    e = &u->edges[u->nx++];
    memset(e, 0, sizeof(*e));
    e->struct_size = (uint32_t)sizeof(*e);
    e->kind = kind;
    e->target_unit_id = target_id;
    e->target_unit_version = target_version;
    e->target_face_id = target_face_id;
    e->order = order;
    e->target_content_hash = target_content_hash;
    return e;
}

static inline void m3u_done(m3u_unit *u)
{
    u->decl.face_count = u->nf;
    u->decl.entry_count = u->ne;
    u->decl.edge_count = u->nx;
    u->decl.faces = u->faces;
    u->decl.entries = u->entries;
    u->decl.edges = u->edges;
}

/* Leaf atomic unit: one PUBLIC DOMAIN face + one ATOMIC entry. name is used
 * for both face name and signature (unique within the unit). */
static inline void m3u_atomic(m3u_unit *u, uint64_t realm, const char *id,
                              uint64_t ver, uint32_t face_id, uint64_t rule_id,
                              const char *name)
{
    m3u_unit_init(u, realm, id, ver);
    (void)m3u_face(u, face_id, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, rule_id, name, name);
    (void)m3u_entry(u, face_id, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    m3u_done(u);
}

/* Flow skeleton: one PUBLIC ORCHESTRATION face + one ROOT entry. Caller adds
 * ORCHESTRATES/REFERENCES edges and optional AUX entries, then m3u_done. */
static inline void m3u_flow(m3u_unit *u, uint64_t realm, const char *id,
                            uint64_t ver, uint32_t orch_face_id,
                            const char *root_name)
{
    m3u_unit_init(u, realm, id, ver);
    (void)m3u_face(u, orch_face_id, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_ORCHESTRATION, 0u, root_name,
                   root_name);
    (void)m3u_entry(u, orch_face_id, (uint32_t)LV_UNIT_ENTRY_ROOT);
}

/* --------------------------------------------------------------- ops wrappers */

static inline lv_err m3u_reg(m3u_env *e, m3u_unit *u, lv_unit_record *rec)
{
    lv_unit_record local;
    lv_unit_record *o = (rec != NULL) ? rec : &local;
    memset(o, 0, sizeof(*o));
    o->struct_size = (uint32_t)sizeof(*o);
    return e->ops->register_unit(e->ops->ctx, &u->decl, o, &e->diag);
}

static inline lv_err m3u_get(m3u_env *e, const char *id, uint64_t ver,
                             lv_unit_record *rec)
{
    lv_unit_key key;
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.unit_id = id;
    key.unit_version = ver;
    memset(rec, 0, sizeof(*rec));
    rec->struct_size = (uint32_t)sizeof(*rec);
    return e->ops->get_unit(e->ops->ctx, &key, rec, &e->diag);
}

static inline lv_err m3u_list(m3u_env *e, uint64_t realm, lv_unit_record *out,
                              size_t cap, size_t *out_count)
{
    *out_count = 0u;
    return e->ops->list_units(e->ops->ctx, realm, out, cap, out_count,
                              &e->diag);
}

static inline lv_err m3u_analyze(m3u_env *e, uint64_t realm,
                                 const lv_unit_key *filter,
                                 uint32_t filter_count,
                                 lv_unit_analysis_row *rows, size_t rows_cap,
                                 size_t *out_row_count,
                                 lv_unit_analysis_report *report)
{
    lv_unit_analysis_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.realm = realm;
    req.filter_count = filter_count;
    req.filter = filter;
    memset(report, 0, sizeof(*report));
    report->struct_size = (uint32_t)sizeof(*report);
    *out_row_count = 0u;
    return e->ops->analyze_units(e->ops->ctx, &req, rows, rows_cap,
                                 out_row_count, report, &e->diag);
}

static inline lv_err m3u_stats(m3u_env *e, lv_unit_stats *st)
{
    memset(st, 0, sizeof(*st));
    st->struct_size = (uint32_t)sizeof(*st);
    return e->ops->stats(e->ops->ctx, st, &e->diag);
}

/* ------------------------------------------------- independent hash models */

static inline uint64_t m3u_fnv1a64(const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    size_t i;
    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

typedef struct m3u_buf {
    unsigned char *p;
    size_t len;
    size_t cap;
    int oom;
} m3u_buf;

static inline void m3u_buf_put(m3u_buf *b, const void *data, size_t n)
{
    if (b->oom != 0) {
        return;
    }
    if (b->len + n > b->cap) {
        size_t nc = (b->cap != 0u) ? b->cap : 256u;
        unsigned char *np;
        while (nc < b->len + n) {
            nc *= 2u;
        }
        np = (unsigned char *)realloc(b->p, nc);
        if (np == NULL) {
            b->oom = 1;
            return;
        }
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->len, data, n);
    b->len += n;
}

static inline void m3u_buf_u32(m3u_buf *b, uint32_t v)
{
    unsigned char x[4];
    x[0] = (unsigned char)(v & 0xffu);
    x[1] = (unsigned char)((v >> 8) & 0xffu);
    x[2] = (unsigned char)((v >> 16) & 0xffu);
    x[3] = (unsigned char)((v >> 24) & 0xffu);
    m3u_buf_put(b, x, 4u);
}

static inline void m3u_buf_u64(m3u_buf *b, uint64_t v)
{
    unsigned char x[8];
    size_t i;
    for (i = 0u; i < 8u; ++i) {
        x[i] = (unsigned char)((v >> (8u * i)) & 0xffu);
    }
    m3u_buf_put(b, x, 8u);
}

static inline void m3u_buf_str(m3u_buf *b, const char *s)
{
    size_t n = strlen(s);
    m3u_buf_u32(b, (uint32_t)n);
    if (n > 0u) {
        m3u_buf_put(b, s, n);
    }
}

static inline int m3u_cmp_face(const void *a, const void *b)
{
    const lv_unit_face *x = (const lv_unit_face *)a;
    const lv_unit_face *y = (const lv_unit_face *)b;
    if (x->face_id < y->face_id) {
        return -1;
    }
    return x->face_id > y->face_id ? 1 : 0;
}

static inline int m3u_cmp_entry(const void *a, const void *b)
{
    const lv_unit_entry_binding *x = (const lv_unit_entry_binding *)a;
    const lv_unit_entry_binding *y = (const lv_unit_entry_binding *)b;
    if (x->role < y->role) {
        return -1;
    }
    if (x->role > y->role) {
        return 1;
    }
    if (x->face_id < y->face_id) {
        return -1;
    }
    return x->face_id > y->face_id ? 1 : 0;
}

static inline int m3u_cmp_edge(const void *a, const void *b)
{
    const lv_unit_edge *x = (const lv_unit_edge *)a;
    const lv_unit_edge *y = (const lv_unit_edge *)b;
    int c;
    if (x->kind < y->kind) {
        return -1;
    }
    if (x->kind > y->kind) {
        return 1;
    }
    c = strcmp(x->target_unit_id, y->target_unit_id);
    if (c != 0) {
        return c;
    }
    if (x->target_unit_version < y->target_unit_version) {
        return -1;
    }
    if (x->target_unit_version > y->target_unit_version) {
        return 1;
    }
    if (x->target_face_id < y->target_face_id) {
        return -1;
    }
    if (x->target_face_id > y->target_face_id) {
        return 1;
    }
    if (x->order < y->order) {
        return -1;
    }
    return x->order > y->order ? 1 : 0;
}

/* Independent canonical content hash recomputation from a declaration. */
static inline uint64_t m3u_model_content_hash(const lv_unit_declaration *d)
{
    m3u_buf b;
    lv_unit_face *faces = NULL;
    lv_unit_entry_binding *entries = NULL;
    lv_unit_edge *edges = NULL;
    uint64_t h;
    uint32_t i;
    memset(&b, 0, sizeof(b));
    if (d->face_count > 0u) {
        faces = (lv_unit_face *)malloc(sizeof(*faces) * d->face_count);
        if (faces == NULL) {
            return 0u;
        }
        memcpy(faces, d->faces, sizeof(*faces) * d->face_count);
        qsort(faces, d->face_count, sizeof(*faces), m3u_cmp_face);
    }
    if (d->entry_count > 0u) {
        entries = (lv_unit_entry_binding *)malloc(sizeof(*entries) *
                                                  d->entry_count);
        if (entries == NULL) {
            free(faces);
            return 0u;
        }
        memcpy(entries, d->entries, sizeof(*entries) * d->entry_count);
        qsort(entries, d->entry_count, sizeof(*entries), m3u_cmp_entry);
    }
    if (d->edge_count > 0u) {
        edges = (lv_unit_edge *)malloc(sizeof(*edges) * d->edge_count);
        if (edges == NULL) {
            free(faces);
            free(entries);
            return 0u;
        }
        memcpy(edges, d->edges, sizeof(*edges) * d->edge_count);
        qsort(edges, d->edge_count, sizeof(*edges), m3u_cmp_edge);
    }
    m3u_buf_put(&b, LVMPS_UNIT_CONTENT_MAGIC, 8u);
    m3u_buf_u32(&b, (uint32_t)LVMPS_UNIT_CONTRACT_VERSION);
    m3u_buf_u64(&b, d->realm);
    m3u_buf_str(&b, d->unit_id);
    m3u_buf_u64(&b, d->unit_version);
    m3u_buf_u32(&b, d->face_count);
    for (i = 0u; i < d->face_count; ++i) {
        m3u_buf_u32(&b, faces[i].face_id);
        m3u_buf_u32(&b, faces[i].flags);
        m3u_buf_u32(&b, faces[i].visibility);
        m3u_buf_u32(&b, faces[i].kind);
        m3u_buf_u64(&b, faces[i].rule_id);
        m3u_buf_str(&b, faces[i].name);
        m3u_buf_str(&b, faces[i].signature);
    }
    m3u_buf_u32(&b, d->entry_count);
    for (i = 0u; i < d->entry_count; ++i) {
        m3u_buf_u32(&b, entries[i].face_id);
        m3u_buf_u32(&b, entries[i].role);
        m3u_buf_u32(&b, entries[i].flags);
    }
    m3u_buf_u32(&b, d->edge_count);
    for (i = 0u; i < d->edge_count; ++i) {
        m3u_buf_u32(&b, edges[i].kind);
        m3u_buf_u32(&b, edges[i].flags);
        m3u_buf_u32(&b, edges[i].target_face_id);
        m3u_buf_u32(&b, edges[i].order);
        m3u_buf_str(&b, edges[i].target_unit_id);
        m3u_buf_u64(&b, edges[i].target_unit_version);
        m3u_buf_u64(&b, edges[i].target_content_hash);
    }
    m3u_buf_u64(&b, d->expected_reachable_hash);
    h = (b.oom != 0 || b.p == NULL) ? 0u : m3u_fnv1a64(b.p, b.len);
    free(faces);
    free(entries);
    free(edges);
    free(b.p);
    return h;
}

typedef struct m3u_reach {
    const char *id;
    uint64_t ver;
    uint64_t hash;
} m3u_reach;

static inline int m3u_cmp_reach(const void *a, const void *b)
{
    const m3u_reach *x = (const m3u_reach *)a;
    const m3u_reach *y = (const m3u_reach *)b;
    int c = strcmp(x->id, y->id);
    if (c != 0) {
        return c;
    }
    if (x->ver < y->ver) {
        return -1;
    }
    return x->ver > y->ver ? 1 : 0;
}

/* Independent reachable-set hash recomputation. */
static inline uint64_t m3u_model_reachable_hash(const m3u_reach *entries,
                                                size_t count)
{
    m3u_reach *e;
    m3u_buf b;
    uint64_t h;
    size_t i;
    if (count == 0u) {
        return LVMPS_UNIT_REACHABLE_HASH_EMPTY;
    }
    e = (m3u_reach *)malloc(sizeof(*e) * count);
    if (e == NULL) {
        return 0u;
    }
    memcpy(e, entries, sizeof(*e) * count);
    qsort(e, count, sizeof(*e), m3u_cmp_reach);
    memset(&b, 0, sizeof(b));
    for (i = 0u; i < count; ++i) {
        m3u_buf_str(&b, e[i].id);
        m3u_buf_u64(&b, e[i].ver);
        m3u_buf_u64(&b, e[i].hash);
    }
    h = (b.oom != 0 || b.p == NULL) ? 0u : m3u_fnv1a64(b.p, b.len);
    free(e);
    free(b.p);
    return h;
}

#endif /* M3U_TEST_UTIL_H */

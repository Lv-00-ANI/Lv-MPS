/* Independent unit canonical hash / reachable-set hash model (O8). */
#include "m3_unit_model.h"

#include <stdlib.h>
#include <string.h>

static uint64_t fnv(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

typedef struct buf {
    uint8_t *p;
    size_t len;
    size_t cap;
    int oom;
} buf;

static void b_reserve(buf *b, size_t n) {
    if (b->oom) return;
    if (b->len + n <= b->cap) return;
    size_t nc = b->cap != 0 ? b->cap : 256u;
    while (nc < b->len + n) nc *= 2u;
    uint8_t *np = (uint8_t *)realloc(b->p, nc);
    if (np == NULL) { b->oom = 1; return; }
    b->p = np;
    b->cap = nc;
}
static void b_raw(buf *b, const void *d, size_t n) {
    b_reserve(b, n);
    if (b->oom) return;
    memcpy(b->p + b->len, d, n);
    b->len += n;
}
static void b_u32(buf *b, uint32_t v) {
    uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    b_raw(b, x, 4u);
}
static void b_u64(buf *b, uint64_t v) {
    uint8_t x[8];
    for (int i = 0; i < 8; i++) x[i] = (uint8_t)((v >> (8 * i)) & 0xffu);
    b_raw(b, x, 8u);
}
static void b_str(buf *b, const char *s) {
    size_t n = s != NULL ? strlen(s) : 0u;
    b_u32(b, (uint32_t)n);
    if (n > 0u) b_raw(b, s, n);
}

static int cmp_face(const void *a, const void *b) {
    const lv_unit_face *x = (const lv_unit_face *)a;
    const lv_unit_face *y = (const lv_unit_face *)b;
    if (x->face_id < y->face_id) return -1;
    if (x->face_id > y->face_id) return 1;
    return 0;
}
static int cmp_entry(const void *a, const void *b) {
    const lv_unit_entry_binding *x = (const lv_unit_entry_binding *)a;
    const lv_unit_entry_binding *y = (const lv_unit_entry_binding *)b;
    if (x->role < y->role) return -1;
    if (x->role > y->role) return 1;
    if (x->face_id < y->face_id) return -1;
    if (x->face_id > y->face_id) return 1;
    return 0;
}
static int cmp_edge(const void *a, const void *b) {
    const lv_unit_edge *x = (const lv_unit_edge *)a;
    const lv_unit_edge *y = (const lv_unit_edge *)b;
    if (x->kind < y->kind) return -1;
    if (x->kind > y->kind) return 1;
    int c = strcmp(x->target_unit_id, y->target_unit_id);
    if (c != 0) return c;
    if (x->target_unit_version < y->target_unit_version) return -1;
    if (x->target_unit_version > y->target_unit_version) return 1;
    if (x->target_face_id < y->target_face_id) return -1;
    if (x->target_face_id > y->target_face_id) return 1;
    if (x->order < y->order) return -1;
    if (x->order > y->order) return 1;
    return 0;
}

uint64_t m3_um_content_hash(const lv_unit_declaration *decl) {
    buf b;
    lv_unit_face *faces = NULL;
    lv_unit_entry_binding *entries = NULL;
    lv_unit_edge *edges = NULL;
    memset(&b, 0, sizeof(b));
    if (decl == NULL) return 0u;
    if (decl->face_count > 0u) {
        faces = (lv_unit_face *)malloc(sizeof(*faces) * decl->face_count);
        if (faces == NULL) return 0u;
        memcpy(faces, decl->faces, sizeof(*faces) * decl->face_count);
        qsort(faces, decl->face_count, sizeof(*faces), cmp_face);
    }
    if (decl->entry_count > 0u) {
        entries = (lv_unit_entry_binding *)malloc(sizeof(*entries) * decl->entry_count);
        if (entries == NULL) { free(faces); return 0u; }
        memcpy(entries, decl->entries, sizeof(*entries) * decl->entry_count);
        qsort(entries, decl->entry_count, sizeof(*entries), cmp_entry);
    }
    if (decl->edge_count > 0u) {
        edges = (lv_unit_edge *)malloc(sizeof(*edges) * decl->edge_count);
        if (edges == NULL) { free(faces); free(entries); return 0u; }
        memcpy(edges, decl->edges, sizeof(*edges) * decl->edge_count);
        qsort(edges, decl->edge_count, sizeof(*edges), cmp_edge);
    }
    b_raw(&b, LVMPS_UNIT_CONTENT_MAGIC, 8u);
    b_u32(&b, LVMPS_UNIT_CONTRACT_VERSION);
    b_u64(&b, decl->realm);
    b_str(&b, decl->unit_id);
    b_u64(&b, decl->unit_version);
    b_u32(&b, decl->face_count);
    for (uint32_t i = 0; i < decl->face_count; i++) {
        b_u32(&b, faces[i].face_id);
        b_u32(&b, faces[i].flags);
        b_u32(&b, faces[i].visibility);
        b_u32(&b, faces[i].kind);
        b_u64(&b, faces[i].rule_id);
        b_str(&b, faces[i].name);
        b_str(&b, faces[i].signature);
    }
    b_u32(&b, decl->entry_count);
    for (uint32_t i = 0; i < decl->entry_count; i++) {
        b_u32(&b, entries[i].face_id);
        b_u32(&b, entries[i].role);
        b_u32(&b, entries[i].flags);
    }
    b_u32(&b, decl->edge_count);
    for (uint32_t i = 0; i < decl->edge_count; i++) {
        b_u32(&b, edges[i].kind);
        b_u32(&b, edges[i].flags);
        b_u32(&b, edges[i].target_face_id);
        b_u32(&b, edges[i].order);
        b_str(&b, edges[i].target_unit_id);
        b_u64(&b, edges[i].target_unit_version);
        b_u64(&b, edges[i].target_content_hash);
    }
    b_u64(&b, decl->expected_reachable_hash);
    uint64_t h = fnv(b.p, b.len);
    free(faces);
    free(entries);
    free(edges);
    free(b.p);
    return h;
}

static int cmp_reach(const void *a, const void *b) {
    const m3_reach_entry *x = (const m3_reach_entry *)a;
    const m3_reach_entry *y = (const m3_reach_entry *)b;
    int c = strcmp(x->unit_id, y->unit_id);
    if (c != 0) return c;
    if (x->unit_version < y->unit_version) return -1;
    if (x->unit_version > y->unit_version) return 1;
    return 0;
}

uint64_t m3_um_reachable_hash(const m3_reach_entry *entries, size_t count) {
    m3_reach_entry *e = NULL;
    buf b;
    memset(&b, 0, sizeof(b));
    if (count == 0u) return LVMPS_UNIT_REACHABLE_HASH_EMPTY;
    e = (m3_reach_entry *)malloc(sizeof(*e) * count);
    if (e == NULL) return 0u;
    memcpy(e, entries, sizeof(*e) * count);
    qsort(e, count, sizeof(*e), cmp_reach);
    for (size_t i = 0; i < count; i++) {
        b_str(&b, e[i].unit_id);
        b_u64(&b, e[i].unit_version);
        b_u64(&b, e[i].content_hash);
    }
    uint64_t h = fnv(b.p, b.len);
    free(e);
    free(b.p);
    return h;
}

/* Independent protocol/group canonical hash model (O1). */
#include "m3_proto_model.h"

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

static void b_raw(buf *b, const void *data, size_t n) {
    b_reserve(b, n);
    if (b->oom) return;
    memcpy(b->p + b->len, data, n);
    b->len += n;
}

static void b_u32(buf *b, uint32_t v) {
    uint8_t x[4];
    x[0] = (uint8_t)(v & 0xffu);
    x[1] = (uint8_t)((v >> 8) & 0xffu);
    x[2] = (uint8_t)((v >> 16) & 0xffu);
    x[3] = (uint8_t)((v >> 24) & 0xffu);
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

static int cmp_method_content(const void *a, const void *b) {
    const lv_protocol_method *x = (const lv_protocol_method *)a;
    const lv_protocol_method *y = (const lv_protocol_method *)b;
    int c = strcmp(x->name, y->name);
    if (c != 0) return c;
    return strcmp(x->signature, y->signature);
}

static int cmp_method_iface(const void *a, const void *b) {
    const lv_protocol_method *x = (const lv_protocol_method *)a;
    const lv_protocol_method *y = (const lv_protocol_method *)b;
    int c = strcmp(x->signature, y->signature);
    if (c != 0) return c;
    return strcmp(x->name, y->name);
}

static int cmp_cap(const void *a, const void *b) {
    const lv_protocol_capability *x = (const lv_protocol_capability *)a;
    const lv_protocol_capability *y = (const lv_protocol_capability *)b;
    return strcmp(x->name, y->name);
}

uint64_t m3_pm_interface_hash(const lv_protocol_definition *def) {
    lv_protocol_method *m;
    buf b;
    memset(&b, 0, sizeof(b));
    if (def == NULL || def->method_count == 0u) return fnv("", 0u);
    m = (lv_protocol_method *)malloc(sizeof(*m) * def->method_count);
    if (m == NULL) return 0u;
    memcpy(m, def->methods, sizeof(*m) * def->method_count);
    qsort(m, def->method_count, sizeof(*m), cmp_method_iface);
    for (uint32_t i = 0; i < def->method_count; i++) {
        b_str(&b, m[i].signature);
    }
    uint64_t h = fnv(b.p, b.len);
    free(m);
    free(b.p);
    return h;
}

uint64_t m3_pm_content_hash(const lv_protocol_definition *def) {
    lv_protocol_method *m = NULL;
    lv_protocol_capability *c = NULL;
    buf b;
    memset(&b, 0, sizeof(b));
    if (def == NULL) return 0u;
    if (def->method_count > 0u) {
        m = (lv_protocol_method *)malloc(sizeof(*m) * def->method_count);
        if (m == NULL) return 0u;
        memcpy(m, def->methods, sizeof(*m) * def->method_count);
        qsort(m, def->method_count, sizeof(*m), cmp_method_content);
    }
    if (def->capability_count > 0u) {
        c = (lv_protocol_capability *)malloc(sizeof(*c) * def->capability_count);
        if (c == NULL) { free(m); return 0u; }
        memcpy(c, def->capabilities, sizeof(*c) * def->capability_count);
        qsort(c, def->capability_count, sizeof(*c), cmp_cap);
    }
    uint64_t iface = m3_pm_interface_hash(def);
    b_raw(&b, LVMPS_PROTOCOL_CONTENT_MAGIC, 8u);
    b_u32(&b, def->definition_format);
    b_u32(&b, def->encoding_version);
    b_u32(&b, LVMPS_PROTOCOL_CONTRACT_VERSION);
    b_str(&b, def->protocol_id);
    b_u64(&b, def->protocol_version);
    b_u32(&b, def->major);
    b_u32(&b, def->minor);
    b_u32(&b, def->handover_class);
    b_u32(&b, 0u);
    b_u32(&b, def->method_count);
    for (uint32_t i = 0; i < def->method_count; i++) {
        b_str(&b, m[i].name);
        b_str(&b, m[i].signature);
        b_u32(&b, m[i].flags);
        b_u32(&b, m[i].effect_kind);
    }
    b_u32(&b, def->capability_count);
    for (uint32_t i = 0; i < def->capability_count; i++) {
        b_str(&b, c[i].name);
        b_u64(&b, c[i].name_hash);
        b_u32(&b, c[i].flags);
    }
    b_str(&b, def->semantics.applicable_scope);
    b_str(&b, def->semantics.io);
    b_str(&b, def->semantics.pre_post);
    b_str(&b, def->semantics.timing);
    b_str(&b, def->semantics.effects);
    b_str(&b, def->semantics.ownership);
    b_str(&b, def->semantics.observation);
    b_u64(&b, iface);
    uint64_t h = fnv(b.p, b.len);
    free(m);
    free(c);
    free(b.p);
    return h;
}

typedef struct greq_key {
    const lv_group_protocol_req *r;
} greq_key;

static int cmp_greq(const void *a, const void *b) {
    const greq_key *x = (const greq_key *)a;
    const greq_key *y = (const greq_key *)b;
    int c = strcmp(x->r->protocol_id, y->r->protocol_id);
    if (c != 0) return c;
    if (x->r->content_hash < y->r->content_hash) return -1;
    if (x->r->content_hash > y->r->content_hash) return 1;
    if (x->r->protocol_version < y->r->protocol_version) return -1;
    if (x->r->protocol_version > y->r->protocol_version) return 1;
    return 0;
}

static int cmp_strp(const void *a, const void *b) {
    const char *x = *(const char *const *)a;
    const char *y = *(const char *const *)b;
    return strcmp(x, y);
}

static int cmp_pin(const void *a, const void *b) {
    const lv_type_pin *x = (const lv_type_pin *)a;
    const lv_type_pin *y = (const lv_type_pin *)b;
    if (x->type_id < y->type_id) return -1;
    if (x->type_id > y->type_id) return 1;
    if (x->type_version < y->type_version) return -1;
    if (x->type_version > y->type_version) return 1;
    return 0;
}

uint64_t m3_pm_group_hash(const lv_module_group *g) {
    buf b;
    greq_key *reqs = NULL;
    lv_type_pin *pins = NULL;
    const char **conf = NULL;
    memset(&b, 0, sizeof(b));
    if (g == NULL) return 0u;
    if (g->protocol_count > 0u) {
        reqs = (greq_key *)malloc(sizeof(*reqs) * g->protocol_count);
        if (reqs == NULL) return 0u;
        for (uint32_t i = 0; i < g->protocol_count; i++) reqs[i].r = &g->protocols[i];
        qsort(reqs, g->protocol_count, sizeof(*reqs), cmp_greq);
    }
    if (g->required_type_count > 0u) {
        pins = (lv_type_pin *)malloc(sizeof(*pins) * g->required_type_count);
        if (pins == NULL) { free(reqs); return 0u; }
        memcpy(pins, g->required_types, sizeof(*pins) * g->required_type_count);
        qsort(pins, g->required_type_count, sizeof(*pins), cmp_pin);
    }
    if (g->conflict_count > 0u) {
        conf = (const char **)malloc(sizeof(*conf) * g->conflict_count);
        if (conf == NULL) { free(reqs); free(pins); return 0u; }
        memcpy(conf, g->conflict_protocol_ids, sizeof(*conf) * g->conflict_count);
        qsort(conf, g->conflict_count, sizeof(*conf), cmp_strp);
    }
    b_raw(&b, LVMPS_PROTOCOL_GROUP_MAGIC, 8u);
    b_u32(&b, LVMPS_PROTOCOL_GROUP_FORMAT_V1);
    b_u32(&b, LVMPS_PROTOCOL_CONTRACT_VERSION);
    b_str(&b, g->group_id);
    b_u64(&b, g->group_version);
    b_u32(&b, g->match_mode);
    b_u32(&b, g->flags);
    b_u32(&b, g->protocol_count);
    for (uint32_t i = 0; i < g->protocol_count; i++) {
        const lv_group_protocol_req *r = reqs[i].r;
        b_str(&b, r->protocol_id);
        b_u64(&b, r->protocol_version);
        b_u64(&b, r->content_hash);
        b_u32(&b, r->flags);
        b_u32(&b, r->required_capability_count);
        const char **caps = NULL;
        if (r->required_capability_count > 0u) {
            caps = (const char **)malloc(sizeof(*caps) * r->required_capability_count);
            if (caps != NULL) {
                memcpy(caps, r->required_capabilities,
                       sizeof(*caps) * r->required_capability_count);
                qsort(caps, r->required_capability_count, sizeof(*caps), cmp_strp);
                for (uint32_t k = 0; k < r->required_capability_count; k++) {
                    b_str(&b, caps[k]);
                }
                free(caps);
            }
        }
    }
    b_u32(&b, g->required_type_count);
    for (uint32_t i = 0; i < g->required_type_count; i++) {
        b_u64(&b, pins[i].type_id);
        b_u64(&b, pins[i].type_version);
        b_u64(&b, pins[i].content_hash);
        b_u64(&b, 0u);
    }
    b_u32(&b, g->conflict_count);
    for (uint32_t i = 0; i < g->conflict_count; i++) {
        b_str(&b, conf[i]);
    }
    uint64_t h = fnv(b.p, b.len);
    free(reqs);
    free(pins);
    free(conf);
    free(b.p);
    return h;
}

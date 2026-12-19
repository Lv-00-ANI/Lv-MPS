/* lv-MPS v1.11 update record codecs and canonical hashes (internal). */
#include "internal/update/update_internal.h"
#include <stdlib.h>
#include <string.h>

typedef struct wr_buf { uint8_t *p; size_t len, cap; int bad; } wr_buf;
typedef struct rd_buf { const uint8_t *p; size_t len, pos; int bad; } rd_buf;

static void wr_reserve(wr_buf *w, size_t add)
{
    size_t need;
    size_t ncap;
    uint8_t *np;
    if (w->bad) return;
    if (add > (size_t)-1 - w->len) { w->bad = 1; return; }
    need = w->len + add;
    if (need <= w->cap) return;
    ncap = w->cap == 0u ? 128u : w->cap;
    while (ncap < need) {
        if (ncap > ((size_t)-1) / 2u) { w->bad = 1; return; }
        ncap *= 2u;
    }
    np = (uint8_t *)realloc(w->p, ncap);
    if (np == NULL) { w->bad = 1; return; }
    w->p = np; w->cap = ncap;
}
static void wr_put(wr_buf *w, const void *d, size_t n)
{
    if (n == 0u) return;
    wr_reserve(w, n);
    if (w->bad) return;
    memcpy(w->p + w->len, d, n); w->len += n;
}
static void wr_u32(wr_buf *w, uint32_t v)
{
    uint8_t b[4];
    b[0] = (uint8_t)(v & 0xFFu); b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu); b[3] = (uint8_t)((v >> 24) & 0xFFu);
    wr_put(w, b, 4u);
}
static void wr_u64(wr_buf *w, uint64_t v)
{
    uint8_t b[8]; int i;
    for (i = 0; i < 8; ++i) b[i] = (uint8_t)((v >> (8 * i)) & 0xFFu);
    wr_put(w, b, 8u);
}
static void wr_str(wr_buf *w, const char *s)
{
    size_t n;
    if (s == NULL) { wr_u32(w, 0xFFFFFFFFu); return; }
    n = strlen(s);
    if (n > 0xFFFFFFFEu) { w->bad = 1; return; }
    wr_u32(w, (uint32_t)n); wr_put(w, s, n);
}
static void wr_digest(wr_buf *w, const lv_digest *d)
{
    wr_u32(w, d->algorithm); wr_u32(w, d->reserved); wr_put(w, d->bytes, 32u);
}
static void wr_ev(wr_buf *w, const lv_evidence *e)
{
    wr_u32(w, e->kind); wr_u32(w, e->version); wr_u32(w, e->flags);
    wr_u32(w, e->reserved); wr_u64(w, e->digest);
    if (e->len > 0xFFFFFFFFu || (e->len > 0u && e->data == NULL)) { w->bad = 1; return; }
    wr_u32(w, (uint32_t)e->len); wr_put(w, e->data, e->len);
}
static void wr_take(rd_buf *r, void *d, size_t n)
{
    if (r->bad || n > r->len - r->pos) { r->bad = 1; return; }
    if (n > 0u) memcpy(d, r->p + r->pos, n);
    r->pos += n;
}
static uint32_t rd_u32(rd_buf *r)
{
    uint8_t b[4];
    wr_take(r, b, 4u);
    if (r->bad) return 0u;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}
static uint64_t rd_u64(rd_buf *r)
{
    uint8_t b[8]; uint64_t v = 0u; int i;
    wr_take(r, b, 8u);
    if (r->bad) return 0u;
    for (i = 0; i < 8; ++i) v |= ((uint64_t)b[i]) << (8 * i);
    return v;
}
static char *rd_str(rd_buf *r)
{
    uint32_t n = rd_u32(r);
    char *s;
    if (r->bad) return NULL;
    if (n == 0xFFFFFFFFu) return NULL;
    if ((size_t)n > r->len - r->pos) { r->bad = 1; return NULL; }
    s = (char *)malloc((size_t)n + 1u);
    if (s == NULL) { r->bad = 1; return NULL; }
    if (n > 0u) memcpy(s, r->p + r->pos, n);
    s[n] = 0;
    r->pos += (size_t)n;
    return s;
}
static void rd_digest(rd_buf *r, lv_digest *d)
{
    memset(d, 0, sizeof(*d));
    d->algorithm = rd_u32(r); d->reserved = rd_u32(r);
    wr_take(r, d->bytes, 32u);
}
static void rd_ev(rd_buf *r, lv_evidence *e)
{
    uint32_t n;
    memset(e, 0, sizeof(*e));
    e->kind = rd_u32(r); e->version = rd_u32(r); e->flags = rd_u32(r);
    e->reserved = rd_u32(r); e->digest = rd_u64(r);
    n = rd_u32(r);
    if (r->bad) return;
    if ((size_t)n > r->len - r->pos) { r->bad = 1; return; }
    if (n > 0u) {
        uint8_t *d = (uint8_t *)malloc(n);
        if (d == NULL) { r->bad = 1; return; }
        wr_take(r, d, n);
        e->data = d; e->len = n;
    }
}
static void wr_rule(wr_buf *w, const lv_update_rule_ref *x)
{
    wr_u64(w, x->rule_generation); wr_str(w, x->image_commit);
    wr_str(w, x->rules_ref); wr_u64(w, x->rules_content_hash);
    wr_u64(w, x->kernel_auth_ref); wr_u64(w, x->kernel_auth_binding_hash);
    wr_u64(w, x->kernel_auth_provider_version); wr_u64(w, x->base_types_hash);
    wr_u64(w, x->base_checkers_hash);
}
static int rd_rule(rd_buf *r, lv_update_rule_ref *x)
{
    memset(x, 0, sizeof(*x));
    x->struct_size = (uint32_t)sizeof(*x);
    x->rule_generation = rd_u64(r);
    x->image_commit = rd_str(r);
    x->rules_ref = rd_str(r);
    x->rules_content_hash = rd_u64(r);
    x->kernel_auth_ref = rd_u64(r);
    x->kernel_auth_binding_hash = rd_u64(r);
    x->kernel_auth_provider_version = rd_u64(r);
    x->base_types_hash = rd_u64(r);
    x->base_checkers_hash = rd_u64(r);
    return r->bad ? 0 : 1;
}
static void wr_ev_item(wr_buf *w, const upd_evidence_item *it)
{
    wr_u32(w, it->criterion); wr_u32(w, it->ok);
    wr_str(w, it->name); wr_str(w, it->ref); wr_str(w, it->detail);
    wr_u32(w, it->has_digest);
    if (it->has_digest) wr_digest(w, &it->digest);
    wr_ev(w, &it->evidence);
}
static int rd_ev_item(rd_buf *r, upd_evidence_item *it)
{
    memset(it, 0, sizeof(*it));
    it->criterion = rd_u32(r); it->ok = rd_u32(r);
    it->name = rd_str(r); it->ref = rd_str(r); it->detail = rd_str(r);
    it->has_digest = rd_u32(r);
    if (it->has_digest) rd_digest(r, &it->digest);
    rd_ev(r, &it->evidence);
    if (r->bad) return 0;
    if (it->evidence.len > 0u) {
        it->ev_data = (uint8_t *)it->evidence.data;
        it->ev_len = it->evidence.len;
    }
    return 1;
}

/* ------------------------------------------------- canonical hashes */
typedef struct hash64 { uint64_t h; } hash64;
static void h64_init(hash64 *x) { x->h = UINT64_C(0xcbf29ce484222325); }
static void h64_bytes(hash64 *x, const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    size_t i;
    for (i = 0u; i < n; ++i) { x->h ^= (uint64_t)b[i]; x->h *= UINT64_C(0x100000001b3); }
}
static void h64_u32(hash64 *x, uint32_t v)
{
    uint8_t b[4]; b[0]=(uint8_t)v; b[1]=(uint8_t)(v>>8); b[2]=(uint8_t)(v>>16);
    b[3]=(uint8_t)(v>>24); h64_bytes(x, b, 4u);
}
static void h64_str(hash64 *x, const char *s)
{
    uint32_t n = s == NULL ? 0u : (uint32_t)strlen(s);
    h64_u32(x, n); if (n > 0u) h64_bytes(x, s, (size_t)n);
}
static void h64_digest(hash64 *x, const lv_digest *d)
{
    h64_u32(x, d->algorithm); h64_u32(x, d->reserved); h64_bytes(x, d->bytes, 32u);
}
static int a2_cmp(const void *a, const void *b)
{
    const lv_update_a2_item *const *ia = (const lv_update_a2_item *const *)a;
    const lv_update_a2_item *const *ib = (const lv_update_a2_item *const *)b;
    return strcmp((*ia)->item_id != NULL ? (*ia)->item_id : "",
                  (*ib)->item_id != NULL ? (*ib)->item_id : "");
}
lv_err upd_a2_contract_hash(const lv_update_a2_contract *contract,
                            uint64_t *out_hash)
{
    const lv_update_a2_item **sorted;
    hash64 h;
    uint32_t i;
    if (contract == NULL || out_hash == NULL || contract->item_count == 0u ||
        contract->item_count > LVMPS_UPDATE_MAX_A2_ITEMS || contract->items == NULL) {
        return LV_E_INTERNAL;
    }
    sorted = (const lv_update_a2_item **)calloc(contract->item_count,
                                                sizeof(*sorted));
    if (sorted == NULL) return LV_E_ARENA_FULL;
    for (i = 0u; i < contract->item_count; ++i) sorted[i] = &contract->items[i];
    qsort(sorted, contract->item_count, sizeof(*sorted), a2_cmp);
    h64_init(&h);
    h64_u32(&h, contract->item_count);
    for (i = 0u; i < contract->item_count; ++i) {
        const lv_update_a2_item *it = sorted[i];
        h64_u32(&h, it->kind); h64_u32(&h, it->required);
        h64_str(&h, it->item_id); h64_str(&h, it->expectation);
        h64_str(&h, it->expected_ref);
        h64_u32(&h, it->has_expected_digest ? 1u : 0u);
        if (it->has_expected_digest) h64_digest(&h, &it->expected_digest);
    }
    free(sorted);
    *out_hash = h.h;
    return LV_OK;
}

int upd_a2_contract_equal(const lv_update_a2_contract *a,
                          const lv_update_a2_contract *b)
{
    const lv_update_a2_item **sa;
    const lv_update_a2_item **sb;
    uint32_t i; int eq = 1;
    if (a == NULL || b == NULL) return 0;
    if (a->item_count != b->item_count || a->item_count == 0u ||
        a->rule_generation != b->rule_generation ||
        a->contract_hash != b->contract_hash) return 0;
    sa = (const lv_update_a2_item **)calloc(a->item_count, sizeof(*sa));
    sb = (const lv_update_a2_item **)calloc(b->item_count, sizeof(*sb));
    if (sa == NULL || sb == NULL) { free(sa); free(sb); return 0; }
    for (i = 0u; i < a->item_count; ++i) { sa[i] = &a->items[i]; sb[i] = &b->items[i]; }
    qsort(sa, a->item_count, sizeof(*sa), a2_cmp);
    qsort(sb, b->item_count, sizeof(*sb), a2_cmp);
    for (i = 0u; i < a->item_count && eq; ++i) {
        const lv_update_a2_item *x = sa[i]; const lv_update_a2_item *y = sb[i];
        const char *xs = x->item_id != NULL ? x->item_id : "";
        const char *ys = y->item_id != NULL ? y->item_id : "";
        const char *xe = x->expectation != NULL ? x->expectation : "";
        const char *ye = y->expectation != NULL ? y->expectation : "";
        const char *xr = x->expected_ref != NULL ? x->expected_ref : "";
        const char *yr = y->expected_ref != NULL ? y->expected_ref : "";
        if (x->kind != y->kind || x->required != y->required ||
            strcmp(xs, ys) != 0 || strcmp(xe, ye) != 0 || strcmp(xr, yr) != 0 ||
            (x->has_expected_digest != 0u) != (y->has_expected_digest != 0u)) { eq = 0; break; }
        if (x->has_expected_digest &&
            (x->expected_digest.algorithm != y->expected_digest.algorithm ||
             x->expected_digest.reserved != y->expected_digest.reserved ||
             memcmp(x->expected_digest.bytes, y->expected_digest.bytes, 32u) != 0)) eq = 0;
    }
    free(sa); free(sb);
    return eq;
}

static int art_cmp(const void *a, const void *b)
{
    const lv_artifact *const *ia = (const lv_artifact *const *)a;
    const lv_artifact *const *ib = (const lv_artifact *const *)b;
    const char *na = ((*ia)->name != NULL) ? (*ia)->name : "";
    const char *nb = ((*ib)->name != NULL) ? (*ib)->name : "";
    return strcmp(na, nb);
}

lv_err upd_artifact_set_digest(const lv_program_image *image,
                               uint64_t *out_digest)
{
    const lv_artifact **sorted;
    hash64 h;
    uint32_t i;
    if (image == NULL || out_digest == NULL) return LV_E_INTERNAL;
    if (image->artifact_count > 0u && image->artifacts == NULL) return LV_E_INTERNAL;
    sorted = (const lv_artifact **)calloc(image->artifact_count == 0u ? 1u : image->artifact_count,
                                          sizeof(*sorted));
    if (sorted == NULL) return LV_E_ARENA_FULL;
    for (i = 0u; i < image->artifact_count; ++i) sorted[i] = &image->artifacts[i];
    qsort(sorted, image->artifact_count, sizeof(*sorted), art_cmp);
    h64_init(&h); h64_u32(&h, image->artifact_count);
    for (i = 0u; i < image->artifact_count; ++i) {
        if (i > 0u && strcmp(sorted[i - 1]->name, sorted[i]->name) == 0) {
            free(sorted); return LV_E_TYPE_MISMATCH;
        }
        h64_str(&h, sorted[i]->name); h64_digest(&h, &sorted[i]->digest);
    }
    free(sorted);
    *out_digest = h.h;
    return LV_OK;
}

/* ------------------------------------------------------ record payloads */

static void wr_attempt_payload(wr_buf *w, const upd_attempt *a)
{
    const lv_update_attempt *p = &a->pub;
    uint32_t i;
    wr_u64(w, p->attempt_id); wr_u32(w, p->flags); wr_u32(w, p->state);
    wr_u32(w, p->checks_passed); wr_u32(w, p->checks_failed);
    wr_u32(w, p->checks_run); wr_u32(w, p->reserved);
    wr_u64(w, p->old_generation); wr_u64(w, p->new_generation);
    wr_u64(w, p->old_rule_generation); wr_u64(w, p->new_rule_generation);
    wr_u64(w, p->old_kernel_auth_ref); wr_u64(w, p->new_kernel_auth_ref);
    wr_u32(w, p->compat_class); wr_u32(w, p->a3_class);
    wr_u64(w, p->a2_contract_hash);
    wr_u32(w, p->candidate_rules_active); wr_u32(w, p->old_generation_retained);
    wr_u32(w, p->active_generation_after); wr_u32(w, (uint32_t)p->last_error);
    wr_u32(w, (uint32_t)p->reason);
    wr_u64(w, p->reserved2);
    wr_u64(w, a->old_rules_content_hash); wr_u64(w, a->artifact_set_digest);
    wr_u32(w, a->candidate_flags); wr_u32(w, a->persisted_rev);
    wr_str(w, a->s_old_image_commit); wr_str(w, a->s_new_image_commit);
    wr_str(w, a->s_staging_path); wr_str(w, a->s_deployment_id);
    wr_str(w, a->s_commit_ref); wr_str(w, a->s_detail);
    wr_str(w, a->s_old_rules_ref); wr_str(w, a->s_new_rules_ref);
    wr_str(w, a->s_environment); wr_str(w, a->s_withdraw_reason);
    wr_u64(w, p->created_at.ns); wr_u64(w, p->created_at.boot_generation);
    wr_u64(w, p->updated_at.ns); wr_u64(w, p->updated_at.boot_generation);
    wr_ev(w, &p->evidence);
    wr_rule(w, &a->new_rules); wr_rule(w, &a->old_rules);
    wr_u32(w, a->item_count);
    for (i = 0u; i < a->item_count; ++i) wr_ev_item(w, &a->items[i]);
}

static lv_err attempt_decode_payload(rd_buf *r, upd_attempt *a)
{
    lv_update_attempt *p = &a->pub;
    uint32_t i;
    memset(a, 0, sizeof(*a));
    p->struct_size = (uint32_t)sizeof(*p);
    p->attempt_id = rd_u64(r); p->flags = rd_u32(r); p->state = rd_u32(r);
    p->checks_passed = rd_u32(r); p->checks_failed = rd_u32(r);
    p->checks_run = rd_u32(r); p->reserved = rd_u32(r);
    p->old_generation = rd_u64(r); p->new_generation = rd_u64(r);
    p->old_rule_generation = rd_u64(r); p->new_rule_generation = rd_u64(r);
    p->old_kernel_auth_ref = rd_u64(r); p->new_kernel_auth_ref = rd_u64(r);
    p->compat_class = rd_u32(r); p->a3_class = rd_u32(r);
    p->a2_contract_hash = rd_u64(r);
    p->candidate_rules_active = rd_u32(r); p->old_generation_retained = rd_u32(r);
    p->active_generation_after = rd_u32(r); p->last_error = (lv_err)rd_u32(r);
    p->reason = (lv_reason)rd_u32(r);
    p->reserved2 = rd_u64(r);
    a->old_rules_content_hash = rd_u64(r); a->artifact_set_digest = rd_u64(r);
    a->candidate_flags = rd_u32(r); a->persisted_rev = rd_u32(r);
    a->s_old_image_commit = rd_str(r); a->s_new_image_commit = rd_str(r);
    a->s_staging_path = rd_str(r); a->s_deployment_id = rd_str(r);
    a->s_commit_ref = rd_str(r); a->s_detail = rd_str(r);
    a->s_old_rules_ref = rd_str(r); a->s_new_rules_ref = rd_str(r);
    a->s_environment = rd_str(r); a->s_withdraw_reason = rd_str(r);
    p->created_at.ns = rd_u64(r); p->created_at.boot_generation = rd_u64(r);
    p->updated_at.ns = rd_u64(r); p->updated_at.boot_generation = rd_u64(r);
    rd_ev(r, &p->evidence);
    if (!rd_rule(r, &a->new_rules)) { upd_attempt_free(a); return LV_E_TYPE_MISMATCH; }
    if (!rd_rule(r, &a->old_rules)) { upd_attempt_free(a); return LV_E_TYPE_MISMATCH; }
    a->item_count = rd_u32(r);
    if (r->bad || a->item_count > LVMPS_UPDATE_MAX_EVIDENCE_ITEMS) {
        upd_attempt_free(a); return LV_E_TYPE_MISMATCH;
    }
    if (a->item_count > 0u) {
        a->items = (upd_evidence_item *)calloc(a->item_count, sizeof(*a->items));
        if (a->items == NULL) { a->item_count = 0u; upd_attempt_free(a); return LV_E_ARENA_FULL; }
        a->item_cap = a->item_count;
        for (i = 0u; i < a->item_count; ++i) {
            if (!rd_ev_item(r, &a->items[i])) { a->item_count = i; upd_attempt_free(a); return LV_E_TYPE_MISMATCH; }
        }
    }
    if (r->bad) { upd_attempt_free(a); return LV_E_TYPE_MISMATCH; }
    upd_attempt_sync_pub(a);
    return LV_OK;
}

static void wr_gen_payload(wr_buf *w, const upd_gen *g)
{
    const lv_update_generation *p = &g->pub;
    wr_u32(w, p->state); wr_u32(w, p->flags); wr_u32(w, p->reserved);
    wr_u32(w, p->can_serve_independently); wr_u32(w, p->responsibilities_complete);
    wr_u32(w, p->old_generation_retained); wr_u32(w, p->reserved2);
    wr_u64(w, p->generation); wr_u64(w, p->previous_generation);
    wr_u64(w, p->rollback_of_generation); wr_u64(w, p->artifact_set_digest);
    wr_str(w, g->s_image_commit); wr_str(w, g->s_commit_ref);
    wr_rule(w, &g->rules);
    wr_u64(w, p->committed_at.ns); wr_u64(w, p->committed_at.boot_generation);
    wr_u64(w, p->released_at.ns); wr_u64(w, p->released_at.boot_generation);
    wr_ev(w, &g->evidence);
}

static lv_err gen_decode_payload(rd_buf *r, upd_gen *g)
{
    lv_update_generation *p = &g->pub;
    memset(g, 0, sizeof(*g));
    p->struct_size = (uint32_t)sizeof(*p);
    p->state = rd_u32(r); p->flags = rd_u32(r); p->reserved = rd_u32(r);
    p->can_serve_independently = rd_u32(r); p->responsibilities_complete = rd_u32(r);
    p->old_generation_retained = rd_u32(r); p->reserved2 = rd_u32(r);
    p->generation = rd_u64(r); p->previous_generation = rd_u64(r);
    p->rollback_of_generation = rd_u64(r); p->artifact_set_digest = rd_u64(r);
    g->s_image_commit = rd_str(r); g->s_commit_ref = rd_str(r);
    if (!rd_rule(r, &g->rules)) { upd_gen_free(g); return LV_E_TYPE_MISMATCH; }
    p->committed_at.ns = rd_u64(r); p->committed_at.boot_generation = rd_u64(r);
    p->released_at.ns = rd_u64(r); p->released_at.boot_generation = rd_u64(r);
    rd_ev(r, &g->evidence);
    if (r->bad) { upd_gen_free(g); return LV_E_TYPE_MISMATCH; }
    if (g->evidence.len > 0u) {
        g->ev_data = (uint8_t *)g->evidence.data; g->ev_len = g->evidence.len;
    }
    upd_gen_sync_pub(g);
    return LV_OK;
}

static lv_err wrap_record(const char *magic, uint32_t kind,
                          const uint8_t *payload, size_t plen,
                          uint8_t **out, size_t *out_len)
{
    wr_buf w; memset(&w, 0, sizeof(w));
    uint64_t sum = lvmps_fnv1a64(payload, plen);
    uint8_t *res; size_t total;
    wr_reserve(&w, 32u + plen);
    if (w.bad) { free(w.p); return LV_E_ARENA_FULL; }
    wr_put(&w, magic, 8u); wr_u32(&w, LVMPS_UPDATE_RECORD_FORMAT_V1);
    wr_u32(&w, kind); wr_u64(&w, (uint64_t)plen); wr_u64(&w, sum);
    wr_put(&w, payload, plen);
    if (w.bad) { free(w.p); return LV_E_ARENA_FULL; }
    total = w.len; res = w.p;
    *out = res; *out_len = total;
    return LV_OK;
}

static lv_err unwrap_record(const char *magic, uint32_t kind,
                            const uint8_t *buf, size_t len,
                            const uint8_t **payload, size_t *plen)
{
    uint64_t declared, sum, got;
    if (buf == NULL || len < 32u || memcmp(buf, magic, 8u) != 0) return LV_E_TYPE_MISMATCH;
    if (buf[8] != 1u || buf[9] != 0u || buf[10] != 0u || buf[11] != 0u) return LV_E_TYPE_MISMATCH;
    if (buf[12] != (uint8_t)(kind & 0xFFu) || buf[13] != 0u || buf[14] != 0u || buf[15] != 0u) return LV_E_TYPE_MISMATCH;
    { uint64_t v = 0u; int i; for (i=0;i<8;++i) v |= ((uint64_t)buf[16+i]) << (8*i); declared = v; }
    { uint64_t v = 0u; int i; for (i=0;i<8;++i) v |= ((uint64_t)buf[24+i]) << (8*i); sum = v; }
    if (declared > (uint64_t)(len - 32u) || (size_t)declared != len - 32u) return LV_E_TYPE_MISMATCH;
    got = lvmps_fnv1a64(buf + 32u, (size_t)declared);
    if (got != sum) return LV_E_TYPE_MISMATCH;
    *payload = buf + 32u; *plen = (size_t)declared;
    return LV_OK;
}

lv_err upd_attempt_encode(const upd_attempt *a, uint8_t **out, size_t *out_len)
{
    wr_buf w; lv_err err;
    if (a == NULL || out == NULL || out_len == NULL) return LV_E_INTERNAL;
    memset(&w, 0, sizeof(w));
    wr_attempt_payload(&w, a);
    if (w.bad) { free(w.p); return LV_E_ARENA_FULL; }
    err = wrap_record(LVMPS_UPDATE_RECORD_MAGIC, LVMPS_UPDATE_RECORD_KIND_ATTEMPT,
                      w.p, w.len, out, out_len);
    free(w.p);
    return err;
}

lv_err upd_attempt_decode(const uint8_t *buf, size_t len, upd_attempt *out)
{
    const uint8_t *pl = NULL; size_t plen = 0u; lv_err err; rd_buf r;
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    err = unwrap_record(LVMPS_UPDATE_RECORD_MAGIC, LVMPS_UPDATE_RECORD_KIND_ATTEMPT,
                        buf, len, &pl, &plen);
    if (err != LV_OK) return err;
    r.p = pl; r.len = plen; r.pos = 0u; r.bad = 0;
    err = attempt_decode_payload(&r, out);
    if (err != LV_OK) return err;
    if (r.pos != r.len) { upd_attempt_free(out); return LV_E_TYPE_MISMATCH; }
    return LV_OK;
}

lv_err upd_gen_encode(const upd_gen *g, uint8_t **out, size_t *out_len)
{
    wr_buf w; lv_err err;
    if (g == NULL || out == NULL || out_len == NULL) return LV_E_INTERNAL;
    memset(&w, 0, sizeof(w)); wr_gen_payload(&w, g);
    if (w.bad) { free(w.p); return LV_E_ARENA_FULL; }
    err = wrap_record(LVMPS_UPDATE_RECORD_MAGIC, LVMPS_UPDATE_RECORD_KIND_GENERATION,
                      w.p, w.len, out, out_len);
    free(w.p);
    return err;
}

lv_err upd_gen_decode(const uint8_t *buf, size_t len, upd_gen *out)
{
    const uint8_t *pl = NULL; size_t plen = 0u; lv_err err; rd_buf r;
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    err = unwrap_record(LVMPS_UPDATE_RECORD_MAGIC, LVMPS_UPDATE_RECORD_KIND_GENERATION,
                        buf, len, &pl, &plen);
    if (err != LV_OK) return err;
    r.p = pl; r.len = plen; r.pos = 0u; r.bad = 0;
    err = gen_decode_payload(&r, out);
    if (err != LV_OK) return err;
    if (r.pos != r.len) { upd_gen_free(out); return LV_E_TYPE_MISMATCH; }
    return LV_OK;
}

lv_err upd_state_encode(const upd_state_view *v, uint8_t **out, size_t *out_len)
{
    wr_buf w; lv_err err; uint32_t i;
    if (v == NULL || out == NULL || out_len == NULL) return LV_E_INTERNAL;
    memset(&w, 0, sizeof(w));
    wr_u64(&w, v->active_generation); wr_u32(&w, v->count); wr_u32(&w, 0u);
    for (i = 0u; i < v->count; ++i) wr_gen_payload(&w, &v->gens[i]);
    if (w.bad) { free(w.p); return LV_E_ARENA_FULL; }
    err = wrap_record(LVMPS_UPDATE_STATE_MAGIC, 0u, w.p, w.len, out, out_len);
    free(w.p);
    return err;
}

lv_err upd_state_decode(const uint8_t *buf, size_t len, upd_state_view *out)
{
    const uint8_t *pl = NULL; size_t plen = 0u; lv_err err; rd_buf r;
    uint32_t i;
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    err = unwrap_record(LVMPS_UPDATE_STATE_MAGIC, 0u, buf, len, &pl, &plen);
    if (err != LV_OK) return err;
    r.p = pl; r.len = plen; r.pos = 0u; r.bad = 0;
    out->active_generation = rd_u64(&r); out->count = rd_u32(&r);
    (void)rd_u32(&r);
    if (r.bad || out->count > LVMPS_UPDATE_MAX_RETAINED + 64u) {
        upd_state_view_free(out); return LV_E_TYPE_MISMATCH;
    }
    if (out->count > 0u) {
        out->gens = (upd_gen *)calloc(out->count, sizeof(*out->gens));
        if (out->gens == NULL) { out->count = 0u; return LV_E_ARENA_FULL; }
        for (i = 0u; i < out->count; ++i) {
            if (gen_decode_payload(&r, &out->gens[i]) != LV_OK) {
                out->count = i; upd_state_view_free(out); return LV_E_TYPE_MISMATCH;
            }
        }
    }
    if (r.bad || r.pos != r.len) { upd_state_view_free(out); return LV_E_TYPE_MISMATCH; }
    return LV_OK;
}

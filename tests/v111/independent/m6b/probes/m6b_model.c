/* M6b independent oracle model implementation. */
#include "m6b_model.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------------------------------------------------------------- FNV-1a 64 */
uint64_t m6bv_fnv1a64(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

/* ------------------------------------------------------------------ SHA-256 */
typedef struct m6bv_sha256_ctx {
    uint32_t h[8];
    uint64_t bits;
    uint8_t buf[64];
    size_t used;
} m6bv_sha256_ctx;

static uint32_t m6bv_rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static const uint32_t m6bv_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

static void m6bv_sha256_block(m6bv_sha256_ctx *s, const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = m6bv_rotr(w[i - 15], 7) ^ m6bv_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = m6bv_rotr(w[i - 2], 17) ^ m6bv_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3];
    uint32_t e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = m6bv_rotr(e, 6) ^ m6bv_rotr(e, 11) ^ m6bv_rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + m6bv_k[i] + w[i];
        uint32_t S0 = m6bv_rotr(a, 2) ^ m6bv_rotr(a, 13) ^ m6bv_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void m6bv_sha256_init(m6bv_sha256_ctx *s) {
    s->h[0] = 0x6a09e667u; s->h[1] = 0xbb67ae85u; s->h[2] = 0x3c6ef372u;
    s->h[3] = 0xa54ff53au; s->h[4] = 0x510e527fu; s->h[5] = 0x9b05688cu;
    s->h[6] = 0x1f83d9abu; s->h[7] = 0x5be0cd19u;
    s->bits = 0; s->used = 0;
}

static void m6bv_sha256_update(m6bv_sha256_ctx *s, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    s->bits += (uint64_t)len * 8u;
    while (len > 0) {
        size_t take = 64u - s->used;
        if (take > len) take = len;
        memcpy(s->buf + s->used, p, take);
        s->used += take; p += take; len -= take;
        if (s->used == 64u) { m6bv_sha256_block(s, s->buf); s->used = 0; }
    }
}

static void m6bv_sha256_final(m6bv_sha256_ctx *s, uint8_t out[32]) {
    uint8_t pad[72];
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    uint64_t bits = s->bits;
    size_t padlen = (s->used < 56u) ? (56u - s->used) : (120u - s->used);
    m6bv_sha256_update(s, pad, padlen);
    for (int i = 0; i < 8; i++) pad[i] = (uint8_t)(bits >> (56 - 8 * i));
    s->bits = 0;
    m6bv_sha256_update(s, pad, 8);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(s->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(s->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(s->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)s->h[i];
    }
}

void m6bv_sha256(const void *data, size_t len, uint8_t out[32]) {
    m6bv_sha256_ctx s;
    m6bv_sha256_init(&s);
    m6bv_sha256_update(&s, data, len);
    m6bv_sha256_final(&s, out);
}

int m6bv_sha256_file(const char *path, uint8_t out[32]) {
    int fd = open(path, 0);
    if (fd < 0) return -1;
    m6bv_sha256_ctx s;
    uint8_t buf[8192];
    ssize_t n;
    m6bv_sha256_init(&s);
    while ((n = read(fd, buf, sizeof(buf))) > 0) m6bv_sha256_update(&s, buf, (size_t)n);
    int bad = (n < 0);
    close(fd);
    if (bad) return -1;
    m6bv_sha256_final(&s, out);
    return 0;
}

void m6bv_digest_sha256(const void *data, size_t len, lv_digest *out) {
    memset(out, 0, sizeof(*out));
    out->algorithm = LVMPS_DIGEST_SHA256;
    m6bv_sha256(data, len, out->bytes);
}

int m6bv_digest_eq(const lv_digest *a, const lv_digest *b) {
    return a->algorithm == b->algorithm && a->reserved == b->reserved &&
           memcmp(a->bytes, b->bytes, sizeof(a->bytes)) == 0;
}

int m6bv_digest_is_zero(const lv_digest *d) {
    static const uint8_t z[32] = {0};
    return d->algorithm == 0 && d->reserved == 0 && memcmp(d->bytes, z, 32) == 0;
}

void m6bv_hex(const uint8_t *in, size_t n, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hx[in[i] >> 4];
        out[i * 2 + 1] = hx[in[i] & 0x0fu];
    }
    out[n * 2] = '\0';
}

size_t m6bv_first_diff(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen) {
    size_t n = alen < blen ? alen : blen;
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return i;
    }
    return (alen == blen) ? (size_t)-1 : n;
}

/* ------------------------------------------------- binding canonical bytes */
typedef struct m6bv_w {
    uint8_t *out;
    size_t cap;
    size_t len;
    int ok;
} m6bv_w;

static void m6bv_put_u32(m6bv_w *s, uint32_t v) {
    if (s->out != NULL) {
        if (s->len + 4u > s->cap) { s->ok = 0; return; }
        s->out[s->len + 0] = (uint8_t)(v & 0xffu);
        s->out[s->len + 1] = (uint8_t)((v >> 8) & 0xffu);
        s->out[s->len + 2] = (uint8_t)((v >> 16) & 0xffu);
        s->out[s->len + 3] = (uint8_t)((v >> 24) & 0xffu);
    }
    s->len += 4u;
}

static void m6bv_put_u64(m6bv_w *s, uint64_t v) {
    if (s->out != NULL) {
        if (s->len + 8u > s->cap) { s->ok = 0; return; }
        for (int i = 0; i < 8; i++) s->out[s->len + (size_t)i] = (uint8_t)((v >> (8 * i)) & 0xffu);
    }
    s->len += 8u;
}

static void m6bv_put_bytes(m6bv_w *s, const uint8_t *p, size_t n) {
    m6bv_put_u32(s, (uint32_t)n);
    if (n > 0u) {
        if (s->out != NULL) {
            if (s->len + n > s->cap) { s->ok = 0; return; }
            memcpy(s->out + s->len, p, n);
        }
        s->len += n;
    }
}

static void m6bv_put_raw(m6bv_w *s, const uint8_t *p, size_t n) {
    if (s->out != NULL) {
        if (s->len + n > s->cap) { s->ok = 0; return; }
        memcpy(s->out + s->len, p, n);
    }
    s->len += n;
}

static void m6bv_put_str(m6bv_w *s, const char *str) {
    size_t n = str != NULL ? strlen(str) : 0u;
    m6bv_put_bytes(s, (const uint8_t *)str, n);
}

static void m6bv_put_evidence(m6bv_w *s, const lv_evidence *ev) {
    m6bv_put_u32(s, ev->kind);
    m6bv_put_u32(s, ev->version);
    m6bv_put_u64(s, ev->digest);
    m6bv_put_bytes(s, ev->data, ev->len);
}

static void m6bv_put_cell(m6bv_w *s, const lv_cell_id *c) {
    m6bv_put_u64(s, c->realm);
    m6bv_put_u64(s, c->instance);
    m6bv_put_u64(s, c->generation);
}

static void m6bv_put_key(m6bv_w *s, const lv_binding_key *k) {
    m6bv_put_u32(s, k->scope);
    m6bv_put_u32(s, k->reserved);
    m6bv_put_u64(s, k->realm);
    m6bv_put_u64(s, k->domain);
    m6bv_put_cell(s, &k->cell);
    m6bv_put_u64(s, k->instance);
    m6bv_put_u64(s, k->component_id_hash);
    m6bv_put_u32(s, k->component_version);
    m6bv_put_u32(s, k->reserved2);
}

static void m6bv_put_payload(m6bv_w *s, const lv_binding_record *r) {
    switch (r->kind) {
    case LV_BINDING_KIND_AUTH_BINDING: {
        const lv_auth_binding_payload *a = &r->u.auth;
        m6bv_put_u32(s, a->auth_kind);
        m6bv_put_u32(s, a->authority);
        m6bv_put_u32(s, a->provider_path_class);
        m6bv_put_u32(s, a->provider_api_version);
        m6bv_put_u32(s, a->provider_version);
        m6bv_put_u32(s, a->provider_caps);
        m6bv_put_u64(s, a->provider_id_hash);
        m6bv_put_u64(s, a->issuer_id_hash);
        m6bv_put_cell(s, &a->issuer_cell);
        m6bv_put_evidence(s, &a->authority_proof);
        m6bv_put_u64(s, a->reserved);
        m6bv_put_u64(s, a->reserved2);
        break;
    }
    case LV_BINDING_KIND_DISPOSAL_BINDING: {
        const lv_disposal_binding_payload *d = &r->u.disposal;
        m6bv_put_u32(s, d->disposal_kind);
        m6bv_put_u32(s, d->authority);
        m6bv_put_u32(s, d->provider_path_class);
        m6bv_put_u32(s, d->provider_api_version);
        m6bv_put_u32(s, d->provider_version);
        m6bv_put_u32(s, d->reserved);
        m6bv_put_u64(s, d->provider_id_hash);
        m6bv_put_u64(s, d->issuer_id_hash);
        m6bv_put_cell(s, &d->issuer_cell);
        m6bv_put_evidence(s, &d->authority_proof);
        m6bv_put_u64(s, d->reserved2);
        break;
    }
    case LV_BINDING_KIND_MODE_GRANT: {
        const lv_mode_grant_payload *m = &r->u.mode;
        m6bv_put_u32(s, m->mode);
        m6bv_put_u32(s, m->authority);
        m6bv_put_u32(s, m->scope_flags);
        m6bv_put_u32(s, m->subject_relation);
        m6bv_put_u64(s, m->grantor_id_hash);
        m6bv_put_cell(s, &m->grantor_cell);
        m6bv_put_u64(s, m->authority_binding_hash);
        m6bv_put_u64(s, m->parent_grant_generation);
        m6bv_put_u64(s, m->reserved);
        m6bv_put_bytes(s, m->conditions.ptr, m->conditions.len);
        m6bv_put_u32(s, m->conditions_codec);
        m6bv_put_u32(s, m->reserved2);
        m6bv_put_evidence(s, &m->authority_proof);
        m6bv_put_u64(s, m->reserved3);
        break;
    }
    case LV_BINDING_KIND_TYPE_BINDING: {
        const lv_type_binding_payload *t = &r->u.type;
        m6bv_put_u32(s, t->format);
        m6bv_put_u32(s, t->pin_flags);
        m6bv_put_u64(s, t->type_id);
        m6bv_put_u64(s, t->type_version);
        m6bv_put_u64(s, t->type_content_hash);
        m6bv_put_u64(s, t->type_model_hash);
        m6bv_put_u32(s, t->checker_pin_count);
        m6bv_put_u32(s, t->reserved);
        for (uint32_t i = 0; i < t->checker_pin_count && i < LVMPS_TYPE_BINDING_MAX_CHECKER_PINS; i++) {
            const lv_checker_pin *p = &t->checker_pins[i];
            m6bv_put_str(s, p->checker_id);
            m6bv_put_u64(s, p->checker_id_hash);
            m6bv_put_u32(s, p->checker_version);
            m6bv_put_u32(s, p->path_class);
            m6bv_put_u64(s, p->content_hash);
            m6bv_put_u32(s, p->flags);
            m6bv_put_u32(s, p->reserved);
        }
        m6bv_put_u64(s, t->reserved2);
        break;
    }
    default:
        s->ok = 0;
        break;
    }
}

static void m6bv_put_body(m6bv_w *s, const lv_binding_record *r) {
    m6bv_put_u32(s, LVMPS_BINDING_FORMAT_V1);
    m6bv_put_u32(s, r->kind);
    m6bv_put_u32(s, r->record_version);
    m6bv_put_u32(s, r->flags);
    m6bv_put_key(s, &r->key);
    m6bv_put_u64(s, r->record_generation);
    m6bv_put_u64(s, r->issued_at_ns);
    m6bv_put_u64(s, r->expires_at_ns);
    m6bv_put_u64(s, r->boot_generation);
    m6bv_put_payload(s, r);
}

size_t m6bv_binding_size(const lv_binding_record *rec) {
    m6bv_w s;
    memset(&s, 0, sizeof(s));
    s.ok = 1;
    if (rec == NULL) return 0u;
    m6bv_put_body(&s, rec);
    if (!s.ok) return 0u;
    return s.len + 8u;
}

size_t m6bv_binding_write(const lv_binding_record *rec, uint8_t *out, size_t cap) {
    m6bv_w s;
    if (rec == NULL || m6bv_binding_size(rec) == 0u) return 0u;
    memset(&s, 0, sizeof(s));
    s.out = out;
    s.cap = cap;
    s.ok = 1;
    m6bv_put_body(&s, rec);
    if (!s.ok || out == NULL || s.len + 8u > cap) return 0u;
    uint64_t h = m6bv_fnv1a64(out, s.len);
    for (int i = 0; i < 8; i++) out[s.len + (size_t)i] = (uint8_t)((h >> (8 * i)) & 0xffu);
    return s.len + 8u;
}

int m6bv_binding_verify_bytes(const uint8_t *buf, size_t len) {
    if (buf == NULL || len < 8u) return 0;
    uint64_t h = m6bv_fnv1a64(buf, len - 8u);
    uint64_t got = 0;
    for (int i = 0; i < 8; i++) got |= (uint64_t)buf[len - 8u + (size_t)i] << (8 * i);
    return h == got;
}

/* ----------------------------------------------------- LVMPS-BR envelope */
size_t m6bv_br_build(const uint8_t *payload, size_t plen, uint8_t *out, size_t cap) {
    if (payload == NULL && plen > 0) return 0;
    size_t total = LVMPS_BINDING_STORE_HEADER_BYTES + plen;
    if (out == NULL) return total;
    if (cap < total) return 0;
    memset(out, 0, total);
    memcpy(out, LVMPS_BINDING_STORE_MAGIC, LVMPS_BINDING_STORE_MAGIC_LEN);
    out[8] = (uint8_t)(LVMPS_BINDING_STORE_FORMAT_V1 & 0xffu);
    out[9] = (uint8_t)((LVMPS_BINDING_STORE_FORMAT_V1 >> 8) & 0xffu);
    out[10] = 0; out[11] = 0;
    for (int i = 0; i < 8; i++) {
        out[16 + i] = (uint8_t)((plen >> (8 * i)) & 0xffu);
    }
    uint64_t ph = m6bv_fnv1a64(payload, plen);
    for (int i = 0; i < 8; i++) out[24 + i] = (uint8_t)((ph >> (8 * i)) & 0xffu);
    if (plen > 0) memcpy(out + 64, payload, plen);
    uint64_t rh = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < 32u; i++) { rh ^= (uint64_t)out[i]; rh *= UINT64_C(0x100000001b3); }
    for (size_t i = 0; i < plen; i++) { rh ^= (uint64_t)out[64u + i]; rh *= UINT64_C(0x100000001b3); }
    for (int i = 0; i < 8; i++) out[32 + i] = (uint8_t)((rh >> (8 * i)) & 0xffu);
    return total;
}

int m6bv_br_parse(const uint8_t *env, size_t len, const uint8_t **payload, size_t *plen) {
    if (env == NULL || len < 64u) return -1;
    if (memcmp(env, LVMPS_BINDING_STORE_MAGIC, 8u) != 0) return -1;
    uint32_t fmt = (uint32_t)env[8] | ((uint32_t)env[9] << 8) | ((uint32_t)env[10] << 16) |
                   ((uint32_t)env[11] << 24);
    if (fmt != LVMPS_BINDING_STORE_FORMAT_V1) return -1;
    for (int i = 12; i < 16; i++) if (env[i] != 0) return -1;
    uint64_t n = 0;
    for (int i = 0; i < 8; i++) n |= (uint64_t)env[16 + i] << (8 * i);
    if (n != (uint64_t)(len - 64u)) return -1;
    if (n > LVMPS_BINDING_STORE_MAX_BYTES) return -1;
    uint64_t ph = 0, rh = 0;
    for (int i = 0; i < 8; i++) ph |= (uint64_t)env[24 + i] << (8 * i);
    for (int i = 0; i < 8; i++) rh |= (uint64_t)env[32 + i] << (8 * i);
    if (m6bv_fnv1a64(env + 64, (size_t)n) != ph) return -1;
    {
        uint64_t h = UINT64_C(0xcbf29ce484222325);
        for (size_t i = 0; i < 32u; i++) { h ^= (uint64_t)env[i]; h *= UINT64_C(0x100000001b3); }
        for (size_t i = 0; i < (size_t)n; i++) { h ^= (uint64_t)env[64u + i]; h *= UINT64_C(0x100000001b3); }
        if (h != rh) return -1;
    }
    for (int i = 40; i < 64; i++) if (env[i] != 0) return -1;
    if (payload != NULL) *payload = env + 64;
    if (plen != NULL) *plen = (size_t)n;
    return 0;
}

/* ---------------------------------------------------- LVMPS-TS snapshot */
int m6bv_ts_parse(const uint8_t *bytes, size_t len, m6bv_ts_view *out) {
    if (bytes == NULL || len < 64u || out == NULL) return -1;
    if (memcmp(bytes, "LVMPS-TS", 8u) != 0) return -1;
    uint32_t fmt = 0, schema = 0, contract = 0, flags = 0, cc = 0, tc = 0;
    uint64_t gen = 0, plen = 0, ph = 0, sh = 0;
    for (int i = 0; i < 4; i++) {
        fmt |= (uint32_t)bytes[8 + i] << (8 * i);
        schema |= (uint32_t)bytes[12 + i] << (8 * i);
        contract |= (uint32_t)bytes[16 + i] << (8 * i);
        flags |= (uint32_t)bytes[20 + i] << (8 * i);
        cc |= (uint32_t)bytes[32 + i] << (8 * i);
        tc |= (uint32_t)bytes[36 + i] << (8 * i);
    }
    for (int i = 0; i < 8; i++) {
        gen |= (uint64_t)bytes[24 + i] << (8 * i);
        plen |= (uint64_t)bytes[40 + i] << (8 * i);
        ph |= (uint64_t)bytes[48 + i] << (8 * i);
        sh |= (uint64_t)bytes[56 + i] << (8 * i);
    }
    if (plen != (uint64_t)(len - 64u)) return -1;
    if (flags != 0u) return -1;
    if (m6bv_fnv1a64(bytes + 64, (size_t)plen) != ph) return -1;
    {
        uint64_t h = UINT64_C(0xcbf29ce484222325);
        for (size_t i = 0; i < 56u; i++) { h ^= (uint64_t)bytes[i]; h *= UINT64_C(0x100000001b3); }
        for (size_t i = 0; i < (size_t)plen; i++) { h ^= (uint64_t)bytes[64u + i]; h *= UINT64_C(0x100000001b3); }
        if (h != sh) return -1;
    }
    memset(out, 0, sizeof(*out));
    out->format = fmt; out->schema = schema; out->type_contract = contract; out->flags = flags;
    out->generation = gen; out->checker_count = cc; out->type_count = tc;
    out->payload_len = plen; out->payload_hash = ph; out->snapshot_hash = sh;
    m6bv_digest_sha256(bytes, len, &out->content_digest);
    return 0;
}

/* ------------------------------------------------------- LVMPS-RM manifest */
typedef struct m6bv_rd {
    const uint8_t *p;
    size_t len;
    size_t off;
    int ok;
} m6bv_rd;

static uint32_t m6bv_rd_u32(m6bv_rd *r) {
    if (!r->ok || r->off + 4u > r->len) { r->ok = 0; return 0; }
    uint32_t v = (uint32_t)r->p[r->off] | ((uint32_t)r->p[r->off + 1] << 8) |
                 ((uint32_t)r->p[r->off + 2] << 16) | ((uint32_t)r->p[r->off + 3] << 24);
    r->off += 4u;
    return v;
}

static uint64_t m6bv_rd_u64(m6bv_rd *r) {
    if (!r->ok || r->off + 8u > r->len) { r->ok = 0; return 0; }
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)r->p[r->off + (size_t)i] << (8 * i);
    r->off += 8u;
    return v;
}

static void m6bv_rd_bytes(m6bv_rd *r, uint8_t *out, size_t n) {
    if (!r->ok || r->off + n > r->len) { r->ok = 0; return; }
    if (out != NULL) memcpy(out, r->p + r->off, n);
    r->off += n;
}

static void m6bv_rd_str(m6bv_rd *r, char *out, size_t cap) {
    uint32_t n = m6bv_rd_u32(r);
    if (!r->ok || r->off + n > r->len) { r->ok = 0; return; }
    if (out != NULL && cap > 0) {
        size_t take = n < cap - 1 ? n : cap - 1;
        memcpy(out, r->p + r->off, take);
        out[take] = '\0';
    }
    r->off += n;
}

int m6bv_rm_parse(const uint8_t *bytes, size_t len, m6bv_rm_view *out) {
    if (bytes == NULL || out == NULL || len < LVMPS_RELEASE_MANIFEST_HEADER_BYTES) return -1;
    if (memcmp(bytes, LVMPS_RELEASE_MANIFEST_MAGIC, 8u) != 0) return -1;
    memset(out, 0, sizeof(*out));
    uint32_t fmt = 0, schema = 0, flags = 0, ac = 0;
    uint64_t plen = 0, ph = 0, mh = 0;
    for (int i = 0; i < 4; i++) {
        fmt |= (uint32_t)bytes[8 + i] << (8 * i);
        schema |= (uint32_t)bytes[12 + i] << (8 * i);
        flags |= (uint32_t)bytes[16 + i] << (8 * i);
        ac |= (uint32_t)bytes[20 + i] << (8 * i);
    }
    for (int i = 0; i < 8; i++) {
        plen |= (uint64_t)bytes[24 + i] << (8 * i);
        ph |= (uint64_t)bytes[32 + i] << (8 * i);
        mh |= (uint64_t)bytes[56 + i] << (8 * i);
    }
    if (fmt != LVMPS_RELEASE_MANIFEST_FORMAT_V1 || schema != LVMPS_RELEASE_MANIFEST_SCHEMA_V1) return -1;
    if (plen != (uint64_t)(len - LVMPS_RELEASE_MANIFEST_HEADER_BYTES)) return -1;
    if (ac > LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS || ac > M6BV_RM_MAX_ARTS) return -1;
    for (int i = 40; i < 56; i++) if (bytes[i] != 0) return -1;
    if (m6bv_fnv1a64(bytes + LVMPS_RELEASE_MANIFEST_HEADER_BYTES, (size_t)plen) != ph) return -1;
    {
        /* manifest_hash = FNV(header[0..55] || payload); payload starts at 64 */
        uint64_t h = UINT64_C(0xcbf29ce484222325);
        const uint8_t *a = bytes;
        size_t b = (size_t)plen;
        for (size_t i = 0; i < 56u; i++) { h ^= (uint64_t)a[i]; h *= UINT64_C(0x100000001b3); }
        for (size_t i = 0; i < b; i++) { h ^= (uint64_t)a[64u + i]; h *= UINT64_C(0x100000001b3); }
        if (h != mh) return -1;
    }
    m6bv_rd r;
    r.p = bytes + 64; r.len = (size_t)plen; r.off = 0; r.ok = 1;
    m6bv_rd_str(&r, out->repo, sizeof(out->repo));
    m6bv_rd_str(&r, out->commit, sizeof(out->commit));
    out->image_format = m6bv_rd_u32(&r);
    out->abi_major = m6bv_rd_u32(&r);
    out->abi_minor = m6bv_rd_u32(&r);
    out->abi_patch = m6bv_rd_u32(&r);
    out->codec_version = m6bv_rd_u32(&r);
    out->type_schema_version = m6bv_rd_u32(&r);
    uint32_t alg = m6bv_rd_u32(&r), res = m6bv_rd_u32(&r);
    if (!r.ok || alg != LVMPS_DIGEST_SHA256 || res != 0) return -1;
    m6bv_rd_bytes(&r, out->recipe_digest, 32u);
    alg = m6bv_rd_u32(&r); res = m6bv_rd_u32(&r);
    if (!r.ok || alg != LVMPS_DIGEST_SHA256 || res != 0) return -1;
    m6bv_rd_bytes(&r, out->environment_digest, 32u);
    uint32_t pac = m6bv_rd_u32(&r);
    if (!r.ok || pac != ac) return -1;
    for (uint32_t i = 0; i < ac; i++) {
        m6bv_rd_str(&r, out->arts[i].name, sizeof(out->arts[i].name));
        alg = m6bv_rd_u32(&r); res = m6bv_rd_u32(&r);
        if (!r.ok || alg != LVMPS_DIGEST_SHA256 || res != 0) return -1;
        m6bv_rd_bytes(&r, out->arts[i].digest, 32u);
        out->arts[i].size = m6bv_rd_u64(&r);
    }
    if (!r.ok || r.off != r.len) return -1;
    out->format = fmt; out->schema = schema; out->flags = flags; out->artifact_count = ac;
    out->payload_len = plen; out->payload_hash = ph; out->manifest_hash = mh;
    m6bv_digest_sha256(bytes, len, &out->content_digest);
    return 0;
}

size_t m6bv_rm_encode(m6bv_rm_view *view, uint8_t *out, size_t cap) {
    if (view == NULL || view->artifact_count > M6BV_RM_MAX_ARTS) return 0;
    /* validate order: artifacts must be strictly ascending by name bytes */
    for (uint32_t i = 1; i < view->artifact_count; i++) {
        int c = strcmp(view->arts[i - 1].name, view->arts[i].name);
        if (c >= 0) return 0;
    }
    /* compute payload length */
    m6bv_w s;
    memset(&s, 0, sizeof(s));
    s.ok = 1;
    m6bv_put_str(&s, view->repo);
    m6bv_put_str(&s, view->commit);
    m6bv_put_u32(&s, view->image_format);
    m6bv_put_u32(&s, view->abi_major);
    m6bv_put_u32(&s, view->abi_minor);
    m6bv_put_u32(&s, view->abi_patch);
    m6bv_put_u32(&s, view->codec_version);
    m6bv_put_u32(&s, view->type_schema_version);
    m6bv_put_u32(&s, LVMPS_DIGEST_SHA256); m6bv_put_u32(&s, 0);
    m6bv_put_raw(&s, view->recipe_digest, 32u);
    m6bv_put_u32(&s, LVMPS_DIGEST_SHA256); m6bv_put_u32(&s, 0);
    m6bv_put_raw(&s, view->environment_digest, 32u);
    m6bv_put_u32(&s, view->artifact_count);
    for (uint32_t i = 0; i < view->artifact_count; i++) {
        m6bv_put_str(&s, view->arts[i].name);
        m6bv_put_u32(&s, LVMPS_DIGEST_SHA256); m6bv_put_u32(&s, 0);
        m6bv_put_raw(&s, view->arts[i].digest, 32u);
        m6bv_put_u64(&s, view->arts[i].size);
    }
    if (!s.ok) return 0;
    size_t plen = s.len;
    size_t total = LVMPS_RELEASE_MANIFEST_HEADER_BYTES + plen;
    uint8_t *buf = out;
    uint8_t *heap = NULL;
    if (buf == NULL) {
        heap = (uint8_t *)malloc(total);
        if (heap == NULL) return 0;
        buf = heap;
    } else if (cap < total) {
        return 0;
    }
    memset(buf, 0, total);
    memcpy(buf, LVMPS_RELEASE_MANIFEST_MAGIC, 8u);
    uint32_t fmt = LVMPS_RELEASE_MANIFEST_FORMAT_V1, schema = LVMPS_RELEASE_MANIFEST_SCHEMA_V1;
    for (int i = 0; i < 4; i++) {
        buf[8 + i] = (uint8_t)((fmt >> (8 * i)) & 0xffu);
        buf[12 + i] = (uint8_t)((schema >> (8 * i)) & 0xffu);
        buf[16 + i] = (uint8_t)((view->flags >> (8 * i)) & 0xffu);
        buf[20 + i] = (uint8_t)((view->artifact_count >> (8 * i)) & 0xffu);
    }
    for (int i = 0; i < 8; i++) {
        buf[24 + i] = (uint8_t)((plen >> (8 * i)) & 0xffu);
    }
    /* write payload into buf+64 using raw writer (reuse by re-encoding into temp
       via helper not available; encode directly) */
    size_t off = 64;
    {
        m6bv_w w;
        memset(&w, 0, sizeof(w));
        w.out = buf + 64; w.cap = plen; w.len = 0; w.ok = 1;
        m6bv_put_str(&w, view->repo);
        m6bv_put_str(&w, view->commit);
        m6bv_put_u32(&w, view->image_format);
        m6bv_put_u32(&w, view->abi_major);
        m6bv_put_u32(&w, view->abi_minor);
        m6bv_put_u32(&w, view->abi_patch);
        m6bv_put_u32(&w, view->codec_version);
        m6bv_put_u32(&w, view->type_schema_version);
        m6bv_put_u32(&w, LVMPS_DIGEST_SHA256); m6bv_put_u32(&w, 0);
        m6bv_put_raw(&w, view->recipe_digest, 32u);
        m6bv_put_u32(&w, LVMPS_DIGEST_SHA256); m6bv_put_u32(&w, 0);
        m6bv_put_raw(&w, view->environment_digest, 32u);
        m6bv_put_u32(&w, view->artifact_count);
        for (uint32_t i = 0; i < view->artifact_count; i++) {
            m6bv_put_str(&w, view->arts[i].name);
            m6bv_put_u32(&w, LVMPS_DIGEST_SHA256); m6bv_put_u32(&w, 0);
            m6bv_put_raw(&w, view->arts[i].digest, 32u);
            m6bv_put_u64(&w, view->arts[i].size);
        }
        if (!w.ok || w.len != plen) {
            free(heap);
            return 0;
        }
        off += w.len;
    }
    (void)off;
    uint64_t ph = m6bv_fnv1a64(buf + 64, plen);
    for (int i = 0; i < 8; i++) buf[32 + i] = (uint8_t)((ph >> (8 * i)) & 0xffu);
    uint64_t mh = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < 56u; i++) { mh ^= (uint64_t)buf[i]; mh *= UINT64_C(0x100000001b3); }
    for (size_t i = 0; i < plen; i++) { mh ^= (uint64_t)buf[64u + i]; mh *= UINT64_C(0x100000001b3); }
    for (int i = 0; i < 8; i++) buf[56 + i] = (uint8_t)((mh >> (8 * i)) & 0xffu);
    view->format = fmt;
    view->schema = schema;
    view->payload_len = plen;
    view->payload_hash = ph;
    view->manifest_hash = mh;
    m6bv_digest_sha256(buf, total, &view->content_digest);
    if (heap != NULL) {
        if (out != NULL) memcpy(out, heap, total);
        free(heap);
    }
    return total;
}
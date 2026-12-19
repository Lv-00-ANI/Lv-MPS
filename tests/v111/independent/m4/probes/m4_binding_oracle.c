/* M4 independent binding canonical-byte oracle implementation. */
#include "m4_binding_oracle.h"

#include <string.h>

uint64_t m4v_fnv1a64(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

typedef struct w {
    uint8_t *out;
    size_t cap;
    size_t len;
    int ok;
} w;

static void put_u32(w *s, uint32_t v) {
    if (s->out != NULL) {
        if (s->len + 4u > s->cap) { s->ok = 0; return; }
        s->out[s->len + 0] = (uint8_t)(v & 0xffu);
        s->out[s->len + 1] = (uint8_t)((v >> 8) & 0xffu);
        s->out[s->len + 2] = (uint8_t)((v >> 16) & 0xffu);
        s->out[s->len + 3] = (uint8_t)((v >> 24) & 0xffu);
    }
    s->len += 4u;
}

static void put_u64(w *s, uint64_t v) {
    if (s->out != NULL) {
        if (s->len + 8u > s->cap) { s->ok = 0; return; }
        for (int i = 0; i < 8; i++) s->out[s->len + (size_t)i] = (uint8_t)((v >> (8 * i)) & 0xffu);
    }
    s->len += 8u;
}

static void put_bytes(w *s, const uint8_t *p, size_t n) {
    put_u32(s, (uint32_t)n);
    if (n > 0u) {
        if (s->out != NULL) {
            if (s->len + n > s->cap) { s->ok = 0; return; }
            memcpy(s->out + s->len, p, n);
        }
        s->len += n;
    }
}

static void put_str(w *s, const char *str) {
    size_t n = str != NULL ? strlen(str) : 0u;
    put_bytes(s, (const uint8_t *)str, n);
}

static void put_evidence(w *s, const lv_evidence *ev) {
    put_u32(s, ev->kind);
    put_u32(s, ev->version);
    put_u64(s, ev->digest);
    put_bytes(s, ev->data, ev->len);
}

static void put_cell(w *s, const lv_cell_id *c) {
    put_u64(s, c->realm);
    put_u64(s, c->instance);
    put_u64(s, c->generation);
}

static void put_key(w *s, const lv_binding_key *k) {
    put_u32(s, k->scope);
    put_u32(s, k->reserved);
    put_u64(s, k->realm);
    put_u64(s, k->domain);
    put_cell(s, &k->cell);
    put_u64(s, k->instance);
    put_u64(s, k->component_id_hash);
    put_u32(s, k->component_version);
    put_u32(s, k->reserved2);
}

static void put_payload(w *s, const lv_binding_record *r) {
    switch (r->kind) {
    case LV_BINDING_KIND_AUTH_BINDING: {
        const lv_auth_binding_payload *a = &r->u.auth;
        put_u32(s, a->auth_kind);
        put_u32(s, a->authority);
        put_u32(s, a->provider_path_class);
        put_u32(s, a->provider_api_version);
        put_u32(s, a->provider_version);
        put_u32(s, a->provider_caps);
        put_u64(s, a->provider_id_hash);
        put_u64(s, a->issuer_id_hash);
        put_cell(s, &a->issuer_cell);
        put_evidence(s, &a->authority_proof);
        put_u64(s, a->reserved);
        put_u64(s, a->reserved2);
        break;
    }
    case LV_BINDING_KIND_DISPOSAL_BINDING: {
        const lv_disposal_binding_payload *d = &r->u.disposal;
        put_u32(s, d->disposal_kind);
        put_u32(s, d->authority);
        put_u32(s, d->provider_path_class);
        put_u32(s, d->provider_api_version);
        put_u32(s, d->provider_version);
        put_u32(s, d->reserved);
        put_u64(s, d->provider_id_hash);
        put_u64(s, d->issuer_id_hash);
        put_cell(s, &d->issuer_cell);
        put_evidence(s, &d->authority_proof);
        put_u64(s, d->reserved2);
        break;
    }
    case LV_BINDING_KIND_MODE_GRANT: {
        const lv_mode_grant_payload *m = &r->u.mode;
        put_u32(s, m->mode);
        put_u32(s, m->authority);
        put_u32(s, m->scope_flags);
        put_u32(s, m->subject_relation);
        put_u64(s, m->grantor_id_hash);
        put_cell(s, &m->grantor_cell);
        put_u64(s, m->authority_binding_hash);
        put_u64(s, m->parent_grant_generation);
        put_u64(s, m->reserved);
        put_bytes(s, m->conditions.ptr, m->conditions.len);
        put_u32(s, m->conditions_codec);
        put_u32(s, m->reserved2);
        put_evidence(s, &m->authority_proof);
        put_u64(s, m->reserved3);
        break;
    }
    case LV_BINDING_KIND_TYPE_BINDING: {
        const lv_type_binding_payload *t = &r->u.type;
        put_u32(s, t->format);
        put_u32(s, t->pin_flags);
        put_u64(s, t->type_id);
        put_u64(s, t->type_version);
        put_u64(s, t->type_content_hash);
        put_u64(s, t->type_model_hash);
        put_u32(s, t->checker_pin_count);
        put_u32(s, t->reserved);
        for (uint32_t i = 0; i < t->checker_pin_count && i < LVMPS_TYPE_BINDING_MAX_CHECKER_PINS; i++) {
            const lv_checker_pin *p = &t->checker_pins[i];
            put_str(s, p->checker_id);
            put_u64(s, p->checker_id_hash);
            put_u32(s, p->checker_version);
            put_u32(s, p->path_class);
            put_u64(s, p->content_hash);
            put_u32(s, p->flags);
            put_u32(s, p->reserved);
        }
        put_u64(s, t->reserved2);
        break;
    }
    default:
        s->ok = 0;
        break;
    }
}

static void put_body(w *s, const lv_binding_record *r) {
    put_u32(s, LVMPS_BINDING_FORMAT_V1);
    put_u32(s, r->kind);
    put_u32(s, r->record_version);
    put_u32(s, r->flags);
    put_key(s, &r->key);
    put_u64(s, r->record_generation);
    put_u64(s, r->issued_at_ns);
    put_u64(s, r->expires_at_ns);
    put_u64(s, r->boot_generation);
    put_payload(s, r);
}

size_t m4v_binding_canonical_size(const lv_binding_record *rec) {
    w s;
    memset(&s, 0, sizeof(s));
    s.ok = 1;
    if (rec == NULL) return 0u;
    put_body(&s, rec);
    if (!s.ok) return 0u;
    s.len += 8u; /* trailing content_hash */
    return s.len;
}

size_t m4v_binding_canonical_write(const lv_binding_record *rec, uint8_t *out,
                                   size_t cap) {
    w s;
    if (rec == NULL) return 0u;
    memset(&s, 0, sizeof(s));
    s.out = out;
    s.cap = cap;
    s.ok = 1;
    if (m4v_binding_canonical_size(rec) == 0u) return 0u;
    put_body(&s, rec);
    if (!s.ok) return 0u;
    uint64_t h = m4v_fnv1a64(out, s.len);
    if (out != NULL) {
        if (s.len + 8u > cap) return 0u;
        for (int i = 0; i < 8; i++) out[s.len + (size_t)i] = (uint8_t)((h >> (8 * i)) & 0xffu);
    }
    return s.len + 8u;
}

int m4v_binding_verify_bytes(const uint8_t *buf, size_t len) {
    if (buf == NULL || len < 8u) return 0;
    uint64_t h = m4v_fnv1a64(buf, len - 8u);
    uint64_t got = 0;
    for (int i = 0; i < 8; i++) got |= (uint64_t)buf[len - 8u + (size_t)i] << (8 * i);
    return h == got;
}

int m4v_binding_oracle_check(const lv_binding_record *rec) {
    if (rec == NULL || rec->record_generation == 0u) return -1;
    if (rec->record_version != LVMPS_BINDING_RECORD_VERSION_V1) return -1;
    if (m4v_binding_canonical_size(rec) == 0u) return -1;
    return 0;
}

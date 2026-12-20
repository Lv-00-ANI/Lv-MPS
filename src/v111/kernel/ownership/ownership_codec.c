/* lv-MPS v1.11 internal: ownership durable journal codec (little-endian).
 *
 * Event payload:
 *   magic[8] "LVMPSOW1", format u32, kind u32, entity_count u32,
 *   then entity_count x { type u32, len u32, payload[len] }.
 * Entity payloads carry fixed fields (no pointers, no padding) in a stable
 * order and inline bounded evidence bytes. The format is private to the
 * ownership service and is versioned by the format field.
 */
#include "ownership_codec.h"

#include <stdlib.h>
#include <string.h>

typedef struct jbuf {
    uint8_t *p;
    size_t len;
    size_t cap;
    int oom;
} jbuf;

static void jb_reserve(jbuf *b, size_t n)
{
    size_t need;
    size_t cap;
    uint8_t *np;
    if (b->oom != 0) {
        return;
    }
    if (n > (size_t)-1 - b->len) {
        b->oom = 1;
        return;
    }
    need = b->len + n;
    if (need <= b->cap) {
        return;
    }
    cap = b->cap == 0u ? 256u : b->cap;
    while (cap < need) {
        if (cap > (size_t)-1 / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    np = (uint8_t *)realloc(b->p, cap);
    if (np == NULL) {
        b->oom = 1;
        return;
    }
    b->p = np;
    b->cap = cap;
}

static void jb_raw(jbuf *b, const uint8_t *src, size_t n)
{
    if (n == 0u) {
        return;
    }
    jb_reserve(b, n);
    if (b->oom != 0) {
        return;
    }
    memcpy(b->p + b->len, src, n);
    b->len += n;
}

static void jb_u32(jbuf *b, uint32_t v)
{
    uint8_t t[4];
    t[0] = (uint8_t)(v & 0xffu);
    t[1] = (uint8_t)((v >> 8) & 0xffu);
    t[2] = (uint8_t)((v >> 16) & 0xffu);
    t[3] = (uint8_t)((v >> 24) & 0xffu);
    jb_raw(b, t, sizeof(t));
}

static void jb_u64(jbuf *b, uint64_t v)
{
    uint8_t t[8];
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        t[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
    jb_raw(b, t, sizeof(t));
}

typedef struct jrd {
    const uint8_t *p;
    size_t len;
    size_t off;
    int bad;
} jrd;

static uint32_t jr_u32(jrd *r)
{
    uint32_t v;
    if (r->bad != 0 || r->off + 4u > r->len) {
        r->bad = 1;
        return 0u;
    }
    v = (uint32_t)r->p[r->off] |
        ((uint32_t)r->p[r->off + 1u] << 8) |
        ((uint32_t)r->p[r->off + 2u] << 16) |
        ((uint32_t)r->p[r->off + 3u] << 24);
    r->off += 4u;
    return v;
}

static uint64_t jr_u64(jrd *r)
{
    uint64_t v = 0u;
    uint32_t i;
    if (r->bad != 0 || r->off + 8u > r->len) {
        r->bad = 1;
        return 0u;
    }
    for (i = 0u; i < 8u; ++i) {
        v |= (uint64_t)r->p[r->off + i] << (8u * i);
    }
    r->off += 8u;
    return v;
}

static void jr_raw(jrd *r, uint8_t *dst, size_t n)
{
    if (r->bad != 0 || n > r->len - r->off) {
        r->bad = 1;
        return;
    }
    if (n > 0u && dst != NULL) {
        memcpy(dst, r->p + r->off, n);
    }
    r->off += n;
}

static void jb_owner(jbuf *b, const lv_ownership_owner *o)
{
    jb_u64(b, o->cell.realm);
    jb_u64(b, o->cell.instance);
    jb_u64(b, o->cell.generation);
    jb_u64(b, o->owner_id_hash);
    jb_u32(b, o->kind);
    jb_u32(b, o->reserved);
}

static void jr_owner(jrd *r, lv_ownership_owner *o)
{
    memset(o, 0, sizeof(*o));
    o->cell.realm = jr_u64(r);
    o->cell.instance = jr_u64(r);
    o->cell.generation = jr_u64(r);
    o->owner_id_hash = jr_u64(r);
    o->kind = jr_u32(r);
    o->reserved = jr_u32(r);
}

static void jb_op(jbuf *b, const lv_op_id *op)
{
    jb_u64(b, op->issuance_domain);
    jb_u64(b, op->boot_generation);
    jb_u64(b, op->sequence);
}

static void jr_op(jrd *r, lv_op_id *op)
{
    memset(op, 0, sizeof(*op));
    op->issuance_domain = jr_u64(r);
    op->boot_generation = jr_u64(r);
    op->sequence = jr_u64(r);
}

static void jb_time(jbuf *b, const lv_mono_time *t)
{
    jb_u64(b, t->ns);
    jb_u64(b, t->boot_generation);
}

static void jr_time(jrd *r, lv_mono_time *t)
{
    memset(t, 0, sizeof(*t));
    t->ns = jr_u64(r);
    t->boot_generation = jr_u64(r);
}

static lv_err jb_evidence(jbuf *b, const lv_evidence *ev, const uint8_t *buf)
{
    uint32_t len;
    if (ev->len > (size_t)LVMPS_OWNERSHIP_EVIDENCE_MAX) {
        return LV_E_INTERNAL;
    }
    len = (uint32_t)ev->len;
    jb_u32(b, ev->kind);
    jb_u32(b, ev->version);
    jb_u64(b, ev->digest);
    jb_u32(b, ev->flags);
    jb_u32(b, ev->reserved);
    jb_u32(b, len);
    if (len > 0u) {
        if (buf == NULL) {
            return LV_E_INTERNAL;
        }
        jb_raw(b, buf, (size_t)len);
    }
    return b->oom != 0 ? LV_E_ARENA_FULL : LV_OK;
}

static lv_err jr_evidence(jrd *r, lv_evidence *ev, uint8_t *buf)
{
    uint32_t len;
    memset(ev, 0, sizeof(*ev));
    ev->kind = jr_u32(r);
    ev->version = jr_u32(r);
    ev->digest = jr_u64(r);
    ev->flags = jr_u32(r);
    ev->reserved = jr_u32(r);
    len = jr_u32(r);
    if (r->bad != 0 || len > LVMPS_OWNERSHIP_EVIDENCE_MAX) {
        return LV_E_TYPE_MISMATCH;
    }
    if (len > 0u) {
        jr_raw(r, buf, (size_t)len);
        if (r->bad != 0) {
            return LV_E_TYPE_MISMATCH;
        }
    }
    ev->len = (size_t)len;
    ev->data = NULL;
    return LV_OK;
}

static void jb_type_pin(jbuf *b, const lv_type_pin *pin)
{
    jb_u32(b, pin->struct_size);
    jb_u32(b, pin->format);
    jb_u64(b, pin->type_id);
    jb_u64(b, pin->type_version);
    jb_u64(b, pin->content_hash);
    jb_u64(b, pin->reserved);
}

static void jr_type_pin(jrd *r, lv_type_pin *pin)
{
    memset(pin, 0, sizeof(*pin));
    pin->struct_size = jr_u32(r);
    pin->format = jr_u32(r);
    pin->type_id = jr_u64(r);
    pin->type_version = jr_u64(r);
    pin->content_hash = jr_u64(r);
    pin->reserved = jr_u64(r);
}

static lv_err jb_record(jbuf *b, const own_record_slot *s)
{
    const lv_ownership_record *x = &s->rec;
    lv_err err;
    jb_u32(b, x->flags);
    jb_u64(b, x->record_id);
    jb_u64(b, x->object_id);
    jb_u64(b, x->object_generation);
    jb_u32(b, x->dimension);
    jb_u32(b, x->state);
    jb_owner(b, &x->owner);
    jb_u64(b, x->ownership_generation);
    jb_u64(b, x->record_generation);
    jb_u64(b, x->pending_transfer_id);
    jb_u64(b, x->obligations_open);
    jb_u64(b, x->obligations_handed_over);
    jb_u64(b, x->obligations_settled);
    jb_u64(b, x->unknown_effects);
    jb_type_pin(b, &x->type_pin);
    jb_op(b, &x->created_op);
    jb_op(b, &x->updated_op);
    err = jb_evidence(b, &x->evidence, s->ev);
    if (err != LV_OK) {
        return err;
    }
    jb_time(b, &x->created_at);
    jb_time(b, &x->updated_at);
    jb_u64(b, x->reserved);
    return b->oom != 0 ? LV_E_ARENA_FULL : LV_OK;
}

static lv_err jr_record(jrd *r, own_record_slot *s)
{
    lv_err err;
    memset(s, 0, sizeof(*s));
    s->rec.struct_size = (uint32_t)sizeof(lv_ownership_record);
    s->rec.flags = jr_u32(r);
    s->rec.record_id = jr_u64(r);
    s->rec.object_id = jr_u64(r);
    s->rec.object_generation = jr_u64(r);
    s->rec.dimension = jr_u32(r);
    s->rec.state = jr_u32(r);
    jr_owner(r, &s->rec.owner);
    s->rec.ownership_generation = jr_u64(r);
    s->rec.record_generation = jr_u64(r);
    s->rec.pending_transfer_id = jr_u64(r);
    s->rec.obligations_open = jr_u64(r);
    s->rec.obligations_handed_over = jr_u64(r);
    s->rec.obligations_settled = jr_u64(r);
    s->rec.unknown_effects = jr_u64(r);
    jr_type_pin(r, &s->rec.type_pin);
    jr_op(r, &s->rec.created_op);
    jr_op(r, &s->rec.updated_op);
    err = jr_evidence(r, &s->rec.evidence, s->ev);
    if (err != LV_OK) {
        return err;
    }
    jr_time(r, &s->rec.created_at);
    jr_time(r, &s->rec.updated_at);
    s->rec.reserved = jr_u64(r);
    return r->bad != 0 ? LV_E_TYPE_MISMATCH : LV_OK;
}

static lv_err jb_transfer(jbuf *b, const own_transfer_slot *s)
{
    const lv_ownership_transfer *x = &s->tr;
    lv_err err;
    jb_u32(b, x->flags);
    jb_u64(b, x->transfer_id);
    jb_u64(b, x->object_id);
    jb_u64(b, x->object_generation);
    jb_u32(b, x->dimension);
    jb_u32(b, x->state);
    jb_owner(b, &x->from);
    jb_owner(b, &x->to);
    jb_u64(b, x->expected_ownership_generation);
    jb_u64(b, x->new_ownership_generation);
    jb_u64(b, x->open_obligations_at_begin);
    jb_u64(b, x->obligations_settled);
    jb_u64(b, x->obligations_handed_over);
    jb_u64(b, x->unknown_effects_handed_over);
    jb_u32(b, x->confirmations);
    jb_u32(b, x->required_confirmations);
    jb_op(b, &x->begin_op);
    jb_op(b, &x->confirm_op);
    jb_time(b, &x->created_at);
    jb_time(b, &x->decided_at);
    err = jb_evidence(b, &x->evidence, s->ev);
    if (err != LV_OK) {
        return err;
    }
    jb_u64(b, x->reserved);
    return b->oom != 0 ? LV_E_ARENA_FULL : LV_OK;
}

static lv_err jr_transfer(jrd *r, own_transfer_slot *s)
{
    lv_err err;
    memset(s, 0, sizeof(*s));
    s->tr.struct_size = (uint32_t)sizeof(lv_ownership_transfer);
    s->tr.flags = jr_u32(r);
    s->tr.transfer_id = jr_u64(r);
    s->tr.object_id = jr_u64(r);
    s->tr.object_generation = jr_u64(r);
    s->tr.dimension = jr_u32(r);
    s->tr.state = jr_u32(r);
    jr_owner(r, &s->tr.from);
    jr_owner(r, &s->tr.to);
    s->tr.expected_ownership_generation = jr_u64(r);
    s->tr.new_ownership_generation = jr_u64(r);
    s->tr.open_obligations_at_begin = jr_u64(r);
    s->tr.obligations_settled = jr_u64(r);
    s->tr.obligations_handed_over = jr_u64(r);
    s->tr.unknown_effects_handed_over = jr_u64(r);
    s->tr.confirmations = jr_u32(r);
    s->tr.required_confirmations = jr_u32(r);
    jr_op(r, &s->tr.begin_op);
    jr_op(r, &s->tr.confirm_op);
    jr_time(r, &s->tr.created_at);
    jr_time(r, &s->tr.decided_at);
    err = jr_evidence(r, &s->tr.evidence, s->ev);
    if (err != LV_OK) {
        return err;
    }
    s->tr.reserved = jr_u64(r);
    return r->bad != 0 ? LV_E_TYPE_MISMATCH : LV_OK;
}

static lv_err jb_obligation(jbuf *b, const own_obligation_slot *s)
{
    const lv_ownership_obligation *x = &s->ob;
    lv_err err;
    jb_u32(b, x->flags);
    jb_u64(b, x->obligation_id);
    jb_u64(b, x->object_id);
    jb_u64(b, x->object_generation);
    jb_u32(b, x->dimension);
    jb_u32(b, x->kind);
    jb_u32(b, x->state);
    jb_u32(b, x->reserved);
    jb_owner(b, &x->responsible);
    jb_u64(b, x->obligation_generation);
    jb_u64(b, x->ref);
    jb_op(b, &x->op);
    err = jb_evidence(b, &x->evidence, s->ev);
    if (err != LV_OK) {
        return err;
    }
    jb_time(b, &x->created_at);
    jb_time(b, &x->updated_at);
    jb_u64(b, x->reserved2);
    return b->oom != 0 ? LV_E_ARENA_FULL : LV_OK;
}

static lv_err jr_obligation(jrd *r, own_obligation_slot *s)
{
    lv_err err;
    memset(s, 0, sizeof(*s));
    s->ob.struct_size = (uint32_t)sizeof(lv_ownership_obligation);
    s->ob.flags = jr_u32(r);
    s->ob.obligation_id = jr_u64(r);
    s->ob.object_id = jr_u64(r);
    s->ob.object_generation = jr_u64(r);
    s->ob.dimension = jr_u32(r);
    s->ob.kind = jr_u32(r);
    s->ob.state = jr_u32(r);
    s->ob.reserved = jr_u32(r);
    jr_owner(r, &s->ob.responsible);
    s->ob.obligation_generation = jr_u64(r);
    s->ob.ref = jr_u64(r);
    jr_op(r, &s->ob.op);
    err = jr_evidence(r, &s->ob.evidence, s->ev);
    if (err != LV_OK) {
        return err;
    }
    jr_time(r, &s->ob.created_at);
    jr_time(r, &s->ob.updated_at);
    s->ob.reserved2 = jr_u64(r);
    return r->bad != 0 ? LV_E_TYPE_MISMATCH : LV_OK;
}

lv_err own_event_encode(uint32_t kind, const own_record_slot *rec,
                        const own_transfer_slot *tr,
                        const own_obligation_slot *const *obs, uint32_t nobs,
                        uint8_t **out, size_t *out_len)
{
    jbuf b;
    jbuf ent;
    lv_err err;
    uint32_t count;
    uint32_t i;

    if (out == NULL || out_len == NULL) {
        return LV_E_INTERNAL;
    }
    *out = NULL;
    *out_len = 0u;
    if (kind == OWN_JEV_NONE || kind > OWN_JEV_END_MAX) {
        return LV_E_INTERNAL;
    }
    if (nobs > 0u && obs == NULL) {
        return LV_E_INTERNAL;
    }
    count = (rec != NULL ? 1u : 0u) + (tr != NULL ? 1u : 0u) + nobs;
    if (count == 0u) {
        return LV_E_INTERNAL;
    }
    memset(&b, 0, sizeof(b));
    memset(&ent, 0, sizeof(ent));
    jb_raw(&b, (const uint8_t *)LVMPS_OWNERSHIP_JOURNAL_MAGIC, 8u);
    jb_u32(&b, LVMPS_OWNERSHIP_JOURNAL_FORMAT);
    jb_u32(&b, kind);
    jb_u32(&b, count);
    if (rec != NULL) {
        memset(&ent, 0, sizeof(ent));
        err = jb_record(&ent, rec);
        jb_u32(&b, OWN_JENTITY_RECORD);
        jb_u32(&b, err == LV_OK ? (uint32_t)ent.len : 0u);
        jb_raw(&b, ent.p, ent.len);
        free(ent.p);
        memset(&ent, 0, sizeof(ent));
        if (err != LV_OK) {
            free(b.p);
            return err;
        }
    }
    if (tr != NULL) {
        memset(&ent, 0, sizeof(ent));
        err = jb_transfer(&ent, tr);
        jb_u32(&b, OWN_JENTITY_TRANSFER);
        jb_u32(&b, err == LV_OK ? (uint32_t)ent.len : 0u);
        jb_raw(&b, ent.p, ent.len);
        free(ent.p);
        memset(&ent, 0, sizeof(ent));
        if (err != LV_OK) {
            free(b.p);
            return err;
        }
    }
    for (i = 0u; i < nobs; ++i) {
        if (obs[i] == NULL) {
            free(b.p);
            return LV_E_INTERNAL;
        }
        memset(&ent, 0, sizeof(ent));
        err = jb_obligation(&ent, obs[i]);
        jb_u32(&b, OWN_JENTITY_OBLIGATION);
        jb_u32(&b, err == LV_OK ? (uint32_t)ent.len : 0u);
        jb_raw(&b, ent.p, ent.len);
        free(ent.p);
        memset(&ent, 0, sizeof(ent));
        if (err != LV_OK) {
            free(b.p);
            return err;
        }
    }
    if (b.oom != 0) {
        free(b.p);
        return LV_E_ARENA_FULL;
    }
    *out = b.p;
    *out_len = b.len;
    return LV_OK;
}

lv_err own_event_decode(const uint8_t *buf, size_t len, own_event *out)
{
    jrd r;
    uint32_t count;
    uint32_t i;
    uint32_t nrec = 0u;
    uint32_t ntr = 0u;
    uint32_t nob = 0u;
    size_t pos;
    uint32_t format;
    lv_err err = LV_OK;

    if (out == NULL || buf == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    if (len < 20u || memcmp(buf, LVMPS_OWNERSHIP_JOURNAL_MAGIC, 8u) != 0) {
        return LV_E_TYPE_MISMATCH;
    }
    memset(&r, 0, sizeof(r));
    r.p = buf;
    r.len = len;
    r.off = 8u;
    format = jr_u32(&r);
    if (format != LVMPS_OWNERSHIP_JOURNAL_FORMAT) {
        return LV_E_TYPE_MISMATCH;
    }
    out->kind = jr_u32(&r);
    count = jr_u32(&r);
    if (r.bad != 0 || out->kind == OWN_JEV_NONE ||
        out->kind > OWN_JEV_END_MAX || count == 0u || count > 1000000u) {
        return LV_E_TYPE_MISMATCH;
    }
    /* First pass: count entity types. */
    pos = r.off;
    for (i = 0u; i < count; ++i) {
        uint32_t type;
        uint32_t elen;
        if (pos + 8u > len) {
            return LV_E_TYPE_MISMATCH;
        }
        r.off = pos;
        type = jr_u32(&r);
        elen = jr_u32(&r);
        if (r.bad != 0 || elen > len - r.off) {
            return LV_E_TYPE_MISMATCH;
        }
        if (type == OWN_JENTITY_RECORD) {
            nrec++;
        } else if (type == OWN_JENTITY_TRANSFER) {
            ntr++;
        } else if (type == OWN_JENTITY_OBLIGATION) {
            nob++;
        } else {
            return LV_E_TYPE_MISMATCH;
        }
        pos = r.off + (size_t)elen;
    }
    if (pos != len) {
        return LV_E_TYPE_MISMATCH;
    }
    if (nrec > 0u) {
        out->records = (own_record_slot *)calloc(nrec, sizeof(*out->records));
        if (out->records == NULL) {
            return LV_E_ARENA_FULL;
        }
    }
    if (ntr > 0u) {
        out->transfers = (own_transfer_slot *)calloc(ntr, sizeof(*out->transfers));
        if (out->transfers == NULL) {
            free(out->records);
            out->records = NULL;
            return LV_E_ARENA_FULL;
        }
    }
    if (nob > 0u) {
        out->obligations =
            (own_obligation_slot *)calloc(nob, sizeof(*out->obligations));
        if (out->obligations == NULL) {
            free(out->records);
            free(out->transfers);
            out->records = NULL;
            out->transfers = NULL;
            return LV_E_ARENA_FULL;
        }
    }
    out->n_records = nrec;
    out->n_transfers = ntr;
    out->n_obligations = nob;
    nrec = 0u;
    ntr = 0u;
    nob = 0u;

    r.off = pos; /* reset below by direct walk */
    pos = 8u + 4u + 4u + 4u;
    for (i = 0u; i < count; ++i) {
        uint32_t type;
        uint32_t elen;
        jrd ent;
        r.off = pos;
        type = jr_u32(&r);
        elen = jr_u32(&r);
        memset(&ent, 0, sizeof(ent));
        ent.p = buf + r.off;
        ent.len = (size_t)elen;
        ent.off = 0u;
        if (type == OWN_JENTITY_RECORD) {
            err = jr_record(&ent, &out->records[nrec++]);
        } else if (type == OWN_JENTITY_TRANSFER) {
            err = jr_transfer(&ent, &out->transfers[ntr++]);
        } else {
            err = jr_obligation(&ent, &out->obligations[nob++]);
        }
        if (err != LV_OK) {
            break;
        }
        if (ent.bad != 0 || ent.off != ent.len) {
            err = LV_E_TYPE_MISMATCH;
            break;
        }
        pos = r.off + (size_t)elen;
    }
    if (err != LV_OK) {
        own_event_free(out);
    }
    return err;
}

void own_event_free(own_event *ev)
{
    if (ev == NULL) {
        return;
    }
    free(ev->records);
    free(ev->transfers);
    free(ev->obligations);
    memset(ev, 0, sizeof(*ev));
}

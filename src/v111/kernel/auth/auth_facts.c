/* lv-MPS v1.11 authorization facts codecs (M4).
 *
 * Implements plugin/auth.h helpers:
 *   lvmps_auth_op_facts_encode/decode           (LVMPS_AUTH_FACTS_CODEC_OP_V1)
 *   lvmps_auth_mode_grant_facts_encode/decode   (LVMPS_AUTH_FACTS_CODEC_MODE_GRANT_V1)
 *
 * Canonical bytes: little-endian, no padding, field order as declared in the
 * structs; struct_size is part of the bytes and must equal sizeof of the struct
 * on both encode and decode. Reserved fields and unknown flags are rejected.
 * Pure functions: no allocation, no lock, no I/O.
 */
#include <lvmps/plugin/auth.h>

#include <string.h>

#define AF_COMPONENT "lvmps.auth.facts"
#define AF_DETAIL "auth.facts"

static lv_err af_fail(lv_diag *diag, lv_err err, lv_reason reason,
                      const char *loc, const char *detail) {
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->component = AF_COMPONENT;
        diag->component_version = 1u;
        diag->location = loc;
        diag->detail = detail;
    }
    return err;
}

typedef struct af_writer {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool overflow;
} af_writer;

static void afw_u32(af_writer *w, uint32_t v) {
    uint32_t i;
    if (w->overflow || w->len + 4u > w->cap) {
        w->overflow = true;
        return;
    }
    for (i = 0u; i < 4u; ++i) {
        w->buf[w->len + i] = (uint8_t)(v >> (8u * i));
    }
    w->len += 4u;
}

static void afw_u64(af_writer *w, uint64_t v) {
    uint32_t i;
    if (w->overflow || w->len + 8u > w->cap) {
        w->overflow = true;
        return;
    }
    for (i = 0u; i < 8u; ++i) {
        w->buf[w->len + i] = (uint8_t)(v >> (8u * i));
    }
    w->len += 8u;
}

static void afw_cell(af_writer *w, lv_cell_id c) {
    afw_u64(w, c.realm);
    afw_u64(w, c.instance);
    afw_u64(w, c.generation);
}

static void afw_time(af_writer *w, lv_mono_time t) {
    afw_u64(w, t.ns);
    afw_u64(w, t.boot_generation);
}

typedef struct af_reader {
    const uint8_t *buf;
    size_t len;
    size_t pos;
    bool bad;
} af_reader;

static uint32_t afr_u32(af_reader *r) {
    uint32_t v = 0u;
    uint32_t i;
    if (r->bad || r->pos + 4u > r->len) {
        r->bad = true;
        return 0u;
    }
    for (i = 0u; i < 4u; ++i) {
        v |= (uint32_t)r->buf[r->pos + i] << (8u * i);
    }
    r->pos += 4u;
    return v;
}

static uint64_t afr_u64(af_reader *r) {
    uint64_t v = 0u;
    uint32_t i;
    if (r->bad || r->pos + 8u > r->len) {
        r->bad = true;
        return 0u;
    }
    for (i = 0u; i < 8u; ++i) {
        v |= (uint64_t)r->buf[r->pos + i] << (8u * i);
    }
    r->pos += 8u;
    return v;
}

static lv_cell_id afr_cell(af_reader *r) {
    lv_cell_id c;
    c.realm = afr_u64(r);
    c.instance = afr_u64(r);
    c.generation = afr_u64(r);
    return c;
}

static lv_mono_time afr_time(af_reader *r) {
    lv_mono_time t;
    t.ns = afr_u64(r);
    t.boot_generation = afr_u64(r);
    return t;
}

/* ---------------------------------------------------------- operation facts */

#define AF_OP_BYTES 120u

static bool op_facts_fields_ok(const lv_auth_op_facts *f) {
    if (f->struct_size != (uint32_t)sizeof(*f)) {
        return false;
    }
    if ((f->flags & (uint32_t)LV_AUTH_OP_FLAG_RESERVED_MASK) != 0u) {
        return false;
    }
    if (f->reserved != 0u) {
        return false;
    }
    return true;
}

lv_err lvmps_auth_op_facts_encode(const lv_auth_op_facts *facts,
                                  lv_bytes_out *out, lv_diag *diag) {
    af_writer w;
    uint8_t buf[AF_OP_BYTES];

    if (facts == NULL || out == NULL || (out->buf == NULL && out->cap != 0u)) {
        return af_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.facts.op.encode.args", AF_DETAIL);
    }
    out->len = 0u;
    if (!op_facts_fields_ok(facts)) {
        return af_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.facts.op.encode.fields", AF_DETAIL);
    }
    memset(&w, 0, sizeof(w));
    w.buf = buf;
    w.cap = sizeof(buf);
    afw_u32(&w, facts->struct_size);
    afw_u32(&w, facts->flags);
    afw_u32(&w, facts->effect_kind);
    afw_u32(&w, facts->target_type);
    afw_u64(&w, facts->units);
    afw_u64(&w, facts->target_object_id);
    afw_u64(&w, facts->target_revision);
    afw_cell(&w, facts->target_owner);
    afw_u64(&w, facts->required_process);
    afw_u64(&w, facts->process_version);
    afw_u64(&w, facts->authority_ref);
    afw_u64(&w, facts->policy_version);
    afw_time(&w, facts->response_deadline);
    afw_u64(&w, facts->reserved);
    if (w.overflow || w.len != sizeof(buf)) {
        return af_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.facts.op.encode.layout", AF_DETAIL);
    }
    if (out->cap < w.len) {
        out->len = w.len;
        return af_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       "auth.facts.op.encode.capacity", AF_DETAIL);
    }
    memcpy(out->buf, buf, w.len);
    out->len = w.len;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

lv_err lvmps_auth_op_facts_decode(lv_bytes_in in, lv_auth_op_facts *out,
                                  lv_diag *diag) {
    af_reader r;
    lv_auth_op_facts f;

    if (out == NULL || (in.ptr == NULL && in.len != 0u)) {
        return af_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.facts.op.decode.args", AF_DETAIL);
    }
    memset(out, 0, sizeof(*out));
    if (in.ptr == NULL || in.len != AF_OP_BYTES) {
        return af_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "auth.facts.op.decode.length", AF_DETAIL);
    }
    memset(&r, 0, sizeof(r));
    r.buf = in.ptr;
    r.len = in.len;
    memset(&f, 0, sizeof(f));
    f.struct_size = afr_u32(&r);
    f.flags = afr_u32(&r);
    f.effect_kind = afr_u32(&r);
    f.target_type = afr_u32(&r);
    f.units = afr_u64(&r);
    f.target_object_id = afr_u64(&r);
    f.target_revision = afr_u64(&r);
    f.target_owner = afr_cell(&r);
    f.required_process = afr_u64(&r);
    f.process_version = afr_u64(&r);
    f.authority_ref = afr_u64(&r);
    f.policy_version = afr_u64(&r);
    f.response_deadline = afr_time(&r);
    f.reserved = afr_u64(&r);
    if (r.bad || r.pos != r.len || !op_facts_fields_ok(&f)) {
        return af_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "auth.facts.op.decode.malformed", AF_DETAIL);
    }
    *out = f;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

/* --------------------------------------------------------- mode-grant facts */

#define AF_MODE_BYTES 136u

static bool mg_facts_fields_ok(const lv_auth_mode_grant_facts *f) {
    if (f->struct_size != (uint32_t)sizeof(*f)) {
        return false;
    }
    if (f->flags != 0u || f->reserved != 0u) {
        return false;
    }
    if ((f->scope_flags & (uint32_t)LV_MODE_SCOPE_FLAG_RESERVED_MASK) != 0u) {
        return false;
    }
    if ((f->subject_relation &
         (uint32_t)LV_MODE_SUBJECT_REL_RESERVED_MASK) != 0u) {
        return false;
    }
    if (f->subject_is_grantor > 1u) {
        return false;
    }
    return true;
}

lv_err lvmps_auth_mode_grant_facts_encode(const lv_auth_mode_grant_facts *facts,
                                          lv_bytes_out *out, lv_diag *diag) {
    af_writer w;
    uint8_t buf[AF_MODE_BYTES];

    if (facts == NULL || out == NULL || (out->buf == NULL && out->cap != 0u)) {
        return af_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.facts.mode.encode.args", AF_DETAIL);
    }
    out->len = 0u;
    if (!mg_facts_fields_ok(facts)) {
        return af_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.facts.mode.encode.fields", AF_DETAIL);
    }
    memset(&w, 0, sizeof(w));
    w.buf = buf;
    w.cap = sizeof(buf);
    afw_u32(&w, facts->struct_size);
    afw_u32(&w, facts->flags);
    afw_u32(&w, facts->requested_mode);
    afw_u32(&w, facts->scope_flags);
    afw_u64(&w, facts->subject_realm);
    afw_u64(&w, facts->subject_domain);
    afw_cell(&w, facts->subject_cell);
    afw_cell(&w, facts->parent_cell);
    afw_u32(&w, facts->parent_mode);
    afw_u32(&w, facts->subject_is_grantor);
    afw_u64(&w, facts->parent_grant_generation);
    afw_u64(&w, facts->subject_relation);
    afw_time(&w, facts->expires_at);
    afw_u64(&w, facts->policy_version);
    afw_u64(&w, facts->reserved);
    if (w.overflow || w.len != sizeof(buf)) {
        return af_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.facts.mode.encode.layout", AF_DETAIL);
    }
    if (out->cap < w.len) {
        out->len = w.len;
        return af_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       "auth.facts.mode.encode.capacity", AF_DETAIL);
    }
    memcpy(out->buf, buf, w.len);
    out->len = w.len;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

lv_err lvmps_auth_mode_grant_facts_decode(lv_bytes_in in,
                                          lv_auth_mode_grant_facts *out,
                                          lv_diag *diag) {
    af_reader r;
    lv_auth_mode_grant_facts f;

    if (out == NULL || (in.ptr == NULL && in.len != 0u)) {
        return af_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.facts.mode.decode.args", AF_DETAIL);
    }
    memset(out, 0, sizeof(*out));
    if (in.ptr == NULL || in.len != AF_MODE_BYTES) {
        return af_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "auth.facts.mode.decode.length", AF_DETAIL);
    }
    memset(&r, 0, sizeof(r));
    r.buf = in.ptr;
    r.len = in.len;
    memset(&f, 0, sizeof(f));
    f.struct_size = afr_u32(&r);
    f.flags = afr_u32(&r);
    f.requested_mode = afr_u32(&r);
    f.scope_flags = afr_u32(&r);
    f.subject_realm = afr_u64(&r);
    f.subject_domain = afr_u64(&r);
    f.subject_cell = afr_cell(&r);
    f.parent_cell = afr_cell(&r);
    f.parent_mode = afr_u32(&r);
    f.subject_is_grantor = afr_u32(&r);
    f.parent_grant_generation = afr_u64(&r);
    f.subject_relation = afr_u64(&r);
    f.expires_at = afr_time(&r);
    f.policy_version = afr_u64(&r);
    f.reserved = afr_u64(&r);
    if (r.bad || r.pos != r.len || !mg_facts_fields_ok(&f)) {
        return af_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "auth.facts.mode.decode.malformed", AF_DETAIL);
    }
    *out = f;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

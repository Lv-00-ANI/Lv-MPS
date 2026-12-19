/* lv-MPS v1.11 M6a.B: outbox canonical record/content/journal codecs.
 *
 * Versioned canonical encodings owned by the M6a implementation (frozen
 * outbox.h constant LVMPS_OUTBOX_RECORD_CODEC_V1 = 1; layout documented in
 * audit/implementation/v111-m6a-outbox-report.md). Deterministic,
 * little-endian, no padding, no pointers; all strings are length-prefixed
 * bytes (no NUL); all digests are FNV-1a 64 (traceability/integrity, not
 * security).
 *
 * Journal payload (LV_LOG_KIND_INTENT/OBSERVATION/PENDING/CLOSEOUT/RECONCILE):
 *   header 40 bytes: magic "LVMPS-OBJ" (8), format u32 (1), entry_type u32 (1),
 *     count u32 (1..4096), reserved u32 (0), body_len u64, body_hash u64
 *   body: count * (u32 record_len, record canonical bytes)
 * The store's own log framing (writer_id/kind/op/subject/sequence/checksum) is
 * owned by kernel/store.h; the outbox writer stream is identified by
 * config.writer_id and replayed on open().
 */
#include "internal/outbox/outbox_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- helpers */

int ob_cell_eq(lv_cell_id a, lv_cell_id b)
{
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

int ob_cell_zero(lv_cell_id a)
{
    return a.realm == 0u && a.instance == 0u && a.generation == 0u;
}

int ob_op_eq(lv_op_id a, lv_op_id b)
{
    return a.issuance_domain == b.issuance_domain &&
           a.boot_generation == b.boot_generation &&
           a.sequence == b.sequence;
}

int ob_op_zero(lv_op_id a)
{
    return a.issuance_domain == 0u && a.boot_generation == 0u &&
           a.sequence == 0u;
}

uint64_t ob_hash_str(const char *s)
{
    if (s == NULL || s[0] == '\0') {
        return 0u;
    }
    return lvmps_fnv1a64(s, strlen(s));
}

int ob_str_copy(char *dst, size_t cap, const char *src)
{
    size_t n;
    if (dst == NULL || cap == 0u) {
        return 0;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return 1;
    }
    n = strlen(src);
    if (n >= cap) {
        return 0;
    }
    memcpy(dst, src, n + 1u);
    return 1;
}

int ob_str_valid(const char *s, size_t max_len)
{
    size_t n;
    if (s == NULL) {
        return 0;
    }
    n = strlen(s);
    return n >= 1u && n <= max_len;
}

int ob_ev_empty(const ob_ev *ev)
{
    return ev == NULL || (ev->kind == 0u && ev->len == 0u &&
                          ev->digest == 0u && ev->version == 0u &&
                          ev->flags == 0u);
}

int ob_ev_valid(const ob_ev *ev)
{
    if (ev == NULL) {
        return 0;
    }
    if (ev->kind > (uint32_t)LV_EVIDENCE_DISPOSAL || ev->flags != 0u ||
        ev->len > LVMPS_OUTBOX_EVIDENCE_MAX) {
        return 0;
    }
    if (ev->len > 0u) {
        uint64_t calc = lvmps_fnv1a64(ev->data, ev->len);
        if (ev->digest != calc) {
            return 0;
        }
    } else if (ev->digest != 0u) {
        return 0;
    }
    return 1;
}

int ob_ev_from_input(ob_ev *dst, const lv_evidence *src)
{
    uint64_t calc;
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return 1;
    }
    if (src->kind > (uint32_t)LV_EVIDENCE_DISPOSAL || src->reserved != 0u ||
        src->len > LVMPS_OUTBOX_EVIDENCE_MAX ||
        (src->len > 0u && src->data == NULL)) {
        return 0;
    }
    if (src->len == 0u) {
        if (src->data != NULL || src->digest != 0u) {
            return 0;
        }
        dst->kind = src->kind;
        dst->version = src->version;
        dst->flags = src->flags;
        return 1;
    }
    calc = lvmps_fnv1a64(src->data, src->len);
    if (src->digest != 0u && src->digest != calc) {
        return 0;
    }
    dst->kind = src->kind;
    dst->version = src->version;
    dst->len = (uint32_t)src->len;
    dst->flags = src->flags;
    dst->digest = calc;
    memcpy(dst->data, src->data, src->len);
    return 1;
}

lv_evidence ob_ev_view(const ob_ev *ev)
{
    lv_evidence out;
    memset(&out, 0, sizeof(out));
    if (ev == NULL) {
        return out;
    }
    out.kind = ev->kind;
    out.version = ev->version;
    out.data = ev->len > 0u ? ev->data : NULL;
    out.len = ev->len;
    out.digest = ev->digest;
    out.flags = ev->flags;
    return out;
}

void ob_fill_text(ob_record *rec)
{
    if (rec == NULL) {
        return;
    }
    if (rec->disposal_ref != 0u) {
        (void)snprintf(rec->disposition_text, sizeof(rec->disposition_text),
                       "disposal:%016llx",
                       (unsigned long long)rec->disposal_ref);
    } else if (rec->compensation_ref != 0u) {
        (void)snprintf(rec->disposition_text, sizeof(rec->disposition_text),
                       "compensation:%016llx",
                       (unsigned long long)rec->compensation_ref);
    } else {
        (void)snprintf(rec->disposition_text, sizeof(rec->disposition_text),
                       "none");
    }
    if (rec->deadline.ns == 0u) {
        rec->deadline_text[0] = '\0';
    } else {
        (void)snprintf(rec->deadline_text, sizeof(rec->deadline_text),
                       "deadline:%llu:%llu",
                       (unsigned long long)rec->deadline.ns,
                       (unsigned long long)rec->deadline.boot_generation);
    }
}

/* ------------------------------------------------------------- writer */

typedef struct obw {
    uint8_t *buf;
    size_t len;
    size_t cap;
    int oom;
} obw;

static void obw_reserve(obw *w, size_t extra)
{
    size_t need;
    size_t ncap;
    uint8_t *nb;
    if (w->oom) {
        return;
    }
    if (extra > SIZE_MAX - w->len) {
        w->oom = 1;
        return;
    }
    need = w->len + extra;
    if (need <= w->cap) {
        return;
    }
    ncap = w->cap == 0u ? 512u : w->cap;
    while (ncap < need) {
        if (ncap > SIZE_MAX / 2u) {
            ncap = need;
            break;
        }
        ncap *= 2u;
    }
    nb = (uint8_t *)realloc(w->buf, ncap);
    if (nb == NULL) {
        w->oom = 1;
        return;
    }
    w->buf = nb;
    w->cap = ncap;
}

static void obw_raw(obw *w, const void *data, size_t len)
{
    if (w->oom || len == 0u) {
        return;
    }
    obw_reserve(w, len);
    if (w->oom) {
        return;
    }
    memcpy(w->buf + w->len, data, len);
    w->len += len;
}

static void obw_u32(obw *w, uint32_t v)
{
    uint8_t b[4];
    b[0] = (uint8_t)(v & 0xffu);
    b[1] = (uint8_t)((v >> 8) & 0xffu);
    b[2] = (uint8_t)((v >> 16) & 0xffu);
    b[3] = (uint8_t)((v >> 24) & 0xffu);
    obw_raw(w, b, sizeof(b));
}

static void obw_u64(obw *w, uint64_t v)
{
    uint8_t b[8];
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        b[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
    obw_raw(w, b, sizeof(b));
}

static void obw_str(obw *w, const char *s)
{
    size_t n = s == NULL ? 0u : strlen(s);
    obw_u32(w, (uint32_t)n);
    obw_raw(w, s, n);
}

static void obw_time(obw *w, lv_mono_time t)
{
    obw_u64(w, t.ns);
    obw_u64(w, t.boot_generation);
}

/* ------------------------------------------------------------- reader */

typedef struct obr {
    const uint8_t *buf;
    size_t len;
    size_t pos;
    int bad;
} obr;

static uint32_t obr_u32(obr *r)
{
    uint32_t v;
    if (r->bad || r->pos + 4u > r->len) {
        r->bad = 1;
        return 0u;
    }
    v = (uint32_t)r->buf[r->pos] |
        ((uint32_t)r->buf[r->pos + 1u] << 8) |
        ((uint32_t)r->buf[r->pos + 2u] << 16) |
        ((uint32_t)r->buf[r->pos + 3u] << 24);
    r->pos += 4u;
    return v;
}

static uint64_t obr_u64(obr *r)
{
    uint64_t v = 0u;
    uint32_t i;
    if (r->bad || r->pos + 8u > r->len) {
        r->bad = 1;
        return 0u;
    }
    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)r->buf[r->pos + i]) << (8u * i);
    }
    r->pos += 8u;
    return v;
}

static const uint8_t *obr_raw(obr *r, size_t len)
{
    const uint8_t *p;
    if (r->bad || len > r->len - r->pos) {
        r->bad = 1;
        return NULL;
    }
    p = r->buf + r->pos;
    r->pos += len;
    return p;
}

static const uint8_t *obr_bytes(obr *r, size_t *out_len)
{
    uint32_t n;
    const uint8_t *p;
    if (r->bad) {
        *out_len = 0u;
        return NULL;
    }
    n = obr_u32(r);
    if (r->bad || (size_t)n > r->len - r->pos) {
        r->bad = 1;
        *out_len = 0u;
        return NULL;
    }
    p = r->buf + r->pos;
    r->pos += (size_t)n;
    *out_len = (size_t)n;
    return p;
}

static int obr_str(obr *r, char *dst, size_t cap)
{
    size_t n = 0u;
    const uint8_t *p = obr_bytes(r, &n);
    if (r->bad || n >= cap) {
        r->bad = 1;
        return 0;
    }
    if (n > 0u) {
        memcpy(dst, p, n);
    }
    dst[n] = '\0';
    return 1;
}

static lv_mono_time obr_time(obr *r)
{
    lv_mono_time t;
    t.ns = obr_u64(r);
    t.boot_generation = obr_u64(r);
    return t;
}

/* -------------------------------------------------------- content hash */

uint64_t ob_content_digest(const ob_record *rec)
{
    obw w;
    uint64_t digest;
    uint32_t static_flags;

    memset(&w, 0, sizeof(w));
    obw_raw(&w, "LVMPS-OC", 8u);
    obw_u32(&w, LVMPS_OUTBOX_FORMAT_V1);
    obw_u64(&w, rec->op.issuance_domain);
    obw_u64(&w, rec->op.boot_generation);
    obw_u64(&w, rec->op.sequence);
    obw_u64(&w, rec->contribution_id);
    obw_u64(&w, rec->fault_id);
    obw_u64(&w, rec->domain.realm);
    obw_u64(&w, rec->domain.instance);
    obw_u64(&w, rec->domain.generation);
    obw_u64(&w, rec->task.realm);
    obw_u64(&w, rec->task.instance);
    obw_u64(&w, rec->task.generation);
    obw_u64(&w, rec->instance.realm);
    obw_u64(&w, rec->instance.instance);
    obw_u64(&w, rec->instance.generation);
    obw_u64(&w, rec->execution_generation);
    obw_str(&w, rec->target_ref);
    obw_u64(&w, rec->target_generation);
    obw_u64(&w, rec->expected_version);
    obw_u64(&w, rec->payload_digest);
    obw_u64(&w, (uint64_t)rec->payload_len);
    obw_u32(&w, rec->payload_codec);
    obw_u64(&w, rec->input_version);
    obw_str(&w, rec->idem_scope);
    obw_str(&w, rec->dedup_key);
    obw_u32(&w, rec->idempotent);
    obw_u32(&w, rec->queryable);
    obw_u64(&w, rec->disposal_ref);
    obw_u64(&w, rec->compensation_ref);
    obw_u64(&w, rec->auth_ref);
    obw_str(&w, rec->adapter_id);
    obw_u32(&w, rec->adapter_version);
    static_flags = rec->flags &
                   (LV_OUTBOX_FLAG_FAULT_REPORT | LV_OUTBOX_FLAG_COMPENSATION |
                    LV_OUTBOX_FLAG_IDEMPOTENT | LV_OUTBOX_FLAG_QUERYABLE);
    obw_u32(&w, static_flags);
    if (w.oom) {
        free(w.buf);
        return 0u;
    }
    digest = lvmps_fnv1a64(w.buf, w.len);
    free(w.buf);
    return digest;
}

/* --------------------------------------------------------- record codec */

static lv_err codec_fail(lv_diag *diag)
{
    return ob_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                   LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.codec");
}

static void build_record_bytes(ob_record *rec, obw *w)
{
    uint32_t flags = rec->flags & ~(uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
    uint32_t payload_inline_len =
        rec->payload_offloaded != 0u ? 0u : rec->payload_len;

    obw_raw(w, LVMPS_OUTBOX_RECORD_MAGIC, 8u);
    obw_u32(w, LVMPS_OUTBOX_FORMAT_V1);
    obw_u32(w, flags);
    obw_u32(w, rec->state);
    obw_u32(w, rec->pending_reason);
    obw_u32(w, rec->idempotent);
    obw_u32(w, rec->queryable);
    obw_u32(w, rec->send_attempted);
    obw_u64(w, rec->record_id);
    obw_u64(w, rec->record_generation);
    obw_u64(w, rec->op.issuance_domain);
    obw_u64(w, rec->op.boot_generation);
    obw_u64(w, rec->op.sequence);
    obw_u64(w, rec->contribution_id);
    obw_u64(w, rec->fault_id);
    obw_u64(w, rec->domain.realm);
    obw_u64(w, rec->domain.instance);
    obw_u64(w, rec->domain.generation);
    obw_u64(w, rec->task.realm);
    obw_u64(w, rec->task.instance);
    obw_u64(w, rec->task.generation);
    obw_u64(w, rec->instance.realm);
    obw_u64(w, rec->instance.instance);
    obw_u64(w, rec->instance.generation);
    obw_u64(w, rec->execution_generation);
    obw_u64(w, rec->target_ref_hash);
    obw_u64(w, rec->target_generation);
    obw_u64(w, rec->expected_version);
    obw_u64(w, rec->payload_digest);
    obw_u64(w, (uint64_t)rec->payload_len);
    obw_u32(w, rec->payload_codec);
    obw_u32(w, rec->payload_offloaded);
    obw_u64(w, rec->input_version);
    obw_u64(w, rec->idem_scope_hash);
    obw_u64(w, rec->dedup_key_hash);
    obw_u64(w, rec->disposal_ref);
    obw_u64(w, rec->compensation_ref);
    obw_u64(w, rec->auth_ref);
    obw_u64(w, rec->responsible_hash);
    obw_u64(w, rec->handover_ref);
    obw_u64(w, rec->adapter_id_hash);
    obw_u32(w, rec->adapter_version);
    obw_u32(w, rec->adapter_caps);
    obw_u32(w, rec->resolution);
    obw_u32(w, rec->attempts);
    obw_u32(w, rec->max_attempts);
    obw_u32(w, rec->conflict_isolated);
    obw_u64(w, rec->send_claim_owner);
    obw_u64(w, rec->send_claim_id);
    obw_u64(w, rec->external_ref_hash);
    obw_u64(w, rec->content_hash);
    obw_u32(w, rec->receipt.kind);
    obw_u32(w, rec->receipt.version);
    obw_u32(w, rec->receipt.len);
    obw_u32(w, rec->receipt.flags);
    obw_u64(w, rec->receipt.digest);
    obw_u32(w, rec->evidence.kind);
    obw_u32(w, rec->evidence.version);
    obw_u32(w, rec->evidence.len);
    obw_u32(w, rec->evidence.flags);
    obw_u64(w, rec->evidence.digest);
    obw_u32(w, rec->last_status);
    obw_u32(w, rec->last_reason);
    obw_time(w, rec->next_retry_at);
    obw_time(w, rec->deadline);
    obw_time(w, rec->response_deadline);
    obw_time(w, rec->created_at);
    obw_time(w, rec->updated_at);
    obw_u32(w, rec->required_durability);
    obw_u32(w, 0u);
    obw_str(w, rec->target_ref);
    obw_str(w, rec->idem_scope);
    obw_str(w, rec->dedup_key);
    obw_str(w, rec->responsible);
    obw_str(w, rec->adapter_id);
    obw_str(w, rec->external_ref);
    obw_u32(w, payload_inline_len);
    if (payload_inline_len > 0u) {
        obw_raw(w, rec->payload, payload_inline_len);
    }
    obw_raw(w, rec->receipt.data, rec->receipt.len);
    obw_raw(w, rec->evidence.data, rec->evidence.len);
}

static lv_err record_encode_alloc(ob_record *rec, uint8_t **out_buf,
                                  size_t *out_len, uint64_t *out_digest,
                                  lv_diag *diag)
{
    obw w;
    uint64_t digest;
    uint8_t *buf;
    size_t len;

    memset(&w, 0, sizeof(w));
    build_record_bytes(rec, &w);
    if (w.oom) {
        free(w.buf);
        return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.codec");
    }
    digest = lvmps_fnv1a64(w.buf, w.len);
    obw_u64(&w, digest);
    if (w.oom) {
        free(w.buf);
        return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.codec");
    }
    len = w.len;
    buf = w.buf;
    if (out_buf != NULL) {
        *out_buf = buf;
    } else {
        free(buf);
    }
    if (out_len != NULL) {
        *out_len = len;
    }
    if (out_digest != NULL) {
        *out_digest = digest;
    }
    return LV_OK;
}

uint64_t ob_record_canonical_digest(const ob_record *rec)
{
    uint64_t digest = 0u;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (rec == NULL) {
        return 0u;
    }
    if (record_encode_alloc((ob_record *)rec, NULL, NULL, &digest, &d) != LV_OK) {
        return 0u;
    }
    return digest;
}

lv_err ob_record_encode(const ob_record *rec, lv_bytes_out *out,
                        uint64_t *out_digest, lv_diag *diag)
{
    uint64_t digest;
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_err err;

    if (rec == NULL || out == NULL) {
        return ob_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_OUTBOX_DETAIL_ARGS, "outbox.codec");
    }
    err = record_encode_alloc((ob_record *)rec, &buf, &len, &digest, diag);
    if (err != LV_OK) {
        return err;
    }
    if (out->cap < len) {
        out->len = len;
        free(buf);
        return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.codec");
    }
    if (out->buf == NULL) {
        out->len = len;
        free(buf);
        return ob_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_OUTBOX_DETAIL_ARGS, "outbox.codec");
    }
    memcpy(out->buf, buf, len);
    out->len = len;
    free(buf);
    if (out_digest != NULL) {
        *out_digest = digest;
    }
    return LV_OK;
}

static int flags_valid(uint32_t flags)
{
    return (flags & LV_OUTBOX_FLAG_RESERVED_MASK) == 0u;
}

static int ev_struct_valid(const ob_ev *ev)
{
    if (ev->kind > (uint32_t)LV_EVIDENCE_DISPOSAL || ev->flags != 0u ||
        ev->len > LVMPS_OUTBOX_EVIDENCE_MAX) {
        return 0;
    }
    if (ev->len > 0u) {
        return ev->digest == lvmps_fnv1a64(ev->data, ev->len);
    }
    return ev->digest == 0u;
}

static lv_err record_decode_inner(lv_bytes_in bytes, ob_record *out,
                                  lv_diag *diag)
{
    obr r;
    const uint8_t *p;
    uint64_t body_end_pos;
    uint64_t stored_digest;
    uint64_t calc_digest;
    uint32_t format;
    uint32_t payload_inline_len;
    uint32_t reserved;
    uint32_t flags;

    memset(out, 0, sizeof(*out));
    if (bytes.ptr == NULL || bytes.len < 16u) {
        return codec_fail(diag);
    }
    r.buf = bytes.ptr;
    r.len = bytes.len;
    r.pos = 0u;
    r.bad = 0;

    p = obr_raw(&r, 8u);
    if (r.bad || p == NULL || memcmp(p, LVMPS_OUTBOX_RECORD_MAGIC, 8u) != 0) {
        return codec_fail(diag);
    }
    format = obr_u32(&r);
    if (r.bad || format != LVMPS_OUTBOX_FORMAT_V1) {
        return codec_fail(diag);
    }
    body_end_pos = (uint64_t)(bytes.len - 8u);
    if (bytes.len < 8u) {
        return codec_fail(diag);
    }
    calc_digest = lvmps_fnv1a64(bytes.ptr, (size_t)body_end_pos);
    stored_digest = 0u;
    {
        const uint8_t *dp = bytes.ptr + (size_t)body_end_pos;
        uint32_t i;
        for (i = 0u; i < 8u; ++i) {
            stored_digest |= ((uint64_t)dp[i]) << (8u * i);
        }
    }
    if (calc_digest != stored_digest) {
        return codec_fail(diag);
    }

    flags = obr_u32(&r);
    out->state = obr_u32(&r);
    out->pending_reason = obr_u32(&r);
    out->idempotent = obr_u32(&r);
    out->queryable = obr_u32(&r);
    out->send_attempted = obr_u32(&r);
    out->record_id = obr_u64(&r);
    out->record_generation = obr_u64(&r);
    out->op.issuance_domain = obr_u64(&r);
    out->op.boot_generation = obr_u64(&r);
    out->op.sequence = obr_u64(&r);
    out->contribution_id = obr_u64(&r);
    out->fault_id = obr_u64(&r);
    out->domain.realm = obr_u64(&r);
    out->domain.instance = obr_u64(&r);
    out->domain.generation = obr_u64(&r);
    out->task.realm = obr_u64(&r);
    out->task.instance = obr_u64(&r);
    out->task.generation = obr_u64(&r);
    out->instance.realm = obr_u64(&r);
    out->instance.instance = obr_u64(&r);
    out->instance.generation = obr_u64(&r);
    out->execution_generation = obr_u64(&r);
    out->target_ref_hash = obr_u64(&r);
    out->target_generation = obr_u64(&r);
    out->expected_version = obr_u64(&r);
    out->payload_digest = obr_u64(&r);
    out->payload_len = (uint32_t)obr_u64(&r);
    out->payload_codec = obr_u32(&r);
    out->payload_offloaded = obr_u32(&r);
    out->input_version = obr_u64(&r);
    out->idem_scope_hash = obr_u64(&r);
    out->dedup_key_hash = obr_u64(&r);
    out->disposal_ref = obr_u64(&r);
    out->compensation_ref = obr_u64(&r);
    out->auth_ref = obr_u64(&r);
    out->responsible_hash = obr_u64(&r);
    out->handover_ref = obr_u64(&r);
    out->adapter_id_hash = obr_u64(&r);
    out->adapter_version = obr_u32(&r);
    out->adapter_caps = obr_u32(&r);
    out->resolution = obr_u32(&r);
    out->attempts = obr_u32(&r);
    out->max_attempts = obr_u32(&r);
    out->conflict_isolated = obr_u32(&r);
    out->send_claim_owner = obr_u64(&r);
    out->send_claim_id = obr_u64(&r);
    out->external_ref_hash = obr_u64(&r);
    out->content_hash = obr_u64(&r);
    out->receipt.kind = obr_u32(&r);
    out->receipt.version = obr_u32(&r);
    out->receipt.len = obr_u32(&r);
    out->receipt.flags = obr_u32(&r);
    out->receipt.digest = obr_u64(&r);
    out->evidence.kind = obr_u32(&r);
    out->evidence.version = obr_u32(&r);
    out->evidence.len = obr_u32(&r);
    out->evidence.flags = obr_u32(&r);
    out->evidence.digest = obr_u64(&r);
    out->last_status = obr_u32(&r);
    out->last_reason = obr_u32(&r);
    out->next_retry_at = obr_time(&r);
    out->deadline = obr_time(&r);
    out->response_deadline = obr_time(&r);
    out->created_at = obr_time(&r);
    out->updated_at = obr_time(&r);
    out->required_durability = obr_u32(&r);
    reserved = obr_u32(&r);
    (void)reserved;

    if (!obr_str(&r, out->target_ref, sizeof(out->target_ref)) ||
        !obr_str(&r, out->idem_scope, sizeof(out->idem_scope)) ||
        !obr_str(&r, out->dedup_key, sizeof(out->dedup_key)) ||
        !obr_str(&r, out->responsible, sizeof(out->responsible)) ||
        !obr_str(&r, out->adapter_id, sizeof(out->adapter_id)) ||
        !obr_str(&r, out->external_ref, sizeof(out->external_ref))) {
        return codec_fail(diag);
    }
    payload_inline_len = obr_u32(&r);
    if (r.bad) {
        return codec_fail(diag);
    }
    if (payload_inline_len > 0u) {
        if (payload_inline_len > LVMPS_OUTBOX_PAYLOAD_MAX) {
            return codec_fail(diag);
        }
        p = obr_raw(&r, payload_inline_len);
        if (r.bad || p == NULL) {
            return codec_fail(diag);
        }
        out->payload = (uint8_t *)malloc(payload_inline_len);
        if (out->payload == NULL) {
            return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.codec");
        }
        memcpy(out->payload, p, payload_inline_len);
    }
    if (out->receipt.len > LVMPS_OUTBOX_EVIDENCE_MAX ||
        out->evidence.len > LVMPS_OUTBOX_EVIDENCE_MAX) {
        return codec_fail(diag);
    }
    p = obr_raw(&r, out->receipt.len);
    if (r.bad || (out->receipt.len > 0u && p == NULL)) {
        return codec_fail(diag);
    }
    if (out->receipt.len > 0u) {
        memcpy(out->receipt.data, p, out->receipt.len);
    }
    p = obr_raw(&r, out->evidence.len);
    if (r.bad || (out->evidence.len > 0u && p == NULL)) {
        return codec_fail(diag);
    }
    if (out->evidence.len > 0u) {
        memcpy(out->evidence.data, p, out->evidence.len);
    }
    if (r.bad || r.pos != (size_t)body_end_pos) {
        return codec_fail(diag);
    }

    out->flags = flags;
    out->record_digest = stored_digest;
    out->persisted = 1u;
    out->achieved_durability = out->required_durability;

    /* structural validation */
    if (!flags_valid(out->flags) ||
        out->state < LV_OUTBOX_INTENT || out->state > LV_OUTBOX_WITHDRAWN ||
        out->pending_reason > LV_OUTBOX_PENDING_OTHER ||
        out->idempotent > 1u || out->queryable > 1u ||
        out->send_attempted > 1u || out->conflict_isolated > 1u ||
        out->resolution > LV_RESOLUTION_ROLLED_BACK ||
        out->max_attempts < 1u ||
        out->record_id == 0u || out->record_generation == 0u ||
        !lvmps_op_id_valid(out->op) ||
        !lvmps_cell_id_valid(out->domain) ||
        (!ob_cell_zero(out->task) && !lvmps_cell_id_valid(out->task)) ||
        !lvmps_cell_id_valid(out->instance) ||
        out->execution_generation == 0u ||
        out->required_durability < LV_AT1_ATOMIC_REPLACE ||
        out->required_durability > LV_AT2_MULTI_FILE ||
        out->payload_offloaded > 1u ||
        out->payload_len > LVMPS_OUTBOX_PAYLOAD_MAX ||
        out->adapter_version == 0u ||
        (out->adapter_caps & LV_OUTBOX_ADAPTER_CAP_RESERVED_MASK) != 0u ||
        (out->receipt.kind > (uint32_t)LV_EVIDENCE_DISPOSAL) ||
        (out->evidence.kind > (uint32_t)LV_EVIDENCE_DISPOSAL) ||
        !ev_struct_valid(&out->receipt) || !ev_struct_valid(&out->evidence)) {
        return codec_fail(diag);
    }
    if ((out->send_claim_id == 0u) != (out->send_claim_owner == 0u)) {
        return codec_fail(diag);
    }
    if (out->idempotent != 0u) {
        if (out->idem_scope[0] == '\0' || out->dedup_key[0] == '\0') {
            return codec_fail(diag);
        }
    } else if (out->idem_scope[0] != '\0' || out->dedup_key[0] != '\0') {
        return codec_fail(diag);
    }
    if (out->target_ref[0] == '\0' ||
        out->responsible[0] == '\0' ||
        out->adapter_id[0] == '\0') {
        return codec_fail(diag);
    }
    if (out->target_ref_hash != ob_hash_str(out->target_ref) ||
        out->idem_scope_hash != ob_hash_str(out->idem_scope) ||
        out->dedup_key_hash != ob_hash_str(out->dedup_key) ||
        out->responsible_hash != ob_hash_str(out->responsible) ||
        out->adapter_id_hash != ob_hash_str(out->adapter_id) ||
        out->external_ref_hash != ob_hash_str(out->external_ref)) {
        return codec_fail(diag);
    }
    if (out->payload_offloaded != 0u) {
        if (out->payload_len == 0u) {
            return codec_fail(diag);
        }
    } else {
        if (out->payload_len == 0u) {
            if (out->payload_digest != 0u) {
                return codec_fail(diag);
            }
        } else {
            if (out->payload == NULL ||
                out->payload_digest != lvmps_fnv1a64(out->payload, out->payload_len)) {
                return codec_fail(diag);
            }
        }
    }
    ob_fill_text(out);
    return LV_OK;
}

lv_err ob_record_decode(lv_bytes_in bytes, ob_record *out, lv_diag *diag)
{
    lv_err err;
    if (out == NULL) {
        return ob_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_OUTBOX_DETAIL_ARGS, "outbox.codec");
    }
    err = record_decode_inner(bytes, out, diag);
    if (err != LV_OK) {
        if (out->payload != NULL) {
            free(out->payload);
            out->payload = NULL;
        }
        memset(out, 0, sizeof(*out));
        return err;
    }
    return LV_OK;
}

/* -------------------------------------------------------- journal codec */

lv_err ob_journal_encode(ob_record *const *recs, uint32_t count,
                         uint8_t **out_buf, size_t *out_len, lv_diag *diag)
{
    obw body;
    obw full;
    uint32_t i;
    uint64_t body_hash;
    uint8_t *buf;

    if (recs == NULL || count == 0u || count > LVMPS_OUTBOX_JOURNAL_MAX_COUNT ||
        out_buf == NULL || out_len == NULL) {
        return ob_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_OUTBOX_DETAIL_ARGS, "outbox.journal");
    }
    memset(&body, 0, sizeof(body));
    for (i = 0u; i < count; ++i) {
        uint8_t *rb = NULL;
        size_t rl = 0u;
        lv_err err = record_encode_alloc(recs[i], &rb, &rl, NULL, diag);
        if (err != LV_OK) {
            free(body.buf);
            return err;
        }
        obw_u32(&body, (uint32_t)rl);
        obw_raw(&body, rb, rl);
        free(rb);
        if (body.oom) {
            free(body.buf);
            return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.journal");
        }
    }
    body_hash = lvmps_fnv1a64(body.buf, body.len);
    memset(&full, 0, sizeof(full));
    obw_raw(&full, LVMPS_OUTBOX_JOURNAL_MAGIC, 8u);
    obw_u32(&full, LVMPS_OUTBOX_FORMAT_V1);
    obw_u32(&full, 1u); /* entry_type = record batch */
    obw_u32(&full, count);
    obw_u32(&full, 0u);
    obw_u64(&full, (uint64_t)body.len);
    obw_u64(&full, body_hash);
    obw_raw(&full, body.buf, body.len);
    free(body.buf);
    if (full.oom) {
        free(full.buf);
        return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.journal");
    }
    if (full.len > LVMPS_STORE_LOG_RECORD_MAX) {
        free(full.buf);
        return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.journal");
    }
    buf = full.buf;
    *out_buf = buf;
    *out_len = full.len;
    return LV_OK;
}

static void free_record_array(ob_record *recs, uint32_t count)
{
    uint32_t i;
    if (recs == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        free(recs[i].payload);
        recs[i].payload = NULL;
    }
    free(recs);
}

lv_err ob_journal_decode(lv_bytes_in payload, ob_record **out_recs,
                         uint32_t *out_count, uint32_t max_count, lv_diag *diag)
{
    obr r;
    const uint8_t *p;
    uint32_t format;
    uint32_t entry_type;
    uint32_t count;
    uint32_t reserved;
    uint64_t body_len;
    uint64_t body_hash;
    uint64_t calc_hash;
    size_t body_start;
    ob_record *recs;
    uint32_t i;

    if (out_recs == NULL || out_count == NULL || payload.ptr == NULL ||
        payload.len < 40u) {
        return codec_fail(diag);
    }
    r.buf = payload.ptr;
    r.len = payload.len;
    r.pos = 0u;
    r.bad = 0;
    p = obr_raw(&r, 8u);
    if (r.bad || p == NULL ||
        memcmp(p, LVMPS_OUTBOX_JOURNAL_MAGIC, 8u) != 0) {
        return codec_fail(diag);
    }
    format = obr_u32(&r);
    entry_type = obr_u32(&r);
    count = obr_u32(&r);
    reserved = obr_u32(&r);
    body_len = obr_u64(&r);
    body_hash = obr_u64(&r);
    if (r.bad || format != LVMPS_OUTBOX_FORMAT_V1 || entry_type != 1u ||
        reserved != 0u || count == 0u || count > LVMPS_OUTBOX_JOURNAL_MAX_COUNT ||
        count > max_count || body_len != (uint64_t)(payload.len - r.pos)) {
        return codec_fail(diag);
    }
    body_start = r.pos;
    calc_hash = lvmps_fnv1a64(payload.ptr + body_start, (size_t)body_len);
    if (calc_hash != body_hash) {
        return codec_fail(diag);
    }
    recs = (ob_record *)calloc(count, sizeof(*recs));
    if (recs == NULL) {
        return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.journal");
    }
    for (i = 0u; i < count; ++i) {
        size_t rl = 0u;
        const uint8_t *rp;
        lv_bytes_in rb;
        lv_err err;
        rp = obr_bytes(&r, &rl);
        if (r.bad || rp == NULL || rl == 0u) {
            free_record_array(recs, count);
            return codec_fail(diag);
        }
        rb.ptr = rp;
        rb.len = rl;
        err = ob_record_decode(rb, &recs[i], diag);
        if (err != LV_OK) {
            free_record_array(recs, count);
            return err;
        }
    }
    if (r.bad || r.pos != payload.len) {
        free_record_array(recs, count);
        return codec_fail(diag);
    }
    *out_recs = recs;
    *out_count = count;
    return LV_OK;
}

/* --------------------------------------------------- payload object name */

void ob_payload_object_name(const ob_record *rec, char *name, size_t cap)
{
    (void)snprintf(name, cap, "payload-%016llx-%016llx",
                   (unsigned long long)rec->record_id,
                   (unsigned long long)rec->payload_digest);
}

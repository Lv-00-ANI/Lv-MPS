/* lv-MPS v1.11 M6b.B: recovery codecs, D-4 retirement record codec and
 * M2 snapshot pair walker.
 *
 * Implements the canonical containers declared in
 * src/v111/internal/recovery/recovery_internal.h. All formats are versioned,
 * little-endian, pointer-free, length-checked and integrity-checked with
 * FNV-1a 64 (traceability/integrity, not a security primitive; SHA-256 content
 * digests come from the store/artifact services). Decoders never repair:
 * bad magic/format/order/bounds/hash are rejected with a named token.
 */
#include "internal/recovery/recovery_internal.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------------- helpers */

lv_err lvmps_recovery_fail(lv_diag *diag, lv_err err, lv_reason reason,
                           const char *detail, const char *location)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->component = LVMPS_RECOVERY_COMPONENT;
        diag->component_version = LVMPS_RECOVERY_PLUGIN_VERSION;
        diag->location = location;
        diag->detail = detail;
    }
    return err;
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void put_u64(uint8_t *p, uint64_t v)
{
    put_u32(p, (uint32_t)(v & 0xffffffffu));
    put_u32(p + 4, (uint32_t)(v >> 32));
}

static uint64_t get_u64(const uint8_t *p)
{
    return (uint64_t)get_u32(p) | ((uint64_t)get_u32(p + 4) << 32);
}

static int hex_lower_valid(const char *s)
{
    size_t n;
    size_t i;
    if (s == NULL) {
        return 0;
    }
    n = strlen(s);
    if (n != 40u && n != 64u) {
        return 0;
    }
    for (i = 0u; i < n; ++i) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return 0;
        }
    }
    return 1;
}

int lvmps_recovery_bytes_equal(const uint8_t *a, size_t alen,
                               const uint8_t *b, size_t blen,
                               uint64_t *first_diff)
{
    size_t n = alen < blen ? alen : blen;
    size_t i;
    for (i = 0u; i < n; ++i) {
        if (a[i] != b[i]) {
            if (first_diff != NULL) {
                *first_diff = (uint64_t)i;
            }
            return 0;
        }
    }
    if (alen != blen) {
        if (first_diff != NULL) {
            *first_diff = (uint64_t)n;
        }
        return 0;
    }
    return 1;
}

/* Buffer writer with bounds checking. */
typedef struct rec_writer {
    uint8_t *buf;
    size_t cap;
    size_t len;
    int overflow;
} rec_writer;

static void rw_bytes(rec_writer *w, const void *data, size_t len)
{
    if (w->overflow != 0 || len > w->cap - w->len) {
        w->overflow = 1;
        return;
    }
    if (len > 0u) {
        memcpy(w->buf + w->len, data, len);
    }
    w->len += len;
}

static void rw_u32(rec_writer *w, uint32_t v)
{
    uint8_t b[4];
    put_u32(b, v);
    rw_bytes(w, b, sizeof(b));
}

static void rw_u64(rec_writer *w, uint64_t v)
{
    uint8_t b[8];
    put_u64(b, v);
    rw_bytes(w, b, sizeof(b));
}

static void rw_str(rec_writer *w, const char *s)
{
    size_t n = s == NULL ? 0u : strlen(s);
    rw_u32(w, (uint32_t)n);
    if (n > 0u) {
        rw_bytes(w, s, n);
    }
}

static void rw_evidence(rec_writer *w, uint32_t kind, uint32_t version,
                        uint64_t digest, const uint8_t *data, uint32_t len)
{
    rw_u32(w, kind);
    rw_u32(w, version);
    rw_u64(w, digest);
    rw_u32(w, len);
    if (len > 0u && data != NULL) {
        rw_bytes(w, data, len);
    } else if (len > 0u) {
        w->overflow = 1;
    }
}

/* Buffer reader with bounds checking. */
typedef struct rec_reader {
    const uint8_t *buf;
    size_t len;
    size_t pos;
    int bad;
} rec_reader;

static uint32_t rr_u32(rec_reader *r)
{
    uint32_t v;
    if (r->bad != 0 || r->len - r->pos < 4u) {
        r->bad = 1;
        return 0u;
    }
    v = get_u32(r->buf + r->pos);
    r->pos += 4u;
    return v;
}

static uint64_t rr_u64(rec_reader *r)
{
    uint64_t v;
    if (r->bad != 0 || r->len - r->pos < 8u) {
        r->bad = 1;
        return 0u;
    }
    v = get_u64(r->buf + r->pos);
    r->pos += 8u;
    return v;
}

/* Read a length-prefixed string into dst (cap includes NUL); rejects strings
 * longer than cap-1, or longer than any sane bound when dst == NULL (skip). */
static int rr_str(rec_reader *r, char *dst, size_t cap)
{
    uint32_t n = rr_u32(r);
    if (r->bad != 0 || n > r->len - r->pos) {
        r->bad = 1;
        return 0;
    }
    if (dst != NULL) {
        if ((size_t)n >= cap) {
            r->bad = 1;
            return 0;
        }
        if (n > 0u) {
            memcpy(dst, r->buf + r->pos, n);
        }
        dst[n] = '\0';
    }
    r->pos += n;
    return 1;
}

/* Skip a length-prefixed string without materializing it. */
static int rr_skip_str(rec_reader *r)
{
    uint32_t n = rr_u32(r);
    if (r->bad != 0 || n > r->len - r->pos) {
        r->bad = 1;
        return 0;
    }
    r->pos += n;
    return 1;
}

static int rr_evidence(rec_reader *r, uint32_t *kind, uint32_t *version,
                       uint64_t *digest, uint8_t *data, size_t data_cap,
                       uint32_t *out_len)
{
    uint32_t k = rr_u32(r);
    uint32_t v = rr_u32(r);
    uint64_t d = rr_u64(r);
    uint32_t n = rr_u32(r);
    if (r->bad != 0 || n > r->len - r->pos) {
        r->bad = 1;
        return 0;
    }
    if (data != NULL) {
        if ((size_t)n > data_cap) {
            r->bad = 1;
            return 0;
        }
        if (n > 0u) {
            memcpy(data, r->buf + r->pos, n);
        }
    }
    r->pos += n;
    *kind = k;
    *version = v;
    *digest = d;
    *out_len = n;
    return 1;
}

/* ----------------------------------------------------- ledger container */

lv_err lvmps_recovery_ledger_encode(uint32_t rec_type, const uint8_t *payload,
                                    size_t payload_len, uint8_t *out,
                                    size_t cap, size_t *out_len, lv_diag *diag)
{
    uint8_t hdr[LVMPS_RECOVERY_LEDGER_HEADER_BYTES];
    uint64_t ph;
    uint64_t rh;
    size_t total;

    if (payload == NULL && payload_len > 0u) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS, "ledger.encode");
    }
    if (payload_len > LVMPS_RECOVERY_LEDGER_MAX_BYTES ||
        rec_type == 0u || rec_type > LVMPS_RECOVERY_LEDGER_TYPE_RUN) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS, "ledger.encode");
    }
    total = sizeof(hdr) + payload_len;
    if (out_len != NULL) {
        *out_len = total;
    }
    if (out == NULL || cap < total) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_STORE_DETAIL_SIZE, "ledger.encode");
    }
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, LVMPS_RECOVERY_LEDGER_MAGIC,
           LVMPS_RECOVERY_LEDGER_MAGIC_LEN);
    put_u32(hdr + 8, LVMPS_RECOVERY_LEDGER_FORMAT_V1);
    put_u32(hdr + 12, rec_type);
    put_u64(hdr + 16, (uint64_t)payload_len);
    ph = lvmps_fnv1a64(payload, payload_len);
    put_u64(hdr + 24, ph);
    memcpy(out, hdr, sizeof(hdr));
    if (payload_len > 0u) {
        memcpy(out + sizeof(hdr), payload, payload_len);
    }
    {
        uint64_t h = lvmps_fnv1a64(out, 32u);
        size_t k;
        for (k = 0u; k < payload_len; ++k) {
            h ^= (uint64_t)out[LVMPS_RECOVERY_LEDGER_HEADER_BYTES + k];
            h *= UINT64_C(1099511628211);
        }
        rh = h;
    }
    put_u64(out + 32, rh);
    return LV_OK;
}

lv_err lvmps_recovery_ledger_decode(lv_bytes_in raw, uint32_t *out_type,
                                    lv_bytes_in *out_payload, lv_diag *diag)
{
    uint64_t payload_len;
    uint64_t ph;
    uint64_t rh;
    uint64_t want;

    if (raw.len < LVMPS_RECOVERY_LEDGER_HEADER_BYTES || raw.ptr == NULL ||
        out_type == NULL || out_payload == NULL) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                   "ledger.decode");
    }
    if (memcmp(raw.ptr, LVMPS_RECOVERY_LEDGER_MAGIC,
               LVMPS_RECOVERY_LEDGER_MAGIC_LEN) != 0 ||
        get_u32(raw.ptr + 8) != LVMPS_RECOVERY_LEDGER_FORMAT_V1 ||
        get_u64(raw.ptr + 40) != 0u || get_u64(raw.ptr + 48) != 0u ||
        get_u64(raw.ptr + 56) != 0u) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                   "ledger.decode");
    }
    *out_type = get_u32(raw.ptr + 12);
    if (*out_type == 0u || *out_type > LVMPS_RECOVERY_LEDGER_TYPE_RUN) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                   "ledger.decode");
    }
    payload_len = get_u64(raw.ptr + 16);
    if (payload_len > LVMPS_RECOVERY_LEDGER_MAX_BYTES ||
        raw.len != LVMPS_RECOVERY_LEDGER_HEADER_BYTES + payload_len) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                   "ledger.decode");
    }
    out_payload->ptr = raw.ptr + LVMPS_RECOVERY_LEDGER_HEADER_BYTES;
    out_payload->len = (size_t)payload_len;
    ph = lvmps_fnv1a64(out_payload->ptr, out_payload->len);
    if (ph != get_u64(raw.ptr + 24)) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                   "ledger.decode");
    }
    {
        uint64_t h = lvmps_fnv1a64(raw.ptr, 32u);
        size_t k;
        for (k = 0u; k < out_payload->len; ++k) {
            h ^= (uint64_t)out_payload->ptr[k];
            h *= UINT64_C(1099511628211);
        }
        want = h;
    }
    rh = get_u64(raw.ptr + 32);
    if (rh != want) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                   "ledger.decode");
    }
    return LV_OK;
}

/* --------------------------------------------------------- item records */

static int resolution_valid(uint32_t v)
{
    return v == (uint32_t)LV_RESOLUTION_UNKNOWN ||
           v == (uint32_t)LV_RESOLUTION_COMMITTED ||
           v == (uint32_t)LV_RESOLUTION_ROLLED_BACK;
}

static int action_valid(uint32_t v)
{
    return v <= (uint32_t)LV_RECOVERY_ACTION_BLOCKED;
}

static int item_closed(uint32_t resolution, uint32_t action)
{
    return resolution == (uint32_t)LV_RESOLUTION_COMMITTED ||
           resolution == (uint32_t)LV_RESOLUTION_ROLLED_BACK ||
           action == (uint32_t)LV_RECOVERY_ACTION_CONFIRMED ||
           action == (uint32_t)LV_RECOVERY_ACTION_NOT_PERFORMED;
}

lv_err lvmps_recovery_item_encode(const lvmps_recovery_item *it, uint8_t *out,
                                  size_t cap, size_t *out_len, lv_diag *diag)
{
    rec_writer w;

    if (it == NULL) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS, "item.encode");
    }
    memset(&w, 0, sizeof(w));
    w.buf = out;
    w.cap = cap;
    rw_u64(&w, it->op.issuance_domain);
    rw_u64(&w, it->op.boot_generation);
    rw_u64(&w, it->op.sequence);
    rw_u64(&w, it->task.realm);
    rw_u64(&w, it->task.instance);
    rw_u64(&w, it->task.generation);
    rw_u64(&w, it->execution_generation);
    rw_u32(&w, it->block_reason);
    rw_u32(&w, it->resolution);
    rw_u32(&w, it->action);
    rw_u32(&w, 0u);
    rw_u64(&w, it->expected_version);
    rw_u64(&w, it->handover_ref);
    rw_str(&w, it->scope);
    rw_str(&w, it->resources);
    rw_str(&w, it->target_ref);
    rw_str(&w, it->disposition_ref);
    rw_str(&w, it->responsible);
    rw_str(&w, it->next_responsible);
    rw_str(&w, it->deadline);
    rw_evidence(&w, it->evidence_kind, it->evidence_version,
                it->evidence_digest, it->evidence_data, it->evidence_len);
    if (out_len != NULL) {
        *out_len = w.len;
    }
    if (w.overflow != 0 || out == NULL) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS, "item.encode");
    }
    return LV_OK;
}

lv_err lvmps_recovery_item_decode(const uint8_t *buf, size_t len,
                                  size_t *consumed, lvmps_recovery_item *out,
                                  lv_diag *diag)
{
    rec_reader r;
    uint32_t reserved;

    if (buf == NULL || out == NULL) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                   "item.decode");
    }
    memset(out, 0, sizeof(*out));
    memset(&r, 0, sizeof(r));
    r.buf = buf;
    r.len = len;
    out->op.issuance_domain = rr_u64(&r);
    out->op.boot_generation = rr_u64(&r);
    out->op.sequence = rr_u64(&r);
    out->task.realm = rr_u64(&r);
    out->task.instance = rr_u64(&r);
    out->task.generation = rr_u64(&r);
    out->execution_generation = rr_u64(&r);
    out->block_reason = rr_u32(&r);
    out->resolution = rr_u32(&r);
    out->action = rr_u32(&r);
    reserved = rr_u32(&r);
    out->expected_version = rr_u64(&r);
    out->handover_ref = rr_u64(&r);
    (void)rr_str(&r, out->scope, sizeof(out->scope));
    (void)rr_str(&r, out->resources, sizeof(out->resources));
    (void)rr_str(&r, out->target_ref, sizeof(out->target_ref));
    (void)rr_str(&r, out->disposition_ref, sizeof(out->disposition_ref));
    (void)rr_str(&r, out->responsible, sizeof(out->responsible));
    (void)rr_str(&r, out->next_responsible, sizeof(out->next_responsible));
    (void)rr_str(&r, out->deadline, sizeof(out->deadline));
    (void)rr_evidence(&r, &out->evidence_kind, &out->evidence_version,
                      &out->evidence_digest, out->evidence_data,
                      sizeof(out->evidence_data), &out->evidence_len);
    if (r.bad != 0 || reserved != 0u || !lvmps_op_id_valid(out->op) ||
        !resolution_valid(out->resolution) || !action_valid(out->action)) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                   "item.decode");
    }
    out->used = 1u;
    out->closed = item_closed(out->resolution, out->action) ? 1u : 0u;
    out->origin = LVMPS_RECOVERY_ORIGIN_LEDGER;
    if (consumed != NULL) {
        *consumed = r.pos;
    }
    return LV_OK;
}

/* ------------------------------------------------------ findings / runs */

lv_err lvmps_recovery_run_payload(uint64_t run_id, uint8_t *out, size_t cap,
                                  size_t *out_len, lv_diag *diag)
{
    if (out == NULL || cap < 8u) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS, "run.encode");
    }
    put_u64(out, run_id);
    if (out_len != NULL) {
        *out_len = 8u;
    }
    return LV_OK;
}

lv_err lvmps_recovery_finding_encode(const lvmps_recovery_finding *f,
                                     uint64_t run_id, uint8_t *out,
                                     size_t cap, size_t *out_len, lv_diag *diag)
{
    rec_writer w;

    if (f == NULL) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "finding.encode");
    }
    memset(&w, 0, sizeof(w));
    w.buf = out;
    w.cap = cap;
    rw_u64(&w, run_id);
    rw_u64(&w, f->op.issuance_domain);
    rw_u64(&w, f->op.boot_generation);
    rw_u64(&w, f->op.sequence);
    rw_u32(&w, f->case_kind);
    rw_u32(&w, f->disposition);
    rw_u32(&w, f->flags);
    rw_u32(&w, 0u);
    rw_str(&w, f->transaction_id);
    rw_str(&w, f->intent_ref);
    rw_str(&w, f->commit_ref);
    rw_str(&w, f->result_ref);
    rw_str(&w, f->write_set_digest);
    rw_str(&w, f->actual_digest);
    rw_str(&w, f->affected_scope);
    rw_str(&w, f->next_responsible);
    rw_evidence(&w, f->evidence_kind, f->evidence_version,
                f->evidence_digest, f->evidence_data, f->evidence_len);
    if (out_len != NULL) {
        *out_len = w.len;
    }
    if (w.overflow != 0 || out == NULL) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "finding.encode");
    }
    return LV_OK;
}

lv_err lvmps_recovery_finding_decode(const uint8_t *buf, size_t len,
                                     size_t *consumed, uint64_t *out_run_id,
                                     lvmps_recovery_finding *out, lv_diag *diag)
{
    rec_reader r;

    if (buf == NULL || out == NULL) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                   "finding.decode");
    }
    memset(out, 0, sizeof(*out));
    memset(&r, 0, sizeof(r));
    r.buf = buf;
    r.len = len;
    if (out_run_id != NULL) {
        *out_run_id = rr_u64(&r);
    } else {
        (void)rr_u64(&r);
    }
    out->op.issuance_domain = rr_u64(&r);
    out->op.boot_generation = rr_u64(&r);
    out->op.sequence = rr_u64(&r);
    out->case_kind = rr_u32(&r);
    out->disposition = rr_u32(&r);
    out->flags = rr_u32(&r);
    (void)rr_u32(&r);
    (void)rr_str(&r, out->transaction_id, sizeof(out->transaction_id));
    (void)rr_str(&r, out->intent_ref, sizeof(out->intent_ref));
    (void)rr_str(&r, out->commit_ref, sizeof(out->commit_ref));
    (void)rr_str(&r, out->result_ref, sizeof(out->result_ref));
    (void)rr_str(&r, out->write_set_digest, sizeof(out->write_set_digest));
    (void)rr_str(&r, out->actual_digest, sizeof(out->actual_digest));
    (void)rr_str(&r, out->affected_scope, sizeof(out->affected_scope));
    (void)rr_str(&r, out->next_responsible, sizeof(out->next_responsible));
    (void)rr_evidence(&r, &out->evidence_kind, &out->evidence_version,
                      &out->evidence_digest, out->evidence_data,
                      sizeof(out->evidence_data), &out->evidence_len);
    if (r.bad != 0 || out->case_kind == 0u || out->case_kind > 4u ||
        (out->disposition != 0u && out->disposition > 6u)) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                   "finding.decode");
    }
    if (consumed != NULL) {
        *consumed = r.pos;
    }
    return LV_OK;
}

lv_err lvmps_recovery_report_encode(const lv_recovery_report *report,
                                    uint64_t run_id, uint8_t *out, size_t cap,
                                    size_t *out_len, lv_diag *diag)
{
    rec_writer w;

    if (report == NULL) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "report.encode");
    }
    memset(&w, 0, sizeof(w));
    w.buf = out;
    w.cap = cap;
    rw_u64(&w, run_id);
    rw_u32(&w, report->state);
    rw_u32(&w, report->flags);
    rw_u32(&w, report->confirmed);
    rw_u32(&w, report->pending);
    rw_u32(&w, report->residual);
    rw_u32(&w, report->skipped);
    rw_u32(&w, report->refused);
    rw_u32(&w, report->blocked_instances);
    rw_u32(&w, report->alive_instances);
    rw_u32(&w, report->rebuilt_instances);
    rw_u32(&w, report->unverifiable_instances);
    rw_u32(&w, report->cache_checked);
    rw_u32(&w, report->cache_matched);
    rw_u32(&w, report->cache_missing);
    rw_u32(&w, report->cache_mismatched);
    rw_u32(&w, report->material_checked);
    rw_u32(&w, report->material_mismatched);
    rw_u32(&w, report->reconcile_findings);
    rw_u32(&w, report->reconcile_intent_without_commit);
    rw_u32(&w, report->reconcile_commit_without_result);
    rw_u32(&w, report->reconcile_ref_missing);
    rw_u32(&w, report->reconcile_digest_mismatch);
    rw_u32(&w, report->reconcile_open);
    rw_u32(&w, report->first_diff_kind);
    rw_u64(&w, report->first_diff_offset);
    rw_u32(&w, report->binding_auth_state);
    rw_u32(&w, report->binding_disposal_state);
    rw_u32(&w, report->binding_mode_state);
    rw_u32(&w, report->binding_type_state);
    rw_u32(&w, report->auth_explicit_default);
    rw_u32(&w, report->auth_user_plugin);
    rw_u32(&w, report->mode_grants_restored);
    rw_u32(&w, report->type_bindings_verified);
    rw_bytes(&w, report->structure_commit.hex,
             strlen(report->structure_commit.hex));
    rw_u32(&w, 0u);
    rw_u64(&w, report->snapshot_generation);
    rw_u64(&w, report->snapshot_hash);
    rw_u64(&w, report->ledger_writer_id);
    rw_u64(&w, report->ledger_sequence);
    rw_str(&w, report->next_responsible);
    rw_evidence(&w, report->evidence.kind, report->evidence.version,
                report->evidence.digest, report->evidence.data,
                (uint32_t)report->evidence.len);
    if (out_len != NULL) {
        *out_len = w.len;
    }
    if (w.overflow != 0 || out == NULL) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "report.encode");
    }
    return LV_OK;
}

uint64_t lvmps_recovery_report_digest(const lv_recovery_report *report)
{
    uint8_t buf[1024];
    size_t len = 0u;
    lv_diag diag;

    memset(&diag, 0, sizeof(diag));
    if (lvmps_recovery_report_encode(report, 0u, buf, sizeof(buf), &len,
                                     &diag) != LV_OK) {
        return 0u;
    }
    return lvmps_fnv1a64(buf, len);
}

/* ---------------------------------------------------- retirement record */

void lvmps_recovery_retirement_init(lvmps_recovery_retirement *rec,
                                    uint32_t kind)
{
    if (rec == NULL) {
        return;
    }
    memset(rec, 0, sizeof(*rec));
    rec->kind = kind;
    rec->generation = 1u;
}

static int retirement_valid(const lvmps_recovery_retirement *rec)
{
    if (rec == NULL || rec->reserved != 0u || rec->generation == 0u) {
        return 0;
    }
    if (rec->retired_by[0] == '\0') {
        return 0;
    }
    if (rec->anchor_commit[0] != '\0' &&
        !hex_lower_valid(rec->anchor_commit)) {
        return 0;
    }
    if (rec->kind == LVMPS_RECOVERY_RETIREMENT_KIND_TYPE) {
        return rec->type_id != 0u && rec->type_version != 0u &&
               rec->type_content_hash != 0u && rec->checker_id[0] == '\0' &&
               rec->checker_id_hash == 0u && rec->checker_version == 0u &&
               rec->checker_path_class == 0u &&
               rec->checker_content_hash == 0u;
    }
    if (rec->kind == LVMPS_RECOVERY_RETIREMENT_KIND_CHECKER) {
        uint64_t h;
        if (rec->checker_id[0] == '\0' || rec->checker_version == 0u ||
            rec->checker_content_hash == 0u || rec->type_id != 0u ||
            rec->type_version != 0u || rec->type_content_hash != 0u) {
            return 0;
        }
        if (rec->checker_path_class != (uint32_t)LV_CHECKER_FAST &&
            rec->checker_path_class != (uint32_t)LV_CHECKER_SLOW) {
            return 0;
        }
        h = lvmps_fnv1a64(rec->checker_id, strlen(rec->checker_id));
        return h == rec->checker_id_hash;
    }
    return 0;
}

lv_err lvmps_recovery_retirement_encode(const lvmps_recovery_retirement *rec,
                                        lv_bytes_out *out, lv_diag *diag)
{
    rec_writer w;
    uint8_t buf[LVMPS_RECOVERY_RETIREMENT_MAX_BYTES];
    uint64_t ph;
    uint64_t rh;
    size_t total;

    if (!retirement_valid(rec) || out == NULL) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "retirement.encode");
    }
    memset(&w, 0, sizeof(w));
    w.buf = buf + LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES;
    w.cap = sizeof(buf) - LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES;
    rw_u32(&w, rec->kind);
    rw_u32(&w, 0u);
    rw_u64(&w, rec->generation);
    rw_u64(&w, rec->type_id);
    rw_u64(&w, rec->type_version);
    rw_u64(&w, rec->type_content_hash);
    rw_u64(&w, rec->checker_id_hash);
    rw_u32(&w, rec->checker_version);
    rw_u32(&w, rec->checker_path_class);
    rw_u64(&w, rec->checker_content_hash);
    rw_str(&w, rec->checker_id);
    rw_u64(&w, rec->retired_at.ns);
    rw_u64(&w, rec->retired_at.boot_generation);
    rw_str(&w, rec->retired_by);
    rw_str(&w, rec->reason);
    rw_str(&w, rec->anchor_commit);
    rw_evidence(&w, rec->evidence.kind, rec->evidence.version,
                rec->evidence.digest, rec->evidence_buf, rec->evidence.len);
    if (w.overflow != 0) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "retirement.encode");
    }
    total = LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES + w.len;
    out->len = total;
    if (out->buf == NULL || out->cap < total) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "retirement.encode");
    }
    memset(buf, 0, LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES);
    memcpy(buf, LVMPS_RECOVERY_RETIREMENT_MAGIC,
           LVMPS_RECOVERY_RETIREMENT_MAGIC_LEN);
    put_u32(buf + 8, LVMPS_RECOVERY_RETIREMENT_FORMAT_V1);
    put_u32(buf + 12, rec->kind);
    put_u64(buf + 24, (uint64_t)w.len);
    ph = lvmps_fnv1a64(buf + LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES, w.len);
    put_u64(buf + 32, ph);
    memcpy(out->buf, buf, total);
    {
        uint64_t h = lvmps_fnv1a64(out->buf, 40u);
        size_t k;
        for (k = 0u; k < w.len; ++k) {
            h ^= (uint64_t)out->buf[LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES + k];
            h *= UINT64_C(1099511628211);
        }
        rh = h;
    }
    put_u64(out->buf + 40, rh);
    return LV_OK;
}

lv_err lvmps_recovery_retirement_decode(lv_bytes_in bytes,
                                        lvmps_recovery_retirement *out,
                                        lv_diag *diag)
{
    rec_reader r;
    uint64_t payload_len;
    uint64_t ph;
    uint64_t rh;
    uint32_t payload_kind;
    uint32_t hdr_reserved;
    uint32_t elen = 0u;

    if (bytes.ptr == NULL || out == NULL ||
        bytes.len < LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES ||
        bytes.len > LVMPS_RECOVERY_RETIREMENT_MAX_BYTES) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                   "retirement.decode");
    }
    memset(out, 0, sizeof(*out));
    if (memcmp(bytes.ptr, LVMPS_RECOVERY_RETIREMENT_MAGIC,
               LVMPS_RECOVERY_RETIREMENT_MAGIC_LEN) != 0 ||
        get_u32(bytes.ptr + 8) != LVMPS_RECOVERY_RETIREMENT_FORMAT_V1 ||
        get_u32(bytes.ptr + 16) != 0u || get_u32(bytes.ptr + 20) != 0u ||
        get_u64(bytes.ptr + 56) != 0u) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                   "retirement.decode");
    }
    payload_len = get_u64(bytes.ptr + 24);
    if (payload_len > LVMPS_RECOVERY_RETIREMENT_MAX_BYTES ||
        bytes.len != LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES + payload_len) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                   "retirement.decode");
    }
    ph = lvmps_fnv1a64(bytes.ptr + LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES,
                       (size_t)payload_len);
    if (ph != get_u64(bytes.ptr + 32)) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                   "retirement.decode");
    }
    {
        uint64_t h = lvmps_fnv1a64(bytes.ptr, 40u);
        size_t k;
        for (k = 0u; k < (size_t)payload_len; ++k) {
            h ^= (uint64_t)bytes.ptr[LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES + k];
            h *= UINT64_C(1099511628211);
        }
        rh = h;
    }
    if (rh != get_u64(bytes.ptr + 40)) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                   "retirement.decode");
    }
    memset(&r, 0, sizeof(r));
    r.buf = bytes.ptr + LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES;
    r.len = (size_t)payload_len;
    payload_kind = rr_u32(&r);
    hdr_reserved = rr_u32(&r);
    out->kind = payload_kind;
    out->reserved = hdr_reserved;
    out->generation = rr_u64(&r);
    out->type_id = rr_u64(&r);
    out->type_version = rr_u64(&r);
    out->type_content_hash = rr_u64(&r);
    out->checker_id_hash = rr_u64(&r);
    out->checker_version = rr_u32(&r);
    out->checker_path_class = rr_u32(&r);
    out->checker_content_hash = rr_u64(&r);
    (void)rr_str(&r, out->checker_id, sizeof(out->checker_id));
    out->retired_at.ns = rr_u64(&r);
    out->retired_at.boot_generation = rr_u64(&r);
    (void)rr_str(&r, out->retired_by, sizeof(out->retired_by));
    (void)rr_str(&r, out->reason, sizeof(out->reason));
    (void)rr_str(&r, out->anchor_commit, sizeof(out->anchor_commit));
    (void)rr_evidence(&r, &out->evidence.kind, &out->evidence.version,
                      &out->evidence.digest, out->evidence_buf,
                      sizeof(out->evidence_buf), &elen);
    out->evidence.len = (size_t)elen;
    if (r.bad != 0 || r.pos != r.len || payload_kind != get_u32(bytes.ptr + 12) ||
        hdr_reserved != 0u) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                   "retirement.decode");
    }
    if (out->evidence.len > 0u) {
        out->evidence.data = out->evidence_buf;
    } else {
        out->evidence.data = NULL;
        out->evidence.len = 0u;
    }
    if (!retirement_valid(out)) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                   "retirement.decode");
    }
    return LV_OK;
}

void lvmps_recovery_retirement_path(const lvmps_recovery_retirement *rec,
                                    char *name, size_t cap)
{
    if (name == NULL || cap == 0u) {
        return;
    }
    if (rec != NULL &&
        rec->kind == LVMPS_RECOVERY_RETIREMENT_KIND_CHECKER) {
        (void)snprintf(name, cap, "checker/%016llx/%08x",
                       (unsigned long long)rec->checker_id_hash,
                       rec->checker_version);
    } else if (rec != NULL) {
        (void)snprintf(name, cap, "type/%016llx/%016llx",
                       (unsigned long long)rec->type_id,
                       (unsigned long long)rec->type_version);
    } else {
        name[0] = '\0';
    }
}

lv_err lvmps_recovery_retirement_publish(const lv_store_ops *ops,
                                         lv_store *store,
                                         const lvmps_recovery_retirement *rec,
                                         lv_store_write_result *out,
                                         lv_diag *diag)
{
    uint8_t buf[LVMPS_RECOVERY_RETIREMENT_MAX_BYTES];
    lv_bytes_out enc;
    lv_store_object_spec spec;
    lv_store_write_result local;
    lv_err err;
    char name[128];

    if (ops == NULL || ops->publish_object == NULL || store == NULL ||
        rec == NULL) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "retirement.publish");
    }
    memset(&enc, 0, sizeof(enc));
    enc.buf = buf;
    enc.cap = sizeof(buf);
    err = lvmps_recovery_retirement_encode(rec, &enc, diag);
    if (err != LV_OK) {
        return err;
    }
    lvmps_recovery_retirement_path(rec, name, sizeof(name));
    if (name[0] == '\0') {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "retirement.publish");
    }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.area = (uint32_t)LV_STORE_AREA_STRUCTURE;
    spec.namespace = LVMPS_RECOVERY_RETIREMENT_PATH_NS;
    spec.name = name;
    spec.data.ptr = enc.buf;
    spec.data.len = enc.len;
    spec.required_durability = (uint32_t)LV_AT3_REPO_COMMIT;
    memset(&local, 0, sizeof(local));
    local.struct_size = (uint32_t)sizeof(local);
    err = ops->publish_object(store, &spec, &local, diag);
    if (out != NULL) {
        *out = local;
    }
    return err;
}

/* ------------------------------------------- M2 snapshot pair walker */

static int rl_skip_str_list(rec_reader *r)
{
    uint32_t n = rr_u32(r);
    uint32_t i;
    if (r->bad != 0 || n > 4096u) {
        r->bad = 1;
        return 0;
    }
    for (i = 0u; i < n; ++i) {
        if (!rr_skip_str(r)) {
            return 0;
        }
    }
    return 1;
}

static int rl_skip_budget(rec_reader *r)
{
    (void)rr_u64(r);
    (void)rr_u64(r);
    (void)rr_u32(r);
    (void)rr_u32(r);
    return r->bad == 0;
}

static int rl_skip_deps(rec_reader *r)
{
    uint32_t n = rr_u32(r);
    uint32_t i;
    if (r->bad != 0 || n > 4096u) {
        r->bad = 1;
        return 0;
    }
    for (i = 0u; i < n; ++i) {
        if (!rr_skip_str(r)) {
            return 0;
        }
        (void)rr_u64(r);
        (void)rr_u32(r);
        (void)rr_u32(r);
    }
    return r->bad == 0;
}

static int pair_push(lvmps_recovery_pair_list *list, uint32_t kind,
                     uint64_t type_id, uint64_t type_version,
                     uint64_t checker_id_hash, uint32_t checker_version,
                     uint32_t registered)
{
    if (list->count == list->cap) {
        uint32_t ncap = list->cap == 0u ? 32u : list->cap * 2u;
        lvmps_recovery_pair *np;
        if (ncap > 65536u) {
            return 0;
        }
        np = (lvmps_recovery_pair *)realloc(
            list->pairs, (size_t)ncap * sizeof(*np));
        if (np == NULL) {
            return 0;
        }
        list->pairs = np;
        list->cap = ncap;
    }
    list->pairs[list->count].kind = kind;
    list->pairs[list->count].type_id = type_id;
    list->pairs[list->count].type_version = type_version;
    list->pairs[list->count].checker_id_hash = checker_id_hash;
    list->pairs[list->count].checker_version = checker_version;
    list->pairs[list->count].registered = registered;
    list->count += 1u;
    return 1;
}

void lvmps_recovery_pairs_free(lvmps_recovery_pair_list *list)
{
    if (list == NULL) {
        return;
    }
    free(list->pairs);
    list->pairs = NULL;
    list->count = 0u;
    list->cap = 0u;
}

lv_err lvmps_recovery_snapshot_pairs(lv_bytes_in snapshot,
                                     lvmps_recovery_pair_list *out,
                                     lv_diag *diag)
{
    rec_reader r;
    uint64_t payload_len;
    uint64_t ph;
    uint64_t sh;
    uint32_t ck_count;
    uint32_t ty_count;
    uint32_t i;
    uint64_t want;
    lv_err err;

    if (out == NULL) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "snapshot.pairs");
    }
    memset(out, 0, sizeof(*out));
    if (snapshot.ptr == NULL || snapshot.len < 64u ||
        snapshot.len > LVMPS_TYPE_SNAPSHOT_MAX_BYTES) {
        err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                  "snapshot.pairs");
        goto fail;
    }
    if (memcmp(snapshot.ptr, LVMPS_TYPE_SNAPSHOT_MAGIC,
               LVMPS_TYPE_SNAPSHOT_MAGIC_LEN) != 0 ||
        get_u32(snapshot.ptr + 8) != LVMPS_TYPE_SNAPSHOT_FORMAT_V1 ||
        get_u32(snapshot.ptr + 12) != LVMPS_TYPE_SNAPSHOT_SCHEMA_V1 ||
        get_u32(snapshot.ptr + 16) != LVMPS_TYPE_CONTRACT_VERSION ||
        get_u32(snapshot.ptr + 20) != 0u) {
        err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                  "snapshot.pairs");
        goto fail;
    }
    payload_len = get_u64(snapshot.ptr + 40);
    if (payload_len > LVMPS_TYPE_SNAPSHOT_MAX_BYTES ||
        snapshot.len != 64u + payload_len) {
        err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                  "snapshot.pairs");
        goto fail;
    }
    ph = lvmps_fnv1a64(snapshot.ptr + 64, (size_t)payload_len);
    if (ph != get_u64(snapshot.ptr + 48)) {
        err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                  "snapshot.pairs");
        goto fail;
    }
    /* snapshot_hash = FNV-1a 64(header[0..55] || payload at offset 64); the
     * header bytes 56..63 (the hash itself) are not part of the input. */
    {
        uint64_t h = lvmps_fnv1a64(snapshot.ptr, 56u);
        size_t k;
        for (k = 0u; k < (size_t)payload_len; ++k) {
            h ^= (uint64_t)snapshot.ptr[64u + k];
            h *= UINT64_C(1099511628211);
        }
        want = h;
    }
    sh = get_u64(snapshot.ptr + 56);
    if (sh != want) {
        err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                  "snapshot.pairs");
        goto fail;
    }
    memset(&r, 0, sizeof(r));
    r.buf = snapshot.ptr + 64;
    r.len = (size_t)payload_len;

    /* checker section */
    ck_count = rr_u32(&r);
    if (r.bad != 0 || ck_count > 4096u) {
        err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                  "snapshot.pairs");
        goto fail;
    }
    for (i = 0u; i < ck_count; ++i) {
        uint64_t id_hash;
        uint32_t version;
        uint32_t origin;
        uint32_t flags;
        uint32_t path_class;
        uint64_t content_hash;
        uint64_t bound_type_id;
        uint64_t bound_type_version;
        if (!rr_skip_str(&r)) {
            break;
        }
        id_hash = rr_u64(&r);
        version = rr_u32(&r);
        origin = rr_u32(&r);
        flags = rr_u32(&r);
        path_class = rr_u32(&r);
        content_hash = rr_u64(&r);
        bound_type_id = rr_u64(&r);
        bound_type_version = rr_u64(&r);
        (void)bound_type_id;
        (void)bound_type_version;
        (void)origin;
        (void)flags;
        (void)path_class;
        (void)content_hash;
        if (!rl_skip_budget(&r) || !rl_skip_deps(&r)) {
            break;
        }
        if (!pair_push(out, LVMPS_RECOVERY_RETIREMENT_KIND_CHECKER, 0u, 0u,
                       id_hash, version, 1u)) {
            err = lvmps_recovery_fail(diag, LV_E_ARENA_FULL,
                                      LV_REASON_CAPACITY,
                                      LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                      "snapshot.pairs");
            goto fail;
        }
    }
    if (r.bad != 0) {
        err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                  "snapshot.pairs");
        goto fail;
    }

    /* type section */
    ty_count = rr_u32(&r);
    if (r.bad != 0 || ty_count > 4096u) {
        err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                  "snapshot.pairs");
        goto fail;
    }
    for (i = 0u; i < ty_count; ++i) {
        uint32_t origin;
        uint32_t flags;
        uint32_t status;
        uint32_t handle_tag;
        uint64_t type_id;
        uint64_t type_version;
        uint64_t content_hash;
        uint32_t model_len;
        uint32_t n;
        uint32_t j;
        origin = rr_u32(&r);
        flags = rr_u32(&r);
        status = rr_u32(&r);
        handle_tag = rr_u32(&r);
        type_id = rr_u64(&r);
        type_version = rr_u64(&r);
        content_hash = rr_u64(&r);
        (void)origin;
        (void)flags;
        (void)handle_tag;
        (void)content_hash;
        if (!rr_skip_str(&r)) { /* type_id_name */
            break;
        }
        /* model */
        (void)rr_u32(&r);
        (void)rr_u32(&r);
        model_len = rr_u32(&r);
        if (r.bad != 0 || model_len > r.len - r.pos) {
            r.bad = 1;
            break;
        }
        r.pos += model_len;
        (void)rr_u64(&r);
        /* scope: 3 str lists + 2 strings */
        if (!rl_skip_str_list(&r) || !rl_skip_str_list(&r) ||
            !rl_skip_str_list(&r) || !rr_skip_str(&r) || !rr_skip_str(&r)) {
            break;
        }
        /* checker binding */
        if (!rr_skip_str(&r)) {
            break;
        }
        (void)rr_u64(&r);
        (void)rr_u32(&r);
        (void)rr_u32(&r);
        (void)rr_u64(&r);
        if (!rl_skip_budget(&r) || !rl_skip_deps(&r)) {
            break;
        }
        (void)rr_u32(&r); /* flags */
        /* composition: 4 str lists + members */
        if (!rl_skip_str_list(&r) || !rl_skip_str_list(&r) ||
            !rl_skip_str_list(&r) || !rl_skip_str_list(&r)) {
            break;
        }
        n = rr_u32(&r);
        if (r.bad != 0 || n > 4096u) {
            r.bad = 1;
            break;
        }
        for (j = 0u; j < n; ++j) {
            (void)rr_u64(&r);
            (void)rr_u64(&r);
            (void)rr_u32(&r);
            (void)rr_u32(&r);
        }
        /* ownership M1: 2 u32 + str + 4 str lists */
        (void)rr_u32(&r);
        (void)rr_u32(&r);
        if (!rr_skip_str(&r) || !rl_skip_str_list(&r) ||
            !rl_skip_str_list(&r) || !rl_skip_str_list(&r) ||
            !rl_skip_str_list(&r)) {
            break;
        }
        /* ownership M2 extension */
        n = rr_u32(&r);
        if (r.bad != 0 || n > 4096u) {
            r.bad = 1;
            break;
        }
        for (j = 0u; j < n; ++j) {
            (void)rr_u32(&r);
            (void)rr_u32(&r);
            if (!rr_skip_str(&r) || !rr_skip_str(&r)) {
                r.bad = 1;
                break;
            }
        }
        if (r.bad != 0) {
            break;
        }
        n = rr_u32(&r);
        if (r.bad != 0 || n > 4096u) {
            r.bad = 1;
            break;
        }
        for (j = 0u; j < n; ++j) {
            if (!rr_skip_str(&r)) {
                break;
            }
            (void)rr_u32(&r);
            (void)rr_u32(&r);
        }
        if (r.bad != 0 || !rr_skip_str(&r)) {
            break;
        }
        if (status != (uint32_t)LV_TYPE_STATUS_REGISTERED &&
            status != (uint32_t)LV_TYPE_STATUS_SUPERSEDED) {
            r.bad = 1;
            break;
        }
        if (!pair_push(out, LVMPS_RECOVERY_RETIREMENT_KIND_TYPE, type_id,
                       type_version, 0u, 0u,
                       status == (uint32_t)LV_TYPE_STATUS_REGISTERED ? 1u
                                                                     : 0u)) {
            err = lvmps_recovery_fail(diag, LV_E_ARENA_FULL,
                                      LV_REASON_CAPACITY,
                                      LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                      "snapshot.pairs");
            goto fail;
        }
    }
    if (r.bad != 0 || r.pos != r.len) {
        err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH,
                                  LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                  "snapshot.pairs");
        goto fail;
    }
    return LV_OK;
fail:
    lvmps_recovery_pairs_free(out);
    return err;
}
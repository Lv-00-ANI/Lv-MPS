/* lv-MPS v1.11 revocation state export/resume codec (LVMPS-RV format v1).
 *
 * Canonical little-endian byte layout, no pointers, no padding. The content
 * hash is FNV-1a 64 over the payload bytes following the 48-byte header.
 *
 * Header (48 bytes):
 *   [0..7]   magic "LVMPS-RV" (LVMPS_REVOCATION_STATE_MAGIC, 8 bytes)
 *   [8..11]  u32 format = LVMPS_REVOCATION_STATE_FORMAT_V1 (1)
 *   [12..15] u32 codec  = LVMPS_REVOCATION_STATE_CODEC_V1 (1)
 *   [16..19] u32 header_size = 48
 *   [20..23] u32 reserved = 0
 *   [24..31] u64 total_len = 48 + payload_len
 *   [32..39] u64 payload_len
 *   [40..47] u64 content_hash = FNV-1a64(payload bytes, payload_len)
 *
 * Payload (all integers little-endian):
 *   u64 revocation_id; u32 scope; u32 request_flags;
 *   3 cells (subject, actor, parent) as 3*u64 each;
 *   u64 execution_generation; op (3*u64); u64 auth_version;
 *   string requester (u32 len + bytes); u64 requester_id_hash;
 *   mono deadline, mono started_at (u64 ns + u64 boot_generation each);
 *   u32 independence_mode, u32 shared_write_mode, u32 retry_limit;
 *   evidence authority, evidence request;
 *   u32 phase, verdict, complete, scope_complete, scope_incomplete,
 *       independence_status, isolation_mode, frozen, gates_done,
 *       retry_attempts, ever_executed, cycle_len;
 *   u64 cycle_ids[16]; u64 frozen_digest;
 *   u64 drain_in_flight, drain_delayed, drain_background; evidence drain;
 *   evidence freeze_ev, collect_ev, report_evidence;
 *   mono frozen_at, finished_at, updated_at;
 *   u32 item_count; item_count items, each:
 *     u64 contribution_id, effect_domain_id, execution_generation; op (3*u64);
 *     4 cells (domain, task, instance, resource_owner);
 *     u64 handover_ref, record_generation, observed_version,
 *         disposal_record_id, target_generation, expected_version;
 *     u32 flags, state, category, basis_id, status, reason;
 *     evidence evidence, record_evidence; u32 attempts, boundary, effect_kind,
 *     disposal_kind, shared_write, exclusive_recovery, aliased, transferred,
 *     foreign, unpublished, comp_flag, comp_attempted, comp_state,
 *     comp_outcome; u64 comp_observed_version; evidence comp_evidence;
 *     u32 route, dep_count; deps[dep_count] = {u64 id, u32 kind, u32 flags};
 *     string target_ref; string dedup_key; u64 created_seq;
 *   u32 sel_count; u64 sel_ids[sel_count].
 * Evidence = u32 kind, u32 version, u32 flags, u32 len, bytes.
 * String   = u32 len, bytes (no NUL).
 *
 * The frozen set is stored sorted ascending by contribution_id; the frozen
 * digest is recomputed and compared on resume (u64 count followed by, per
 * item, contribution_id, effect_domain_id, execution_generation and the three
 * op fields, all LE u64).
 *
 * ASCII-only by contract.
 */
#include <lvmps/kernel/revocation.h>

#include "internal/revocation/revocation_internal.h"

#include <stdlib.h>
#include <string.h>

#define RV_STATE_HEADER_SIZE 48u
#define RV_STATE_MAGIC_LEN 8u

static void rv_put_u32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void rv_put_u64le(uint8_t *p, uint64_t v)
{
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static uint32_t rv_get_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rv_get_u64le(const uint8_t *p)
{
    uint64_t v = 0u;
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

typedef struct rv_buf {
    uint8_t *p;
    size_t len;
    size_t cap;
    int oom;
} rv_buf;

static void rv_buf_reserve(rv_buf *b, size_t extra)
{
    size_t need;
    size_t nc;
    uint8_t *np;
    if (b->oom != 0) {
        return;
    }
    need = b->len + extra;
    if (need <= b->cap) {
        return;
    }
    nc = b->cap != 0u ? b->cap : 256u;
    while (nc < need) {
        nc *= 2u;
    }
    np = (uint8_t *)realloc(b->p, nc);
    if (np == NULL) {
        b->oom = 1;
        return;
    }
    b->p = np;
    b->cap = nc;
}

static void rv_buf_u32(rv_buf *b, uint32_t v)
{
    rv_buf_reserve(b, 4u);
    if (b->oom != 0) {
        return;
    }
    rv_put_u32le(b->p + b->len, v);
    b->len += 4u;
}

static void rv_buf_u64(rv_buf *b, uint64_t v)
{
    rv_buf_reserve(b, 8u);
    if (b->oom != 0) {
        return;
    }
    rv_put_u64le(b->p + b->len, v);
    b->len += 8u;
}

static void rv_buf_bytes(rv_buf *b, const uint8_t *p, size_t n)
{
    if (n == 0u) {
        return;
    }
    rv_buf_reserve(b, n);
    if (b->oom != 0) {
        return;
    }
    memcpy(b->p + b->len, p, n);
    b->len += n;
}

static void rv_buf_cell(rv_buf *b, lv_cell_id c)
{
    rv_buf_u64(b, c.realm);
    rv_buf_u64(b, c.instance);
    rv_buf_u64(b, c.generation);
}

static void rv_buf_op(rv_buf *b, lv_op_id o)
{
    rv_buf_u64(b, o.issuance_domain);
    rv_buf_u64(b, o.boot_generation);
    rv_buf_u64(b, o.sequence);
}

static void rv_buf_mono(rv_buf *b, lv_mono_time t)
{
    rv_buf_u64(b, t.ns);
    rv_buf_u64(b, t.boot_generation);
}

static void rv_buf_str(rv_buf *b, const char *s)
{
    uint32_t n = s != NULL ? (uint32_t)strlen(s) : 0u;
    rv_buf_u32(b, n);
    if (n > 0u) {
        rv_buf_bytes(b, (const uint8_t *)s, n);
    }
}

static void rv_buf_ev(rv_buf *b, const rv_ev *e)
{
    rv_buf_u32(b, e->kind);
    rv_buf_u32(b, e->version);
    rv_buf_u32(b, e->flags);
    rv_buf_u32(b, (uint32_t)e->len);
    if (e->len > 0u && e->buf != NULL) {
        rv_buf_bytes(b, e->buf, e->len);
    }
}

static void rv_encode_item(rv_buf *b, const rv_item *it)
{
    uint32_t i;
    rv_buf_u64(b, it->contribution_id);
    rv_buf_u64(b, it->effect_domain_id);
    rv_buf_u64(b, it->execution_generation);
    rv_buf_op(b, it->op);
    rv_buf_cell(b, it->domain);
    rv_buf_cell(b, it->task);
    rv_buf_cell(b, it->instance);
    rv_buf_cell(b, it->resource_owner);
    rv_buf_u64(b, it->handover_ref);
    rv_buf_u64(b, it->record_generation);
    rv_buf_u64(b, it->observed_version);
    rv_buf_u64(b, it->disposal_record_id);
    rv_buf_u64(b, it->target_generation);
    rv_buf_u64(b, it->expected_version);
    rv_buf_u32(b, it->flags);
    rv_buf_u32(b, it->state);
    rv_buf_u32(b, it->category);
    rv_buf_u32(b, it->basis_id);
    rv_buf_u32(b, (uint32_t)it->status);
    rv_buf_u32(b, (uint32_t)it->reason);
    rv_buf_ev(b, &it->evidence);
    rv_buf_ev(b, &it->record_evidence);
    rv_buf_u32(b, it->attempts);
    rv_buf_u32(b, it->boundary);
    rv_buf_u32(b, it->effect_kind);
    rv_buf_u32(b, it->disposal_kind);
    rv_buf_u32(b, it->shared_write);
    rv_buf_u32(b, it->exclusive_recovery);
    rv_buf_u32(b, it->aliased);
    rv_buf_u32(b, it->transferred);
    rv_buf_u32(b, it->foreign);
    rv_buf_u32(b, it->unpublished);
    rv_buf_u32(b, it->comp_flag);
    rv_buf_u32(b, it->comp_attempted);
    rv_buf_u32(b, it->comp_state);
    rv_buf_u32(b, it->comp_outcome);
    rv_buf_u64(b, it->comp_observed_version);
    rv_buf_ev(b, &it->comp_evidence);
    rv_buf_u32(b, it->route);
    rv_buf_u32(b, it->dep_count);
    for (i = 0u; i < it->dep_count; ++i) {
        rv_buf_u64(b, it->deps[i].contribution_id);
        rv_buf_u32(b, it->deps[i].kind);
        rv_buf_u32(b, it->deps[i].flags);
    }
    rv_buf_str(b, it->target_ref);
    rv_buf_str(b, it->dedup_key);
    rv_buf_u64(b, it->created_seq);
}

static void rv_encode_payload(rv_buf *b, const rv_record *r)
{
    uint32_t i;
    rv_buf_u64(b, r->revocation_id);
    rv_buf_u32(b, r->pub.scope);
    rv_buf_u32(b, r->pub.flags);
    rv_buf_cell(b, r->pub.subject);
    rv_buf_cell(b, r->pub.actor);
    rv_buf_cell(b, r->pub.parent);
    rv_buf_u64(b, r->pub.execution_generation);
    rv_buf_op(b, r->pub.op);
    rv_buf_u64(b, r->pub.auth_version);
    rv_buf_str(b, r->requester);
    rv_buf_u64(b, r->pub.requester_id_hash);
    rv_buf_mono(b, r->pub.deadline);
    rv_buf_mono(b, r->started_at);
    rv_buf_u32(b, r->inde_mode);
    rv_buf_u32(b, r->shared_mode);
    rv_buf_u32(b, r->retry_limit);
    rv_buf_ev(b, &r->authority_ev);
    rv_buf_ev(b, &r->request_ev);
    rv_buf_u32(b, r->phase);
    rv_buf_u32(b, r->verdict);
    rv_buf_u32(b, r->complete);
    rv_buf_u32(b, r->scope_complete);
    rv_buf_u32(b, r->scope_incomplete);
    rv_buf_u32(b, r->independence_status);
    rv_buf_u32(b, r->isolation_mode);
    rv_buf_u32(b, r->frozen);
    rv_buf_u32(b, r->gates_done);
    rv_buf_u32(b, r->retry_attempts);
    rv_buf_u32(b, r->ever_executed);
    rv_buf_u32(b, r->cycle_len);
    for (i = 0u; i < LVMPS_REVOCATION_MAX_CYCLE; ++i) {
        rv_buf_u64(b, r->cycle_ids[i]);
    }
    rv_buf_u64(b, r->frozen_digest);
    rv_buf_u64(b, r->drain_in_flight);
    rv_buf_u64(b, r->drain_delayed);
    rv_buf_u64(b, r->drain_background);
    rv_buf_ev(b, &r->drain_ev);
    rv_buf_ev(b, &r->freeze_ev);
    rv_buf_ev(b, &r->collect_ev);
    rv_buf_ev(b, &r->report_evidence);
    rv_buf_mono(b, r->frozen_at);
    rv_buf_mono(b, r->finished_at);
    rv_buf_mono(b, r->updated_at);
    rv_buf_u32(b, r->item_count);
    for (i = 0u; i < r->item_count; ++i) {
        rv_encode_item(b, &r->items[i]);
    }
    rv_buf_u32(b, r->sel_count);
    for (i = 0u; i < r->sel_count; ++i) {
        rv_buf_u64(b, r->sel_ids[i]);
    }
}

/* Encode the canonical frame into a malloc'd buffer. */
static lv_err rv_encode_frame(const rv_record *r, uint8_t **out_buf,
                              size_t *out_len)
{
    rv_buf payload;
    rv_buf frame;
    uint64_t total;
    uint64_t hash;
    memset(&payload, 0, sizeof(payload));
    memset(&frame, 0, sizeof(frame));
    rv_encode_payload(&payload, r);
    if (payload.oom != 0) {
        free(payload.p);
        return LV_E_ARENA_FULL;
    }
    total = (uint64_t)RV_STATE_HEADER_SIZE + (uint64_t)payload.len;
    hash = lvmps_fnv1a64(payload.p, payload.len);
    rv_buf_reserve(&frame, (size_t)total);
    if (frame.oom != 0) {
        free(payload.p);
        free(frame.p);
        return LV_E_ARENA_FULL;
    }
    memcpy(frame.p, LVMPS_REVOCATION_STATE_MAGIC, RV_STATE_MAGIC_LEN);
    rv_put_u32le(frame.p + 8, LVMPS_REVOCATION_STATE_FORMAT_V1);
    rv_put_u32le(frame.p + 12, LVMPS_REVOCATION_STATE_CODEC_V1);
    rv_put_u32le(frame.p + 16, RV_STATE_HEADER_SIZE);
    rv_put_u32le(frame.p + 20, 0u);
    rv_put_u64le(frame.p + 24, total);
    rv_put_u64le(frame.p + 32, (uint64_t)payload.len);
    rv_put_u64le(frame.p + 40, hash);
    if (payload.len > 0u) {
        memcpy(frame.p + RV_STATE_HEADER_SIZE, payload.p, payload.len);
    }
    free(payload.p);
    *out_buf = frame.p;
    *out_len = (size_t)total;
    return LV_OK;
}

/* --------------------------------------------------------- decode helpers */

typedef struct rv_cur {
    const uint8_t *p;
    size_t len;
    size_t off;
    int bad;
} rv_cur;

static uint32_t rv_cur_u32(rv_cur *c)
{
    uint32_t v;
    if (c->bad != 0 || c->off + 4u > c->len) {
        c->bad = 1;
        return 0u;
    }
    v = rv_get_u32le(c->p + c->off);
    c->off += 4u;
    return v;
}

static uint64_t rv_cur_u64(rv_cur *c)
{
    uint64_t v;
    if (c->bad != 0 || c->off + 8u > c->len) {
        c->bad = 1;
        return 0u;
    }
    v = rv_get_u64le(c->p + c->off);
    c->off += 8u;
    return v;
}

static lv_cell_id rv_cur_cell(rv_cur *c)
{
    lv_cell_id id;
    id.realm = rv_cur_u64(c);
    id.instance = rv_cur_u64(c);
    id.generation = rv_cur_u64(c);
    return id;
}

static lv_op_id rv_cur_op(rv_cur *c)
{
    lv_op_id o;
    o.issuance_domain = rv_cur_u64(c);
    o.boot_generation = rv_cur_u64(c);
    o.sequence = rv_cur_u64(c);
    return o;
}

static lv_mono_time rv_cur_mono(rv_cur *c)
{
    lv_mono_time t;
    t.ns = rv_cur_u64(c);
    t.boot_generation = rv_cur_u64(c);
    return t;
}

static char *rv_cur_str(rv_cur *c, size_t max_len)
{
    uint32_t n;
    char *s;
    if (c->bad != 0) {
        return NULL;
    }
    n = rv_cur_u32(c);
    if (c->bad != 0 || (size_t)n > max_len || c->off + (size_t)n > c->len) {
        c->bad = 1;
        return NULL;
    }
    s = (char *)malloc((size_t)n + 1u);
    if (s == NULL) {
        c->bad = 1;
        return NULL;
    }
    if (n > 0u) {
        memcpy(s, c->p + c->off, n);
        c->off += n;
    }
    s[n] = '\0';
    return s;
}

static void rv_cur_ev(rv_cur *c, rv_ev *e)
{
    uint32_t kind;
    uint32_t version;
    uint32_t flags;
    uint32_t len;
    uint8_t *buf = NULL;
    memset(e, 0, sizeof(*e));
    if (c->bad != 0) {
        return;
    }
    kind = rv_cur_u32(c);
    version = rv_cur_u32(c);
    flags = rv_cur_u32(c);
    len = rv_cur_u32(c);
    if (c->bad != 0 || kind > (uint32_t)LV_EVIDENCE_DISPOSAL ||
        len > RV_EVIDENCE_MAX || c->off + (size_t)len > c->len) {
        c->bad = 1;
        return;
    }
    if (len > 0u) {
        buf = (uint8_t *)malloc(len);
        if (buf == NULL) {
            c->bad = 1;
            return;
        }
        memcpy(buf, c->p + c->off, len);
        c->off += len;
        e->digest = lvmps_fnv1a64(buf, len);
    }
    e->kind = kind;
    e->version = version;
    e->flags = flags;
    e->len = len;
    e->buf = buf;
}

static void rv_decode_item(rv_cur *c, rv_item *it)
{
    uint32_t i;
    memset(it, 0, sizeof(*it));
    it->contribution_id = rv_cur_u64(c);
    it->effect_domain_id = rv_cur_u64(c);
    it->execution_generation = rv_cur_u64(c);
    it->op = rv_cur_op(c);
    it->domain = rv_cur_cell(c);
    it->task = rv_cur_cell(c);
    it->instance = rv_cur_cell(c);
    it->resource_owner = rv_cur_cell(c);
    it->handover_ref = rv_cur_u64(c);
    it->record_generation = rv_cur_u64(c);
    it->observed_version = rv_cur_u64(c);
    it->disposal_record_id = rv_cur_u64(c);
    it->target_generation = rv_cur_u64(c);
    it->expected_version = rv_cur_u64(c);
    it->flags = rv_cur_u32(c);
    it->state = rv_cur_u32(c);
    it->category = rv_cur_u32(c);
    it->basis_id = rv_cur_u32(c);
    it->status = (lv_err)rv_cur_u32(c);
    it->reason = (lv_reason)rv_cur_u32(c);
    rv_cur_ev(c, &it->evidence);
    rv_cur_ev(c, &it->record_evidence);
    it->attempts = rv_cur_u32(c);
    it->boundary = rv_cur_u32(c);
    it->effect_kind = rv_cur_u32(c);
    it->disposal_kind = rv_cur_u32(c);
    it->shared_write = rv_cur_u32(c);
    it->exclusive_recovery = rv_cur_u32(c);
    it->aliased = rv_cur_u32(c);
    it->transferred = rv_cur_u32(c);
    it->foreign = rv_cur_u32(c);
    it->unpublished = rv_cur_u32(c);
    it->comp_flag = rv_cur_u32(c);
    it->comp_attempted = rv_cur_u32(c);
    it->comp_state = rv_cur_u32(c);
    it->comp_outcome = rv_cur_u32(c);
    it->comp_observed_version = rv_cur_u64(c);
    rv_cur_ev(c, &it->comp_evidence);
    it->route = rv_cur_u32(c);
    it->dep_count = rv_cur_u32(c);
    if (c->bad != 0 || it->dep_count > LVMPS_EFFECT_MAX_DEPS) {
        c->bad = 1;
        return;
    }
    if (it->dep_count > 0u) {
        it->deps = (lv_contribution_dep *)calloc(it->dep_count, sizeof(*it->deps));
        if (it->deps == NULL) {
            c->bad = 1;
            return;
        }
        for (i = 0u; i < it->dep_count; ++i) {
            it->deps[i].contribution_id = rv_cur_u64(c);
            it->deps[i].kind = rv_cur_u32(c);
            it->deps[i].flags = rv_cur_u32(c);
        }
    }
    it->target_ref = rv_cur_str(c, LVMPS_EFFECT_TARGET_REF_MAX);
    it->dedup_key = rv_cur_str(c, LVMPS_EFFECT_DEDUP_KEY_MAX);
    it->created_seq = rv_cur_u64(c);
}

static int rv_item_fields_valid(const rv_item *it)
{
    if (it->contribution_id == 0u || it->category > (uint32_t)LV_REVOCATION_CAT_PENDING ||
        it->basis_id > (uint32_t)RV_BASIS_MAX ||
        it->flags > (uint32_t)LV_REVOCATION_ITEM_FLAG_RESERVED_MASK ||
        it->state > (uint32_t)LV_CONTRIBUTION_ISOLATED ||
        it->route > (uint32_t)RV_ROUTE_ADAPTER ||
        it->comp_state > (uint32_t)LV_COMPENSATION_STATE_PENDING ||
        it->comp_outcome > (uint32_t)LV_COMPENSATION_OUTCOME_FAILED) {
        return 0;
    }
    return 1;
}

/* Parse a frame into a fresh rv_record (allocated fields owned by tmp). */
static lv_err rv_decode_record(rv_service *st, const lv_bytes_in *state,
                               rv_record *tmp)
{
    const uint8_t *p;
    uint32_t format;
    uint32_t codec;
    uint32_t hsize;
    uint32_t reserved;
    uint64_t total;
    uint64_t plen;
    uint64_t hash;
    rv_cur c;
    uint32_t i;
    uint32_t j;
    uint32_t expect_verdict;

    memset(tmp, 0, sizeof(*tmp));
    p = state->ptr;
    if (state->len < (size_t)RV_STATE_HEADER_SIZE) {
        return LV_E_NOT_READY;
    }
    if (memcmp(p, LVMPS_REVOCATION_STATE_MAGIC, RV_STATE_MAGIC_LEN) != 0) {
        return LV_E_NOT_READY;
    }
    format = rv_get_u32le(p + 8);
    codec = rv_get_u32le(p + 12);
    hsize = rv_get_u32le(p + 16);
    reserved = rv_get_u32le(p + 20);
    total = rv_get_u64le(p + 24);
    plen = rv_get_u64le(p + 32);
    hash = rv_get_u64le(p + 40);
    if (format != LVMPS_REVOCATION_STATE_FORMAT_V1 ||
        codec != LVMPS_REVOCATION_STATE_CODEC_V1 ||
        hsize != RV_STATE_HEADER_SIZE || reserved != 0u ||
        total != (uint64_t)state->len ||
        plen != (uint64_t)state->len - (uint64_t)RV_STATE_HEADER_SIZE ||
        hash != lvmps_fnv1a64(p + RV_STATE_HEADER_SIZE, (size_t)plen)) {
        return LV_E_NOT_READY;
    }
    c.p = p + RV_STATE_HEADER_SIZE;
    c.len = (size_t)plen;
    c.off = 0u;
    c.bad = 0;

    tmp->used = 1u;
    tmp->revocation_id = rv_cur_u64(&c);
    tmp->pub.scope = rv_cur_u32(&c);
    tmp->pub.flags = rv_cur_u32(&c);
    tmp->pub.subject = rv_cur_cell(&c);
    tmp->pub.actor = rv_cur_cell(&c);
    tmp->pub.parent = rv_cur_cell(&c);
    tmp->pub.execution_generation = rv_cur_u64(&c);
    tmp->pub.op = rv_cur_op(&c);
    tmp->pub.auth_version = rv_cur_u64(&c);
    tmp->requester = rv_cur_str(&c, RV_TEXT_MAX);
    tmp->pub.requester_id_hash = rv_cur_u64(&c);
    tmp->pub.deadline = rv_cur_mono(&c);
    tmp->started_at = rv_cur_mono(&c);
    tmp->inde_mode = rv_cur_u32(&c);
    tmp->shared_mode = rv_cur_u32(&c);
    tmp->retry_limit = rv_cur_u32(&c);
    rv_cur_ev(&c, &tmp->authority_ev);
    rv_cur_ev(&c, &tmp->request_ev);
    tmp->phase = rv_cur_u32(&c);
    tmp->verdict = rv_cur_u32(&c);
    tmp->complete = rv_cur_u32(&c);
    tmp->scope_complete = rv_cur_u32(&c);
    tmp->scope_incomplete = rv_cur_u32(&c);
    tmp->independence_status = rv_cur_u32(&c);
    tmp->isolation_mode = rv_cur_u32(&c);
    tmp->frozen = rv_cur_u32(&c);
    tmp->gates_done = rv_cur_u32(&c);
    tmp->retry_attempts = rv_cur_u32(&c);
    tmp->ever_executed = rv_cur_u32(&c);
    tmp->cycle_len = rv_cur_u32(&c);
    for (i = 0u; i < LVMPS_REVOCATION_MAX_CYCLE; ++i) {
        tmp->cycle_ids[i] = rv_cur_u64(&c);
    }
    tmp->frozen_digest = rv_cur_u64(&c);
    tmp->drain_in_flight = rv_cur_u64(&c);
    tmp->drain_delayed = rv_cur_u64(&c);
    tmp->drain_background = rv_cur_u64(&c);
    rv_cur_ev(&c, &tmp->drain_ev);
    rv_cur_ev(&c, &tmp->freeze_ev);
    rv_cur_ev(&c, &tmp->collect_ev);
    rv_cur_ev(&c, &tmp->report_evidence);
    tmp->frozen_at = rv_cur_mono(&c);
    tmp->finished_at = rv_cur_mono(&c);
    tmp->updated_at = rv_cur_mono(&c);
    tmp->item_count = rv_cur_u32(&c);
    if (c.bad != 0 || tmp->item_count > st->max_items ||
        tmp->item_count > LVMPS_REVOCATION_MAX_ITEMS) {
        return LV_E_NOT_READY;
    }
    if (tmp->item_count > 0u) {
        tmp->items = (rv_item *)calloc(tmp->item_count, sizeof(rv_item));
        if (tmp->items == NULL) {
            return LV_E_ARENA_FULL;
        }
        for (i = 0u; i < tmp->item_count; ++i) {
            rv_decode_item(&c, &tmp->items[i]);
            if (c.bad != 0) {
                return LV_E_NOT_READY;
            }
        }
    }
    tmp->sel_count = rv_cur_u32(&c);
    if (c.bad != 0 || tmp->sel_count > st->max_items ||
        tmp->sel_count > LVMPS_REVOCATION_MAX_ITEMS) {
        return LV_E_NOT_READY;
    }
    if (tmp->sel_count > 0u) {
        tmp->sel_ids = (uint64_t *)malloc((size_t)tmp->sel_count * sizeof(uint64_t));
        if (tmp->sel_ids == NULL) {
            return LV_E_ARENA_FULL;
        }
        for (i = 0u; i < tmp->sel_count; ++i) {
            tmp->sel_ids[i] = rv_cur_u64(&c);
        }
    }
    if (c.bad != 0 || c.off != c.len) {
        return LV_E_NOT_READY;
    }

    /* Semantic validation. */
    if (tmp->revocation_id == 0u || !lvmps_op_id_valid(tmp->pub.op) ||
        tmp->pub.auth_version == 0u || tmp->requester == NULL ||
        tmp->requester[0] == '\0' || tmp->pub.requester_id_hash == 0u ||
        tmp->pub.scope < (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS ||
        tmp->pub.scope > (uint32_t)LV_REVOCATION_SCOPE_INIT_CANCEL ||
        (tmp->pub.flags & (uint32_t)LV_REVOCATION_FLAG_RESERVED_MASK) != 0u ||
        !rv_cell_valid_or_zero(tmp->pub.actor) ||
        !rv_cell_valid_or_zero(tmp->pub.parent) ||
        tmp->inde_mode < (uint32_t)LV_REVOCATION_INDEPENDENCE_DENY ||
        tmp->inde_mode > (uint32_t)LV_REVOCATION_INDEPENDENCE_ISOLATE ||
        tmp->shared_mode < (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE ||
        tmp->shared_mode > (uint32_t)LV_REVOCATION_SHARED_WRITE_SEQUENTIAL_REBUILD ||
        tmp->retry_limit > st->max_retries ||
        tmp->independence_status > (uint32_t)LV_INDEPENDENCE_CONFLICT ||
        tmp->isolation_mode > (uint32_t)LV_REVOCATION_SHARED_WRITE_SEQUENTIAL_REBUILD ||
        tmp->phase < (uint32_t)LV_REVOCATION_PHASE_REQUESTED ||
        tmp->phase > (uint32_t)LV_REVOCATION_PHASE_ISOLATED ||
        tmp->verdict > (uint32_t)LV_REVOCATION_VERDICT_ISOLATED ||
        tmp->complete > 1u || tmp->scope_complete > 1u ||
        tmp->scope_incomplete > 1u || tmp->frozen > 1u ||
        tmp->gates_done > 1u || tmp->cycle_len > LVMPS_REVOCATION_MAX_CYCLE) {
        return LV_E_NOT_READY;
    }
    if (tmp->pub.scope == (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS) {
        if (tmp->sel_count == 0u) {
            return LV_E_NOT_READY;
        }
    } else {
        if (tmp->sel_count != 0u || !rv_cell_valid(tmp->pub.subject)) {
            return LV_E_NOT_READY;
        }
        if (tmp->pub.scope == (uint32_t)LV_REVOCATION_SCOPE_INIT_CANCEL &&
            tmp->pub.execution_generation == 0u) {
            return LV_E_NOT_READY;
        }
    }
    for (i = 0u; i < tmp->sel_count; ++i) {
        if (tmp->sel_ids[i] == 0u ||
            (i > 0u && tmp->sel_ids[i] <= tmp->sel_ids[i - 1u])) {
            return LV_E_NOT_READY;
        }
    }
    for (i = 0u; i < tmp->item_count; ++i) {
        if (rv_item_fields_valid(&tmp->items[i]) == 0) {
            return LV_E_NOT_READY;
        }
        if (i > 0u &&
            tmp->items[i].contribution_id <= tmp->items[i - 1u].contribution_id) {
            return LV_E_NOT_READY;
        }
        for (j = 0u; j < tmp->items[i].dep_count; ++j) {
            if (tmp->items[i].deps[j].kind < (uint32_t)LV_EFFECT_DEP_PREDECESSOR ||
                tmp->items[i].deps[j].kind > (uint32_t)LV_EFFECT_DEP_ALIAS) {
                return LV_E_NOT_READY;
            }
        }
    }
    if (tmp->frozen != 0u) {
        if (tmp->frozen_digest != rv_compute_digest(tmp->items, tmp->item_count)) {
            return LV_E_NOT_READY;
        }
        if (tmp->phase < (uint32_t)LV_REVOCATION_PHASE_FROZEN) {
            return LV_E_NOT_READY;
        }
    } else if (tmp->phase >= (uint32_t)LV_REVOCATION_PHASE_FROZEN &&
               tmp->phase != (uint32_t)LV_REVOCATION_PHASE_REFUSED) {
        return LV_E_NOT_READY;
    }
    /* Phase/verdict/complete consistency. */
    expect_verdict = 0u;
    switch (tmp->phase) {
    case LV_REVOCATION_PHASE_REQUESTED:
    case LV_REVOCATION_PHASE_FREEZING:
    case LV_REVOCATION_PHASE_FROZEN:
    case LV_REVOCATION_PHASE_DISPOSING:
        expect_verdict = (uint32_t)LV_REVOCATION_VERDICT_NONE;
        break;
    case LV_REVOCATION_PHASE_PENDING:
        expect_verdict = (uint32_t)LV_REVOCATION_VERDICT_PENDING;
        break;
    case LV_REVOCATION_PHASE_COMPLETED:
        expect_verdict = (uint32_t)LV_REVOCATION_VERDICT_COMPLETE;
        break;
    case LV_REVOCATION_PHASE_FAILED:
        expect_verdict = (uint32_t)LV_REVOCATION_VERDICT_FAILED;
        break;
    case LV_REVOCATION_PHASE_REFUSED:
        expect_verdict = (uint32_t)LV_REVOCATION_VERDICT_REFUSED;
        break;
    case LV_REVOCATION_PHASE_ISOLATED:
        expect_verdict = (uint32_t)LV_REVOCATION_VERDICT_ISOLATED;
        break;
    default:
        return LV_E_NOT_READY;
    }
    if (tmp->verdict != expect_verdict) {
        return LV_E_NOT_READY;
    }
    if (tmp->complete != (tmp->phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED ? 1u : 0u)) {
        return LV_E_NOT_READY;
    }
    /* Restore the public-request view (owned pointers). */
    tmp->pub.struct_size = (uint32_t)sizeof(tmp->pub);
    tmp->pub.revocation_id = tmp->revocation_id;
    tmp->pub.requester = tmp->requester;
    tmp->pub.contributions = tmp->sel_ids;
    tmp->pub.contribution_count = tmp->sel_count;
    tmp->pub.policy = &tmp->policy_pub;
    tmp->policy_pub.struct_size = (uint32_t)sizeof(tmp->policy_pub);
    tmp->policy_pub.independence_mode = tmp->inde_mode;
    tmp->policy_pub.shared_write_mode = tmp->shared_mode;
    tmp->policy_pub.retry_limit = tmp->retry_limit;
    rv_ev_out(&tmp->authority_ev, &tmp->pub.authority_evidence);
    rv_ev_out(&tmp->request_ev, &tmp->pub.evidence);
    return LV_OK;
}

/* --------------------------------------------------- export/resume ops */

lv_err rv_op_export_state(void *ctx, uint64_t revocation_id, lv_bytes_out *out,
                          lv_diag *diag)
{
    rv_service *st = rv_singleton();
    rv_record *r;
    uint8_t *frame = NULL;
    size_t flen = 0u;
    lv_err err;
    (void)ctx;

    rv_ok(diag);
    if (out == NULL) {
        return rv_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REVOCATION_DETAIL_ARGS);
    }
    rv_lock(st);
    if (st->configured == 0u) {
        rv_unlock(st);
        return rv_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REVOCATION_DETAIL_CONFIG);
    }
    r = rv_find_by_id_locked(st, revocation_id);
    if (r == NULL) {
        rv_unlock(st);
        return rv_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_REVOCATION_DETAIL_UNKNOWN);
    }
    err = rv_encode_frame(r, &frame, &flen);
    rv_unlock(st);
    if (err != LV_OK) {
        return rv_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_REVOCATION_DETAIL_LIST);
    }
    if (out->buf == NULL || out->cap < flen) {
        out->len = flen;
        free(frame);
        return rv_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_REVOCATION_DETAIL_LIST);
    }
    memcpy(out->buf, frame, flen);
    out->len = flen;
    free(frame);
    return LV_OK;
}

lv_err rv_op_resume(void *ctx, const lv_bytes_in *state,
                    lv_revocation_report *out, lv_diag *diag)
{
    rv_service *st = rv_singleton();
    rv_record tmp;
    rv_record *existing;
    rv_record *slot;
    lv_err err;
    uint8_t *cur = NULL;
    size_t cur_len = 0u;
    uint32_t i;
    int same = 0;
    (void)ctx;

    rv_ok(diag);
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    memset(&tmp, 0, sizeof(tmp));
    rv_lock(st);
    if (st->configured == 0u) {
        rv_unlock(st);
        return rv_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REVOCATION_DETAIL_CONFIG);
    }
    if (state == NULL || state->ptr == NULL || out == NULL ||
        state->len < (size_t)RV_STATE_HEADER_SIZE) {
        st->ctr.recovery_missing += 1u;
        rv_unlock(st);
        return rv_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REVOCATION_DETAIL_RECOVERY_MISSING);
    }
    err = rv_decode_record(st, state, &tmp);
    if (err != LV_OK) {
        rv_free_record(&tmp);
        st->ctr.recovery_missing += 1u;
        rv_unlock(st);
        if (err == LV_E_ARENA_FULL) {
            return rv_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_REVOCATION_DETAIL_CAPACITY);
        }
        return rv_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REVOCATION_DETAIL_RECOVERY_MISSING);
    }
    existing = rv_find_by_id_locked(st, tmp.revocation_id);
    if (existing != NULL) {
        err = rv_encode_frame(existing, &cur, &cur_len);
        if (err == LV_OK) {
            same = cur_len == state->len &&
                   memcmp(cur, state->ptr, state->len) == 0;
        }
        free(cur);
        if (same == 0) {
            rv_free_record(&tmp);
            st->ctr.recovery_conflict += 1u;
            rv_unlock(st);
            return rv_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                           LVMPS_REVOCATION_DETAIL_RECOVERY_CONFLICT);
        }
        st->ctr.resumes += 1u;
        rv_fill_report_locked(existing, out);
        rv_unlock(st);
        rv_free_record(&tmp);
        return LV_OK;
    }
    /* The same op cannot be claimed by a second revocation id. */
    for (i = 0u; i < st->record_capacity; ++i) {
        if (st->records[i].used != 0u &&
            rv_op_eq(&st->records[i].pub.op, &tmp.pub.op)) {
            rv_free_record(&tmp);
            st->ctr.recovery_conflict += 1u;
            rv_unlock(st);
            return rv_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                           LVMPS_REVOCATION_DETAIL_RECOVERY_CONFLICT);
        }
    }
    slot = rv_find_free_locked(st);
    if (slot == NULL) {
        rv_free_record(&tmp);
        st->ctr.capacity_rejects += 1u;
        rv_unlock(st);
        return rv_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_REVOCATION_DETAIL_CAPACITY);
    }
    *slot = tmp;
    slot->runner_busy = 0u;
    slot->order = NULL;
    slot->order_valid = 0u;
    st->in_use += 1u;
    if (tmp.revocation_id >= st->next_revocation_id) {
        st->next_revocation_id = tmp.revocation_id + 1u;
        if (st->next_revocation_id == 0u) {
            st->next_revocation_id = 1u;
        }
    }
    st->ctr.resumes += 1u;
    rv_fill_report_locked(slot, out);
    rv_unlock(st);
    return LV_OK;
}

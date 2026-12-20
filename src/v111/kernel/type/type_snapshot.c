/* lv-MPS v1.11: canonical type snapshots for kplug.type_system (M2).
 *
 * Implements export_snapshot / import_snapshot per include/lvmps/type.h and
 * include/lvmps/kernel/type.h: deterministic little-endian container with a
 * 64-byte header, self-contained checker/type payload sorted canonically and
 * FNV-1a 64 integrity hashes. Import validates the container, every record,
 * closure/root/self-certification and re-judges CIC models of newly appended
 * types before atomically applying the append-only merge.
 *
 * Checkers are executable materials and are NEVER created from snapshot
 * bytes: every snapshot checker must already be registered with identical
 * metadata. Base roots come only from kernel initial materials. Snapshots
 * carry no pins, Cells/tasks, leases, grants, faults, caches or views.
 */
#include "internal/type/type_state.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SNAP_HDR_BYTES LVMPS_TYPE_SNAPSHOT_HEADER_BYTES
#define SNAP_MAX_BYTES LVMPS_TYPE_SNAPSHOT_MAX_BYTES
#define SNAP_TYPE_MAX 128u
#define SNAP_CHECKER_MAX 128u
#define SNAP_ATTEMPTS 16

/* ------------------------------------------------------------- byte I/O */

typedef struct snap_w {
    uint8_t *buf;
    size_t len;
    size_t cap;
    int fail;
} snap_w;

static void sw_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void sw_u64(uint8_t *p, uint64_t v)
{
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static uint32_t sr_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t sr_u64(const uint8_t *p)
{
    uint64_t v = 0u;
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

static int sb_reserve(snap_w *b, size_t extra)
{
    size_t need;
    size_t ncap;
    uint8_t *np;
    if (b->fail != 0) {
        return 0;
    }
    if (extra > (size_t)SNAP_MAX_BYTES || b->len > (size_t)SNAP_MAX_BYTES - extra) {
        b->fail = 1;
        return 0;
    }
    need = b->len + extra;
    if (need <= b->cap) {
        return 1;
    }
    ncap = b->cap == 0u ? 4096u : b->cap;
    while (ncap < need) {
        ncap *= 2u;
        if (ncap > (size_t)SNAP_MAX_BYTES) {
            ncap = (size_t)SNAP_MAX_BYTES;
            break;
        }
    }
    np = (uint8_t *)realloc(b->buf, ncap);
    if (np == NULL) {
        b->fail = 1;
        return 0;
    }
    b->buf = np;
    b->cap = ncap;
    return 1;
}

static void sb_bytes(snap_w *b, const void *data, size_t len)
{
    if (sb_reserve(b, len) == 0 || len == 0u) {
        return;
    }
    memcpy(b->buf + b->len, data, len);
    b->len += len;
}

static void sb_u32(snap_w *b, uint32_t v)
{
    uint8_t t[4];
    sw_u32(t, v);
    sb_bytes(b, t, sizeof(t));
}

static void sb_u64(snap_w *b, uint64_t v)
{
    uint8_t t[8];
    sw_u64(t, v);
    sb_bytes(b, t, sizeof(t));
}

static void sb_str(snap_w *b, const char *s)
{
    size_t n = s == NULL ? 0u : strlen(s);
    sb_u32(b, (uint32_t)n);
    if (n > 0u) {
        sb_bytes(b, s, n);
    }
}

static void sb_str_list(snap_w *b, const char *const *items, uint32_t count)
{
    uint32_t i;
    sb_u32(b, count);
    for (i = 0u; i < count; ++i) {
        sb_str(b, items[i]);
    }
}

/* ----------------------------------------------------------------- reader */

typedef struct snap_r {
    const uint8_t *p;
    size_t len;
    size_t off;
    int fail;
} snap_r;

static int r_bytes(snap_r *r, void *dst, size_t n)
{
    if (r->fail != 0 || n > r->len - r->off) {
        r->fail = 1;
        return 0;
    }
    if (n > 0u && dst != NULL) {
        memcpy(dst, r->p + r->off, n);
    }
    r->off += n;
    return 1;
}

static int r_u32(snap_r *r, uint32_t *out)
{
    uint8_t t[4];
    if (r_bytes(r, t, sizeof(t)) == 0) {
        return 0;
    }
    *out = sr_u32(t);
    return 1;
}

static int r_u64(snap_r *r, uint64_t *out)
{
    uint8_t t[8];
    if (r_bytes(r, t, sizeof(t)) == 0) {
        return 0;
    }
    *out = sr_u64(t);
    return 1;
}

/* Read a length-prefixed string into dst (size cap, bytes limit max_bytes).
 * Embedded NUL bytes are rejected: canonical strings are C strings and the
 * content hash uses byte lengths; an embedded NUL would be ambiguous. */
static int r_str(snap_r *r, char *dst, size_t cap, size_t max_bytes)
{
    uint32_t n = 0u;
    const uint8_t *src;
    if (r_u32(r, &n) == 0) {
        return 0;
    }
    if ((size_t)n > max_bytes || (size_t)n >= cap || n > r->len - r->off) {
        r->fail = 1;
        return 0;
    }
    src = r->p + r->off;
    if (memchr(src, 0, (size_t)n) != NULL) {
        r->fail = 1;
        return 0;
    }
    memcpy(dst, src, (size_t)n);
    dst[n] = '\0';
    r->off += (size_t)n;
    return 1;
}

static int r_str_list(snap_r *r, char items[][TS_ITEM_BUF],
                      const char **ptrs, uint32_t *out_count)
{
    uint32_t n = 0u;
    uint32_t i;
    if (r_u32(r, &n) == 0 || n > (uint32_t)TS_MAX_LIST) {
        r->fail = 1;
        return 0;
    }
    for (i = 0u; i < n; ++i) {
        if (r_str(r, items[i], TS_ITEM_BUF, LVMPS_TYPE_ITEM_MAX) == 0) {
            return 0;
        }
        ptrs[i] = items[i];
    }
    *out_count = n;
    return 1;
}

/* ----------------------------------------------------------- error helper */

static lv_err snap_fail(lv_diag *diag, lv_err err, lv_reason reason,
                        uint32_t budget_kind, const char *detail,
                        uint32_t line)
{
    return ts_fail(diag, err, reason, budget_kind, detail, line);
}

static lv_err snap_malformed(lv_diag *diag, uint32_t line)
{
    return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, 0u,
                     LVMPS_DETAIL_SNAPSHOT_MALFORMED, line);
}

/* ------------------------------------------------------- export encoding */

static uint64_t fnv_update(uint64_t h, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t i;
    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static int snap_cmp_checker(const void *a, const void *b)
{
    const ts_checker_slot *const *pa = (const ts_checker_slot *const *)a;
    const ts_checker_slot *const *pb = (const ts_checker_slot *const *)b;
    int c = strcmp((*pa)->checker_id, (*pb)->checker_id);
    if (c != 0) {
        return c;
    }
    if ((*pa)->rec.checker_version < (*pb)->rec.checker_version) {
        return -1;
    }
    if ((*pa)->rec.checker_version > (*pb)->rec.checker_version) {
        return 1;
    }
    return 0;
}

static int snap_cmp_type(const void *a, const void *b)
{
    const ts_type_slot *const *pa = (const ts_type_slot *const *)a;
    const ts_type_slot *const *pb = (const ts_type_slot *const *)b;
    if ((*pa)->type_id < (*pb)->type_id) {
        return -1;
    }
    if ((*pa)->type_id > (*pb)->type_id) {
        return 1;
    }
    if ((*pa)->type_version < (*pb)->type_version) {
        return -1;
    }
    if ((*pa)->type_version > (*pb)->type_version) {
        return 1;
    }
    return 0;
}

static void snap_put_checker(snap_w *w, const ts_checker_slot *ck)
{
    uint32_t i;
    sb_str(w, ck->checker_id);
    sb_u64(w, ck->rec.checker_id_hash);
    sb_u32(w, ck->rec.checker_version);
    sb_u32(w, ck->origin);
    sb_u32(w, ck->flags);
    sb_u32(w, ck->rec.path_class);
    sb_u64(w, ck->rec.content_hash);
    sb_u64(w, ck->rec.type_id);
    sb_u64(w, ck->rec.type_version);
    sb_u64(w, ck->rec.budget.steps);
    sb_u64(w, ck->rec.budget.bytes);
    sb_u32(w, ck->rec.budget.depth);
    sb_u32(w, 0u);
    sb_u32(w, ck->rec.dependency_count);
    for (i = 0u; i < ck->rec.dependency_count; ++i) {
        sb_str(w, ck->deps[i].checker_id);
        sb_u64(w, ck->deps[i].checker_id_hash);
        sb_u32(w, ck->deps[i].min_version);
        sb_u32(w, 0u);
    }
}

static void snap_put_ownership(snap_w *w, const lv_type_ownership *own)
{
    uint32_t i;
    sb_u32(w, own->dimensions);
    sb_u32(w, own->flags);
    sb_str(w, own->default_owner);
    sb_str_list(w, own->transfer_rules, own->transfer_rule_count);
    sb_str_list(w, own->end_actions, own->end_action_count);
    sb_str_list(w, own->obligations, own->obligation_count);
    sb_str_list(w, own->derivation_rules, own->derivation_rule_count);
    sb_u32(w, own->dim_decl_count);
    for (i = 0u; i < own->dim_decl_count; ++i) {
        sb_u32(w, own->dim_decls[i].dimension);
        sb_u32(w, own->dim_decls[i].flags);
        sb_str(w, own->dim_decls[i].default_holder);
        sb_str(w, own->dim_decls[i].derivation_rule);
    }
    sb_u32(w, own->action_rule_count);
    for (i = 0u; i < own->action_rule_count; ++i) {
        sb_str(w, own->action_rules[i].action);
        sb_u32(w, own->action_rules[i].dimension_mask);
        sb_u32(w, own->action_rules[i].flags);
    }
    sb_str(w, own->effect_attribution_rules);
}

static void snap_put_type(snap_w *w, const ts_type_slot *t)
{
    uint32_t i;
    uint32_t status = atomic_load_explicit((_Atomic uint32_t *)&t->status,
                                           memory_order_acquire);
    sb_u32(w, t->origin);
    sb_u32(w, t->flags);
    sb_u32(w, status);
    sb_u32(w, t->handle_type_tag);
    sb_u64(w, t->type_id);
    sb_u64(w, t->type_version);
    sb_u64(w, t->content_hash);
    sb_str(w, t->name);
    sb_u32(w, t->rec.model.format);
    sb_u32(w, t->rec.model.encoding_version);
    sb_u32(w, t->model_len);
    if (t->model_len > 0u) {
        sb_bytes(w, t->model_bytes, (size_t)t->model_len);
    }
    sb_u64(w, t->rec.model.content_hash);
    sb_str_list(w, t->rec.scope.abstractions,
                t->rec.scope.abstraction_count);
    sb_str_list(w, t->rec.scope.residuals, t->rec.scope.residual_count);
    sb_str_list(w, t->rec.scope.obligations, t->rec.scope.obligation_count);
    sb_str(w, t->rec.scope.summary);
    sb_str(w, t->rec.scope.residual_note);
    sb_str(w, t->binding.checker_id);
    sb_u64(w, t->binding.checker_id_hash);
    sb_u32(w, t->binding.checker_version);
    sb_u32(w, t->binding.path_class);
    sb_u64(w, t->binding.content_hash);
    sb_u64(w, t->binding.budget.steps);
    sb_u64(w, t->binding.budget.bytes);
    sb_u32(w, t->binding.budget.depth);
    sb_u32(w, 0u);
    sb_u32(w, t->binding.dependency_count);
    for (i = 0u; i < t->binding.dependency_count; ++i) {
        sb_str(w, t->binding.deps[i].checker_id);
        sb_u64(w, t->binding.deps[i].checker_id_hash);
        sb_u32(w, t->binding.deps[i].min_version);
        sb_u32(w, 0u);
    }
    sb_u32(w, t->binding.flags);
    sb_str_list(w, t->rec.composition.constructors,
                t->rec.composition.constructor_count);
    sb_str_list(w, t->rec.composition.fields,
                t->rec.composition.field_count);
    sb_str_list(w, t->rec.composition.protocols,
                t->rec.composition.protocol_count);
    sb_str_list(w, t->rec.composition.effect_specs,
                t->rec.composition.effect_spec_count);
    sb_u32(w, t->rec.composition.member_count);
    for (i = 0u; i < t->rec.composition.member_count; ++i) {
        sb_u64(w, t->rec.composition.members[i].type_id);
        sb_u64(w, t->rec.composition.members[i].type_version);
        sb_u32(w, t->rec.composition.members[i].role);
        sb_u32(w, t->rec.composition.members[i].flags);
    }
    snap_put_ownership(w, &t->own);
}

static lv_err snap_export_locked(ts_state *state, snap_w *payload,
                                 lv_type_snapshot_info *info,
                                 lv_diag *diag)
{
    const ts_checker_slot *checkers[SNAP_CHECKER_MAX];
    const ts_type_slot *types[SNAP_TYPE_MAX];
    uint32_t ck_n = 0u;
    uint32_t ty_n = 0u;
    uint32_t i;
    uint32_t current_ids = 0u;
    uint64_t *seen_ids = NULL;
    uint32_t seen_n = 0u;
    uint64_t payload_hash;
    uint64_t snap_hash;
    uint64_t gen;

    for (i = 0u; i < (uint32_t)TS_MAX_CHECKERS; ++i) {
        if (atomic_load_explicit(&state->checkers[i].used,
                                 memory_order_acquire) != 0u) {
            checkers[ck_n++] = &state->checkers[i];
        }
    }
    for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
        if (atomic_load_explicit(&state->types[i].used,
                                 memory_order_acquire) != 0u) {
            types[ty_n++] = &state->types[i];
        }
    }
    qsort(checkers, ck_n, sizeof(checkers[0]), snap_cmp_checker);
    qsort(types, ty_n, sizeof(types[0]), snap_cmp_type);

    sb_u32(payload, ck_n);
    for (i = 0u; i < ck_n; ++i) {
        snap_put_checker(payload, checkers[i]);
    }
    sb_u32(payload, ty_n);
    for (i = 0u; i < ty_n; ++i) {
        snap_put_type(payload, types[i]);
    }
    if (payload->fail != 0 || payload->len > (size_t)SNAP_MAX_BYTES - SNAP_HDR_BYTES) {
        free(payload->buf);
        payload->buf = NULL;
        return snap_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, 0u,
                         LVMPS_DETAIL_SNAPSHOT_SIZE, __LINE__);
    }

    /* current_type_count: distinct type_ids that have a REGISTERED version. */
    seen_ids = (uint64_t *)calloc(ty_n == 0u ? 1u : ty_n, sizeof(uint64_t));
    if (seen_ids == NULL) {
        free(payload->buf);
        payload->buf = NULL;
        return snap_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, 0u,
                         LVMPS_DETAIL_SNAPSHOT_SIZE, __LINE__);
    }
    for (i = 0u; i < ty_n; ++i) {
        uint32_t st = atomic_load_explicit(
            (_Atomic uint32_t *)&types[i]->status, memory_order_acquire);
        uint32_t j;
        if (st != (uint32_t)LV_TYPE_STATUS_REGISTERED) {
            continue;
        }
        for (j = 0u; j < seen_n; ++j) {
            if (seen_ids[j] == types[i]->type_id) {
                break;
            }
        }
        if (j == seen_n) {
            seen_ids[seen_n++] = types[i]->type_id;
        }
    }
    current_ids = seen_n;
    free(seen_ids);

    payload_hash = lvmps_fnv1a64(payload->buf, payload->len);
    gen = atomic_load_explicit(&state->generation, memory_order_acquire);
    snap_hash = UINT64_C(14695981039346656037);
    {
        uint8_t hdr56[56];
        memset(hdr56, 0, sizeof(hdr56));
        memcpy(hdr56, LVMPS_TYPE_SNAPSHOT_MAGIC, 8u);
        sw_u32(hdr56 + 8, (uint32_t)LVMPS_TYPE_SNAPSHOT_FORMAT_V1);
        sw_u32(hdr56 + 12, (uint32_t)LVMPS_TYPE_SNAPSHOT_SCHEMA_V1);
        sw_u32(hdr56 + 16, (uint32_t)LVMPS_TYPE_CONTRACT_VERSION);
        sw_u32(hdr56 + 20, 0u);
        sw_u64(hdr56 + 24, gen);
        sw_u32(hdr56 + 32, ck_n);
        sw_u32(hdr56 + 36, ty_n);
        sw_u64(hdr56 + 40, (uint64_t)payload->len);
        sw_u64(hdr56 + 48, payload_hash);
        snap_hash = fnv_update(snap_hash, hdr56, sizeof(hdr56));
        snap_hash = fnv_update(snap_hash, payload->buf, payload->len);
    }
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
        info->struct_size = (uint32_t)sizeof(*info);
        info->format = (uint32_t)LVMPS_TYPE_SNAPSHOT_FORMAT_V1;
        info->schema = (uint32_t)LVMPS_TYPE_SNAPSHOT_SCHEMA_V1;
        info->type_contract = (uint32_t)LVMPS_TYPE_CONTRACT_VERSION;
        info->flags = 0u;
        info->checker_count = ck_n;
        info->type_count = ty_n;
        info->current_type_count = current_ids;
        info->generation = gen;
        info->payload_len = (uint64_t)payload->len;
        info->payload_hash = payload_hash;
        info->snapshot_hash = snap_hash;
        info->reserved = 0u;
    }
    /* The caller builds the final container from info + payload bytes. */
    return LV_OK;
}

/* Encode the canonical payload under the registry lock. The caller owns
 * payload->buf and frees it. */
static lv_err snap_export_payload(ts_state *state, snap_w *payload,
                                  lv_type_snapshot_info *info,
                                  lv_diag *diag)
{
    lv_err err;
    memset(payload, 0, sizeof(*payload));
    memset(info, 0, sizeof(*info));
    if (pthread_mutex_lock(&state->lock) != 0) {
        return snap_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
    }
    err = snap_export_locked(state, payload, info, diag);
    pthread_mutex_unlock(&state->lock);
    return err;
}

/* Build the complete canonical container from an encoded payload and its
 * info. Shared by export_snapshot and compare_snapshot so both observe the
 * exact same canonical bytes. */
static lv_err snap_build_container(const snap_w *payload,
                                   const lv_type_snapshot_info *info,
                                   uint8_t **out_buf, size_t *out_total,
                                   lv_diag *diag)
{
    uint8_t *final;
    size_t total;
    uint64_t payload_hash;
    uint64_t snap_hash;

    total = SNAP_HDR_BYTES + (size_t)info->payload_len;
    if (total > (size_t)SNAP_MAX_BYTES) {
        return snap_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, 0u,
                         LVMPS_DETAIL_SNAPSHOT_SIZE, __LINE__);
    }
    final = (uint8_t *)malloc(total);
    if (final == NULL) {
        return snap_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, 0u,
                         LVMPS_DETAIL_SNAPSHOT_SIZE, __LINE__);
    }
    memset(final, 0, SNAP_HDR_BYTES);
    memcpy(final, LVMPS_TYPE_SNAPSHOT_MAGIC, 8u);
    sw_u32(final + 8, (uint32_t)LVMPS_TYPE_SNAPSHOT_FORMAT_V1);
    sw_u32(final + 12, (uint32_t)LVMPS_TYPE_SNAPSHOT_SCHEMA_V1);
    sw_u32(final + 16, (uint32_t)LVMPS_TYPE_CONTRACT_VERSION);
    sw_u32(final + 20, 0u);
    sw_u64(final + 24, info->generation);
    sw_u32(final + 32, info->checker_count);
    sw_u32(final + 36, info->type_count);
    sw_u64(final + 40, info->payload_len);
    sw_u64(final + 48, info->payload_hash);
    sw_u64(final + 56, info->snapshot_hash);
    if (info->payload_len > 0u) {
        memcpy(final + SNAP_HDR_BYTES, payload->buf, (size_t)info->payload_len);
    }
    /* Self-check the on-wire hashes against the final buffer. */
    payload_hash = lvmps_fnv1a64(final + SNAP_HDR_BYTES,
                                 (size_t)info->payload_len);
    snap_hash = fnv_update(UINT64_C(14695981039346656037), final, 56u);
    snap_hash = fnv_update(snap_hash, final + SNAP_HDR_BYTES,
                           (size_t)info->payload_len);
    if (payload_hash != info->payload_hash ||
        snap_hash != info->snapshot_hash) {
        free(final);
        return snap_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_SNAPSHOT_HASH, __LINE__);
    }
    *out_buf = final;
    *out_total = total;
    return LV_OK;
}

/* Full canonical container for internal read-only observation. */
static lv_err snap_export_container(ts_state *state, uint8_t **out_buf,
                                    size_t *out_total,
                                    lv_type_snapshot_info *info,
                                    lv_diag *diag)
{
    snap_w payload;
    lv_type_snapshot_info local_info;
    lv_err err;

    err = snap_export_payload(state, &payload, &local_info, diag);
    if (err != LV_OK) {
        return err;
    }
    err = snap_build_container(&payload, &local_info, out_buf, out_total,
                               diag);
    free(payload.buf);
    if (err != LV_OK) {
        return err;
    }
    if (info != NULL) {
        *info = local_info;
    }
    return LV_OK;
}

lv_err ts_export_snapshot(void *ctx, lv_bytes_out *out,
                          lv_type_snapshot_info *info, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    snap_w payload;
    lv_type_snapshot_info local_info;
    uint8_t *final = NULL;
    size_t total;
    lv_err err;

    if (!ts_state_active(state)) {
        return snap_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                         LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
    }
    if (out == NULL || (out->buf == NULL && out->cap > 0u)) {
        return snap_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
    }
    err = snap_export_payload(state, &payload, &local_info, diag);
    if (err != LV_OK) {
        return err;
    }
    if (info != NULL) {
        *info = local_info;
    }
    total = SNAP_HDR_BYTES + (size_t)local_info.payload_len;
    if (out->cap < total) {
        out->len = total;
        free(payload.buf);
        return snap_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, 0u,
                         LVMPS_DETAIL_SNAPSHOT_SIZE, __LINE__);
    }
    err = snap_build_container(&payload, &local_info, &final, &total, diag);
    free(payload.buf);
    if (err != LV_OK) {
        return err;
    }
    memcpy(out->buf, final, total);
    out->len = total;
    free(final);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

/* Pure byte-level first-difference helper (M10 C3). Preserves the caller's
 * struct_size/flags inputs and fills every output; no container validation is
 * performed here (snapshot hash outputs stay 0). */
lv_err lvmps_type_snapshot_first_diff(const uint8_t *a, size_t alen,
                                      const uint8_t *b, size_t blen,
                                      lv_type_snapshot_diff *out)
{
    uint32_t in_size;
    uint32_t in_flags;
    size_t minlen;
    size_t i;

    if (out == NULL || (a == NULL && alen > 0u) ||
        (b == NULL && blen > 0u)) {
        return LV_E_INTERNAL;
    }
    in_size = out->struct_size;
    in_flags = out->flags;
    minlen = alen < blen ? alen : blen;
    i = 0u;
    while (i < minlen && a[i] == b[i]) {
        i += 1u;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = in_size;
    out->flags = in_flags;
    out->anchor_len = (uint64_t)alen;
    out->current_len = (uint64_t)blen;
    out->anchor_hash = fnv_update(UINT64_C(14695981039346656037), a, alen);
    out->current_hash = fnv_update(UINT64_C(14695981039346656037), b, blen);
    out->common_prefix = (uint64_t)i;
    if (i == alen && i == blen) {
        out->equal = 1u;
        out->kind = (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL;
        out->first_diff_offset = 0u;
    } else if (i < minlen) {
        out->equal = 0u;
        out->kind = (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT;
        out->first_diff_offset = (uint64_t)i;
    } else {
        out->equal = 0u;
        out->kind = (uint32_t)LV_TYPE_SNAPSHOT_DIFF_LENGTH;
        out->first_diff_offset = (uint64_t)minlen;
    }
    out->anchor_snapshot_hash = 0u;
    out->current_snapshot_hash = 0u;
    out->reserved = 0u;
    return LV_OK;
}

/* Validate that anchor is a well-formed LVMPS-TS container: length bounds,
 * magic, format/schema/contract, reserved flags, counts, payload length and
 * both FNV hashes. Returns the header snapshot_hash on success. */
static lv_err snap_validate_anchor(lv_bytes_in anchor,
                                   uint64_t *out_snapshot_hash,
                                   lv_diag *diag)
{
    const uint8_t *p = anchor.ptr;
    size_t len = anchor.len;
    uint32_t checker_count;
    uint32_t type_count;
    uint32_t hflags;
    uint64_t payload_len;
    uint64_t payload_hash;
    uint64_t snapshot_hash;
    uint64_t calc_payload_hash;
    uint64_t calc_snapshot_hash;

    if (len < (size_t)SNAP_HDR_BYTES || len > (size_t)SNAP_MAX_BYTES) {
        return snap_malformed(diag, __LINE__);
    }
    if (memcmp(p, LVMPS_TYPE_SNAPSHOT_MAGIC, 8u) != 0) {
        return snap_malformed(diag, __LINE__);
    }
    if (sr_u32(p + 8) != (uint32_t)LVMPS_TYPE_SNAPSHOT_FORMAT_V1 ||
        sr_u32(p + 12) != (uint32_t)LVMPS_TYPE_SNAPSHOT_SCHEMA_V1 ||
        sr_u32(p + 16) != (uint32_t)LVMPS_TYPE_CONTRACT_VERSION) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_VERSION, __LINE__);
    }
    hflags = sr_u32(p + 20);
    checker_count = sr_u32(p + 32);
    type_count = sr_u32(p + 36);
    payload_len = sr_u64(p + 40);
    payload_hash = sr_u64(p + 48);
    snapshot_hash = sr_u64(p + 56);
    if (hflags != 0u || checker_count > SNAP_CHECKER_MAX ||
        type_count > SNAP_TYPE_MAX ||
        payload_len != (uint64_t)(len - SNAP_HDR_BYTES)) {
        return snap_malformed(diag, __LINE__);
    }
    calc_payload_hash = lvmps_fnv1a64(p + SNAP_HDR_BYTES,
                                      (size_t)payload_len);
    if (calc_payload_hash != payload_hash) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_HASH, __LINE__);
    }
    calc_snapshot_hash = fnv_update(UINT64_C(14695981039346656037), p, 56u);
    calc_snapshot_hash = fnv_update(calc_snapshot_hash, p + SNAP_HDR_BYTES,
                                    (size_t)payload_len);
    if (calc_snapshot_hash != snapshot_hash) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_HASH, __LINE__);
    }
    *out_snapshot_hash = snapshot_hash;
    return LV_OK;
}

/* M10 C3: compare the canonically re-exported current registry with a valid
 * anchor container. Read-only: no registry/view mutation. */
lv_err ts_compare_snapshot(void *ctx, lv_bytes_in anchor,
                           lv_type_snapshot_diff *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    uint64_t anchor_snapshot_hash = 0u;
    uint8_t *current = NULL;
    size_t current_len = 0u;
    lv_type_snapshot_info info;
    lv_err err;

    if (!ts_state_active(state)) {
        return snap_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                         LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
    }
    if (out == NULL ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out)) ||
        out->flags != 0u || (anchor.ptr == NULL && anchor.len > 0u)) {
        return snap_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
    }
    err = snap_validate_anchor(anchor, &anchor_snapshot_hash, diag);
    if (err != LV_OK) {
        return err;
    }
    memset(&info, 0, sizeof(info));
    err = snap_export_container(state, &current, &current_len, &info, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_type_snapshot_first_diff(anchor.ptr, anchor.len, current,
                                         current_len, out);
    free(current);
    if (err != LV_OK) {
        return snap_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
    }
    out->anchor_snapshot_hash = anchor_snapshot_hash;
    out->current_snapshot_hash = info.snapshot_hash;
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

/* ------------------------------------------------------ import structures */

typedef struct ts_snap_binding {
    char checker_id[TS_ID_BUF];
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t path_class;
    uint64_t content_hash;
    lv_checker_budget budget;
    uint32_t dep_count;
    lv_checker_dep deps[TS_MAX_DEPS];
    char dep_ids[TS_MAX_DEPS][TS_ID_BUF];
    uint32_t flags;
    uint32_t reserved;
} ts_snap_binding;

/* Make a parsed scratch type slot self-consistent for validators (pointers
 * into its own arrays; no registry/checker binding yet). */
static void snap_type_bind_arrays(ts_type_slot *t)
{
    uint32_t i;
    for (i = 0u; i < TS_MAX_LIST; ++i) {
        t->abs_ptrs[i] = t->abs_items[i];
        t->res_ptrs[i] = t->res_items[i];
        t->obl_ptrs[i] = t->obl_items[i];
        t->ctor_ptrs[i] = t->ctor_items[i];
        t->fld_ptrs[i] = t->fld_items[i];
        t->proto_ptrs[i] = t->proto_items[i];
        t->eff_ptrs[i] = t->eff_items[i];
        t->tr_ptrs[i] = t->tr_items[i];
        t->end_ptrs[i] = t->end_items[i];
        t->ob_ptrs[i] = t->ob_items[i];
        t->dr_ptrs[i] = t->dr_items[i];
    }
    for (i = 0u; i < t->dim_decl_count && i < TS_MAX_DIMS; ++i) {
        t->dim_decls[i].default_holder = t->dim_holder[i];
        t->dim_decls[i].derivation_rule = t->dim_rule[i];
    }
    for (i = 0u; i < t->action_rule_count && i < TS_MAX_ACTIONS; ++i) {
        t->action_rules[i].action = t->action_names[i];
    }
    t->own.default_owner = t->default_owner;
    t->own.transfer_rules = (const char *const *)t->tr_ptrs;
    t->own.end_actions = (const char *const *)t->end_ptrs;
    t->own.obligations = (const char *const *)t->ob_ptrs;
    t->own.derivation_rules = (const char *const *)t->dr_ptrs;
    t->own.dim_decls = t->dim_decl_count > 0u ? t->dim_decls : NULL;
    t->own.dim_decl_count = t->dim_decl_count;
    t->own.action_rules =
        t->action_rule_count > 0u ? t->action_rules : NULL;
    t->own.action_rule_count = t->action_rule_count;
    t->own.effect_attribution_rules =
        t->has_effect_attr != 0u ? t->effect_attr : NULL;
    t->comp.constructors = (const char *const *)t->ctor_ptrs;
    t->comp.fields = (const char *const *)t->fld_ptrs;
    t->comp.protocols = (const char *const *)t->proto_ptrs;
    t->comp.effect_specs = (const char *const *)t->eff_ptrs;
    t->comp.members = t->members;
    t->comp.member_count = t->member_count;
    t->comp.flags = 0u;
    t->comp.reserved = 0u;
}

static void snap_binding_to_public(const ts_snap_binding *sb,
                                   lv_checker_binding *b)
{
    memset(b, 0, sizeof(*b));
    b->checker_id = sb->checker_id;
    b->checker_id_hash = sb->checker_id_hash;
    b->checker_version = sb->checker_version;
    b->path_class = sb->path_class;
    b->content_hash = sb->content_hash;
    b->budget = sb->budget;
    b->budget.reserved = 0u;
    b->deps = sb->dep_count > 0u ? sb->deps : NULL;
    b->dependency_count = sb->dep_count;
    b->flags = sb->flags;
}

static void snap_type_to_reg(const ts_type_slot *t, const ts_snap_binding *sb,
                             lv_type_registration *reg)
{
    uint32_t i;
    memset(reg, 0, sizeof(*reg));
    reg->struct_size = (uint32_t)sizeof(*reg);
    reg->origin = t->origin;
    reg->flags = t->flags;
    reg->handle_type_tag = t->handle_type_tag;
    reg->type_id = t->type_id;
    reg->type_version = t->type_version;
    reg->type_id_name = t->name;
    reg->model.format = t->rec.model.format;
    reg->model.encoding_version = t->rec.model.encoding_version;
    reg->model.bytes = t->model_bytes;
    reg->model.len = (size_t)t->model_len;
    reg->model.content_hash = t->rec.model.content_hash;
    reg->scope.abstractions = (const char *const *)t->abs_ptrs;
    reg->scope.abstraction_count = t->rec.scope.abstraction_count;
    reg->scope.residuals = (const char *const *)t->res_ptrs;
    reg->scope.residual_count = t->rec.scope.residual_count;
    reg->scope.obligations = (const char *const *)t->obl_ptrs;
    reg->scope.obligation_count = t->rec.scope.obligation_count;
    reg->scope.summary = t->summary;
    reg->scope.residual_note = t->residual_note;
    reg->scope.flags = 0u;
    reg->scope.reserved = 0u;
    reg->checker.checker_id = sb == NULL ? t->binding.checker_id
                                         : sb->checker_id;
    reg->checker.checker_id_hash =
        sb == NULL ? t->binding.checker_id_hash : sb->checker_id_hash;
    reg->checker.checker_version =
        sb == NULL ? t->binding.checker_version : sb->checker_version;
    reg->checker.flags = sb == NULL ? t->binding.flags : sb->flags;
    reg->composition.constructors = (const char *const *)t->ctor_ptrs;
    reg->composition.constructor_count = t->comp.constructor_count;
    reg->composition.fields = (const char *const *)t->fld_ptrs;
    reg->composition.field_count = t->comp.field_count;
    reg->composition.protocols = (const char *const *)t->proto_ptrs;
    reg->composition.protocol_count = t->comp.protocol_count;
    reg->composition.effect_specs = (const char *const *)t->eff_ptrs;
    reg->composition.effect_spec_count = t->comp.effect_spec_count;
    reg->composition.members = t->members;
    reg->composition.member_count = t->member_count;
    reg->composition.flags = 0u;
    reg->composition.reserved = 0u;
    reg->ownership.dimensions = t->own.dimensions;
    reg->ownership.flags = t->own.flags;
    reg->ownership.default_owner = t->default_owner;
    reg->ownership.transfer_rules = (const char *const *)t->tr_ptrs;
    reg->ownership.transfer_rule_count = t->own.transfer_rule_count;
    reg->ownership.end_actions = (const char *const *)t->end_ptrs;
    reg->ownership.end_action_count = t->own.end_action_count;
    reg->ownership.obligations = (const char *const *)t->ob_ptrs;
    reg->ownership.obligation_count = t->own.obligation_count;
    reg->ownership.derivation_rules = (const char *const *)t->dr_ptrs;
    reg->ownership.derivation_rule_count = t->own.derivation_rule_count;
    reg->ownership.dim_decls = t->dim_decl_count > 0u ? t->dim_decls : NULL;
    reg->ownership.dim_decl_count = t->dim_decl_count;
    reg->ownership.action_rules =
        t->action_rule_count > 0u ? t->action_rules : NULL;
    reg->ownership.action_rule_count = t->action_rule_count;
    reg->ownership.effect_attribution_rules =
        t->has_effect_attr != 0u ? t->effect_attr : NULL;
    (void)i;
}

/* ---------------------------------------------------- record comparisons */

static int snap_str_eq(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return a == b;
    }
    return strcmp(a, b) == 0;
}

static int snap_list_eq(const char *const *a, uint32_t an,
                        const char *const *b, uint32_t bn)
{
    uint32_t i;
    if (an != bn) {
        return 0;
    }
    for (i = 0u; i < an; ++i) {
        if (!snap_str_eq(a[i], b[i])) {
            return 0;
        }
    }
    return 1;
}

static int snap_dep_eq(const lv_checker_dep *a, uint32_t an,
                       const lv_checker_dep *b, uint32_t bn)
{
    uint32_t i;
    if (an != bn) {
        return 0;
    }
    for (i = 0u; i < an; ++i) {
        if (!snap_str_eq(a[i].checker_id, b[i].checker_id) ||
            a[i].checker_id_hash != b[i].checker_id_hash ||
            a[i].min_version != b[i].min_version) {
            return 0;
        }
    }
    return 1;
}

static int snap_ck_meta_same(const ts_checker_slot *a,
                             const ts_checker_slot *b)
{
    if (a->origin != b->origin || a->flags != b->flags ||
        a->rec.path_class != b->rec.path_class ||
        a->rec.checker_id_hash != b->rec.checker_id_hash ||
        a->rec.checker_version != b->rec.checker_version ||
        a->rec.content_hash != b->rec.content_hash ||
        a->rec.type_id != b->rec.type_id ||
        a->rec.type_version != b->rec.type_version ||
        a->rec.budget.steps != b->rec.budget.steps ||
        a->rec.budget.bytes != b->rec.budget.bytes ||
        a->rec.budget.depth != b->rec.budget.depth ||
        !snap_str_eq(a->checker_id, b->checker_id)) {
        return 0;
    }
    return snap_dep_eq(a->deps, a->rec.dependency_count, b->deps,
                       b->rec.dependency_count);
}

static int snap_binding_eq_ck(const ts_snap_binding *sb,
                              const ts_checker_slot *ck)
{
    if (!snap_str_eq(sb->checker_id, ck->checker_id) ||
        sb->checker_id_hash != ck->rec.checker_id_hash ||
        sb->checker_version != ck->rec.checker_version ||
        sb->path_class != ck->rec.path_class ||
        sb->content_hash != ck->rec.content_hash ||
        sb->budget.steps != ck->rec.budget.steps ||
        sb->budget.bytes != ck->rec.budget.bytes ||
        sb->budget.depth != ck->rec.budget.depth ||
        sb->dep_count != ck->rec.dependency_count ||
        sb->flags != ck->flags) {
        return 0;
    }
    return snap_dep_eq(sb->deps, sb->dep_count, ck->deps,
                       ck->rec.dependency_count);
}

static int snap_binding_eq_b(const ts_snap_binding *sb,
                             const lv_checker_binding *b)
{
    if (!snap_str_eq(sb->checker_id, b->checker_id) ||
        sb->checker_id_hash != b->checker_id_hash ||
        sb->checker_version != b->checker_version ||
        sb->path_class != b->path_class ||
        sb->content_hash != b->content_hash ||
        sb->budget.steps != b->budget.steps ||
        sb->budget.bytes != b->budget.bytes ||
        sb->budget.depth != b->budget.depth ||
        sb->dep_count != b->dependency_count ||
        sb->flags != b->flags) {
        return 0;
    }
    return snap_dep_eq(sb->deps, sb->dep_count, b->deps,
                       b->dependency_count);
}

static int snap_type_fields_same(const ts_type_slot *a,
                                 const ts_snap_binding *sb,
                                 const ts_type_slot *b)
{
    uint32_t i;
    if (a->origin != b->origin || a->flags != b->flags ||
        a->handle_type_tag != b->handle_type_tag ||
        a->type_id != b->type_id || a->type_version != b->type_version ||
        a->content_hash != b->content_hash ||
        !snap_str_eq(a->name, b->name) ||
        a->rec.model.format != b->rec.model.format ||
        a->rec.model.encoding_version != b->rec.model.encoding_version ||
        a->model_len != b->model_len ||
        a->rec.model.content_hash != b->rec.model.content_hash ||
        !snap_str_eq(a->summary, b->summary) ||
        !snap_str_eq(a->residual_note, b->residual_note) ||
        !snap_list_eq((const char *const *)a->abs_ptrs,
                      a->rec.scope.abstraction_count,
                      (const char *const *)b->abs_ptrs,
                      b->rec.scope.abstraction_count) ||
        !snap_list_eq((const char *const *)a->res_ptrs,
                      a->rec.scope.residual_count,
                      (const char *const *)b->res_ptrs,
                      b->rec.scope.residual_count) ||
        !snap_list_eq((const char *const *)a->obl_ptrs,
                      a->rec.scope.obligation_count,
                      (const char *const *)b->obl_ptrs,
                      b->rec.scope.obligation_count) ||
        !snap_list_eq((const char *const *)a->ctor_ptrs,
                      a->comp.constructor_count,
                      (const char *const *)b->ctor_ptrs,
                      b->comp.constructor_count) ||
        !snap_list_eq((const char *const *)a->fld_ptrs, a->comp.field_count,
                      (const char *const *)b->fld_ptrs, b->comp.field_count) ||
        !snap_list_eq((const char *const *)a->proto_ptrs,
                      a->comp.protocol_count,
                      (const char *const *)b->proto_ptrs,
                      b->comp.protocol_count) ||
        !snap_list_eq((const char *const *)a->eff_ptrs,
                      a->comp.effect_spec_count,
                      (const char *const *)b->eff_ptrs,
                      b->comp.effect_spec_count) ||
        a->member_count != b->member_count) {
        return 0;
    }
    if (a->model_len > 0u &&
        memcmp(a->model_bytes, b->model_bytes, a->model_len) != 0) {
        return 0;
    }
    for (i = 0u; i < a->member_count; ++i) {
        if (a->members[i].type_id != b->members[i].type_id ||
            a->members[i].type_version != b->members[i].type_version ||
            a->members[i].role != b->members[i].role ||
            a->members[i].flags != b->members[i].flags) {
            return 0;
        }
    }
    if (!snap_binding_eq_b(sb, &b->binding)) {
        return 0;
    }
    if (!snap_str_eq(a->default_owner, b->default_owner) ||
        a->own.dimensions != b->own.dimensions ||
        a->own.flags != b->own.flags ||
        !snap_list_eq((const char *const *)a->tr_ptrs,
                      a->own.transfer_rule_count,
                      (const char *const *)b->tr_ptrs,
                      b->own.transfer_rule_count) ||
        !snap_list_eq((const char *const *)a->end_ptrs,
                      a->own.end_action_count,
                      (const char *const *)b->end_ptrs,
                      b->own.end_action_count) ||
        !snap_list_eq((const char *const *)a->ob_ptrs,
                      a->own.obligation_count,
                      (const char *const *)b->ob_ptrs,
                      b->own.obligation_count) ||
        !snap_list_eq((const char *const *)a->dr_ptrs,
                      a->own.derivation_rule_count,
                      (const char *const *)b->dr_ptrs,
                      b->own.derivation_rule_count) ||
        a->dim_decl_count != b->dim_decl_count ||
        a->action_rule_count != b->action_rule_count ||
        a->has_effect_attr != b->has_effect_attr) {
        return 0;
    }
    for (i = 0u; i < a->dim_decl_count; ++i) {
        if (a->dim_decls[i].dimension != b->dim_decls[i].dimension ||
            a->dim_decls[i].flags != b->dim_decls[i].flags ||
            !snap_str_eq(a->dim_decls[i].default_holder,
                         b->dim_decls[i].default_holder) ||
            !snap_str_eq(a->dim_decls[i].derivation_rule,
                         b->dim_decls[i].derivation_rule)) {
            return 0;
        }
    }
    for (i = 0u; i < a->action_rule_count; ++i) {
        if (!snap_str_eq(a->action_rules[i].action,
                         b->action_rules[i].action) ||
            a->action_rules[i].dimension_mask !=
                b->action_rules[i].dimension_mask ||
            a->action_rules[i].flags != b->action_rules[i].flags) {
            return 0;
        }
    }
    if (a->has_effect_attr != 0u &&
        !snap_str_eq(a->effect_attr, b->effect_attr)) {
        return 0;
    }
    return 1;
}

/* ---------------------------------------------------------- import parse */

static lv_err snap_parse_checker(snap_r *r, ts_checker_slot *ck,
                                 lv_diag *diag)
{
    uint32_t i;
    uint32_t dep_n = 0u;
    memset(ck, 0, sizeof(*ck));
    if (r_str(r, ck->checker_id, sizeof(ck->checker_id),
              LVMPS_TYPE_ID_MAX) == 0 ||
        r_u64(r, &ck->rec.checker_id_hash) == 0 ||
        r_u32(r, &ck->rec.checker_version) == 0 ||
        r_u32(r, &ck->origin) == 0 || r_u32(r, &ck->flags) == 0 ||
        r_u32(r, &ck->rec.path_class) == 0 ||
        r_u64(r, &ck->rec.content_hash) == 0 ||
        r_u64(r, &ck->rec.type_id) == 0 ||
        r_u64(r, &ck->rec.type_version) == 0 ||
        r_u64(r, &ck->rec.budget.steps) == 0 ||
        r_u64(r, &ck->rec.budget.bytes) == 0 ||
        r_u32(r, &ck->rec.budget.depth) == 0) {
        return snap_malformed(diag, __LINE__);
    }
    {
        uint32_t zero = 0u;
        if (r_u32(r, &zero) == 0 || zero != 0u) {
            return snap_malformed(diag, __LINE__);
        }
    }
    if (r_u32(r, &dep_n) == 0 || dep_n > (uint32_t)TS_MAX_DEPS) {
        return snap_malformed(diag, __LINE__);
    }
    ck->rec.dependency_count = dep_n;
    for (i = 0u; i < dep_n; ++i) {
        uint32_t zero = 0u;
        if (r_str(r, ck->dep_ids[i], sizeof(ck->dep_ids[i]),
                  LVMPS_TYPE_ID_MAX) == 0 ||
            r_u64(r, &ck->deps[i].checker_id_hash) == 0 ||
            r_u32(r, &ck->deps[i].min_version) == 0 ||
            r_u32(r, &zero) == 0 || zero != 0u) {
            return snap_malformed(diag, __LINE__);
        }
        ck->deps[i].checker_id = ck->dep_ids[i];
        ck->deps[i].reserved = 0u;
    }
    ck->path_class = ck->rec.path_class;
    ck->rooted = 1u;
    ck->rec.struct_size = (uint32_t)sizeof(ck->rec);
    ck->rec.origin = ck->origin;
    ck->rec.flags = ck->flags;
    ck->rec.checker_id = ck->checker_id;
    ck->rec.budget.reserved = 0u;
    ck->rec.deps = dep_n > 0u ? ck->deps : NULL;
    ck->rec.reserved2 = 0u;
    ck->rec.reserved = 0u;
    return LV_OK;
}

static lv_err snap_parse_type(snap_r *r, ts_type_slot *t,
                              ts_snap_binding *sb, lv_diag *diag)
{
    uint32_t model_len = 0u;
    uint32_t i;
    uint32_t n = 0u;

    memset(t, 0, sizeof(*t));
    memset(sb, 0, sizeof(*sb));
    if (r_u32(r, &t->origin) == 0 || r_u32(r, &t->flags) == 0 ||
        r_u32(r, &n) == 0) {
        return snap_malformed(diag, __LINE__);
    }
    if (n != (uint32_t)LV_TYPE_STATUS_REGISTERED &&
        n != (uint32_t)LV_TYPE_STATUS_SUPERSEDED) {
        return snap_malformed(diag, __LINE__);
    }
    t->rec.status = n;
    if (r_u32(r, &t->handle_type_tag) == 0 ||
        r_u64(r, &t->type_id) == 0 || r_u64(r, &t->type_version) == 0 ||
        r_u64(r, &t->content_hash) == 0 ||
        r_str(r, t->name, sizeof(t->name), LVMPS_TYPE_NAME_MAX) == 0 ||
        r_u32(r, &t->rec.model.format) == 0 ||
        r_u32(r, &t->rec.model.encoding_version) == 0 ||
        r_u32(r, &model_len) == 0) {
        return snap_malformed(diag, __LINE__);
    }
    if (model_len == 0u || model_len > (uint32_t)LVMPS_TYPE_MODEL_BUDGET_BYTES ||
        (size_t)model_len > r->len - r->off) {
        return snap_malformed(diag, __LINE__);
    }
    t->model_bytes = (uint8_t *)malloc(model_len);
    if (t->model_bytes == NULL) {
        return snap_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, 0u,
                         LVMPS_DETAIL_SNAPSHOT_CAPACITY, __LINE__);
    }
    t->model_len = model_len;
    if (r_bytes(r, t->model_bytes, model_len) == 0 ||
        r_u64(r, &t->rec.model.content_hash) == 0) {
        return snap_malformed(diag, __LINE__);
    }
    if (r_str_list(r, t->abs_items, t->abs_ptrs,
                   &t->rec.scope.abstraction_count) == 0 ||
        r_str_list(r, t->res_items, t->res_ptrs,
                   &t->rec.scope.residual_count) == 0 ||
        r_str_list(r, t->obl_items, t->obl_ptrs,
                   &t->rec.scope.obligation_count) == 0 ||
        r_str(r, t->summary, sizeof(t->summary),
              LVMPS_TYPE_TEXT_MAX) == 0 ||
        r_str(r, t->residual_note, sizeof(t->residual_note),
              LVMPS_TYPE_TEXT_MAX) == 0) {
        return snap_malformed(diag, __LINE__);
    }
    /* checker binding */
    {
        uint32_t zero = 0u;
        if (r_str(r, sb->checker_id, sizeof(sb->checker_id),
                  LVMPS_TYPE_ID_MAX) == 0 ||
            r_u64(r, &sb->checker_id_hash) == 0 ||
            r_u32(r, &sb->checker_version) == 0 ||
            r_u32(r, &sb->path_class) == 0 ||
            r_u64(r, &sb->content_hash) == 0 ||
            r_u64(r, &sb->budget.steps) == 0 ||
            r_u64(r, &sb->budget.bytes) == 0 ||
            r_u32(r, &sb->budget.depth) == 0 ||
            r_u32(r, &zero) == 0 || zero != 0u ||
            r_u32(r, &sb->dep_count) == 0 ||
            sb->dep_count > (uint32_t)TS_MAX_DEPS) {
            return snap_malformed(diag, __LINE__);
        }
        for (i = 0u; i < sb->dep_count; ++i) {
            if (r_str(r, sb->dep_ids[i], sizeof(sb->dep_ids[i]),
                      LVMPS_TYPE_ID_MAX) == 0 ||
                r_u64(r, &sb->deps[i].checker_id_hash) == 0 ||
                r_u32(r, &sb->deps[i].min_version) == 0 ||
                r_u32(r, &zero) == 0 || zero != 0u) {
                return snap_malformed(diag, __LINE__);
            }
            sb->deps[i].checker_id = sb->dep_ids[i];
            sb->deps[i].reserved = 0u;
        }
        if (r_u32(r, &sb->flags) == 0) {
            return snap_malformed(diag, __LINE__);
        }
    }
    if (r_str_list(r, t->ctor_items, t->ctor_ptrs,
                   &t->comp.constructor_count) == 0 ||
        r_str_list(r, t->fld_items, t->fld_ptrs,
                   &t->comp.field_count) == 0 ||
        r_str_list(r, t->proto_items, t->proto_ptrs,
                   &t->comp.protocol_count) == 0 ||
        r_str_list(r, t->eff_items, t->eff_ptrs,
                   &t->comp.effect_spec_count) == 0 ||
        r_u32(r, &t->member_count) == 0 ||
        t->member_count > (uint32_t)TS_MAX_MEMBERS) {
        return snap_malformed(diag, __LINE__);
    }
    for (i = 0u; i < t->member_count; ++i) {
        lv_type_ref *m = &t->members[i];
        if (r_u64(r, &m->type_id) == 0 ||
            r_u64(r, &m->type_version) == 0 ||
            r_u32(r, &m->role) == 0 || r_u32(r, &m->flags) == 0) {
            return snap_malformed(diag, __LINE__);
        }
    }
    /* ownership M1 */
    if (r_u32(r, &t->own.dimensions) == 0 ||
        r_u32(r, &t->own.flags) == 0 ||
        r_str(r, t->default_owner, sizeof(t->default_owner),
              LVMPS_TYPE_TEXT_MAX) == 0 ||
        r_str_list(r, t->tr_items, t->tr_ptrs,
                   &t->own.transfer_rule_count) == 0 ||
        r_str_list(r, t->end_items, t->end_ptrs,
                   &t->own.end_action_count) == 0 ||
        r_str_list(r, t->ob_items, t->ob_ptrs,
                   &t->own.obligation_count) == 0 ||
        r_str_list(r, t->dr_items, t->dr_ptrs,
                   &t->own.derivation_rule_count) == 0) {
        return snap_malformed(diag, __LINE__);
    }
    /* ownership M2 extension (always encoded) */
    if (r_u32(r, &t->dim_decl_count) == 0 ||
        t->dim_decl_count > TS_MAX_DIMS) {
        return snap_malformed(diag, __LINE__);
    }
    for (i = 0u; i < t->dim_decl_count; ++i) {
        if (r_u32(r, &t->dim_decls[i].dimension) == 0 ||
            r_u32(r, &t->dim_decls[i].flags) == 0 ||
            r_str(r, t->dim_holder[i], sizeof(t->dim_holder[i]),
                  LVMPS_TYPE_TEXT_MAX) == 0 ||
            r_str(r, t->dim_rule[i], sizeof(t->dim_rule[i]),
                  LVMPS_TYPE_TEXT_MAX) == 0) {
            return snap_malformed(diag, __LINE__);
        }
    }
    if (r_u32(r, &t->action_rule_count) == 0 ||
        t->action_rule_count > TS_MAX_ACTIONS) {
        return snap_malformed(diag, __LINE__);
    }
    for (i = 0u; i < t->action_rule_count; ++i) {
        if (r_str(r, t->action_names[i], sizeof(t->action_names[i]),
                  LVMPS_TYPE_ITEM_MAX) == 0 ||
            r_u32(r, &t->action_rules[i].dimension_mask) == 0 ||
            r_u32(r, &t->action_rules[i].flags) == 0) {
            return snap_malformed(diag, __LINE__);
        }
    }
    if (r_str(r, t->effect_attr, sizeof(t->effect_attr),
              LVMPS_TYPE_TEXT_MAX) == 0) {
        return snap_malformed(diag, __LINE__);
    }
    t->has_effect_attr = t->effect_attr[0] != '\0' ? 1u : 0u;
    return LV_OK;
}

/* ---------------------------------------------------- per-record checks */

static lv_err snap_check_checker_self(ts_checker_slot *ck, lv_diag *diag)
{
    if (ck->origin != (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT &&
        ck->origin != (uint32_t)LV_TYPE_ORIGIN_USER) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
    }
    if ((ck->flags & ~(uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT) != 0u ||
        ck->path_class != (uint32_t)LV_CHECKER_FAST ||
        ck->rec.checker_id_hash !=
            lvmps_fnv1a64(ck->checker_id, strlen(ck->checker_id)) ||
        ck->rec.budget.steps == 0u || ck->rec.budget.bytes == 0u ||
        ck->rec.budget.depth == 0u || ck->rec.content_hash == 0u) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
    }
    if (ck->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
        const lv_base_type_entry *cat = ts_base_catalog_find(ck->rec.type_id);
        const lvmps_base_root_entry *br = ts_base_root_find(ck->rec.type_id);
        if (cat == NULL || br == NULL || ck->rec.type_version != 1u ||
            ck->flags != (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT ||
            !snap_str_eq(ck->checker_id, br->checker_id) ||
            ck->rec.dependency_count != 0u) {
            return snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             0u, LVMPS_DETAIL_SNAPSHOT_BASE, __LINE__);
        }
    } else {
        uint32_t i;
        uint32_t j;
        if (ck->flags != 0u) {
            return snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             0u, LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
        }
        if (LVMPS_BASE_TYPE_IS_BASE(ck->rec.type_id) ||
            ts_base_catalog_find(ck->rec.type_id) != NULL ||
            ts_is_base_checker_id(ck->checker_id)) {
            return snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             0u, LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
        }
        if (ck->rec.dependency_count == 0u) {
            return snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             0u, LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
        }
        for (i = 0u; i < ck->rec.dependency_count; ++i) {
            const lv_checker_dep *d = &ck->deps[i];
            if (!ts_str_ok(d->checker_id) ||
                d->checker_id_hash !=
                    lvmps_fnv1a64(d->checker_id, strlen(d->checker_id))) {
                return snap_fail(diag, LV_E_TYPE_MISMATCH,
                                 LV_REASON_TYPE_MISMATCH, 0u,
                                 LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
            }
            if (strcmp(d->checker_id, ck->checker_id) == 0) {
                return snap_fail(diag, LV_E_OUT_OF_SCOPE,
                                 LV_REASON_OUT_OF_SCOPE, 0u,
                                 LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
            }
            for (j = 0u; j < i; ++j) {
                if (strcmp(ck->deps[j].checker_id, d->checker_id) == 0) {
                    return snap_fail(diag, LV_E_TYPE_MISMATCH,
                                     LV_REASON_TYPE_MISMATCH, 0u,
                                     LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
                }
            }
        }
    }
    return LV_OK;
}

static lv_err snap_check_type_self(ts_type_slot *t, const ts_snap_binding *sb,
                                   lv_diag *diag)
{
    lv_model_scope scope;
    lv_type_composition comp;
    lv_type_ownership own;
    lv_err err;

    if (t->origin != (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT &&
        t->origin != (uint32_t)LV_TYPE_ORIGIN_USER) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
    }
    if (t->type_id == 0u || t->type_version == 0u ||
        t->handle_type_tag == 0u) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
    }
    if ((t->flags & ~(uint32_t)LV_TYPE_FLAG_BASE_ROOT) != 0u) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
    }
    if (t->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
        const lv_base_type_entry *cat = ts_base_catalog_find(t->type_id);
        const lvmps_base_root_entry *br = ts_base_root_find(t->type_id);
        if (cat == NULL || br == NULL || t->type_version != 1u ||
            t->flags != (uint32_t)LV_TYPE_FLAG_BASE_ROOT ||
            t->handle_type_tag != cat->handle_type_tag ||
            !snap_str_eq(t->name, cat->name) ||
            sb->flags != (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT ||
            sb->checker_version != 1u ||
            !snap_str_eq(sb->checker_id, br->checker_id) ||
            sb->dep_count != 0u) {
            return snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             0u, LVMPS_DETAIL_SNAPSHOT_BASE, __LINE__);
        }
    } else {
        if (t->flags != 0u) {
            return snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             0u, LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
        }
        if (LVMPS_BASE_TYPE_IS_BASE(t->type_id) ||
            ts_base_catalog_find(t->type_id) != NULL) {
            return snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             0u, LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
        }
        if (t->handle_type_tag < 0x2000u ||
            LVMPS_BASE_TYPE_IS_BASE(t->handle_type_tag)) {
            return snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             0u, LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
        }
        if (ts_is_base_name(t->name) ||
            ts_is_base_checker_id(sb->checker_id) ||
            sb->flags != 0u) {
            return snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             0u, LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
        }
    }
    if (sb->path_class != (uint32_t)LV_CHECKER_FAST ||
        sb->checker_version == 0u || sb->checker_id_hash == 0u ||
        sb->content_hash == 0u || sb->budget.steps == 0u ||
        sb->budget.bytes == 0u || sb->budget.depth == 0u ||
        sb->checker_id[0] == '\0') {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
    }
    if (t->rec.model.format != LVMPS_CIC_MODEL_FORMAT_CANON_V1 ||
        t->rec.model.encoding_version != LVMPS_CIC_MODEL_ENCODING_V1 ||
        t->model_len == 0u || t->model_bytes == NULL) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
    }
    if (t->rec.model.content_hash == 0u ||
        t->rec.model.content_hash !=
            lvmps_fnv1a64(t->model_bytes, (size_t)t->model_len)) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
    }
    memset(&scope, 0, sizeof(scope));
    scope.abstractions = (const char *const *)t->abs_ptrs;
    scope.abstraction_count = t->rec.scope.abstraction_count;
    scope.residuals = (const char *const *)t->res_ptrs;
    scope.residual_count = t->rec.scope.residual_count;
    scope.obligations = (const char *const *)t->obl_ptrs;
    scope.obligation_count = t->rec.scope.obligation_count;
    scope.summary = t->summary;
    scope.residual_note = t->residual_note;
    memset(&comp, 0, sizeof(comp));
    comp.constructors = (const char *const *)t->ctor_ptrs;
    comp.constructor_count = t->comp.constructor_count;
    comp.fields = (const char *const *)t->fld_ptrs;
    comp.field_count = t->comp.field_count;
    comp.protocols = (const char *const *)t->proto_ptrs;
    comp.protocol_count = t->comp.protocol_count;
    comp.effect_specs = (const char *const *)t->eff_ptrs;
    comp.effect_spec_count = t->comp.effect_spec_count;
    comp.members = t->members;
    comp.member_count = t->member_count;
    memset(&own, 0, sizeof(own));
    own.dimensions = t->own.dimensions;
    own.flags = t->own.flags;
    own.default_owner = t->default_owner;
    own.transfer_rules = (const char *const *)t->tr_ptrs;
    own.transfer_rule_count = t->own.transfer_rule_count;
    own.end_actions = (const char *const *)t->end_ptrs;
    own.end_action_count = t->own.end_action_count;
    own.obligations = (const char *const *)t->ob_ptrs;
    own.obligation_count = t->own.obligation_count;
    own.derivation_rules = (const char *const *)t->dr_ptrs;
    own.derivation_rule_count = t->own.derivation_rule_count;
    own.dim_decls = t->dim_decl_count > 0u ? t->dim_decls : NULL;
    own.dim_decl_count = t->dim_decl_count;
    own.action_rules = t->action_rule_count > 0u ? t->action_rules : NULL;
    own.action_rule_count = t->action_rule_count;
    own.effect_attribution_rules =
        t->has_effect_attr != 0u ? t->effect_attr : NULL;

    err = ts_validate_scope(&scope, diag);
    if (err == LV_OK) {
        err = ts_validate_composition(&comp, diag);
    }
    if (err == LV_OK) {
        err = ts_validate_ownership(&own, diag);
    }
    if (err != LV_OK) {
        lv_reason rsn = diag != NULL ? diag->reason : LV_REASON_TYPE_MISMATCH;
        if (err == LV_E_TYPE_MISMATCH &&
            (rsn == LV_REASON_MISSING_COVERAGE ||
             rsn == LV_REASON_TYPE_MISMATCH)) {
            return snap_fail(diag, LV_E_TYPE_MISMATCH, rsn, 0u,
                             LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
        }
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
    }
    if (t->origin == (uint32_t)LV_TYPE_ORIGIN_USER &&
        t->member_count == 0u) {
        return snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                         0u, LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
    }
    return LV_OK;
}

/* ------------------------------------------------------- index helpers */

static int snap_find_ck(const ts_checker_slot *ck, uint32_t n,
                        const char *id, uint32_t ver, uint32_t *out)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (ck[i].rec.checker_version == ver &&
            strcmp(ck[i].checker_id, id) == 0) {
            *out = i;
            return 1;
        }
    }
    return 0;
}

static int snap_find_ck_best(const ts_checker_slot *ck, uint32_t n,
                             const char *id, uint32_t min_ver, uint32_t *out)
{
    uint32_t i;
    uint32_t best = 0u;
    int have = 0;
    for (i = 0u; i < n; ++i) {
        if (strcmp(ck[i].checker_id, id) != 0 ||
            ck[i].rec.checker_version < min_ver) {
            continue;
        }
        if (!have || ck[i].rec.checker_version > ck[best].rec.checker_version) {
            best = i;
            have = 1;
        }
    }
    if (!have) {
        return 0;
    }
    *out = best;
    return 1;
}

static int snap_find_ty(const ts_type_slot *ty, uint32_t n, uint64_t id,
                        uint64_t ver, uint32_t *out)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (ty[i].type_id == id && ty[i].type_version == ver) {
            *out = i;
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------- import validation body */

typedef struct ts_snap_plan {
    uint32_t appended[TS_MAX_TYPES];
    uint32_t appended_count;
    uint32_t matched_count;
    uint32_t status_updates;
    uint32_t new_current;
    uint32_t unchanged_current;
    uint32_t update_snapshot_idx[TS_MAX_TYPES];
    uint32_t update_count;
} ts_snap_plan;

/* Validate merged registry state under lock: checker/root/closure/composition
 * checks and the append-only merge plan. */
static lv_err snap_plan_locked(ts_state *state, ts_type_slot *ty,
                               ts_snap_binding *sb, uint32_t ty_n,
                               ts_checker_slot *ck, uint32_t ck_n,
                               ts_snap_plan *plan, lv_diag *diag)
{
    uint32_t i;
    uint32_t *ck_root = NULL;
    uint32_t *ck_depth = NULL;
    uint8_t *ck_state = NULL;
    uint32_t *ty_depth = NULL;
    uint8_t *ty_state = NULL;
    lv_err err = LV_OK;
    int sealed = atomic_load_explicit(&state->sealed, memory_order_acquire) != 0u;

    memset(plan, 0, sizeof(*plan));
    ck_root = (uint32_t *)calloc(ck_n == 0u ? 1u : ck_n, sizeof(uint32_t));
    ck_depth = (uint32_t *)calloc(ck_n == 0u ? 1u : ck_n, sizeof(uint32_t));
    ck_state = (uint8_t *)calloc(ck_n == 0u ? 1u : ck_n, sizeof(uint8_t));
    ty_depth = (uint32_t *)calloc(ty_n == 0u ? 1u : ty_n, sizeof(uint32_t));
    ty_state = (uint8_t *)calloc(ty_n == 0u ? 1u : ty_n, sizeof(uint8_t));
    if (ck_root == NULL || ck_depth == NULL || ck_state == NULL ||
        ty_depth == NULL || ty_state == NULL) {
        err = snap_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, 0u,
                        LVMPS_DETAIL_SNAPSHOT_CAPACITY, __LINE__);
        goto done;
    }

    /* 1. Phase: user records require a sealed registry. */
    for (i = 0u; i < ck_n; ++i) {
        if (ck[i].origin == (uint32_t)LV_TYPE_ORIGIN_USER && !sealed) {
            err = snap_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                            LVMPS_DETAIL_SNAPSHOT_PHASE, __LINE__);
            goto done;
        }
    }
    for (i = 0u; i < ty_n; ++i) {
        if (ty[i].origin == (uint32_t)LV_TYPE_ORIGIN_USER && !sealed) {
            err = snap_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                            LVMPS_DETAIL_SNAPSHOT_PHASE, __LINE__);
            goto done;
        }
    }

    /* 1b. M3 retirement tombstones: a snapshot can never resurrect a retired
     * (type_id, type_version) or (checker_id, version), even if the record is
     * still retained in the registry for audit. */
    for (i = 0u; i < ck_n; ++i) {
        if (ts_checker_is_retired_locked(state, ck[i].checker_id,
                                         ck[i].rec.checker_version)) {
            err = snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            0u, LVMPS_DETAIL_RETIRE_RETIRED, __LINE__);
            goto done;
        }
    }
    for (i = 0u; i < ty_n; ++i) {
        if (ts_type_is_retired_locked(state, ty[i].type_id,
                                      ty[i].type_version)) {
            err = snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            0u, LVMPS_DETAIL_RETIRE_RETIRED, __LINE__);
            goto done;
        }
    }

    /* 2. Checker matching against the registry (never created from bytes). */
    for (i = 0u; i < ck_n; ++i) {
        ts_checker_slot *cs =
            ts_find_checker_exact_locked(state, ck[i].checker_id,
                                         ck[i].rec.checker_version);
        if (ck[i].origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
            if (cs == NULL) {
                err = snap_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                0u, LVMPS_DETAIL_SNAPSHOT_BASE, __LINE__);
                goto done;
            }
            if (!snap_ck_meta_same(&ck[i], cs)) {
                err = snap_fail(diag, LV_E_OUT_OF_SCOPE,
                                LV_REASON_OUT_OF_SCOPE, 0u,
                                LVMPS_DETAIL_SNAPSHOT_BASE, __LINE__);
                goto done;
            }
        } else if (cs == NULL) {
            err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_MISSING_COVERAGE, 0u,
                            LVMPS_DETAIL_SNAPSHOT_CHECKER, __LINE__);
            goto done;
        } else if (!snap_ck_meta_same(&ck[i], cs)) {
            err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, 0u,
                            LVMPS_DETAIL_SNAPSHOT_CHECKER, __LINE__);
            goto done;
        }
    }

    /* 3. Base type records must match the installed kernel root exactly. */
    for (i = 0u; i < ty_n; ++i) {
        ts_type_slot *reg;
        if (ty[i].origin != (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
            continue;
        }
        reg = ts_find_type_locked(state, ty[i].type_id, ty[i].type_version);
        if (reg == NULL) {
            err = snap_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                            LVMPS_DETAIL_SNAPSHOT_BASE, __LINE__);
            goto done;
        }
        if (!snap_type_fields_same(&ty[i], &sb[i], reg)) {
            err = snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            0u, LVMPS_DETAIL_SNAPSHOT_BASE, __LINE__);
            goto done;
        }
    }

    /* 4. Checker closure/root over the snapshot checker set. */
    for (i = 0u; i < ck_n; ++i) {
        if (ck[i].origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
            ck_root[i] = i;
            ck_depth[i] = 0u;
            ck_state[i] = 2u;
            continue;
        }
        if (ck_state[i] == 2u) {
            continue;
        }
        /* Iterative DFS to detect cycles and compute the common root. */
        {
            uint32_t dep_pos[TS_MAX_TYPES];
            uint32_t frames[TS_MAX_TYPES];
            uint32_t fsp = 0u;
            memset(dep_pos, 0, sizeof(dep_pos));
            frames[fsp++] = i;
            ck_state[i] = 1u;
            while (fsp > 0u) {
                uint32_t node = frames[fsp - 1u];
                if (dep_pos[node] < ck[node].rec.dependency_count) {
                    const lv_checker_dep *d = &ck[node].deps[dep_pos[node]];
                    uint32_t dep_i = 0u;
                    dep_pos[node] += 1u;
                    if (snap_find_ck_best(ck, ck_n, d->checker_id,
                                          d->min_version, &dep_i) == 0) {
                        err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                        LV_REASON_MISSING_COVERAGE, 0u,
                                        LVMPS_DETAIL_SNAPSHOT_CLOSURE,
                                        __LINE__);
                        goto done;
                    }
                    if (dep_i == node) {
                        err = snap_fail(diag, LV_E_OUT_OF_SCOPE,
                                        LV_REASON_OUT_OF_SCOPE, 0u,
                                        LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
                        goto done;
                    }
                    if (ck_state[dep_i] == 1u) {
                        err = snap_fail(diag, LV_E_OUT_OF_SCOPE,
                                        LV_REASON_OUT_OF_SCOPE, 0u,
                                        LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
                        goto done;
                    }
                    if (ck_state[dep_i] == 0u) {
                        ck_state[dep_i] = 1u;
                        frames[fsp++] = dep_i;
                    }
                    continue;
                }
                /* node finished */
                ck_state[node] = 2u;
                frames[--fsp] = 0u;
                if (ck[node].origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
                    ck_root[node] = node;
                    ck_depth[node] = 0u;
                } else {
                    uint32_t d2;
                    uint32_t r_node = 0u;
                    int r_have = 0;
                    for (d2 = 0u; d2 < ck[node].rec.dependency_count; ++d2) {
                        uint32_t dep_i = 0u;
                        (void)snap_find_ck_best(ck, ck_n,
                                                ck[node].deps[d2].checker_id,
                                                ck[node].deps[d2].min_version,
                                                &dep_i);
                        if (!r_have) {
                            r_node = ck_root[dep_i];
                            r_have = 1;
                        } else if (r_node != ck_root[dep_i]) {
                            err = snap_fail(diag, LV_E_OUT_OF_SCOPE,
                                            LV_REASON_OUT_OF_SCOPE, 0u,
                                            LVMPS_DETAIL_SNAPSHOT_ROOT,
                                            __LINE__);
                            goto done;
                        }
                    }
                    if (!r_have) {
                        err = snap_fail(diag, LV_E_OUT_OF_SCOPE,
                                        LV_REASON_OUT_OF_SCOPE, 0u,
                                        LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
                        goto done;
                    }
                    ck_root[node] = r_node;
                    ck_depth[node] = 1u;
                }
            }
        }
    }
    /* Every checker's root base type must be present in the snapshot types. */
    for (i = 0u; i < ck_n; ++i) {
        uint32_t r = ck_root[i];
        uint32_t dummy = 0u;
        if (snap_find_ty(ty, ty_n, ck[r].rec.type_id,
                         ck[r].rec.type_version, &dummy) == 0) {
            err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_MISSING_COVERAGE, 0u,
                            LVMPS_DETAIL_SNAPSHOT_CLOSURE, __LINE__);
            goto done;
        }
    }

    /* 5. Type closure, composition, roots and binding correspondence. */
    for (i = 0u; i < ty_n; ++i) {
        uint32_t ck_i = 0u;
        if (snap_find_ck(ck, ck_n, sb[i].checker_id, sb[i].checker_version,
                         &ck_i) == 0) {
            err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_MISSING_COVERAGE, 0u,
                            LVMPS_DETAIL_SNAPSHOT_CLOSURE, __LINE__);
            goto done;
        }
        if (!snap_binding_eq_ck(&sb[i], &ck[ck_i])) {
            err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, 0u,
                            LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
            goto done;
        }
        if ((ty[i].origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) !=
            (ck[ck_i].origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT)) {
            err = snap_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            0u, LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
            goto done;
        }
    }
    /* Member chain DFS with cycle detection and reach sets. */
    {
        uint8_t reached[TS_MAX_TYPES][TS_MAX_TYPES];
        memset(reached, 0, sizeof(reached));
        for (i = 0u; i < ty_n; ++i) {
            uint32_t frames[TS_MAX_TYPES];
            uint32_t fsp = 0u;
            if (ty_state[i] == 2u) {
                continue;
            }
            frames[fsp++] = i;
            ty_state[i] = 1u;
            while (fsp > 0u) {
                uint32_t node = frames[fsp - 1u];
                uint32_t mpos = ty_depth[node];
                if (mpos < ty[node].member_count) {
                    lv_type_ref *m = &ty[node].members[mpos];
                    uint32_t mi = 0u;
                    ty_depth[node] += 1u;
                    if (snap_find_ty(ty, ty_n, m->type_id, m->type_version,
                                     &mi) == 0) {
                        err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                        LV_REASON_MISSING_COVERAGE, 0u,
                                        LVMPS_DETAIL_SNAPSHOT_CLOSURE,
                                        __LINE__);
                        goto done;
                    }
                    if (m->type_id == ty[node].type_id) {
                        err = snap_fail(diag, LV_E_OUT_OF_SCOPE,
                                        LV_REASON_OUT_OF_SCOPE, 0u,
                                        LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
                        goto done;
                    }
                    if (ty_state[mi] == 1u) {
                        err = snap_fail(diag, LV_E_OUT_OF_SCOPE,
                                        LV_REASON_OUT_OF_SCOPE, 0u,
                                        LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
                        goto done;
                    }
                    if (ty_state[mi] == 0u) {
                        ty_state[mi] = 1u;
                        frames[fsp++] = mi;
                    }
                    continue;
                }
                ty_state[node] = 2u;
                frames[--fsp] = 0u;
                {
                    uint32_t m;
                    uint32_t maxd = 0u;
                    for (m = 0u; m < ty[node].member_count; ++m) {
                        uint32_t mi = 0u;
                        (void)snap_find_ty(ty, ty_n, ty[node].members[m].type_id,
                                           ty[node].members[m].type_version,
                                           &mi);
                        reached[node][mi] = 1u;
                        {
                            uint32_t k;
                            for (k = 0u; k < ty_n; ++k) {
                                if (reached[mi][k] != 0u) {
                                    reached[node][k] = 1u;
                                }
                            }
                        }
                        if (ty[mi].depth > maxd) {
                            maxd = ty[mi].depth;
                        }
                    }
                    ty[node].depth =
                        ty[node].origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT
                            ? 0u
                            : maxd + 1u;
                }
            }
        }
        /* Root/correspondence checks using reachable sets. */
        for (i = 0u; i < ty_n; ++i) {
            uint32_t ck_i = 0u;
            uint32_t root_i;
            uint32_t r;
            uint32_t dep_i;
            if (ty[i].origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
                continue;
            }
            (void)snap_find_ck(ck, ck_n, sb[i].checker_id,
                               sb[i].checker_version, &ck_i);
            root_i = ck_root[ck_i];
            {
                uint32_t rt = 0u;
                if (snap_find_ty(ty, ty_n, ck[root_i].rec.type_id,
                                 ck[root_i].rec.type_version, &rt) == 0 ||
                    reached[i][rt] == 0u) {
                    err = snap_fail(diag, LV_E_OUT_OF_SCOPE,
                                    LV_REASON_OUT_OF_SCOPE, 0u,
                                    LVMPS_DETAIL_SNAPSHOT_ROOT, __LINE__);
                    goto done;
                }
            }
            r = ck_i;
            for (dep_i = 0u; dep_i < ck[r].rec.dependency_count; ++dep_i) {
                const lv_checker_dep *d = &ck[r].deps[dep_i];
                uint32_t dep_ck = 0u;
                uint32_t dep_ty = 0u;
                if (snap_find_ck_best(ck, ck_n, d->checker_id,
                                      d->min_version, &dep_ck) == 0) {
                    err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_MISSING_COVERAGE, 0u,
                                    LVMPS_DETAIL_SNAPSHOT_CLOSURE, __LINE__);
                    goto done;
                }
                if (snap_find_ty(ty, ty_n, ck[dep_ck].rec.type_id,
                                 ck[dep_ck].rec.type_version, &dep_ty) == 0 ||
                    reached[i][dep_ty] == 0u) {
                    err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH, 0u,
                                    LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
                    goto done;
                }
            }
        }
    }

    /* 6. Binding to registry checker, content hash, tag uniqueness. */
    for (i = 0u; i < ty_n; ++i) {
        uint32_t ck_i = 0u;
        uint32_t reg_ck = 0u;
        uint32_t r = 0u;
        ts_checker_slot *cs;
        lv_type_registration reg;
        lv_checker_binding b;
        uint64_t expect;
        (void)snap_find_ck(ck, ck_n, sb[i].checker_id, sb[i].checker_version,
                           &ck_i);
        r = ck_root[ck_i];
        /* Find the registered checker slot (validated equal above). */
        for (reg_ck = 0u; reg_ck < (uint32_t)TS_MAX_CHECKERS; ++reg_ck) {
            ts_checker_slot *cand = &state->checkers[reg_ck];
            if (atomic_load_explicit(&cand->used, memory_order_acquire) != 0u &&
                cand->rec.checker_version == sb[i].checker_version &&
                strcmp(cand->checker_id, sb[i].checker_id) == 0) {
                break;
            }
        }
        if (reg_ck >= (uint32_t)TS_MAX_CHECKERS) {
            err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_MISSING_COVERAGE, 0u,
                            LVMPS_DETAIL_SNAPSHOT_CHECKER, __LINE__);
            goto done;
        }
        cs = &state->checkers[reg_ck];
        snap_binding_to_public(&sb[i], &b);
        snap_type_to_reg(&ty[i], &sb[i], &reg);
        expect = ts_type_content_hash(&reg, cs, &b);
        if (expect != ty[i].content_hash) {
            err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, 0u,
                            LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
            goto done;
        }
        /* Tag uniqueness across snapshot + registry. */
        {
            uint32_t k;
            for (k = 0u; k < (uint32_t)TS_MAX_TYPES; ++k) {
                ts_type_slot *other = &state->types[k];
                if (atomic_load_explicit(&other->used,
                                         memory_order_acquire) != 0u &&
                    other->handle_type_tag == ty[i].handle_type_tag &&
                    other->type_id != ty[i].type_id) {
                    err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH, 0u,
                                    LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
                    goto done;
                }
            }
            for (k = 0u; k < i; ++k) {
                if (ty[k].handle_type_tag == ty[i].handle_type_tag &&
                    ty[k].type_id != ty[i].type_id) {
                    err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH, 0u,
                                    LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
                    goto done;
                }
            }
        }
        /* Prepare scratch metadata for later view compilation. */
        ty[i].checker_index = reg_ck;
        ty[i].root_type_id = ck[r].rec.type_id;
        ty[i].root_type_version = ck[r].rec.type_version;
        ty[i].root_checker_id_hash = ck[r].rec.checker_id_hash;
        ty[i].root_checker_version = ck[r].rec.checker_version;
    }

    /* 7. Merge conflict + current-version planning (append-only, no
     * regression, no reactivation). */
    {
        uint64_t seen_ids[TS_MAX_TYPES];
        uint32_t seen_n = 0u;
        for (i = 0u; i < ty_n; ++i) {
            ts_type_slot *existing =
                ts_find_type_locked(state, ty[i].type_id, ty[i].type_version);
            if (existing != NULL) {
                if (existing->content_hash != ty[i].content_hash) {
                    err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_VERSION_MISMATCH, 0u,
                                    LVMPS_DETAIL_SNAPSHOT_CONFLICT, __LINE__);
                    goto done;
                }
                plan->matched_count += 1u;
            } else {
                if (plan->appended_count >= (uint32_t)TS_MAX_TYPES) {
                    err = snap_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                    0u, LVMPS_DETAIL_SNAPSHOT_CAPACITY,
                                    __LINE__);
                    goto done;
                }
                plan->appended[plan->appended_count++] = i;
            }
        }
        /* Per distinct type_id in the snapshot: exactly one current. */
        for (i = 0u; i < ty_n; ++i) {
            uint32_t j2;
            uint64_t S = 0u;
            uint64_t R = 0u;
            uint32_t current_count = 0u;
            uint32_t snap_r_idx = 0u;
            int snap_has_r = 0;
            int reg_has_S = 0;
            for (j2 = 0u; j2 < seen_n; ++j2) {
                if (seen_ids[j2] == ty[i].type_id) {
                    break;
                }
            }
            if (j2 < seen_n) {
                continue;
            }
            seen_ids[seen_n++] = ty[i].type_id;
            /* snapshot current S and current count */
            for (j2 = 0u; j2 < ty_n; ++j2) {
                if (ty[j2].type_id != ty[i].type_id) {
                    continue;
                }
                if (ty[j2].rec.status == (uint32_t)LV_TYPE_STATUS_REGISTERED) {
                    S = ty[j2].type_version;
                    current_count += 1u;
                }
            }
            if (current_count != 1u) {
                err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH, 0u,
                                LVMPS_DETAIL_SNAPSHOT_MALFORMED, __LINE__);
                goto done;
            }
            /* registry current R */
            {
                uint32_t k;
                for (k = 0u; k < (uint32_t)TS_MAX_TYPES; ++k) {
                    ts_type_slot *cand = &state->types[k];
                    if (atomic_load_explicit(&cand->used,
                                             memory_order_acquire) != 0u &&
                        cand->type_id == ty[i].type_id &&
                        atomic_load_explicit(&cand->status,
                                             memory_order_acquire) ==
                            (uint32_t)LV_TYPE_STATUS_REGISTERED) {
                        R = cand->type_version;
                        break;
                    }
                }
            }
            for (j2 = 0u; j2 < ty_n; ++j2) {
                if (ty[j2].type_id != ty[i].type_id) {
                    continue;
                }
                if (ty[j2].type_version == R) {
                    snap_r_idx = j2;
                    snap_has_r = 1;
                }
            }
            if (R != 0u) {
                uint32_t k;
                for (k = 0u; k < (uint32_t)TS_MAX_TYPES; ++k) {
                    ts_type_slot *cand = &state->types[k];
                    if (atomic_load_explicit(&cand->used,
                                             memory_order_acquire) != 0u &&
                        cand->type_id == ty[i].type_id &&
                        cand->type_version == S) {
                        reg_has_S = 1;
                        break;
                    }
                }
            }
            if (R == 0u) {
                plan->new_current += 1u;
            } else if (S == R) {
                plan->unchanged_current += 1u;
            } else if (snap_has_r &&
                       ty[snap_r_idx].rec.status ==
                           (uint32_t)LV_TYPE_STATUS_SUPERSEDED &&
                       !reg_has_S) {
                plan->new_current += 1u;
                plan->status_updates += 1u;
                if (plan->update_count >= (uint32_t)TS_MAX_TYPES) {
                    err = snap_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                    0u, LVMPS_DETAIL_SNAPSHOT_CAPACITY,
                                    __LINE__);
                    goto done;
                }
                plan->update_snapshot_idx[plan->update_count++] = snap_r_idx;
            } else if (snap_has_r) {
                err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_VERSION_MISMATCH, 0u,
                                LVMPS_DETAIL_SNAPSHOT_CONFLICT, __LINE__);
                goto done;
            } else {
                /* R not in snapshot: keep R, snapshot versions stay/append
                 * SUPERSEDED (an existing non-current S is never reactivated). */
            }
        }
        if (plan->appended_count + plan->matched_count != ty_n) {
            err = snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            0u, LVMPS_DETAIL_SNAPSHOT_MALFORMED, __LINE__);
            goto done;
        }
    }

    /* 8. Capacity for types + views (one new view per appended type). */
    {
        uint32_t free_types = 0u;
        uint32_t free_views = 0u;
        for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
            if (atomic_load_explicit(&state->types[i].used,
                                     memory_order_acquire) == 0u) {
                free_types += 1u;
            }
        }
        for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
            if (atomic_load_explicit(&state->views[i].used,
                                     memory_order_acquire) == 0u) {
                free_views += 1u;
            }
        }
        if (plan->appended_count > free_types ||
            plan->appended_count > free_views) {
            err = snap_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, 0u,
                            LVMPS_DETAIL_SNAPSHOT_CAPACITY, __LINE__);
            goto done;
        }
    }

done:
    free(ck_root);
    free(ck_depth);
    free(ck_state);
    free(ty_depth);
    free(ty_state);
    return err;
}

/* ------------------------------------------------ apply + import driver */

lv_err ts_import_snapshot(void *ctx, lv_bytes_in bytes,
                          const lv_type_snapshot_import *opts,
                          lv_type_snapshot_import_result *result,
                          lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    uint8_t hdr[SNAP_HDR_BYTES];
    uint32_t checker_count;
    uint32_t type_count;
    uint32_t hflags;
    uint64_t generation;
    uint64_t payload_len;
    uint64_t payload_hash;
    uint64_t snapshot_hash;
    uint64_t calc_payload_hash;
    uint64_t calc_snapshot_hash;
    const uint8_t *payload;
    uint32_t flags = 0u;
    uint64_t expected_gen = 0u;
    uint64_t expected_hash = 0u;
    int verify_only = 0;
    uint32_t attempt;
    uint32_t i;
    lv_err err = LV_OK;

    if (!ts_state_active(state)) {
        return snap_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                         LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
    }
    if (result == NULL || (bytes.ptr == NULL && bytes.len > 0u) ||
        (result->struct_size != 0u &&
         result->struct_size != (uint32_t)sizeof(*result))) {
        return snap_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
    }
    if (opts != NULL) {
        if (opts->struct_size != (uint32_t)sizeof(*opts) ||
            (opts->flags & ~(uint32_t)LV_TYPE_SNAPSHOT_IMPORT_VERIFY_ONLY) !=
                0u ||
            opts->reserved != 0u || opts->reserved2 != 0u) {
            return snap_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                             LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
        }
        flags = opts->flags;
        expected_gen = opts->expected_generation;
        expected_hash = opts->expected_snapshot_hash;
    }
    verify_only = (flags & (uint32_t)LV_TYPE_SNAPSHOT_IMPORT_VERIFY_ONLY) != 0u;

    if (bytes.len < (size_t)SNAP_HDR_BYTES ||
        bytes.len > (size_t)SNAP_MAX_BYTES) {
        return snap_malformed(diag, __LINE__);
    }
    memcpy(hdr, bytes.ptr, SNAP_HDR_BYTES);
    if (memcmp(hdr, LVMPS_TYPE_SNAPSHOT_MAGIC, 8u) != 0) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_MAGIC, __LINE__);
    }
    if (sr_u32(hdr + 8) != (uint32_t)LVMPS_TYPE_SNAPSHOT_FORMAT_V1 ||
        sr_u32(hdr + 12) != (uint32_t)LVMPS_TYPE_SNAPSHOT_SCHEMA_V1 ||
        sr_u32(hdr + 16) != (uint32_t)LVMPS_TYPE_CONTRACT_VERSION) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_VERSION, __LINE__);
    }
    hflags = sr_u32(hdr + 20);
    generation = sr_u64(hdr + 24);
    checker_count = sr_u32(hdr + 32);
    type_count = sr_u32(hdr + 36);
    payload_len = sr_u64(hdr + 40);
    payload_hash = sr_u64(hdr + 48);
    snapshot_hash = sr_u64(hdr + 56);
    if (hflags != 0u || checker_count > SNAP_CHECKER_MAX ||
        type_count > SNAP_TYPE_MAX ||
        payload_len != (uint64_t)(bytes.len - SNAP_HDR_BYTES)) {
        return snap_malformed(diag, __LINE__);
    }
    payload = bytes.ptr + SNAP_HDR_BYTES;
    calc_payload_hash = lvmps_fnv1a64(payload, (size_t)payload_len);
    if (calc_payload_hash != payload_hash) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_HASH, __LINE__);
    }
    calc_snapshot_hash = fnv_update(UINT64_C(14695981039346656037), hdr, 56u);
    calc_snapshot_hash = fnv_update(calc_snapshot_hash, payload,
                                    (size_t)payload_len);
    if (calc_snapshot_hash != snapshot_hash) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_HASH, __LINE__);
    }
    if (expected_hash != 0u && expected_hash != snapshot_hash) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_CONFLICT, __LINE__);
    }
    if (expected_gen != 0u &&
        expected_gen !=
            atomic_load_explicit(&state->generation, memory_order_acquire)) {
        return snap_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                         0u, LVMPS_DETAIL_SNAPSHOT_CONFLICT, __LINE__);
    }

    for (attempt = 0u; attempt < (uint32_t)SNAP_ATTEMPTS; ++attempt) {
        ts_checker_slot *ck = NULL;
        ts_type_slot *ty = NULL;
        ts_snap_binding *sb = NULL;
        ts_snap_plan plan;
        ts_view_slot *vtmp = NULL;
        uint32_t ev_kind[TS_MAX_TYPES];
        uint32_t ev_version[TS_MAX_TYPES];
        uint64_t ev_digest[TS_MAX_TYPES];
        uint64_t gen_token;
        uint64_t new_gen;
        uint32_t parsed_ck = 0u;
        uint32_t parsed_ty = 0u;
        snap_r r;
        int retry = 0;

        memset(&plan, 0, sizeof(plan));
        memset(ev_kind, 0, sizeof(ev_kind));
        memset(ev_version, 0, sizeof(ev_version));
        memset(ev_digest, 0, sizeof(ev_digest));
        ck = (ts_checker_slot *)calloc(SNAP_CHECKER_MAX, sizeof(*ck));
        ty = (ts_type_slot *)calloc(SNAP_TYPE_MAX, sizeof(*ty));
        sb = (ts_snap_binding *)calloc(SNAP_TYPE_MAX, sizeof(*sb));
        if (ck == NULL || ty == NULL || sb == NULL) {
            free(ck);
            free(ty);
            free(sb);
            return snap_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, 0u,
                             LVMPS_DETAIL_SNAPSHOT_CAPACITY, __LINE__);
        }
        r.p = payload;
        r.len = (size_t)payload_len;
        r.off = 0u;
        r.fail = 0;

        /* Parse checker section. */
        {
            uint32_t n = 0u;
            if (r_u32(&r, &n) == 0 || n != checker_count) {
                err = snap_malformed(diag, __LINE__);
                goto loop_cleanup;
            }
            for (i = 0u; i < n; ++i) {
                err = snap_parse_checker(&r, &ck[i], diag);
                if (err != LV_OK) {
                    goto loop_cleanup;
                }
                parsed_ck += 1u;
            }
        }
        /* Parse type section. */
        {
            uint32_t n = 0u;
            if (r_u32(&r, &n) == 0 || n != type_count) {
                err = snap_malformed(diag, __LINE__);
                goto loop_cleanup;
            }
            for (i = 0u; i < n; ++i) {
                err = snap_parse_type(&r, &ty[i], &sb[i], diag);
                if (err != LV_OK) {
                    goto loop_cleanup;
                }
                parsed_ty += 1u;
            }
        }
        if (r.off != r.len) {
            err = snap_malformed(diag, __LINE__);
            goto loop_cleanup;
        }
        /* Canonical order + uniqueness + per-record validation. */
        for (i = 0u; i < parsed_ck; ++i) {
            int c;
            err = snap_check_checker_self(&ck[i], diag);
            if (err != LV_OK) {
                goto loop_cleanup;
            }
            if (i > 0u) {
                c = strcmp(ck[i - 1u].checker_id, ck[i].checker_id);
                if (c > 0 ||
                    (c == 0 &&
                     ck[i - 1u].rec.checker_version >= ck[i].rec.checker_version)) {
                    err = snap_malformed(diag, __LINE__);
                    goto loop_cleanup;
                }
            }
        }
        for (i = 0u; i < parsed_ty; ++i) {
            snap_type_bind_arrays(&ty[i]);
            err = snap_check_type_self(&ty[i], &sb[i], diag);
            if (err != LV_OK) {
                goto loop_cleanup;
            }
            if (i > 0u) {
                if (ty[i - 1u].type_id > ty[i].type_id ||
                    (ty[i - 1u].type_id == ty[i].type_id &&
                     ty[i - 1u].type_version >= ty[i].type_version)) {
                    err = snap_malformed(diag, __LINE__);
                    goto loop_cleanup;
                }
            }
        }
        /* Own checker binding syntax. */
        for (i = 0u; i < parsed_ty; ++i) {
            uint32_t d;
            if (sb[i].checker_id_hash !=
                    lvmps_fnv1a64(sb[i].checker_id,
                                  strlen(sb[i].checker_id)) ||
                sb[i].dep_count > (uint32_t)TS_MAX_DEPS) {
                err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH, 0u,
                                LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
                goto loop_cleanup;
            }
            for (d = 0u; d < sb[i].dep_count; ++d) {
                if (sb[i].deps[d].checker_id_hash !=
                        lvmps_fnv1a64(sb[i].deps[d].checker_id,
                                      strlen(sb[i].deps[d].checker_id)) ||
                    sb[i].deps[d].checker_id[0] == '\0') {
                    err = snap_fail(diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH, 0u,
                                    LVMPS_DETAIL_SNAPSHOT_RECORD, __LINE__);
                    goto loop_cleanup;
                }
            }
        }

        if (pthread_mutex_lock(&state->lock) != 0) {
            err = snap_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                            LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
            goto loop_cleanup;
        }
        gen_token = atomic_load_explicit(&state->generation,
                                         memory_order_acquire);
        err = snap_plan_locked(state, ty, sb, parsed_ty, ck, parsed_ck,
                               &plan, diag);
        pthread_mutex_unlock(&state->lock);
        if (err != LV_OK) {
            goto loop_cleanup;
        }

        /* CIC re-judgement of every newly appended type version (outside the
         * registry lock). Matched records are immutable and keep the evidence
         * captured when they were originally registered. */
        for (i = 0u; i < plan.appended_count; ++i) {
            uint32_t ti = plan.appended[i];
            lv_cic_model_ref model;
            lv_diag jdiag;
            lv_err jerr;
            memset(&jdiag, 0, sizeof(jdiag));
            model.format = ty[ti].rec.model.format;
            model.encoding_version = ty[ti].rec.model.encoding_version;
            model.bytes = ty[ti].model_bytes;
            model.len = (size_t)ty[ti].model_len;
            model.content_hash = ty[ti].rec.model.content_hash;
            jerr = ts_judge_model_ex(state, &model, &ev_kind[ti],
                                     &ev_version[ti], &ev_digest[ti], &jdiag);
            if (jerr != LV_OK) {
                lv_reason jr = jdiag.reason != LV_REASON_NONE
                                   ? jdiag.reason
                                   : LV_REASON_UNDECIDABLE;
                if (jerr == LV_E_TYPE_MISMATCH) {
                    err = snap_fail(diag, LV_E_TYPE_MISMATCH, jr,
                                    jdiag.budget_kind,
                                    LVMPS_DETAIL_SNAPSHOT_CIC, __LINE__);
                } else if (jerr == LV_E_UNJUDGED) {
                    err = snap_fail(diag, LV_E_UNJUDGED, jr,
                                    jdiag.budget_kind,
                                    LVMPS_DETAIL_SNAPSHOT_CIC, __LINE__);
                } else {
                    err = snap_fail(diag, jerr, jr, jdiag.budget_kind,
                                    LVMPS_DETAIL_SNAPSHOT_CIC, __LINE__);
                }
                goto loop_cleanup;
            }
        }

        if (pthread_mutex_lock(&state->lock) != 0) {
            err = snap_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                            LVMPS_DETAIL_SNAPSHOT_ARGS, __LINE__);
            goto loop_cleanup;
        }
        if (atomic_load_explicit(&state->generation, memory_order_acquire) !=
            gen_token) {
            pthread_mutex_unlock(&state->lock);
            retry = 1;
            err = LV_OK;
            goto loop_cleanup;
        }
        /* Determine the post-import generation. */
        {
            int registry_has_user_type = 0;
            for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
                if (atomic_load_explicit(&state->types[i].used,
                                         memory_order_acquire) != 0u &&
                    state->types[i].origin ==
                        (uint32_t)LV_TYPE_ORIGIN_USER) {
                    registry_has_user_type = 1;
                    break;
                }
            }
            if (!registry_has_user_type) {
                new_gen = generation;
            } else if (plan.appended_count > 0u || plan.status_updates > 0u ||
                       plan.new_current > 0u) {
                uint64_t cur = atomic_load_explicit(&state->generation,
                                                    memory_order_acquire);
                new_gen = (cur > generation ? cur : generation) + 1u;
            } else {
                new_gen = atomic_load_explicit(&state->generation,
                                               memory_order_acquire);
            }
        }

        if (verify_only) {
            memset(result, 0, sizeof(*result));
            result->struct_size = (uint32_t)sizeof(*result);
            result->flags = 0u;
            result->verified_checkers = parsed_ck;
            result->appended_types = plan.appended_count;
            result->matched_types = plan.matched_count;
            result->status_updates = plan.status_updates;
            result->new_current_types = plan.new_current;
            result->unchanged_current_types = plan.unchanged_current;
            result->registry_generation = gen_token;
            result->snapshot_generation = generation;
            result->snapshot_hash = snapshot_hash;
            result->reserved = 0u;
            pthread_mutex_unlock(&state->lock);
            err = LV_OK;
            goto loop_cleanup;
        }

        /* Prepare new views for appended types before any mutation. */
        vtmp = (ts_view_slot *)calloc(plan.appended_count == 0u
                                          ? 1u
                                          : plan.appended_count,
                                      sizeof(*vtmp));
        if (vtmp == NULL) {
            pthread_mutex_unlock(&state->lock);
            err = snap_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, 0u,
                            LVMPS_DETAIL_SNAPSHOT_CAPACITY, __LINE__);
            goto loop_cleanup;
        }
        for (i = 0u; i < plan.appended_count; ++i) {
            uint32_t ti = plan.appended[i];
            uint32_t ck_i = 0u;
            ts_checker_slot *cs;
            lv_diag pdiag;
            memset(&pdiag, 0, sizeof(pdiag));
            (void)snap_find_ck(ck, parsed_ck, sb[ti].checker_id,
                               sb[ti].checker_version, &ck_i);
            (void)ck_i;
            cs = &state->checkers[ty[ti].checker_index];
            ty[ti].cic_ev_kind = ev_kind[ti];
            ty[ti].cic_ev_version = ev_version[ti];
            ty[ti].cic_ev_digest = ev_digest[ti];
            ts_type_slot_rebind(&ty[ti], cs);
            err = ts_view_prepare_locked(state, &ty[ti], ev_kind[ti],
                                         ev_version[ti], ev_digest[ti],
                                         &vtmp[i], &pdiag);
            if (err != LV_OK) {
                if (diag != NULL) {
                    *diag = pdiag;
                }
                pthread_mutex_unlock(&state->lock);
                goto loop_cleanup;
            }
        }

        /* Atomic apply. */
        for (i = 0u; i < plan.update_count; ++i) {
            uint32_t si = plan.update_snapshot_idx[i];
            ts_type_slot *rslot =
                ts_find_type_locked(state, ty[si].type_id, ty[si].type_version);
            if (rslot != NULL) {
                atomic_store_explicit(&rslot->status,
                                      (uint32_t)LV_TYPE_STATUS_SUPERSEDED,
                                      memory_order_release);
            }
        }
        for (i = 0u; i < plan.appended_count; ++i) {
            uint32_t ti = plan.appended[i];
            uint32_t dst_idx = (uint32_t)TS_MAX_TYPES;
            uint32_t k;
            ts_type_slot *dst;
            ts_checker_slot *cs;
            int is_current = 0;
            /* planned status: current iff S becomes current for this id */
            {
                uint32_t j2;
                uint32_t cur_count = 0u;
                uint64_t S = 0u;
                for (j2 = 0u; j2 < parsed_ty; ++j2) {
                    if (ty[j2].type_id == ty[ti].type_id &&
                        ty[j2].rec.status ==
                            (uint32_t)LV_TYPE_STATUS_REGISTERED) {
                        S = ty[j2].type_version;
                        cur_count += 1u;
                    }
                }
                if (cur_count == 1u && S == ty[ti].type_version) {
                    /* current only if the type had no registry current or the
                     * snapshot was provably newer (status_updates covers R). */
                    uint32_t j3;
                    int r_current = 0;
                    for (j3 = 0u; j3 < (uint32_t)TS_MAX_TYPES; ++j3) {
                        ts_type_slot *cand = &state->types[j3];
                        if (atomic_load_explicit(&cand->used,
                                                 memory_order_acquire) != 0u &&
                            cand->type_id == ty[ti].type_id &&
                            atomic_load_explicit(&cand->status,
                                                 memory_order_acquire) ==
                                (uint32_t)LV_TYPE_STATUS_REGISTERED) {
                            r_current = 1;
                            break;
                        }
                    }
                    if (!r_current) {
                        is_current = 1;
                    } else {
                        /* registry still has an older current: only newer-case
                         * status updates moved it to SUPERSEDED above, so look
                         * for a remaining REGISTERED. */
                        is_current = 0;
                    }
                }
            }
            for (k = 0u; k < (uint32_t)TS_MAX_TYPES; ++k) {
                if (atomic_load_explicit(&state->types[k].used,
                                         memory_order_acquire) == 0u) {
                    dst_idx = k;
                    break;
                }
            }
            if (dst_idx == (uint32_t)TS_MAX_TYPES) {
                pthread_mutex_unlock(&state->lock);
                err = snap_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, 0u,
                                LVMPS_DETAIL_SNAPSHOT_CAPACITY, __LINE__);
                goto loop_cleanup;
            }
            dst = &state->types[dst_idx];
            *dst = ty[ti];
            dst->model_bytes = ty[ti].model_bytes;
            ty[ti].model_bytes = NULL;
            dst->type_id = ty[ti].type_id;
            dst->type_version = ty[ti].type_version;
            dst->rec.status = is_current
                                  ? (uint32_t)LV_TYPE_STATUS_REGISTERED
                                  : (uint32_t)LV_TYPE_STATUS_SUPERSEDED;
            cs = &state->checkers[dst->checker_index];
            ts_type_slot_rebind(dst, cs);
            atomic_store_explicit(&dst->status,
                                  is_current
                                      ? (uint32_t)LV_TYPE_STATUS_REGISTERED
                                      : (uint32_t)LV_TYPE_STATUS_SUPERSEDED,
                                  memory_order_release);
            atomic_store_explicit(&dst->used, 1u, memory_order_release);
            state->type_count += 1u;
            if (dst->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
                state->base_type_count += 1u;
            }
        }
        /* Publish prepared views. */
        for (i = 0u; i < plan.appended_count; ++i) {
            uint32_t k;
            uint32_t v_idx = (uint32_t)TS_MAX_VIEWS;
            ts_view_slot *slot;
            for (k = 0u; k < (uint32_t)TS_MAX_VIEWS; ++k) {
                if (atomic_load_explicit(&state->views[k].used,
                                         memory_order_acquire) == 0u) {
                    v_idx = k;
                    break;
                }
            }
            if (v_idx == (uint32_t)TS_MAX_VIEWS) {
                pthread_mutex_unlock(&state->lock);
                err = snap_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, 0u,
                                LVMPS_DETAIL_SNAPSHOT_CAPACITY, __LINE__);
                goto loop_cleanup;
            }
            state->next_view_id += 1u;
            state->next_view_version += 1u;
            state->view_epoch += 1u;
            vtmp[i].view_id = state->next_view_id;
            vtmp[i].view_version = state->next_view_version;
            vtmp[i].view_epoch = state->view_epoch;
            vtmp[i].created_generation = new_gen;
            vtmp[i].validated_generation = new_gen;
            vtmp[i].info.view_id = vtmp[i].view_id;
            vtmp[i].info.view_version = vtmp[i].view_version;
            vtmp[i].info.view_epoch = vtmp[i].view_epoch;
            vtmp[i].info.created_generation = new_gen;
            vtmp[i].info.validated_generation = new_gen;
            atomic_store_explicit(&vtmp[i].state,
                                  (uint32_t)LV_CHECK_VIEW_VALID,
                                  memory_order_relaxed);
            atomic_store_explicit(&vtmp[i].stale_reason,
                                  (uint32_t)LV_REASON_NONE,
                                  memory_order_relaxed);
            vtmp[i].info.state = (uint32_t)LV_CHECK_VIEW_VALID;
            vtmp[i].info.stale_reason = (uint32_t)LV_REASON_NONE;
            slot = &state->views[v_idx];
            *slot = vtmp[i];
            ts_view_rebind(slot);
            atomic_store_explicit(&slot->used, 1u, memory_order_release);
            atomic_fetch_add(&state->view_compiles, 1u);
        }
        atomic_store_explicit(&state->generation, new_gen,
                              memory_order_release);

        memset(result, 0, sizeof(*result));
        result->struct_size = (uint32_t)sizeof(*result);
        result->flags = 0u;
        result->verified_checkers = parsed_ck;
        result->appended_types = plan.appended_count;
        result->matched_types = plan.matched_count;
        result->status_updates = plan.status_updates;
        result->new_current_types = plan.new_current;
        result->unchanged_current_types = plan.unchanged_current;
        result->registry_generation = new_gen;
        result->snapshot_generation = generation;
        result->snapshot_hash = snapshot_hash;
        result->reserved = 0u;
        pthread_mutex_unlock(&state->lock);
        err = LV_OK;
        goto loop_cleanup;

loop_cleanup:
        /* free any parsed model bytes not transferred to the registry */
        if (ty != NULL) {
            for (i = 0u; i < (uint32_t)SNAP_TYPE_MAX; ++i) {
                if (ty[i].model_bytes != NULL) {
                    free(ty[i].model_bytes);
                    ty[i].model_bytes = NULL;
                }
            }
        }
        free(ck);
        free(ty);
        free(sb);
        free(vtmp);
        if (retry != 0) {
            continue;
        }
        break;
    }
    if (err == LV_OK && attempt >= (uint32_t)SNAP_ATTEMPTS) {
        err = snap_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                        LVMPS_DETAIL_SNAPSHOT_CONFLICT, __LINE__);
    }
    if (err == LV_OK) {
        ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    }
    return err;
}

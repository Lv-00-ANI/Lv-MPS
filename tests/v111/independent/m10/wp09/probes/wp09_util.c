/* WP-09 independent probe helper implementations.  Public headers only. */
#include "wp09_util.h"

#include <lvmps/plugin/checker.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint64_t wp09_fnv1a(const uint8_t *data, size_t len) {
    uint64_t h = UINT64_C(14695981039346656037);
    size_t i;
    if (data == NULL && len > 0u) return 0u;
    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)data[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static uint64_t wp09_fnv_update(uint64_t h, const uint8_t *data, size_t len) {
    size_t i;
    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)data[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

uint32_t wp09_rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
uint64_t wp09_rd_u64(const uint8_t *p) {
    return (uint64_t)wp09_rd_u32(p) | ((uint64_t)wp09_rd_u32(p + 4u) << 32);
}
void wp09_wr_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
void wp09_wr_u64(uint8_t *p, uint64_t v) {
    wp09_wr_u32(p, (uint32_t)v); wp09_wr_u32(p + 4u, (uint32_t)(v >> 32));
}

int wp09_oracle_diff(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen,
                     uint64_t *first_off, int *kind, uint64_t *common_prefix) {
    size_t n = alen < blen ? alen : blen;
    size_t i = 0u;
    while (i < n && a[i] == b[i]) i += 1u;
    if (common_prefix != NULL) *common_prefix = (uint64_t)i;
    if (i == alen && i == blen) {
        if (first_off != NULL) *first_off = 0u;
        if (kind != NULL) *kind = WP09_DIFF_EQUAL;
        return 1;
    }
    if (i < n) {
        if (first_off != NULL) *first_off = (uint64_t)i;
        if (kind != NULL) *kind = WP09_DIFF_CONTENT;
    } else {
        if (first_off != NULL) *first_off = (uint64_t)n;
        if (kind != NULL) *kind = WP09_DIFF_LENGTH;
    }
    return 0;
}

uint64_t wp09_container_hash(const uint8_t *buf, size_t len) {
    uint64_t sh;
    if (buf == NULL || len < LVMPS_TYPE_SNAPSHOT_HEADER_BYTES) return 0u;
    sh = wp09_fnv_update(UINT64_C(14695981039346656037), buf, 56u);
    return wp09_fnv_update(sh, buf + LVMPS_TYPE_SNAPSHOT_HEADER_BYTES,
                           len - LVMPS_TYPE_SNAPSHOT_HEADER_BYTES);
}

int wp09_parse_header(const uint8_t *buf, size_t len, wp09_header *out) {
    if (buf == NULL || out == NULL || len < LVMPS_TYPE_SNAPSHOT_HEADER_BYTES) return 0;
    if (memcmp(buf, LVMPS_TYPE_SNAPSHOT_MAGIC, LVMPS_TYPE_SNAPSHOT_MAGIC_LEN) != 0) return 0;
    memset(out, 0, sizeof(*out));
    out->format = wp09_rd_u32(buf + 8u);
    out->schema = wp09_rd_u32(buf + 12u);
    out->type_contract = wp09_rd_u32(buf + 16u);
    out->flags = wp09_rd_u32(buf + 20u);
    out->generation = wp09_rd_u64(buf + 24u);
    out->checker_count = wp09_rd_u32(buf + 32u);
    out->type_count = wp09_rd_u32(buf + 36u);
    out->payload_len = wp09_rd_u64(buf + 40u);
    out->payload_hash = wp09_rd_u64(buf + 48u);
    out->snapshot_hash = wp09_rd_u64(buf + 56u);
    return 1;
}

void wp09_recompute_container_hashes(uint8_t *buf, size_t len) {
    uint64_t ph;
    uint64_t sh;
    if (buf == NULL || len < LVMPS_TYPE_SNAPSHOT_HEADER_BYTES) return;
    ph = wp09_fnv1a(buf + LVMPS_TYPE_SNAPSHOT_HEADER_BYTES,
                     len - LVMPS_TYPE_SNAPSHOT_HEADER_BYTES);
    wp09_wr_u64(buf + 48u, ph);
    sh = wp09_fnv_update(UINT64_C(14695981039346656037), buf, 56u);
    sh = wp09_fnv_update(sh, buf + LVMPS_TYPE_SNAPSHOT_HEADER_BYTES,
                         len - LVMPS_TYPE_SNAPSHOT_HEADER_BYTES);
    wp09_wr_u64(buf + 56u, sh);
}

static int wp09_skip_str(const uint8_t *buf, size_t len, size_t *pos) {
    uint32_t n;
    size_t p = *pos;
    if (p + 4u > len) return 0;
    n = wp09_rd_u32(buf + p);
    p += 4u;
    if ((size_t)n > len - p) return 0;
    *pos = p + (size_t)n;
    return 1;
}

size_t wp09_type_section_offset(const uint8_t *buf, size_t len) {
    wp09_header h;
    size_t p;
    uint32_t i;
    if (!wp09_parse_header(buf, len, &h)) return 0u;
    if (h.payload_len != (uint64_t)(len - LVMPS_TYPE_SNAPSHOT_HEADER_BYTES)) return 0u;
    p = LVMPS_TYPE_SNAPSHOT_HEADER_BYTES + 4u; /* skip checker_section count */
    if (p > len) return 0u;
    for (i = 0u; i < h.checker_count; ++i) {
        uint32_t dep_count;
        uint32_t j;
        if (!wp09_skip_str(buf, len, &p)) return 0u;
        if (p + (8u + 16u + 40u) > len) return 0u; /* id hash, 4 u32, 5 u64 */
        p += 8u + 16u + 40u;
        if (p + 12u > len) return 0u; /* budget depth, reserved, dep_count */
        p += 8u; /* budget depth + reserved */
        dep_count = wp09_rd_u32(buf + p);
        p += 4u;
        for (j = 0u; j < dep_count; ++j) {
            if (!wp09_skip_str(buf, len, &p)) return 0u;
            if (p + 16u > len) return 0u;
            p += 16u; /* hash, min_version, reserved */
        }
    }
    if (p + 4u > len) return 0u;
    return p; /* offset of type_section count */
}

int wp09_err_is(lv_err err, const lv_diag *diag, lv_err want_err,
                lv_reason want_reason, const char *want_detail) {
    if (err != want_err) return 0;
    if (diag == NULL) return want_reason == LV_REASON_NONE && want_detail == NULL;
    if (diag->reason != want_reason) return 0;
    if (want_detail != NULL) {
        if (diag->detail == NULL || strcmp(diag->detail, want_detail) != 0) return 0;
    }
    return 1;
}

void wp09_fmt_diag(const lv_diag *diag, lv_err err, char *buf, size_t cap) {
    if (buf == NULL || cap == 0u) return;
    if (diag == NULL) {
        (void)snprintf(buf, cap, "err=%d diag=NULL", (int)err);
        return;
    }
    (void)snprintf(buf, cap, "err=%d reason=%d detail=%s", (int)err,
                   (int)diag->reason, diag->detail != NULL ? diag->detail : "(null)");
}

void wp09_derived_fill(lv_type_derived_registration *reg, wp09_derived_parts *parts,
                       const wp09_derived_spec *s) {
    static const char *const ctors[] = {"construct"};
    static const char *const fields[] = {"field"};
    static const char *const protos[] = {"protocol"};
    static const char *const effs[] = {"effect"};
    static const char *const trules[] = {"transfer by explicit owner grant"};
    static const char *const ends[] = {"release on END"};
    static const char *const obl[] = {"resource owner"};
    memset(reg, 0, sizeof(*reg));
    memset(parts, 0, sizeof(*parts));
    reg->struct_size = (uint32_t)sizeof(*reg);
    reg->flags = 0u;
    reg->parent_type_id = s->parent_id;
    reg->parent_type_version = s->parent_ver;
    reg->type_id = s->type_id;
    reg->type_version = s->type_ver;
    reg->handle_type_tag = s->tag;
    reg->inherit_checker = s->inherit;
    reg->type_id_name = s->name;
    parts->scope.summary = s->summary != NULL ? s->summary : "wp09 derived scope";
    parts->scope.residual_note = "behavior residual not modeled";
    reg->scope = parts->scope;
    reg->checker.checker_id = s->checker_id;
    reg->checker.checker_id_hash = s->checker_hash;
    reg->checker.checker_version = s->checker_ver;
    reg->checker.flags = LV_CHECKER_REF_FLAG_NONE;
    parts->member.type_id = s->member_id;
    parts->member.type_version = s->member_ver;
    parts->member.role = LV_TYPE_MEMBER_COMPONENT;
    parts->member.flags = 0u;
    parts->comp.constructors = ctors;
    parts->comp.constructor_count = 1u;
    parts->comp.fields = fields;
    parts->comp.field_count = 1u;
    parts->comp.protocols = protos;
    parts->comp.protocol_count = 1u;
    parts->comp.effect_specs = effs;
    parts->comp.effect_spec_count = 1u;
    parts->comp.members = &parts->member;
    parts->comp.member_count = 1u;
    reg->composition = parts->comp;
    parts->own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
                            LV_OWNERSHIP_DIM_LIFECYCLE;
    parts->own.default_owner = "resource owner";
    parts->own.transfer_rules = trules;
    parts->own.transfer_rule_count = 1u;
    parts->own.end_actions = ends;
    parts->own.end_action_count = 1u;
    parts->own.obligations = obl;
    parts->own.obligation_count = 1u;
    reg->ownership = parts->own;
    if (s->evidence_data != NULL && s->evidence_len > 0u) {
        reg->evidence.kind = LV_EVIDENCE_NONE;
        reg->evidence.version = 0u;
        reg->evidence.data = s->evidence_data;
        reg->evidence.len = s->evidence_len;
        reg->evidence.digest = 0u;
    }
}

lv_err wp09_root_dep(const lv_type_system_ops *ts, lv_checker_dep *dep,
                     uint64_t *base_type_id, lv_diag *diag) {
    lv_type_record rec;
    lv_err err;
    if (ts == NULL || dep == NULL) return LV_E_INTERNAL;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    err = ts->get_type(ts->ctx, (uint64_t)LV_BASE_TYPE_MEMORY, 1u, &rec, diag);
    if (err != LV_OK) return err;
    if (rec.checker.checker_id == NULL || rec.checker.checker_id_hash == 0u ||
        rec.checker.checker_version == 0u) {
        return LV_E_NOT_READY;
    }
    memset(dep, 0, sizeof(*dep));
    dep->checker_id = rec.checker.checker_id;
    dep->checker_id_hash = rec.checker.checker_id_hash;
    dep->min_version = rec.checker.checker_version;
    if (base_type_id != NULL) *base_type_id = rec.type_id;
    return LV_OK;
}

lv_err wp09_register_checker(const lv_type_system_ops *ts, const char *id,
                             uint64_t type_id, uint64_t type_version,
                             uint64_t content_hash,
                             lv_err (*check)(void *, const lv_checker_query *, lv_verdict *),
                             void *check_ctx, lv_checker_record *out,
                             lv_diag *diag) {
    lv_checker_dep dep;
    lv_checker_ops ops;
    lv_checker_record crec;
    lv_checker_registration reg;
    lv_err err;
    if (ts == NULL || id == NULL || check == NULL) return LV_E_INTERNAL;
    memset(&dep, 0, sizeof(dep));
    err = wp09_root_dep(ts, &dep, NULL, diag);
    if (err != LV_OK) return err;
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = LV_CHECKER_FAST;
    ops.version = 1u;
    ops.flags = 0u;
    ops.checker_id = id;
    ops.checker_id_hash = wp09_fnv1a((const uint8_t *)id, strlen(id));
    ops.type_id = type_id;
    ops.type_version = type_version;
    ops.content_hash = content_hash;
    ops.budget.steps = 200000ull;
    ops.budget.bytes = 65536ull;
    ops.budget.depth = 8u;
    ops.budget.reserved = 0u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.ctx = check_ctx;
    ops.check = check;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.flags = 0u;
    reg.ops = &ops;
    memset(&crec, 0, sizeof(crec));
    crec.struct_size = (uint32_t)sizeof(crec);
    err = ts->register_checker(ts->ctx, &reg, &crec, diag);
    if (err == LV_OK && out != NULL) *out = crec;
    return err;
}

lv_err wp09_export_to(const lv_type_system_ops *ts, uint8_t *buf, size_t cap,
                      size_t *out_len, lv_type_snapshot_info *info,
                      lv_diag *diag) {
    lv_bytes_out bo;
    lv_err err;
    if (ts == NULL) return LV_E_INTERNAL;
    memset(&bo, 0, sizeof(bo));
    bo.buf = buf; bo.cap = cap; bo.len = 0u;
    err = ts->export_snapshot(ts->ctx, &bo, info, diag);
    if (out_len != NULL) *out_len = bo.len;
    return err;
}

lv_err wp09_export_alloc(const lv_type_system_ops *ts, uint8_t **out,
                         size_t *out_len, lv_type_snapshot_info *info,
                         lv_diag *diag) {
    lv_bytes_out bo;
    lv_type_snapshot_info local_info;
    uint8_t *buf;
    size_t need;
    lv_err err;
    if (ts == NULL || out == NULL || out_len == NULL) return LV_E_INTERNAL;
    *out = NULL; *out_len = 0u;
    memset(&bo, 0, sizeof(bo));
    memset(&local_info, 0, sizeof(local_info));
    local_info.struct_size = (uint32_t)sizeof(local_info);
    err = ts->export_snapshot(ts->ctx, &bo, &local_info, diag);
    if (err != LV_E_ARENA_FULL || bo.len == 0u)
        return err == LV_OK ? LV_E_INTERNAL : err;
    need = bo.len;
    buf = (uint8_t *)malloc(need);
    if (buf == NULL) return LV_E_ARENA_FULL;
    memset(buf, 0xA5, need);
    memset(&bo, 0, sizeof(bo));
    bo.buf = buf; bo.cap = need;
    err = ts->export_snapshot(ts->ctx, &bo, &local_info, diag);
    if (err != LV_OK) { free(buf); return err; }
    *out = buf; *out_len = bo.len;
    if (info != NULL) *info = local_info;
    return LV_OK;
}

lv_err wp09_import_buf(const lv_type_system_ops *ts, const uint8_t *buf, size_t len,
                       uint32_t flags, uint64_t expected_generation,
                       uint64_t expected_snapshot_hash,
                       lv_type_snapshot_import_result *res, lv_diag *diag) {
    lv_type_snapshot_import opts;
    lv_type_snapshot_import_result local;
    if (ts == NULL) return LV_E_INTERNAL;
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);
    opts.flags = flags;
    opts.expected_generation = expected_generation;
    opts.expected_snapshot_hash = expected_snapshot_hash;
    memset(&local, 0, sizeof(local));
    local.struct_size = (uint32_t)sizeof(local);
    {
        lv_err err = ts->import_snapshot(ts->ctx, (lv_bytes_in){buf, len}, &opts,
                                         &local, diag);
        if (res != NULL) *res = local;
        return err;
    }
}

lv_err wp09_compare(const lv_type_system_ops *ts, const uint8_t *buf, size_t len,
                    lv_type_snapshot_diff *out, lv_diag *diag) {
    if (ts == NULL || out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    return ts->compare_snapshot(ts->ctx, (lv_bytes_in){buf, len}, out, diag);
}

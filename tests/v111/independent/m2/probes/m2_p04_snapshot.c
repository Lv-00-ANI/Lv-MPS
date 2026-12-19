/* M2-P04 类型快照导出/导入/恢复同绑定/不可伪造/不可改版本/不可复活 (EU5; MPS-42).
 *
 * Independent public-ABI probe (V lane, task-30). Oracle: O5, D13 7.1/7.4/11.1/
 * 11.3/12, T5 MPS-42, frozen M2 public headers. The snapshot container is
 * parsed independently with the layout documented in include/lvmps/type.h.
 */
#include "m2_helpers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static m2_fixture g_fx;
static m2_fixture g_fx2;
static m2_fixture g_fx3;

#define T1_ID 0xC001ull
#define T1_TAG 0x3301u
#define T1_NAME "user.m2v.p04.type"
#define C1_ID "user.m2v.p04.checker.C1"
#define C2_ID "user.m2v.p04.checker.C2"
#define C3_ID "user.m2v.p04.checker.C3"
#define T1_NAME_LEN 17u

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
static uint64_t rd_u64(const uint8_t *p) {
    return (uint64_t)rd_u32(p) | ((uint64_t)rd_u32(p + 4) << 32);
}
static void wr_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void wr_u64(uint8_t *p, uint64_t v) {
    wr_u32(p, (uint32_t)v); wr_u32(p + 4, (uint32_t)(v >> 32));
}

/* find all occurrences of needle in haystack */
static int find_all(const uint8_t *hay, size_t hlen, const char *needle,
                    size_t *offs, int max) {
    size_t nlen = strlen(needle), i;
    int cnt = 0;
    if (nlen == 0u || hlen < nlen) return 0;
    for (i = 0u; i + nlen <= hlen && cnt < max; i++) {
        if (memcmp(hay + i, needle, nlen) == 0) offs[cnt++] = i;
    }
    return cnt;
}

static lv_err reg_checker(m2_fixture *fx, const char *id, uint64_t type_id,
                          uint64_t type_version, uint64_t content_hash,
                          lv_checker_record *out, lv_diag *diag) {
    lv_checker_dep dep;
    lv_checker_ops ops;
    lv_checker_registration reg;
    lv_err err;
    err = m2_root_dep(fx, &dep, NULL, NULL, diag);
    if (err != LV_OK) return err;
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = LV_CHECKER_FAST;
    ops.version = (uint32_t)type_version;
    ops.checker_id = id;
    ops.checker_id_hash = lvmps_fnv1a64(id, strlen(id));
    ops.type_id = type_id;
    ops.type_version = type_version;
    ops.content_hash = content_hash;
    ops.budget.steps = 200000ull;
    ops.budget.bytes = 65536ull;
    ops.budget.depth = 8u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.check = m2_check_legal;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.ops = &ops;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return fx->services.type_system->register_checker(fx->services.type_system->ctx,
                                                      &reg, out, diag);
}

static lv_err reg_type(m2_fixture *fx, uint64_t type_id, uint64_t type_version,
                       uint32_t tag, const char *name, const char *checker_id,
                       uint64_t checker_version, const char *scope_summary,
                       lv_type_record *out, lv_diag *diag) {
    static const char *const ct[] = {"construct"};
    static const char *const fl[] = {"field"};
    static const char *const pr[] = {"protocol"};
    static const char *const ef[] = {"effect"};
    static const char *const tr[] = {"transfer by explicit owner grant"};
    static const char *const en[] = {"release on END"};
    static const char *const ob[] = {"holder obligation"};
    lv_type_registration reg;
    lv_type_ref memb;
    lv_model_scope scope;
    lv_type_composition comp;
    lv_type_ownership own;
    uint8_t model[1024];
    size_t mlen;
    memset(&reg, 0, sizeof(reg));
    memset(&memb, 0, sizeof(memb));
    memset(&scope, 0, sizeof(scope));
    memset(&comp, 0, sizeof(comp));
    memset(&own, 0, sizeof(own));
    mlen = m2_model_minimal(model, sizeof(model), scope_summary, "abstraction", "residual");
    if (mlen == 0u) return LV_E_INTERNAL;
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.flags = LV_TYPE_FLAG_NONE;
    reg.handle_type_tag = tag;
    reg.type_id = type_id;
    reg.type_version = type_version;
    reg.type_id_name = name;
    reg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    reg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
    reg.model.bytes = model;
    reg.model.len = mlen;
    reg.model.content_hash = lvmps_fnv1a64(model, mlen);
    scope.summary = scope_summary;
    scope.residual_note = "behavior residual not modeled";
    reg.scope = scope;
    reg.checker.checker_id = checker_id;
    reg.checker.checker_id_hash = lvmps_fnv1a64(checker_id, strlen(checker_id));
    reg.checker.checker_version = (uint32_t)checker_version;
    memb.type_id = LV_BASE_TYPE_MEMORY;
    memb.type_version = 1u;
    memb.role = LV_TYPE_MEMBER_COMPONENT;
    comp.constructors = ct;
    comp.constructor_count = 1u;
    comp.fields = fl;
    comp.field_count = 1u;
    comp.protocols = pr;
    comp.protocol_count = 1u;
    comp.effect_specs = ef;
    comp.effect_spec_count = 1u;
    comp.members = &memb;
    comp.member_count = 1u;
    reg.composition = comp;
    own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_LIFECYCLE;
    own.default_owner = "resource owner";
    own.transfer_rules = tr;
    own.transfer_rule_count = 1u;
    own.obligations = ob;
    own.obligation_count = 1u;
    own.end_actions = en;
    own.end_action_count = 1u;
    reg.ownership = own;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return fx->services.type_system->register_type(fx->services.type_system->ctx,
                                                   &reg, out, diag);
}

static lv_err export_snap(m2_fixture *fx, uint8_t **out_buf, size_t *out_len,
                          lv_type_snapshot_info *out_info, lv_diag *diag) {
    lv_bytes_out bo;
    lv_type_snapshot_info info;
    lv_err err;
    size_t need;
    uint8_t *buf;
    memset(&bo, 0, sizeof(bo));
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    err = fx->services.type_system->export_snapshot(fx->services.type_system->ctx,
                                                    &bo, &info, diag);
    if (err != LV_E_ARENA_FULL || bo.len == 0u) return err == LV_OK ? LV_E_INTERNAL : err;
    need = bo.len;
    buf = (uint8_t *)malloc(need);
    if (buf == NULL) return LV_E_ARENA_FULL;
    memset(buf, 0xAA, need);
    memset(&bo, 0, sizeof(bo));
    bo.buf = buf;
    bo.cap = need;
    err = fx->services.type_system->export_snapshot(fx->services.type_system->ctx,
                                                    &bo, &info, diag);
    if (err != LV_OK) { free(buf); return err; }
    if (out_info != NULL) *out_info = info;
    *out_buf = buf;
    *out_len = bo.len;
    return LV_OK;
}

/* Independent header validation per type.h. Returns 1 if hashes/lengths match. */
static int check_snapshot_container(const uint8_t *s, size_t len, lv_diag *why) {
    uint32_t fmt, schema, tc, flags, cc, tcnt;
    uint64_t gen, plen, phash, shash, calc_ph, calc_sh;
    uint8_t hdr[64];
    (void)why;
    if (len < 64u) return 0;
    if (memcmp(s, LVMPS_TYPE_SNAPSHOT_MAGIC, LVMPS_TYPE_SNAPSHOT_MAGIC_LEN) != 0) return 0;
    fmt = rd_u32(s + 8); schema = rd_u32(s + 12); tc = rd_u32(s + 16); flags = rd_u32(s + 20);
    gen = rd_u64(s + 24); cc = rd_u32(s + 32); tcnt = rd_u32(s + 36);
    plen = rd_u64(s + 40); phash = rd_u64(s + 48); shash = rd_u64(s + 56);
    if (fmt != LVMPS_TYPE_SNAPSHOT_FORMAT_V1 || schema != LVMPS_TYPE_SNAPSHOT_SCHEMA_V1 ||
        tc != LVMPS_TYPE_CONTRACT_VERSION || flags != 0u) return 0;
    if (plen == 0u || plen > LVMPS_TYPE_SNAPSHOT_MAX_BYTES || len != 64u + plen) return 0;
    calc_ph = lvmps_fnv1a64(s + 64, (size_t)plen);
    memcpy(hdr, s, 56u);
    /* compute FNV over header[0..55] || payload manually via two updates */
    {
        uint64_t h = 14695981039346656037ull; /* FNV-1a 64 offset basis */
        size_t i;
        for (i = 0u; i < 56u; i++) { h ^= s[i]; h *= 1099511628211ull; }
        for (i = 0u; i < (size_t)plen; i++) { h ^= s[64u + i]; h *= 1099511628211ull; }
        calc_sh = h;
    }
    (void)gen; (void)cc; (void)tcnt; (void)hdr;
    return calc_ph == phash && calc_sh == shash;
}

static const char *g_rec_why = "";
static int rec_eq(const lv_type_record *a, const lv_type_record *b) {
    uint32_t i;
    g_rec_why = "";
    if (a->origin != b->origin || a->flags != b->flags ||
        a->handle_type_tag != b->handle_type_tag || a->type_id != b->type_id ||
        a->type_version != b->type_version || a->content_hash != b->content_hash ||
        a->status != b->status) { g_rec_why = "hdr"; return 0; }
    if (strcmp(a->type_id_name ? a->type_id_name : "", b->type_id_name ? b->type_id_name : "") != 0) { g_rec_why = "name"; return 0; }
    if (a->model.format != b->model.format || a->model.encoding_version != b->model.encoding_version ||
        a->model.len != b->model.len || a->model.content_hash != b->model.content_hash ||
        (a->model.len > 0u && memcmp(a->model.bytes, b->model.bytes, a->model.len) != 0)) { g_rec_why = "model"; return 0; }
    if (a->checker.checker_version != b->checker.checker_version ||
        a->checker.path_class != b->checker.path_class ||
        a->checker.content_hash != b->checker.content_hash ||
        a->checker.budget.steps != b->checker.budget.steps ||
        a->checker.budget.bytes != b->checker.budget.bytes ||
        a->checker.budget.depth != b->checker.budget.depth ||
        a->checker.dependency_count != b->checker.dependency_count) { g_rec_why = "checker"; return 0; }
    if (strcmp(a->checker.checker_id ? a->checker.checker_id : "",
               b->checker.checker_id ? b->checker.checker_id : "") != 0) { g_rec_why = "checker_id"; return 0; }
    if (a->checker.dependency_count > 0u) {
        for (i = 0u; i < a->checker.dependency_count; i++) {
            if (a->checker.deps[i].checker_id_hash != b->checker.deps[i].checker_id_hash ||
                a->checker.deps[i].min_version != b->checker.deps[i].min_version) { g_rec_why = "deps"; return 0; }
        }
    }
    if (a->composition.member_count != b->composition.member_count ||
        a->composition.constructor_count != b->composition.constructor_count ||
        a->composition.field_count != b->composition.field_count ||
        a->composition.protocol_count != b->composition.protocol_count ||
        a->composition.effect_spec_count != b->composition.effect_spec_count) { g_rec_why = "comp"; return 0; }
    if (a->composition.member_count > 0u) {
        for (i = 0u; i < a->composition.member_count; i++) {
            if (a->composition.members[i].type_id != b->composition.members[i].type_id ||
                a->composition.members[i].type_version != b->composition.members[i].type_version ||
                a->composition.members[i].role != b->composition.members[i].role) { g_rec_why = "member"; return 0; }
        }
    }
    if (a->ownership.dimensions != b->ownership.dimensions ||
        a->ownership.flags != b->ownership.flags ||
        a->ownership.dim_decl_count != b->ownership.dim_decl_count ||
        a->ownership.action_rule_count != b->ownership.action_rule_count) { g_rec_why = "ownership"; return 0; }
    for (i = 0u; i < a->ownership.dim_decl_count; i++) {
        if (a->ownership.dim_decls[i].dimension != b->ownership.dim_decls[i].dimension ||
            a->ownership.dim_decls[i].flags != b->ownership.dim_decls[i].flags) return 0;
    }
    for (i = 0u; i < a->ownership.action_rule_count; i++) {
        if (a->ownership.action_rules[i].dimension_mask != b->ownership.action_rules[i].dimension_mask) return 0;
    }
    if (a->scope.abstraction_count != b->scope.abstraction_count ||
        a->scope.residual_count != b->scope.residual_count ||
        a->scope.obligation_count != b->scope.obligation_count) { g_rec_why = "scope"; return 0; }
    return 1;
}

typedef struct p04_rej {
    lv_err err;
    lv_reason reason;
    int detail_ok;
    const char *detail;
} p04_rej;

static p04_rej import_expect(m2_fixture *fx, const uint8_t *snap, size_t len,
                             uint32_t flags, uint64_t expected_gen,
                             uint64_t expected_hash,
                             lv_err e1, lv_reason r1, const char *detail1,
                             lv_err e2, lv_reason r2, const char *detail2) {
    lv_type_snapshot_import opts;
    lv_type_snapshot_import_result res;
    lv_diag diag;
    p04_rej out;
    lv_err err;
    memset(&out, 0, sizeof(out));
    memset(&opts, 0, sizeof(opts));
    memset(&res, 0, sizeof(res));
    memset(&diag, 0, sizeof(diag));
    opts.struct_size = (uint32_t)sizeof(opts);
    opts.flags = flags;
    opts.expected_generation = expected_gen;
    opts.expected_snapshot_hash = expected_hash;
    res.struct_size = (uint32_t)sizeof(res);
    err = fx->services.type_system->import_snapshot(fx->services.type_system->ctx,
                                                    (lv_bytes_in){snap, len}, &opts,
                                                    &res, &diag);
    out.err = err;
    out.reason = diag.reason;
    out.detail = diag.detail;
    if (detail1 == NULL && detail2 == NULL) {
        out.detail_ok = 1;
    } else {
        out.detail_ok = (diag.detail != NULL) &&
            ((detail1 != NULL && strcmp(diag.detail, detail1) == 0) ||
             (detail2 != NULL && strcmp(diag.detail, detail2) == 0));
    }
    (void)e1; (void)r1; (void)e2; (void)r2;
    return out;
}

static int detail_ok(const p04_rej *r, const char *d1, const char *d2) {
    if (r->detail == NULL) return 0;
    if (d1 != NULL && strcmp(r->detail, d1) == 0) return 1;
    if (d2 != NULL && strcmp(r->detail, d2) == 0) return 1;
    return 0;
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    uint8_t *snap = NULL, *snap2 = NULL, *snap_after = NULL, *snap_before = NULL;
    size_t snap_len = 0u, snap2_len = 0u, snap_after_len = 0u, snap_before_len = 0u;
    lv_type_snapshot_info sinfo, sinfo2;
    lv_type_system_stats st1, st2, st3;
    lv_type_record t1_before_v1, t1_before_v2, t_rest;
    lv_checker_record c_before, c_rest;
    size_t name_offs[16];
    int name_cnt;
    char g_no_rollback_diag[160] = "";
    char g_restore_diag[200] = "";
    m2_init(&ctx, "M2-P04", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    memset(&g_fx2, 0, sizeof(g_fx2));
    memset(&g_fx3, 0, sizeof(g_fx3));
    lvmps_diag_clear(&diag);

    /* ================= fixture 1: build source registry ================= */
    err = m2_fx_start(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "fx1_boot_committed", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);
    err = reg_checker(&g_fx, C1_ID, T1_ID, 1u, 0x1111C1C1ull, &c_before, &diag);
    m2_check(&ctx, "fx1_checker_C1_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = reg_type(&g_fx, T1_ID, 1u, T1_TAG, T1_NAME, C1_ID, 1u,
                   "m2v.p04.scope.v1", &t1_before_v1, &diag);
    m2_check(&ctx, "fx1_type_v1_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = reg_checker(&g_fx, C2_ID, T1_ID, 2u, 0x2222C2C2ull, &c_before, &diag);
    m2_check(&ctx, "fx1_checker_C2_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = reg_type(&g_fx, T1_ID, 2u, T1_TAG, T1_NAME, C2_ID, 2u,
                   "m2v.p04.scope.v2", &t1_before_v2, &diag);
    m2_check(&ctx, "fx1_type_v2_registered_supersedes_v1",
             err == LV_OK && t1_before_v2.status == LV_TYPE_STATUS_REGISTERED,
             "err=%u reason=%d", err, (int)diag.reason);
    /* refresh the v1 snapshot: v2 registration marked v1 SUPERSEDED; the
     * exported/restored record must carry that exact state. */
    memset(&t1_before_v1, 0, sizeof(t1_before_v1));
    t1_before_v1.struct_size = (uint32_t)sizeof(t1_before_v1);
    err = g_fx.services.type_system->get_type(g_fx.services.type_system->ctx,
                                              T1_ID, 1u, &t1_before_v1, &diag);
    m2_check(&ctx, "fx1_v1_snapshot_refreshed_superseded",
             err == LV_OK && t1_before_v1.status == LV_TYPE_STATUS_SUPERSEDED,
             "err=%u status=%u", err, t1_before_v1.status);
    memset(&st1, 0, sizeof(st1));
    st1.struct_size = (uint32_t)sizeof(st1);
    g_fx.services.type_system->stats(g_fx.services.type_system->ctx, &st1, NULL);

    /* --- export size query / short buffer / determinism --- */
    {
        lv_bytes_out bo;
        lv_type_snapshot_info info;
        uint8_t small[64];
        memset(&bo, 0, sizeof(bo));
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        err = g_fx.services.type_system->export_snapshot(g_fx.services.type_system->ctx,
                                                         &bo, &info, &diag);
        m2_check(&ctx, "export_size_query_e_arena_full_required_len",
                 err == LV_E_ARENA_FULL && bo.len > 64u &&
                 diag.reason == LV_REASON_CAPACITY && diag.detail != NULL &&
                 strcmp(diag.detail, LVMPS_DETAIL_SNAPSHOT_SIZE) == 0 &&
                 info.snapshot_hash != 0u && info.type_count == st1.type_count &&
                 info.checker_count == st1.checker_count,
                 "err=%u len=%zu reason=%d detail=%s info_types=%u/%u info_checkers=%u/%u",
                 err, bo.len, (int)diag.reason, diag.detail ? diag.detail : "(null)",
                 info.type_count, st1.type_count, info.checker_count, st1.checker_count);
        memset(small, 0xAA, sizeof(small));
        memset(&bo, 0, sizeof(bo));
        bo.buf = small;
        bo.cap = sizeof(small);
        bo.len = 0u;
        err = g_fx.services.type_system->export_snapshot(g_fx.services.type_system->ctx,
                                                         &bo, &info, &diag);
        int untouched = 1, i;
        for (i = 0; i < (int)sizeof(small); i++) if (small[i] != 0xAAu) untouched = 0;
        m2_check(&ctx, "export_short_buffer_zero_partial_write",
                 err == LV_E_ARENA_FULL && bo.len > sizeof(small) && untouched,
                 "err=%u len=%zu untouched=%d", err, bo.len, untouched);
    }
    err = export_snap(&g_fx, &snap, &snap_len, &sinfo, &diag);
    m2_check(&ctx, "fx1_export_ok", err == LV_OK && snap != NULL && snap_len > 64u,
             "err=%u len=%zu reason=%d", err, snap_len, (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);
    {
        uint8_t *again = NULL; size_t again_len = 0u;
        lv_type_snapshot_info info2;
        err = export_snap(&g_fx, &again, &again_len, &info2, &diag);
        m2_check(&ctx, "export_deterministic_byte_identical",
                 err == LV_OK && again_len == snap_len && memcmp(again, snap, snap_len) == 0 &&
                 info2.snapshot_hash == sinfo.snapshot_hash &&
                 info2.generation == sinfo.generation,
                 "err=%u len=%zu/%zu hash=%llx/%llx", err, again_len, snap_len,
                 (unsigned long long)info2.snapshot_hash,
                 (unsigned long long)sinfo.snapshot_hash);
        free(again);
    }
    m2_check(&ctx, "independent_container_header_and_hashes_valid",
             check_snapshot_container(snap, snap_len, &diag) == 1 &&
             sinfo.type_count == st1.type_count && sinfo.checker_count == st1.checker_count &&
             rd_u64(snap + 40) == sinfo.payload_len && rd_u64(snap + 48) == sinfo.payload_hash &&
             rd_u64(snap + 56) == sinfo.snapshot_hash,
             "types=%u/%u checkers=%u/%u payload_len=%llu/%llu",
             sinfo.type_count, st1.type_count, sinfo.checker_count, st1.checker_count,
             (unsigned long long)rd_u64(snap + 40), (unsigned long long)sinfo.payload_len);

    /* ================= fixture 2: restore =================
     * The M2 decider plugin is a single instance per .so mapping; a fresh
     * fixture must load its own copy of the kplug artifacts (equivalent to a
     * new process loading the same plugin path). The source build artifacts
     * are never modified (copied to /var/tmp). */
    {
        char dir2[512];
        if (m2_fx_copy_plugin_dir(m2_plugin_dir(), dir2, sizeof(dir2)) != 0) {
            m2_check(&ctx, "fx2_plugin_copy_created", false, "copy failed");
            return m2_finish(&ctx);
        }
        err = m2_fx_start(&g_fx2, dir2, &diag);
    }
    m2_check(&ctx, "fx2_boot_committed", err == LV_OK, "err=%u (%s) reason=%d", err,
             lvmps_err_name(err), (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);

    /* export base-only snapshot and import it into fx2: idempotent, byte-stable */
    {
        uint8_t *s0 = NULL, *s0b = NULL; size_t l0 = 0u, l0b = 0u;
        lv_type_snapshot_info i0, i0b;
        lv_type_snapshot_import_result r0;
        lv_type_snapshot_import opts;
        memset(&r0, 0, sizeof(r0));
        memset(&opts, 0, sizeof(opts));
        err = export_snap(&g_fx2, &s0, &l0, &i0, &diag);
        m2_check(&ctx, "fx2_base_only_export_ok", err == LV_OK && s0 != NULL,
                 "err=%u len=%zu", err, l0);
        opts.struct_size = (uint32_t)sizeof(opts);
        r0.struct_size = (uint32_t)sizeof(r0);
        err = g_fx2.services.type_system->import_snapshot(g_fx2.services.type_system->ctx,
                                                          (lv_bytes_in){s0, l0}, &opts,
                                                          &r0, &diag);
        m2_check(&ctx, "base_only_import_idempotent_generation_stable",
                 err == LV_OK && r0.appended_types == 0u &&
                 r0.matched_types == i0.type_count && r0.status_updates == 0u &&
                 r0.new_current_types == 0u && r0.registry_generation == i0.generation,
                 "err=%u appended=%u matched=%u/%u new_cur=%u gen=%llu/%llu reason=%d",
                 err, r0.appended_types, r0.matched_types, i0.type_count,
                 r0.new_current_types, (unsigned long long)r0.registry_generation,
                 (unsigned long long)i0.generation, (int)diag.reason);
        err = export_snap(&g_fx2, &s0b, &l0b, &i0b, &diag);
        m2_check(&ctx, "same_binding_reimport_reexport_byte_identical",
                 err == LV_OK && l0b == l0 && memcmp(s0b, s0, l0) == 0,
                 "err=%u len=%zu/%zu eq=%d", err, l0b, l0,
                 (l0b == l0 && s0b != NULL && memcmp(s0b, s0, l0) == 0));
        free(s0); free(s0b);
    }

    /* register same user checkers on fx2 (their metadata must match snapshot) */
    err = reg_checker(&g_fx2, C1_ID, T1_ID, 1u, 0x1111C1C1ull, &c_rest, &diag);
    m2_check(&ctx, "fx2_checker_C1_reregistered_by_plugin_path", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = reg_checker(&g_fx2, C2_ID, T1_ID, 2u, 0x2222C2C2ull, &c_rest, &diag);
    m2_check(&ctx, "fx2_checker_C2_reregistered_by_plugin_path", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);

    /* VERIFY_ONLY plan on fx2: no mutation */
    {
        uint8_t *sb = NULL; size_t lb = 0u;
        lv_type_snapshot_info ib;
        lv_type_snapshot_import_result vr;
        lv_type_snapshot_import opts;
        uint8_t *sa = NULL; size_t la = 0u;
        lv_type_snapshot_info ia;
        memset(&vr, 0, sizeof(vr));
        memset(&opts, 0, sizeof(opts));
        opts.struct_size = (uint32_t)sizeof(opts);
        opts.flags = LV_TYPE_SNAPSHOT_IMPORT_VERIFY_ONLY;
        vr.struct_size = (uint32_t)sizeof(vr);
        err = export_snap(&g_fx2, &sb, &lb, &ib, &diag);
        lv_err verr = g_fx2.services.type_system->import_snapshot(
            g_fx2.services.type_system->ctx, (lv_bytes_in){snap, snap_len}, &opts, &vr, &diag);
        rs = diag.reason;
        lv_err eerr = export_snap(&g_fx2, &sa, &la, &ia, &diag);
        m2_check(&ctx, "verify_only_plans_without_mutation",
                 verr == LV_OK && vr.appended_types == 2u && vr.new_current_types == 1u &&
                 vr.registry_generation == ib.generation &&
                 eerr == LV_OK && la == lb && memcmp(sa, sb, lb) == 0,
                 "verr=%u (%s) reason=%d appended=%u new_cur=%u gen=%llu/%llu after_eq=%d",
                 verr, lvmps_err_name(verr), (int)rs, vr.appended_types,
                 vr.new_current_types, (unsigned long long)vr.registry_generation,
                 (unsigned long long)ib.generation,
                 (la == lb && memcmp(sa, sb, lb) == 0));
        free(sb); free(sa);
    }

    /* real import */
    {
        lv_type_snapshot_import_result ir;
        lv_type_snapshot_import opts;
        uint64_t gen_before = 0u;
        memset(&ir, 0, sizeof(ir));
        memset(&opts, 0, sizeof(opts));
        opts.struct_size = (uint32_t)sizeof(opts);
        ir.struct_size = (uint32_t)sizeof(ir);
        {
            uint8_t *tmp = NULL; size_t tl = 0u; lv_type_snapshot_info ti;
            export_snap(&g_fx2, &tmp, &tl, &ti, &diag);
            gen_before = ti.generation;
            free(tmp);
        }
        err = g_fx2.services.type_system->import_snapshot(g_fx2.services.type_system->ctx,
                                                          (lv_bytes_in){snap, snap_len}, &opts,
                                                          &ir, &diag);
        rs = diag.reason;
        m2_check(&ctx, "fx2_import_ok_counts_consistent",
                 err == LV_OK && ir.verified_checkers == sinfo.checker_count &&
                 ir.appended_types == 2u && ir.matched_types == 11u &&
                 ir.appended_types + ir.matched_types == sinfo.type_count &&
                 ir.status_updates == 0u && ir.new_current_types == 1u &&
                 ir.unchanged_current_types == 11u &&
                 ir.snapshot_generation == sinfo.generation &&
                 ir.snapshot_hash == sinfo.snapshot_hash &&
                 (ir.registry_generation == sinfo.generation ||
                  ir.registry_generation == (gen_before > sinfo.generation ?
                                             gen_before + 1u : sinfo.generation + 1u)),
                 "err=%u (%s) reason=%d verified=%u/%u appended=%u matched=%u/%u "
                 "status_upd=%u new_cur=%u unchanged=%u gen=%llu (before=%llu snap=%llu)",
                 err, lvmps_err_name(err), (int)rs, ir.verified_checkers,
                 sinfo.checker_count, ir.appended_types, ir.matched_types,
                 sinfo.type_count, ir.status_updates, ir.new_current_types,
                 ir.unchanged_current_types, (unsigned long long)ir.registry_generation,
                 (unsigned long long)gen_before, (unsigned long long)sinfo.generation);
    }

    /* record-by-record restore equality (same binding) */
    {
        int ok = 1;
        const char *bad = "";
        memset(&t_rest, 0, sizeof(t_rest));
        t_rest.struct_size = (uint32_t)sizeof(t_rest);
        err = g_fx2.services.type_system->get_type(g_fx2.services.type_system->ctx,
                                                   T1_ID, 1u, &t_rest, &diag);
        if (err != LV_OK || !rec_eq(&t_rest, &t1_before_v1)) {
            ok = 0; bad = "T1v1";
            snprintf(g_restore_diag, sizeof(g_restore_diag), "v1 err=%u detail=%s", err, diag.detail ? diag.detail : "(null)");
        }
        memset(&t_rest, 0, sizeof(t_rest));
        t_rest.struct_size = (uint32_t)sizeof(t_rest);
        err = g_fx2.services.type_system->get_type(g_fx2.services.type_system->ctx,
                                                   T1_ID, 2u, &t_rest, &diag);
        if (err != LV_OK || !rec_eq(&t_rest, &t1_before_v2)) {
            ok = 0; bad = "T1v2";
            snprintf(g_restore_diag, sizeof(g_restore_diag), "v2 err=%u (%s) reason=%d detail=%s why=%s", err, lvmps_err_name(err), (int)diag.reason, diag.detail ? diag.detail : "(null)", g_rec_why);
        }
        memset(&t_rest, 0, sizeof(t_rest));
        err = g_fx2.services.type_system->get_current_type(g_fx2.services.type_system->ctx,
                                                           T1_ID, &t_rest, &diag);
        if (err != LV_OK || !rec_eq(&t_rest, &t1_before_v2)) { ok = 0; bad = "current"; }
        memset(&c_rest, 0, sizeof(c_rest));
        c_rest.struct_size = (uint32_t)sizeof(c_rest);
        err = g_fx2.services.type_system->get_checker(g_fx2.services.type_system->ctx,
                                                      C1_ID, 1u, &c_rest, &diag);
        if (err != LV_OK || c_rest.content_hash != 0x1111C1C1ull ||
            c_rest.type_id != T1_ID || c_rest.type_version != 1u) { ok = 0; bad = "checker"; }
        {
            lv_type_root_info ri;
            memset(&ri, 0, sizeof(ri));
            ri.struct_size = (uint32_t)sizeof(ri);
            err = g_fx2.services.type_system->resolve_root(g_fx2.services.type_system->ctx,
                                                           T1_ID, 1u, &ri, &diag);
            if (err != LV_OK || ri.depth != 1u || ri.root_type_id != LV_BASE_TYPE_MEMORY) {
                ok = 0; bad = "root";
            }
        }
        m2_check(&ctx, "restore_same_binding_records_equal", ok, "mismatch=%s why=%s %s", bad, g_rec_why, g_restore_diag);
    }
    /* same binding -> payload bytes identical to fx1 (generation may differ) */
    {
        uint8_t *s2 = NULL; size_t l2 = 0u; lv_type_snapshot_info i2;
        err = export_snap(&g_fx2, &s2, &l2, &i2, &diag);
        int payload_eq = 0;
        if (err == LV_OK && s2 != NULL && rd_u64(s2 + 40) == rd_u64(snap + 40) &&
            l2 == snap_len) {
            payload_eq = memcmp(s2 + 64, snap + 64, (size_t)rd_u64(snap + 40)) == 0;
        }
        m2_check(&ctx, "restored_registry_payload_canonical_bytes_identical",
                 err == LV_OK && check_snapshot_container(s2, l2, &diag) == 1 && payload_eq,
                 "err=%u len=%zu/%zu payload_eq=%d gen=%llu/%llu", err, l2, snap_len,
                 payload_eq, (unsigned long long)(s2 ? rd_u64(s2 + 24) : 0),
                 (unsigned long long)rd_u64(snap + 24));
        free(s2);
    }
    /* TypePin from fx1 verifies on restored fx2 */
    {
        lv_type_pin pin;
        lv_type_record pinned;
        memset(&pin, 0, sizeof(pin));
        pin.struct_size = (uint32_t)sizeof(pin);
        pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
        pin.type_id = T1_ID;
        pin.type_version = 1u;
        pin.content_hash = t1_before_v1.content_hash;
        memset(&pinned, 0, sizeof(pinned));
        err = g_fx2.services.type_system->verify_type_pin(g_fx2.services.type_system->ctx,
                                                          &pin, &pinned, &diag);
        m2_check(&ctx, "restored_pin_verifies_old_binding_not_latest",
                 err == LV_OK && pinned.type_version == 1u &&
                 pinned.checker.checker_version == 1u &&
                 pinned.content_hash == t1_before_v1.content_hash,
                 "err=%u v=%llu checker_v=%u", err,
                 (unsigned long long)pinned.type_version, pinned.checker.checker_version);
    }

    /* --- idempotent re-import --- */
    {
        lv_type_snapshot_import_result ir;
        lv_type_snapshot_import opts;
        uint8_t *s_before = NULL, *s_after = NULL; size_t lb = 0u, la = 0u;
        lv_type_snapshot_info ib, ia;
        memset(&ir, 0, sizeof(ir));
        memset(&opts, 0, sizeof(opts));
        opts.struct_size = (uint32_t)sizeof(opts);
        ir.struct_size = (uint32_t)sizeof(ir);
        export_snap(&g_fx2, &s_before, &lb, &ib, &diag);
        err = g_fx2.services.type_system->import_snapshot(g_fx2.services.type_system->ctx,
                                                          (lv_bytes_in){snap, snap_len}, &opts,
                                                          &ir, &diag);
        export_snap(&g_fx2, &s_after, &la, &ia, &diag);
        m2_check(&ctx, "reimport_idempotent_no_generation_change",
                 err == LV_OK && ir.appended_types == 0u &&
                 ir.matched_types == sinfo.type_count && ir.status_updates == 0u &&
                 ir.new_current_types == 0u && ia.generation == ib.generation &&
                 la == lb && memcmp(s_after, s_before, lb) == 0,
                 "err=%u appended=%u matched=%u status_upd=%u new_cur=%u gen=%llu/%llu len=%zu/%zu eq=%d",
                 err, ir.appended_types, ir.matched_types, ir.status_updates,
                 ir.new_current_types, (unsigned long long)ia.generation,
                 (unsigned long long)ib.generation, la, lb,
                 (la == lb && memcmp(s_after, s_before, lb) == 0));
        free(s_before); free(s_after);
    }

    /* ================= conflict: snapshot would reactivate non-current ============ */
    name_cnt = find_all(snap, snap_len, T1_NAME, name_offs, 16);
    {
        int v1_at = -1, v2_at = -1, i;
        for (i = 0; i < name_cnt; i++) {
            size_t np = name_offs[i];
            if (np < 28u) continue;
            if (rd_u64(snap + np - 28u) != T1_ID) continue;
            if (rd_u64(snap + np - 20u) == 1u) v1_at = (int)np;
            if (rd_u64(snap + np - 20u) == 2u) v2_at = (int)np;
        }
        m2_check(&ctx, "independent_parser_locates_type_records",
                 name_cnt >= 2 && v1_at > 0 && v2_at > 0,
                 "name_occurrences=%d v1=%d v2=%d", name_cnt, v1_at, v2_at);
        if (v1_at > 0 && v2_at > 0) {
            uint8_t *sc = (uint8_t *)malloc(snap_len);
            memcpy(sc, snap, snap_len);
            /* current = v1, superseded = v2: a shape that would reactivate v1 */
            wr_u32(sc + v1_at - 36, LV_TYPE_STATUS_REGISTERED);
            wr_u32(sc + v2_at - 36, LV_TYPE_STATUS_SUPERSEDED);
            wr_u64(sc + 24, rd_u64(sc + 24) + 10u); /* newer generation claim */
            wr_u64(sc + 48, lvmps_fnv1a64(sc + 64, (size_t)rd_u64(sc + 40)));
            {
                uint64_t h = 14695981039346656037ull; size_t k;
                for (k = 0u; k < 56u; k++) { h ^= sc[k]; h *= 1099511628211ull; }
                for (k = 0u; k < (size_t)rd_u64(sc + 40); k++) {
                    h ^= sc[64u + k]; h *= 1099511628211ull;
                }
                wr_u64(sc + 56, h);
            }
            {
                int hok = check_snapshot_container(sc, snap_len, &diag);
                m2_check(&ctx, "crafted_conflict_snapshot_hashes_valid", hok == 1,
                         "independent FNV recomputation of payload_hash/snapshot_hash valid=%d", hok);
            }
            {
                uint8_t *s_before = NULL; size_t lb = 0u; lv_type_snapshot_info ib;
                uint8_t *s_after = NULL; size_t la = 0u; lv_type_snapshot_info ia;
                p04_rej r;
                export_snap(&g_fx2, &s_before, &lb, &ib, &diag);
                r = import_expect(&g_fx2, sc, snap_len, 0u, 0u, 0u, 0, 0, 0, 0, 0, 0);
                export_snap(&g_fx2, &s_after, &la, &ia, &diag);
                m2_check(&ctx, "reactivation_or_divergent_current_rejected_conflict",
                         r.err == LV_E_TYPE_MISMATCH &&
                         r.reason == LV_REASON_VERSION_MISMATCH &&
                         detail_ok(&r, LVMPS_DETAIL_SNAPSHOT_CONFLICT, NULL) &&
                         la == lb && memcmp(s_after, s_before, lb) == 0,
                         "err=%u (%s) reason=%d detail=%s state_unchanged=%d len=%zu/%zu gen=%llu/%llu",
                         r.err, lvmps_err_name(r.err), (int)r.reason,
                         r.detail ? r.detail : "(null)",
                         (la == lb && memcmp(s_after, s_before, lb) == 0), lb, la,
                         (unsigned long long)ib.generation, (unsigned long long)ia.generation);
                free(s_before); free(s_after);
            }
            free(sc);
        }
    }

    /* ================= old snapshot cannot roll back current ================= */
    {
        /* register v3: checker C3 + type v3, so current becomes v3 */
        uint8_t *s_before_v3 = NULL; size_t lb3 = 0u; lv_type_snapshot_info ib3;
        lv_type_snapshot_info i_after;
        uint8_t *s_after = NULL; size_t la = 0u;
        lv_type_snapshot_import_result ir;
        lv_type_snapshot_import opts;
        lv_type_record cur, v2;
        uint64_t gen_cur = 0u;
        memset(&ir, 0, sizeof(ir));
        memset(&opts, 0, sizeof(opts));
        opts.struct_size = (uint32_t)sizeof(opts);
        ir.struct_size = (uint32_t)sizeof(ir);
        export_snap(&g_fx2, &s_before_v3, &lb3, &ib3, &diag);
        gen_cur = ib3.generation;
        err = reg_checker(&g_fx2, C3_ID, T1_ID, 3u, 0x3333C3C3ull, &c_rest, &diag);
        m2_check(&ctx, "fx2_checker_C3_registered", err == LV_OK,
                 "err=%u reason=%d", err, (int)diag.reason);
        err = reg_type(&g_fx2, T1_ID, 3u, T1_TAG, T1_NAME, C3_ID, 3u,
                       "m2v.p04.scope.v3", &t_rest, &diag);
        m2_check(&ctx, "fx2_type_v3_registered_current", err == LV_OK &&
                 t_rest.status == LV_TYPE_STATUS_REGISTERED,
                 "err=%u reason=%d", err, (int)diag.reason);
        /* current generation after v3 registration (state that must stay unchanged) */
        {
            uint8_t *stmp = NULL; size_t sl = 0u; lv_type_snapshot_info sgen;
            export_snap(&g_fx2, &stmp, &sl, &sgen, &diag);
            gen_cur = sgen.generation;
            free(stmp);
        }
        /* import snapshot that predates v3: R=v3 not in snapshot -> keep R, no rollback */
        err = g_fx2.services.type_system->import_snapshot(
            g_fx2.services.type_system->ctx,
            (lv_bytes_in){s_before_v3, lb3}, &opts, &ir, &diag);
        rs = diag.reason;
        {
            char dtmp[128];
            snprintf(dtmp, sizeof(dtmp), "%s", diag.detail ? diag.detail : "(null)");
            snprintf(g_no_rollback_diag, sizeof(g_no_rollback_diag), "detail=%s", dtmp);
        }
        memset(&cur, 0, sizeof(cur));
        err = err == LV_OK ? g_fx2.services.type_system->get_current_type(
                                 g_fx2.services.type_system->ctx, T1_ID, &cur, &diag)
                           : err;
        memset(&v2, 0, sizeof(v2));
        if (err == LV_OK) {
            err = g_fx2.services.type_system->get_type(g_fx2.services.type_system->ctx,
                                                       T1_ID, 2u, &v2, &diag);
        }
        m2_check(&ctx, "old_snapshot_keeps_current_no_rollback_no_reactivation",
                 err == LV_OK && cur.type_version == 3u &&
                 cur.status == LV_TYPE_STATUS_REGISTERED &&
                 v2.status == LV_TYPE_STATUS_SUPERSEDED &&
                 ir.new_current_types == 0u && ir.status_updates == 0u,
                 "err=%u (%s) %s current_v=%llu status=%u v2_status=%u new_cur=%u status_upd=%u",
                 err, lvmps_err_name(err), g_no_rollback_diag,
                 (unsigned long long)cur.type_version, cur.status, v2.status,
                 ir.new_current_types, ir.status_updates);
        export_snap(&g_fx2, &s_after, &la, &i_after, &diag);
        m2_check(&ctx, "post_import_generation_unchanged_when_nothing_changed",
                 i_after.generation == gen_cur,
                 "generation=%llu current_before_import=%llu snapshot_gen=%llu",
                 (unsigned long long)i_after.generation,
                 (unsigned long long)gen_cur,
                 (unsigned long long)ib3.generation);
        free(s_before_v3); free(s_after);
    }

    /* ================= tamper / forgery matrix (state must stay unchanged) ====== */
    {
        uint8_t *base = NULL; size_t blen = 0u; lv_type_snapshot_info bi;
        uint8_t *cur = NULL; size_t clen = 0u;
        export_snap(&g_fx2, &base, &blen, &bi, &diag);
        cur = (uint8_t *)malloc(blen + 8u);
        memcpy(cur, base, blen);
        clen = blen;
        /* helper macro-ish: run one tamper case and compare state bytes */
        #define TAMPER_CASE(NAME, MUTATION, E1, R1, D1, D2) do { \
            uint8_t *s_b = NULL; size_t lb = 0u; lv_type_snapshot_info ib; \
            uint8_t *s_a = NULL; size_t la = 0u; lv_type_snapshot_info ia; \
            p04_rej rr; \
            export_snap(&g_fx2, &s_b, &lb, &ib, &diag); \
            { MUTATION; } \
            rr = import_expect(&g_fx2, cur, clen, 0u, 0u, 0u, E1, R1, D1, 0, 0, D2); \
            export_snap(&g_fx2, &s_a, &la, &ia, &diag); \
            m2_check(&ctx, NAME, \
                     rr.err == E1 && (R1 == 0 || rr.reason == R1) && \
                     detail_ok(&rr, D1, D2) && \
                     la == lb && memcmp(s_a, s_b, lb) == 0, \
                     "err=%u (%s) reason=%d detail=%s state_unchanged=%d len=%zu/%zu gen=%llu/%llu", \
                     rr.err, lvmps_err_name(rr.err), (int)rr.reason, \
                     rr.detail ? rr.detail : "(null)", \
                     (la == lb && memcmp(s_a, s_b, lb) == 0), lb, la, \
                     (unsigned long long)ib.generation, (unsigned long long)ia.generation); \
            free(s_b); free(s_a); \
        } while (0)

        TAMPER_CASE("tamper_bad_magic_rejected",
                    { memcpy(cur, base, blen); clen = blen; cur[0] = 'X'; },
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_MAGIC, NULL);
        TAMPER_CASE("tamper_bad_format_version_rejected",
                    { memcpy(cur, base, blen); clen = blen; wr_u32(cur + 8, 2u);
                      wr_u64(cur + 56, lvmps_fnv1a64(cur, 56u)); },
                    LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_VERSION, NULL);
        TAMPER_CASE("tamper_bad_schema_version_rejected",
                    { memcpy(cur, base, blen); clen = blen; wr_u32(cur + 12, 2u); },
                    LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_VERSION, NULL);
        TAMPER_CASE("tamper_bad_type_contract_rejected",
                    { memcpy(cur, base, blen); clen = blen; wr_u32(cur + 16, 2u); },
                    LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_VERSION, NULL);
        TAMPER_CASE("tamper_header_flags_nonzero_rejected",
                    { memcpy(cur, base, blen); clen = blen; wr_u32(cur + 20, 1u);
                      wr_u64(cur + 56, lvmps_fnv1a64(cur, 56u)); },
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_MALFORMED, NULL);
        TAMPER_CASE("tamper_truncated_rejected",
                    { memcpy(cur, base, blen); clen = blen - 1u; },
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_MALFORMED, LVMPS_DETAIL_SNAPSHOT_HASH);
        TAMPER_CASE("tamper_trailing_byte_rejected",
                    { memcpy(cur, base, blen); clen = blen; cur[blen] = 0x5Au; clen = blen + 1u; },
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_MALFORMED, LVMPS_DETAIL_SNAPSHOT_HASH);
        TAMPER_CASE("tamper_payload_byte_without_rehash_rejected_hash",
                    { memcpy(cur, base, blen); clen = blen; cur[64u + 3u] ^= 0x01u; },
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_HASH, LVMPS_DETAIL_SNAPSHOT_MALFORMED);
        TAMPER_CASE("tamper_payload_hash_field_rejected",
                    { memcpy(cur, base, blen); clen = blen; cur[48] ^= 0x01u; },
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_HASH, NULL);
        TAMPER_CASE("tamper_snapshot_hash_field_rejected",
                    { memcpy(cur, base, blen); clen = blen; cur[56] ^= 0x01u; },
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_HASH, NULL);
        TAMPER_CASE("tamper_payload_hash_and_snapshot_hash_stale_rejected",
                    { memcpy(cur, base, blen); clen = blen; cur[64u + 5u] ^= 0x40u; },
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_HASH, LVMPS_DETAIL_SNAPSHOT_MALFORMED);

        /* record-level tamper with recomputed outer hashes: change a type
         * content_hash (independent parser locates it) -> snapshot.record */
        name_cnt = find_all(base, blen, T1_NAME, name_offs, 16);
        {
            int v3_at = -1, i;
            for (i = 0; i < name_cnt; i++) {
                if (name_offs[i] >= 28u && rd_u64(base + name_offs[i] - 28u) == T1_ID &&
                    rd_u64(base + name_offs[i] - 20u) == 3u) v3_at = (int)name_offs[i];
            }
            m2_check(&ctx, "parser_locates_v3_record_for_content_hash_tamper", v3_at > 0,
                     "v3_at=%d", v3_at);
            if (v3_at > 0) {
                TAMPER_CASE("tamper_type_content_hash_with_valid_outer_hashes_rejected_record",
                    { memcpy(cur, base, blen); clen = blen;
                      cur[v3_at - 12] ^= 0x01u;
                      wr_u64(cur + 48, lvmps_fnv1a64(cur + 64, (size_t)rd_u64(cur + 40)));
                      { uint64_t h = 14695981039346656037ull; size_t k;
                        for (k = 0u; k < 56u; k++) { h ^= cur[k]; h *= 1099511628211ull; }
                        for (k = 0u; k < (size_t)rd_u64(cur + 40); k++) {
                          h ^= cur[64u + k]; h *= 1099511628211ull; }
                        wr_u64(cur + 56, h); } },
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_RECORD, NULL);
            }
        }
        /* record-level tamper: corrupt model bytes and recompute outer hashes ->
         * snapshot.record (model hash mismatch) */
        {
            /* find the model bytes via the v1 name occurrence: model is before name.
             * Instead locate the unique scope string "m2v.p04.scope.v3" and flip it;
             * model hash was computed over model bytes which include the scope text. */
            size_t offs[8];
            int n = find_all(base, blen, "m2v.p04.scope.v3", offs, 8);
            m2_check(&ctx, "parser_locates_model_scope_text", n >= 1, "found=%d", n);
            if (n >= 1) {
                TAMPER_CASE("tamper_model_bytes_with_valid_outer_hashes_rejected_record",
                    { memcpy(cur, base, blen); clen = blen;
                      cur[offs[0]] = (uint8_t)'X';
                      wr_u64(cur + 48, lvmps_fnv1a64(cur + 64, (size_t)rd_u64(cur + 40)));
                      { uint64_t h = 14695981039346656037ull; size_t k;
                        for (k = 0u; k < 56u; k++) { h ^= cur[k]; h *= 1099511628211ull; }
                        for (k = 0u; k < (size_t)rd_u64(cur + 40); k++) {
                          h ^= cur[64u + k]; h *= 1099511628211ull; }
                        wr_u64(cur + 56, h); } },
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_DETAIL_SNAPSHOT_RECORD, LVMPS_DETAIL_SNAPSHOT_MALFORMED);
            }
        }
        #undef TAMPER_CASE
        free(base); free(cur);
    }

    /* ================= fixture 3: missing/mismatched checker rejected ============ */
    {
        char dir3[512];
        if (m2_fx_copy_plugin_dir(m2_plugin_dir(), dir3, sizeof(dir3)) != 0) {
            m2_check(&ctx, "fx3_plugin_copy_created", false, "copy failed");
            return m2_finish(&ctx);
        }
        err = m2_fx_start(&g_fx3, dir3, &diag);
    }
    m2_check(&ctx, "fx3_boot_committed", err == LV_OK, "err=%u (%s) reason=%d", err,
             lvmps_err_name(err), (int)diag.reason);
    if (err == LV_OK) {
        p04_rej r;
        uint8_t *s_b = NULL, *s_a = NULL; size_t lb = 0u, la = 0u;
        lv_type_snapshot_info ib, ia;
        export_snap(&g_fx3, &s_b, &lb, &ib, &diag);
        r = import_expect(&g_fx3, snap, snap_len, 0u, 0u, 0u, 0, 0, 0, 0, 0, 0);
        export_snap(&g_fx3, &s_a, &la, &ia, &diag);
        m2_check(&ctx, "snapshot_with_registered_checkers_missing_rejected_checker",
                 r.err == LV_E_TYPE_MISMATCH && r.reason == LV_REASON_MISSING_COVERAGE &&
                 detail_ok(&r, LVMPS_DETAIL_SNAPSHOT_CHECKER, NULL) &&
                 la == lb && memcmp(s_a, s_b, lb) == 0,
                 "err=%u (%s) reason=%d detail=%s state_unchanged=%d",
                 r.err, lvmps_err_name(r.err), (int)r.reason,
                 r.detail ? r.detail : "(null)",
                 (la == lb && memcmp(s_a, s_b, lb) == 0));
        free(s_b); free(s_a);
        /* register C1 with wrong content hash -> metadata mismatch -> snapshot.checker */
        err = reg_checker(&g_fx3, C1_ID, T1_ID, 1u, 0xBAD0BAD0ull, &c_rest, &diag);
        m2_check(&ctx, "fx3_mismatched_checker_C1_registered", err == LV_OK,
                 "err=%u reason=%d", err, (int)diag.reason);
        r = import_expect(&g_fx3, snap, snap_len, 0u, 0u, 0u, 0, 0, 0, 0, 0, 0);
        m2_check(&ctx, "snapshot_checker_metadata_mismatch_rejected_checker",
                 r.err == LV_E_TYPE_MISMATCH && r.reason == LV_REASON_TYPE_MISMATCH &&
                 detail_ok(&r, LVMPS_DETAIL_SNAPSHOT_CHECKER, NULL),
                 "err=%u (%s) reason=%d detail=%s",
                 r.err, lvmps_err_name(r.err), (int)r.reason,
                 r.detail ? r.detail : "(null)");
    }

    /* ================= preconditions (generation/hash) ================= */
    {
        p04_rej r;
        r = import_expect(&g_fx2, snap, snap_len, 0u, 12345u, 0u, 0, 0, 0, 0, 0, 0);
        m2_check(&ctx, "expected_generation_mismatch_rejected_conflict",
                 r.err == LV_E_TYPE_MISMATCH && r.reason == LV_REASON_VERSION_MISMATCH &&
                 detail_ok(&r, LVMPS_DETAIL_SNAPSHOT_CONFLICT, NULL),
                 "err=%u (%s) reason=%d detail=%s", r.err, lvmps_err_name(r.err),
                 (int)r.reason, r.detail ? r.detail : "(null)");
        r = import_expect(&g_fx2, snap, snap_len, 0u, 0u, 0xDEADBEEFull, 0, 0, 0, 0, 0, 0);
        m2_check(&ctx, "expected_snapshot_hash_mismatch_rejected_conflict",
                 r.err == LV_E_TYPE_MISMATCH && r.reason == LV_REASON_VERSION_MISMATCH &&
                 detail_ok(&r, LVMPS_DETAIL_SNAPSHOT_CONFLICT, NULL),
                 "err=%u (%s) reason=%d detail=%s", r.err, lvmps_err_name(r.err),
                 (int)r.reason, r.detail ? r.detail : "(null)");
        /* bad args: reserved non-zero / bad struct size */
        {
            lv_type_snapshot_import opts;
            lv_type_snapshot_import_result res;
            memset(&opts, 0, sizeof(opts));
            memset(&res, 0, sizeof(res));
            opts.struct_size = 8u;
            res.struct_size = (uint32_t)sizeof(res);
            r.err = g_fx2.services.type_system->import_snapshot(
                g_fx2.services.type_system->ctx, (lv_bytes_in){snap, snap_len},
                &opts, &res, &diag);
            m2_check(&ctx, "import_bad_struct_size_e_internal",
                     r.err == LV_E_INTERNAL,
                     "err=%u reason=%d", r.err, (int)diag.reason);
        }
    }

    /* ================= final state counts ================= */
    memset(&st2, 0, sizeof(st2));
    st2.struct_size = (uint32_t)sizeof(st2);
    g_fx2.services.type_system->stats(g_fx2.services.type_system->ctx, &st2, NULL);
    m2_check(&ctx, "fx2_final_registry_has_base_plus_versions",
             st2.type_count == 11u + 3u && st2.checker_count == st1.checker_count + 1u,
             "types=%u checkers=%u (expected %u/%u)", st2.type_count,
             st2.checker_count, 14u, st1.checker_count + 1u);
    memset(&st3, 0, sizeof(st3));
    st3.struct_size = (uint32_t)sizeof(st3);
    g_fx3.services.type_system->stats(g_fx3.services.type_system->ctx, &st3, NULL);
    m2_check(&ctx, "fx3_rejected_imports_left_base_only_state",
             st3.type_count == 11u,
             "types=%u (expected 11 base only)", st3.type_count);

    free(snap); free(snap2); free(snap_after); free(snap_before);
    (void)snap2_len; (void)snap_after_len; (void)snap_before_len; (void)sinfo2;
    return m2_finish(&ctx);
}

/* M10 WP-09 independent probe A: derived type registration governance.
 *
 * MPS-14/42 C3 slice.  Public ABI + M2 independent fixture/model only.  Oracle:
 * D13 v1.11 5.4/7.x/12, P-013 C3, frozen kernel/type.h (M10 C3) API version 3.
 * No implementation source/test/expected table is included or consulted.
 */
#include "m2_helpers.h"
#include "wp09_util.h"

#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/judge.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WP09_D1_ID UINT64_C(0x5A10)
#define WP09_D2_ID UINT64_C(0x5A20)
#define WP09_D5_ID UINT64_C(0x5A77)
#define WP09_C1_ID "user.wp09.derived.checker.C1"

static m2_fixture g_fx;

static void ck_err(m2_ctx *ctx, const char *name, lv_err err,
                   const lv_diag *diag, lv_err want_err, lv_reason want_reason,
                   const char *want_detail) {
    char got[420];
    char want[260];
    wp09_fmt_diag(diag, err, got, sizeof(got));
    (void)snprintf(want, sizeof(want), "want err=%d reason=%d detail=%s",
                   (int)want_err, (int)want_reason,
                   want_detail != NULL ? want_detail : "(any)");
    m2_check(ctx, name,
             wp09_err_is(err, diag, want_err, want_reason, want_detail),
             "%s; %s", got, want);
}

static void stats_get(m2_fixture *fx, lv_type_system_stats *st) {
    memset(st, 0, sizeof(*st));
    st->struct_size = (uint32_t)sizeof(*st);
    (void)fx->services.type_system->stats(fx->services.type_system->ctx, st, NULL);
}

static int export_bytes(m2_fixture *fx, uint8_t **buf, size_t *len) {
    lv_diag d;
    memset(&d, 0, sizeof(d));
    return wp09_export_alloc(fx->services.type_system, buf, len, NULL, &d) == LV_OK &&
           *buf != NULL && *len > 64u;
}

static int export_equals(m2_fixture *fx, const uint8_t *ref, size_t reflen,
                         char *why, size_t whycap) {
    uint8_t *cur = NULL;
    size_t curlen = 0u;
    int ok;
    if (!export_bytes(fx, &cur, &curlen)) {
        (void)snprintf(why, whycap, "export failed");
        return 0;
    }
    ok = curlen == reflen && memcmp(cur, ref, reflen) == 0;
    if (!ok) (void)snprintf(why, whycap, "bytes differ len=%zu/%zu", curlen, reflen);
    else why[0] = '\0';
    free(cur);
    return ok;
}

static const lv_decider *find_cic_decider(m2_fixture *fx) {
    uint32_t i;
    uint64_t id;
    for (i = 0u; i < fx->initial_count; ++i) {
        if (fx->initial_records[i].plugin_id != NULL &&
            strcmp(fx->initial_records[i].plugin_id, "kplug.decider_cic") == 0) {
            void *sym = NULL;
            if (lvmps_plugin_loader_resolve(fx->loader, fx->initial_records[i].load_id,
                                            "lvmps_decider_cic_v1", &sym) == LV_OK &&
                sym != NULL) {
                const lv_decider *(*fn)(void) = (const lv_decider *(*)(void))sym;
                return fn();
            }
        }
    }
    for (id = 1u; id < 512u; ++id) {
        lv_plugin_load_record rec;
        memset(&rec, 0, sizeof(rec));
        if (lvmps_plugin_loader_get(fx->loader, id, &rec) == LV_OK &&
            rec.plugin_id != NULL && strcmp(rec.plugin_id, "kplug.decider_cic") == 0) {
            void *sym = NULL;
            if (lvmps_plugin_loader_resolve(fx->loader, rec.load_id,
                                            "lvmps_decider_cic_v1", &sym) == LV_OK &&
                sym != NULL) {
                const lv_decider *(*fn)(void) = (const lv_decider *(*)(void))sym;
                return fn();
            }
        }
    }
    return NULL;
}

typedef struct wp09_fail_decider {
    lv_decider d;
    uint32_t mode; /* 1 = UNDECIDABLE, 2 = PROBLEM */
} wp09_fail_decider;

static lv_err wp09_fail_decide(void *ctx, const lv_judge_request *request,
                               lv_verdict *out) {
    wp09_fail_decider *w = (wp09_fail_decider *)ctx;
    (void)request;
    if (w == NULL || out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->status = LV_OK;
    out->flags = 0u;
    if (w->mode == 1u) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->reason = LV_REASON_UNDECIDABLE;
    } else {
        out->verdict = LV_TRI_PROBLEM;
        out->reason = LV_REASON_TYPE_MISMATCH;
    }
    return LV_OK;
}

static void fail_decider_init(wp09_fail_decider *w, const lv_decider *orig,
                              uint32_t mode) {
    memset(w, 0, sizeof(*w));
    w->d = *orig;
    w->mode = mode;
    w->d.ctx = w;
    w->d.decide = wp09_fail_decide;
}

static uint64_t find_other_base(m2_fixture *fx, uint64_t *out_ver) {
    const lv_base_type_entry *ents = NULL;
    uint32_t n = 0u, i;
    if (lvmps_base_type_catalog(&ents, &n) != LV_OK) return 0u;
    for (i = 0u; i < n; ++i) {
        lv_type_record rec;
        lv_diag d;
        if (ents[i].type_id == (uint64_t)LV_BASE_TYPE_MEMORY) continue;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        memset(&d, 0, sizeof(d));
        if (fx->services.type_system->get_type(fx->services.type_system->ctx,
                                               ents[i].type_id, 1u, &rec, &d) == LV_OK) {
            if (out_ver != NULL) *out_ver = rec.type_version;
            return ents[i].type_id;
        }
    }
    return 0u;
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_err err;
    const lv_type_system_ops *ts;
    lv_type_system_stats st0, st1, st2;
    lv_type_record base_rec, d1rec, d2rec, after;
    lv_checker_record c1rec;
    lv_check_view_filter vf;
    lv_check_view_info vi;
    uint8_t *ref = NULL, *ref2 = NULL, *ref3 = NULL, *ref4 = NULL;
    size_t reflen = 0u, ref2len = 0u, ref3len = 0u, ref4len = 0u;
    wp09_derived_parts parts;
    wp09_derived_spec spec;
    lv_type_derived_registration dr;
    uint64_t other_base = 0u, other_ver = 1u;
    const char *c1 = WP09_C1_ID;
    uint64_t c1_hash = wp09_fnv1a((const uint8_t *)WP09_C1_ID, strlen(WP09_C1_ID));
    char why[200];

    m2_init(&ctx, "M10-WP09-DERIVED", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);

    err = m2_fx_start(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "fixture_boot_committed", err == LV_OK,
             "err=%d reason=%d detail=%s", (int)err, (int)diag.reason,
             diag.detail ? diag.detail : "(null)");
    if (err != LV_OK) return m2_finish(&ctx);
    ts = g_fx.services.type_system;
    m2_check(&ctx, "api_version_and_new_ops",
             ts != NULL && ts->api_version == 3u && ts->struct_size == (uint32_t)sizeof(*ts) &&
             LVMPS_TYPE_SYSTEM_API_VERSION == 3u && LVMPS_TYPE_SYSTEM_API_VERSION_M2 == 2u &&
             ts->register_derived_type != NULL && ts->compare_snapshot != NULL,
             "api=%u size=%u new=%p/%p",
             ts ? ts->api_version : 0u, ts ? ts->struct_size : 0u,
             ts ? (void *)ts->register_derived_type : NULL,
             ts ? (void *)ts->compare_snapshot : NULL);
    stats_get(&g_fx, &st0);
    memset(&base_rec, 0, sizeof(base_rec));
    base_rec.struct_size = (uint32_t)sizeof(base_rec);
    err = ts->get_type(ts->ctx, (uint64_t)LV_BASE_TYPE_MEMORY, 1u, &base_rec, &diag);
    other_base = find_other_base(&g_fx, &other_ver);
    m2_check(&ctx, "base_roots_ready",
             err == LV_OK && st0.sealed == 1u && st0.type_count >= 4u &&
             st0.checker_count >= 4u && base_rec.model.bytes != NULL &&
             base_rec.model.len > 0u && other_base != 0u,
             "get=%d sealed=%u types=%u checkers=%u model=%zu other_base=0x%llx",
             (int)err, st0.sealed, st0.type_count, st0.checker_count,
             base_rec.model.len, (unsigned long long)other_base);
    if (other_base == 0u) other_base = (uint64_t)LV_BASE_TYPE_CPU;

    /* ---- valid explicit-checker derivation from the base.memory root ---- */
    memset(&c1rec, 0, sizeof(c1rec));
    c1rec.struct_size = (uint32_t)sizeof(c1rec);
    err = wp09_register_checker(ts, c1, WP09_D1_ID, 1u, UINT64_C(0xC1C1C1C1AA01),
                                m2_check_legal, NULL, &c1rec, &diag);
    ck_err(&ctx, "checker_C1_registered_bound_to_D1", err, &diag, LV_OK,
           LV_REASON_NONE, NULL);
    memset(&spec, 0, sizeof(spec));
    spec.parent_id = (uint64_t)LV_BASE_TYPE_MEMORY; spec.parent_ver = 1u;
    spec.type_id = WP09_D1_ID; spec.type_ver = 1u; spec.tag = 0x5A10u;
    spec.inherit = 0u; spec.name = "user.wp09.type.D1";
    spec.summary = "wp09 derived scope D1";
    spec.checker_id = c1; spec.checker_hash = c1_hash; spec.checker_ver = 1u;
    spec.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; spec.member_ver = 1u;
    wp09_derived_fill(&dr, &parts, &spec);
    memset(&d1rec, 0, sizeof(d1rec));
    stats_get(&g_fx, &st1);
    err = ts->register_derived_type(ts->ctx, &dr, &d1rec, &diag);
    stats_get(&g_fx, &st2);
    ck_err(&ctx, "derived_D1_explicit_checker_registered", err, &diag, LV_OK,
           LV_REASON_NONE, NULL);
    m2_check(&ctx, "derived_D1_record_and_stats",
             err == LV_OK && d1rec.type_id == WP09_D1_ID && d1rec.type_version == 1u &&
             d1rec.origin == (uint32_t)LV_TYPE_ORIGIN_USER &&
             d1rec.status == (uint32_t)LV_TYPE_STATUS_REGISTERED &&
             d1rec.handle_type_tag == 0x5A10u &&
             strcmp(d1rec.type_id_name, "user.wp09.type.D1") == 0 &&
             st2.type_count == st1.type_count + 1u &&
             st2.checker_count == st1.checker_count &&
             d1rec.checker.checker_id != NULL &&
             strcmp(d1rec.checker.checker_id, c1) == 0 &&
             d1rec.checker.checker_id_hash == c1_hash &&
             d1rec.checker.checker_version == 1u &&
             d1rec.model.len == base_rec.model.len &&
             d1rec.model.content_hash == base_rec.model.content_hash &&
             d1rec.model.bytes != NULL &&
             memcmp(d1rec.model.bytes, base_rec.model.bytes, d1rec.model.len) == 0 &&
             d1rec.content_hash != 0u && d1rec.content_hash != base_rec.content_hash,
             "err=%d type=%llu origin=%u status=%u tag=0x%x types=%u/%u checkers=%u/%u model=%zu/%zu hash=%llx/%llx",
             (int)err, (unsigned long long)d1rec.type_id, d1rec.origin, d1rec.status,
             d1rec.handle_type_tag, st1.type_count, st2.type_count,
             st1.checker_count, st2.checker_count, d1rec.model.len, base_rec.model.len,
             (unsigned long long)d1rec.content_hash,
             (unsigned long long)base_rec.content_hash);

    memset(&vf, 0, sizeof(vf)); vf.struct_size = (uint32_t)sizeof(vf);
    vf.type_id = WP09_D1_ID; vf.type_version = 1u;
    memset(&vi, 0, sizeof(vi)); vi.struct_size = (uint32_t)sizeof(vi);
    err = ts->get_check_view(ts->ctx, &vf, &vi, &diag);
    m2_check(&ctx, "derived_D1_view_valid_rooted",
             err == LV_OK && vi.state == (uint32_t)LV_CHECK_VIEW_VALID &&
             vi.type_id == WP09_D1_ID && vi.checker_id != NULL &&
             strcmp(vi.checker_id, c1) == 0 &&
             vi.root_type_id == (uint64_t)LV_BASE_TYPE_MEMORY &&
             vi.root_type_version == 1u &&
             vi.model_content_hash == base_rec.model.content_hash &&
             vi.cic_evidence_kind == (uint32_t)LV_EVIDENCE_CIC &&
             vi.cic_evidence_version == (uint32_t)LVMPS_CIC_EVIDENCE_VERSION,
             "err=%d state=%u root=0x%llx/%llu ev_kind=%u ev_ver=%u model_hash=%llx/%llx",
             (int)err, vi.state, (unsigned long long)vi.root_type_id,
             (unsigned long long)vi.root_type_version, vi.cic_evidence_kind,
             vi.cic_evidence_version, (unsigned long long)vi.model_content_hash,
             (unsigned long long)base_rec.model.content_hash);

    /* ---- CIC evidence equals an independent direct judge call on the model ---- */
    {
        lv_judge_request jr;
        lv_verdict v;
        lv_diag jd;
        uint64_t expect_digest;
        memset(&jr, 0, sizeof(jr)); memset(&v, 0, sizeof(v)); memset(&jd, 0, sizeof(jd));
        jr.judge_kind = (uint32_t)LV_JUDGE_TYPE;
        jr.view_codec = LVMPS_TYPE_MODEL_VIEW_CODEC_V1;
        jr.view.ptr = base_rec.model.bytes; jr.view.len = base_rec.model.len;
        jr.mode = (uint32_t)LV_MODE_RESTRICTED;
        jr.budget.steps = LVMPS_TYPE_MODEL_BUDGET_STEPS;
        jr.budget.bytes = LVMPS_TYPE_MODEL_BUDGET_BYTES;
        jr.budget.depth = LVMPS_TYPE_MODEL_BUDGET_DEPTH;
        err = lvmps_judge_decide(g_fx.judge, &jr, &v, &jd);
        expect_digest = v.evidence.digest != 0u ? v.evidence.digest :
                        wp09_fnv1a(base_rec.model.bytes, base_rec.model.len);
        m2_check(&ctx, "derived_CIC_evidence_matches_direct_judge",
                 err == LV_OK && v.verdict == LV_TRI_LEGAL &&
                 vi.cic_evidence_digest == expect_digest &&
                 vi.cic_evidence_version == (uint32_t)LVMPS_CIC_EVIDENCE_VERSION &&
                 expect_digest == base_rec.model.content_hash,
                 "judge_err=%d verdict=%d ev_ver=%u/%u digest=%llx/%llx/%llx",
                 (int)err, (int)v.verdict, v.evidence.version,
                 (uint32_t)LVMPS_CIC_EVIDENCE_VERSION,
                 (unsigned long long)vi.cic_evidence_digest,
                 (unsigned long long)expect_digest,
                 (unsigned long long)base_rec.model.content_hash);
    }

    /* ---- parent/base root unchanged after successful derivation ---- */
    memset(&after, 0, sizeof(after)); after.struct_size = (uint32_t)sizeof(after);
    memset(&diag, 0, sizeof(diag));
    err = ts->get_type(ts->ctx, (uint64_t)LV_BASE_TYPE_MEMORY, 1u, &after, &diag);
    m2_check(&ctx, "base_parent_unchanged_by_derivation",
             err == LV_OK && after.content_hash == base_rec.content_hash &&
             after.status == base_rec.status && after.model.len == base_rec.model.len &&
             after.model.bytes != NULL &&
             memcmp(after.model.bytes, base_rec.model.bytes, after.model.len) == 0,
             "err=%d hash=%llx/%llx status=%u/%u", (int)err,
             (unsigned long long)after.content_hash,
             (unsigned long long)base_rec.content_hash, after.status, base_rec.status);

    if (!export_bytes(&g_fx, &ref, &reflen)) {
        m2_check(&ctx, "post_D1_export", 0, "export failed");
        return m2_finish(&ctx);
    }

    /* ---- idempotent repeat and conflicting re-registration ---- */
    memset(&d2rec, 0, sizeof(d2rec));
    err = ts->register_derived_type(ts->ctx, &dr, &d2rec, &diag);
    m2_check(&ctx, "idempotent_repeat_ok_zero_change",
             err == LV_OK && d2rec.content_hash == d1rec.content_hash &&
             export_equals(&g_fx, ref, reflen, why, sizeof(why)),
             "err=%d hash=%llx/%llx %s", (int)err,
             (unsigned long long)d2rec.content_hash,
             (unsigned long long)d1rec.content_hash, why);
    {
        wp09_derived_parts p2;
        lv_type_derived_registration dr2;
        wp09_derived_spec s2 = spec;
        s2.summary = "wp09 derived scope D1 CONFLICT";
        wp09_derived_fill(&dr2, &p2, &s2);
        memset(&d2rec, 0, sizeof(d2rec));
        err = ts->register_derived_type(ts->ctx, &dr2, &d2rec, &diag);
        ck_err(&ctx, "conflict_same_id_version_different_content", err, &diag,
               LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH, NULL);
        m2_check(&ctx, "conflict_zero_change",
                 export_equals(&g_fx, ref, reflen, why, sizeof(why)),
                 "%s", why);
    }

    /* ---- inherited checker from a USER parent; checker ref ignored ---- */
    spec.parent_id = WP09_D1_ID; spec.parent_ver = 1u;
    spec.type_id = WP09_D2_ID; spec.type_ver = 1u; spec.tag = 0x5A20u;
    spec.inherit = 1u; spec.name = "user.wp09.type.D2";
    spec.summary = "wp09 derived scope D2";
    spec.checker_id = NULL; spec.checker_hash = 0u; spec.checker_ver = 0u;
    spec.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; spec.member_ver = 1u;
    wp09_derived_fill(&dr, &parts, &spec);
    memset(&d2rec, 0, sizeof(d2rec));
    err = ts->register_derived_type(ts->ctx, &dr, &d2rec, &diag);
    ck_err(&ctx, "derived_D2_inherit_checker_registered", err, &diag, LV_OK,
           LV_REASON_NONE, NULL);
    {
        lv_check_view_info vi2;
        lv_diag vd;
        memset(&vf, 0, sizeof(vf)); vf.struct_size = (uint32_t)sizeof(vf);
        vf.type_id = WP09_D2_ID; vf.type_version = 1u;
        memset(&vi2, 0, sizeof(vi2)); vi2.struct_size = (uint32_t)sizeof(vi2);
        memset(&vd, 0, sizeof(vd));
        err = ts->get_check_view(ts->ctx, &vf, &vi2, &vd);
        m2_check(&ctx, "derived_D2_inherits_checker_closure",
                 d2rec.checker.checker_id != NULL &&
                 strcmp(d2rec.checker.checker_id, c1) == 0 &&
                 d2rec.checker.checker_id_hash == c1_hash &&
                 d2rec.checker.checker_version == 1u &&
                 d2rec.model.len == d1rec.model.len &&
                 memcmp(d2rec.model.bytes, d1rec.model.bytes, d2rec.model.len) == 0 &&
                 err == LV_OK && vi2.state == (uint32_t)LV_CHECK_VIEW_VALID &&
                 vi2.checker_id != NULL && strcmp(vi2.checker_id, c1) == 0 &&
                 vi2.root_type_id == (uint64_t)LV_BASE_TYPE_MEMORY &&
                 vi2.closure_hash == vi.closure_hash &&
                 vi2.closure_count == vi.closure_count &&
                 vi2.root_depth == vi.root_depth,
                 "err=%d checker=%s/%s root=0x%llx closure=%llx/%llx count=%u/%u depth=%u/%u",
                 (int)err, d2rec.checker.checker_id ? d2rec.checker.checker_id : "(null)",
                 vi2.checker_id ? vi2.checker_id : "(null)",
                 (unsigned long long)vi2.root_type_id,
                 (unsigned long long)vi2.closure_hash,
                 (unsigned long long)vi.closure_hash, vi2.closure_count,
                 vi.closure_count, vi2.root_depth, vi.root_depth);
    }
    {
        lv_type_record p1b;
        lv_diag pd;
        memset(&p1b, 0, sizeof(p1b)); p1b.struct_size = (uint32_t)sizeof(p1b);
        memset(&pd, 0, sizeof(pd));
        err = ts->get_type(ts->ctx, WP09_D1_ID, 1u, &p1b, &pd);
        m2_check(&ctx, "parent_D1_unchanged_after_D2",
                 err == LV_OK && p1b.content_hash == d1rec.content_hash &&
                 p1b.status == (uint32_t)LV_TYPE_STATUS_REGISTERED,
                 "err=%d hash=%llx/%llx status=%u", (int)err,
                 (unsigned long long)p1b.content_hash,
                 (unsigned long long)d1rec.content_hash, p1b.status);
    }
    if (!export_bytes(&g_fx, &ref2, &ref2len)) {
        m2_check(&ctx, "post_D2_export", 0, "export failed");
        return m2_finish(&ctx);
    }

    /* ---- governed negative cases; every failure must leave zero change ---- */
    {
        wp09_derived_parts p; lv_type_derived_registration r; wp09_derived_spec s;
        lv_type_record outrec;
        /* (a) inherit from base parent is rejected: user type cannot bind base root */
        memset(&s, 0, sizeof(s));
        s.parent_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.parent_ver = 1u;
        s.type_id = UINT64_C(0x5A30); s.type_ver = 1u; s.tag = 0x5A30u;
        s.inherit = 1u; s.name = "user.wp09.type.baseinherit";
        s.summary = "wp09 bad base inherit";
        s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
        wp09_derived_fill(&r, &p, &s);
        memset(&outrec, 0, sizeof(outrec));
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "inherit_base_parent_rejected", err, &diag,
               LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, NULL);
        m2_check(&ctx, "inherit_base_parent_zero_change",
                 export_equals(&g_fx, ref2, ref2len, why, sizeof(why)), "%s", why);

        /* (b) explicit checker bound to the parent type cannot bind a new type */
        s = spec; s.inherit = 0u; s.type_id = UINT64_C(0x5A31); s.tag = 0x5A31u;
        s.checker_id = c1; s.checker_hash = c1_hash; s.checker_ver = 1u;
        s.name = "user.wp09.type.parentchecker"; s.parent_id = WP09_D1_ID;
        wp09_derived_fill(&r, &p, &s);
        memset(&outrec, 0, sizeof(outrec));
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "explicit_parent_checker_reuse_rejected", err, &diag,
               LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, NULL);
        m2_check(&ctx, "parent_checker_reuse_zero_change",
                 export_equals(&g_fx, ref2, ref2len, why, sizeof(why)), "%s", why);

        /* (c) unknown checker */
        s = spec; s.inherit = 0u; s.type_id = UINT64_C(0x5A32); s.tag = 0x5A32u;
        s.checker_id = "user.wp09.no.such.checker";
        s.checker_hash = wp09_fnv1a((const uint8_t *)s.checker_id, strlen(s.checker_id));
        s.checker_ver = 1u; s.name = "user.wp09.type.unknownchecker";
        wp09_derived_fill(&r, &p, &s);
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "unknown_checker_rejected", err, &diag,
               LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE, NULL);
        m2_check(&ctx, "unknown_checker_zero_change",
                 export_equals(&g_fx, ref2, ref2len, why, sizeof(why)), "%s", why);

        /* (d) unknown parent identity/version */
        s = spec; s.inherit = 1u; s.parent_id = UINT64_C(0xDEAD0001); s.parent_ver = 1u;
        s.type_id = UINT64_C(0x5A33); s.tag = 0x5A33u; s.name = "user.wp09.type.unknownparent";
        wp09_derived_fill(&r, &p, &s);
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "unknown_parent_rejected", err, &diag,
               LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, NULL);
        m2_check(&ctx, "unknown_parent_zero_change",
                 export_equals(&g_fx, ref2, ref2len, why, sizeof(why)), "%s", why);
        s.parent_id = WP09_D1_ID; s.parent_ver = 2u;
        wp09_derived_fill(&r, &p, &s);
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "unknown_parent_version_rejected", err, &diag,
               LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, NULL);

        /* (e) self member and unregistered member */
        s = spec; s.inherit = 1u; s.parent_id = WP09_D1_ID; s.parent_ver = 1u;
        s.type_id = UINT64_C(0x5A34); s.tag = 0x5A34u; s.name = "user.wp09.type.selfmember";
        s.member_id = s.type_id; s.member_ver = 1u;
        wp09_derived_fill(&r, &p, &s);
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "self_member_rejected", err, &diag,
               LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, NULL);
        m2_check(&ctx, "self_member_zero_change",
                 export_equals(&g_fx, ref2, ref2len, why, sizeof(why)), "%s", why);
        s.member_id = UINT64_C(0xDEAD0002); s.member_ver = 1u;
        wp09_derived_fill(&r, &p, &s);
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "unregistered_member_rejected", err, &diag,
               LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, NULL);

        /* (f) checker root base type not reachable from composition chain */
        s = spec; s.inherit = 1u; s.parent_id = WP09_D1_ID; s.parent_ver = 1u;
        s.type_id = UINT64_C(0x5A35); s.tag = 0x5A35u; s.name = "user.wp09.type.badchain";
        s.member_id = other_base; s.member_ver = other_ver;
        wp09_derived_fill(&r, &p, &s);
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "checker_root_not_in_composition_chain_rejected", err, &diag,
               LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, NULL);
        m2_check(&ctx, "bad_chain_zero_change",
                 export_equals(&g_fx, ref2, ref2len, why, sizeof(why)), "%s", why);

        /* (g) base id/tag/name spoof and tag collision */
        s = spec; s.inherit = 1u; s.parent_id = WP09_D1_ID; s.parent_ver = 1u;
        s.type_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.tag = 0x5A36u;
        s.name = "user.wp09.type.baseid"; s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY;
        wp09_derived_fill(&r, &p, &s);
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "base_id_spoof_rejected", err, &diag,
               LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, NULL);
        s.type_id = UINT64_C(0x5A36); s.tag = 0x1000u;
        wp09_derived_fill(&r, &p, &s);
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "low_tag_rejected", err, &diag,
               LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, NULL);
        s.tag = 0x5A36u; s.name = "base.wp09.spoof";
        wp09_derived_fill(&r, &p, &s);
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "base_name_spoof_rejected", err, &diag,
               LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, NULL);
        s.name = "user.wp09.type.tagcollision"; s.tag = 0x5A10u;
        wp09_derived_fill(&r, &p, &s);
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "tag_collision_rejected", err, &diag,
               LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, NULL);
        m2_check(&ctx, "spoof_and_tag_collision_zero_change",
                 export_equals(&g_fx, ref2, ref2len, why, sizeof(why)), "%s", why);
    }

    /* ---- argument validation: E_INTERNAL, zero state ---- */
    {
        lv_type_derived_registration bad;
        lv_type_record outrec;
        int all_ok = 1;
        char stages[220] = "";
        wp09_derived_parts p; lv_type_derived_registration r;
        lv_type_derived_registration base_dr;
        wp09_derived_spec s = spec;
        uint8_t ev[4] = {1, 2, 3, 4};
        s.inherit = 1u; s.parent_id = WP09_D1_ID; s.parent_ver = 1u;
        s.type_id = UINT64_C(0x5A40); s.tag = 0x5A40u; s.name = "user.wp09.type.argcheck";
        s.evidence_data = ev; s.evidence_len = sizeof(ev);
        wp09_derived_fill(&r, &p, &s);
        base_dr = r;
        memset(&outrec, 0, sizeof(outrec));
        if (ts->register_derived_type(ts->ctx, NULL, &outrec, &diag) != LV_E_INTERNAL ||
            diag.reason != LV_REASON_INTERNAL) { all_ok = 0; strcat(stages, "NULL,"); }
        bad = base_dr; bad.struct_size = 1u;
        if (ts->register_derived_type(ts->ctx, &bad, &outrec, &diag) != LV_E_INTERNAL) { all_ok = 0; strcat(stages, "size,"); }
        bad = base_dr; bad.flags = 1u;
        if (ts->register_derived_type(ts->ctx, &bad, &outrec, &diag) != LV_E_INTERNAL) { all_ok = 0; strcat(stages, "flags,"); }
        bad = base_dr; bad.reserved = 1u;
        if (ts->register_derived_type(ts->ctx, &bad, &outrec, &diag) != LV_E_INTERNAL) { all_ok = 0; strcat(stages, "res1,"); }
        bad = base_dr; bad.reserved2 = 1u;
        if (ts->register_derived_type(ts->ctx, &bad, &outrec, &diag) != LV_E_INTERNAL) { all_ok = 0; strcat(stages, "res2,"); }
        bad = base_dr; bad.inherit_checker = 2u;
        if (ts->register_derived_type(ts->ctx, &bad, &outrec, &diag) != LV_E_INTERNAL) { all_ok = 0; strcat(stages, "inherit,"); }
        bad = base_dr; bad.type_id = 0u;
        if (ts->register_derived_type(ts->ctx, &bad, &outrec, &diag) != LV_E_INTERNAL) { all_ok = 0; strcat(stages, "id,"); }
        bad = base_dr; bad.type_version = 0u;
        if (ts->register_derived_type(ts->ctx, &bad, &outrec, &diag) != LV_E_INTERNAL) { all_ok = 0; strcat(stages, "ver,"); }
        bad = base_dr; bad.handle_type_tag = 0u;
        if (ts->register_derived_type(ts->ctx, &bad, &outrec, &diag) != LV_E_INTERNAL) { all_ok = 0; strcat(stages, "tag,"); }
        bad = base_dr; bad.evidence.data = NULL; bad.evidence.len = 4u;
        if (ts->register_derived_type(ts->ctx, &bad, &outrec, &diag) != LV_E_INTERNAL) { all_ok = 0; strcat(stages, "ev,"); }
        m2_check(&ctx, "argument_validation_E_INTERNAL", all_ok == 1,
                 "failed stages: %s", stages[0] ? stages : "(none)");
        m2_check(&ctx, "argument_validation_zero_change",
                 export_equals(&g_fx, ref2, ref2len, why, sizeof(why)), "%s", why);
    }

    /* ---- CIC is re-judged with the real fixed-point path; non-LEGAL fails closed ---- */
    {
        const lv_decider *orig = find_cic_decider(&g_fx);
        wp09_fail_decider w;
        lv_err uerr;
        lv_type_derived_registration r; wp09_derived_parts p; wp09_derived_spec s;
        lv_type_record outrec;
        lv_type_system_stats sb, sa;
        m2_check(&ctx, "original_cic_decider_resolved", orig != NULL,
                 "orig=%p", (const void *)orig);
        if (orig != NULL) {
            memset(&diag, 0, sizeof(diag));
            uerr = lvmps_judge_unbind(g_fx.judge, (uint32_t)LV_JUDGE_TYPE, &diag);
            m2_check(&ctx, "judge_unbind_original", uerr == LV_OK,
                     "err=%d detail=%s", (int)uerr, diag.detail ? diag.detail : "(null)");
            s = spec; s.inherit = 1u; s.parent_id = WP09_D1_ID; s.parent_ver = 1u;
            s.type_id = WP09_D5_ID; s.tag = 0x5A77u; s.name = "user.wp09.type.D5";
            s.summary = "wp09 derived CIC D5";
            s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
            wp09_derived_fill(&r, &p, &s);
            memset(&outrec, 0, sizeof(outrec));
            /* missing decider -> E_UNJUDGED / CHECKER_UNAVAILABLE, zero state */
            stats_get(&g_fx, &sb);
            err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
            stats_get(&g_fx, &sa);
            ck_err(&ctx, "cic_missing_decider_fail_closed", err, &diag,
                   LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE, NULL);
            m2_check(&ctx, "cic_missing_decider_zero_change",
                     sa.type_count == sb.type_count &&
                     export_equals(&g_fx, ref2, ref2len, why, sizeof(why)),
                     "types=%u/%u %s", sb.type_count, sa.type_count, why);
            /* UNDECIDABLE wrapper */
            fail_decider_init(&w, orig, 1u);
            memset(&diag, 0, sizeof(diag));
            uerr = lvmps_judge_bind(g_fx.judge, &w.d, &diag);
            m2_check(&ctx, "judge_bind_undecidable_wrapper", uerr == LV_OK,
                     "err=%d detail=%s", (int)uerr, diag.detail ? diag.detail : "(null)");
            stats_get(&g_fx, &sb);
            err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
            stats_get(&g_fx, &sa);
            ck_err(&ctx, "cic_undecidable_fail_closed", err, &diag,
                   LV_E_UNJUDGED, LV_REASON_UNDECIDABLE, NULL);
            m2_check(&ctx, "cic_undecidable_zero_change_and_counter",
                     sa.type_count == sb.type_count &&
                     sa.cic_undecidable == sb.cic_undecidable + 1u &&
                     export_equals(&g_fx, ref2, ref2len, why, sizeof(why)),
                     "types=%u/%u und=%llu/%llu %s", sb.type_count, sa.type_count,
                     (unsigned long long)sb.cic_undecidable,
                     (unsigned long long)sa.cic_undecidable, why);
            memset(&diag, 0, sizeof(diag));
            uerr = lvmps_judge_unbind(g_fx.judge, (uint32_t)LV_JUDGE_TYPE, &diag);
            m2_check(&ctx, "judge_unbind_undecidable_wrapper", uerr == LV_OK,
                     "err=%d", (int)uerr);
            /* PROBLEM wrapper */
            fail_decider_init(&w, orig, 2u);
            memset(&diag, 0, sizeof(diag));
            uerr = lvmps_judge_bind(g_fx.judge, &w.d, &diag);
            m2_check(&ctx, "judge_bind_problem_wrapper", uerr == LV_OK,
                     "err=%d detail=%s", (int)uerr, diag.detail ? diag.detail : "(null)");
            stats_get(&g_fx, &sb);
            err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
            stats_get(&g_fx, &sa);
            ck_err(&ctx, "cic_problem_fail_closed", err, &diag,
                   LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, NULL);
            m2_check(&ctx, "cic_problem_zero_change_and_counter",
                     sa.type_count == sb.type_count &&
                     sa.cic_problem == sb.cic_problem + 1u &&
                     export_equals(&g_fx, ref2, ref2len, why, sizeof(why)),
                     "types=%u/%u prob=%llu/%llu %s", sb.type_count, sa.type_count,
                     (unsigned long long)sb.cic_problem,
                     (unsigned long long)sa.cic_problem, why);
            memset(&diag, 0, sizeof(diag));
            uerr = lvmps_judge_unbind(g_fx.judge, (uint32_t)LV_JUDGE_TYPE, &diag);
            m2_check(&ctx, "judge_unbind_problem_wrapper", uerr == LV_OK,
                     "err=%d", (int)uerr);
            memset(&diag, 0, sizeof(diag));
            uerr = lvmps_judge_bind(g_fx.judge, orig, &diag);
            m2_check(&ctx, "judge_restore_original_decider", uerr == LV_OK,
                     "err=%d detail=%s", (int)uerr, diag.detail ? diag.detail : "(null)");
            stats_get(&g_fx, &sb);
            err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
            stats_get(&g_fx, &sa);
            ck_err(&ctx, "derived_D5_succeeds_after_cic_restore", err, &diag, LV_OK,
                   LV_REASON_NONE, NULL);
            m2_check(&ctx, "derived_D5_after_restore_stats",
                     err == LV_OK && sa.type_count == sb.type_count + 1u &&
                     outrec.type_id == WP09_D5_ID &&
                     outrec.status == (uint32_t)LV_TYPE_STATUS_REGISTERED,
                     "err=%d types=%u/%u", (int)err, sb.type_count, sa.type_count);
        }
    }

    if (!export_bytes(&g_fx, &ref3, &ref3len)) {
        m2_check(&ctx, "post_D5_export", 0, "export failed");
        return m2_finish(&ctx);
    }

    /* ---- new type version: old record/instance pin unchanged, old view stays valid ---- */
    {
        wp09_derived_parts p; lv_type_derived_registration r; wp09_derived_spec s;
        lv_type_record v2rec, v1again;
        lv_type_pin pin;
        lv_check_view_info vold;
        lv_diag ld;
        s = spec; s.inherit = 1u; s.parent_id = WP09_D1_ID; s.parent_ver = 1u;
        s.type_id = WP09_D1_ID; s.type_ver = 2u; s.tag = 0x5A10u;
        s.name = "user.wp09.type.D1"; s.summary = "wp09 derived scope D1 v2";
        s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
        wp09_derived_fill(&r, &p, &s);
        memset(&v2rec, 0, sizeof(v2rec));
        err = ts->register_derived_type(ts->ctx, &r, &v2rec, &diag);
        ck_err(&ctx, "derived_D1_v2_registered", err, &diag, LV_OK, LV_REASON_NONE, NULL);
        memset(&v1again, 0, sizeof(v1again)); v1again.struct_size = (uint32_t)sizeof(v1again);
        memset(&ld, 0, sizeof(ld));
        err = ts->get_type(ts->ctx, WP09_D1_ID, 1u, &v1again, &ld);
        m2_check(&ctx, "new_version_marks_old_superseded_immutable",
                 err == LV_OK && v2rec.status == (uint32_t)LV_TYPE_STATUS_REGISTERED &&
                 v2rec.content_hash != d1rec.content_hash &&
                 v1again.status == (uint32_t)LV_TYPE_STATUS_SUPERSEDED &&
                 v1again.content_hash == d1rec.content_hash &&
                 v1again.model.len == d1rec.model.len &&
                 memcmp(v1again.model.bytes, d1rec.model.bytes, d1rec.model.len) == 0,
                 "err=%d v2.status=%u v1.status=%u hashes=%llx/%llx/%llx", (int)err,
                 v2rec.status, v1again.status, (unsigned long long)v2rec.content_hash,
                 (unsigned long long)v1again.content_hash,
                 (unsigned long long)d1rec.content_hash);
        memset(&pin, 0, sizeof(pin)); pin.struct_size = (uint32_t)sizeof(pin);
        pin.format = LVMPS_TYPE_PIN_FORMAT_V1; pin.type_id = WP09_D1_ID;
        pin.type_version = 1u; pin.content_hash = d1rec.content_hash;
        memset(&v1again, 0, sizeof(v1again)); v1again.struct_size = (uint32_t)sizeof(v1again);
        memset(&ld, 0, sizeof(ld));
        err = ts->verify_type_pin(ts->ctx, &pin, &v1again, &ld);
        m2_check(&ctx, "old_instance_pin_still_verifies",
                 err == LV_OK && v1again.content_hash == d1rec.content_hash &&
                 v1again.status == (uint32_t)LV_TYPE_STATUS_SUPERSEDED,
                 "pin err=%d hash=%llx status=%u", (int)err,
                 (unsigned long long)v1again.content_hash, v1again.status);
        memset(&vf, 0, sizeof(vf)); vf.struct_size = (uint32_t)sizeof(vf);
        vf.type_id = WP09_D1_ID; vf.type_version = 1u;
        memset(&vold, 0, sizeof(vold)); vold.struct_size = (uint32_t)sizeof(vold);
        memset(&ld, 0, sizeof(ld));
        err = ts->get_check_view(ts->ctx, &vf, &vold, &ld);
        m2_check(&ctx, "old_version_view_not_invalidated_by_new_version",
                 err == LV_OK && vold.state == (uint32_t)LV_CHECK_VIEW_VALID &&
                 vold.type_version == 1u && vold.type_content_hash == d1rec.content_hash,
                 "err=%d state=%u ver=%llu hash=%llx/%llx", (int)err, vold.state,
                 (unsigned long long)vold.type_version,
                 (unsigned long long)vold.type_content_hash,
                 (unsigned long long)d1rec.content_hash);
        if (!export_bytes(&g_fx, &ref4, &ref4len)) {
            m2_check(&ctx, "post_D1v2_export", 0, "export failed");
            return m2_finish(&ctx);
        }
    }

    /* ---- capacity: fill the registry via governed derivation; failure zero-change ---- */
    {
        uint32_t i;
        uint64_t last_id = 0u;
        uint32_t last_tag = 0u;
        int any_ok = 0;
        int saw_capacity = 0;
        int zero_change = 0;
        lv_err cap_err = LV_OK;
        lv_reason cap_reason = LV_REASON_NONE;
        char cap_detail[160] = "";
        lv_type_record caprec;
        for (i = 0u; i < 600u; ++i) {
            wp09_derived_parts p; lv_type_derived_registration r; wp09_derived_spec s;
            uint8_t *pre = NULL; size_t prelen = 0u;
            char nm[48], sm[64];
            memset(&s, 0, sizeof(s));
            (void)snprintf(nm, sizeof(nm), "user.wp09.cap.%u", i);
            (void)snprintf(sm, sizeof(sm), "wp09 cap scope %u", i);
            s.parent_id = WP09_D1_ID; s.parent_ver = 2u;
            s.type_id = UINT64_C(0x5B00) + (uint64_t)i;
            s.type_ver = 1u; s.tag = 0x5B00u + i; s.inherit = 1u;
            s.name = nm; s.summary = sm;
            s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
            wp09_derived_fill(&r, &p, &s);
            if (!export_bytes(&g_fx, &pre, &prelen)) { free(pre); break; }
            memset(&caprec, 0, sizeof(caprec));
            memset(&diag, 0, sizeof(diag));
            err = ts->register_derived_type(ts->ctx, &r, &caprec, &diag);
            if (err == LV_OK) {
                any_ok = 1; last_id = s.type_id; last_tag = s.tag;
                free(pre);
                continue;
            }
            cap_err = err; cap_reason = diag.reason;
            (void)snprintf(cap_detail, sizeof(cap_detail), "%s",
                           diag.detail != NULL ? diag.detail : "(null)");
            saw_capacity = (err == LV_E_POOL_FULL && diag.reason == LV_REASON_CAPACITY);
            zero_change = export_equals(&g_fx, pre, prelen, why, sizeof(why));
            free(pre);
            break;
        }
        m2_check(&ctx, "capacity_reached_via_derived_registration",
                 any_ok == 1 && saw_capacity == 1,
                 "any_ok=%d err=%d reason=%d detail=%s attempts=%u", any_ok,
                 (int)cap_err, (int)cap_reason, cap_detail, i);
        m2_check(&ctx, "capacity_overflow_failure_zero_change",
                 zero_change == 1, "%s", zero_change ? "bytes equal" : why);
        stats_get(&g_fx, &st2);
        m2_check(&ctx, "capacity_stats_consistent",
                 saw_capacity == 1 && st2.type_count <= 128u && st2.type_count >= 4u,
                 "type_count=%u", st2.type_count);
        /* idempotent repeat of the last successful registration must still be LV_OK */
        if (last_id != 0u) {
            wp09_derived_parts p; lv_type_derived_registration r; wp09_derived_spec s;
            char nm[48], sm[64];
            uint8_t *pre = NULL; size_t prelen = 0u;
            uint32_t idx = (uint32_t)(last_id - UINT64_C(0x5B00));
            (void)snprintf(nm, sizeof(nm), "user.wp09.cap.%u", idx);
            (void)snprintf(sm, sizeof(sm), "wp09 cap scope %u", idx);
            memset(&s, 0, sizeof(s));
            s.parent_id = WP09_D1_ID; s.parent_ver = 2u; s.type_id = last_id;
            s.type_ver = 1u; s.tag = last_tag; s.inherit = 1u;
            s.name = nm; s.summary = sm;
            s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
            wp09_derived_fill(&r, &p, &s);
            if (export_bytes(&g_fx, &pre, &prelen)) {
                memset(&caprec, 0, sizeof(caprec));
                err = ts->register_derived_type(ts->ctx, &r, &caprec, &diag);
                m2_check(&ctx, "idempotent_repeat_ok_when_registry_full",
                         err == LV_OK &&
                         export_equals(&g_fx, pre, prelen, why, sizeof(why)),
                         "err=%d %s", (int)err, why);
                free(pre);
            }
        }
    }

    free(ref); free(ref2); free(ref3); free(ref4);
    (void)ref3len; (void)ref4len;
    return m2_finish(&ctx);
}

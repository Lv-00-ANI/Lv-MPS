/* M10 WP-09 independent probe C: old M2 API compatibility across API 2 -> 3.
 *
 * Public ABI + M2 independent fixture/model/helpers.  Verifies the API version
 * constants, the frozen prefix/append layout of lv_type_system_ops, and that
 * the old M1/M2 operations keep their behaviour on a real registry, including
 * after the appended M10 operations are used.
 */
#include "m2_helpers.h"
#include "wp09_util.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static m2_fixture g_fx;

static void ck_err(m2_ctx *ctx, const char *name, lv_err err,
                   const lv_diag *diag, lv_err want_err, lv_reason want_reason,
                   const char *want_detail) {
    char got[420];
    wp09_fmt_diag(diag, err, got, sizeof(got));
    m2_check(ctx, name, wp09_err_is(err, diag, want_err, want_reason, want_detail),
             "%s; want err=%d reason=%d detail=%s", got, (int)want_err,
             (int)want_reason, want_detail != NULL ? want_detail : "(any)");
}

static int export_bytes(m2_fixture *fx, uint8_t **buf, size_t *len) {
    lv_diag d; memset(&d, 0, sizeof(d));
    return wp09_export_alloc(fx->services.type_system, buf, len, NULL, &d) == LV_OK &&
           *buf != NULL && *len > 64u;
}

static int export_equals(m2_fixture *fx, const uint8_t *ref, size_t reflen,
                         char *why, size_t cap) {
    uint8_t *cur = NULL; size_t curlen = 0u; int ok;
    if (!export_bytes(fx, &cur, &curlen)) { (void)snprintf(why, cap, "export failed"); return 0; }
    ok = curlen == reflen && memcmp(cur, ref, reflen) == 0;
    if (!ok) (void)snprintf(why, cap, "len=%zu/%zu", curlen, reflen); else why[0] = '\0';
    free(cur);
    return ok;
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_err err;
    const lv_type_system_ops *ts;
    m2_user_pair pair;
    uint8_t *snap = NULL, *snap2 = NULL;
    size_t snaplen = 0u, snap2len = 0u;
    lv_type_snapshot_info info;
    size_t P = sizeof(void *);
    size_t base;
    char why[200];

    m2_init(&ctx, "M10-WP09-COMPAT", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    memset(&pair, 0, sizeof(pair));
    lvmps_diag_clear(&diag);

    m2_check(&ctx, "m2_api_constant_preserved_and_api_3",
             LVMPS_TYPE_SYSTEM_API_VERSION == 3u &&
             LVMPS_TYPE_SYSTEM_API_VERSION_M2 == 2u &&
             strcmp(LVMPS_TYPE_SYSTEM_OPS_SYMBOL, "lvmps_type_system_ops_v1") == 0,
             "api=%u m2=%u symbol=%s", (unsigned)LVMPS_TYPE_SYSTEM_API_VERSION,
             (unsigned)LVMPS_TYPE_SYSTEM_API_VERSION_M2, LVMPS_TYPE_SYSTEM_OPS_SYMBOL);

    base = offsetof(lv_type_system_ops, register_checker);
    m2_check(&ctx, "ops_layout_prefix_frozen_and_two_appended",
             offsetof(lv_type_system_ops, api_version) == 0u &&
             offsetof(lv_type_system_ops, struct_size) == 4u &&
             offsetof(lv_type_system_ops, ctx) == 8u &&
             base == 16u && sizeof(void *) == 8u &&
             offsetof(lv_type_system_ops, get_checker) == base + 1u * P &&
             offsetof(lv_type_system_ops, register_type) == base + 2u * P &&
             offsetof(lv_type_system_ops, get_type) == base + 3u * P &&
             offsetof(lv_type_system_ops, get_type_by_tag) == base + 4u * P &&
             offsetof(lv_type_system_ops, resolve_root) == base + 5u * P &&
             offsetof(lv_type_system_ops, seal) == base + 6u * P &&
             offsetof(lv_type_system_ops, stats) == base + 7u * P &&
             offsetof(lv_type_system_ops, export_snapshot) == base + 8u * P &&
             offsetof(lv_type_system_ops, import_snapshot) == base + 9u * P &&
             offsetof(lv_type_system_ops, get_current_type) == base + 10u * P &&
             offsetof(lv_type_system_ops, verify_type_pin) == base + 11u * P &&
             offsetof(lv_type_system_ops, compile_check_view) == base + 12u * P &&
             offsetof(lv_type_system_ops, get_check_view) == base + 13u * P &&
             offsetof(lv_type_system_ops, invalidate_check_views) == base + 14u * P &&
             offsetof(lv_type_system_ops, revalidate_check_views) == base + 15u * P &&
             offsetof(lv_type_system_ops, check_view_stats) == base + 16u * P &&
             offsetof(lv_type_system_ops, register_derived_type) == base + 17u * P &&
             offsetof(lv_type_system_ops, compare_snapshot) == base + 18u * P &&
             sizeof(lv_type_system_ops) == base + 19u * P,
             "base=%zu ptr=%zu sizeof=%zu new=%zu/%zu", base, P,
             sizeof(lv_type_system_ops),
             offsetof(lv_type_system_ops, register_derived_type),
             offsetof(lv_type_system_ops, compare_snapshot));

    err = m2_fx_start(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "fixture_boot_committed", err == LV_OK,
             "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "(null)");
    if (err != LV_OK) return m2_finish(&ctx);
    ts = g_fx.services.type_system;
    m2_check(&ctx, "service_reports_api_3_and_all_ops_wired",
             ts->api_version == 3u && ts->struct_size == (uint32_t)sizeof(*ts) &&
             ts->register_checker != NULL && ts->get_checker != NULL &&
             ts->register_type != NULL && ts->get_type != NULL &&
             ts->get_type_by_tag != NULL && ts->resolve_root != NULL &&
             ts->seal != NULL && ts->stats != NULL &&
             ts->export_snapshot != NULL && ts->import_snapshot != NULL &&
             ts->get_current_type != NULL && ts->verify_type_pin != NULL &&
             ts->compile_check_view != NULL && ts->get_check_view != NULL &&
             ts->invalidate_check_views != NULL &&
             ts->revalidate_check_views != NULL && ts->check_view_stats != NULL &&
             ts->register_derived_type != NULL && ts->compare_snapshot != NULL,
             "api=%u size=%u", ts->api_version, ts->struct_size);

    /* ---- old M2 register_type / checker path ---- */
    memset(&pair, 0, sizeof(pair));
    err = m2_setup_user_pair(&g_fx, UINT64_C(0x7A01), 0x7A01u, "compat",
                             m2_check_legal, NULL, &pair, &diag);
    ck_err(&ctx, "m2_register_checker_and_type_still_work", err, &diag, LV_OK,
           LV_REASON_NONE, NULL);
    if (err != LV_OK) return m2_finish(&ctx);
    m2_check(&ctx, "m2_registered_type_record_shape",
             pair.type.type_id == UINT64_C(0x7A01) &&
             pair.type.type_version == 1u && pair.type.origin == (uint32_t)LV_TYPE_ORIGIN_USER &&
             pair.type.status == (uint32_t)LV_TYPE_STATUS_REGISTERED &&
             pair.checker.checker_version == 1u &&
             pair.type.checker.checker_id != NULL &&
             strcmp(pair.type.checker.checker_id, pair.checker_id) == 0,
             "type=%llu ver=%llu origin=%u status=%u checker=%s",
             (unsigned long long)pair.type.type_id,
             (unsigned long long)pair.type.type_version, pair.type.origin,
             pair.type.status, pair.type.checker.checker_id ? pair.type.checker.checker_id : "(null)");

    /* export size query, short buffer, deterministic full export */
    {
        lv_bytes_out bo; uint8_t small[64]; int i, untouched = 1;
        memset(&bo, 0, sizeof(bo)); memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        err = ts->export_snapshot(ts->ctx, &bo, &info, &diag);
        m2_check(&ctx, "m2_export_size_query_semantics",
                 err == LV_E_ARENA_FULL && bo.len > 64u &&
                 diag.reason == LV_REASON_CAPACITY && diag.detail != NULL &&
                 strcmp(diag.detail, LVMPS_DETAIL_SNAPSHOT_SIZE) == 0 &&
                 info.type_count >= 5u && info.checker_count >= 5u,
                 "err=%d len=%zu reason=%d types=%u checkers=%u", (int)err, bo.len,
                 (int)diag.reason, info.type_count, info.checker_count);
        memset(small, 0xAA, sizeof(small));
        memset(&bo, 0, sizeof(bo)); bo.buf = small; bo.cap = sizeof(small);
        err = ts->export_snapshot(ts->ctx, &bo, &info, &diag);
        for (i = 0; i < (int)sizeof(small); ++i) if (small[i] != 0xAAu) untouched = 0;
        m2_check(&ctx, "m2_export_short_buffer_no_partial_write",
                 err == LV_E_ARENA_FULL && bo.len > sizeof(small) && untouched == 1,
                 "err=%d len=%zu untouched=%d", (int)err, bo.len, untouched);
    }
    if (!export_bytes(&g_fx, &snap, &snaplen)) { m2_check(&ctx, "m2_export", 0, "failed"); return m2_finish(&ctx); }
    if (!export_bytes(&g_fx, &snap2, &snap2len)) { m2_check(&ctx, "m2_reexport", 0, "failed"); return m2_finish(&ctx); }
    m2_check(&ctx, "m2_export_deterministic_byte_identical",
             snap2 != NULL && snap2len == snaplen && memcmp(snap, snap2, snaplen) == 0,
             "len=%zu/%zu", snaplen, snap2len);
    m2_check(&ctx, "m2_export_header_matches_info",
             wp09_parse_header(snap, snaplen, (wp09_header *)&(wp09_header){0}) &&
             wp09_rd_u32(snap + 36u) == info.type_count &&
             wp09_rd_u32(snap + 32u) == info.checker_count &&
             wp09_rd_u64(snap + 24u) == info.generation &&
             wp09_rd_u64(snap + 56u) == info.snapshot_hash,
             "types=%u/%u checkers=%u/%u gen=%llu/%llu", wp09_rd_u32(snap + 36u),
             info.type_count, wp09_rd_u32(snap + 32u), info.checker_count,
             (unsigned long long)wp09_rd_u64(snap + 24u),
             (unsigned long long)info.generation);

    /* pin / current / view operations (M2) */
    {
        lv_type_pin pin; lv_type_record rec; lv_check_view_filter f;
        lv_check_view_info vi; lv_check_view_spec spec; lv_check_view_result r;
        lv_check_view_stats vs;
        memset(&pin, 0, sizeof(pin)); pin.struct_size = (uint32_t)sizeof(pin);
        pin.format = LVMPS_TYPE_PIN_FORMAT_V1; pin.type_id = UINT64_C(0x7A01);
        pin.type_version = 1u; pin.content_hash = pair.type.content_hash;
        memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
        err = ts->verify_type_pin(ts->ctx, &pin, &rec, &diag);
        m2_check(&ctx, "m2_verify_type_pin_ok",
                 err == LV_OK && rec.content_hash == pair.type.content_hash,
                 "err=%d hash=%llx/%llx", (int)err,
                 (unsigned long long)rec.content_hash,
                 (unsigned long long)pair.type.content_hash);
        pin.content_hash ^= 1u;
        memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
        err = ts->verify_type_pin(ts->ctx, &pin, &rec, &diag);
        ck_err(&ctx, "m2_verify_type_pin_mismatch_rejected", err, &diag,
               LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_PIN_MISMATCH);
        memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
        err = ts->get_current_type(ts->ctx, UINT64_C(0x7A01), &rec, &diag);
        m2_check(&ctx, "m2_get_current_type_ok",
                 err == LV_OK && rec.type_version == 1u &&
                 rec.content_hash == pair.type.content_hash,
                 "err=%d ver=%llu", (int)err, (unsigned long long)rec.type_version);
        memset(&spec, 0, sizeof(spec)); spec.struct_size = (uint32_t)sizeof(spec);
        spec.type_id = UINT64_C(0x7A01); spec.type_version = 1u;
        spec.view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
        spec.representation = LVMPS_CHECK_VIEW_REPR_V1;
        memset(&vi, 0, sizeof(vi)); vi.struct_size = (uint32_t)sizeof(vi);
        err = ts->compile_check_view(ts->ctx, &spec, &vi, &diag);
        m2_check(&ctx, "m2_compile_check_view_ok",
                 err == LV_OK && vi.state == (uint32_t)LV_CHECK_VIEW_VALID &&
                 vi.type_id == UINT64_C(0x7A01) && vi.view_id != 0u,
                 "err=%d state=%u view=%llu", (int)err, vi.state,
                 (unsigned long long)vi.view_id);
        memset(&f, 0, sizeof(f)); f.struct_size = (uint32_t)sizeof(f);
        f.type_id = UINT64_C(0x7A01); f.type_version = 1u;
        memset(&vi, 0, sizeof(vi)); vi.struct_size = (uint32_t)sizeof(vi);
        err = ts->get_check_view(ts->ctx, &f, &vi, &diag);
        m2_check(&ctx, "m2_get_check_view_ok",
                 err == LV_OK && vi.state == (uint32_t)LV_CHECK_VIEW_VALID,
                 "err=%d state=%u", (int)err, vi.state);
        memset(&r, 0, sizeof(r)); r.struct_size = (uint32_t)sizeof(r);
        err = ts->invalidate_check_views(ts->ctx, &f, LV_REASON_VERSION_MISMATCH, &r, &diag);
        m2_check(&ctx, "m2_invalidate_check_views_ok",
                 err == LV_OK && r.matched >= 1u && r.invalidated >= 1u,
                 "err=%d matched=%u invalidated=%u", (int)err, r.matched, r.invalidated);
        memset(&vi, 0, sizeof(vi)); vi.struct_size = (uint32_t)sizeof(vi);
        err = ts->get_check_view(ts->ctx, &f, &vi, &diag);
        m2_check(&ctx, "m2_invalidated_view_is_stale",
                 err == LV_OK && vi.state == (uint32_t)LV_CHECK_VIEW_STALE,
                 "err=%d state=%u", (int)err, vi.state);
        memset(&r, 0, sizeof(r)); r.struct_size = (uint32_t)sizeof(r);
        err = ts->revalidate_check_views(ts->ctx, &f, &r, &diag);
        m2_check(&ctx, "m2_revalidate_check_views_ok",
                 err == LV_OK && r.matched >= 1u && r.recompiled >= 1u && r.failed == 0u,
                 "err=%d matched=%u recompiled=%u failed=%u", (int)err, r.matched,
                 r.recompiled, r.failed);
        memset(&vi, 0, sizeof(vi)); vi.struct_size = (uint32_t)sizeof(vi);
        err = ts->get_check_view(ts->ctx, &f, &vi, &diag);
        m2_check(&ctx, "m2_revalidated_view_valid_again",
                 err == LV_OK && vi.state == (uint32_t)LV_CHECK_VIEW_VALID,
                 "err=%d state=%u", (int)err, vi.state);
        memset(&vs, 0, sizeof(vs)); vs.struct_size = (uint32_t)sizeof(vs);
        err = ts->check_view_stats(ts->ctx, &vs, &diag);
        m2_check(&ctx, "m2_check_view_stats_ok",
                 err == LV_OK && vs.view_epoch > 0u,
                 "err=%d epoch=%llu", (int)err, (unsigned long long)vs.view_epoch);
    }

    /* import same snapshot idempotent (old M2 semantics) */
    {
        lv_type_snapshot_import_result ir;
        memset(&ir, 0, sizeof(ir));
        err = wp09_import_buf(ts, snap, snaplen, 0u, 0u, 0u, &ir, &diag);
        m2_check(&ctx, "m2_import_same_snapshot_idempotent",
                 err == LV_OK && ir.appended_types == 0u &&
                 ir.matched_types == info.type_count &&
                 ir.verified_checkers == info.checker_count &&
                 ir.status_updates == 0u && ir.registry_generation == info.generation &&
                 export_equals(&g_fx, snap, snaplen, why, sizeof(why)),
                 "err=%d app=%u matched=%u/%u verified=%u/%u gen=%llu/%llu %s",
                 (int)err, ir.appended_types, ir.matched_types, info.type_count,
                 ir.verified_checkers, info.checker_count,
                 (unsigned long long)ir.registry_generation,
                 (unsigned long long)info.generation, why);
    }

    /* ---- use the appended M10 operations; old operations remain intact ---- */
    {
        lv_type_snapshot_diff d;
        lv_diag ld;
        memset(&ld, 0, sizeof(ld));
        err = wp09_compare(ts, snap, snaplen, &d, &ld);
        m2_check(&ctx, "m10_compare_snapshot_equal_on_legacy_state",
                 err == LV_OK && d.equal == 1u &&
                 d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL &&
                 d.anchor_snapshot_hash == info.snapshot_hash,
                 "err=%d eq=%u kind=%u snap=%llx/%llx", (int)err, d.equal, d.kind,
                 (unsigned long long)d.anchor_snapshot_hash,
                 (unsigned long long)info.snapshot_hash);
    }
    {
        wp09_derived_parts p; lv_type_derived_registration r; wp09_derived_spec s;
        lv_type_record drec;
        memset(&s, 0, sizeof(s));
        s.parent_id = UINT64_C(0x7A01); s.parent_ver = 1u;
        s.type_id = UINT64_C(0x7A02); s.type_ver = 1u; s.tag = 0x7A02u;
        s.inherit = 1u; s.name = "user.wp09.compat.derived";
        s.summary = "wp09 compat derived";
        s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
        wp09_derived_fill(&r, &p, &s);
        memset(&drec, 0, sizeof(drec));
        err = ts->register_derived_type(ts->ctx, &r, &drec, &diag);
        ck_err(&ctx, "m10_derived_type_succeeds_on_legacy_fixture", err, &diag,
               LV_OK, LV_REASON_NONE, NULL);
        if (err == LV_OK) {
            uint8_t *b1 = NULL, *b2 = NULL; size_t l1 = 0u, l2 = 0u;
            lv_type_pin pin; lv_type_record rec; lv_type_snapshot_import_result ir;
            lv_check_view_filter f; lv_check_view_info vi;
            if (export_bytes(&g_fx, &b1, &l1) && export_bytes(&g_fx, &b2, &l2)) {
                m2_check(&ctx, "m2_ops_still_consistent_after_m10_registration",
                         l1 == l2 && memcmp(b1, b2, l1) == 0 &&
                         wp09_parse_header(b1, l1, (wp09_header *)&(wp09_header){0}) &&
                         wp09_rd_u32(b1 + 36u) == info.type_count + 1u,
                         "len=%zu/%zu types=%u/%u", l1, l2, wp09_rd_u32(b1 + 36u),
                         info.type_count);
            } else {
                m2_check(&ctx, "m2_ops_still_consistent_after_m10_registration", 0, "export failed");
            }
            memset(&pin, 0, sizeof(pin)); pin.struct_size = (uint32_t)sizeof(pin);
            pin.format = LVMPS_TYPE_PIN_FORMAT_V1; pin.type_id = UINT64_C(0x7A02);
            pin.type_version = 1u; pin.content_hash = drec.content_hash;
            memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
            err = ts->verify_type_pin(ts->ctx, &pin, &rec, &diag);
            m2_check(&ctx, "m2_pin_verifies_m10_derived_type",
                     err == LV_OK && rec.content_hash == drec.content_hash,
                     "err=%d", (int)err);
            memset(&f, 0, sizeof(f)); f.struct_size = (uint32_t)sizeof(f);
            f.type_id = UINT64_C(0x7A02); f.type_version = 1u;
            memset(&vi, 0, sizeof(vi)); vi.struct_size = (uint32_t)sizeof(vi);
            err = ts->get_check_view(ts->ctx, &f, &vi, &diag);
            m2_check(&ctx, "m2_view_query_works_for_m10_derived_type",
                     err == LV_OK && vi.state == (uint32_t)LV_CHECK_VIEW_VALID,
                     "err=%d state=%u", (int)err, vi.state);
            memset(&ir, 0, sizeof(ir));
            err = wp09_import_buf(ts, b1, l1, 0u, 0u, 0u, &ir, &diag);
            m2_check(&ctx, "m2_import_after_m10_registration_idempotent",
                     err == LV_OK && ir.appended_types == 0u &&
                     ir.status_updates == 0u && ir.matched_types == info.type_count + 1u &&
                     export_equals(&g_fx, b1, l1, why, sizeof(why)),
                     "err=%d app=%u matched=%u/%u %s", (int)err, ir.appended_types,
                     ir.matched_types, info.type_count + 1u, why);
            free(b1); free(b2);
        }
    }

    free(snap); free(snap2);
    return m2_finish(&ctx);
}

/* M10 WP-09 independent probe B: real second registry state + snapshot diff.
 *
 * Public ABI + M2 independent fixture only.  The first-difference oracle,
 * FNV-1a and LVMPS-TS payload walker below are independent re-derivations of
 * the frozen include/lvmps/type.h contract.  No implementation source, test
 * or expected table is consulted.
 */
#include "m2_helpers.h"
#include "wp09_util.h"

#include <lvmps/kernel/judge.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WP09_T1 UINT64_C(0x6201)
#define WP09_T2 UINT64_C(0x6202)
#define WP09_C1 "user.wp09.snap.checker.same"
#define WP09_C1_HASH UINT64_C(0xC1C1C1C16201)

static m2_fixture g_fx;
static m2_fixture g_fxT;
static m2_fixture g_fxI;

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

static int diff_base_ok(const lv_type_snapshot_diff *d, const uint8_t *a,
                        size_t alen, const uint8_t *b, size_t blen,
                        uint32_t in_size, uint32_t in_flags, uint64_t *off,
                        int *kind, uint64_t *common) {
    uint64_t eoff = 0u, ecommon = 0u;
    int ekind = 0;
    (void)wp09_oracle_diff(a, alen, b, blen, &eoff, &ekind, &ecommon);
    if (off != NULL) *off = eoff;
    if (kind != NULL) *kind = ekind;
    if (common != NULL) *common = ecommon;
    return d->struct_size == in_size && d->flags == in_flags &&
           d->equal == (ekind == WP09_DIFF_EQUAL ? 1u : 0u) &&
           d->kind == (uint32_t)ekind && d->first_diff_offset == eoff &&
           d->common_prefix == ecommon && d->anchor_len == (uint64_t)alen &&
           d->current_len == (uint64_t)blen &&
           d->anchor_hash == wp09_fnv1a(a, alen) &&
           d->current_hash == wp09_fnv1a(b, blen) && d->reserved == 0u;
}

static size_t find_bytes(const uint8_t *hay, size_t hlen, const uint8_t *needle,
                         size_t nlen, int *count) {
    size_t i, found = 0u;
    int c = 0;
    if (nlen == 0u || hlen < nlen) { if (count) *count = 0; return 0u; }
    for (i = 0u; i + nlen <= hlen; ++i) {
        if (memcmp(hay + i, needle, nlen) == 0) { if (c == 0) found = i; c += 1; }
    }
    if (count) *count = c;
    return found;
}

static size_t count_byte_diffs(const uint8_t *a, size_t alen, const uint8_t *b,
                               size_t blen) {
    size_t n = alen < blen ? alen : blen, i, c = 0u;
    for (i = 0u; i < n; ++i) if (a[i] != b[i]) c += 1u;
    if (alen != blen) c += (alen > blen ? alen - blen : blen - alen);
    return c;
}

static uint8_t *copy_mut(const uint8_t *src, size_t len, const uint64_t *offs,
                         const uint8_t *xors, size_t n, int recompute) {
    uint8_t *p = (uint8_t *)malloc(len);
    size_t i;
    if (p == NULL) return NULL;
    memcpy(p, src, len);
    for (i = 0u; i < n; ++i) {
        if (offs[i] < len) p[offs[i]] ^= xors[i];
    }
    if (recompute) wp09_recompute_container_hashes(p, len);
    return p;
}

static void stats_get(m2_fixture *fx, lv_type_system_stats *st) {
    memset(st, 0, sizeof(*st));
    st->struct_size = (uint32_t)sizeof(*st);
    (void)fx->services.type_system->stats(fx->services.type_system->ctx, st, NULL);
}

/* Register the canonical D1/D2 derived state used by the equality/positive cases. */
static lv_err build_state(m2_fixture *fx, int with_d2, const char *name_d1,
                          const char *summary_d1, lv_diag *diag) {
    const lv_type_system_ops *ts = fx->services.type_system;
    lv_checker_record crec;
    wp09_derived_parts p;
    lv_type_derived_registration r;
    wp09_derived_spec s;
    lv_type_record outrec;
    lv_err err;
    memset(&crec, 0, sizeof(crec)); crec.struct_size = (uint32_t)sizeof(crec);
    err = wp09_register_checker(ts, WP09_C1, WP09_T1, 1u, WP09_C1_HASH,
                                m2_check_legal, NULL, &crec, diag);
    if (err != LV_OK) return err;
    memset(&s, 0, sizeof(s));
    s.parent_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.parent_ver = 1u;
    s.type_id = WP09_T1; s.type_ver = 1u; s.tag = 0x6201u; s.inherit = 0u;
    s.name = name_d1; s.summary = summary_d1;
    s.checker_id = WP09_C1;
    s.checker_hash = wp09_fnv1a((const uint8_t *)WP09_C1, strlen(WP09_C1));
    s.checker_ver = 1u;
    s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
    wp09_derived_fill(&r, &p, &s);
    memset(&outrec, 0, sizeof(outrec));
    err = ts->register_derived_type(ts->ctx, &r, &outrec, diag);
    if (err != LV_OK) return err;
    if (with_d2) {
        memset(&s, 0, sizeof(s));
        s.parent_id = WP09_T1; s.parent_ver = 1u;
        s.type_id = WP09_T2; s.type_ver = 1u; s.tag = 0x6202u; s.inherit = 1u;
        s.name = "user.wp09.snap.B"; s.summary = "wp09 snap scope B";
        s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
        wp09_derived_fill(&r, &p, &s);
        memset(&outrec, 0, sizeof(outrec));
        err = ts->register_derived_type(ts->ctx, &r, &outrec, diag);
        if (err != LV_OK) return err;
    }
    return LV_OK;
}

static int fresh_fixture(m2_fixture *fx, lv_diag *diag) {
    char dir[512];
    memset(dir, 0, sizeof(dir));
    if (m2_fx_copy_plugin_dir(m2_plugin_dir(), dir, sizeof(dir)) != 0) return 0;
    memset(fx, 0, sizeof(*fx));
    return m2_fx_start(fx, dir, diag) == LV_OK;
}

typedef struct pure_vec {
    const uint8_t *a; size_t alen; const uint8_t *b; size_t blen;
} pure_vec;

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_err err;
    const lv_type_system_ops *ts;
    uint8_t *S0 = NULL, *A = NULL, *B = NULL, *T = NULL, *Iexp = NULL;
    size_t S0len = 0u, Alen = 0u, Blen = 0u, Tlen = 0u, Iexplen = 0u;
    lv_type_snapshot_info i0, iA, iB, iT;
    wp09_header hA, hB, hT;
    lv_type_snapshot_diff d;
    lv_type_system_stats st_before, st_after;
    lv_check_view_stats vs_before, vs_after;
    char why[220];

    m2_init(&ctx, "M10-WP09-SNAPSHOT", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    memset(&g_fxT, 0, sizeof(g_fxT));
    memset(&g_fxI, 0, sizeof(g_fxI));
    memset(&diag, 0, sizeof(diag));
    err = m2_fx_start(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "fixture_boot_committed", err == LV_OK,
             "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "(null)");
    if (err != LV_OK) return m2_finish(&ctx);
    ts = g_fx.services.type_system;
    if (!export_bytes(&g_fx, &S0, &S0len)) {
        m2_check(&ctx, "base_snapshot_export", 0, "export failed");
        return m2_finish(&ctx);
    }
    err = build_state(&g_fx, 0, "user.wp09.snap.A", "wp09 snap scope A", &diag);
    m2_check(&ctx, "real_derived_D1_registered", err == LV_OK,
             "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "(null)");
    if (err != LV_OK) return m2_finish(&ctx);
    if (!export_bytes(&g_fx, &A, &Alen)) { m2_check(&ctx, "anchor_A_export", 0, "export failed"); return m2_finish(&ctx); }
    {
        wp09_derived_parts p; lv_type_derived_registration r; wp09_derived_spec s;
        lv_type_record outrec;
        memset(&s, 0, sizeof(s));
        s.parent_id = WP09_T1; s.parent_ver = 1u; s.type_id = WP09_T2; s.type_ver = 1u;
        s.tag = 0x6202u; s.inherit = 1u; s.name = "user.wp09.snap.B";
        s.summary = "wp09 snap scope B";
        s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
        wp09_derived_fill(&r, &p, &s);
        memset(&outrec, 0, sizeof(outrec));
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        m2_check(&ctx, "real_derived_D2_registered_second_state", err == LV_OK,
                 "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "(null)");
    }
    if (!export_bytes(&g_fx, &B, &Blen)) { m2_check(&ctx, "state_B_export", 0, "export failed"); return m2_finish(&ctx); }
    m2_check(&ctx, "anchor_and_second_state_headers_legal",
             wp09_parse_header(A, Alen, &hA) && wp09_parse_header(B, Blen, &hB) &&
             hA.format == LVMPS_TYPE_SNAPSHOT_FORMAT_V1 &&
             hA.schema == LVMPS_TYPE_SNAPSHOT_SCHEMA_V1 &&
             hA.type_contract == LVMPS_TYPE_CONTRACT_VERSION && hA.flags == 0u &&
             hB.format == LVMPS_TYPE_SNAPSHOT_FORMAT_V1 && hB.flags == 0u &&
             hA.payload_len == (uint64_t)(Alen - 64u) &&
             hB.payload_len == (uint64_t)(Blen - 64u) &&
             hA.payload_hash == wp09_fnv1a(A + 64u, Alen - 64u) &&
             hB.payload_hash == wp09_fnv1a(B + 64u, Blen - 64u) &&
             hA.snapshot_hash == wp09_container_hash(A, Alen) &&
             hB.snapshot_hash == wp09_container_hash(B, Blen) &&
             hB.generation == hA.generation + 1u &&
             hB.type_count == hA.type_count + 1u &&
             hB.checker_count == hA.checker_count &&
             hA.type_count >= 5u && hA.checker_count >= 5u,
             "A:len=%zu gen=%llu types=%u checkers=%u hash=%llx; B:len=%zu gen=%llu types=%u checkers=%u hash=%llx",
             Alen, (unsigned long long)hA.generation, hA.type_count, hA.checker_count,
             (unsigned long long)hA.snapshot_hash, Blen,
             (unsigned long long)hB.generation, hB.type_count, hB.checker_count,
             (unsigned long long)hB.snapshot_hash);

    /* ---- equal comparison and read-only observation ---- */
    stats_get(&g_fx, &st_before);
    memset(&vs_before, 0, sizeof(vs_before)); vs_before.struct_size = (uint32_t)sizeof(vs_before);
    (void)ts->check_view_stats(ts->ctx, &vs_before, NULL);
    err = wp09_compare(ts, B, Blen, &d, &diag);
    m2_check(&ctx, "compare_equal_full_fields",
             err == LV_OK && diff_base_ok(&d, B, Blen, B, Blen, (uint32_t)sizeof(d), 0u, NULL, NULL, NULL) &&
             d.equal == 1u && d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL &&
             d.first_diff_offset == 0u && d.common_prefix == (uint64_t)Blen &&
             d.anchor_snapshot_hash == hB.snapshot_hash &&
             d.current_snapshot_hash == hB.snapshot_hash,
             "err=%d eq=%u kind=%u off=%llu common=%llu hashes=%llx/%llx",
             (int)err, d.equal, d.kind, (unsigned long long)d.first_diff_offset,
             (unsigned long long)d.common_prefix,
             (unsigned long long)d.anchor_snapshot_hash,
             (unsigned long long)d.current_snapshot_hash);
    stats_get(&g_fx, &st_after);
    memset(&vs_after, 0, sizeof(vs_after)); vs_after.struct_size = (uint32_t)sizeof(vs_after);
    (void)ts->check_view_stats(ts->ctx, &vs_after, NULL);
    m2_check(&ctx, "compare_is_read_only",
             export_equals(&g_fx, B, Blen, why, sizeof(why)) &&
             st_after.type_count == st_before.type_count &&
             st_after.checker_count == st_before.checker_count &&
             vs_after.view_epoch == vs_before.view_epoch &&
             memcmp(&vs_after, &vs_before, sizeof(vs_after)) == 0,
             "%s types=%u/%u checkers=%u/%u view_epoch=%llu/%llu", why,
             st_before.type_count, st_after.type_count, st_before.checker_count,
             st_after.checker_count, (unsigned long long)vs_before.view_epoch,
             (unsigned long long)vs_after.view_epoch);

    /* ---- generation header is the first difference between A and B ---- */
    err = wp09_compare(ts, A, Alen, &d, &diag);
    {
        uint64_t off = 0u, common = 0u; int kind = 0;
        int base = diff_base_ok(&d, A, Alen, B, Blen, (uint32_t)sizeof(d), 0u,
                                &off, &kind, &common);
        m2_check(&ctx, "second_state_first_diff_is_header_generation_at_24",
                 err == LV_OK && base && kind == WP09_DIFF_CONTENT &&
                 off == 24u && common == 24u && d.equal == 0u &&
                 d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT &&
                 d.first_diff_offset == 24u &&
                 d.anchor_snapshot_hash == hA.snapshot_hash &&
                 d.current_snapshot_hash == hB.snapshot_hash &&
                 hB.generation == hA.generation + 1u,
                 "err=%d base=%d kind=%d off=%llu common=%llu eq=%u hdr_snap=%llx/%llx",
                 (int)err, base, kind, (unsigned long long)off,
                 (unsigned long long)common, d.equal,
                 (unsigned long long)d.anchor_snapshot_hash,
                 (unsigned long long)d.current_snapshot_hash);
    }
    {
        lv_type_snapshot_diff d2; lv_diag dd;
        memset(&d2, 0, sizeof(d2)); d2.struct_size = 0u;
        d2.flags = 0u; memset(&dd, 0, sizeof(dd));
        err = ts->compare_snapshot(ts->ctx, (lv_bytes_in){A, Alen}, &d2, &dd);
        m2_check(&ctx, "compare_accepts_zero_struct_size_and_preserves_it",
                 err == LV_OK && d2.struct_size == 0u &&
                 d2.first_diff_offset == 24u &&
                 diff_base_ok(&d2, A, Alen, B, Blen, 0u, 0u,
                              NULL, NULL, NULL),
                 "err=%d size=%u off=%llu", (int)err, d2.struct_size,
                 (unsigned long long)d2.first_diff_offset);
    }

    /* ---- crafted valid containers: payload / multi-diff / earliest offset ---- */
    {
        uint8_t *M = NULL, *M2 = NULL;
        size_t name1[2], name2[2];
        int c1 = 0, c2 = 0;
        const uint8_t needle1[] = "user.wp09.snap.A";
        const uint8_t needle2[] = "user.wp09.snap.B";
        name1[0] = find_bytes(B, Blen, needle1, sizeof(needle1) - 1u, &c1);
        name2[0] = find_bytes(B, Blen, needle2, sizeof(needle2) - 1u, &c2);
        m2_check(&ctx, "crafted_anchor_markers_unique",
                 c1 == 1 && c2 == 1 && name1[0] > 64u && name2[0] > name1[0],
                 "c1=%d off1=%zu c2=%d off2=%zu", c1, name1[0], c2, name2[0]);
        if (c1 == 1 && c2 == 1) {
            uint64_t one[1] = { (uint64_t)name1[0] + 3u };
            uint8_t x1[1] = { 0x20u };
            M = copy_mut(B, Blen, one, x1, 1u, 1);
            err = wp09_compare(ts, M, Blen, &d, &diag);
            {
                uint64_t off = 0u, common = 0u; int kind = 0;
                int base = diff_base_ok(&d, M, Blen, B, Blen, (uint32_t)sizeof(d),
                                        0u, &off, &kind, &common);
                uint64_t moff = 0u; int mkind = 0; uint64_t eoff = 0u; int ekind = 0;
                (void)wp09_oracle_diff(M, Blen, B, Blen, &moff, &mkind, NULL);
                m2_check(&ctx, "crafted_payload_single_diff_exact_offset",
                         err == LV_OK && base && mkind == WP09_DIFF_CONTENT &&
                         off == 48u && d.first_diff_offset == 48u &&
                         d.common_prefix == 48u &&
                         d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT &&
                         wp09_parse_header(M, Blen, &hT) &&
                         hT.payload_hash != hB.payload_hash &&
                         d.anchor_snapshot_hash == hT.snapshot_hash &&
                         d.current_snapshot_hash == hB.snapshot_hash &&
                         wp09_oracle_diff(M + 64u, Blen - 64u, B + 64u, Blen - 64u,
                                          &eoff, &ekind, NULL) == 0 &&
                         ekind == WP09_DIFF_CONTENT && eoff == one[0] - 64u,
                         "err=%d base=%d off=%llu want=48 payload_off=%llu payload_want=%llu",
                         (int)err, base, (unsigned long long)off,
                         (unsigned long long)eoff, (unsigned long long)(one[0] - 64u));
            }
            free(M);
            {
                uint64_t three[3];
                uint8_t x3[3] = { 0x11u, 0x22u, 0x33u };
                uint64_t off = 0u, common = 0u; int kind = 0; uint64_t exp = 0u;
                uint64_t poff = 0u; int pkind = 0;
                three[0] = (uint64_t)name1[0] + 5u;
                three[1] = (uint64_t)name2[0] + 2u;
                three[2] = (uint64_t)Blen - 1u;
                M = copy_mut(B, Blen, three, x3, 3u, 1);
                err = wp09_compare(ts, M, Blen, &d, &diag);
                (void)wp09_oracle_diff(M, Blen, B, Blen, &exp, &kind, NULL);
                m2_check(&ctx, "multi_difference_reports_earliest_offset",
                         err == LV_OK && diff_base_ok(&d, M, Blen, B, Blen,
                                                     (uint32_t)sizeof(d), 0u, &off,
                                                     &kind, &common) &&
                         kind == WP09_DIFF_CONTENT && off == 48u &&
                         off == exp && d.first_diff_offset == 48u &&
                         d.common_prefix == 48u &&
                         count_byte_diffs(M, Blen, B, Blen) >= 3u &&
                         wp09_oracle_diff(M + 64u, Blen - 64u, B + 64u, Blen - 64u,
                                          &poff, &pkind, NULL) == 0 &&
                         pkind == WP09_DIFF_CONTENT && poff == three[0] - 64u,
                         "err=%d off=%llu oracle=%llu payload_off=%llu payload_want=%llu full_diffs=%zu",
                         (int)err, (unsigned long long)off, (unsigned long long)exp,
                         (unsigned long long)poff, (unsigned long long)(three[0] - 64u),
                         count_byte_diffs(M, Blen, B, Blen));
                /* add a header difference: earliest must be the header */
                wp09_wr_u64(M + 24u, hB.generation + 7u);
                wp09_recompute_container_hashes(M, Blen);
                err = wp09_compare(ts, M, Blen, &d, &diag);
                m2_check(&ctx, "multi_difference_header_wins_earliest_offset",
                         err == LV_OK && d.equal == 0u && d.first_diff_offset == 24u &&
                         d.common_prefix == 24u &&
                         d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT &&
                         d.anchor_snapshot_hash == wp09_rd_u64(M + 56u) &&
                         d.current_snapshot_hash == hB.snapshot_hash,
                         "err=%d off=%llu common=%llu kind=%u", (int)err,
                         (unsigned long long)d.first_diff_offset,
                         (unsigned long long)d.common_prefix, d.kind);
            }
            free(M);
            /* single header field change with recomputed hashes */
            {
                uint64_t goff[1] = { 24u }; uint8_t gx[1] = { 0x01u };
                M2 = copy_mut(B, Blen, goff, gx, 1u, 1);
                err = wp09_compare(ts, M2, Blen, &d, &diag);
                m2_check(&ctx, "header_generation_change_first_diff_24",
                         err == LV_OK && d.equal == 0u && d.first_diff_offset == 24u &&
                         d.common_prefix == 24u &&
                         wp09_parse_header(M2, Blen, &hT) &&
                         d.anchor_snapshot_hash == hT.snapshot_hash,
                         "err=%d off=%llu hash=%llx/%llx", (int)err,
                         (unsigned long long)d.first_diff_offset,
                         (unsigned long long)d.anchor_snapshot_hash,
                         (unsigned long long)hT.snapshot_hash);
                free(M2); M2 = NULL;
            }
        }
    }

    /* ---- real third legal registry state: same generation, user type diff ---- */
    memset(&diag, 0, sizeof(diag));
    m2_check(&ctx, "third_fixture_boot_committed",
             fresh_fixture(&g_fxT, &diag), "detail=%s",
             diag.detail ? diag.detail : "(null)");
    if (g_fxT.services.type_system != NULL) {
        err = build_state(&g_fxT, 1, "user.wp09.snap.Z", "wp09 snap scope Z", &diag);
        m2_check(&ctx, "third_real_state_built_same_shape", err == LV_OK,
                 "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "(null)");
        if (err == LV_OK && export_bytes(&g_fxT, &T, &Tlen) &&
            wp09_parse_header(T, Tlen, &hT)) {
            size_t tsB = wp09_type_section_offset(B, Blen);
            size_t tsT = wp09_type_section_offset(T, Tlen);
            int c = 0;
            uint64_t needle = WP09_T1;
            uint8_t nbuf[8];
            size_t idpos, recstart, expoff = 0u;
            wp09_wr_u64(nbuf, needle);
            idpos = tsT + 4u + find_bytes(T + tsT + 4u, Tlen - tsT - 4u, nbuf, 8u, &c);
            recstart = idpos - 24u;
            expoff = recstart + 40u; /* content_hash field of the D1 type record */
            m2_check(&ctx, "third_state_header_same_generation_lengths_checkers",
                     hT.generation == hB.generation && hT.type_count == hB.type_count &&
                     hT.checker_count == hB.checker_count && Tlen == Blen &&
                     tsB != 0u && tsT == tsB && c == 1 && idpos >= tsT + 28u &&
                     idpos + 24u <= Tlen,
                     "gen=%llu/%llu types=%u/%u checkers=%u/%u len=%zu/%zu ts=%zu/%zu id_count=%d rec=%zu exp=%zu",
                     (unsigned long long)hT.generation, (unsigned long long)hB.generation,
                     hT.type_count, hB.type_count, hT.checker_count, hB.checker_count,
                     Tlen, Blen, tsT, tsB, c, recstart, expoff);
            m2_check(&ctx, "third_state_checker_section_identical",
                     tsB != 0u && memcmp(B + 64u, T + 64u, tsB - 64u) == 0,
                     "checker section length=%zu", tsB > 64u ? tsB - 64u : 0u);
            err = wp09_compare(ts, T, Tlen, &d, &diag);
            {
                uint64_t off = 0u, common = 0u; int kind = 0;
                int base = diff_base_ok(&d, T, Tlen, B, Blen, (uint32_t)sizeof(d),
                                        0u, &off, &kind, &common);
                size_t diffs = count_byte_diffs(T, Tlen, B, Blen);
                {
                    uint64_t poff = 0u; int pkind = 0; size_t pdiffs = 0u, pi;
                    (void)wp09_oracle_diff(T + 64u, Tlen - 64u, B + 64u, Blen - 64u,
                                           &poff, &pkind, NULL);
                    for (pi = 64u; pi < Blen && pi < Tlen; ++pi)
                        if (T[pi] != B[pi]) pdiffs += 1u;
                    m2_check(&ctx, "real_second_state_user_type_first_diff",
                             err == LV_OK && base && kind == WP09_DIFF_CONTENT &&
                             c == 1 && expoff >= 64u && expoff < Blen &&
                             off == 48u && d.first_diff_offset == 48u &&
                             d.common_prefix == 48u && d.equal == 0u &&
                             diffs >= 3u && memcmp(T, B, 48u) == 0 &&
                             pkind == WP09_DIFF_CONTENT && poff + 64u == expoff &&
                             pdiffs >= 3u &&
                             wp09_rd_u64(T + expoff) != wp09_rd_u64(B + expoff) &&
                             d.anchor_snapshot_hash == hT.snapshot_hash &&
                             d.current_snapshot_hash == hB.snapshot_hash,
                             "err=%d base=%d off=%llu header_off=48 payload_off=%llu payload_want=%zu kind=%d full_diffs=%zu payload_diffs=%zu anchor_snap=%llx/%llx",
                             (int)err, base, (unsigned long long)off,
                             (unsigned long long)poff, expoff, kind, diffs, pdiffs,
                             (unsigned long long)d.anchor_snapshot_hash,
                             (unsigned long long)hT.snapshot_hash);
                }
            }
            /* symmetric comparison on the other registry */
            err = wp09_compare(g_fxT.services.type_system, B, Blen, &d, &diag);
            m2_check(&ctx, "real_second_state_symmetric_first_diff",
                     err == LV_OK && d.first_diff_offset == 48u &&
                     d.common_prefix == 48u &&
                     d.anchor_snapshot_hash == hB.snapshot_hash &&
                     d.current_snapshot_hash == hT.snapshot_hash,
                     "err=%d off=%llu common=%llu", (int)err,
                     (unsigned long long)d.first_diff_offset,
                     (unsigned long long)d.common_prefix);
        } else {
            m2_check(&ctx, "third_state_export", 0, "build/export/parse failed");
        }
    }

    /* ---- fresh real registry: import replay => identical bytes => equal=1 ---- */
    memset(&diag, 0, sizeof(diag));
    m2_check(&ctx, "import_fixture_boot_committed",
             fresh_fixture(&g_fxI, &diag), "detail=%s",
             diag.detail ? diag.detail : "(null)");
    if (g_fxI.services.type_system != NULL) {
        lv_type_system_stats stI0;
        lv_type_snapshot_import_result ir, ir2;
        lv_checker_record crec;
        memset(&crec, 0, sizeof(crec)); crec.struct_size = (uint32_t)sizeof(crec);
        err = wp09_register_checker(g_fxI.services.type_system, WP09_C1, WP09_T1,
                                    1u, WP09_C1_HASH, m2_check_legal, NULL, &crec, &diag);
        m2_check(&ctx, "import_fixture_checker_reregistered", err == LV_OK,
                 "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "(null)");
        stats_get(&g_fxI, &stI0);
        memset(&ir, 0, sizeof(ir));
        err = wp09_import_buf(g_fxI.services.type_system, B, Blen, 0u, 0u, 0u, &ir, &diag);
        ck_err(&ctx, "import_second_legal_state_ok", err, &diag, LV_OK,
               LV_REASON_NONE, NULL);
        m2_check(&ctx, "import_result_counts_and_generation",
                 err == LV_OK &&
                 ir.verified_checkers == hB.checker_count &&
                 ir.appended_types == hB.type_count - stI0.type_count &&
                 ir.matched_types == stI0.type_count &&
                 ir.status_updates == 0u && ir.new_current_types == 2u &&
                 ir.registry_generation == hB.generation &&
                 ir.snapshot_generation == hB.generation &&
                 ir.snapshot_hash == hB.snapshot_hash,
                 "verified=%u/%u appended=%u want=%u matched=%u/%u status=%u new=%u gen=%llu/%llu snap=%llu/%llu",
                 ir.verified_checkers, hB.checker_count, ir.appended_types,
                 hB.type_count - stI0.type_count, ir.matched_types, stI0.type_count,
                 ir.status_updates, ir.new_current_types,
                 (unsigned long long)ir.registry_generation,
                 (unsigned long long)hB.generation,
                 (unsigned long long)ir.snapshot_generation,
                 (unsigned long long)hB.generation);
        m2_check(&ctx, "import_reexport_byte_identical_to_B",
                 export_bytes(&g_fxI, &Iexp, &Iexplen) && Iexplen == Blen &&
                 memcmp(Iexp, B, Blen) == 0,
                 "len=%zu/%zu", Iexplen, Blen);
        err = wp09_compare(g_fxI.services.type_system, B, Blen, &d, &diag);
        m2_check(&ctx, "imported_registry_compares_equal_to_anchor_B",
                 err == LV_OK && d.equal == 1u &&
                 d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL &&
                 d.first_diff_offset == 0u &&
                 d.anchor_snapshot_hash == hB.snapshot_hash &&
                 d.current_snapshot_hash == hB.snapshot_hash,
                 "err=%d eq=%u kind=%u off=%llu", (int)err, d.equal, d.kind,
                 (unsigned long long)d.first_diff_offset);
        err = wp09_import_buf(g_fxI.services.type_system, B, Blen, 0u, 0u, 0u, &ir2, &diag);
        m2_check(&ctx, "reimport_is_idempotent_zero_change",
                 err == LV_OK && ir2.appended_types == 0u &&
                 ir2.matched_types == hB.type_count &&
                 ir2.status_updates == 0u && ir2.new_current_types == 0u &&
                 ir2.registry_generation == hB.generation &&
                 export_equals(&g_fxI, B, Blen, why, sizeof(why)),
                 "err=%d appended=%u matched=%u/%u gen=%llu/%llu %s", (int)err,
                 ir2.appended_types, ir2.matched_types, hB.type_count,
                 (unsigned long long)ir2.registry_generation,
                 (unsigned long long)hB.generation, why);
    }

    /* ---- anchor validation: malformed / version / hash / bad args ---- */
    {
        uint8_t *m = NULL;
        lv_type_snapshot_diff sentinel;
        char stages[240] = "";
        int ok = 1;
        /* bad magic */
        m = copy_mut(B, Blen, (uint64_t[]){0u}, (uint8_t[]){1u}, 1u, 0);
        memset(&diag, 0, sizeof(diag));
        err = wp09_compare(ts, m, Blen, &d, &diag);
        if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LVMPS_DETAIL_SNAPSHOT_MALFORMED)) { ok = 0; strcat(stages, "magic,"); }
        free(m); m = NULL;
        /* truncated to 63 bytes */
        memset(&diag, 0, sizeof(diag));
        err = wp09_compare(ts, B, 63u, &d, &diag);
        if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LVMPS_DETAIL_SNAPSHOT_MALFORMED)) { ok = 0; strcat(stages, "len63,"); }
        /* empty */
        memset(&diag, 0, sizeof(diag));
        err = wp09_compare(ts, NULL, 0u, &d, &diag);
        if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LVMPS_DETAIL_SNAPSHOT_MALFORMED)) { ok = 0; strcat(stages, "len0,"); }
        /* truncate 1 byte */
        memset(&diag, 0, sizeof(diag));
        err = wp09_compare(ts, B, Blen - 1u, &d, &diag);
        if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LVMPS_DETAIL_SNAPSHOT_MALFORMED)) { ok = 0; strcat(stages, "trunc1,"); }
        /* trailing byte */
        m = (uint8_t *)malloc(Blen + 1u);
        if (m != NULL) {
            memcpy(m, B, Blen); m[Blen] = 0u;
            memset(&diag, 0, sizeof(diag));
            err = wp09_compare(ts, m, Blen + 1u, &d, &diag);
            if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                             LVMPS_DETAIL_SNAPSHOT_MALFORMED)) { ok = 0; strcat(stages, "trail,"); }
            free(m); m = NULL;
        }
        /* header flags non-zero */
        m = copy_mut(B, Blen, (uint64_t[]){20u}, (uint8_t[]){1u}, 1u, 0);
        memset(&diag, 0, sizeof(diag));
        err = wp09_compare(ts, m, Blen, &d, &diag);
        if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LVMPS_DETAIL_SNAPSHOT_MALFORMED)) { ok = 0; strcat(stages, "flags,"); }
        free(m); m = NULL;
        /* counts above caps */
        {
            uint64_t offs[2] = {32u, 36u}; uint8_t xs[1] = {0xFFu};
            int j;
            for (j = 0; j < 2; ++j) {
                uint8_t *x = (uint8_t[]){0xFFu};
                m = copy_mut(B, Blen, &offs[j], x, 1u, 0);
                memset(&diag, 0, sizeof(diag));
                err = wp09_compare(ts, m, Blen, &d, &diag);
                if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DETAIL_SNAPSHOT_MALFORMED)) { ok = 0; strcat(stages, j == 0 ? "checkers," : "types,"); }
                free(m); m = NULL;
            }
            (void)xs;
        }
        /* payload_len mismatch */
        m = (uint8_t *)malloc(Blen);
        if (m != NULL) {
            memcpy(m, B, Blen);
            wp09_wr_u64(m + 40u, hB.payload_len + 1u);
            memset(&diag, 0, sizeof(diag));
            err = wp09_compare(ts, m, Blen, &d, &diag);
            if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                             LVMPS_DETAIL_SNAPSHOT_MALFORMED)) { ok = 0; strcat(stages, "payloadlen,"); }
            free(m); m = NULL;
        }
        m2_check(&ctx, "anchor_malformed_cases_rejected", ok == 1,
                 "failed: %s", stages[0] ? stages : "(none)");
        ok = 1; stages[0] = '\0';
        /* version fields: format, schema, type_contract */
        {
            uint64_t offs[3] = {8u, 12u, 16u};
            int j;
            for (j = 0; j < 3; ++j) {
                m = (uint8_t *)malloc(Blen);
                if (m != NULL) {
                    memcpy(m, B, Blen);
                    wp09_wr_u32(m + offs[j], wp09_rd_u32(B + offs[j]) + 1u);
                    memset(&diag, 0, sizeof(diag));
                    err = wp09_compare(ts, m, Blen, &d, &diag);
                    if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH,
                                     LV_REASON_VERSION_MISMATCH,
                                     LVMPS_DETAIL_SNAPSHOT_VERSION)) { ok = 0; strcat(stages, j == 0 ? "format," : j == 1 ? "schema," : "contract,"); }
                    free(m); m = NULL;
                }
            }
        }
        m2_check(&ctx, "anchor_version_fields_rejected", ok == 1,
                 "failed: %s", stages[0] ? stages : "(none)");
        ok = 1; stages[0] = '\0';
        /* hash fields: payload_hash, snapshot_hash, payload byte without rehash */
        {
            uint64_t offs[2] = {48u, 56u};
            int j;
            for (j = 0; j < 2; ++j) {
                m = copy_mut(B, Blen, &offs[j], (uint8_t[]){1u}, 1u, 0);
                memset(&diag, 0, sizeof(diag));
                err = wp09_compare(ts, m, Blen, &d, &diag);
                if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DETAIL_SNAPSHOT_HASH)) { ok = 0; strcat(stages, j == 0 ? "payloadhash," : "snapshothash,"); }
                free(m); m = NULL;
            }
            m = copy_mut(B, Blen, (uint64_t[]){Blen - 1u}, (uint8_t[]){1u}, 1u, 0);
            memset(&diag, 0, sizeof(diag));
            err = wp09_compare(ts, m, Blen, &d, &diag);
            if (!wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                             LVMPS_DETAIL_SNAPSHOT_HASH)) { ok = 0; strcat(stages, "payload_byte,"); }
            free(m); m = NULL;
        }
        m2_check(&ctx, "anchor_hash_fields_rejected", ok == 1,
                 "failed: %s", stages[0] ? stages : "(none)");
        /* bad compare args */
        ok = 1; stages[0] = '\0';
        memset(&diag, 0, sizeof(diag));
        err = ts->compare_snapshot(ts->ctx, (lv_bytes_in){B, Blen}, NULL, &diag);
        if (!wp09_err_is(err, &diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DETAIL_SNAPSHOT_ARGS)) { ok = 0; strcat(stages, "outnull,"); }
        memset(&sentinel, 0x5A, sizeof(sentinel)); sentinel.struct_size = 1u;
        memset(&diag, 0, sizeof(diag));
        err = ts->compare_snapshot(ts->ctx, (lv_bytes_in){B, Blen}, &sentinel, &diag);
        if (!wp09_err_is(err, &diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DETAIL_SNAPSHOT_ARGS) || sentinel.struct_size != 1u) { ok = 0; strcat(stages, "outsize,"); }
        memset(&sentinel, 0x5A, sizeof(sentinel)); sentinel.struct_size = (uint32_t)sizeof(sentinel); sentinel.flags = 1u;
        memset(&diag, 0, sizeof(diag));
        err = ts->compare_snapshot(ts->ctx, (lv_bytes_in){B, Blen}, &sentinel, &diag);
        if (!wp09_err_is(err, &diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DETAIL_SNAPSHOT_ARGS) || sentinel.flags != 1u || sentinel.equal != 0x5A5A5A5Au) { ok = 0; strcat(stages, "outflags,"); }
        memset(&diag, 0, sizeof(diag));
        err = wp09_compare(ts, NULL, 1u, &d, &diag);
        if (!wp09_err_is(err, &diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DETAIL_SNAPSHOT_ARGS)) { ok = 0; strcat(stages, "anchor_null,"); }
        m2_check(&ctx, "compare_bad_args_rejected", ok == 1,
                 "failed: %s", stages[0] ? stages : "(none)");
        m2_check(&ctx, "all_bad_anchors_left_state_unchanged",
                 export_equals(&g_fx, B, Blen, why, sizeof(why)), "%s", why);
    }

    /* ---- capacity: max-size valid container accepted; over-max rejected ---- */
    {
        const size_t maxb = (size_t)LVMPS_TYPE_SNAPSHOT_MAX_BYTES;
        uint8_t *big = (uint8_t *)calloc(1u, maxb + 1u);
        if (big == NULL) {
            m2_check(&ctx, "capacity_containers_allocated", 0, "oom");
        } else {
            memcpy(big, LVMPS_TYPE_SNAPSHOT_MAGIC, LVMPS_TYPE_SNAPSHOT_MAGIC_LEN);
            wp09_wr_u32(big + 8u, LVMPS_TYPE_SNAPSHOT_FORMAT_V1);
            wp09_wr_u32(big + 12u, LVMPS_TYPE_SNAPSHOT_SCHEMA_V1);
            wp09_wr_u32(big + 16u, LVMPS_TYPE_CONTRACT_VERSION);
            wp09_wr_u32(big + 20u, 0u);
            wp09_wr_u64(big + 24u, 1u);
            wp09_wr_u32(big + 32u, 0u); wp09_wr_u32(big + 36u, 0u);
            wp09_wr_u64(big + 40u, (uint64_t)(maxb - 64u));
            wp09_recompute_container_hashes(big, maxb);
            memset(&diag, 0, sizeof(diag));
            err = wp09_compare(ts, big, maxb, &d, &diag);
            m2_check(&ctx, "capacity_max_size_anchor_accepted_first_diff_exact",
                     err == LV_OK && d.equal == 0u &&
                     d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT &&
                     d.anchor_len == (uint64_t)maxb && d.current_len == (uint64_t)Blen &&
                     d.first_diff_offset == 24u &&
                     d.anchor_snapshot_hash == wp09_rd_u64(big + 56u) &&
                     d.current_snapshot_hash == hB.snapshot_hash &&
                     d.anchor_hash == wp09_fnv1a(big, maxb) &&
                     d.current_hash == wp09_fnv1a(B, Blen),
                     "err=%d off=%llu kinds=%u/%d hash=%llx/%llx", (int)err,
                     (unsigned long long)d.first_diff_offset, d.kind,
                     (int)LV_TYPE_SNAPSHOT_DIFF_CONTENT,
                     (unsigned long long)d.anchor_snapshot_hash,
                     (unsigned long long)wp09_rd_u64(big + 56u));
            /* one byte over the declared max: rejected before reading/writing state */
            memset(&diag, 0, sizeof(diag));
            err = wp09_compare(ts, big, maxb + 1u, &d, &diag);
            m2_check(&ctx, "capacity_over_max_anchor_rejected_malformed",
                     wp09_err_is(err, &diag, LV_E_TYPE_MISMATCH,
                                 LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DETAIL_SNAPSHOT_MALFORMED),
                     "err=%d reason=%d detail=%s", (int)err, (int)diag.reason,
                     diag.detail ? diag.detail : "(null)");
            free(big);
        }
        m2_check(&ctx, "capacity_probe_state_unchanged",
                 export_equals(&g_fx, B, Blen, why, sizeof(why)), "%s", why);
    }

    /* ---- export size-query / short buffer semantics (M2 carry-through) ---- */
    {
        lv_bytes_out bo;
        lv_type_snapshot_info info;
        uint8_t small[64];
        int i, untouched = 1;
        memset(&bo, 0, sizeof(bo)); memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        memset(&diag, 0, sizeof(diag));
        err = ts->export_snapshot(ts->ctx, &bo, &info, &diag);
        m2_check(&ctx, "export_size_query_arena_full_capacity",
                 err == LV_E_ARENA_FULL && diag.reason == LV_REASON_CAPACITY &&
                 diag.detail != NULL &&
                 strcmp(diag.detail, LVMPS_DETAIL_SNAPSHOT_SIZE) == 0 &&
                 bo.len == Blen && info.snapshot_hash == hB.snapshot_hash &&
                 info.generation == hB.generation && info.type_count == hB.type_count,
                 "err=%d len=%zu/%zu reason=%d detail=%s", (int)err, bo.len, Blen,
                 (int)diag.reason, diag.detail ? diag.detail : "(null)");
        memset(small, 0xAA, sizeof(small));
        memset(&bo, 0, sizeof(bo)); bo.buf = small; bo.cap = sizeof(small);
        memset(&diag, 0, sizeof(diag));
        err = ts->export_snapshot(ts->ctx, &bo, &info, &diag);
        for (i = 0; i < (int)sizeof(small); ++i) if (small[i] != 0xAAu) untouched = 0;
        m2_check(&ctx, "export_short_buffer_zero_partial_write",
                 err == LV_E_ARENA_FULL && bo.len == Blen && untouched == 1 &&
                 diag.detail != NULL &&
                 strcmp(diag.detail, LVMPS_DETAIL_SNAPSHOT_SIZE) == 0,
                 "err=%d len=%zu untouched=%d", (int)err, bo.len, untouched);
        m2_check(&ctx, "size_query_left_registry_unchanged",
                 export_equals(&g_fx, B, Blen, why, sizeof(why)), "%s", why);
    }

    /* ---- pure helper lvmps_type_snapshot_first_diff ---- */
    {
        static const uint8_t v1[] = {1,2,3,4};
        static const uint8_t v2[] = {1,2,9,4};
        static const uint8_t v3[] = {1,2};
        static const uint8_t v4[] = {5};
        lv_type_snapshot_diff o;
        uint64_t eoff = 0u, ecommon = 0u; int ekind = 0;
        uint8_t *buf1 = (uint8_t *)malloc(8192u), *buf2 = (uint8_t *)malloc(8192u);
        int all_ok = 1;
        char st[180] = "";
        #define PURE_CHECK(TAG, A, AL, Bp, BL, SZ, FL) do { \
            memset(&o, 0xA5, sizeof(o)); o.struct_size = (SZ); o.flags = (FL); \
            eoff = 0u; ecommon = 0u; ekind = 0; \
            (void)wp09_oracle_diff((A), (AL), (Bp), (BL), &eoff, &ekind, &ecommon); \
            lvmps_diag_clear(&diag); \
            err = lvmps_type_snapshot_first_diff((A), (AL), (Bp), (BL), &o); \
            if (err != LV_OK || o.struct_size != (SZ) || o.flags != (FL) || \
                o.equal != (ekind == WP09_DIFF_EQUAL ? 1u : 0u) || \
                o.kind != (uint32_t)ekind || o.first_diff_offset != eoff || \
                o.common_prefix != ecommon || o.anchor_len != (uint64_t)(AL) || \
                o.current_len != (uint64_t)(BL) || \
                o.anchor_hash != wp09_fnv1a((A), (AL)) || \
                o.current_hash != wp09_fnv1a((Bp), (BL)) || \
                o.anchor_snapshot_hash != 0u || o.current_snapshot_hash != 0u || \
                o.reserved != 0u) { all_ok = 0; strcat(st, TAG); strcat(st, ","); } \
        } while (0)
        PURE_CHECK("empty", NULL, 0u, NULL, 0u, 11u, 9u);
        PURE_CHECK("equal", v1, 4u, v1, 4u, (uint32_t)sizeof(o), 0u);
        PURE_CHECK("content", v1, 4u, v2, 4u, (uint32_t)sizeof(o), 0u);
        PURE_CHECK("prefix", v3, 2u, v1, 4u, (uint32_t)sizeof(o), 0u);
        PURE_CHECK("prefix_rev", v1, 4u, v3, 2u, (uint32_t)sizeof(o), 0u);
        PURE_CHECK("one_empty", NULL, 0u, v4, 1u, (uint32_t)sizeof(o), 0u);
        PURE_CHECK("null_empty_left", NULL, 0u, v4, 1u, (uint32_t)sizeof(o), 0u);
        m2_check(&ctx, "pure_helper_vector_cases_match_oracle", all_ok == 1,
                 "failed: %s", st[0] ? st : "(none)");
        /* NULL arguments */
        memset(&o, 0, sizeof(o));
        err = lvmps_type_snapshot_first_diff(v1, 4u, v1, 4u, NULL);
        {
            int ok = (err == LV_E_INTERNAL);
            err = lvmps_type_snapshot_first_diff(NULL, 1u, v1, 4u, &o);
            ok = ok && err == LV_E_INTERNAL;
            err = lvmps_type_snapshot_first_diff(v1, 4u, NULL, 1u, &o);
            ok = ok && err == LV_E_INTERNAL;
            m2_check(&ctx, "pure_helper_null_args_rejected", ok == 1, "ok=%d", ok);
        }
        /* 8192 byte vectors */
        all_ok = 1; st[0] = '\0';
        if (buf1 != NULL && buf2 != NULL) {
            size_t i;
            for (i = 0u; i < 8192u; ++i) { buf1[i] = (uint8_t)(i * 31u + 7u); buf2[i] = buf1[i]; }
            PURE_CHECK("large_equal", buf1, 8192u, buf2, 8192u, (uint32_t)sizeof(o), 0u);
            buf2[4321] ^= 0x5Au;
            PURE_CHECK("large_content", buf1, 8192u, buf2, 8192u, (uint32_t)sizeof(o), 0u);
            PURE_CHECK("large_prefix_b", buf1, 8192u, buf2, 8192u, (uint32_t)sizeof(o), 0u);
            PURE_CHECK("large_prefix_left", buf2, 4000u, buf1, 8192u, (uint32_t)sizeof(o), 0u);
        }
        m2_check(&ctx, "pure_helper_large_and_prefix_vectors", all_ok == 1,
                 "failed: %s", st[0] ? st : "(none)");
        /* deterministic differential sweep */
        all_ok = 1; st[0] = '\0';
        if (buf1 != NULL && buf2 != NULL) {
            uint32_t seed = 0x13579BDFu;
            int t;
            for (t = 0; t < 200; ++t) {
                size_t al, bl, i;
                seed = seed * 1664525u + 1013904223u; al = (size_t)(seed % 300u);
                seed = seed * 1664525u + 1013904223u; bl = (size_t)(seed % 300u);
                for (i = 0u; i < al; ++i) { seed = seed * 1664525u + 1013904223u; buf1[i] = (uint8_t)(seed >> 24); }
                for (i = 0u; i < bl; ++i) { seed = seed * 1664525u + 1013904223u; buf2[i] = (uint8_t)(seed >> 24); }
                if ((t % 3) == 0 && al > 0u && bl > 0u) {
                    size_t shared = al < bl ? al : bl;
                    for (i = 0u; i < shared; ++i) buf2[i] = buf1[i];
                    if (bl > al) bl = al;
                }
                {
                    uint64_t ooff = 0u, ocommon = 0u; int okind = 0;
                    memset(&o, 0, sizeof(o)); o.struct_size = (uint32_t)sizeof(o);
                    o.flags = 0u;
                    (void)wp09_oracle_diff(buf1, al, buf2, bl, &ooff, &okind, &ocommon);
                    err = lvmps_type_snapshot_first_diff(buf1, al, buf2, bl, &o);
                    if (err != LV_OK || o.equal != (okind == WP09_DIFF_EQUAL ? 1u : 0u) ||
                        o.kind != (uint32_t)okind || o.first_diff_offset != ooff ||
                        o.common_prefix != ocommon || o.anchor_len != (uint64_t)al ||
                        o.current_len != (uint64_t)bl ||
                        o.anchor_hash != wp09_fnv1a(buf1, al) ||
                        o.current_hash != wp09_fnv1a(buf2, bl) ||
                        o.anchor_snapshot_hash != 0u || o.current_snapshot_hash != 0u) {
                        all_ok = 0; (void)snprintf(st, sizeof(st), "t=%d al=%zu bl=%zu", t, al, bl);
                        break;
                    }
                }
            }
        }
        m2_check(&ctx, "pure_helper_differential_sweep_200_pairs", all_ok == 1,
                 "%s", st[0] ? st : "all matched");
        free(buf1); free(buf2);
        #undef PURE_CHECK
    }

    /* ---- pure helper and compare_snapshot agree on the same real state pair ---- */
    {
        lv_type_snapshot_diff pd, cd;
        int kind = 0; uint64_t off = 0u, common = 0u;
        memset(&pd, 0, sizeof(pd)); pd.struct_size = (uint32_t)sizeof(pd);
        err = lvmps_type_snapshot_first_diff(A, Alen, B, Blen, &pd);
        memset(&cd, 0, sizeof(cd)); cd.struct_size = (uint32_t)sizeof(cd);
        { lv_diag dd; memset(&dd, 0, sizeof(dd));
          if (ts->compare_snapshot(ts->ctx, (lv_bytes_in){A, Alen}, &cd, &dd) != LV_OK) err = LV_E_INTERNAL; }
        m2_check(&ctx, "pure_helper_matches_compare_on_real_pair",
                 err == LV_OK && diff_base_ok(&pd, A, Alen, B, Blen,
                                              (uint32_t)sizeof(pd), 0u,
                                              &off, &kind, &common) &&
                 pd.equal == cd.equal && pd.kind == cd.kind &&
                 pd.first_diff_offset == cd.first_diff_offset &&
                 pd.common_prefix == cd.common_prefix &&
                 pd.anchor_hash == cd.anchor_hash && pd.current_hash == cd.current_hash &&
                 pd.anchor_len == cd.anchor_len && pd.current_len == cd.current_len &&
                 pd.first_diff_offset == 24u && pd.anchor_snapshot_hash == 0u &&
                 cd.anchor_snapshot_hash == hA.snapshot_hash &&
                 cd.current_snapshot_hash == hB.snapshot_hash,
                 "err=%d pd off=%llu cd off=%llu kind=%u/%u pd.anchor_snap=%llx cd.anchor_snap=%llx",
                 (int)err, (unsigned long long)pd.first_diff_offset,
                 (unsigned long long)cd.first_diff_offset, pd.kind, cd.kind,
                 (unsigned long long)pd.anchor_snapshot_hash,
                 (unsigned long long)cd.anchor_snapshot_hash);
    }

    /* ---- truncation boundary for the pure helper (prefix of a valid container) ---- */
    {
        lv_type_snapshot_diff td;
        uint64_t off = 0u, common = 0u; int kind = 0;
        memset(&td, 0, sizeof(td)); td.struct_size = (uint32_t)sizeof(td);
        err = lvmps_type_snapshot_first_diff(B, Blen - 7u, B, Blen, &td);
        m2_check(&ctx, "pure_helper_truncated_container_kind_length",
                 err == LV_OK && diff_base_ok(&td, B, Blen - 7u, B, Blen,
                                              (uint32_t)sizeof(td), 0u, &off,
                                              &kind, &common) &&
                 kind == WP09_DIFF_LENGTH && td.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_LENGTH &&
                 td.first_diff_offset == (uint64_t)(Blen - 7u) && td.equal == 0u &&
                 td.anchor_snapshot_hash == 0u && td.current_snapshot_hash == 0u,
                 "err=%d kind=%d off=%llu want=%zu", (int)err, kind,
                 (unsigned long long)td.first_diff_offset, Blen - 7u);
    }

    free(S0); free(A); free(B); free(T); free(Iexp);
    (void)S0len; (void)i0; (void)iA; (void)iB; (void)iT;
    return m2_finish(&ctx);
}

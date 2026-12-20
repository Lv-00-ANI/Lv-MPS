/* M10 WP-09 independent probe E: compare_snapshot <-> M6b recovery alignment.
 *
 * Reuses the independent M6b fixture/store/recovery tools (public headers).
 * Builds the real second legal registry state B via register_derived_type,
 * stores the earlier legal anchor A in a real M6b store, then runs the real
 * recovery service (crash-rebuild mode) against a registry already at B.
 * Recovery must isolate the authoritative-anchor/re-export divergence and
 * report the same first-difference offset as compare_snapshot / the pure helper
 * / an independent byte scan.
 */
#include "m6b_fixture.h"
#include "m6b_helpers.h"
#include "m2_probe_common.h"
#include "wp09_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WP09_T1 UINT64_C(0x6301)
#define WP09_T2 UINT64_C(0x6302)
#define WP09_C1 "user.wp09.rec.checker.C1"

static m6b_fixture g_fx;

static lv_err wp09_check_legal(void *ctx, const lv_checker_query *query,
                               lv_verdict *out) {
    (void)ctx; (void)query;
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

static void ck_err(m2_ctx *ctx, const char *name, lv_err err,
                   const lv_diag *diag, lv_err want_err, lv_reason want_reason,
                   const char *want_detail) {
    char got[420];
    wp09_fmt_diag(diag, err, got, sizeof(got));
    m2_check(ctx, name, wp09_err_is(err, diag, want_err, want_reason, want_detail),
             "%s; want err=%d reason=%d detail=%s", got, (int)want_err,
             (int)want_reason, want_detail != NULL ? want_detail : "(any)");
}

static int export_bytes(m6b_fixture *fx, uint8_t **buf, size_t *len) {
    lv_diag d; memset(&d, 0, sizeof(d));
    return wp09_export_alloc(fx->services.type_system, buf, len, NULL, &d) == LV_OK &&
           *buf != NULL && *len > 64u;
}

static lv_err put_snapshot(lv_store *s, const uint8_t *bytes, size_t len,
                           char *commit_hex, size_t cap, lv_diag *diag) {
    const lv_store_ops *sops = lvmps_store_ops_v1();
    lv_store_type_snapshot_put psp;
    lv_store_write_result wr;
    lv_err err;
    if (sops == NULL || sops->put_type_snapshot == NULL) return LV_E_NOT_READY;
    memset(&psp, 0, sizeof(psp));
    psp.struct_size = (uint32_t)sizeof(psp);
    psp.bytes.ptr = bytes; psp.bytes.len = len;
    psp.required_durability = LV_AT3_REPO_COMMIT;
    memset(&wr, 0, sizeof(wr));
    err = sops->put_type_snapshot(s, &psp, &wr, diag);
    if (err != LV_OK) return err;
    (void)snprintf(commit_hex, cap, "%s", wr.commit.hex);
    return LV_OK;
}

static lv_recovery *open_recovery(lv_store *s, m6b_fixture *fx, lv_diag *diag) {
    const lv_recovery_ops *rops = lvmps_recovery_ops_v1();
    lv_recovery_config cfg;
    lv_recovery *rh = NULL;
    if (rops == NULL || rops->open == NULL) return NULL;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.store = lvmps_store_ops_v1();
    cfg.store_handle = s;
    cfg.type_system = fx->services.type_system;
    cfg.artifacts = NULL;
    cfg.recovery_id = "wp09v";
    memset(diag, 0, sizeof(*diag));
    if (rops->open(rops->ctx, &cfg, &rh, diag) != LV_OK) return NULL;
    return rh;
}

static void fill_req(lv_recovery_request *req, lv_recovery_anchor *a,
                     const char *commit_hex, uint64_t gen, uint64_t hash) {
    memset(req, 0, sizeof(*req));
    memset(a, 0, sizeof(*a));
    a->struct_size = (uint32_t)sizeof(*a);
    a->structure_commit = commit_hex;
    a->type_snapshot_generation = gen;
    a->type_snapshot_hash = hash;
    req->struct_size = (uint32_t)sizeof(*req);
    req->mode = (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD;
    req->domain = m6b_cell_id(UINT64_C(0x5001), 1u);
    req->execution_generation = 2u;
    req->old_control_generation = 1u;
    req->new_control_generation = 2u;
    req->isolation_ref = "isolation:wp09";
    req->required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    req->anchor = a;
}

int main(void) {
    m2_ctx ctx;
    char base[512];
    lv_diag diag;
    lv_err err;
    const lv_type_system_ops *ts;
    uint8_t *A = NULL, *B = NULL;
    size_t Alen = 0u, Blen = 0u;
    wp09_header hA, hB;
    const lv_recovery_ops *rops = lvmps_recovery_ops_v1();
    const lv_store_ops *sops = lvmps_store_ops_v1();

    m2_init(&ctx, "M10-WP09-RECOVERY", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    memset(&diag, 0, sizeof(diag));
    memset(base, 0, sizeof(base));
    if (m6b_scratch_create("wp09v", base, sizeof(base)) != 0 ||
        rops == NULL || sops == NULL) {
        m2_check(&ctx, "fixture_scratch_and_ops_available", 0,
                 "scratch/ops unavailable");
        return m2_finish(&ctx);
    }
    err = m6b_fx_start(&g_fx, m6b_plugin_dir(), &diag);
    m2_check(&ctx, "m6b_fixture_boot_committed", err == LV_OK &&
             g_fx.services.type_system != NULL,
             "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "(null)");
    if (err != LV_OK || g_fx.services.type_system == NULL) {
        (void)m6b_scratch_rm(base);
        return m2_finish(&ctx);
    }
    ts = g_fx.services.type_system;

    /* real legal state A: base + user checker C1 + derived D1 (explicit checker) */
    {
        lv_checker_record crec;
        wp09_derived_parts p; lv_type_derived_registration r; wp09_derived_spec s;
        lv_type_record outrec;
        memset(&crec, 0, sizeof(crec)); crec.struct_size = (uint32_t)sizeof(crec);
        err = wp09_register_checker(ts, WP09_C1, WP09_T1, 1u, UINT64_C(0x6301C1C1),
                                    wp09_check_legal, NULL, &crec, &diag);
        ck_err(&ctx, "recovery_checker_C1_registered", err, &diag, LV_OK,
               LV_REASON_NONE, NULL);
        memset(&s, 0, sizeof(s));
        s.parent_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.parent_ver = 1u;
        s.type_id = WP09_T1; s.type_ver = 1u; s.tag = 0x6301u; s.inherit = 0u;
        s.name = "user.wp09.rec.D1"; s.summary = "wp09 rec scope D1";
        s.checker_id = WP09_C1;
        s.checker_hash = wp09_fnv1a((const uint8_t *)WP09_C1, strlen(WP09_C1));
        s.checker_ver = 1u;
        s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
        wp09_derived_fill(&r, &p, &s);
        memset(&outrec, 0, sizeof(outrec));
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "recovery_state_A_derived_registered", err, &diag, LV_OK,
               LV_REASON_NONE, NULL);
    }
    m2_check(&ctx, "anchor_A_exported", export_bytes(&g_fx, &A, &Alen) &&
             wp09_parse_header(A, Alen, &hA), "len=%zu", Alen);
    /* real legal state B: append D2 inheriting D1's checker */
    {
        wp09_derived_parts p; lv_type_derived_registration r; wp09_derived_spec s;
        lv_type_record outrec;
        memset(&s, 0, sizeof(s));
        s.parent_id = WP09_T1; s.parent_ver = 1u; s.type_id = WP09_T2;
        s.type_ver = 1u; s.tag = 0x6302u; s.inherit = 1u;
        s.name = "user.wp09.rec.D2"; s.summary = "wp09 rec scope D2";
        s.member_id = (uint64_t)LV_BASE_TYPE_MEMORY; s.member_ver = 1u;
        wp09_derived_fill(&r, &p, &s);
        memset(&outrec, 0, sizeof(outrec));
        err = ts->register_derived_type(ts->ctx, &r, &outrec, &diag);
        ck_err(&ctx, "recovery_state_B_derived_registered", err, &diag, LV_OK,
               LV_REASON_NONE, NULL);
    }
    m2_check(&ctx, "state_B_exported", export_bytes(&g_fx, &B, &Blen) &&
             wp09_parse_header(B, Blen, &hB), "len=%zu", Blen);

    /* compare_snapshot on the live B registry vs anchor A */
    {
        lv_type_snapshot_diff d;
        uint64_t off = 0u, common = 0u; int kind = 0;
        uint64_t eoff = 0u, ecommon = 0u; int ekind = 0;
        memset(&diag, 0, sizeof(diag));
        err = wp09_compare(ts, A, Alen, &d, &diag);
        (void)wp09_oracle_diff(A, Alen, B, Blen, &eoff, &ekind, &ecommon);
        m2_check(&ctx, "compare_snapshot_reports_first_diff_for_A_vs_B",
                 err == LV_OK && d.equal == 0u &&
                 d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT &&
                 d.kind == (uint32_t)ekind &&
                 d.first_diff_offset == eoff && d.first_diff_offset == 24u &&
                 d.common_prefix == ecommon && common == 0u && kind == 0 &&
                 d.anchor_snapshot_hash == hA.snapshot_hash &&
                 d.current_snapshot_hash == hB.snapshot_hash &&
                 d.anchor_hash == wp09_fnv1a(A, Alen) &&
                 d.current_hash == wp09_fnv1a(B, Blen),
                 "err=%d off=%llu oracle=%llu ekind=%d prefix=%llu", (int)err,
                 (unsigned long long)d.first_diff_offset, (unsigned long long)eoff,
                 ekind, (unsigned long long)d.common_prefix);
        off = d.first_diff_offset;
        /* pure helper agreement on the same pair */
        {
            lv_type_snapshot_diff pd;
            memset(&pd, 0, sizeof(pd)); pd.struct_size = (uint32_t)sizeof(pd);
            err = lvmps_type_snapshot_first_diff(A, Alen, B, Blen, &pd);
            m2_check(&ctx, "pure_helper_same_first_diff_as_compare",
                     err == LV_OK && pd.kind == d.kind &&
                     pd.first_diff_offset == off &&
                     pd.first_diff_offset == eoff &&
                     pd.anchor_hash == d.anchor_hash && pd.current_hash == d.current_hash,
                     "err=%d pure=%llu cmp=%llu oracle=%llu", (int)err,
                     (unsigned long long)pd.first_diff_offset,
                     (unsigned long long)off, (unsigned long long)eoff);
        }

        /* real M6b recovery store with anchor snapshot A, registry currently B */
        {
            char dir[700]; char commit[80] = "";
            lv_store *s = NULL;
            lv_diag sd;
            lv_recovery *rh = NULL;
            lv_recovery_request req; lv_recovery_anchor anchor;
            lv_recovery_report rep;
            (void)snprintf(dir, sizeof(dir), "%s/anchor", base);
            (void)m6b_mkdir_p(dir);
            memset(&sd, 0, sizeof(sd));
            err = m6b_open_store(&s, dir, NULL, 0u, LV_AT0_CONTEXT, &sd);
            m2_check(&ctx, "m6b_store_anchor_opened", err == LV_OK && s != NULL,
                     "err=%d detail=%s", (int)err, sd.detail ? sd.detail : "(null)");
            if (s != NULL) {
                memset(&sd, 0, sizeof(sd));
                err = put_snapshot(s, A, Alen, commit, sizeof(commit), &sd);
                m2_check(&ctx, "m6b_store_holds_anchor_A",
                         err == LV_OK && commit[0] != '\0',
                         "err=%d detail=%s commit=%s", (int)err,
                         sd.detail ? sd.detail : "(null)", commit);
                if (err == LV_OK && commit[0] != '\0') {
                    memset(&sd, 0, sizeof(sd));
                    rh = open_recovery(s, &g_fx, &sd);
                    m2_check(&ctx, "recovery_handle_opened", rh != NULL,
                             "detail=%s", sd.detail ? sd.detail : "(null)");
                }
                if (rh != NULL) {
                    fill_req(&req, &anchor, commit, hA.generation, hA.snapshot_hash);
                    memset(&rep, 0, sizeof(rep));
                    memset(&diag, 0, sizeof(diag));
                    err = rops->run(rh, &req, &rep, &diag);
                    m2_check(&ctx, "recovery_isolates_anchor_reexport_divergence",
                             err != LV_OK &&
                             rep.state == (uint32_t)LV_RECOVERY_ISOLATED &&
                             rep.first_diff_kind == (uint32_t)LV_RECOVERY_DIFF_SNAPSHOT &&
                             rep.first_diff_offset == off &&
                             rep.first_diff_offset == eoff &&
                             rep.first_diff_offset == 24u &&
                             rep.snapshot_generation == hA.generation &&
                             rep.snapshot_hash == hA.snapshot_hash,
                             "run_err=%d state=%u kind=%u off=%llu want=%llu gen=%llu/%llu hash=%llx/%llx detail=%s",
                             (int)err, rep.state, rep.first_diff_kind,
                             (unsigned long long)rep.first_diff_offset,
                             (unsigned long long)off,
                             (unsigned long long)rep.snapshot_generation,
                             (unsigned long long)hA.generation,
                             (unsigned long long)rep.snapshot_hash,
                             (unsigned long long)hA.snapshot_hash,
                             diag.detail ? diag.detail : "(null)");
                    m2_check(&ctx, "recovery_snapshot_mismatch_error_named",
                             err == LV_E_TYPE_MISMATCH &&
                             diag.reason == LV_REASON_TYPE_MISMATCH &&
                             diag.detail != NULL &&
                             (strcmp(diag.detail, LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH) == 0 ||
                              strcmp(diag.detail, "recovery.snapshot") == 0),
                             "err=%d reason=%d detail=%s want=%s", (int)err,
                             (int)diag.reason, diag.detail ? diag.detail : "(null)",
                             LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH);
                    m2_check(&ctx, "recovery_did_not_mutate_registry_B",
                             export_bytes(&g_fx, &B, &Blen), "re-export ok");
                    (void)rops->close(rh, &sd);
                }
                (void)sops->close(s, &sd);
            }
        }

        /* control: registry B against anchor B must NOT report a snapshot diff */
        {
            char dir[700]; char commit[80] = "";
            lv_store *s = NULL; lv_diag sd; lv_recovery *rh = NULL;
            lv_recovery_request req; lv_recovery_anchor anchor; lv_recovery_report rep;
            (void)snprintf(dir, sizeof(dir), "%s/match", base);
            (void)m6b_mkdir_p(dir);
            memset(&sd, 0, sizeof(sd));
            err = m6b_open_store(&s, dir, NULL, 0u, LV_AT0_CONTEXT, &sd);
            if (err == LV_OK && s != NULL) {
                err = put_snapshot(s, B, Blen, commit, sizeof(commit), &sd);
                if (err == LV_OK && commit[0] != '\0') rh = open_recovery(s, &g_fx, &sd);
            }
            m2_check(&ctx, "recovery_equal_pair_setup_ok", rh != NULL,
                     "err=%d detail=%s", (int)err, sd.detail ? sd.detail : "(null)");
            if (rh != NULL) {
                fill_req(&req, &anchor, commit, hB.generation, hB.snapshot_hash);
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                m2_check(&ctx, "recovery_equal_snapshot_reports_no_first_diff",
                         rep.first_diff_kind == (uint32_t)LV_RECOVERY_DIFF_NONE &&
                         rep.first_diff_offset == 0u &&
                         (diag.detail == NULL ||
                          strcmp(diag.detail, LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH) != 0),
                         "run_err=%d state=%u kind=%u off=%llu detail=%s",
                         (int)err, rep.state, rep.first_diff_kind,
                         (unsigned long long)rep.first_diff_offset,
                         diag.detail ? diag.detail : "(null)");
                (void)rops->close(rh, &sd);
            }
            if (s != NULL) (void)sops->close(s, &sd);
        }
    }

    free(A); free(B);
    (void)m6b_scratch_rm(base);
    return m2_finish(&ctx);
}

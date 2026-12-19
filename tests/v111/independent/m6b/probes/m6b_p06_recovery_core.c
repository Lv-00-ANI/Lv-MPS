/* M6b-P06: recovery core: preconditions, history, snapshot import/reexport
 * first-diff, AUTH/DISPOSAL/MODE/TYPE_BINDING, instances ALIVE/LOST/
 * UNVERIFIABLE, normal migration vs crash rebuild, tombstone fail-closed.
 * Independent verification, task-50. Oracle: O6. */
#include "m6b_fixture.h"
#include "m6b_helpers.h"
#include "m6b_model.h"
#include "m6b_inputs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static m6b_ctx g;
static m6b_fixture fx;
static uint64_t g_dom = 0x5001ull;
static lv_type_record g_trec;

static void ck_err(const char *name, lv_err err, const lv_diag *diag,
                   lv_err st, lv_reason rs, const char *detail) {
    char buf[420];
    m6b_fmt_diag(diag, err, buf, sizeof(buf));
    m6b_check(&g, name, m6b_expect_err(err, diag, st, rs, detail),
              "got %s; want err=%d reason=%d detail=%s", buf, (int)st, (int)rs, detail);
}

typedef struct scn {
    int auth, disposal, mode, mode_expired, type_match, type_foreign;
    const uint8_t *snap;
    size_t snap_len;
    uint64_t snap_gen, snap_hash;
    const uint8_t *reg;
    size_t reg_len;
    const char *reg_name;
    int cache;
    const uint8_t *cache_payload;
    size_t cache_len;
    const uint8_t *retire;
    size_t retire_len;
    const char *retire_name;
} scn;

static lv_err scn_build(lv_store *s, const scn *sc, char *anchor, size_t acap,
                        lv_diag *diag) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_write_result wr;
    lv_store_type_snapshot_put psp;
    lv_err err;
    char last[80] = "";
    memset(&wr, 0, sizeof(wr));
    memset(&psp, 0, sizeof(psp));
    psp.struct_size = (uint32_t)sizeof(psp);
    psp.bytes.ptr = sc->snap;
    psp.bytes.len = sc->snap_len;
    psp.required_durability = LV_AT3_REPO_COMMIT;
    memset(diag, 0, sizeof(*diag));
    err = ops->put_type_snapshot(s, &psp, &wr, diag);
    if (err != LV_OK) return err;
    (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    if (sc->auth) {
        lv_binding_record r;
        m6b_bind_auth_default(&r, M6B_FX_REALM, g_dom, 1u);
        memset(diag, 0, sizeof(*diag));
        err = ops->put_binding(s, &r, LV_AT3_REPO_COMMIT, &wr, diag);
        if (err != LV_OK) return err;
        (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    }
    if (sc->disposal) {
        lv_binding_record r;
        m6b_bind_disposal_default(&r, M6B_FX_REALM, g_dom, 1u, 0x5555666677778888ull);
        memset(diag, 0, sizeof(*diag));
        err = ops->put_binding(s, &r, LV_AT3_REPO_COMMIT, &wr, diag);
        if (err != LV_OK) return err;
        (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    }
    if (sc->mode || sc->mode_expired) {
        lv_binding_record r;
        m6b_bind_mode_grant(&r, M6B_FX_REALM, g_dom, 1u, 0x4242424242424242ull,
                            LV_MODE_SUBJECT_REL_NONE);
        if (sc->mode_expired) {
            r.expires_at_ns = 1000u;
            r.boot_generation = 1u;
        }
        memset(diag, 0, sizeof(*diag));
        err = ops->put_binding(s, &r, LV_AT3_REPO_COMMIT, &wr, diag);
        if (err != LV_OK) return err;
        (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    }
    if (sc->type_match || sc->type_foreign) {
        lv_binding_record r;
        lv_cell_id cell = m6b_cell_id(g_dom, 1u);
        if (sc->type_match) m6b_bind_type_match(&r, &g_trec, &cell, 1u);
        else m6b_bind_type_foreign(&r, &cell, 1u);
        memset(diag, 0, sizeof(*diag));
        err = ops->put_binding(s, &r, LV_AT3_REPO_COMMIT, &wr, diag);
        if (err != LV_OK) return err;
        (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    }
    if (sc->reg != NULL) {
        memset(&wr, 0, sizeof(wr));
        memset(diag, 0, sizeof(*diag));
        err = m6b_store_publish(s, LV_STORE_AREA_STRUCTURE, M6B_STORE_INSTANCE_NAMESPACE,
                                sc->reg_name, sc->reg, sc->reg_len, NULL,
                                LV_AT3_REPO_COMMIT, &wr, diag);
        if (err != LV_OK) return err;
        (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    }
    if (sc->cache) {
        uint8_t keybuf[16];
        (void)snprintf((char *)keybuf, sizeof(keybuf), "%s", "m6bv-key");
        memset(&wr, 0, sizeof(wr));
        memset(diag, 0, sizeof(*diag));
        err = m6b_store_cache_put(s, LV_BASE_TYPE_MEMORY, 1u, 0xC0FFEEull, 0x1234ull,
                                  sc->cache_payload, sc->cache_len,
                                  LV_AT1_ATOMIC_REPLACE, &wr, diag);
        if (err != LV_OK) return err;
    }
    if (sc->retire != NULL) {
        memset(&wr, 0, sizeof(wr));
        memset(diag, 0, sizeof(*diag));
        err = m6b_store_publish(s, LV_STORE_AREA_STRUCTURE, "retirement", sc->retire_name,
                                sc->retire, sc->retire_len, NULL, LV_AT3_REPO_COMMIT,
                                &wr, diag);
        if (err != LV_OK) return err;
        (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    }
    if (last[0] == '\0') return LV_E_NOT_READY;
    (void)snprintf(anchor, acap, "%s", last);
    return LV_OK;
}

static lv_recovery *rec_open(lv_store *s, lv_artifact_ops *ao, lv_diag *diag) {
    const lv_recovery_ops *rops = lvmps_recovery_ops_v1();
    lv_recovery_config cfg;
    lv_recovery *rh = NULL;
    if (rops == NULL || rops->open == NULL) return NULL;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.store = lvmps_store_ops_v1();
    cfg.store_handle = s;
    cfg.type_system = fx.services.type_system;
    cfg.artifacts = ao;
    cfg.recovery_id = "m6bv";
    memset(diag, 0, sizeof(*diag));
    if (rops->open(rops->ctx, &cfg, &rh, diag) != LV_OK) return NULL;
    return rh;
}

static void req_init(lv_recovery_request *req, const char *anchor, uint64_t gen,
                     uint64_t hash, uint32_t mode) {
    memset(req, 0, sizeof(*req));
    req->struct_size = (uint32_t)sizeof(*req);
    req->mode = mode;
    req->domain = m6b_cell_id(g_dom, 1u);
    req->execution_generation = 2u;
    req->old_control_generation = 1u;
    req->new_control_generation = 2u;
    req->isolation_ref = "isolation:test";
    req->required_durability = LV_AT2_MULTI_FILE;
    req->anchor = (const lv_recovery_anchor *)malloc(sizeof(lv_recovery_anchor));
    memset((void *)req->anchor, 0, sizeof(lv_recovery_anchor));
    lv_recovery_anchor *a = (lv_recovery_anchor *)req->anchor;
    a->struct_size = (uint32_t)sizeof(*a);
    a->structure_commit = anchor;
    a->type_snapshot_generation = gen;
    a->type_snapshot_hash = hash;
    req->domain = m6b_cell_id(g_dom, 1u);
}

static int scan_count(lv_store *s, uint64_t writer, lv_diag *diag) {
    lv_log_record recs[32];
    uint8_t pbuf[4096];
    lv_store_log_scan_result sr;
    memset(diag, 0, sizeof(*diag));
    if (m6b_store_scan_log(s, writer, 0, recs, 32, pbuf, sizeof(pbuf), &sr, diag) != LV_OK)
        return -1;
    return (int)sr.records_read;
}

static char g_regerr[160] = "";
static lv_err make_reg(const char *name, const char *image_commit, uint32_t image_flags,
                       const char *art_name, const uint8_t *art_digest, uint64_t art_size,
                       uint8_t **out, size_t *out_len) {
    lv_diag rd;
    m6b_instance_registration reg;
    m6b_registration_artifact art;
    lv_bytes_out bo;
    lv_err err;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.format = M6B_STORE_REGISTRATION_FORMAT_V1;
    reg.cell = m6b_cell_id(g_dom, 1u);
    reg.instance_generation = 1u;
    reg.instance_name = name;
    reg.image_repo = "lv-mps";
    reg.image_commit = image_commit;
    reg.image_flags = image_flags;
    reg.image_format = LVMPS_IMAGE_FORMAT_VERSION;
    reg.abi_major = LVMPS_ABI_MAJOR;
    reg.abi_minor = LVMPS_ABI_MINOR;
    reg.abi_patch = LVMPS_ABI_PATCH;
    reg.codec_version = LVMPS_CODEC_VERSION;
    reg.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    reg.manifest_root = "";
    reg.compat_manifest = "";
    reg.signature_ref = "";
    reg.registered_at_ns = 1000u;
    reg.registration_generation = 1u;
    reg.registered_by = "m6bv";
    if (art_name != NULL) {
        memset(&art, 0, sizeof(art));
        art.name = art_name;
        art.digest.algorithm = LVMPS_DIGEST_SHA256;
        memcpy(art.digest.bytes, art_digest, 32);
        art.size = art_size;
        reg.artifacts = &art;
        reg.artifact_count = 1u;
    }
    memset(&bo, 0, sizeof(bo));
    memset(out, 0, sizeof(*out));
    memset(&rd, 0, sizeof(rd));
    err = lvmps_store_registration_encode(&reg, &bo, &rd);
    if (err != LV_E_ARENA_FULL || bo.len == 0) {
        (void)snprintf(g_regerr, sizeof(g_regerr), "err=%d detail=%s", (int)err,
                       rd.detail ? rd.detail : "NULL");
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    *out = (uint8_t *)malloc(bo.len);
    if (*out == NULL) return LV_E_ARENA_FULL;
    bo.buf = *out;
    bo.cap = bo.len;
    bo.len = 0;
    memset(&rd, 0, sizeof(rd));
    err = lvmps_store_registration_encode(&reg, &bo, &rd);
    if (err != LV_OK) {
        (void)snprintf(g_regerr, sizeof(g_regerr), "err=%d detail=%s", (int)err,
                       rd.detail ? rd.detail : "NULL");
        free(*out); *out = NULL; return err;
    }
    *out_len = bo.len;
    return LV_OK;
}

static void free_req(lv_recovery_request *req) {
    free((void *)req->anchor);
    req->anchor = NULL;
}

int main(void) {
    m6b_init(&g, "M6b-P06", "real-abi");
    char base[512];
    lv_diag diag;
    lv_err err;
    uint8_t *A = NULL;
    size_t Alen = 0;
    uint64_t gen = 0, hash = 0;
    m6bv_ts_view tsv;
    const lv_recovery_ops *rops = lvmps_recovery_ops_v1();
    const lv_store_ops *sops = lvmps_store_ops_v1();

    if (m6b_scratch_create("p06", base, sizeof(base)) != 0 || rops == NULL || sops == NULL) {
        m6b_blocked(&g, "scratch_or_ops", "ops/scratch unavailable");
        return m6b_finish(&g);
    }
    memset(&diag, 0, sizeof(diag));
    err = m6b_fx_start(&fx, m6b_plugin_dir(), &diag);
    if (err != LV_OK || fx.services.type_system == NULL) {
        m6b_blocked(&g, "fixture.start", "boot failed: %s", diag.detail ? diag.detail : "?");
        (void)m6b_scratch_rm(base);
        return m6b_finish(&g);
    }
    memset(&g_trec, 0, sizeof(g_trec));
    memset(&diag, 0, sizeof(diag));
    err = fx.services.type_system->get_type_by_tag(fx.services.type_system->ctx,
                                                   LV_BASE_TYPE_MEMORY, 1u, &g_trec, &diag);
    if (err != LV_OK) {
        m6b_blocked(&g, "base_type", "base.memory v1 unavailable");
        (void)m6b_scratch_rm(base);
        return m6b_finish(&g);
    }
    /* export snapshot A */
    {
        lv_bytes_out out;
        memset(&out, 0, sizeof(out));
        memset(&diag, 0, sizeof(diag));
        err = fx.services.type_system->export_snapshot(fx.services.type_system->ctx,
                                                       &out, NULL, &diag);
        if (err != LV_E_ARENA_FULL || out.len <= 64u) {
            m6b_blocked(&g, "snapshot.export", "export size query err=%d len=%zu", (int)err, out.len);
            (void)m6b_scratch_rm(base);
            return m6b_finish(&g);
        }
        Alen = out.len;
        A = (uint8_t *)malloc(Alen);
        if (A == NULL) { m6b_blocked(&g, "snapshot.alloc", "oom"); (void)m6b_scratch_rm(base); return m6b_finish(&g); }
        out.buf = A; out.cap = Alen; out.len = 0;
        memset(&diag, 0, sizeof(diag));
        err = fx.services.type_system->export_snapshot(fx.services.type_system->ctx, &out, NULL, &diag);
        if (err != LV_OK || m6bv_ts_parse(A, Alen, &tsv) != 0) {
            m6b_blocked(&g, "snapshot.export2", "export err=%d", (int)err);
            (void)m6b_scratch_rm(base);
            return m6b_finish(&g);
        }
        gen = tsv.generation;
        hash = tsv.snapshot_hash;
        m6b_check(&g, "snapshot.ready", gen > 0u && hash != 0u,
                  "exported gen=%llu hash=%llu len=%zu", (unsigned long long)gen,
                  (unsigned long long)hash, Alen);
    }

    /* helper macro to open a fresh root/store and build scenario */
#define OPEN_SCN(TAG, SC, S, ANCHOR) do { \
        char r_[700]; \
        (void)snprintf(r_, sizeof(r_), "%s/" TAG, base); \
        (void)m6b_mkdir_p(r_); \
        memset(&diag, 0, sizeof(diag)); \
        err = m6b_open_store(&(S), r_, NULL, 0u, LV_AT0_CONTEXT, &diag); \
        if (err != LV_OK) { m6b_blocked(&g, "open." TAG, "open err=%d", (int)err); break; } \
        memset(&diag, 0, sizeof(diag)); \
        err = scn_build((S), &(SC), (ANCHOR), sizeof(ANCHOR), &diag); \
        if (err != LV_OK) { m6b_blocked(&g, "build." TAG, "build err=%d detail=%s", (int)err, diag.detail ? diag.detail : "?"); } \
    } while (0)

    /* ================= preconditions (zero state change) ================= */
    {
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.disposal = 1; sc.mode = 1; sc.type_match = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        OPEN_SCN("precond", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            char head_before[128] = "", out[256];
            int jbefore = scan_count(s, 0, &diag);
            (void)m6b_git_capture(base, "rev-parse", out, sizeof(out)); /* noop */
            {
                char repo[900];
                if (m6b_find_git_repo(base, repo, sizeof(repo)) == 0) {
                    (void)snprintf(out, sizeof(out), "rev-parse HEAD");
                    if (m6b_git_capture(repo, out, head_before, sizeof(head_before)) != 0) head_before[0] = '\0';
                }
            }
            lv_recovery *rh = rec_open(s, NULL, &diag);
            m6b_check(&g, "precond.open", rh != NULL, "recovery open");
            if (rh != NULL) {
                lv_recovery_request req;
                lv_recovery_report rep;
                req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                req.new_control_generation = req.old_control_generation; /* not newer */
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                ck_err("precond.control_not_newer", err, &diag, LV_E_NOT_READY,
                       LV_REASON_NOT_READY, "recovery.writers_not_isolated");
                m6b_check(&g, "precond.control_not_newer.state",
                          rep.state == LV_RECOVERY_BLOCKED, "state=%u", rep.state);
                req.new_control_generation = 2u;
                req.isolation_ref = NULL;
                memset(&req.isolation_evidence, 0, sizeof(req.isolation_evidence));
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                ck_err("precond.isolation_missing", err, &diag, LV_E_NOT_READY,
                       LV_REASON_NOT_READY, "recovery.writers_not_isolated");
                m6b_check(&g, "precond.no_side_effect",
                          scan_count(s, 0, &diag) == jbefore && jbefore == 0,
                          "journal before=%d after=%d", jbefore, scan_count(s, 0, &diag));
                req.isolation_ref = "isolation:test";
                /* unknown anchor commit */
                {
                    lv_recovery_anchor *a = (lv_recovery_anchor *)req.anchor;
                    a->structure_commit = "ffffffffffffffffffffffffffffffffffffffff";
                    memset(&rep, 0, sizeof(rep));
                    memset(&diag, 0, sizeof(diag));
                    err = rops->run(rh, &req, &rep, &diag);
                    ck_err("history.unknown_anchor", err, &diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_VERSION_MISMATCH, "recovery.history");
                    m6b_check(&g, "history.unknown_anchor.state",
                              rep.state == LV_RECOVERY_BLOCKED, "state=%u", rep.state);
                    a->structure_commit = anchor;
                }
                /* previous_commit not an ancestor (real side commit in structure repo) */
                {
                    char repo[900], side[128] = "", tree[128] = "", cmd[1024], o[512];
                    if (m6b_find_git_repo(base, repo, sizeof(repo)) == 0) {
                        (void)snprintf(cmd, sizeof(cmd),
                                       "git -C %s -c user.name=m6bv -c user.email=m6bv@example.invalid rev-parse %s^{tree}",
                                       repo, anchor);
                        if (m6b_run_capture(cmd, tree, sizeof(tree)) == 0) {
                            size_t n = strlen(tree);
                            while (n > 0 && (tree[n - 1] == '\n' || tree[n - 1] == '\r')) tree[--n] = '\0';
                            (void)snprintf(cmd, sizeof(cmd),
                                           "git -C %s -c user.name=m6bv -c user.email=m6bv@example.invalid commit-tree %s -m side",
                                           repo, tree);
                            if (m6b_run_capture(cmd, side, sizeof(side)) == 0) {
                                n = strlen(side);
                                while (n > 0 && (side[n - 1] == '\n' || side[n - 1] == '\r')) side[--n] = '\0';
                            }
                        }
                        (void)o;
                    }
                    if (side[0] == '\0') {
                        m6b_blocked(&g, "history.previous_not_ancestor", "could not create side commit");
                    } else {
                        lv_recovery_request req2;
                        lv_recovery_report rep;
                        req_init(&req2, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                        ((lv_recovery_anchor *)req2.anchor)->previous_commit = side;
                        memset(&rep, 0, sizeof(rep));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->run(rh, &req2, &rep, &diag);
                        ck_err("history.previous_not_ancestor", err, &diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_VERSION_MISMATCH, "recovery.history");
                        m6b_check(&g, "history.previous_not_ancestor.state",
                                  rep.state == LV_RECOVERY_BLOCKED, "state=%u", rep.state);
                        free_req(&req2);
                    }
                }
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            {
                char head_after[128] = "", out[256], repo[900];
                if (m6b_find_git_repo(base, repo, sizeof(repo)) == 0) {
                    (void)snprintf(out, sizeof(out), "rev-parse HEAD");
                    (void)m6b_git_capture(repo, out, head_after, sizeof(head_after));
                }
                m6b_check(&g, "precond.structure_unchanged",
                          strcmp(head_before, head_after) == 0, "head before/after");
            }
            (void)sops->close(s, &diag);
        }
    }

    /* ================= positive crash rebuild (all bindings, no cache) ================= */
    {
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        static const char R[] = "REBUILT-MATERIAL-0123456789";
        lv_recovery_material mat;
        lv_recovery_request req;
        lv_recovery_report rep;
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.disposal = 1; sc.mode = 1; sc.type_match = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        OPEN_SCN("positive", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, NULL, &diag);
            m6b_check(&g, "positive.open", rh != NULL, "recovery open err=%s", diag.detail ? diag.detail : "?");
            if (rh != NULL) {
                memset(&mat, 0, sizeof(mat));
                mat.struct_size = (uint32_t)sizeof(mat);
                m6b_cache_key_init(&mat.key, LV_BASE_TYPE_MEMORY, 1u, 0xC0FFEEull, 0x1234ull, R, strlen(R));
                mat.rebuilt_bytes.ptr = (const uint8_t *)R;
                mat.rebuilt_bytes.len = strlen(R);
                req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                req.materials = &mat;
                req.material_count = 1u;
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                m6b_check(&g, "positive.crash_rebuild.ok", err == LV_OK,
                          "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "NULL");
                m6b_check(&g, "positive.state_complete",
                          rep.state == LV_RECOVERY_COMPLETE && rep.pending == 0 &&
                          rep.residual == 0 && rep.skipped == 0 &&
                          (rep.flags & LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED) != 0,
                          "state=%u pending=%u residual=%u skipped=%u flags=0x%x",
                          rep.state, rep.pending, rep.residual, rep.skipped, rep.flags);
                m6b_check(&g, "positive.bindings",
                          rep.binding_auth_state == LV_BINDING_STATE_ACTIVE &&
                          rep.binding_disposal_state == LV_BINDING_STATE_ACTIVE &&
                          rep.binding_mode_state == LV_BINDING_STATE_ACTIVE &&
                          rep.binding_type_state == LV_BINDING_STATE_ACTIVE &&
                          rep.auth_explicit_default == 1u && rep.auth_user_plugin == 0u &&
                          rep.mode_grants_restored >= 1u && rep.type_bindings_verified >= 1u &&
                          (rep.flags & LV_RECOVERY_REPORT_FLAG_AUTH_EXPLICIT_DEFAULT) != 0,
                          "auth=%u disp=%u mode=%u type=%u exp=%u user=%u grants=%u pins=%u",
                          rep.binding_auth_state, rep.binding_disposal_state,
                          rep.binding_mode_state, rep.binding_type_state,
                          rep.auth_explicit_default, rep.auth_user_plugin,
                          rep.mode_grants_restored, rep.type_bindings_verified);
                m6b_check(&g, "positive.crash_cache_missing",
                          rep.cache_missing == 1u && rep.cache_checked == 0u &&
                          (rep.flags & LV_RECOVERY_REPORT_FLAG_CACHE_CHECKED) == 0 &&
                          rep.material_checked >= 1u && rep.material_mismatched == 0u &&
                          rep.first_diff_kind == LV_RECOVERY_DIFF_NONE,
                          "cache_missing=%u cache_checked=%u material=%u mm=%u diff=%u",
                          rep.cache_missing, rep.cache_checked, rep.material_checked,
                          rep.material_mismatched, rep.first_diff_kind);
                m6b_check(&g, "positive.anchor_echo",
                          rep.snapshot_generation == gen && rep.snapshot_hash == hash &&
                          strcmp(rep.structure_commit.hex, anchor) == 0 &&
                          rep.ledger_writer_id != 0u && rep.ledger_sequence > 0u,
                          "gen=%llu/%llu hash=%llu/%llu commit=%s/%s writer=%llu seq=%llu",
                          (unsigned long long)rep.snapshot_generation, (unsigned long long)gen,
                          (unsigned long long)rep.snapshot_hash, (unsigned long long)hash,
                          rep.structure_commit.hex, anchor,
                          (unsigned long long)rep.ledger_writer_id,
                          (unsigned long long)rep.ledger_sequence);
                {
                    uint32_t pc = 0;
                    memset(&diag, 0, sizeof(diag));
                    err = rops->list_pending(rh, NULL, 0, &pc, &diag);
                    m6b_check(&g, "positive.no_pending", pc == 0u && err == LV_OK,
                              "pending count=%u err=%d", pc, (int)err);
                }
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            {
                /* direct scan of the recovery writer stream (diagnostic) */
                lv_log_record lrecs[32];
                uint8_t *lpb = (uint8_t *)malloc(4u * 1024u * 1024u);
                lv_store_log_scan_result lsr;
                uint64_t wid = m6bv_fnv1a64("m6bv", 4);
                memset(&diag, 0, sizeof(diag));
                memset(&lsr, 0, sizeof(lsr));
                err = m6b_store_scan_log(s, wid, 0, lrecs, 32, lpb, 4u * 1024u * 1024u, &lsr, &diag);
                m6b_check(&g, "positive.ledger_scan", err == LV_OK && lsr.records_read > 0,
                          "err=%d detail=%s n=%u flags=0x%x", (int)err,
                          diag.detail ? diag.detail : "NULL", lsr.records_read, lsr.flags);
                free(lpb);
            }
            {
                /* reopen recovery handle: ledger/state persisted, no pending */
                lv_recovery *rh2 = rec_open(s, NULL, &diag);
                uint32_t pc = 99;
                if (rh2 != NULL) {
                    memset(&diag, 0, sizeof(diag));
                    err = rops->list_pending(rh2, NULL, 0, &pc, &diag);
                    m6b_check(&g, "positive.reopen_no_pending", err == LV_OK && pc == 0u,
                              "pending=%u err=%d", pc, (int)err);
                    (void)rops->close(rh2, &diag);
                } else {
                    m6b_blocked(&g, "positive.reopen", "recovery reopen failed diag=%s",
                                diag.detail ? diag.detail : "NULL");
                }
            }
            (void)sops->close(s, &diag);
        }
    }

    /* ================= normal migration: cache required vs present ================= */
    {
        static const char R[] = "NORMAL-MATERIAL-ABCDEF01234567";
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        lv_recovery_material mat;
        lv_recovery_request req;
        lv_recovery_report rep;
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.disposal = 1; sc.mode = 1; sc.type_match = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        OPEN_SCN("normal", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, NULL, &diag);
            if (rh != NULL) {
                memset(&mat, 0, sizeof(mat));
                mat.struct_size = (uint32_t)sizeof(mat);
                m6b_cache_key_init(&mat.key, LV_BASE_TYPE_MEMORY, 1u, 0xC0FFEEull, 0x1234ull, R, strlen(R));
                mat.rebuilt_bytes.ptr = (const uint8_t *)R;
                mat.rebuilt_bytes.len = strlen(R);
                req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_NORMAL_MIGRATION);
                req.materials = &mat;
                req.material_count = 1u;
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                ck_err("normal.cache_missing_rejected", err, &diag, LV_E_NOT_READY,
                       LV_REASON_MISSING_COVERAGE, "recovery.cache_required");
                m6b_check(&g, "normal.cache_missing.not_complete",
                          rep.state != LV_RECOVERY_COMPLETE && rep.cache_missing == 1u &&
                          rep.cache_checked == 0u,
                          "state=%u cache_missing=%u cache_checked=%u", rep.state,
                          rep.cache_missing, rep.cache_checked);
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
        }
    }
    {
        static const char R[] = "NORMAL-MATERIAL-ABCDEF01234567";
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        lv_recovery_material mat;
        lv_recovery_request req;
        lv_recovery_report rep;
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.disposal = 1; sc.mode = 1; sc.type_match = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        sc.cache = 1; sc.cache_payload = (const uint8_t *)R; sc.cache_len = strlen(R);
        OPEN_SCN("normal_cache", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, NULL, &diag);
            if (rh != NULL) {
                memset(&mat, 0, sizeof(mat));
                mat.struct_size = (uint32_t)sizeof(mat);
                m6b_cache_key_init(&mat.key, LV_BASE_TYPE_MEMORY, 1u, 0xC0FFEEull, 0x1234ull, R, strlen(R));
                mat.rebuilt_bytes.ptr = (const uint8_t *)R;
                mat.rebuilt_bytes.len = strlen(R);
                req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_NORMAL_MIGRATION);
                req.materials = &mat;
                req.material_count = 1u;
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                m6b_check(&g, "normal.cache_present.ok",
                          err == LV_OK && rep.state == LV_RECOVERY_COMPLETE &&
                          rep.cache_checked == 1u && rep.cache_matched == 1u &&
                          rep.cache_missing == 0u &&
                          (rep.flags & LV_RECOVERY_REPORT_FLAG_CACHE_CHECKED) != 0 &&
                          rep.material_checked >= 1u && rep.material_mismatched == 0u,
                          "err=%d state=%u checked=%u matched=%u missing=%u flags=0x%x",
                          (int)err, rep.state, rep.cache_checked, rep.cache_matched,
                          rep.cache_missing, rep.flags);
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
        }
    }
    /* cache mismatch -> isolated + first diff */
    {
        char cached[80];
        static const char R[] = "MISMATCH-MATERIAL-0123456789ABCDEF";
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        lv_recovery_material mat;
        lv_recovery_request req;
        lv_recovery_report rep;
        (void)snprintf(cached, sizeof(cached), "%s", R);
        cached[7] ^= 0x20;
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.disposal = 1; sc.mode = 1; sc.type_match = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        sc.cache = 1; sc.cache_payload = (const uint8_t *)cached; sc.cache_len = strlen(cached);
        OPEN_SCN("cache_mismatch", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, NULL, &diag);
            if (rh != NULL) {
                memset(&mat, 0, sizeof(mat));
                mat.struct_size = (uint32_t)sizeof(mat);
                /* material key is the OLD key (digest of cached bytes); rebuilt differs */
                m6b_cache_key_init(&mat.key, LV_BASE_TYPE_MEMORY, 1u, 0xC0FFEEull, 0x1234ull,
                                   cached, strlen(cached));
                mat.rebuilt_bytes.ptr = (const uint8_t *)R;
                mat.rebuilt_bytes.len = strlen(R);
                req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                req.materials = &mat;
                req.material_count = 1u;
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                m6b_check(&g, "cache_mismatch.rejected",
                          err != LV_OK && rep.state == LV_RECOVERY_ISOLATED &&
                          rep.first_diff_kind == LV_RECOVERY_DIFF_MATERIAL &&
                          rep.first_diff_offset == 7u && rep.cache_mismatched == 1u &&
                          rep.material_mismatched == 1u &&
                          diag.detail != NULL &&
                          strcmp(diag.detail, "recovery.material_mismatch") == 0,
                          "err=%d detail=%s state=%u kind=%u off=%llu cm=%u mm=%u",
                          (int)err, diag.detail ? diag.detail : "NULL", rep.state,
                          rep.first_diff_kind, (unsigned long long)rep.first_diff_offset,
                          rep.cache_mismatched, rep.material_mismatched);
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
        }
    }
    /* Snapshot re-export first-diff positive: requires a second distinct valid
       registry state (user type/CIC model registration, internal CIC front end),
       which is not constructible from the public ABI alone. Recorded as an
       explicit uncovered limitation in report.md/O6; not faked as passed.
       Instead verify that an anchor snapshot that is missing at the anchor
       generation blocks recovery (no authority -> no COMPLETE). */
    {
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        lv_recovery_request req;
        lv_recovery_report rep;
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.disposal = 1; sc.mode = 1; sc.type_match = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        OPEN_SCN("snap_missing", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, NULL, &diag);
            if (rh != NULL) {
                req_init(&req, anchor, gen + 1u, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                m6b_check(&g, "snapshot.anchor_missing_blocks",
                          err != LV_OK && rep.state == LV_RECOVERY_BLOCKED &&
                          diag.detail != NULL &&
                          (strcmp(diag.detail, "store.snapshot_missing") == 0 ||
                           strcmp(diag.detail, "recovery.authority_missing") == 0 ||
                           strcmp(diag.detail, "snapshot.conflict") == 0),
                          "err=%d detail=%s state=%u", (int)err,
                          diag.detail ? diag.detail : "NULL", rep.state);
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
        }
    }

    /* ================= bindings: auth missing / type missing / foreign / } ================= */
    {
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        memset(&sc, 0, sizeof(sc));
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        OPEN_SCN("auth_missing", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, NULL, &diag);
            if (rh != NULL) {
                lv_recovery_request req;
                lv_recovery_report rep;
                req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                ck_err("auth.missing_fail_closed", err, &diag, LV_E_NOT_READY,
                       LV_REASON_AUTH_MISSING, "recovery.auth_binding");
                m6b_check(&g, "auth.missing_fail_closed.report",
                          rep.state == LV_RECOVERY_BLOCKED &&
                          rep.binding_auth_state == LV_BINDING_STATE_ABSENT &&
                          rep.auth_explicit_default == 0u && rep.auth_user_plugin == 0u,
                          "state=%u auth_state=%u", rep.state, rep.binding_auth_state);
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
        }
    }
    {
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.disposal = 1; sc.mode = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        OPEN_SCN("type_missing", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, NULL, &diag);
            if (rh != NULL) {
                lv_recovery_request req;
                lv_recovery_report rep;
                req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                ck_err("type.missing_blocks", err, &diag, LV_E_NOT_READY,
                       LV_REASON_MISSING_COVERAGE, "recovery.type_binding");
                m6b_check(&g, "type.missing_blocks.report",
                          rep.state == LV_RECOVERY_BLOCKED &&
                          rep.binding_type_state == LV_BINDING_STATE_ABSENT,
                          "state=%u type_state=%u", rep.state, rep.binding_type_state);
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
        }
    }
    {
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.disposal = 1; sc.mode = 1; sc.type_foreign = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        OPEN_SCN("type_foreign", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, NULL, &diag);
            if (rh != NULL) {
                lv_recovery_request req;
                lv_recovery_report rep;
                req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                m6b_check(&g, "type.foreign_blocks",
                          err != LV_OK && rep.state == LV_RECOVERY_BLOCKED &&
                          diag.detail != NULL &&
                          strcmp(diag.detail, "recovery.type_binding") == 0 &&
                          rep.type_bindings_verified == 0u,
                          "err=%d detail=%s state=%u verified=%u", (int)err,
                          diag.detail ? diag.detail : "NULL", rep.state,
                          rep.type_bindings_verified);
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
        }
    }
    /* disposal + mode missing -> default disposition recorded, restricted only */
    {
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.type_match = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        OPEN_SCN("disposal_mode_missing", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, NULL, &diag);
            if (rh != NULL) {
                lv_recovery_request req;
                lv_recovery_report rep;
                req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                m6b_check(&g, "disposal_mode.missing_ok",
                          err == LV_OK && rep.state == LV_RECOVERY_COMPLETE &&
                          rep.binding_disposal_state == LV_BINDING_STATE_ABSENT &&
                          rep.binding_mode_state == LV_BINDING_STATE_ABSENT &&
                          rep.mode_grants_restored == 0u &&
                          (rep.flags & LV_RECOVERY_REPORT_FLAG_DEFAULT_DISPOSITION) != 0 &&
                          (rep.flags & LV_RECOVERY_REPORT_FLAG_MODE_RESTRICTED) != 0 &&
                          (rep.flags & LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED) != 0,
                          "err=%d detail=%s state=%u disp=%u mode=%u grants=%u flags=0x%x",
                          (int)err, diag.detail ? diag.detail : "NULL", rep.state,
                          rep.binding_disposal_state, rep.binding_mode_state,
                          rep.mode_grants_restored, rep.flags);
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
        }
    }
    /* expired mode grant -> inactive, restricted only (no auto upgrade) */
    {
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.disposal = 1; sc.type_match = 1; sc.mode_expired = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        OPEN_SCN("mode_expired", sc, s, anchor);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, NULL, &diag);
            if (rh != NULL) {
                lv_recovery_request req;
                lv_recovery_report rep;
                req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                memset(&rep, 0, sizeof(rep));
                memset(&diag, 0, sizeof(diag));
                err = rops->run(rh, &req, &rep, &diag);
                m6b_check(&g, "mode.expired_restricted_only",
                          err == LV_OK && rep.state == LV_RECOVERY_COMPLETE &&
                          rep.binding_mode_state == LV_BINDING_STATE_EXPIRED &&
                          rep.mode_grants_restored == 0u &&
                          (rep.flags & LV_RECOVERY_REPORT_FLAG_MODE_RESTRICTED) != 0,
                          "err=%d state=%u mode=%u grants=%u flags=0x%x", (int)err,
                          rep.state, rep.binding_mode_state, rep.mode_grants_restored,
                          rep.flags);
                free_req(&req);
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
        }
    }

    /* ================= instances ================= */
    {
        uint8_t *reg = NULL;
        size_t reglen = 0;
        lv_digest regdig;
        char regname[] = "inst-alive";
        err = make_reg(regname, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                       LV_IMAGE_FLAG_DEV_UNSIGNED, NULL, NULL, 0, &reg, &reglen);
        m6b_check(&g, "instance.reg_encode", err == LV_OK && reg != NULL &&
                  reglen > 64u && memcmp(reg, M6B_STORE_REGISTRATION_MAGIC, 8u) == 0,
                  "encode err=%d len=%zu (%s)", (int)err, reglen, g_regerr);
        if (err == LV_OK && reg != NULL) {
            m6bv_digest_sha256(reg, reglen, &regdig);
            lv_store *s = NULL;
            char anchor[80] = "";
            scn sc;
            memset(&sc, 0, sizeof(sc));
            sc.auth = 1; sc.disposal = 1; sc.mode = 1; sc.type_match = 1;
            sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
            sc.reg = reg; sc.reg_len = reglen; sc.reg_name = regname;
            OPEN_SCN("instances", sc, s, anchor);
            if (s != NULL && anchor[0] != '\0') {
                /* ALIVE */
                {
                    lv_recovery *rh = rec_open(s, NULL, &diag);
                    lv_recovery_instance inst;
                    lv_recovery_request req;
                    lv_recovery_report rep;
                    if (rh != NULL) {
                        memset(&inst, 0, sizeof(inst));
                        inst.struct_size = (uint32_t)sizeof(inst);
                        inst.cell = m6b_cell_id(g_dom, 1u);
                        inst.instance_generation = 1u;
                        inst.state = LV_RECOVERY_INSTANCE_ALIVE;
                        inst.image_commit = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
                        inst.image_ref = 7u;
                        inst.registration_name = regname;
                        inst.registration_digest = regdig;
                        req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                        req.instances = &inst;
                        req.instance_count = 1u;
                        memset(&rep, 0, sizeof(rep));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->run(rh, &req, &rep, &diag);
                        m6b_check(&g, "instance.alive",
                                  err == LV_OK && rep.state == LV_RECOVERY_COMPLETE &&
                                  rep.alive_instances == 1u && rep.rebuilt_instances == 0u &&
                                  rep.unverifiable_instances == 0u &&
                                  (rep.flags & LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED) != 0,
                                  "err=%d detail=%s state=%u alive=%u rebuilt=%u unver=%u",
                                  (int)err, diag.detail ? diag.detail : "NULL", rep.state,
                                  rep.alive_instances, rep.rebuilt_instances,
                                  rep.unverifiable_instances);
                        free_req(&req);
                        (void)rops->close(rh, &diag);
                    }
                }
                /* ALIVE with mismatched image commit -> registration mismatch */
                {
                    lv_recovery *rh = rec_open(s, NULL, &diag);
                    lv_recovery_instance inst;
                    lv_recovery_request req;
                    lv_recovery_report rep;
                    if (rh != NULL) {
                        memset(&inst, 0, sizeof(inst));
                        inst.struct_size = (uint32_t)sizeof(inst);
                        inst.cell = m6b_cell_id(g_dom, 1u);
                        inst.instance_generation = 1u;
                        inst.state = LV_RECOVERY_INSTANCE_ALIVE;
                        inst.image_commit = "0000000000000000000000000000000000000000";
                        inst.image_ref = 8u;
                        inst.registration_name = regname;
                        inst.registration_digest = regdig;
                        req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                        req.instances = &inst;
                        req.instance_count = 1u;
                        memset(&rep, 0, sizeof(rep));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->run(rh, &req, &rep, &diag);
                        m6b_check(&g, "instance.alive_image_mismatch",
                                  err != LV_OK && rep.state == LV_RECOVERY_BLOCKED &&
                                  rep.blocked_instances >= 1u &&
                                  diag.detail != NULL &&
                                  strcmp(diag.detail, "recovery.registration_mismatch") == 0,
                                  "err=%d detail=%s state=%u blocked=%u", (int)err,
                                  diag.detail ? diag.detail : "NULL", rep.state,
                                  rep.blocked_instances);
                        free_req(&req);
                        (void)rops->close(rh, &diag);
                    }
                }
                /* UNVERIFIABLE -> no exclusive rights, not complete */
                {
                    lv_recovery *rh = rec_open(s, NULL, &diag);
                    lv_recovery_instance inst;
                    lv_recovery_request req;
                    lv_recovery_report rep;
                    if (rh != NULL) {
                        memset(&inst, 0, sizeof(inst));
                        inst.struct_size = (uint32_t)sizeof(inst);
                        inst.cell = m6b_cell_id(g_dom, 1u);
                        inst.instance_generation = 1u;
                        inst.state = LV_RECOVERY_INSTANCE_UNVERIFIABLE;
                        inst.image_commit = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
                        inst.image_ref = 9u;
                        inst.registration_name = regname;
                        inst.registration_digest = regdig;
                        req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                        req.instances = &inst;
                        req.instance_count = 1u;
                        memset(&rep, 0, sizeof(rep));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->run(rh, &req, &rep, &diag);
                        m6b_check(&g, "instance.unverifiable",
                                  err != LV_OK && rep.state == LV_RECOVERY_BLOCKED &&
                                  rep.unverifiable_instances == 1u &&
                                  rep.blocked_instances >= 1u &&
                                  rep.alive_instances == 0u && rep.rebuilt_instances == 0u &&
                                  (rep.flags & LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED) != 0,
                                  "err=%d detail=%s state=%u unver=%u blocked=%u",
                                  (int)err, diag.detail ? diag.detail : "NULL", rep.state,
                                  rep.unverifiable_instances, rep.blocked_instances);
                        free_req(&req);
                        (void)rops->close(rh, &diag);
                    }
                }
                /* missing registration */
                {
                    lv_recovery *rh = rec_open(s, NULL, &diag);
                    lv_recovery_instance inst;
                    lv_recovery_request req;
                    lv_recovery_report rep;
                    if (rh != NULL) {
                        lv_digest bad = regdig;
                        bad.bytes[0] ^= 0xffu;
                        memset(&inst, 0, sizeof(inst));
                        inst.struct_size = (uint32_t)sizeof(inst);
                        inst.cell = m6b_cell_id(g_dom, 1u);
                        inst.instance_generation = 1u;
                        inst.state = LV_RECOVERY_INSTANCE_ALIVE;
                        inst.image_commit = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
                        inst.image_ref = 11u;
                        inst.registration_name = regname;
                        inst.registration_digest = bad;
                        req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                        req.instances = &inst;
                        req.instance_count = 1u;
                        memset(&rep, 0, sizeof(rep));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->run(rh, &req, &rep, &diag);
                        m6b_check(&g, "instance.registration_digest_mismatch",
                                  err != LV_OK && rep.state == LV_RECOVERY_BLOCKED &&
                                  rep.blocked_instances >= 1u &&                                  diag.detail != NULL &&
                                  strcmp(diag.detail, "recovery.registration_mismatch") == 0,
                                  "err=%d detail=%s state=%u blocked=%u", (int)err,
                                  diag.detail ? diag.detail : "NULL", rep.state,
                                  rep.blocked_instances);
                        free_req(&req);
                        (void)rops->close(rh, &diag);
                    }
                }
                (void)sops->close(s, &diag);
            }
            free(reg);
        }
    }
    /* LOST instance: artifacts ops required; verification; mismatch */
    {
        uint8_t *reg = NULL;
        size_t reglen = 0;
        lv_digest regdig, artdig;
        static const char APP[] = "app-bytes";
        char regname[] = "inst-lost";
        m6bv_sha256(APP, 9, artdig.bytes);
        artdig.algorithm = LVMPS_DIGEST_SHA256;
        artdig.reserved = 0;
        err = make_reg(regname, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
                       LV_IMAGE_FLAG_DEV_UNSIGNED, "app.bin", artdig.bytes, 9, &reg, &reglen);
        m6b_check(&g, "instance.lost.reg_encode", err == LV_OK && reg != NULL,
                  "err=%d (%s)", (int)err, g_regerr);
        if (err == LV_OK && reg != NULL) {
            m6bv_digest_sha256(reg, reglen, &regdig);
            lv_store *s = NULL;
            char anchor[80] = "";
            scn sc;
            char aroot[700], abad[700];
            lv_artifact_ops *ao = NULL, *aobad = NULL;
            memset(&sc, 0, sizeof(sc));
            sc.auth = 1; sc.disposal = 1; sc.mode = 1; sc.type_match = 1;
            sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
            sc.reg = reg; sc.reg_len = reglen; sc.reg_name = regname;
            OPEN_SCN("lost", sc, s, anchor);
            if (s != NULL && anchor[0] != '\0') {
                (void)snprintf(aroot, sizeof(aroot), "%s/art", base);
                (void)snprintf(abad, sizeof(abad), "%s/artbad", base);
                (void)m6b_mkdir_p(aroot); (void)m6b_mkdir_p(abad);
                if (lvmps_artifact_provider_open(aroot, 0u, &ao, &diag) == LV_OK) {
                    lv_artifact_put p;
                    lv_artifact_record rec;
                    memset(&p, 0, sizeof(p));
                    p.struct_size = (uint32_t)sizeof(p);
                    p.zone = LV_ARTIFACT_ZONE_DEV_LOCAL;
                    p.kind = LV_ARTIFACT_KIND_BINARY;
                    p.name = "app.bin";
                    p.data.ptr = (const uint8_t *)APP;
                    p.data.len = 9;
                    p.required_durability = LV_AT0_CONTEXT;
                    memset(&rec, 0, sizeof(rec));
                    memset(&diag, 0, sizeof(diag));
                    (void)ao->put(ao->ctx, &p, &rec, &diag);
                }
                if (lvmps_artifact_provider_open(abad, 0u, &aobad, &diag) == LV_OK) {
                    lv_artifact_put p;
                    lv_artifact_record rec;
                    memset(&p, 0, sizeof(p));
                    p.struct_size = (uint32_t)sizeof(p);
                    p.zone = LV_ARTIFACT_ZONE_DEV_LOCAL;
                    p.kind = LV_ARTIFACT_KIND_BINARY;
                    p.name = "app.bin";
                    p.data.ptr = (const uint8_t *)"WRONG-BYTES";
                    p.data.len = 11;
                    p.required_durability = LV_AT0_CONTEXT;
                    memset(&rec, 0, sizeof(rec));
                    memset(&diag, 0, sizeof(diag));
                    (void)aobad->put(aobad->ctx, &p, &rec, &diag);
                }
                {
                    lv_recovery *rh = rec_open(s, ao, &diag);
                    lv_recovery_instance inst;
                    lv_recovery_request req;
                    lv_recovery_report rep;
                    if (rh != NULL) {
                        memset(&inst, 0, sizeof(inst));
                        inst.struct_size = (uint32_t)sizeof(inst);
                        inst.cell = m6b_cell_id(g_dom, 1u);
                        inst.instance_generation = 1u;
                        inst.state = LV_RECOVERY_INSTANCE_LOST;
                        inst.image_commit = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
                        inst.image_ref = 12u;
                        inst.registration_name = regname;
                        inst.registration_digest = regdig;
                        req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                        req.instances = &inst;
                        req.instance_count = 1u;
                        memset(&rep, 0, sizeof(rep));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->run(rh, &req, &rep, &diag);
                        m6b_check(&g, "instance.lost_rebuilt",
                                  err == LV_OK && rep.state == LV_RECOVERY_COMPLETE &&
                                  rep.rebuilt_instances == 1u && rep.alive_instances == 0u &&
                                  (rep.flags & LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED) != 0,
                                  "err=%d detail=%s state=%u rebuilt=%u alive=%u",
                                  (int)err, diag.detail ? diag.detail : "NULL", rep.state,
                                  rep.rebuilt_instances, rep.alive_instances);
                        free_req(&req);
                        (void)rops->close(rh, &diag);
                    }
                }
                {
                    /* LOST without artifacts service -> artifact_unavailable */
                    lv_recovery *rh = rec_open(s, NULL, &diag);
                    lv_recovery_instance inst;
                    lv_recovery_request req;
                    lv_recovery_report rep;
                    if (rh != NULL) {
                        memset(&inst, 0, sizeof(inst));
                        inst.struct_size = (uint32_t)sizeof(inst);
                        inst.cell = m6b_cell_id(g_dom, 1u);
                        inst.instance_generation = 1u;
                        inst.state = LV_RECOVERY_INSTANCE_LOST;
                        inst.image_commit = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
                        inst.image_ref = 13u;
                        inst.registration_name = regname;
                        inst.registration_digest = regdig;
                        req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                        req.instances = &inst;
                        req.instance_count = 1u;
                        memset(&rep, 0, sizeof(rep));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->run(rh, &req, &rep, &diag);
                        m6b_check(&g, "instance.lost_no_artifacts",
                                  err != LV_OK && rep.state == LV_RECOVERY_BLOCKED &&
                                  rep.blocked_instances >= 1u &&
                                  diag.detail != NULL &&
                                  strcmp(diag.detail, "recovery.artifact_unavailable") == 0,
                                  "err=%d detail=%s state=%u blocked=%u", (int)err,
                                  diag.detail ? diag.detail : "NULL", rep.state,
                                  rep.blocked_instances);
                        free_req(&req);
                        (void)rops->close(rh, &diag);
                    }
                }
                if (aobad != NULL) {
                    lv_recovery *rh = rec_open(s, aobad, &diag);
                    lv_recovery_instance inst;
                    lv_recovery_request req;
                    lv_recovery_report rep;
                    if (rh != NULL) {
                        memset(&inst, 0, sizeof(inst));
                        inst.struct_size = (uint32_t)sizeof(inst);
                        inst.cell = m6b_cell_id(g_dom, 1u);
                        inst.instance_generation = 1u;
                        inst.state = LV_RECOVERY_INSTANCE_LOST;
                        inst.image_commit = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
                        inst.image_ref = 14u;
                        inst.registration_name = regname;
                        inst.registration_digest = regdig;
                        req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                        req.instances = &inst;
                        req.instance_count = 1u;
                        memset(&rep, 0, sizeof(rep));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->run(rh, &req, &rep, &diag);
                        m6b_check(&g, "instance.lost_artifact_mismatch",
                                  err != LV_OK && rep.state == LV_RECOVERY_BLOCKED &&
                                  rep.blocked_instances >= 1u &&
                                  diag.detail != NULL &&
                                  strcmp(diag.detail, "recovery.artifact_mismatch") == 0,
                                  "err=%d detail=%s state=%u blocked=%u", (int)err,
                                  diag.detail ? diag.detail : "NULL", rep.state,
                                  rep.blocked_instances);
                        free_req(&req);
                        (void)rops->close(rh, &diag);
                    }
                }
                if (ao != NULL) lvmps_artifact_provider_close(ao);
                if (aobad != NULL) lvmps_artifact_provider_close(aobad);
                (void)sops->close(s, &diag);
            }
            free(reg);
        }
    }

    /* ================= D-4 retirement: base type retire fails closed ================= */
    {
        m6b_retirement rt;
        char rtname[128] = "";
        lv_store *s = NULL;
        char anchor[80] = "";
        scn sc;
        lvmps_recovery_retirement_init(&rt, M6B_RETIREMENT_KIND_TYPE);
        rt.type_id = g_trec.type_id;
        rt.type_version = g_trec.type_version;
        rt.type_content_hash = g_trec.content_hash;
        rt.retired_at.ns = 1000000000ull;
        rt.retired_at.boot_generation = 1u;
        (void)snprintf(rt.retired_by, sizeof(rt.retired_by), "%s", "m6bv");
        (void)snprintf(rt.reason, sizeof(rt.reason), "%s", "independent verification retirement");
        rt.anchor_commit[0] = '\0';
        lvmps_recovery_retirement_path(&rt, rtname, sizeof(rtname));
        m6b_check(&g, "retire.path", strstr(rtname, "type/") == rtname, "path=%s", rtname);
        memset(&sc, 0, sizeof(sc));
        sc.auth = 1; sc.disposal = 1; sc.mode = 1; sc.type_match = 1;
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        {
            char r_[700];
            (void)snprintf(r_, sizeof(r_), "%s/retire", base);
            (void)m6b_mkdir_p(r_);
            memset(&diag, 0, sizeof(diag));
            err = m6b_open_store(&s, r_, NULL, 0u, LV_AT0_CONTEXT, &diag);
            if (err == LV_OK) {
                lv_store_write_result w;
                err = scn_build(s, &sc, anchor, sizeof(anchor), &diag);
                memset(&w, 0, sizeof(w));
                memset(&diag, 0, sizeof(diag));
                err = lvmps_recovery_retirement_publish(sops, s, &rt, &w, &diag);
                if (err == LV_OK) (void)snprintf(anchor, sizeof(anchor), "%s", w.commit.hex);
                m6b_check(&g, "retire.publish", err == LV_OK && w.persisted == 1,
                          "publish err=%d detail=%s", (int)err, diag.detail ? diag.detail : "NULL");
                if (err == LV_OK) {
                    uint8_t rb[512];
                    size_t rlen = 0;
                    lv_store_object_info oi;
                    err = m6b_store_read(s, LV_STORE_AREA_STRUCTURE, "retirement", rtname,
                                         NULL, NULL, rb, sizeof(rb), &rlen, &oi, &diag);
                    m6b_check(&g, "retire.read_object",
                              err == LV_OK && rlen >= 64u && memcmp(rb, M6B_RETIREMENT_MAGIC, 8u) == 0,
                              "read err=%d len=%zu magic=%d", (int)err, rlen,
                              rlen >= 8u && memcmp(rb, M6B_RETIREMENT_MAGIC, 8u) == 0);
                    {
                        lv_recovery *rh = rec_open(s, NULL, &diag);
                        if (rh != NULL) {
                            lv_recovery_request req;
                            lv_recovery_report rep;
                            req_init(&req, anchor, gen, hash, LV_RECOVERY_MODE_CRASH_REBUILD);
                            memset(&rep, 0, sizeof(rep));
                            memset(&diag, 0, sizeof(diag));
                            err = rops->run(rh, &req, &rep, &diag);
                            m6b_check(&g, "retire.base_retire_fail_closed",
                                      err != LV_OK && rep.state == LV_RECOVERY_BLOCKED &&
                                      diag.detail != NULL &&
                                      (strcmp(diag.detail, "recovery.type_binding") == 0 ||
                                       strstr(diag.detail, "retire") != NULL),
                                      "err=%d detail=%s state=%u", (int)err,
                                      diag.detail ? diag.detail : "NULL", rep.state);
                            free_req(&req);
                            (void)rops->close(rh, &diag);
                        }
                    }
                }
                (void)sops->close(s, &diag);
            } else {
                m6b_blocked(&g, "retire.store", "store open err=%d", (int)err);
            }
        }
    }

    free(A);
    (void)m6b_scratch_rm(base);
    return m6b_finish(&g);
}

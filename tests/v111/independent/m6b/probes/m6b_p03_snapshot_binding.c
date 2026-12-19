/* M6b-P03: type snapshot persistence, key binding persistence (LVMPS-BR
 * envelope, generation, anchoring, states), cache authority separation.
 * Independent verification, task-50. Oracle: O3. */
#include "m6b_fixture.h"
#include "m6b_helpers.h"
#include "m6b_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static m6b_ctx g;

static void ck_err(const char *name, lv_err err, const lv_diag *diag,
                   lv_err st, lv_reason rs, const char *detail) {
    char buf[420];
    m6b_fmt_diag(diag, err, buf, sizeof(buf));
    m6b_check(&g, name, m6b_expect_err(err, diag, st, rs, detail),
              "got %s; want err=%d reason=%d detail=%s", buf, (int)st, (int)rs, detail);
}

static void ck_err_detail_in(const char *name, lv_err err, const lv_diag *diag,
                             lv_err st, lv_reason rs, const char *d1, const char *d2) {
    char buf[420];
    int ok = err == st && diag != NULL && diag->reason == rs && diag->detail != NULL &&
             (strcmp(diag->detail, d1) == 0 || (d2 != NULL && strcmp(diag->detail, d2) == 0));
    m6b_fmt_diag(diag, err, buf, sizeof(buf));
    m6b_check(&g, name, ok, "got %s; want err=%d reason=%d detail in {%s,%s}", buf,
              (int)st, (int)rs, d1, d2 != NULL ? d2 : "-");
}

static uint64_t rd64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}
static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)((v >> (8 * i)) & 0xffu);
}
static void wr64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)((v >> (8 * i)) & 0xffu);
}
/* Recompute payload_hash / snapshot_hash after intentional edits. */
static void ts_fix(uint8_t *b, size_t len) {
    uint64_t plen = rd64(b + 40);
    if (plen + 64u != len) return;
    wr64(b + 48, m6bv_fnv1a64(b + 64, (size_t)plen));
    {
        uint64_t h = UINT64_C(0xcbf29ce484222325);
        for (size_t i = 0; i < 56u; i++) { h ^= (uint64_t)b[i]; h *= UINT64_C(0x100000001b3); }
        for (size_t i = 0; i < (size_t)plen; i++) { h ^= (uint64_t)b[64u + i]; h *= UINT64_C(0x100000001b3); }
        wr64(b + 56, h);
    }
}

static void digest_or_both(const lv_digest *got, const uint8_t *canon, size_t clen,
                           const uint8_t *env, size_t elen, int *is_canon, int *is_env) {
    lv_digest dc, de;
    m6bv_digest_sha256(canon, clen, &dc);
    m6bv_digest_sha256(env, elen, &de);
    *is_canon = m6bv_digest_eq(got, &dc);
    *is_env = m6bv_digest_eq(got, &de);
}

int main(void) {
    m6b_init(&g, "M6b-P03", "real-abi");
    char base[512], root[700];
    lv_diag diag;
    lv_err err;
    m6b_fixture fx;
    lv_store *s = NULL;
    const lv_store_ops *ops = lvmps_store_ops_v1();
    uint8_t *A = NULL;
    size_t Alen = 0;
    m6bv_ts_view tsv;

    if (m6b_scratch_create("p03", base, sizeof(base)) != 0 || ops == NULL) {
        m6b_blocked(&g, "scratch_or_ops", "scratch/ops unavailable");
        return m6b_finish(&g);
    }
    (void)snprintf(root, sizeof(root), "%s/store", base);
    (void)m6b_mkdir_p(root);

    memset(&diag, 0, sizeof(diag));
    err = m6b_fx_start(&fx, m6b_plugin_dir(), &diag);
    if (err != LV_OK || fx.services.type_system == NULL) {
        m6b_blocked(&g, "features.start", "boot/initial materials failed: %s",
                    diag.detail ? diag.detail : "?");
        (void)m6b_scratch_rm(base);
        return m6b_finish(&g);
    }
    memset(&diag, 0, sizeof(diag));
    err = m6b_open_store(&s, root, NULL, 0u, LV_AT0_CONTEXT, &diag);
    if (err != LV_OK) {
        m6b_blocked(&g, "store.open", "open failed: %s", diag.detail ? diag.detail : "?");
        (void)m6b_scratch_rm(base);
        return m6b_finish(&g);
    }

    /* ---------------- export real snapshot A (M2 public ABI) ---------------- */
    {
        lv_type_snapshot_info sinfo;
        lv_bytes_out out;
        memset(&sinfo, 0, sizeof(sinfo));
        memset(&out, 0, sizeof(out));
        memset(&diag, 0, sizeof(diag));
        err = fx.services.type_system->export_snapshot(fx.services.type_system->ctx,
                                                       &out, &sinfo, &diag);
        m6b_check(&g, "snap.export.size_query",
                  err == LV_E_ARENA_FULL && out.len > 64u,
                  "size query err=%d len=%zu", (int)err, out.len);
        if (err == LV_E_ARENA_FULL && out.len > 64u) {
            Alen = out.len;
            A = (uint8_t *)malloc(Alen);
            if (A == NULL) {
                m6b_blocked(&g, "snap.export.alloc", "malloc %zu failed", Alen);
                (void)m6b_scratch_rm(base);
                return m6b_finish(&g);
            }
            out.buf = A;
            out.cap = Alen;
            out.len = 0;
            memset(&sinfo, 0, sizeof(sinfo));
            memset(&diag, 0, sizeof(diag));
            err = fx.services.type_system->export_snapshot(fx.services.type_system->ctx,
                                                           &out, &sinfo, &diag);
            m6b_check(&g, "snap.export.ok",
                      err == LV_OK && out.len == Alen &&
                      m6bv_ts_parse(A, Alen, &tsv) == 0,
                      "export err=%d len=%zu parsed=%d", (int)err, out.len,
                      m6bv_ts_parse(A, Alen, &tsv) == 0);
            m6b_check(&g, "snap.export.independent_header",
                      m6bv_ts_parse(A, Alen, &tsv) == 0 &&
                      tsv.format == sinfo.format && tsv.schema == sinfo.schema &&
                      tsv.type_contract == sinfo.type_contract &&
                      tsv.generation == sinfo.generation &&
                      tsv.checker_count == sinfo.checker_count &&
                      tsv.type_count == sinfo.type_count &&
                      tsv.payload_len == sinfo.payload_len &&
                      tsv.payload_hash == sinfo.payload_hash &&
                      tsv.snapshot_hash == sinfo.snapshot_hash,
                      "independent parse vs info: gen=%llu/%llu payload=%llu/%llu hash=%llu/%llu",
                      (unsigned long long)tsv.generation, (unsigned long long)sinfo.generation,
                      (unsigned long long)tsv.payload_len, (unsigned long long)sinfo.payload_len,
                      (unsigned long long)tsv.snapshot_hash, (unsigned long long)sinfo.snapshot_hash);
        }
    }
    if (A != NULL) {
        /* ---------------- put/get/list snapshots ---------------- */
        lv_store_write_result wr;
        lv_store_type_snapshot_put psp;
        lv_store_type_snapshot_record rec;
        lv_store_type_snapshot_get gsp;
        uint8_t *rb = (uint8_t *)malloc(Alen + 64u);
        lv_digest adig;
        m6bv_digest_sha256(A, Alen, &adig);
        memset(&psp, 0, sizeof(psp));
        psp.struct_size = (uint32_t)sizeof(psp);
        psp.bytes.ptr = A;
        psp.bytes.len = Alen;
        psp.required_durability = LV_AT3_REPO_COMMIT;
        memset(&diag, 0, sizeof(diag));
        err = ops->put_type_snapshot(s, &psp, &wr, &diag);
        m6b_check(&g, "snap.put.ok",
                  err == LV_OK && wr.outcome == LV_STORE_OUTCOME_COMPLETED &&
                  wr.achieved_durability >= LV_AT3_REPO_COMMIT && wr.persisted == 1 &&
                  wr.size == Alen && m6bv_digest_eq(&wr.digest, &adig) &&
                  wr.commit.hex[0] != '\0',
                  "err=%d outcome=%u achieved=%u persisted=%u size=%llu commit=%s",
                  (int)err, wr.outcome, wr.achieved_durability, wr.persisted,
                  (unsigned long long)wr.size, wr.commit.hex);

        memset(&gsp, 0, sizeof(gsp));
        gsp.struct_size = (uint32_t)sizeof(gsp);
        gsp.selector = LV_STORE_SNAPSHOT_SELECT_GENERATION;
        gsp.generation = tsv.generation;
        {
            lv_bytes_out out;
            memset(&out, 0, sizeof(out));
            out.buf = rb;
            out.cap = Alen + 64u;
            memset(&rec, 0, sizeof(rec));
            memset(&diag, 0, sizeof(diag));
            err = ops->get_type_snapshot(s, &gsp, &out, &rec, &diag);
            m6b_check(&g, "snap.get.generation",
                      err == LV_OK && out.len == Alen && memcmp(rb, A, Alen) == 0 &&
                      rec.generation == tsv.generation && rec.snapshot_hash == tsv.snapshot_hash &&
                      rec.payload_len == tsv.payload_len && rec.payload_hash == tsv.payload_hash &&
                      rec.format == tsv.format && rec.schema == tsv.schema &&
                      m6bv_digest_eq(&rec.content_digest, &adig) &&
                      strcmp(rec.commit.hex, wr.commit.hex) == 0,
                      "err=%d len=%zu gen=%llu hash=%llu", (int)err, out.len,
                      (unsigned long long)rec.generation, (unsigned long long)rec.snapshot_hash);
        }
        memset(&gsp, 0, sizeof(gsp));
        gsp.struct_size = (uint32_t)sizeof(gsp);
        gsp.selector = LV_STORE_SNAPSHOT_SELECT_HASH;
        gsp.snapshot_hash = tsv.snapshot_hash;
        {
            lv_bytes_out out;
            memset(&out, 0, sizeof(out));
            out.buf = rb;
            out.cap = Alen + 64u;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_type_snapshot(s, &gsp, &out, &rec, &diag);
            m6b_check(&g, "snap.get.hash", err == LV_OK && out.len == Alen &&
                      memcmp(rb, A, Alen) == 0, "err=%d", (int)err);
        }
        memset(&gsp, 0, sizeof(gsp));
        gsp.struct_size = (uint32_t)sizeof(gsp);
        gsp.selector = LV_STORE_SNAPSHOT_SELECT_LATEST;
        {
            lv_bytes_out out;
            memset(&out, 0, sizeof(out));
            out.buf = rb;
            out.cap = Alen + 64u;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_type_snapshot(s, &gsp, &out, &rec, &diag);
            m6b_check(&g, "snap.get.latest", err == LV_OK && out.len == Alen &&
                      memcmp(rb, A, Alen) == 0, "err=%d", (int)err);
        }
        {
            lv_store_type_snapshot_record list[8];
            uint32_t n = 0;
            memset(list, 0, sizeof(list));
            memset(&diag, 0, sizeof(diag));
            err = ops->list_type_snapshots(s, list, 8, &n, &diag);
            m6b_check(&g, "snap.list", err == LV_OK && n >= 1 &&
                      list[0].generation == tsv.generation &&
                      list[0].snapshot_hash == tsv.snapshot_hash,
                      "err=%d n=%u", (int)err, n);
        }
        /* idempotent same bytes */
        {
            lv_store_write_result w2;
            memset(&diag, 0, sizeof(diag));
            err = ops->put_type_snapshot(s, &psp, &w2, &diag);
            m6b_check(&g, "snap.put.idempotent",
                      err == LV_OK && strcmp(w2.commit.hex, wr.commit.hex) == 0,
                      "err=%d commit=%s", (int)err, w2.commit.hex);
        }
        /* missing */
        memset(&gsp, 0, sizeof(gsp));
        gsp.struct_size = (uint32_t)sizeof(gsp);
        gsp.selector = LV_STORE_SNAPSHOT_SELECT_GENERATION;
        gsp.generation = 999999u;
        {
            lv_bytes_out out;
            memset(&out, 0, sizeof(out));
            out.buf = rb;
            out.cap = Alen + 64u;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_type_snapshot(s, &gsp, &out, &rec, &diag);
            ck_err("snap.get.missing", err, &diag, LV_E_STALE_HANDLE,
                   LV_REASON_HANDLE_STALE, "store.snapshot_missing");
        }
        /* corruption cases */
        {
            uint8_t *B = (uint8_t *)malloc(Alen + 32u);
            lv_store_type_snapshot_put bp;
            lv_store_write_result bw;
            memcpy(B, A, Alen);
            B[0] = 'X';
            memset(&bp, 0, sizeof(bp));
            bp.struct_size = (uint32_t)sizeof(bp);
            bp.bytes.ptr = B;
            bp.bytes.len = Alen;
            bp.required_durability = LV_AT3_REPO_COMMIT;
            memset(&diag, 0, sizeof(diag));
            err = ops->put_type_snapshot(s, &bp, &bw, &diag);
            ck_err("snap.put.bad_magic", err, &diag, LV_E_TYPE_MISMATCH,
                   LV_REASON_TYPE_MISMATCH, "snapshot.magic");

            memcpy(B, A, Alen);
            wr32(B + 8, 2);
            memset(&diag, 0, sizeof(diag));
            err = ops->put_type_snapshot(s, &bp, &bw, &diag);
            ck_err("snap.put.bad_version", err, &diag, LV_E_TYPE_MISMATCH,
                   LV_REASON_VERSION_MISMATCH, "snapshot.version");

            memcpy(B, A, Alen);
            B[64u + (Alen - 64u) / 2u] ^= 0x5au;
            memset(&diag, 0, sizeof(diag));
            err = ops->put_type_snapshot(s, &bp, &bw, &diag);
            ck_err("snap.put.bad_hash", err, &diag, LV_E_TYPE_MISMATCH,
                   LV_REASON_TYPE_MISMATCH, "snapshot.hash");

            memcpy(B, A, Alen);
            bp.bytes.len = Alen - 1u;
            memset(&diag, 0, sizeof(diag));
            err = ops->put_type_snapshot(s, &bp, &bw, &diag);
            ck_err_detail_in("snap.put.truncated", err, &diag, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH, "snapshot.malformed", "snapshot.hash");

            /* same generation, different (valid) payload -> snapshot.conflict */
            memcpy(B, A, Alen);
            B[64u + (Alen - 64u) / 2u] ^= 0x5au;
            ts_fix(B, Alen);
            bp.bytes.len = Alen;
            memset(&diag, 0, sizeof(diag));
            err = ops->put_type_snapshot(s, &bp, &bw, &diag);
            ck_err("snap.put.same_gen_conflict", err, &diag, LV_E_TYPE_MISMATCH,
                   LV_REASON_VERSION_MISMATCH, "snapshot.conflict");

            /* higher generation appends; lower (new) generation regresses */
            memcpy(B, A, Alen);
            wr64(B + 24, tsv.generation + 10u);
            ts_fix(B, Alen);
            memset(&diag, 0, sizeof(diag));
            err = ops->put_type_snapshot(s, &bp, &bw, &diag);
            m6b_check(&g, "snap.put.higher_gen", err == LV_OK && bw.persisted == 1,
                      "err=%d", (int)err);
            memcpy(B, A, Alen);
            wr64(B + 24, tsv.generation + 5u);
            ts_fix(B, Alen);
            memset(&diag, 0, sizeof(diag));
            err = ops->put_type_snapshot(s, &bp, &bw, &diag);
            ck_err("snap.put.regression", err, &diag, LV_E_TYPE_MISMATCH,
                   LV_REASON_VERSION_MISMATCH, "snapshot.regression");
            /* old generation still readable by its hash */
            memset(&gsp, 0, sizeof(gsp));
            gsp.struct_size = (uint32_t)sizeof(gsp);
            gsp.selector = LV_STORE_SNAPSHOT_SELECT_HASH;
            gsp.snapshot_hash = tsv.snapshot_hash;
            {
                lv_bytes_out out;
                memset(&out, 0, sizeof(out));
                out.buf = rb;
                out.cap = Alen + 64u;
                memset(&diag, 0, sizeof(diag));
                err = ops->get_type_snapshot(s, &gsp, &out, &rec, &diag);
                m6b_check(&g, "snap.old_gen_still_readable", err == LV_OK &&
                          out.len == Alen && memcmp(rb, A, Alen) == 0,
                          "err=%d len=%zu", (int)err, out.len);
            }
            free(B);
        }
        free(rb);
    }

    /* ================= binding persistence ================= */
    {
        uint64_t realm = M6B_FX_REALM;
        uint64_t dom = 0x1001ull;
        lv_binding_record r1, r2, outr;
        lv_binding_key key;
        lv_binding_state state;
        lv_store_write_result wr, wr2;
        uint8_t canon[8192], env[8192];
        size_t clen, elen;
        int is_canon = 0, is_env = 0;
        char anchor1[80] = "";
        lv_diag bd;

        memset(&bd, 0, sizeof(bd));
        m6b_bind_auth_default(&r1, realm, dom, 1u);
        clen = m6bv_binding_write(&r1, canon, sizeof(canon));
        elen = m6bv_br_build(canon, clen, env, sizeof(env));
        m6b_check(&g, "bind.oracle.encoding", clen > 0 && elen == 64u + clen &&
                  m6bv_binding_verify_bytes(canon, clen) && m6bv_br_parse(env, elen, NULL, NULL) == 0,
                  "canonical len=%zu envelope len=%zu", clen, elen);
        memset(&diag, 0, sizeof(diag));
        err = ops->put_binding(s, &r1, LV_AT3_REPO_COMMIT, &wr, &diag);
        m6b_check(&g, "bind.put.auth_default", err == LV_OK && wr.outcome == LV_STORE_OUTCOME_COMPLETED &&
                  wr.persisted == 1 && wr.revision == 1u && wr.commit.hex[0] != '\0',
                  "err=%d outcome=%u persisted=%u revision=%llu commit=%s",
                  (int)err, wr.outcome, wr.persisted, (unsigned long long)wr.revision, wr.commit.hex);
        digest_or_both(&wr.digest, canon, clen, env, elen, &is_canon, &is_env);
        m6b_check(&g, "bind.put.digest",
                  is_canon || is_env, "digest matches canonical=%d envelope=%d", is_canon, is_env);
        m6b_check(&g, "bind.put.size",
                  wr.size == clen || wr.size == elen, "size=%llu canon=%zu env=%zu",
                  (unsigned long long)wr.size, clen, elen);
        (void)snprintf(anchor1, sizeof(anchor1), "%s", wr.commit.hex);
        key = r1.key;
        memset(&outr, 0, sizeof(outr));
        state = 0;
        memset(&diag, 0, sizeof(diag));
        err = ops->get_binding(s, LV_BINDING_KIND_AUTH_BINDING, &key, NULL, NULL, &state, &outr, &diag);
        m6b_check(&g, "bind.get.auth_default",
                  err == LV_OK && state == LV_BINDING_STATE_ACTIVE &&
                  outr.kind == LV_BINDING_KIND_AUTH_BINDING && outr.record_generation == 1u &&
                  outr.u.auth.auth_kind == LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT &&
                  outr.u.auth.provider_id_hash == LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH &&
                  outr.key.domain == dom,
                  "err=%d state=%u gen=%llu auth_kind=%u", (int)err, state,
                  (unsigned long long)outr.record_generation, outr.u.auth.auth_kind);

        /* absent (different domain) */
        {
            lv_binding_key k2 = key;
            lv_binding_record z;
            k2.domain = 0x9999ull;
            memset(&z, 0xAA, sizeof(z));
            state = 0;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_AUTH_BINDING, &k2, NULL, NULL, &state, &z, &diag);
            ck_err("bind.get.absent", err, &diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "binding.absent");
            m6b_check(&g, "bind.get.absent_state_zeroed",
                      state == LV_BINDING_STATE_ABSENT && z.struct_size == 0,
                      "state=%u struct_size=%u", state, z.struct_size);
        }

        /* explicit default vs user plugin */
        {
            lv_binding_record *ur = &r2;
            lv_binding_key uk;
            uint64_t dom2 = 0x2002ull;
            m6b_bind_auth_user(ur, realm, dom2, 1u, 0x1234567890abcdefull, 0x0fedcba987654321ull);
            memset(&diag, 0, sizeof(diag));
            err = ops->put_binding(s, ur, LV_AT3_REPO_COMMIT, &wr2, &diag);
            m6b_check(&g, "bind.put.auth_user", err == LV_OK && wr2.revision == 1u,
                      "err=%d", (int)err);
            uk = ur->key;
            memset(&outr, 0, sizeof(outr));
            state = 0;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_AUTH_BINDING, &uk, NULL, NULL, &state, &outr, &diag);
            m6b_check(&g, "bind.get.auth_user_distinct",
                      err == LV_OK && state == LV_BINDING_STATE_ACTIVE &&
                      outr.u.auth.auth_kind == LV_BINDING_AUTH_USER_PLUGIN &&
                      outr.u.auth.provider_id_hash == 0x1234567890abcdefull,
                      "err=%d state=%u kind=%u", (int)err, state, outr.u.auth.auth_kind);
        }

        /* generation 2 replaces current; anchor reads generation 1 */
        {
            lv_binding_record g2;
            m6b_bind_auth_user(&g2, realm, dom, 2u, 0xaaaabbbbccccddddull, 0x1111222233334444ull);
            memset(&diag, 0, sizeof(diag));
            err = ops->put_binding(s, &g2, LV_AT3_REPO_COMMIT, &wr2, &diag);
            m6b_check(&g, "bind.put.gen2", err == LV_OK && wr2.revision == 2u,
                      "err=%d rev=%llu", (int)err, (unsigned long long)wr2.revision);
            memset(&outr, 0, sizeof(outr));
            state = 0;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_AUTH_BINDING, &key, NULL, NULL, &state, &outr, &diag);
            m6b_check(&g, "bind.head.is_gen2",
                      err == LV_OK && outr.record_generation == 2u &&
                      outr.u.auth.auth_kind == LV_BINDING_AUTH_USER_PLUGIN,
                      "head gen=%llu kind=%u", (unsigned long long)outr.record_generation,
                      outr.u.auth.auth_kind);
            memset(&outr, 0, sizeof(outr));
            state = 0;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_AUTH_BINDING, &key, anchor1, NULL, &state, &outr, &diag);
            m6b_check(&g, "bind.anchor_reads_gen1",
                      err == LV_OK && outr.record_generation == 1u &&
                      outr.u.auth.auth_kind == LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT,
                      "anchored gen=%llu kind=%u (err=%d)",
                      (unsigned long long)outr.record_generation, outr.u.auth.auth_kind, (int)err);
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_AUTH_BINDING, &key,
                                   "deadbeefdeadbeefdeadbeefdeadbeefdeadbeef", NULL,
                                   &state, &outr, &diag);
            ck_err("bind.anchor_unknown_commit", err, &diag, LV_E_STALE_HANDLE,
                   LV_REASON_HANDLE_STALE, "git.unknown_commit");
        }

        /* same-gen same bytes idempotent; same-gen different / lower-gen rejected */
        {
            lv_binding_record g2, g2b, g1b;
            m6b_bind_auth_user(&g2, realm, dom, 2u, 0xaaaabbbbccccddddull, 0x1111222233334444ull);
            memset(&diag, 0, sizeof(diag));
            err = ops->put_binding(s, &g2, LV_AT3_REPO_COMMIT, &wr2, &diag);
            m6b_check(&g, "bind.put.same_gen_idempotent", err == LV_OK,
                      "err=%d", (int)err);
            m6b_bind_auth_user(&g2b, realm, dom, 2u, 0x9999999999999999ull, 0x1111222233334444ull);
            memset(&diag, 0, sizeof(diag));
            err = ops->put_binding(s, &g2b, LV_AT3_REPO_COMMIT, &wr2, &diag);
            ck_err("bind.put.same_gen_conflict", err, &diag, LV_E_CONSTRAINT_CHANGED,
                   LV_REASON_BINDING_STALE, "binding.generation");
            m6b_bind_auth_user(&g1b, realm, dom, 1u, 0x7777777777777777ull, 0x1111222233334444ull);
            memset(&diag, 0, sizeof(diag));
            err = ops->put_binding(s, &g1b, LV_AT3_REPO_COMMIT, &wr2, &diag);
            ck_err("bind.put.lower_gen_rejected", err, &diag, LV_E_CONSTRAINT_CHANGED,
                   LV_REASON_BINDING_STALE, "binding.generation");
        }

        /* disposal / mode / type bindings in independent logical keys */
        {
            lv_binding_record d, m;
            lv_binding_key dk, mk;
            uint64_t dom3 = 0x3003ull;
            m6b_bind_disposal_default(&d, realm, dom3, 1u, 0x5555666677778888ull);
            memset(&diag, 0, sizeof(diag));
            err = ops->put_binding(s, &d, LV_AT3_REPO_COMMIT, &wr2, &diag);
            m6b_check(&g, "bind.put.disposal_default", err == LV_OK, "err=%d", (int)err);
            dk = d.key;
            memset(&outr, 0, sizeof(outr));
            state = 0;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_DISPOSAL_BINDING, &dk, NULL, NULL, &state, &outr, &diag);
            m6b_check(&g, "bind.get.disposal_default",
                      err == LV_OK && state == LV_BINDING_STATE_ACTIVE &&
                      outr.u.disposal.disposal_kind == LV_BINDING_DISPOSAL_KERNEL_DEFAULT,
                      "err=%d state=%u kind=%u", (int)err, state, outr.u.disposal.disposal_kind);
            /* absent disposal for other domain */
            dk.domain = 0x9998ull;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_DISPOSAL_BINDING, &dk, NULL, NULL, &state, &outr, &diag);
            ck_err("bind.get.disposal_absent", err, &diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "binding.absent");

            m6b_bind_mode_grant(&m, realm, dom3, 1u, 0x4242424242424242ull, LV_MODE_SUBJECT_REL_NONE);
            memset(&diag, 0, sizeof(diag));
            err = ops->put_binding(s, &m, LV_AT3_REPO_COMMIT, &wr2, &diag);
            m6b_check(&g, "bind.put.mode_grant", err == LV_OK, "err=%d", (int)err);
            mk = m.key;
            memset(&outr, 0, sizeof(outr));
            state = 0;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_MODE_GRANT, &mk, NULL, NULL, &state, &outr, &diag);
            m6b_check(&g, "bind.get.mode_grant",
                      err == LV_OK && state == LV_BINDING_STATE_ACTIVE &&
                      outr.u.mode.mode == LV_MODE_UNRESTRICTED &&
                      outr.u.mode.authority == LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                      "err=%d state=%u mode=%u authority=%u", (int)err, state,
                      outr.u.mode.mode, outr.u.mode.authority);
        }
        {
            lv_type_record trec;
            lv_cell_id cell = m6b_cell_id(77u, 1u);
            lv_binding_record tb;
            lv_binding_key tk;
            memset(&trec, 0, sizeof(trec));
            memset(&diag, 0, sizeof(diag));
            err = fx.services.type_system->get_type_by_tag(fx.services.type_system->ctx,
                                                           LV_BASE_TYPE_MEMORY, 1u, &trec, &diag);
            m6b_check(&g, "bind.type_record_available", err == LV_OK &&
                      trec.type_id != 0 && trec.content_hash != 0 &&
                      trec.checker.checker_id != NULL && trec.checker.content_hash != 0,
                      "get_type err=%d", (int)err);
            if (err == LV_OK) {
                m6b_bind_type_match(&tb, &trec, &cell, 1u);
                memset(&diag, 0, sizeof(diag));
                err = ops->put_binding(s, &tb, LV_AT3_REPO_COMMIT, &wr2, &diag);
                m6b_check(&g, "bind.put.type_match", err == LV_OK, "err=%d detail=%s",
                          (int)err, diag.detail ? diag.detail : "NULL");
                tk = tb.key;
                memset(&outr, 0, sizeof(outr));
                state = 0;
                memset(&diag, 0, sizeof(diag));
                err = ops->get_binding(s, LV_BINDING_KIND_TYPE_BINDING, &tk, NULL, NULL,
                                       &state, &outr, &diag);
                m6b_check(&g, "bind.get.type_match",
                          err == LV_OK && state == LV_BINDING_STATE_ACTIVE &&
                          outr.u.type.type_id == trec.type_id &&
                          outr.u.type.type_version == trec.type_version &&
                          outr.u.type.type_content_hash == trec.content_hash &&
                          outr.u.type.checker_pin_count == 1u &&
                          outr.u.type.checker_pins[0].content_hash == trec.checker.content_hash,
                          "err=%d state=%u type=%llu", (int)err, state,
                          (unsigned long long)outr.u.type.type_id);
            }
        }

        /* list_bindings: AUTH kind now has 3 records (domain1, domain2, domain3? we used
           disposal/mode domain3, AUTH domains: 0x1001, 0x2002) */
        {
            lv_binding_record list[8];
            uint32_t n = 0;
            memset(list, 0, sizeof(list));
            memset(&diag, 0, sizeof(diag));
            err = ops->list_bindings(s, LV_BINDING_KIND_AUTH_BINDING, NULL, list, 8, &n, &diag);
            m6b_check(&g, "bind.list.auth", err == LV_OK && n == 2u,
                      "err=%d count=%u (expect 2 auth logical keys)", (int)err, n);
        }

        /* revoked / expired states (separate domains) */
        {
            lv_binding_record rv, ex;
            lv_binding_key k;
            lv_binding_record got;
            uint64_t domr = 0x4004ull, dome = 0x5005ull;
            lv_mono_time now;
            m6b_bind_auth_default(&rv, realm, domr, 1u);
            rv.flags = LV_BINDING_FLAG_REVOKED;
            memset(&diag, 0, sizeof(diag));
            err = ops->put_binding(s, &rv, LV_AT3_REPO_COMMIT, &wr2, &diag);
            m6b_check(&g, "bind.put.revoked", err == LV_OK, "err=%d detail=%s", (int)err,
                      diag.detail ? diag.detail : "NULL");
            k = rv.key;
            memset(&got, 0, sizeof(got));
            state = 0;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_AUTH_BINDING, &k, NULL, NULL, &state, &got, &diag);
            ck_err("bind.get.revoked", err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                   "binding.revoked");
            m6b_check(&g, "bind.get.revoked_state",
                      state == LV_BINDING_STATE_REVOKED && got.record_generation == 1u,
                      "state=%u", state);

            m6b_bind_auth_default(&ex, realm, dome, 1u);
            ex.expires_at_ns = 1000u;
            ex.boot_generation = 1u;
            memset(&diag, 0, sizeof(diag));
            err = ops->put_binding(s, &ex, LV_AT3_REPO_COMMIT, &wr2, &diag);
            m6b_check(&g, "bind.put.time_bound", err == LV_OK, "err=%d detail=%s", (int)err,
                      diag.detail ? diag.detail : "NULL");
            k = ex.key;
            now.ns = 500u; now.boot_generation = 1u;
            memset(&got, 0, sizeof(got));
            state = 0;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_AUTH_BINDING, &k, NULL, &now, &state, &got, &diag);
            m6b_check(&g, "bind.get.valid_before_expiry",
                      err == LV_OK && state == LV_BINDING_STATE_ACTIVE,
                      "err=%d state=%u", (int)err, state);
            now.ns = 2000u;
            memset(&got, 0, sizeof(got));
            state = 0;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_AUTH_BINDING, &k, NULL, &now, &state, &got, &diag);
            ck_err("bind.get.expired", err, &diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                   "binding.expired");
            m6b_check(&g, "bind.get.expired_state",
                      state == LV_BINDING_STATE_EXPIRED, "state=%u", state);
            memset(&got, 0, sizeof(got));
            state = 0;
            memset(&diag, 0, sizeof(diag));
            err = ops->get_binding(s, LV_BINDING_KIND_AUTH_BINDING, &k, NULL, NULL, &state, &got, &diag);
            m6b_check(&g, "bind.get.now_null_structural_active",
                      err == LV_OK && state == LV_BINDING_STATE_ACTIVE,
                      "now=NULL must skip expiry evaluation (err=%d state=%u)", (int)err, state);
        }
    }

    if (s != NULL) (void)ops->close(s, &diag);
    free(A);
    (void)m6b_scratch_rm(base);
    return m6b_finish(&g);
}
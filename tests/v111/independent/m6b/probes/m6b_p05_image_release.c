/* M6b-P05: ProgramImage artifacts, LVMPS-RM manifest, reproducibility,
 * detached signature reference (never verified), release publish.
 * Independent verification, task-50. Oracle: O5. */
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

static void build_manifest_view(m6bv_rm_view *v, const m6bv_rm_art *arts, uint32_t n,
                                uint32_t flags) {
    memset(v, 0, sizeof(*v));
    (void)snprintf(v->repo, sizeof(v->repo), "%s", "lv-mps");
    (void)snprintf(v->commit, sizeof(v->commit), "%s",
                   "0123456789abcdef0123456789abcdef01234567");
    v->image_format = LVMPS_IMAGE_FORMAT_VERSION;
    v->abi_major = LVMPS_ABI_MAJOR;
    v->abi_minor = LVMPS_ABI_MINOR;
    v->abi_patch = LVMPS_ABI_PATCH;
    v->codec_version = LVMPS_CODEC_VERSION;
    v->type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    m6bv_sha256("recipe-bytes", 12, v->recipe_digest);
    m6bv_sha256("environment-bytes", 17, v->environment_digest);
    v->flags = flags;
    v->artifact_count = n;
    for (uint32_t i = 0; i < n && i < M6BV_RM_MAX_ARTS; i++) v->arts[i] = arts[i];
    (void)m6bv_rm_encode(v, NULL, 0);
}

static void fill_manifest_struct(lv_release_manifest *m, lv_release_artifact *marts,
                                 const m6bv_rm_view *v) {
    memset(m, 0, sizeof(*m));
    m->struct_size = (uint32_t)sizeof(*m);
    m->format = LVMPS_RELEASE_MANIFEST_FORMAT_V1;
    m->schema = LVMPS_RELEASE_MANIFEST_SCHEMA_V1;
    m->flags = v->flags;
    m->repo = v->repo;
    m->commit = v->commit;
    m->image_format = v->image_format;
    m->abi_major = v->abi_major;
    m->abi_minor = v->abi_minor;
    m->abi_patch = v->abi_patch;
    m->codec_version = v->codec_version;
    m->type_schema_version = v->type_schema_version;
    m->recipe_digest.algorithm = LVMPS_DIGEST_SHA256;
    memcpy(m->recipe_digest.bytes, v->recipe_digest, 32);
    m->environment_digest.algorithm = LVMPS_DIGEST_SHA256;
    memcpy(m->environment_digest.bytes, v->environment_digest, 32);
    memset(marts, 0, sizeof(lv_release_artifact) * M6BV_RM_MAX_ARTS);
    for (uint32_t i = 0; i < v->artifact_count; i++) {
        marts[i].name = v->arts[i].name;
        marts[i].digest.algorithm = LVMPS_DIGEST_SHA256;
        memcpy(marts[i].digest.bytes, v->arts[i].digest, 32);
        marts[i].size = v->arts[i].size;
    }
    m->artifacts = marts;
    m->artifact_count = v->artifact_count;
}

static void fill_image(lv_program_image *im, lv_artifact *iarts, const char *names[],
                       const m6bv_rm_art *arts, uint32_t n, const char *manifest_hex,
                       const char *sig_locator, uint32_t flags) {
    memset(im, 0, sizeof(*im));
    im->repo = "lv-mps";
    im->commit = "0123456789abcdef0123456789abcdef01234567";
    im->image_format = LVMPS_IMAGE_FORMAT_VERSION;
    im->abi_major = LVMPS_ABI_MAJOR;
    im->abi_minor = LVMPS_ABI_MINOR;
    im->abi_patch = LVMPS_ABI_PATCH;
    im->codec_version = LVMPS_CODEC_VERSION;
    im->type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    memset(iarts, 0, sizeof(lv_artifact) * M6BV_RM_MAX_ARTS);
    for (uint32_t i = 0; i < n; i++) {
        iarts[i].name = names[i];
        iarts[i].digest.algorithm = LVMPS_DIGEST_SHA256;
        memcpy(iarts[i].digest.bytes, arts[i].digest, 32);
    }
    im->artifacts = iarts;
    im->artifact_count = n;
    im->manifest_root = manifest_hex;
    im->compat_manifest = "compat-ref";
    im->signature_ref = sig_locator;
    im->flags = flags;
}

static void fill_sig(lv_signature_ref *sr, const lv_digest *content_digest,
                     const char *locator, const char *scheme, const char *key_ref) {
    memset(sr, 0, sizeof(*sr));
    sr->struct_size = (uint32_t)sizeof(*sr);
    sr->format = LVMPS_SIGNATURE_REF_FORMAT_V1;
    sr->flags = LV_SIGNATURE_REF_FLAG_DETACHED;
    sr->scheme = scheme;
    sr->key_ref = key_ref;
    sr->locator = locator;
    sr->signed_digest = *content_digest;
}

int main(void) {
    m6b_init(&g, "M6b-P05", "real-abi");
    char base[512], rootA[700], rootB[700], hex[80];
    char f1[800], f2[800], f3[800];
    lv_artifact_ops *ao = NULL;
    lv_artifact_ops *bo = NULL;
    lv_diag diag;
    lv_err err;
    lv_artifact_record r1, r2, r3;

    if (m6b_scratch_create("p05", base, sizeof(base)) != 0) {
        m6b_blocked(&g, "scratch", "scratch unavailable");
        return m6b_finish(&g);
    }
    (void)snprintf(rootA, sizeof(rootA), "%s/artA", base);
    (void)snprintf(rootB, sizeof(rootB), "%s/artB", base);
    (void)m6b_mkdir_p(rootA);
    (void)m6b_mkdir_p(rootB);
    (void)snprintf(f1, sizeof(f1), "%s/r-a.bin", base);
    (void)snprintf(f2, sizeof(f2), "%s/r-b.bin", base);
    (void)snprintf(f3, sizeof(f3), "%s/dev-a.bin", base);
    (void)m6b_write_file(f1, "release-artifact-A", 18);
    (void)m6b_write_file(f2, "release-artifact-BB", 19);
    (void)m6b_write_file(f3, "dev-artifact-data", 17);

    memset(&diag, 0, sizeof(diag));
    err = lvmps_artifact_provider_open(rootA, 0u, &ao, &diag);
    if (err != LV_OK || ao == NULL) {
        m6b_blocked(&g, "artifact.provider_open", "provider open err=%d detail=%s", (int)err,
                    diag.detail ? diag.detail : "?");
        (void)m6b_scratch_rm(base);
        return m6b_finish(&g);
    }

    /* ---------------- dev zone ---------------- */
    {
        lv_artifact_put put;
        lv_artifact_verify_request vr;
        lv_artifact_verify_result vres;
        lv_artifact_locate_request lr;
        uint8_t path[1024];
        lv_bytes_out pout;
        lv_digest dd;
        memset(&dd, 0, sizeof(dd));
        m6bv_sha256("dev-artifact-data", 17, dd.bytes);
        dd.algorithm = LVMPS_DIGEST_SHA256;
        memset(&put, 0, sizeof(put));
        put.struct_size = (uint32_t)sizeof(put);
        put.zone = LV_ARTIFACT_ZONE_DEV_LOCAL;
        put.kind = LV_ARTIFACT_KIND_BINARY;
        put.name = "dev-a.bin";
        put.source_path = f3;
        put.required_durability = LV_AT0_CONTEXT;
        memset(&r3, 0, sizeof(r3));
        memset(&diag, 0, sizeof(diag));
        err = ao->put(ao->ctx, &put, &r3, &diag);
        m6b_check(&g, "dev.put.ok",
                  err == LV_OK && r3.zone == LV_ARTIFACT_ZONE_DEV_LOCAL &&
                  (r3.flags & LV_ARTIFACT_RECORD_FLAG_DEV_UNSIGNED) != 0 &&
                  r3.size == 17 && m6bv_digest_eq(&r3.digest, &dd),
                  "err=%d zone=%u flags=0x%x size=%llu", (int)err, r3.zone, r3.flags,
                  (unsigned long long)r3.size);
        memset(&vr, 0, sizeof(vr));
        vr.struct_size = (uint32_t)sizeof(vr);
        vr.zone = LV_ARTIFACT_ZONE_DEV_LOCAL;
        vr.name = "dev-a.bin";
        vr.expected_digest = dd;
        vr.expected_size = 17;
        memset(&vres, 0, sizeof(vres));
        memset(&diag, 0, sizeof(diag));
        err = ao->verify(ao->ctx, &vr, &vres, &diag);
        m6b_check(&g, "dev.verify.ok", err == LV_OK && vres.matched == 1 &&
                  m6bv_digest_eq(&vres.actual_digest, &dd), "err=%d matched=%u", (int)err, vres.matched);
        {
            lv_digest bad = dd;
            bad.bytes[0] ^= 0xffu;
            vr.expected_digest = bad;
            memset(&diag, 0, sizeof(diag));
            err = ao->verify(ao->ctx, &vr, &vres, &diag);
            ck_err("dev.verify.digest_mismatch", err, &diag, LV_E_TYPE_MISMATCH,
                   LV_REASON_TYPE_MISMATCH, "artifact.digest");
        }
        memset(&lr, 0, sizeof(lr));
        lr.struct_size = (uint32_t)sizeof(lr);
        lr.zone = LV_ARTIFACT_ZONE_DEV_LOCAL;
        lr.name = "dev-a.bin";
        lr.digest = dd;
        memset(&pout, 0, sizeof(pout));
        pout.buf = path;
        pout.cap = sizeof(path) - 1;
        memset(&r3, 0, sizeof(r3));
        memset(&diag, 0, sizeof(diag));
        err = ao->locate(ao->ctx, &lr, &pout, &r3, &diag);
        {
            char lpath[1025];
            uint8_t fbuf[64];
            size_t flen = 0;
            if (err == LV_OK && pout.len < sizeof(lpath)) {
                memcpy(lpath, path, pout.len);
                lpath[pout.len] = '\0';
                (void)m6b_read_file(lpath, fbuf, sizeof(fbuf), &flen);
            } else {
                flen = 0;
            }
            m6b_check(&g, "dev.locate.ok", err == LV_OK && pout.len > 0 && flen == 17 &&
                      memcmp(fbuf, "dev-artifact-data", 17) == 0,
                      "locate err=%d len=%zu file_len=%zu", (int)err, pout.len, flen);
        }
        /* dev artifact is not in release zone */
        memset(&diag, 0, sizeof(diag));
        err = ao->verify(ao->ctx, &(lv_artifact_verify_request){
                .struct_size = (uint32_t)sizeof(lv_artifact_verify_request),
                .zone = LV_ARTIFACT_ZONE_RELEASE, .name = "dev-a.bin",
                .expected_digest = dd, .expected_size = 17}, &vres, &diag);
        ck_err("dev.not_in_release", err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
               "artifact.missing");
    }

    /* ---------------- release zone artifacts (from source files) ---------------- */
    {
        lv_artifact_put put;
        lv_digest da, db;
        memset(&da, 0, sizeof(da));
        memset(&db, 0, sizeof(db));
        m6bv_sha256("release-artifact-A", 18, da.bytes); da.algorithm = LVMPS_DIGEST_SHA256;
        m6bv_sha256("release-artifact-BB", 19, db.bytes); db.algorithm = LVMPS_DIGEST_SHA256;
        memset(&put, 0, sizeof(put));
        put.struct_size = (uint32_t)sizeof(put);
        put.zone = LV_ARTIFACT_ZONE_RELEASE;
        put.kind = LV_ARTIFACT_KIND_BINARY;
        put.name = "r-a.bin";
        put.source_path = f1;
        put.required_durability = LV_AT1_ATOMIC_REPLACE;
        memset(&r1, 0, sizeof(r1));
        memset(&diag, 0, sizeof(diag));
        err = ao->put(ao->ctx, &put, &r1, &diag);
        m6b_check(&g, "release.put.a",
                  err == LV_OK && r1.zone == LV_ARTIFACT_ZONE_RELEASE &&
                  (r1.flags & LV_ARTIFACT_RECORD_FLAG_RELEASE) != 0 &&
                  r1.size == 18 && m6bv_digest_eq(&r1.digest, &da),
                  "err=%d zone=%u flags=0x%x size=%llu", (int)err, r1.zone, r1.flags,
                  (unsigned long long)r1.size);
        put.name = "r-b.bin";
        put.source_path = f2;
        memset(&r2, 0, sizeof(r2));
        memset(&diag, 0, sizeof(diag));
        err = ao->put(ao->ctx, &put, &r2, &diag);
        m6b_check(&g, "release.put.b",
                  err == LV_OK && r2.size == 19 && m6bv_digest_eq(&r2.digest, &db),
                  "err=%d size=%llu", (int)err, (unsigned long long)r2.size);
        /* put again from inline same content: idempotent */
        {
            lv_artifact_put put2;
            lv_artifact_record r2b;
            memset(&put2, 0, sizeof(put2));
            put2.struct_size = (uint32_t)sizeof(put2);
            put2.zone = LV_ARTIFACT_ZONE_RELEASE;
            put2.kind = LV_ARTIFACT_KIND_BINARY;
            put2.name = "r-b.bin";
            put2.data.ptr = (const uint8_t *)"release-artifact-BB";
            put2.data.len = 19;
            put2.required_durability = LV_AT1_ATOMIC_REPLACE;
            memset(&r2b, 0, sizeof(r2b));
            memset(&diag, 0, sizeof(diag));
            err = ao->put(ao->ctx, &put2, &r2b, &diag);
            m6b_check(&g, "release.put.idempotent", err == LV_OK &&
                      m6bv_digest_eq(&r2b.digest, &db), "err=%d", (int)err);
        }
        /* same name, different content -> conflict, old kept */
        {
            lv_artifact_put put3;
            lv_artifact_record rb;
            memset(&put3, 0, sizeof(put3));
            put3.struct_size = (uint32_t)sizeof(put3);
            put3.zone = LV_ARTIFACT_ZONE_RELEASE;
            put3.kind = LV_ARTIFACT_KIND_BINARY;
            put3.name = "r-b.bin";
            put3.data.ptr = (const uint8_t *)"DIFFERENT";
            put3.data.len = 9;
            put3.required_durability = LV_AT1_ATOMIC_REPLACE;
            memset(&diag, 0, sizeof(diag));
            err = ao->put(ao->ctx, &put3, &rb, &diag);
            ck_err("release.put.conflict", err, &diag, LV_E_TYPE_MISMATCH,
                   LV_REASON_TYPE_MISMATCH, "artifact.conflict");
        }
    }

    /* ---------------- independent manifest + verify_release ---------------- */
    {
        m6bv_rm_art arts[2];
        m6bv_rm_view view;
        uint8_t *V;
        size_t Vlen;
        lv_release_manifest lm;
        lv_release_artifact marts[M6BV_RM_MAX_ARTS];
        lv_program_image im;
        lv_artifact iarts[M6BV_RM_MAX_ARTS];
        const char *names[2] = {"r-a.bin", "r-b.bin"};
        lv_signature_ref sig;
        lv_release_verify_result vres;
        memset(arts, 0, sizeof(arts));
        (void)snprintf(arts[0].name, sizeof(arts[0].name), "r-a.bin");
        memcpy(arts[0].digest, r1.digest.bytes, 32); arts[0].size = 18;
        (void)snprintf(arts[1].name, sizeof(arts[1].name), "r-b.bin");
        memcpy(arts[1].digest, r2.digest.bytes, 32); arts[1].size = 19;
        build_manifest_view(&view, arts, 2, LV_RELEASE_MANIFEST_FLAG_REPRODUCIBLE);
        Vlen = view.payload_len + 64u;
        V = (uint8_t *)malloc(Vlen);
        (void)m6bv_rm_encode(&view, V, Vlen);
        m6bv_hex(view.content_digest.bytes, 32, hex);
        m6b_check(&g, "manifest.independent_encode",
                  m6bv_rm_parse(V, Vlen, &view) == 0 && Vlen > 64u,
                  "independent canonical bytes len=%zu content=%s", Vlen, hex);
        fill_manifest_struct(&lm, marts, &view);
        /* provider encode equals independent bytes */
        {
            lv_bytes_out out;
            lv_release_manifest_info info;
            uint8_t *enc = (uint8_t *)malloc(Vlen + 64u);
            size_t need = 0;
            memset(&out, 0, sizeof(out));
            memset(&info, 0, sizeof(info));
            memset(&diag, 0, sizeof(diag));
            err = ao->encode_release_manifest(ao->ctx, &lm, &out, &info, &diag);
            m6b_check(&g, "manifest.encode.size_query",
                      err == LV_E_ARENA_FULL && out.len == Vlen,
                      "size query err=%d len=%zu (expect %zu)", (int)err, out.len, Vlen);
            need = out.len;
            out.buf = enc;
            out.cap = need;
            out.len = 0;
            memset(&info, 0, sizeof(info));
            memset(&diag, 0, sizeof(diag));
            err = ao->encode_release_manifest(ao->ctx, &lm, &out, &info, &diag);
            m6b_check(&g, "manifest.encode.equal_independent",
                      err == LV_OK && out.len == Vlen && memcmp(enc, V, Vlen) == 0 &&
                      m6bv_digest_eq(&info.content_digest, &view.content_digest) &&
                      info.manifest_hash == view.manifest_hash &&
                      info.payload_hash == view.payload_hash,
                      "err=%d len=%zu equal=%d manifest_hash=%llu/%llu", (int)err, out.len,
                      out.len == Vlen && memcmp(enc, V, Vlen) == 0,
                      (unsigned long long)info.manifest_hash,
                      (unsigned long long)view.manifest_hash);
            {
                uint8_t enc2[4096];
                lv_bytes_out o2;
                lv_release_manifest_info i2;
                memset(&o2, 0, sizeof(o2));
                memset(&i2, 0, sizeof(i2));
                o2.buf = enc2; o2.cap = sizeof(enc2);
                memset(&diag, 0, sizeof(diag));
                err = ao->encode_release_manifest(ao->ctx, &lm, &o2, &i2, &diag);
                m6b_check(&g, "manifest.encode.deterministic",
                          err == LV_OK && o2.len == out.len && memcmp(enc2, enc, out.len) == 0,
                          "second encode identical");
            }
            free(enc);
        }
        fill_image(&im, iarts, names, arts, 2, hex, "sig://release-1", LV_IMAGE_FLAG_RELEASE_SIGNED);
        fill_sig(&sig, &view.content_digest, "sig://release-1", "ed25519", "release-key-1");
        memset(&vres, 0, sizeof(vres));
        memset(&diag, 0, sizeof(diag));
        err = ao->verify_release(ao->ctx, (lv_bytes_in){V, Vlen}, &im, &sig, &vres, &diag);
        m6b_check(&g, "verify.ok",
                  err == LV_OK && vres.signature_verified == 0 &&
                  (vres.flags & LV_RELEASE_VERIFY_FLAG_UNVERIFIED_SIGNATURE) != 0 &&
                  (vres.flags & LV_RELEASE_VERIFY_FLAG_REPRODUCIBLE_CLAIMED) != 0 &&
                  vres.signature_ref_consistent == 1 && vres.artifacts_verified == 2 &&
                  vres.artifact_count == 2 &&
                  m6bv_digest_eq(&vres.manifest.content_digest, &view.content_digest),
                  "err=%d detail=%s sig_verified=%u flags=0x%x consistent=%u artifacts=%u/%u", (int)err,
                  diag.detail ? diag.detail : "NULL", vres.signature_verified, vres.flags,
                  vres.signature_ref_consistent, vres.artifacts_verified, vres.artifact_count);

        /* forged/unknown signature ref is still NOT verified and NOT trust */
        {
            lv_signature_ref fake;
            fill_sig(&fake, &view.content_digest, "not-a-real-signature-location",
                     "totally-fake-scheme", "unknown-key-xyz");
            lv_program_image im2;
            lv_artifact ia2[M6BV_RM_MAX_ARTS];
            fill_image(&im2, ia2, names, arts, 2, hex, "not-a-real-signature-location",
                       LV_IMAGE_FLAG_RELEASE_SIGNED);
            memset(&vres, 0, sizeof(vres));
            memset(&diag, 0, sizeof(diag));
            err = ao->verify_release(ao->ctx, (lv_bytes_in){V, Vlen}, &im2, &fake, &vres, &diag);
            m6b_check(&g, "verify.forged_ref_not_verified",
                      err == LV_OK && vres.signature_verified == 0 &&
                      (vres.flags & LV_RELEASE_VERIFY_FLAG_UNVERIFIED_SIGNATURE) != 0 &&
                      vres.signature_ref_consistent == 1,
                      "err=%d sig_verified=%u flags=0x%x (presence must not mean trust)",
                      (int)err, vres.signature_verified, vres.flags);
        }

        /* negative tamper cases */
        {
            uint8_t *T = (uint8_t *)malloc(Vlen + 8u);
            lv_signature_ref sg;
            lv_program_image im2;
            lv_artifact ia2[M6BV_RM_MAX_ARTS];
            /* hash mismatch: flip payload tail */
            memcpy(T, V, Vlen);
            T[Vlen - 1] ^= 0x77u;
            memset(&vres, 0, sizeof(vres));
            memset(&diag, 0, sizeof(diag));
            err = ao->verify_release(ao->ctx, (lv_bytes_in){T, Vlen}, &im, &sig, &vres, &diag);
            ck_err("verify.tamper_hash", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                   "release.hash");
            /* bad magic */
            memcpy(T, V, Vlen);
            T[0] = 'X';
            memset(&diag, 0, sizeof(diag));
            err = ao->verify_release(ao->ctx, (lv_bytes_in){T, Vlen}, &im, &sig, &vres, &diag);
            ck_err("verify.bad_magic", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                   "release.magic");
            /* bad signed digest */
            fill_sig(&sg, &view.content_digest, "sig://release-1", "ed25519", "release-key-1");
            sg.signed_digest.bytes[0] ^= 0xffu;
            memset(&diag, 0, sizeof(diag));
            err = ao->verify_release(ao->ctx, (lv_bytes_in){V, Vlen}, &im, &sg, &vres, &diag);
            ck_err("verify.bad_signed_digest", err, &diag, LV_E_TYPE_MISMATCH,
                   LV_REASON_TYPE_MISMATCH, "release.signature");
            /* manifest_root mismatch */
            {
                char badhex[80];
                memcpy(badhex, hex, sizeof(badhex));
                badhex[0] = badhex[0] == '0' ? '1' : '0';
                fill_image(&im2, ia2, names, arts, 2, badhex, "sig://release-1",
                           LV_IMAGE_FLAG_RELEASE_SIGNED);
                memset(&diag, 0, sizeof(diag));
                err = ao->verify_release(ao->ctx, (lv_bytes_in){V, Vlen}, &im2, &sig, &vres, &diag);
                ck_err("verify.manifest_root_mismatch", err, &diag, LV_E_TYPE_MISMATCH,
                       LV_REASON_TYPE_MISMATCH, "release.manifest_ref");
            }
            /* signature locator mismatch */
            {
                fill_sig(&sg, &view.content_digest, "sig://other-locator", "ed25519", "release-key-1");
                memset(&diag, 0, sizeof(diag));
                err = ao->verify_release(ao->ctx, (lv_bytes_in){V, Vlen}, &im, &sg, &vres, &diag);
                ck_err("verify.signature_ref_mismatch", err, &diag, LV_E_TYPE_MISMATCH,
                       LV_REASON_TYPE_MISMATCH, "release.signature_ref");
            }
            /* image commit mismatch */
            {
                static const char *badnames[2] = {"r-a.bin", "r-b.bin"};
                fill_image(&im2, ia2, badnames, arts, 2, hex, "sig://release-1",
                           LV_IMAGE_FLAG_RELEASE_SIGNED);
                im2.commit = "ffffffffffffffffffffffffffffffffffffffff";
                memset(&diag, 0, sizeof(diag));
                err = ao->verify_release(ao->ctx, (lv_bytes_in){V, Vlen}, &im2, &sig, &vres, &diag);
                ck_err("verify.commit_mismatch", err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "release.commit");
            }
            /* image artifact set differs */
            {
                m6bv_rm_art only[1] = {arts[0]};
                const char *onenames[1] = {"r-a.bin"};
                fill_image(&im2, ia2, onenames, only, 1, hex, "sig://release-1",
                           LV_IMAGE_FLAG_RELEASE_SIGNED);
                memset(&diag, 0, sizeof(diag));
                err = ao->verify_release(ao->ctx, (lv_bytes_in){V, Vlen}, &im2, &sig, &vres, &diag);
                ck_err("verify.artifacts_mismatch", err, &diag, LV_E_TYPE_MISMATCH,
                       LV_REASON_TYPE_MISMATCH, "release.artifacts");
            }
            /* dev image passed to release verify */
            {
                fill_image(&im2, ia2, names, arts, 2, hex, NULL, LV_IMAGE_FLAG_DEV_UNSIGNED);
                memset(&diag, 0, sizeof(diag));
                err = ao->verify_release(ao->ctx, (lv_bytes_in){V, Vlen}, &im2, &sig, &vres, &diag);
                ck_err("verify.dev_image_rejected", err, &diag, LV_E_OUT_OF_SCOPE,
                       LV_REASON_OUT_OF_SCOPE, "release.dev_image");
            }
            /* release image lacks signature ref */
            {
                fill_image(&im2, ia2, names, arts, 2, hex, NULL, LV_IMAGE_FLAG_RELEASE_SIGNED);
                memset(&diag, 0, sizeof(diag));
                err = ao->verify_release(ao->ctx, (lv_bytes_in){V, Vlen}, &im2, &sig, &vres, &diag);
                ck_err("verify.signature_missing", err, &diag, LV_E_OUT_OF_SCOPE,
                       LV_REASON_OUT_OF_SCOPE, "release.signature_missing");
            }
            /* manifest not flagged reproducible */
            {
                m6bv_rm_view v0;
                uint8_t *V0;
                size_t V0len;
                build_manifest_view(&v0, arts, 2, 0u);
                V0len = v0.payload_len + 64u;
                V0 = (uint8_t *)malloc(V0len);
                (void)m6bv_rm_encode(&v0, V0, V0len);
                fill_image(&im2, ia2, names, arts, 2, hex, "sig://release-1",
                           LV_IMAGE_FLAG_RELEASE_SIGNED);
                /* manifest_root still references old content; not-reproducible should be
                   detected before/independently. Build matching root for clean case: */
                {
                    char hex0[80];
                    m6bv_hex(v0.content_digest.bytes, 32, hex0);
                    fill_image(&im2, ia2, names, arts, 2, hex0, "sig://release-1",
                               LV_IMAGE_FLAG_RELEASE_SIGNED);
                    fill_sig(&sg, &v0.content_digest, "sig://release-1", "ed25519", "release-key-1");
                }
                memset(&diag, 0, sizeof(diag));
                err = ao->verify_release(ao->ctx, (lv_bytes_in){V0, V0len}, &im2, &sg, &vres, &diag);
                ck_err("verify.not_reproducible_flag", err, &diag, LV_E_OUT_OF_SCOPE,
                       LV_REASON_OUT_OF_SCOPE, "release.not_reproducible");
                free(V0);
            }
            free(T);
        }

        /* ---------------- reproducibility ---------------- */
        {
            lv_build_attestation runs[2];
            lv_release_artifact barts[2][2];
            lv_release_artifact bats[2];
            lv_reproducibility_result rr;
            (void)bats;
            memset(runs, 0, sizeof(runs));
            memset(barts, 0, sizeof(barts));
            for (int k = 0; k < 2; k++) {
                for (int i = 0; i < 2; i++) {
                    barts[k][i].name = names[i];
                    barts[k][i].digest.algorithm = LVMPS_DIGEST_SHA256;
                    memcpy(barts[k][i].digest.bytes, arts[i].digest, 32);
                    barts[k][i].size = arts[i].size;
                }
                runs[k].struct_size = (uint32_t)sizeof(runs[k]);
                runs[k].mode = LV_BUILD_MODE_RELEASE;
                runs[k].flags = LV_BUILD_ATTESTATION_FLAG_CLEAN_TREE |
                                LV_BUILD_ATTESTATION_FLAG_PINNED_ENV |
                                LV_BUILD_ATTESTATION_FLAG_PINNED_TIME;
                runs[k].run_id = (uint64_t)(k + 1);
                runs[k].commit = view.commit;
                runs[k].recipe_ref = "build/recipe.sh";
                runs[k].recipe_digest.algorithm = LVMPS_DIGEST_SHA256;
                memcpy(runs[k].recipe_digest.bytes, view.recipe_digest, 32);
                runs[k].environment_digest.algorithm = LVMPS_DIGEST_SHA256;
                memcpy(runs[k].environment_digest.bytes, view.environment_digest, 32);
                runs[k].artifacts = barts[k];
                runs[k].artifact_count = 2;
            }
            memset(&rr, 0, sizeof(rr));
            memset(&diag, 0, sizeof(diag));
            err = ao->check_reproducible(ao->ctx, runs, 2, &rr, &diag);
            m6b_check(&g, "repro.ok",
                      err == LV_OK && rr.reproducible == 1 && rr.runs_compared == 2 &&
                      rr.artifact_count == 2 && rr.reason == LV_REASON_NONE &&
                      (rr.flags & LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE) == 0,
                      "err=%d reproducible=%u runs=%u flags=0x%x reason=%d", (int)err,
                      rr.reproducible, rr.runs_compared, rr.flags, (int)rr.reason);
            /* artifact digest mismatch */
            {
                lv_build_attestation bad[2];
                lv_release_artifact badarts[2][2];
                memcpy(bad, runs, sizeof(runs));
                memcpy(badarts, barts, sizeof(barts));
                bad[1].artifacts = badarts[1];
                badarts[1][1].digest.bytes[0] ^= 0xffu;
                memset(&rr, 0, sizeof(rr));
                memset(&diag, 0, sizeof(diag));
                err = ao->check_reproducible(ao->ctx, bad, 2, &rr, &diag);
                ck_err("repro.artifact_digest_mismatch", err, &diag, LV_E_OUT_OF_SCOPE,
                       LV_REASON_OUT_OF_SCOPE, "build.not_reproducible");
                m6b_check(&g, "repro.artifact_digest_mismatch.fields",
                          rr.reproducible == 0 &&
                          (rr.flags & LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE) != 0 &&
                          (rr.flags & LV_REPRO_RESULT_FLAG_DIGEST_MISMATCH) != 0 &&
                          rr.first_diff_kind == LV_REPRO_DIFF_DIGEST &&
                          rr.first_diff_index == 1u && rr.first_diff_artifact != NULL &&
                          strcmp(rr.first_diff_artifact, "r-b.bin") == 0,
                          "repro=%u flags=0x%x kind=%u idx=%u art=%s", rr.reproducible,
                          rr.flags, rr.first_diff_kind, rr.first_diff_index,
                          rr.first_diff_artifact ? rr.first_diff_artifact : "NULL");
            }
            /* input mismatch */
            {
                lv_build_attestation bad[2];
                memcpy(bad, runs, sizeof(runs));
                bad[1].commit = "ffffffffffffffffffffffffffffffffffffffff";
                memset(&rr, 0, sizeof(rr));
                memset(&diag, 0, sizeof(diag));
                err = ao->check_reproducible(ao->ctx, bad, 2, &rr, &diag);
                ck_err("repro.input_mismatch", err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "build.not_reproducible");
                m6b_check(&g, "repro.input_mismatch.fields",
                          rr.reproducible == 0 &&
                          (rr.flags & LV_REPRO_RESULT_FLAG_INPUT_MISMATCH) != 0 &&
                          rr.first_diff_kind == LV_REPRO_DIFF_INPUT,
                          "flags=0x%x kind=%u", rr.flags, rr.first_diff_kind);
            }
            /* insufficient runs and duplicate run ids */
            {
                lv_build_attestation one[1];
                memcpy(one, runs, sizeof(one));
                memset(&rr, 0, sizeof(rr));
                memset(&diag, 0, sizeof(diag));
                err = ao->check_reproducible(ao->ctx, one, 1, &rr, &diag);
                ck_err("repro.insufficient_runs", err, &diag, LV_E_NOT_READY,
                       LV_REASON_MISSING_COVERAGE, "build.runs_not_independent");
                lv_build_attestation dup[2];
                memcpy(dup, runs, sizeof(runs));
                dup[1].run_id = dup[0].run_id;
                memset(&rr, 0, sizeof(rr));
                memset(&diag, 0, sizeof(diag));
                err = ao->check_reproducible(ao->ctx, dup, 2, &rr, &diag);
                ck_err("repro.duplicate_run_id", err, &diag, LV_E_NOT_READY,
                       LV_REASON_MISSING_COVERAGE, "build.runs_not_independent");
            }
            /* dirty run */
            {
                lv_build_attestation dirty[2];
                memcpy(dirty, runs, sizeof(runs));
                dirty[1].flags &= ~LV_BUILD_ATTESTATION_FLAG_CLEAN_TREE;
                memset(&rr, 0, sizeof(rr));
                memset(&diag, 0, sizeof(diag));
                err = ao->check_reproducible(ao->ctx, dirty, 2, &rr, &diag);
                m6b_check(&g, "repro.dirty_run_rejected",
                          err != LV_OK && rr.reproducible == 0 &&
                          (rr.flags & LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE) != 0 &&
                          (strcmp(diag.detail ? diag.detail : "", "build.not_reproducible") == 0 ||
                           strcmp(diag.detail ? diag.detail : "", "build.runs_not_independent") == 0),
                          "err=%d detail=%s flags=0x%x", (int)err,
                          diag.detail ? diag.detail : "NULL", rr.flags);
            }

            /* ---------------- publish_release ---------------- */
            {
                lv_release_source srcs[2];
                lv_release_publish pub;
                lv_release_publish_result pres;
                memset(srcs, 0, sizeof(srcs));
                srcs[0].struct_size = (uint32_t)sizeof(srcs[0]);
                srcs[0].name = "r-a.bin";
                srcs[0].path = f1;
                srcs[1].struct_size = (uint32_t)sizeof(srcs[1]);
                srcs[1].name = "r-b.bin";
                srcs[1].path = f2;
                memset(&pub, 0, sizeof(pub));
                pub.struct_size = (uint32_t)sizeof(pub);
                pub.manifest = &lm;
                pub.image = &im;
                pub.builds = runs;
                pub.build_count = 2;
                pub.sources = srcs;
                pub.source_count = 2;
                pub.signature = &sig;
                pub.required_durability = LV_AT2_MULTI_FILE;
                memset(&pres, 0, sizeof(pres));
                memset(&diag, 0, sizeof(diag));
                err = ao->publish_release(ao->ctx, &pub, &pres, &diag);
                m6b_check(&g, "publish.ok",
                          err == LV_OK &&
                          (pres.flags & LV_RELEASE_PUBLISH_FLAG_UNVERIFIED_SIGNATURE) != 0 &&
                          (pres.flags & LV_RELEASE_PUBLISH_FLAG_REPRODUCIBLE) != 0 &&
                          pres.artifact_count == 2 &&
                          pres.artifacts_written + pres.artifacts_reused == 2 &&
                          m6bv_digest_eq(&pres.manifest.content_digest, &view.content_digest),
                          "err=%d flags=0x%x count=%u written=%u reused=%u", (int)err,
                          pres.flags, pres.artifact_count, pres.artifacts_written,
                          pres.artifacts_reused);
                /* verify after publish + idempotent republish */
                memset(&vres, 0, sizeof(vres));
                memset(&diag, 0, sizeof(diag));
                err = ao->verify_release(ao->ctx, (lv_bytes_in){V, Vlen}, &im, &sig, &vres, &diag);
                m6b_check(&g, "publish.verify_after", err == LV_OK &&
                          vres.signature_verified == 0 && vres.artifacts_verified == 2,
                          "err=%d sig_verified=%u artifacts=%u", (int)err,
                          vres.signature_verified, vres.artifacts_verified);
                memset(&pres, 0, sizeof(pres));
                memset(&diag, 0, sizeof(diag));
                err = ao->publish_release(ao->ctx, &pub, &pres, &diag);
                m6b_check(&g, "publish.idempotent",
                          err == LV_OK && pres.artifacts_written == 0 &&
                          pres.artifacts_reused == 2,
                          "err=%d written=%u reused=%u", (int)err,
                          pres.artifacts_written, pres.artifacts_reused);
            }
            /* negative publish on a separate empty artifact root: no manifest should appear */
            {
                lv_release_source srcs[2];
                lv_release_publish pub;
                lv_release_publish_result pres;
                lv_build_attestation bad[2];
                lv_release_verify_result vr2;
                memset(&diag, 0, sizeof(diag));
                err = lvmps_artifact_provider_open(rootB, 0u, &bo, &diag);
                m6b_check(&g, "publish.negprovider", err == LV_OK && bo != NULL, "open err=%d", (int)err);
                if (err == LV_OK) {
                    /* put nothing; publish with non-reproducible builds must fail and
                       leave no verifiable release */
                    {
                        lv_release_artifact badarts[2][2];
                        memcpy(bad, runs, sizeof(runs));
                        memcpy(badarts, barts, sizeof(barts));
                        bad[1].artifacts = badarts[1];
                        badarts[1][1].digest.bytes[0] ^= 0xffu;
                    }
                    memset(srcs, 0, sizeof(srcs));
                    srcs[0].struct_size = (uint32_t)sizeof(srcs[0]); srcs[0].name = "r-a.bin"; srcs[0].path = f1;
                    srcs[1].struct_size = (uint32_t)sizeof(srcs[1]); srcs[1].name = "r-b.bin"; srcs[1].path = f2;
                    memset(&pub, 0, sizeof(pub));
                    pub.struct_size = (uint32_t)sizeof(pub);
                    pub.manifest = &lm; pub.image = &im; pub.builds = bad; pub.build_count = 2;
                    pub.sources = srcs; pub.source_count = 2; pub.signature = &sig;
                    pub.required_durability = LV_AT2_MULTI_FILE;
                    memset(&pres, 0, sizeof(pres));
                    memset(&diag, 0, sizeof(diag));
                    err = bo->publish_release(bo->ctx, &pub, &pres, &diag);
                    {
                        int ok = err != LV_OK && diag.detail != NULL &&
                                 (strcmp(diag.detail, "build.not_reproducible") == 0 ||
                                  strcmp(diag.detail, "release.artifacts") == 0 ||
                                  strcmp(diag.detail, "release.not_reproducible") == 0);
                        char mbuf[420];
                        m6b_fmt_diag(&diag, err, mbuf, sizeof(mbuf));
                        m6b_check(&g, "publish.not_reproducible", ok,
                                  "got %s; want rejection (build.not_reproducible/release.artifacts)",
                                  mbuf);
                    }
                    memset(&vr2, 0, sizeof(vr2));
                    memset(&diag, 0, sizeof(diag));
                    err = bo->verify_release(bo->ctx, (lv_bytes_in){V, Vlen}, &im, &sig, &vr2, &diag);
                    m6b_check(&g, "publish.failed_no_release_claimed", err != LV_OK,
                              "verify must fail when manifest was never published (err=%d detail=%s)",
                              (int)err, diag.detail ? diag.detail : "?");
                    lvmps_artifact_provider_close(bo);
                    bo = NULL;
                }
            }
        }
        free(V);
    }

    lvmps_artifact_provider_close(ao);
    (void)m6b_scratch_rm(base);
    return m6b_finish(&g);
}
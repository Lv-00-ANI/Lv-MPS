/* M6b artifact/release unit test: canonical LVMPS-RM bytes vs an independent
 * encoder, encode/decode roundtrip, verify_release/publish_release, detached
 * signature reference (never verified), reproducibility comparison, tamper
 * detection and MANIFEST_UNKNOWN fault injection. */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/store.h>

#include "../../src/v111/internal/artifact/artifact_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern const lv_artifact_ops *lvmps_artifact_ops_v1(void);

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static char g_root[512];

static void put_file(const char *path, const void *data, size_t len)
{
    FILE *fp = fopen(path, "wb");
    CHECK(fp != NULL);
    if (len > 0u) {
        CHECK(fwrite(data, 1u, len, fp) == len);
    }
    fclose(fp);
}

static uint64_t fnv(const void *p, size_t n)
{
    return lvmps_fnv1a64(p, n);
}

static void w32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void w64(uint8_t *p, uint64_t v)
{
    w32(p, (uint32_t)v);
    w32(p + 4, (uint32_t)(v >> 32));
}

static size_t app_str(uint8_t *buf, size_t off, const char *s)
{
    size_t n = strlen(s);
    w32(buf + off, (uint32_t)n);
    off += 4u;
    memcpy(buf + off, s, n);
    return off + n;
}

/* Independent canonical encoder per the image.h layout (no implementation code). */
static size_t independent_manifest(uint8_t *out, const char *repo,
                                   const char *commit, uint32_t flags,
                                   const lv_digest *recipe,
                                   const lv_digest *env,
                                   const lv_release_artifact *arts,
                                   uint32_t count,
                                   const uint32_t versions[6],
                                   lv_digest *out_digest)
{
    uint8_t payload[4096];
    size_t plen = 0u;
    uint32_t i;
    uint64_t h;

    memset(out, 0, 4096u);
    plen = app_str(payload, plen, repo);
    plen = app_str(payload, plen, commit);
    for (i = 0u; i < 6u; ++i) {
        w32(payload + plen, versions[i]);
        plen += 4u;
    }
    memset(payload + plen, 0, 40u);
    w32(payload + plen, LVMPS_DIGEST_SHA256);
    memcpy(payload + plen + 8u, recipe->bytes, 32u);
    plen += 40u;
    memset(payload + plen, 0, 40u);
    w32(payload + plen, LVMPS_DIGEST_SHA256);
    memcpy(payload + plen + 8u, env->bytes, 32u);
    plen += 40u;
    w32(payload + plen, count);
    plen += 4u;
    for (i = 0u; i < count; ++i) {
        plen = app_str(payload, plen, arts[i].name);
        memset(payload + plen, 0, 40u);
        w32(payload + plen, LVMPS_DIGEST_SHA256);
        memcpy(payload + plen + 8u, arts[i].digest.bytes, 32u);
        plen += 40u;
        w64(payload + plen, arts[i].size);
        plen += 8u;
    }
    memcpy(out, "LVMPS-RM", 8u);
    w32(out + 8, LVMPS_RELEASE_MANIFEST_FORMAT_V1);
    w32(out + 12, LVMPS_RELEASE_MANIFEST_SCHEMA_V1);
    w32(out + 16, flags);
    w32(out + 20, count);
    w64(out + 24, (uint64_t)plen);
    w64(out + 32, fnv(payload, plen));
    h = 14695981039346656037ull;
    {
        size_t k;
        for (k = 0u; k < 56u; ++k) {
            h ^= out[k];
            h *= 1099511628211ull;
        }
        for (k = 0u; k < plen; ++k) {
            h ^= payload[k];
            h *= 1099511628211ull;
        }
    }
    w64(out + 56, h);
    memcpy(out + 64, payload, plen);
    out_digest->algorithm = LVMPS_DIGEST_SHA256;
    out_digest->reserved = 0u;
    lvmps_sha256(out, 64u + plen, out_digest->bytes);
    return 64u + plen;
}

static void make_digest(lv_digest *d, const char *text)
{
    memset(d, 0, sizeof(*d));
    d->algorithm = LVMPS_DIGEST_SHA256;
    lvmps_sha256(text, strlen(text), d->bytes);
}

int main(void)
{
    const lv_artifact_ops *tmpl = lvmps_artifact_ops_v1();
    lv_artifact_ops *ops = NULL;
    lv_diag diag;
    char src_a[640];
    char src_b[640];
    char src_c[640];
    const char *data_a = "artifact A payload";
    const char *data_b = "artifact B payload longer";
    const char *data_c = "artifact C payload";
    lv_digest da;
    lv_digest db;
    lv_digest dc;
    lv_digest recipe;
    lv_digest envd;
    lv_artifact_put ap;
    lv_artifact_record rec;
    lv_release_artifact arts[2];
    lv_release_artifact arts_sorted[2];
    lv_release_manifest manifest;
    lv_program_image image;
    lv_signature_ref sig;
    lv_artifact image_arts[2];
    lv_build_attestation runs[2];
    lv_release_source sources[2];
    lv_release_publish pub;
    lv_release_publish_result pres;
    lv_release_verify_result vres;
    lv_reproducibility_result repro;
    uint8_t mbytes[4096];
    uint8_t indep[4096];
    lv_digest indep_digest;
    uint8_t encbuf[4096];
    lv_bytes_out enc;
    lv_release_manifest_info minfo;
    uint32_t versions[6];
    size_t mlen;
    size_t ilen;
    char hex[65];
    char path[800];

    snprintf(g_root, sizeof(g_root), "/var/tmp/lvmps-m6b-art-XXXXXX");
    CHECK(mkdtemp(g_root) != NULL);
    snprintf(src_a, sizeof(src_a), "%s/src-a.bin", g_root);
    snprintf(src_b, sizeof(src_b), "%s/src-b.bin", g_root);
    snprintf(src_c, sizeof(src_c), "%s/src-c.bin", g_root);
    put_file(src_a, data_a, strlen(data_a));
    put_file(src_b, data_b, strlen(data_b));
    put_file(src_c, data_c, strlen(data_c));
    make_digest(&da, data_a);
    make_digest(&db, data_b);
    make_digest(&dc, data_c);
    make_digest(&recipe, "recipe bytes");
    make_digest(&envd, "environment declaration");
    versions[0] = LVMPS_IMAGE_FORMAT_VERSION;
    versions[1] = LVMPS_ABI_CURRENT >> 16;
    versions[2] = LVMPS_ABI_CURRENT & 0xffffu;
    versions[3] = 0u;
    versions[4] = LVMPS_CODEC_VERSION;
    versions[5] = LVMPS_TYPE_SCHEMA_VERSION;

    CHECK(tmpl != NULL && tmpl->api_version == LVMPS_ARTIFACT_API_VERSION);
    CHECK(lvmps_artifact_provider_open(NULL, 0u, &ops, &diag) == LV_E_INTERNAL);
    CHECK(lvmps_artifact_provider_open(g_root, 1u, &ops, &diag) == LV_E_INTERNAL);
    CHECK(lvmps_artifact_provider_open(g_root, 0u, &ops, &diag) == LV_OK);
    CHECK(ops != NULL && ops->ctx != NULL);

    /* ---------------- dev / release artifact put, verify, locate ---------------- */
    memset(&ap, 0, sizeof(ap));
    ap.struct_size = sizeof(ap);
    ap.zone = LV_ARTIFACT_ZONE_DEV_LOCAL;
    ap.kind = LV_ARTIFACT_KIND_BINARY;
    ap.name = "dev/app.bin";
    ap.source_path = src_a;
    ap.required_durability = LV_AT0_CONTEXT;
    memset(&rec, 0, sizeof(rec));
    CHECK(ops->put(ops->ctx, &ap, &rec, &diag) == LV_OK);
    CHECK(rec.zone == LV_ARTIFACT_ZONE_DEV_LOCAL);
    CHECK((rec.flags & LV_ARTIFACT_RECORD_FLAG_DEV_UNSIGNED) != 0u);
    CHECK(rec.persisted == 1u && rec.durability == LV_AT1_ATOMIC_REPLACE);
    CHECK(rec.size == strlen(data_a) && memcmp(rec.digest.bytes, da.bytes, 32u) == 0);
    /* idempotent dev put */
    CHECK(ops->put(ops->ctx, &ap, &rec, &diag) == LV_OK);
    /* same name different content -> conflict */
    {
        lv_artifact_put c = ap;
        c.source_path = src_b;
        c.data.ptr = NULL;
        c.data.len = 0u;
        CHECK(ops->put(ops->ctx, &c, &rec, &diag) == LV_E_TYPE_MISMATCH &&
              diag.reason == LV_REASON_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_CONFLICT) == 0);
    }
    /* verify dev */
    {
        lv_artifact_verify_request vr;
        lv_artifact_verify_result vres2;
        memset(&vr, 0, sizeof(vr));
        vr.struct_size = sizeof(vr);
        vr.zone = LV_ARTIFACT_ZONE_DEV_LOCAL;
        vr.name = "dev/app.bin";
        vr.expected_digest = da;
        vr.expected_size = strlen(data_a);
        memset(&vres2, 0, sizeof(vres2));
        CHECK(ops->verify(ops->ctx, &vr, &vres2, &diag) == LV_OK);
        CHECK(vres2.matched == 1u && vres2.actual_size == strlen(data_a));
        vr.expected_digest = db;
        CHECK(ops->verify(ops->ctx, &vr, &vres2, &diag) == LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_DIGEST) == 0 &&
              vres2.matched == 0u);
        vr.expected_digest = da;
        vr.expected_size = 1u;
        CHECK(ops->verify(ops->ctx, &vr, &vres2, &diag) == LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_SIZE) == 0);
        vr.expected_size = 0u;
        vr.name = "missing.bin";
        CHECK(ops->verify(ops->ctx, &vr, &vres2, &diag) == LV_E_STALE_HANDLE &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_MISSING) == 0);
    }
    /* locate dev (name + digest) */
    {
        lv_artifact_locate_request lr;
        lv_artifact_record lrec;
        lv_bytes_out bout;
        uint8_t pbuf[1024];
        memset(&lr, 0, sizeof(lr));
        lr.struct_size = sizeof(lr);
        lr.zone = LV_ARTIFACT_ZONE_DEV_LOCAL;
        lr.name = "dev/app.bin";
        lr.digest = da;
        memset(&bout, 0, sizeof(bout));
        bout.buf = pbuf;
        bout.cap = 5u;
        memset(&lrec, 0, sizeof(lrec));
        CHECK(ops->locate(ops->ctx, &lr, &bout, &lrec, &diag) == LV_E_ARENA_FULL &&
              bout.len > 5u && strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_PATH_SIZE) == 0);
        bout.buf = pbuf;
        bout.cap = sizeof(pbuf);
        CHECK(ops->locate(ops->ctx, &lr, &bout, &lrec, &diag) == LV_OK);
        CHECK(bout.len > 4u && memcmp(pbuf + bout.len - 4u, ".bin", 4u) == 0);
        lr.digest = db;
        CHECK(ops->locate(ops->ctx, &lr, &bout, &lrec, &diag) == LV_E_TYPE_MISMATCH);
    }

    /* release put: content-addressed immutable object + name index */
    memset(&ap, 0, sizeof(ap));
    ap.struct_size = sizeof(ap);
    ap.zone = LV_ARTIFACT_ZONE_RELEASE;
    ap.kind = LV_ARTIFACT_KIND_BINARY;
    ap.name = "r-a.bin";
    ap.source_path = src_a;
    ap.required_durability = LV_AT1_ATOMIC_REPLACE;
    CHECK(ops->put(ops->ctx, &ap, &rec, &diag) == LV_OK);
    CHECK((rec.flags & LV_ARTIFACT_RECORD_FLAG_RELEASE) != 0u &&
          rec.persisted == 1u);
    ap.name = "r-b.bin";
    ap.source_path = src_b;
    CHECK(ops->put(ops->ctx, &ap, &rec, &diag) == LV_OK);
    /* release AT0 request rejected */
    ap.name = "r-c.bin";
    ap.source_path = src_c;
    ap.required_durability = LV_AT0_CONTEXT;
    CHECK(ops->put(ops->ctx, &ap, &rec, &diag) == LV_E_OUT_OF_SCOPE &&
          strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_STORE_DURABILITY) == 0);
    /* idempotent release put */
    ap.required_durability = LV_AT1_ATOMIC_REPLACE;
    ap.name = "r-a.bin";
    ap.source_path = src_a;
    CHECK(ops->put(ops->ctx, &ap, &rec, &diag) == LV_OK);

    /* verify_image_artifacts: dev image and release image */
    {
        lv_artifact ia[2];
        lv_program_image img;
        lv_image_artifact_result ires;
        ia[0].name = "dev/app.bin";
        ia[0].digest = da;
        memset(&img, 0, sizeof(img));
        img.repo = "repo";
        img.commit = "0123456789abcdef0123456789abcdef01234567";
        img.image_format = LVMPS_IMAGE_FORMAT_VERSION;
        img.abi_major = versions[1];
        img.abi_minor = versions[2];
        img.abi_patch = 0u;
        img.codec_version = LVMPS_CODEC_VERSION;
        img.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
        img.artifacts = ia;
        img.artifact_count = 1u;
        img.flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
        memset(&ires, 0, sizeof(ires));
        CHECK(ops->verify_image_artifacts(ops->ctx, &img, &ires, &diag) == LV_OK);
        CHECK((ires.flags & LV_IMAGE_ARTIFACT_RESULT_FLAG_VERIFIED) != 0u &&
              ires.matched == 1u && ires.artifact_count == 1u);
        /* tamper dev artifact -> digest mismatch */
        {
            char dev_path[700];
            snprintf(dev_path, sizeof(dev_path), "%s/dev/dev/app.bin", g_root);
            put_file(dev_path, "tampered", 8u);
            CHECK(ops->verify_image_artifacts(ops->ctx, &img, &ires, &diag) ==
                  LV_E_TYPE_MISMATCH && ires.mismatched == 1u &&
                  strcmp(ires.first_failure_name, "dev/app.bin") == 0);
        }
        /* release image */
        ia[0].name = "r-a.bin";
        ia[0].digest = da;
        ia[1].name = "r-b.bin";
        ia[1].digest = db;
        img.artifacts = ia;
        img.artifact_count = 2u;
        img.flags = LV_IMAGE_FLAG_RELEASE_SIGNED;
        img.signature_ref = "release/artifacts.sig";
        img.manifest_root = "deadbeef";
        memset(&ires, 0, sizeof(ires));
        CHECK(ops->verify_image_artifacts(ops->ctx, &img, &ires, &diag) == LV_OK);
        CHECK(ires.matched == 2u);
        /* missing artifact */
        ia[1].digest = dc;
        ia[1].name = "r-c.bin";
        memset(&ires, 0, sizeof(ires));
        CHECK(ops->verify_image_artifacts(ops->ctx, &img, &ires, &diag) ==
              LV_E_STALE_HANDLE && ires.missing == 1u &&
              strcmp(ires.first_failure_name, "r-c.bin") == 0);
        /* both flags set -> zone inconsistency */
        img.flags = LV_IMAGE_FLAG_RELEASE_SIGNED | LV_IMAGE_FLAG_DEV_UNSIGNED;
        CHECK(ops->verify_image_artifacts(ops->ctx, &img, &ires, &diag) ==
              LV_E_OUT_OF_SCOPE && strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_ZONE) == 0);
    }

    /* ---------------- canonical manifest: encode vs independent ---------------- */
    memset(arts, 0, sizeof(arts));
    arts[0].name = "r-b.bin"; /* deliberately unsorted */
    arts[0].digest = db;
    arts[0].size = strlen(data_b);
    arts[1].name = "r-a.bin";
    arts[1].digest = da;
    arts[1].size = strlen(data_a);
    arts_sorted[0] = arts[1];
    arts_sorted[1] = arts[0];
    memset(&manifest, 0, sizeof(manifest));
    manifest.struct_size = sizeof(manifest);
    manifest.format = LVMPS_RELEASE_MANIFEST_FORMAT_V1;
    manifest.schema = LVMPS_RELEASE_MANIFEST_SCHEMA_V1;
    manifest.flags = LV_RELEASE_MANIFEST_FLAG_REPRODUCIBLE;
    manifest.repo = "repo";
    manifest.commit = "0123456789abcdef0123456789abcdef01234567";
    manifest.image_format = versions[0];
    manifest.abi_major = versions[1];
    manifest.abi_minor = versions[2];
    manifest.abi_patch = versions[3];
    manifest.codec_version = versions[4];
    manifest.type_schema_version = versions[5];
    manifest.recipe_digest = recipe;
    manifest.environment_digest = envd;
    manifest.artifacts = arts;
    manifest.artifact_count = 2u;
    memset(&minfo, 0, sizeof(minfo));
    memset(&enc, 0, sizeof(enc));
    CHECK(ops->encode_release_manifest(ops->ctx, &manifest, &enc, &minfo, &diag) ==
          LV_E_ARENA_FULL && enc.len > 64u);
    enc.buf = encbuf;
    enc.cap = sizeof(encbuf);
    enc.len = 0u;
    memset(&minfo, 0, sizeof(minfo));
    CHECK(ops->encode_release_manifest(ops->ctx, &manifest, &enc, &minfo, &diag) ==
          LV_OK);
    mlen = enc.len;
    ilen = independent_manifest(indep, "repo", manifest.commit,
                                LV_RELEASE_MANIFEST_FLAG_REPRODUCIBLE, &recipe,
                                &envd, arts_sorted, 2u, versions, &indep_digest);
    CHECK(mlen == ilen && memcmp(encbuf, indep, mlen) == 0);
    CHECK(minfo.artifact_count == 2u && minfo.payload_len == ilen - 64u);
    CHECK(minfo.content_digest.algorithm == LVMPS_DIGEST_SHA256);
    CHECK(memcmp(minfo.content_digest.bytes, indep_digest.bytes, 32u) == 0);
    /* payload_hash and manifest_hash in the header match the independent model */
    CHECK(memcmp(encbuf + 32, indep + 32, 8u) == 0);
    CHECK(memcmp(encbuf + 56, indep + 56, 8u) == 0);

    /* image + signature for the manifest */
    {
        lv_artifact ia[2];
        ia[0].name = "r-a.bin";
        ia[0].digest = da;
        ia[1].name = "r-b.bin";
        ia[1].digest = db;
        memset(&image, 0, sizeof(image));
        image.repo = "repo";
        image.commit = manifest.commit;
        image.image_format = versions[0];
        image.abi_major = versions[1];
        image.abi_minor = versions[2];
        image.abi_patch = versions[3];
        image.codec_version = versions[4];
        image.type_schema_version = versions[5];
        image.artifacts = image_arts;
        image.artifact_count = 2u;
        image_arts[0] = ia[0];
        image_arts[1] = ia[1];
        lvmps_artifact_hex(minfo.content_digest.bytes, hex);
        image.manifest_root = hex;
        image.compat_manifest = "compat.json";
        image.signature_ref = "release/artifacts.sig";
        image.flags = LV_IMAGE_FLAG_RELEASE_SIGNED;
        memset(&sig, 0, sizeof(sig));
        sig.struct_size = sizeof(sig);
        sig.format = LVMPS_SIGNATURE_REF_FORMAT_V1;
        sig.flags = LV_SIGNATURE_REF_FLAG_DETACHED;
        sig.scheme = "opaque-scheme";
        sig.key_ref = "opaque-key-ref";
        sig.locator = "release/artifacts.sig";
        sig.signed_digest = minfo.content_digest;
    }

    /* verifier-style independent bytes are accepted by verify_release */
    {
        uint8_t sigfile[16] = "not-a-signature";
        (void)sigfile;
        memset(&vres, 0, sizeof(vres));
        CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){indep, ilen}, &image,
                                  &sig, &vres, &diag) == LV_OK);
        CHECK(vres.signature_verified == 0u);
        CHECK((vres.flags & LV_RELEASE_VERIFY_FLAG_UNVERIFIED_SIGNATURE) != 0u);
        CHECK((vres.flags & LV_RELEASE_VERIFY_FLAG_REPRODUCIBLE_CLAIMED) != 0u);
        CHECK(vres.signature_ref_consistent == 1u);
        CHECK(vres.artifact_count == 2u && vres.artifacts_verified == 2u);
        CHECK(memcmp(vres.manifest.content_digest.bytes,
                     minfo.content_digest.bytes, 32u) == 0);
    }

    /* ---------------- reproducibility ---------------- */
    memset(&repro, 0, sizeof(repro));
    CHECK(ops->check_reproducible(ops->ctx, runs, 0u, &repro, &diag) ==
          LV_E_NOT_READY && strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_BUILD_RUNS) == 0);
    memset(runs, 0, sizeof(runs));
    for (int r = 0; r < 2; ++r) {
        runs[r].struct_size = sizeof(runs[r]);
        runs[r].mode = LV_BUILD_MODE_RELEASE;
        runs[r].flags = LV_BUILD_ATTESTATION_FLAG_CLEAN_TREE |
                        LV_BUILD_ATTESTATION_FLAG_PINNED_ENV |
                        LV_BUILD_ATTESTATION_FLAG_PINNED_TIME;
        runs[r].run_id = (uint64_t)(r + 1);
        runs[r].commit = manifest.commit;
        runs[r].recipe_ref = "recipe.txt";
        runs[r].recipe_digest = recipe;
        runs[r].environment_digest = envd;
        runs[r].artifacts = arts_sorted;
        runs[r].artifact_count = 2u;
    }
    memset(&repro, 0, sizeof(repro));
    CHECK(ops->check_reproducible(ops->ctx, runs, 2u, &repro, &diag) == LV_OK);
    CHECK(repro.reproducible == 1u && repro.runs_compared == 2u &&
          repro.artifact_count == 2u && repro.first_diff_kind == LV_REPRO_DIFF_NONE);
    {
        lv_build_attestation bad[2];
        bad[0] = runs[0];
        bad[1] = runs[1];
        bad[1].run_id = runs[0].run_id;
        CHECK(ops->check_reproducible(ops->ctx, bad, 2u, &repro, &diag) ==
              LV_E_NOT_READY && repro.reproducible == 0u &&
              (repro.flags & LV_REPRO_RESULT_FLAG_RUNS_NOT_INDEPENDENT) != 0u);
        bad[1] = runs[1];
        bad[1].artifacts = arts_sorted;
        {
            lv_release_artifact flipped[2];
            flipped[0] = arts_sorted[0];
            flipped[1] = arts_sorted[1];
            flipped[1].digest = dc;
            bad[1].artifacts = flipped;
            CHECK(ops->check_reproducible(ops->ctx, bad, 2u, &repro, &diag) ==
                  LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
                  strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_BUILD_NOT_REPRODUCIBLE) == 0 &&
                  repro.first_diff_kind == LV_REPRO_DIFF_DIGEST &&
                  repro.first_diff_artifact != NULL);
            bad[1].artifacts = arts_sorted;
        }
        bad[1] = runs[1];
        bad[1].mode = LV_BUILD_MODE_DEV;
        CHECK(ops->check_reproducible(ops->ctx, bad, 2u, &repro, &diag) ==
              LV_E_OUT_OF_SCOPE &&
              (repro.flags & LV_REPRO_RESULT_FLAG_INPUT_MISMATCH) != 0u);
        bad[1] = runs[1];
        bad[1].flags = LV_BUILD_ATTESTATION_FLAG_CLEAN_TREE;
        CHECK(ops->check_reproducible(ops->ctx, bad, 2u, &repro, &diag) ==
              LV_E_OUT_OF_SCOPE);
    }

    /* ---------------- negative release checks (verify_release) ---------------- */
    {
        lv_signature_ref s2 = sig;
        lv_program_image i2 = image;
        lv_release_verify_result vr2;
        /* tampered manifest byte -> hash/malformed rejection */
        uint8_t badm[4096];
        memcpy(badm, indep, ilen);
        badm[ilen - 1u] ^= 0x01u;
        CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){badm, ilen}, &image,
                                  &sig, &vr2, &diag) == LV_E_TYPE_MISMATCH);
        /* wrong signature locator */
        s2.locator = "other.sig";
        CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){indep, ilen}, &image,
                                  &s2, &vr2, &diag) == LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE_REF) == 0);
        /* signed digest mismatch */
        s2 = sig;
        s2.signed_digest = db;
        CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){indep, ilen}, &image,
                                  &s2, &vr2, &diag) == LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE) == 0);
        /* image manifest_root mismatch */
        i2 = image;
        i2.manifest_root = "0000000000000000000000000000000000000000000000000000000000000000";
        CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){indep, ilen}, &i2,
                                  &sig, &vr2, &diag) == LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_RELEASE_MANIFEST_REF) == 0);
        /* dev image is not a release */
        i2 = image;
        i2.flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
        i2.signature_ref = NULL;
        CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){indep, ilen}, &i2,
                                  &sig, &vr2, &diag) == LV_E_OUT_OF_SCOPE &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_RELEASE_DEV_IMAGE) == 0);
        /* manifest not flagged reproducible */
        {
            lv_release_manifest m2 = manifest;
            m2.flags = 0u;
            lv_bytes_out e2;
            uint8_t b2[4096];
            m2.artifacts = arts_sorted;
            e2.buf = b2;
            e2.cap = sizeof(b2);
            e2.len = 0u;
            CHECK(ops->encode_release_manifest(ops->ctx, &m2, &e2, NULL, &diag) ==
                  LV_OK);
            CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){b2, e2.len}, &image,
                                      &sig, &vr2, &diag) == LV_E_OUT_OF_SCOPE &&
                  strcmp(diag.detail,
                         LVMPS_ARTIFACT_DETAIL_RELEASE_NOT_REPRODUCIBLE) == 0);
        }
        /* signature is never verified: an unverifiable/absent signature file is
         * still accepted because only the detached reference is checked. */
        s2 = sig;
        s2.scheme = "unknown-scheme";
        s2.key_ref = "unknown-key";
        s2.locator = image.signature_ref;
        s2.signed_digest = minfo.content_digest;
        CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){indep, ilen}, &image,
                                  &s2, &vr2, &diag) == LV_OK &&
              vr2.signature_verified == 0u);
    }

    /* ---------------- publish_release + MANIFEST_UNKNOWN injection ---------------- */
    memset(sources, 0, sizeof(sources));
    sources[0].struct_size = sizeof(sources[0]);
    sources[0].name = "r-a.bin";
    sources[0].path = src_a;
    sources[1].struct_size = sizeof(sources[1]);
    sources[1].name = "r-b.bin";
    sources[1].path = src_b;
    memset(&pub, 0, sizeof(pub));
    pub.struct_size = sizeof(pub);
    pub.manifest = &manifest;
    pub.image = &image;
    pub.builds = runs;
    pub.build_count = 2u;
    pub.sources = sources;
    pub.source_count = 2u;
    pub.signature = &sig;
    pub.required_durability = LV_AT2_MULTI_FILE;
    /* durability requirements */
    {
        lv_release_publish p2 = pub;
        p2.required_durability = LV_AT1_ATOMIC_REPLACE;
        CHECK(ops->publish_release(ops->ctx, &p2, &pres, &diag) ==
              LV_E_OUT_OF_SCOPE &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_STORE_DURABILITY) == 0);
    }
    /* non-reproducible builds -> refused */
    {
        lv_build_attestation bad[2];
        lv_release_publish p2 = pub;
        bad[0] = runs[0];
        bad[1] = runs[1];
        bad[1].run_id = runs[0].run_id;
        p2.builds = bad;
        CHECK(ops->publish_release(ops->ctx, &p2, &pres, &diag) ==
              LV_E_NOT_READY &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_BUILD_RUNS) == 0);
    }
    /* Fault injection: pre-publish objects/names through put, then fail the
     * directory sync after the manifest is written -> MANIFEST_UNKNOWN. */
    {
        lv_artifact_ops *fault_ops = NULL;
        lv_artifact_record frec;
        /* put with the normal provider to create objects/names cleanly */
        CHECK(ops->put(ops->ctx, &ap, &frec, &diag) == LV_OK);
        ap.name = "r-b.bin";
        ap.source_path = src_b;
        CHECK(ops->put(ops->ctx, &ap, &frec, &diag) == LV_OK);
        setenv("LVMPS_ARTIFACT_FAULT", "fsync_dir_fail", 1);
        CHECK(lvmps_artifact_provider_open(g_root, 0u, &fault_ops, &diag) == LV_OK);
        unsetenv("LVMPS_ARTIFACT_FAULT");
        memset(&pres, 0, sizeof(pres));
        CHECK(fault_ops->publish_release(fault_ops->ctx, &pub, &pres, &diag) ==
              LV_E_NOT_READY && diag.reason == LV_REASON_UNKNOWN_OUTCOME &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_STORE_SYNC_UNKNOWN) == 0);
        CHECK((pres.flags & LV_RELEASE_PUBLISH_FLAG_MANIFEST_UNKNOWN) != 0u);
        CHECK(pres.artifacts_written == 0u && pres.artifacts_reused == 2u);
        lvmps_artifact_provider_close(fault_ops);
    }
    /* Normal publish: idempotent retry reuses the existing manifest/objects. */
    memset(&pres, 0, sizeof(pres));
    CHECK(ops->publish_release(ops->ctx, &pub, &pres, &diag) == LV_OK);
    CHECK((pres.flags & LV_RELEASE_PUBLISH_FLAG_UNVERIFIED_SIGNATURE) != 0u);
    CHECK((pres.flags & LV_RELEASE_PUBLISH_FLAG_REPRODUCIBLE) != 0u);
    CHECK((pres.flags & LV_RELEASE_PUBLISH_FLAG_MANIFEST_UNKNOWN) == 0u);
    CHECK(pres.artifact_count == 2u && pres.artifacts_reused == 2u);
    CHECK(memcmp(pres.manifest.content_digest.bytes,
                 minfo.content_digest.bytes, 32u) == 0);
    {
        char mpath[800];
        struct stat mst;
        lvmps_artifact_hex(minfo.content_digest.bytes, hex);
        snprintf(mpath, sizeof(mpath), "%s/release/manifests/%s.rm", g_root, hex);
        CHECK(stat(mpath, &mst) == 0 && (size_t)mst.st_size == mlen);
    }
    /* verify the published release */
    memset(&vres, 0, sizeof(vres));
    CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){indep, ilen}, &image,
                              &sig, &vres, &diag) == LV_OK);
    CHECK(vres.signature_verified == 0u && vres.artifacts_verified == 2u);
    /* tampered release object -> artifact.digest */
    {
        char opath[800];
        char ah[65];
        lvmps_artifact_hex(da.bytes, ah);
        snprintf(opath, sizeof(opath), "%s/release/objects/%s", g_root, ah);
        put_file(opath, "tampered!", 9u);
        memset(&vres, 0, sizeof(vres));
        CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){indep, ilen}, &image,
                                  &sig, &vres, &diag) == LV_E_TYPE_MISMATCH &&
              vres.signature_verified == 0u);
        put_file(opath, data_a, strlen(data_a));
    }
    /* missing release name index -> artifact.missing */
    {
        char npath[800];
        snprintf(npath, sizeof(npath), "%s/release/names/r-a.bin", g_root);
        CHECK(unlink(npath) == 0);
        memset(&vres, 0, sizeof(vres));
        CHECK(ops->verify_release(ops->ctx, (lv_bytes_in){indep, ilen}, &image,
                                  &sig, &vres, &diag) == LV_E_STALE_HANDLE &&
              strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_MISSING) == 0);
    }

    lvmps_artifact_provider_close(ops);
    lvmps_artifact_provider_close(NULL); /* NULL is a no-op */
    {
        char cmd[700];
        snprintf(cmd, sizeof(cmd), "rm -rf %s", g_root);
        if (system(cmd) != 0) {
            fprintf(stderr, "warning: cleanup failed\n");
        }
    }
    (void)path;
    (void)mbytes;
    (void)arts_sorted;
    (void)dc;
    printf("M6B ARTIFACT RELEASE: PASS\n");
    return 0;
}

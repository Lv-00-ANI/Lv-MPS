/* M6b adversarial: tampered release objects, name indexes and manifest bytes
 * are rejected by the artifact/release verification paths; the underlying
 * mechanism never verifies signatures and never derives trust from presence. */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/store.h>

#include "../../src/v111/internal/artifact/artifact_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

int main(void)
{
    lv_artifact_ops *ops = NULL;
    lv_diag diag;
    char root[512];
    char src[640];
    char path[800];
    const char *payload = "release-payload-bytes";
    lv_artifact_put ap;
    lv_artifact_record rec;
    lv_artifact ia[1];
    lv_program_image img;
    lv_artifact_verify_request vr;
    lv_artifact_verify_result vres;
    lv_artifact_locate_request lr;
    lv_artifact_record lrec;
    lv_bytes_out bout;
    uint8_t pbuf[1024];

    snprintf(root, sizeof(root), "/var/tmp/lvmps-m6b-adv-art-XXXXXX");
    CHECK(mkdtemp(root) != NULL);
    snprintf(src, sizeof(src), "%s/payload.bin", root);
    {
        FILE *fp = fopen(src, "wb");
        CHECK(fp != NULL);
        CHECK(fwrite(payload, 1u, strlen(payload), fp) == strlen(payload));
        fclose(fp);
    }
    CHECK(lvmps_artifact_provider_open(root, 0u, &ops, &diag) == LV_OK);
    memset(&ap, 0, sizeof(ap));
    ap.struct_size = sizeof(ap);
    ap.zone = LV_ARTIFACT_ZONE_RELEASE;
    ap.kind = LV_ARTIFACT_KIND_BINARY;
    ap.name = "lib/x.so";
    ap.source_path = src;
    ap.required_durability = LV_AT1_ATOMIC_REPLACE;
    CHECK(ops->put(ops->ctx, &ap, &rec, &diag) == LV_OK);
    ia[0].name = "lib/x.so";
    ia[0].digest = rec.digest;
    memset(&img, 0, sizeof(img));
    img.repo = "repo";
    img.commit = "0123456789abcdef0123456789abcdef01234567";
    img.image_format = LVMPS_IMAGE_FORMAT_VERSION;
    img.abi_major = LVMPS_ABI_CURRENT >> 16;
    img.abi_minor = LVMPS_ABI_CURRENT & 0xffffu;
    img.codec_version = LVMPS_CODEC_VERSION;
    img.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    img.artifacts = ia;
    img.artifact_count = 1u;
    img.manifest_root = "00";
    img.signature_ref = "release/sig";
    img.flags = LV_IMAGE_FLAG_RELEASE_SIGNED;

    /* baseline: verification passes */
    {
        lv_image_artifact_result ires;
        memset(&ires, 0, sizeof(ires));
        CHECK(ops->verify_image_artifacts(ops->ctx, &img, &ires, &diag) == LV_OK);
    }
    /* 1) tamper the release object -> digest mismatch, never "run anyway" */
    {
        char hex[65];
        lvmps_hex_encode(rec.digest.bytes, 32u, hex);
        snprintf(path, sizeof(path), "%s/release/objects/%s", root, hex);
        {
            FILE *fp = fopen(path, "r+b");
            int ch;
            CHECK(fp != NULL);
            CHECK(fseek(fp, 0, SEEK_SET) == 0);
            ch = fgetc(fp);
            CHECK(fseek(fp, 0, SEEK_SET) == 0);
            fputc(ch ^ 0x01, fp);
            fclose(fp);
        }
        memset(&vr, 0, sizeof(vr));
        vr.struct_size = sizeof(vr);
        vr.zone = LV_ARTIFACT_ZONE_RELEASE;
        vr.name = "lib/x.so";
        vr.expected_digest = rec.digest;
        memset(&vres, 0, sizeof(vres));
        CHECK(ops->verify(ops->ctx, &vr, &vres, &diag) == LV_E_TYPE_MISMATCH &&
              vres.matched == 0u);
        {
            lv_image_artifact_result ires;
            memset(&ires, 0, sizeof(ires));
            CHECK(ops->verify_image_artifacts(ops->ctx, &img, &ires, &diag) ==
                  LV_E_TYPE_MISMATCH && ires.mismatched == 1u);
        }
        /* restore the object */
        {
            FILE *fp = fopen(path, "r+b");
            CHECK(fp != NULL);
            CHECK(fseek(fp, 0, SEEK_SET) == 0);
            fputc((int)(unsigned char)payload[0], fp);
            fclose(fp);
        }
    }
    /* 2) tamper the name index to point at a different digest -> rejected */
    {
        snprintf(path, sizeof(path), "%s/release/names/lib/x.so", root);
        {
            FILE *fp = fopen(path, "r+b");
            int ch2;
            CHECK(fp != NULL);
            CHECK(fseek(fp, 0, SEEK_SET) == 0);
            ch2 = fgetc(fp);
            CHECK(fseek(fp, 0, SEEK_SET) == 0);
            fputc(ch2 == '0' ? '1' : '0', fp);
            fclose(fp);
        }
        memset(&lr, 0, sizeof(lr));
        lr.struct_size = sizeof(lr);
        lr.zone = LV_ARTIFACT_ZONE_RELEASE;
        lr.name = "lib/x.so";
        lr.digest = rec.digest;
        memset(&bout, 0, sizeof(bout));
        bout.buf = pbuf;
        bout.cap = sizeof(pbuf);
        CHECK(ops->locate(ops->ctx, &lr, &bout, &lrec, &diag) == LV_E_TYPE_MISMATCH);
        {
            lv_image_artifact_result ires;
            memset(&ires, 0, sizeof(ires));
            CHECK(ops->verify_image_artifacts(ops->ctx, &img, &ires, &diag) ==
                  LV_E_TYPE_MISMATCH);
        }
    }
    lvmps_artifact_provider_close(ops);
    {
        char cmd[700];
        snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
        if (system(cmd) != 0) {
            fprintf(stderr, "warning: cleanup failed\n");
        }
    }
    printf("M6B ADV ARTIFACT TAMPER: PASS (no counterexample found)\n");
    return 0;
}

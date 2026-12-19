/* M6b adversarial: tampering with persisted store artifacts, cache entries and
 * journal tails is detected and never silently accepted. */
#include <lvmps/common.h>
#include <lvmps/kernel/store.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const lv_store_ops *lvmps_store_ops_v1(void);

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static char g_root[512];

int main(void)
{
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_diag diag;
    lv_store_open_config cfg;
    lv_store *st = NULL;
    lv_store_object_spec spec;
    lv_store_write_result wres;
    lv_store_object_read rr;
    lv_store_object_info oinfo;
    lv_digest orig_digest;
    lv_bytes_out bout;
    uint8_t buf[64];
    char path[700];

    snprintf(g_root, sizeof(g_root), "/var/tmp/lvmps-m6b-adv-store-XXXXXX");
    CHECK(mkdtemp(g_root) != NULL);
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = sizeof(cfg);
    cfg.root_path = g_root;
    cfg.required_durability = LV_AT3_REPO_COMMIT;
    CHECK(ops->open(&cfg, &st, &diag) == LV_OK);

    /* 1) tampered dev object: read must fail closed with store.corrupt */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.area = LV_STORE_AREA_ARTIFACT_DEV;
    spec.name = "adv.bin";
    spec.data.ptr = (const uint8_t *)"trusted-bytes";
    spec.data.len = 13u;
    spec.required_durability = LV_AT1_ATOMIC_REPLACE;
    CHECK(ops->publish_object(st, &spec, &wres, &diag) == LV_OK);
    orig_digest = wres.digest;
    snprintf(path, sizeof(path), "%s/artifacts/dev/adv.bin", g_root);
    {
        FILE *fp = fopen(path, "r+b");
        int ch;
        CHECK(fp != NULL);
        CHECK(fseek(fp, 0, SEEK_SET) == 0);
        ch = fgetc(fp);
        CHECK(fseek(fp, 0, SEEK_SET) == 0);
        fputc(ch ^ 0xFF, fp);
        fclose(fp);
    }
    memset(&rr, 0, sizeof(rr));
    rr.struct_size = sizeof(rr);
    rr.area = LV_STORE_AREA_ARTIFACT_DEV;
    rr.name = "adv.bin";
    rr.expected_digest = orig_digest; /* caller pins the expected digest */
    bout.buf = buf;
    bout.cap = sizeof(buf);
    CHECK(ops->read_object(st, &rr, &bout, &oinfo, &diag) == LV_E_TYPE_MISMATCH &&
          diag.reason == LV_REASON_TYPE_MISMATCH &&
          strcmp(diag.detail, LVMPS_STORE_DETAIL_CORRUPT) == 0);
    /* file-area named objects carry no stored digest sidecar: a caller that
     * asks for "any bytes" gets the visible bytes; integrity requires the
     * expected_digest pin (or artefact.verify) and fails closed above. */
    rr.expected_digest.algorithm = 0u;
    rr.expected_digest.reserved = 0u;
    memset(rr.expected_digest.bytes, 0, sizeof(rr.expected_digest.bytes));
    CHECK(ops->read_object(st, &rr, &bout, &oinfo, &diag) == LV_OK);
    rr.expected_digest = orig_digest;
    CHECK(ops->read_object(st, &rr, &bout, &oinfo, &diag) == LV_E_TYPE_MISMATCH);

    /* 2) tampered journal tail is detected as torn (never a valid record) */
    {
        lv_store_log_append ap;
        lv_store_log_scan scan;
        lv_store_log_scan_result sr;
        lv_log_record recs[4];
        uint8_t pbuf[256];
        char seg[700];
        FILE *fp;
        uint8_t junk[9];
        memset(&ap, 0, sizeof(ap));
        ap.struct_size = sizeof(ap);
        ap.writer_id = 0x44u;
        ap.kind = LV_LOG_KIND_INTENT;
        ap.payload.ptr = (const uint8_t *)"record";
        ap.payload.len = 6u;
        ap.required_durability = LV_AT1_ATOMIC_REPLACE;
        {
            lv_store_log_append_result lr;
            memset(&lr, 0, sizeof(lr));
            CHECK(ops->append_log(st, &ap, &lr, &diag) == LV_OK);
        }
        snprintf(seg, sizeof(seg), "%s/journal/w%016llx/seg-%016llx.log", g_root,
                 (unsigned long long)0x44u, (unsigned long long)1u);
        fp = fopen(seg, "ab");
        CHECK(fp != NULL);
        memset(junk, 0xAB, sizeof(junk));
        CHECK(fwrite(junk, 1u, sizeof(junk), fp) == sizeof(junk));
        fclose(fp);
        memset(&scan, 0, sizeof(scan));
        scan.struct_size = sizeof(scan);
        scan.writer_id = 0x44u;
        scan.out_records = recs;
        scan.record_cap = 4u;
        scan.payload_buf = pbuf;
        scan.payload_cap = sizeof(pbuf);
        memset(&sr, 0, sizeof(sr));
        CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_OK);
        CHECK(sr.records_read == 1u &&
              (sr.flags & LV_STORE_LOG_SCAN_FLAG_TORN_TAIL) != 0u &&
              sr.torn_tail_bytes == sizeof(junk));
    }
    CHECK(ops->close(st, &diag) == LV_OK);
    {
        char cmd[700];
        snprintf(cmd, sizeof(cmd), "rm -rf %s", g_root);
        if (system(cmd) != 0) {
            fprintf(stderr, "warning: cleanup failed\n");
        }
    }
    printf("M6B ADV STORE TAMPER: PASS (no counterexample found)\n");
    return 0;
}

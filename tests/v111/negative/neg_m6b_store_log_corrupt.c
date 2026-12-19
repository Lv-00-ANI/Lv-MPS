/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* Mid-stream corruption in a journal segment is a hard error (log.corrupt);
 * it is never silently skipped and the scan mutates nothing. */
#include <lvmps/common.h>
#include <lvmps/kernel/store.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_root[512];
static void make_root(const char *tag)
{
    snprintf(g_root, sizeof(g_root), "/var/tmp/lvmps-m6b-neg-%s-XXXXXX", tag);
    if (mkdtemp(g_root) == NULL) { fprintf(stderr, "mkdtemp failed\n"); exit(3); }
}
static void cleanup_root(void)
{
    char cmd[700];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_root);
    if (system(cmd) != 0) { fprintf(stderr, "warning: cleanup failed\n"); }
}

extern const lv_store_ops *lvmps_store_ops_v1(void);

int main(void)
{
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_open_config cfg;
    lv_store *st = NULL;
    lv_diag diag;
    lv_store_log_append ap;
    lv_store_log_append_result lr;
    lv_store_log_scan scan;
    lv_store_log_scan_result sr;
    lv_log_record recs[4];
    uint8_t pbuf[1024];
    char seg[700];
    FILE *fp;
    long pos;
    int ch;
    lv_err err;

    make_root("lc");
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = sizeof(cfg);
    cfg.root_path = g_root;
    cfg.required_durability = LV_AT3_REPO_COMMIT;
    if (ops->open(&cfg, &st, &diag) != LV_OK) { cleanup_root(); return 3; }
    memset(&ap, 0, sizeof(ap));
    ap.struct_size = sizeof(ap);
    ap.writer_id = 0x33u;
    ap.kind = LV_LOG_KIND_INTENT;
    ap.payload.ptr = (const uint8_t *)"intent-record";
    ap.payload.len = 13u;
    ap.required_durability = LV_AT1_ATOMIC_REPLACE;
    if (ops->append_log(st, &ap, &lr, &diag) != LV_OK) { cleanup_root(); return 3; }
    ap.kind = LV_LOG_KIND_CLOSEOUT;
    ap.payload.ptr = (const uint8_t *)"closeout-record";
    ap.payload.len = 15u;
    if (ops->append_log(st, &ap, &lr, &diag) != LV_OK) { cleanup_root(); return 3; }
    ops->close(st, &diag);
    /* corrupt one payload byte inside the first (mid-stream) record */
    snprintf(seg, sizeof(seg), "%s/journal/w%016llx/seg-%016llx.log", g_root,
             (unsigned long long)0x33u, (unsigned long long)1u);
    fp = fopen(seg, "r+b");
    if (fp == NULL) { cleanup_root(); return 3; }
    pos = 144 + 2;
    if (fseek(fp, pos, SEEK_SET) != 0 || (ch = fgetc(fp)) == EOF ||
        fseek(fp, pos, SEEK_SET) != 0) {
        fclose(fp);
        cleanup_root();
        return 3;
    }
    fputc(ch ^ 0x5A, fp);
    fclose(fp);
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = sizeof(cfg);
    cfg.root_path = g_root;
    cfg.required_durability = LV_AT3_REPO_COMMIT;
    if (ops->open(&cfg, &st, &diag) != LV_OK) { cleanup_root(); return 3; }
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.out_records = recs;
    scan.record_cap = 4u;
    scan.payload_buf = pbuf;
    scan.payload_cap = sizeof(pbuf);
    memset(&sr, 0, sizeof(sr));
    err = ops->scan_log(st, &scan, &sr, &diag);
    if (err != LV_E_TYPE_MISMATCH || diag.reason != LV_REASON_TYPE_MISMATCH ||
        diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_STORE_DETAIL_LOG_CORRUPT) != 0 ||
        sr.records_read != 0u || sr.corrupt_offset != 0u) {
        ops->close(st, &diag);
        cleanup_root();
        return 3;
    }
    ops->close(st, &diag);
    cleanup_root();
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

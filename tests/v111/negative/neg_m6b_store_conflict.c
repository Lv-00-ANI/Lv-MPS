/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* Re-publishing an existing immutable object name with different content is a
 * conflict: the old content stays intact and is never partially overwritten. */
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
    lv_store_object_spec spec;
    lv_store_write_result wres;
    lv_store_object_read rr;
    lv_store_object_info info;
    lv_bytes_out bout;
    uint8_t buf[32];
    lv_err err;

    make_root("conf");
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = sizeof(cfg);
    cfg.root_path = g_root;
    cfg.required_durability = LV_AT3_REPO_COMMIT;
    if (ops->open(&cfg, &st, &diag) != LV_OK) { cleanup_root(); return 3; }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.area = LV_STORE_AREA_ARTIFACT_DEV;
    spec.name = "fixed.bin";
    spec.data.ptr = (const uint8_t *)"original";
    spec.data.len = 8u;
    spec.required_durability = LV_AT1_ATOMIC_REPLACE;
    if (ops->publish_object(st, &spec, &wres, &diag) != LV_OK) {
        cleanup_root();
        return 3;
    }
    spec.data.ptr = (const uint8_t *)"overwritten!";
    spec.data.len = 12u;
    err = ops->publish_object(st, &spec, &wres, &diag);
    if (err != LV_E_TYPE_MISMATCH || diag.reason != LV_REASON_TYPE_MISMATCH ||
        diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_STORE_DETAIL_OBJECT_CONFLICT) != 0) {
        cleanup_root();
        return 3;
    }
    if (wres.outcome != LV_STORE_OUTCOME_NOT_PUBLISHED) {
        cleanup_root();
        return 3;
    }
    memset(&rr, 0, sizeof(rr));
    rr.struct_size = sizeof(rr);
    rr.area = LV_STORE_AREA_ARTIFACT_DEV;
    rr.name = "fixed.bin";
    bout.buf = buf;
    bout.cap = sizeof(buf);
    if (ops->read_object(st, &rr, &bout, &info, &diag) != LV_OK ||
        bout.len != 8u || memcmp(buf, "original", 8u) != 0) {
        cleanup_root();
        return 3;
    }
    ops->close(st, &diag);
    cleanup_root();
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

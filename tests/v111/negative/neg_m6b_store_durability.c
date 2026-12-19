/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* A durability request above the store's effective capability is rejected
 * before any object is written (volatile/AT4 downgrade is explicit only). */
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
    uint8_t buf[32];
    lv_bytes_out bout;
    lv_err err;

    make_root("dur");
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = sizeof(cfg);
    cfg.root_path = g_root;
    cfg.required_durability = LV_AT3_REPO_COMMIT;
    if (ops->open(&cfg, &st, &diag) != LV_OK) { cleanup_root(); return 3; }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.area = LV_STORE_AREA_ARTIFACT_DEV;
    spec.name = "never.bin";
    spec.data.ptr = (const uint8_t *)"x";
    spec.data.len = 1u;
    spec.required_durability = LV_AT4_CROSS_REPO;
    err = ops->publish_object(st, &spec, &wres, &diag);
    if (err != LV_E_OUT_OF_SCOPE || diag.reason != LV_REASON_MISSING_COVERAGE ||
        diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_STORE_DETAIL_DURABILITY) != 0) {
        cleanup_root();
        return 3;
    }
    if (wres.outcome != LV_STORE_OUTCOME_NOT_PUBLISHED || wres.persisted != 0u) {
        cleanup_root();
        return 3;
    }
    /* zero side effect: the object was never published */
    memset(&rr, 0, sizeof(rr));
    rr.struct_size = sizeof(rr);
    rr.area = LV_STORE_AREA_ARTIFACT_DEV;
    rr.name = "never.bin";
    bout.buf = buf;
    bout.cap = sizeof(buf);
    if (ops->read_object(st, &rr, &bout, &info, &diag) != LV_E_STALE_HANDLE) {
        cleanup_root();
        return 3;
    }
    ops->close(st, &diag);
    cleanup_root();
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

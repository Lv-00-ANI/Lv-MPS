/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* Two build runs with different artifact digests are not reproducible; release
 * publication refuses rather than downgrading to a warning or dev release. */
#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/image.h>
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

extern const lv_artifact_ops *lvmps_artifact_ops_v1(void);
/* lv_artifact_diag not needed: only public check_reproducible is called. */

int main(void)
{
    const lv_artifact_ops *ops = lvmps_artifact_ops_v1();
    lv_diag diag;
    lv_build_attestation runs[2];
    lv_release_artifact a0[1];
    lv_release_artifact a1[1];
    lv_reproducibility_result repro;
    lv_digest d0;
    lv_digest d1;
    lv_digest recipe;
    lv_digest envd;
    int r;
    lv_err err;

    make_root("nrepro");
    if (ops == NULL) {
        cleanup_root();
        return 3;
    }
    memset(&d0, 0, sizeof(d0));
    memset(&d1, 0, sizeof(d1));
    d0.algorithm = LVMPS_DIGEST_SHA256;
    d1.algorithm = LVMPS_DIGEST_SHA256;
    d0.bytes[0] = 0x11u;
    d1.bytes[0] = 0x22u;
    recipe.algorithm = LVMPS_DIGEST_SHA256;
    envd.algorithm = LVMPS_DIGEST_SHA256;
    recipe.bytes[0] = 0x33u;
    envd.bytes[0] = 0x44u;
    memset(a0, 0, sizeof(a0));
    a0[0].name = "app.bin";
    a0[0].digest = d0;
    a0[0].size = 100u;
    a1[0] = a0[0];
    a1[0].digest = d1;
    memset(runs, 0, sizeof(runs));
    for (r = 0; r < 2; ++r) {
        runs[r].struct_size = sizeof(runs[r]);
        runs[r].mode = LV_BUILD_MODE_RELEASE;
        runs[r].flags = LV_BUILD_ATTESTATION_FLAG_CLEAN_TREE |
                        LV_BUILD_ATTESTATION_FLAG_PINNED_ENV |
                        LV_BUILD_ATTESTATION_FLAG_PINNED_TIME;
        runs[r].run_id = (uint64_t)(r + 1);
        runs[r].commit = "0123456789abcdef0123456789abcdef01234567";
        runs[r].recipe_digest = recipe;
        runs[r].environment_digest = envd;
        runs[r].artifact_count = 1u;
    }
    runs[0].artifacts = a0;
    runs[1].artifacts = a1;
    memset(&repro, 0, sizeof(repro));
    err = ops->check_reproducible(NULL, runs, 2u, &repro, &diag);
    cleanup_root();
    if (err != LV_E_OUT_OF_SCOPE || diag.reason != LV_REASON_OUT_OF_SCOPE ||
        diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_ARTIFACT_DETAIL_BUILD_NOT_REPRODUCIBLE) != 0 ||
        repro.reproducible != 0u || repro.first_diff_kind != LV_REPRO_DIFF_DIGEST) {
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

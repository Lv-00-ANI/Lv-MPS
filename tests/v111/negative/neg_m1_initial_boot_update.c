/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* kplug.boot_update is reserved for M6c: an M1 plan containing it must be
 * rejected even when its artifact is present in the ProgramImage. */
#include "unit/m1_initial_test_util.h"

#include <lvmps/kernel/initial.h>

#include <stdio.h>
#include <string.h>

int main(void)
{
    m1i_fixture fx;
    lv_initial_material_entry entries[8];
    lv_artifact arts[8];
    lv_program_image img;
    lv_initial_plan plan;
    lv_diag diag;
    lv_err err;
    uint32_t i;

    m1i_fixture_init(&fx, NULL);
    /* Liveness control: canonical M1 plan is accepted. */
    if (lvmps_initial_plan_validate(&fx.plan, &fx.image, &diag) != LV_OK) {
        return 2;
    }
    memcpy(entries, fx.entries, sizeof(fx.entries));
    entries[7].id = LV_INIT_BOOT_UPDATE;
    entries[7].flags = 0u;
    entries[7].artifact = "kplug_boot_update.so";
    entries[7].path = "/nonexistent/kplug_boot_update.so";
    for (i = 0u; i < M1I_REQUIRED_COUNT; ++i) {
        arts[i] = fx.image_artifacts[i];
    }
    arts[7].name = "kplug_boot_update.so";
    m1i_digest_fill(&arts[7].digest, 9u);
    img = fx.image;
    img.artifacts = arts;
    img.artifact_count = 8u;
    plan = fx.plan;
    plan.entries = entries;
    plan.entry_count = 8u;
    lvmps_diag_clear(&diag);
    err = lvmps_initial_plan_validate(&plan, &img, &diag);
    if (err != LV_E_OUT_OF_SCOPE || diag.status != LV_E_OUT_OF_SCOPE ||
        diag.reason != LV_REASON_OUT_OF_SCOPE || diag.detail == NULL ||
        strstr(diag.detail, "kplug.boot_update") == NULL) {
        fprintf(stderr, "unexpected result err=%s reason=%s detail=%s\n",
                lvmps_err_name(err), lvmps_reason_name(diag.reason),
                diag.detail != NULL ? diag.detail : "(null)");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

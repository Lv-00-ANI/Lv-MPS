/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M1 initial plan missing a required material (base_types omitted): the plan
 * validator must reject with E_OUT_OF_SCOPE/MISSING_COVERAGE naming the
 * missing entry. A canonical plan is validated first as a liveness control so
 * "always reject" cannot pass. No load or boot state is touched. */
#include "unit/m1_initial_test_util.h"

#include <lvmps/kernel/initial.h>

#include <stdio.h>
#include <string.h>

int main(void)
{
    m1i_fixture fx;
    lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
    lv_initial_plan plan;
    lv_diag diag;
    lv_err err;
    uint32_t i;
    uint32_t p = 0u;

    m1i_fixture_init(&fx, NULL);

    /* Liveness control: the canonical seven-material plan is accepted. */
    err = lvmps_initial_plan_validate(&fx.plan, &fx.image, &diag);
    if (err != LV_OK) {
        fprintf(stderr, "control failed: canonical plan err=%s\n",
                lvmps_err_name(err));
        return 2;
    }

    /* Omit the last required material, kplug.constraint (index 6): the
     * completeness pass must catch it (a middle omission is caught earlier as
     * a dependency-order violation on the following material). */
    for (i = 0u; i < M1I_REQUIRED_COUNT; ++i) {
        if (i != 6u) {
            entries[p++] = fx.entries[i];
        }
    }
    plan = fx.plan;
    plan.entries = entries;
    plan.entry_count = p;
    lvmps_diag_clear(&diag);
    err = lvmps_initial_plan_validate(&plan, &fx.image, &diag);
    if (err != LV_E_OUT_OF_SCOPE || diag.status != LV_E_OUT_OF_SCOPE ||
        diag.reason != LV_REASON_MISSING_COVERAGE || diag.detail == NULL ||
        strstr(diag.detail, "kplug.constraint") == NULL) {
        fprintf(stderr, "unexpected result err=%s reason=%s detail=%s\n",
                lvmps_err_name(err), lvmps_reason_name(diag.reason),
                diag.detail != NULL ? diag.detail : "(null)");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

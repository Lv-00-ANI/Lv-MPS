/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* create_task asking for an unrestricted task under a restricted parent is
 * rejected before any Child Cell or task record exists. */
#include "unit/m3_lifecycle_test_util.h"

int main(void)
{
    m3l_env e;
    lv_cell_id zero;
    lv_cell_id root;
    lv_cell_id out_task;
    lv_cell_id fake;
    lv_task_spec spec;
    lv_lifecycle_info li;
    lv_err err;
    int ok;

    memset(&zero, 0, sizeof(zero));
    memset(&fake, 0, sizeof(fake));
    if (m3l_start(&e, 1, 0) != LV_OK) {
        return 2;
    }
    if (m3l_make_cell(&e, zero, 1, &root) != LV_OK) {
        m3l_stop(&e);
        return 2;
    }
    m3l_spec_init(&spec, root);
    spec.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    memset(&out_task, 0, sizeof(out_task));
    err = e.ops->create_task(e.ops->ctx, &spec, &out_task, NULL, &e.diag);
    ok = err == LV_E_OUT_OF_SCOPE &&
         e.diag.reason == LV_REASON_MODE_VIOLATION &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_SCOPE) &&
         m3l_cell_zero(out_task);
    if (ok) {
        ok = m3l_get_info(&e, root, &li) == LV_OK && li.child_count == 0u &&
             li.state == (uint32_t)LV_CELL_RUNNING;
    }
    m3l_stop(&e);
    if (!ok) {
        printf("FAIL mode escalation was not rejected with zero side effect\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

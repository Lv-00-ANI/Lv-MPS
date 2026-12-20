/* LVMPS-NEG: reason=E_INTERNAL exit=1 side_effect=0 */
/* Unknown role bits in lv_task_spec.roles are rejected with
 * E_INTERNAL / LV_REASON_INTERNAL / lifecycle.args before any Cell or task
 * slot exists: parent children and lifecycle task counters stay unchanged. */
#include "unit/m10_task_roles_test_util.h"

int main(void)
{
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_task_spec spec;
    lv_task_info ti;
    lv_lifecycle_stats before;
    lv_lifecycle_stats after;
    uint32_t children_before;
    uint32_t children_after;
    lv_err err;
    int ok = 1;

    if (tr_start(&e, 1, 0) != LV_OK) {
        return 2;
    }
    if (tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                    &parent) != LV_OK) {
        tr_stop(&e);
        return 2;
    }
    if (tr_stats(&e, &before) != LV_OK) {
        tr_stop(&e);
        return 2;
    }
    children_before = tr_child_count(&e, parent);
    tr_spec_init(&spec, parent);
    spec.roles = (uint32_t)(LVMPS_ROLE_PROTOCOL_INSTANCE | (1u << 10));
    task = tr_zero();
    err = tr_create_task(&e, &spec, &task, &ti);
    if (err != LV_E_INTERNAL || e.lc.diag.reason != LV_REASON_INTERNAL ||
        e.lc.diag.detail == NULL ||
        strcmp(e.lc.diag.detail, LVMPS_DETAIL_LIFECYCLE_ARGS) != 0 ||
        lvmps_cell_id_valid(task)) {
        ok = 0;
    }
    if (tr_stats(&e, &after) != LV_OK ||
        after.task_creates != before.task_creates ||
        after.tasks != before.tasks) {
        ok = 0;
    }
    children_after = tr_child_count(&e, parent);
    if (children_after != children_before) {
        ok = 0;
    }
    tr_stop(&e);
    if (!ok) {
        printf("FAIL unknown role bits were not rejected without side effects\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_INTERNAL side_effect=0\n");
    return 1;
}

/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* A default task Cell carries only LVMPS_ROLE_TASK; protocol_system
 * create_instance still requires the PROTOCOL_INSTANCE structural role and
 * rejects with E_OUT_OF_SCOPE / protocol.scope, creating no instance. */
#include "unit/m10_task_roles_test_util.h"

int main(void)
{
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_task_spec spec;
    lv_task_info ti;
    lv_lifecycle_info li;
    lv_protocol_instance_record rec;
    lv_protocol_system_stats before;
    lv_protocol_system_stats after;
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
    tr_spec_init(&spec, parent);
    spec.roles = 0u;
    task = tr_zero();
    err = tr_create_task(&e, &spec, &task, &ti);
    if (err != LV_OK || ti.roles != (uint32_t)LVMPS_ROLE_TASK ||
        m3l_activate(&e.lc, task, &li) != LV_OK) {
        tr_stop(&e);
        return 2;
    }
    if (tr_proto_stats(&e, &before) != LV_OK) {
        tr_stop(&e);
        return 2;
    }
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    err = tr_create_instance(&e, task, &rec);
    if (err != LV_E_OUT_OF_SCOPE ||
        e.lc.diag.reason != LV_REASON_OUT_OF_SCOPE ||
        e.lc.diag.detail == NULL ||
        strcmp(e.lc.diag.detail, LVMPS_DETAIL_PROTOCOL_SCOPE) != 0 ||
        rec.instance_id != 0u) {
        ok = 0;
    }
    if (tr_proto_stats(&e, &after) != LV_OK ||
        after.instances != before.instances || after.instances != 0u) {
        ok = 0;
    }
    tr_stop(&e);
    if (!ok) {
        printf("FAIL default task was not rejected by protocol scope\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

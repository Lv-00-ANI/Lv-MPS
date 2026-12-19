/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M1.B negative: a USER checker without a rooted dependency chain is rejected
 * (no root / no self-certification) and nothing is registered. */
#include "unit/m1_type_test_util.h"

int main(void) {
    m1ty_env e;
    lv_checker_ops ops;
    lv_checker_registration creg;
    lv_checker_record crec;
    lv_type_system_stats before;
    lv_type_system_stats after;
    lv_err err;
    lv_err e1;
    int ok;

    err = m1ty_env_start(&e, 1, 0);
    if (err != LV_OK) {
        return 2;
    }
    memset(&before, 0, sizeof(before));
    before.struct_size = (uint32_t)sizeof(before);
    (void)e.ts->stats(e.ts->ctx, &before, &e.diag);

    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = (uint32_t)LV_CHECKER_FAST;
    ops.version = 1u;
    ops.checker_id = "user.m1ty.checker.unrooted";
    ops.checker_id_hash =
        lvmps_fnv1a64(ops.checker_id, strlen(ops.checker_id));
    ops.type_id = UINT64_C(0x3700);
    ops.type_version = 1u;
    ops.content_hash = lvmps_fnv1a64("unrooted|v1", 11u);
    if (ops.content_hash == 0u) {
        ops.content_hash = 1u;
    }
    ops.budget.steps = 1024u;
    ops.budget.bytes = 4096u;
    ops.budget.depth = 8u;
    ops.dependencies = NULL;
    ops.dependency_count = 0u;
    ops.check = m1ty_check_legal;
    memset(&creg, 0, sizeof(creg));
    creg.struct_size = (uint32_t)sizeof(creg);
    creg.origin = (uint32_t)LV_TYPE_ORIGIN_USER;
    creg.ops = &ops;
    memset(&crec, 0, sizeof(crec));
    crec.struct_size = (uint32_t)sizeof(crec);
    e1 = e.ts->register_checker(e.ts->ctx, &creg, &crec, &e.diag);
    const lv_reason neg_reason = e.diag.reason;

    memset(&after, 0, sizeof(after));
    after.struct_size = (uint32_t)sizeof(after);
    (void)e.ts->stats(e.ts->ctx, &after, &e.diag);
    ok = e1 == LV_E_OUT_OF_SCOPE &&
         neg_reason == LV_REASON_OUT_OF_SCOPE &&
         after.checker_count == before.checker_count &&
         after.type_count == before.type_count;
    m1ty_env_stop(&e);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

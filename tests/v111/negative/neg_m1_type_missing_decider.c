/* LVMPS-NEG: reason=CHECKER_UNAVAILABLE exit=1 side_effect=0 */
/* M1.B negative: with no LV_JUDGE_TYPE decider bound, type registration fails
 * closed (E_UNJUDGED/CHECKER_UNAVAILABLE) and registers no type. */
#include "unit/m1_type_test_util.h"

int main(void) {
    m1ty_env e;
    lv_checker_ops ops;
    lv_checker_dep dep;
    lv_checker_registration creg;
    lv_checker_record crec;
    lv_type_record base_rec;
    lv_type_registration treg;
    lv_type_record rec;
    lv_type_system_stats before;
    lv_type_system_stats after;
    uint8_t model[M1TY_MODEL_BYTES];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_err err;
    lv_err e1;
    lv_err e2;
    lv_err e3;
    int ok;

    err = m1ty_env_start(&e, 1, 0);
    if (err != LV_OK) {
        return 2;
    }
    memset(&base_rec, 0, sizeof(base_rec));
    base_rec.struct_size = (uint32_t)sizeof(base_rec);
    if (e.ts->get_type(e.ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &base_rec,
                       &e.diag) != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    memset(&dep, 0, sizeof(dep));
    dep.checker_id = base_rec.checker.checker_id;
    dep.checker_id_hash = base_rec.checker.checker_id_hash;
    dep.min_version = base_rec.checker.checker_version;
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = (uint32_t)LV_CHECKER_FAST;
    ops.version = 1u;
    ops.checker_id = "user.m1ty.checker.nodecider";
    ops.checker_id_hash = lvmps_fnv1a64(ops.checker_id, strlen(ops.checker_id));
    ops.type_id = UINT64_C(0x3720);
    ops.type_version = 1u;
    ops.content_hash = lvmps_fnv1a64("nodecider|v1", 12u);
    if (ops.content_hash == 0u) {
        ops.content_hash = 1u;
    }
    ops.budget.steps = 200000u;
    ops.budget.bytes = 65536u;
    ops.budget.depth = 16u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.check = m1ty_check_legal;
    memset(&creg, 0, sizeof(creg));
    creg.struct_size = (uint32_t)sizeof(creg);
    creg.origin = (uint32_t)LV_TYPE_ORIGIN_USER;
    creg.ops = &ops;
    memset(&crec, 0, sizeof(crec));
    crec.struct_size = (uint32_t)sizeof(crec);
    e1 = e.ts->register_checker(e.ts->ctx, &creg, &crec, &e.diag);
    err = m1ty_build_minimal_model("user.m1ty.nodecider", model, sizeof(model),
                                   &mlen, &mhash);
    if (e1 != LV_OK || err != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    memset(&before, 0, sizeof(before));
    before.struct_size = (uint32_t)sizeof(before);
    (void)e.ts->stats(e.ts->ctx, &before, &e.diag);
    e2 = lvmps_judge_unbind(e.judge, (uint32_t)LV_JUDGE_TYPE, &e.diag);
    m1ty_fill_type_registration(&treg, UINT64_C(0x3720), 0x3720u,
                                "user.m1ty.type.nodecider", ops.checker_id,
                                ops.checker_id_hash, 1u, model, mlen, mhash,
                                NULL, NULL, LV_BASE_TYPE_MEMORY, 1u);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    e3 = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
    const lv_reason neg_reason = e.diag.reason;
    memset(&after, 0, sizeof(after));
    after.struct_size = (uint32_t)sizeof(after);
    (void)e.ts->stats(e.ts->ctx, &after, &e.diag);
    ok = e2 == LV_OK && e3 == LV_E_UNJUDGED &&
         neg_reason == LV_REASON_CHECKER_UNAVAILABLE &&
         after.type_count == before.type_count &&
         after.cic_undecidable == before.cic_undecidable + 1u;
    m1ty_env_stop(&e);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=CHECKER_UNAVAILABLE side_effect=0\n");
    return 1;
}

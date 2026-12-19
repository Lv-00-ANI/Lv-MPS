/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* M1.B negative: BASE_ROOT checker/type registration after seal is rejected
 * with E_NOT_READY and leaves the sealed base root unchanged. */
#include "unit/m1_type_test_util.h"

int main(void) {
    m1ty_env e;
    lv_checker_ops ops;
    lv_checker_registration creg;
    lv_checker_record crec;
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
    ops.checker_id = LVMPS_BASE_CHECKER_MEMORY_ID;
    ops.checker_id_hash =
        lvmps_fnv1a64(ops.checker_id, strlen(ops.checker_id));
    ops.type_id = LV_BASE_TYPE_MEMORY;
    ops.type_version = 1u;
    ops.content_hash = lvmps_fnv1a64("base.checker.memory|v1", 21u);
    if (ops.content_hash == 0u) {
        ops.content_hash = 1u;
    }
    ops.budget.steps = 1024u;
    ops.budget.bytes = 4096u;
    ops.budget.depth = 8u;
    ops.check = m1ty_check_legal;
    memset(&creg, 0, sizeof(creg));
    creg.struct_size = (uint32_t)sizeof(creg);
    creg.origin = (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT;
    creg.ops = &ops;
    memset(&crec, 0, sizeof(crec));
    crec.struct_size = (uint32_t)sizeof(crec);
    e1 = e.ts->register_checker(e.ts->ctx, &creg, &crec, &e.diag);

    err = m1ty_build_minimal_model("base.memory", model, sizeof(model), &mlen,
                                   &mhash);
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    memset(&treg, 0, sizeof(treg));
    m1ty_fill_type_registration(&treg, LV_BASE_TYPE_MEMORY,
                                (uint32_t)LV_BASE_TYPE_MEMORY,
                                LVMPS_BASE_TYPE_MEMORY_NAME,
                                LVMPS_BASE_CHECKER_MEMORY_ID,
                                lvmps_fnv1a64(LVMPS_BASE_CHECKER_MEMORY_ID,
                                              strlen(LVMPS_BASE_CHECKER_MEMORY_ID)),
                                1u, model, mlen, mhash, NULL, NULL,
                                LV_BASE_TYPE_MEMORY, 1u);
    treg.origin = (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT;
    treg.flags = (uint32_t)LV_TYPE_FLAG_BASE_ROOT;
    treg.checker.flags = (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    e2 = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
    const lv_reason neg_reason = e.diag.reason;

    memset(&after, 0, sizeof(after));
    after.struct_size = (uint32_t)sizeof(after);
    (void)e.ts->stats(e.ts->ctx, &after, &e.diag);
    ok = e1 == LV_E_NOT_READY && e2 == LV_E_NOT_READY &&
         neg_reason == LV_REASON_NOT_READY &&
         after.base_checker_count == before.base_checker_count &&
         after.base_type_count == before.base_type_count &&
         after.type_count == before.type_count;
    m1ty_env_stop(&e);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    return 1;
}

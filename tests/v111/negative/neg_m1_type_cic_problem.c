/* LVMPS-NEG: reason=TYPE_MISMATCH exit=1 side_effect=0 */
/* M1.B negative: a type whose CIC model is PROBLEM is not registered and the
 * registration fails with E_TYPE_MISMATCH. */
#include "unit/m1_type_test_util.h"

int main(void) {
    m1ty_env e;
    lv_type_record rec;
    lv_type_system_stats before;
    lv_type_system_stats after;
    uint8_t model[M1TY_MODEL_BYTES];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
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
    err = m1ty_build_bad_obligation_model(model, sizeof(model), &mlen, &mhash);
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    e1 = m1ty_add_custom_type(&e, UINT64_C(0x3710), 0x3710u, "badobl", model,
                              mlen, mhash, &rec);
    const lv_reason neg_reason = e.diag.reason;
    memset(&after, 0, sizeof(after));
    after.struct_size = (uint32_t)sizeof(after);
    (void)e.ts->stats(e.ts->ctx, &after, &e.diag);
    ok = e1 == LV_E_TYPE_MISMATCH &&
         neg_reason == LV_REASON_TYPE_MISMATCH &&
         after.cic_problem == before.cic_problem + 1u &&
         after.type_count == before.type_count;
    m1ty_env_stop(&e);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=TYPE_MISMATCH side_effect=0\n");
    return 1;
}

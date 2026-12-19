/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M2 negative: a snapshot referencing a user checker that is not registered
 * (checker ops not re-provided) is rejected; checkers are never created from
 * snapshot bytes. */
#include "unit/m2_type_test_util.h"

int main(void)
{
    m1ty_env e1;
    m1ty_env e2;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record t1;
    uint8_t *snap = NULL;
    size_t snap_len = 0u;
    lv_type_system_stats before;
    lv_type_system_stats after;
    lv_err err;
    lv_err e1r;
    int ok;

    err = m1ty_env_start(&e1, 1, 1);
    if (err != LV_OK) {
        return 2;
    }
    err = m2ty_model("negmiss", model, sizeof(model), &mlen, &mhash);
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e1, UINT64_C(0x4611), 0x4611u, "negmiss",
                                      1u, UINT64_C(0x7777), NULL, model, mlen,
                                      mhash, m1ty_check_legal, NULL, &t1);
    }
    if (err == LV_OK) {
        err = m2ty_export(&e1, &snap, &snap_len, NULL);
    }
    if (err != LV_OK || snap == NULL) {
        free(snap);
        m1ty_env_stop(&e1);
        return 2;
    }
    memset(&e2, 0, sizeof(e2));
    err = m1ty_env_start(&e2, 1, 1);
    if (err != LV_OK) {
        free(snap);
        m1ty_env_stop(&e1);
        return 2;
    }
    memset(&before, 0, sizeof(before));
    before.struct_size = (uint32_t)sizeof(before);
    (void)e2.ts->stats(e2.ts->ctx, &before, &e2.diag);
    e1r = m2ty_import(&e2, snap, snap_len, 0u, NULL);
    memset(&after, 0, sizeof(after));
    after.struct_size = (uint32_t)sizeof(after);
    (void)e2.ts->stats(e2.ts->ctx, &after, &e2.diag);
    ok = e1r == LV_E_TYPE_MISMATCH &&
         after.type_count == before.type_count &&
         after.checker_count == before.checker_count;
    free(snap);
    m1ty_env_stop(&e2);
    m1ty_env_stop(&e1);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M2 negative: a partial ownership extension (declared dimensions not fully
 * covered) is rejected with E_TYPE_MISMATCH / MISSING_COVERAGE and no type is
 * registered. */
#include "unit/m2_type_test_util.h"

int main(void)
{
    m1ty_env e;
    m2ty_own_ext ext;
    lv_type_ownership own;
    lv_type_record rec;
    lv_type_system_stats before;
    lv_type_system_stats after;
    char cid[96];
    lv_checker_record ck;
    lv_type_registration treg;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_err err;
    lv_err e1;
    int ok;

    err = m1ty_env_start(&e, 1, 1);
    if (err != LV_OK) {
        return 2;
    }
    memset(&before, 0, sizeof(before));
    before.struct_size = (uint32_t)sizeof(before);
    (void)e.ts->stats(e.ts->ctx, &before, &e.diag);
    err = m2ty_model("negpartial", model, sizeof(model), &mlen, &mhash);
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    (void)snprintf(cid, sizeof(cid), "user.m2ty.neg.checker.partial");
    err = m2ty_register_checker(&e, cid, 1u, UINT64_C(0x4601), 1u,
                                UINT64_C(0x1111), m1ty_check_legal, NULL, &ck);
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    m2ty_own_build(&ext, &own,
                   LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
                       LV_OWNERSHIP_DIM_LIFECYCLE,
                   1, 1);
    own.dim_decl_count = 2u; /* partial: 3 dimensions, 2 declarations */
    m1ty_fill_type_registration(&treg, UINT64_C(0x4601), 0x4601u,
                                "user.m2ty.neg.partial", cid, ck.checker_id_hash,
                                1u, model, mlen, mhash, NULL, NULL,
                                LV_BASE_TYPE_MEMORY, 1u);
    treg.ownership = own;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    e1 = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
    memset(&after, 0, sizeof(after));
    after.struct_size = (uint32_t)sizeof(after);
    (void)e.ts->stats(e.ts->ctx, &after, &e.diag);
    ok = e1 == LV_E_TYPE_MISMATCH &&
         after.type_count == before.type_count &&
         after.base_type_count == before.base_type_count;
    m1ty_env_stop(&e);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

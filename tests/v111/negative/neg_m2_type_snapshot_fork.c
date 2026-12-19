/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M2 negative: importing a divergent snapshot that would reactivate an
 * existing non-current version (while claiming the current one superseded) is
 * rejected as a fork (snapshot.conflict) and the registry current is kept. */
#include "unit/m2_type_test_util.h"

#define NEGF_TAG 0x4631u
#define NEGF_ID UINT64_C(0x4631)

int main(void)
{
    m1ty_env e8;
    m1ty_env e9;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record r;
    lv_type_record cur;
    uint8_t *snap9 = NULL;
    size_t snap9_len = 0u;
    lv_err err;
    lv_err e1;
    int ok;

    err = m2ty_model("negfork", model, sizeof(model), &mlen, &mhash);
    if (err != LV_OK) {
        return 2;
    }
    err = m1ty_env_start(&e8, 1, 1);
    if (err != LV_OK) {
        return 2;
    }
    err = m2ty_add_versioned_pair(&e8, NEGF_ID, NEGF_TAG, "negfork", 1u,
                                  UINT64_C(0x9001), NULL, model, mlen, mhash,
                                  m1ty_check_legal, NULL, &r);
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e8, NEGF_ID, NEGF_TAG, "negfork", 2u,
                                      UINT64_C(0x9002), NULL, model, mlen,
                                      mhash, m1ty_check_legal, NULL, &r);
    }
    if (err != LV_OK) {
        m1ty_env_stop(&e8);
        return 2;
    }
    err = m1ty_env_start(&e9, 1, 1);
    if (err != LV_OK) {
        m1ty_env_stop(&e8);
        return 2;
    }
    err = m2ty_add_versioned_pair(&e9, NEGF_ID, NEGF_TAG, "negfork", 2u,
                                  UINT64_C(0x9002), NULL, model, mlen, mhash,
                                  m1ty_check_legal, NULL, &r);
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e9, NEGF_ID, NEGF_TAG, "negfork", 1u,
                                      UINT64_C(0x9001), NULL, model, mlen,
                                      mhash, m1ty_check_legal, NULL, &r);
    }
    if (err == LV_OK) {
        err = m2ty_export(&e9, &snap9, &snap9_len, NULL);
    }
    if (err != LV_OK || snap9 == NULL) {
        free(snap9);
        m1ty_env_stop(&e9);
        m1ty_env_stop(&e8);
        return 2;
    }
    e1 = m2ty_import(&e8, snap9, snap9_len, 0u, NULL);
    {
        lv_reason rr = e8.diag.reason;
        memset(&cur, 0, sizeof(cur));
        cur.struct_size = (uint32_t)sizeof(cur);
        (void)e8.ts->get_current_type(e8.ts->ctx, NEGF_ID, &cur, &e8.diag);
        ok = e1 == LV_E_TYPE_MISMATCH &&
             rr == LV_REASON_VERSION_MISMATCH &&
             cur.type_version == 2u;
    }
    free(snap9);
    m1ty_env_stop(&e9);
    m1ty_env_stop(&e8);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M10 WP-09 negative: a derived type whose composition names itself as a
 * member is rejected (self-certification/cycle) and leaves the registry
 * and canonical export byte-identical. */
#include "unit/m10_type_test_util.h"

int main(void)
{
    m1ty_env e;
    m10ty_derived_args a;
    lv_type_derived_registration dr;
    lv_type_record parent;
    lv_type_record out;
    lv_type_system_stats before;
    lv_type_system_stats after;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    uint8_t *snap = NULL;
    size_t snap_len = 0u;
    lv_err err;
    int ok;

    memset(&parent, 0, sizeof(parent));
    memset(&out, 0, sizeof(out));
    err = m1ty_env_start(&e, 1, 1);
    if (err != LV_OK) {
        return 2;
    }
    err = m2ty_model("negself", model, sizeof(model), &mlen, &mhash);
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e, UINT64_C(0x5221), 0x5221u,
                                      "negself", 1u, UINT64_C(0x5555), NULL,
                                      model, mlen, mhash, m1ty_check_legal,
                                      NULL, &parent);
    }
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    err = m2ty_export(&e, &snap, &snap_len, NULL);
    if (err != LV_OK || snap == NULL) {
        free(snap);
        m1ty_env_stop(&e);
        return 2;
    }
    memset(&a, 0, sizeof(a));
    a.parent_id = UINT64_C(0x5221);
    a.parent_version = 1u;
    a.type_id = UINT64_C(0x5222);
    a.type_version = 1u;
    a.tag = 0x5222u;
    a.inherit = 1u;
    a.name = "user.m10.type.neg.selfmember";
    a.summary = "negative self member";
    a.member_id = UINT64_C(0x5222);
    a.member_version = 1u;
    m10ty_fill_derived(&dr, &a);
    m10ty_stats(&e, &before);
    err = e.ts->register_derived_type(e.ts->ctx, &dr, &out, &e.diag);
    m10ty_stats(&e, &after);
    ok = err == LV_E_OUT_OF_SCOPE &&
         e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
         out.content_hash == 0u &&
         after.type_count == before.type_count &&
         after.checker_count == before.checker_count &&
         m10ty_export_equal(&e, snap, snap_len);
    free(snap);
    m1ty_env_stop(&e);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

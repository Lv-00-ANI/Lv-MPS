/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M10 WP-09 negative: register_derived_type with an unregistered parent type
 * version fails closed E_OUT_OF_SCOPE/MISSING_COVERAGE and leaves the
 * registry, generation and canonical export byte-identical. */
#include "unit/m10_type_test_util.h"

int main(void)
{
    m1ty_env e;
    m1ty_result tc;
    m10ty_derived_args a;
    lv_type_derived_registration dr;
    lv_type_record out;
    lv_type_system_stats before;
    lv_type_system_stats after;
    uint8_t *snap = NULL;
    size_t snap_len = 0u;
    lv_err err;
    int ok;

    memset(&tc, 0, sizeof(tc));
    memset(&e, 0, sizeof(e));
    memset(&out, 0, sizeof(out));
    err = m1ty_env_start(&e, 1, 1);
    if (err != LV_OK) {
        return 2;
    }
    err = m2ty_export(&e, &snap, &snap_len, NULL);
    if (err != LV_OK || snap == NULL) {
        free(snap);
        m1ty_env_stop(&e);
        return 2;
    }
    m10ty_stats(&e, &before);
    memset(&a, 0, sizeof(a));
    a.parent_id = UINT64_C(0x5999);
    a.parent_version = 1u;
    a.type_id = UINT64_C(0x5201);
    a.type_version = 1u;
    a.tag = 0x5201u;
    a.inherit = 1u;
    a.name = "user.m10.type.neg.unknownparent";
    a.summary = "negative unknown parent";
    a.member_id = (uint64_t)LV_BASE_TYPE_MEMORY;
    a.member_version = 1u;
    m10ty_fill_derived(&dr, &a);
    err = e.ts->register_derived_type(e.ts->ctx, &dr, &out, &e.diag);
    m10ty_stats(&e, &after);
    ok = err == LV_E_OUT_OF_SCOPE &&
         e.diag.reason == LV_REASON_MISSING_COVERAGE &&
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

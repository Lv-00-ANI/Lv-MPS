/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M10 WP-09 negative: re-registering an existing derived (type_id,version)
 * with different content is a VERSION_MISMATCH conflict; identical content
 * is idempotent. The conflict leaves the registry and canonical export
 * byte-identical. */
#include "unit/m10_type_test_util.h"

int main(void)
{
    m1ty_env e;
    m10ty_derived_args a;
    lv_type_derived_registration dr;
    lv_type_record parent;
    lv_type_record first;
    lv_type_record again;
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
    memset(&first, 0, sizeof(first));
    memset(&again, 0, sizeof(again));
    err = m1ty_env_start(&e, 1, 1);
    if (err != LV_OK) {
        return 2;
    }
    err = m2ty_model("negconflict", model, sizeof(model), &mlen, &mhash);
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e, UINT64_C(0x5211), 0x5211u,
                                      "negconflict", 1u, UINT64_C(0x2222),
                                      NULL, model, mlen, mhash,
                                      m1ty_check_legal, NULL, &parent);
    }
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    memset(&a, 0, sizeof(a));
    a.parent_id = UINT64_C(0x5211);
    a.parent_version = 1u;
    a.type_id = UINT64_C(0x5212);
    a.type_version = 1u;
    a.tag = 0x5212u;
    a.inherit = 1u;
    a.name = "user.m10.type.neg.conflict";
    a.summary = "negative conflict original";
    a.member_id = (uint64_t)LV_BASE_TYPE_MEMORY;
    a.member_version = 1u;
    m10ty_fill_derived(&dr, &a);
    err = e.ts->register_derived_type(e.ts->ctx, &dr, &first, &e.diag);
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
    /* identical content: idempotent and no state change */
    m10ty_stats(&e, &before);
    err = e.ts->register_derived_type(e.ts->ctx, &dr, &again, &e.diag);
    m10ty_stats(&e, &after);
    if (err != LV_OK || again.content_hash != first.content_hash ||
        after.type_count != before.type_count ||
        !m10ty_export_equal(&e, snap, snap_len)) {
        free(snap);
        m1ty_env_stop(&e);
        return 2;
    }
    /* same identity, different summary -> conflict VERSION_MISMATCH */
    a.summary = "negative conflict changed";
    m10ty_fill_derived(&dr, &a);
    memset(&again, 0, sizeof(again));
    m10ty_stats(&e, &before);
    err = e.ts->register_derived_type(e.ts->ctx, &dr, &again, &e.diag);
    m10ty_stats(&e, &after);
    ok = err == LV_E_TYPE_MISMATCH &&
         e.diag.reason == LV_REASON_VERSION_MISMATCH &&
         again.content_hash == 0u &&
         after.type_count == before.type_count &&
         after.checker_count == before.checker_count &&
         m10ty_export_equal(&e, snap, snap_len);
    free(snap);
    m1ty_env_stop(&e);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

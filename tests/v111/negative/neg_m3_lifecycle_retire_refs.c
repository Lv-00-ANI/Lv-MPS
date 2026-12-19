/* LVMPS-NEG: reason=E_DRAINING exit=1 side_effect=0 */
/* A type version with a live guard hold cannot be retired; no tombstone is
 * written and the hold remains. */
#include "neg_m3_lifecycle_retire_util.h"

int main(void)
{
    n3r_env n;
    lv_retire_target tgt;
    lv_type_retire_report rep;
    lv_retire_state st;
    uint64_t hold_id = 0u;
    lv_err err;
    int ok;

    if (n3r_start(&n, UINT64_C(0x5203)) != LV_OK) {
        return 2;
    }
    n3r_type_target(&tgt, &n.pin1);
    err = n3r_hold(&n, &tgt, 2u, &hold_id);
    ok = err == LV_OK && hold_id != 0u;
    if (ok) {
        err = n3r_retire_type(&n, &n.pin1, &rep, 1);
        ok = err == LV_E_DRAINING && n.ty.diag.reason == LV_REASON_NOT_READY &&
             n3r_detail_is(&n.ty, LVMPS_DETAIL_RETIRE_REFS) &&
             rep.live_refs == 2u && rep.tombstone == 0u;
    }
    if (ok) {
        ok = n3r_state(&n, &tgt, &st) && st.retired == 0u &&
             st.live_refs == 2u;
    }
    if (hold_id != 0u) {
        (void)n.g->release(n.g->ctx, hold_id, NULL);
    }
    n3r_stop(&n);
    if (!ok) {
        printf("FAIL retire with live refs was not refused\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0\n");
    return 1;
}

/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* The current (REGISTERED) type version cannot be retired: it must be
 * superseded first; no tombstone is created. */
#include "neg_m3_lifecycle_retire_util.h"

int main(void)
{
    n3r_env n;
    lv_type_retire_report rep;
    lv_retire_target tgt;
    lv_retire_state st;
    lv_err err;
    int ok;

    if (n3r_start(&n, UINT64_C(0x5202)) != LV_OK) {
        return 2;
    }
    err = n3r_retire_type(&n, &n.pin2, &rep, 1);
    ok = err == LV_E_NOT_READY && n.ty.diag.reason == LV_REASON_NOT_READY &&
         n3r_detail_is(&n.ty, LVMPS_DETAIL_RETIRE_CURRENT) &&
         rep.tombstone == 0u;
    n3r_type_target(&tgt, &n.pin2);
    ok = ok && n3r_state(&n, &tgt, &st) && st.retired == 0u &&
         st.current == 1u;
    n3r_stop(&n);
    if (!ok) {
        printf("FAIL current type retire was not refused\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    return 1;
}

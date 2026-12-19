/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* Base type retire is refused as kernel material and creates no tombstone. */
#include "neg_m3_lifecycle_retire_util.h"

int main(void)
{
    n3r_env n;
    lv_type_pin pin;
    lv_type_record brec;
    lv_type_retire_report rep;
    lv_retire_target tgt;
    lv_retire_state st;
    lv_err err;
    int ok;

    if (n3r_start(&n, UINT64_C(0x5201)) != LV_OK) {
        return 2;
    }
    memset(&brec, 0, sizeof(brec));
    brec.struct_size = (uint32_t)sizeof(brec);
    err = n.ty.ts->get_type(n.ty.ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &brec,
                            &n.ty.diag);
    if (err == LV_OK) {
        n3r_pin(&pin, LV_BASE_TYPE_MEMORY, 1u, brec.content_hash);
        err = n3r_retire_type(&n, &pin, &rep, 1);
        ok = err == LV_E_OUT_OF_SCOPE &&
             n.ty.diag.reason == LV_REASON_OUT_OF_SCOPE &&
             n3r_detail_is(&n.ty, LVMPS_DETAIL_RETIRE_KERNEL_MATERIAL) &&
             rep.tombstone == 0u;
        n3r_type_target(&tgt, &pin);
        ok = ok && n3r_state(&n, &tgt, &st) && st.retired == 0u &&
             st.current == 1u;
    } else {
        ok = 0;
    }
    n3r_stop(&n);
    if (!ok) {
        printf("FAIL base type retire was not refused as kernel material\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

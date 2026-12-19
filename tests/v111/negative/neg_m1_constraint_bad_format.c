/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M1.C negative: an unsupported view_format is rejected at compile with
 * E_TYPE_MISMATCH and publishes no view (no side effect). */
#include "unit/m1_constraint_test_util.h"

int main(void) {
    m1cu_env e;
    lv_allow_entry entry = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3600u, 0u);
    lv_allow_view_spec spec;
    lv_allow_view_info out;
    lv_constraint_stats st;
    lv_err err;

    memset(&spec, 0, sizeof(spec));
    memset(&out, 0, sizeof(out));
    memset(&st, 0, sizeof(st));
    if (m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 64u) != LV_OK) {
        return 2;
    }
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.view_format = 99u;
    spec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    spec.entry_count = 1u;
    spec.entry_size = (uint32_t)sizeof(lv_allow_entry);
    spec.entries = &entry;
    err = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
    if (err == LV_E_TYPE_MISMATCH && out.view_id == 0u) {
        st.struct_size = (uint32_t)sizeof(st);
        lv_err serr = e.ops->stats(e.ops->ctx, &st, &e.diag);
        (void)m1cu_stop(&e);
        if (serr == LV_OK && st.views_compiled == 0u) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
            return 1;
        }
        return 0;
    }
    (void)m1cu_stop(&e);
    return 0;
}

/* LVMPS-NEG: reason=E_INTERNAL exit=1 side_effect=0 */
/* MPS-21 negative: an empty face name is a bad argument (unit.args) and
 * must be rejected before any registry side effect. */
#include "unit/m3_unit_test_util.h"

int main(void)
{
    m3u_env e;
    m3u_unit u;
    lv_unit_record rec;
    lv_unit_stats s0;
    lv_unit_stats s1;
    lv_diag d;
    lv_err err;
    int ok;
    if (m3u_start(&e) != LV_OK) {
        return 0;
    }
    m3u_atomic(&u, 7u, "args", 1u, 1u, 0x400u, "args.op");
    u.faces[0].name = "";
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    memset(&d, 0, sizeof(d));
    (void)m3u_stats(&e, &s0);
    err = e.ops->register_unit(e.ops->ctx, &u.decl, &rec, &d);
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_INTERNAL && d.reason == LV_REASON_INTERNAL &&
         d.detail != NULL &&
         strcmp(d.detail, LVMPS_DETAIL_UNIT_ARGS) == 0 &&
         s0.units == 0u && s1.units == 0u && s1.registrations == 0u &&
         s1.face_rejects == 0u && s1.root_rejects == 0u &&
         s1.atomic_entry_rejects == 0u;
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_INTERNAL");
}

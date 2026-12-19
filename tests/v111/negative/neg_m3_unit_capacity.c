/* LVMPS-NEG: reason=E_POOL_FULL exit=1 side_effect=0 */
/* MPS-21 negative: with max_units=1 a second distinct registration is
 * refused with E_POOL_FULL / unit.capacity; capacity_rejects is recorded and
 * the existing unit is unchanged. */
#include "unit/m3_unit_test_util.h"

int main(void)
{
    m3u_env e;
    m3u_unit a;
    m3u_unit b;
    lv_unit_record ra;
    lv_unit_record rec;
    lv_unit_record got;
    lv_unit_stats s0;
    lv_unit_stats s1;
    lv_diag d;
    lv_err err;
    int ok;
    if (m3u_start_max(&e, 1u) != LV_OK) {
        return 0;
    }
    m3u_atomic(&a, 7u, "c.a", 1u, 1u, 0xB01u, "ca.op");
    m3u_atomic(&b, 7u, "c.b", 1u, 1u, 0xB02u, "cb.op");
    if (m3u_reg(&e, &a, &ra) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    memset(&d, 0, sizeof(d));
    (void)m3u_stats(&e, &s0);
    err = e.ops->register_unit(e.ops->ctx, &b.decl, &rec, &d);
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_POOL_FULL && d.reason == LV_REASON_CAPACITY &&
         d.detail != NULL &&
         strcmp(d.detail, LVMPS_DETAIL_UNIT_CAPACITY) == 0 &&
         s0.units == 1u && s1.units == 1u &&
         s1.registrations == s0.registrations &&
         s1.capacity_rejects == 1u;
    if (ok) {
        lv_err g = m3u_get(&e, "c.a", 1u, &got);
        ok = g == LV_OK && got.content_hash == ra.content_hash;
    }
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_POOL_FULL");
}

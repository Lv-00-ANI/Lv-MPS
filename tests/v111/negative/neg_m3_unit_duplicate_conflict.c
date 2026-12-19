/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* MPS-21 negative: re-registering the same (unit_id, unit_version) with
 * different canonical content is unit.duplicate / VERSION_MISMATCH; the old
 * immutable record is retained unchanged. */
#include "unit/m3_unit_test_util.h"

int main(void)
{
    m3u_env e;
    m3u_unit u;
    m3u_unit bad;
    lv_unit_record first;
    lv_unit_record got;
    lv_unit_stats s0;
    lv_unit_stats s1;
    lv_diag d;
    lv_err err;
    int ok;
    if (m3u_start(&e) != LV_OK) {
        return 0;
    }
    m3u_atomic(&u, 7u, "dup", 1u, 1u, 0x600u, "dup.op");
    if (m3u_reg(&e, &u, &first) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    bad = u;
    m3u_done(&bad);
    bad.decl.expected_reachable_hash = 0x55u;
    memset(&d, 0, sizeof(d));
    (void)m3u_stats(&e, &s0);
    err = e.ops->register_unit(e.ops->ctx, &bad.decl, &got, &d);
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_TYPE_MISMATCH &&
         d.reason == LV_REASON_VERSION_MISMATCH && d.detail != NULL &&
         strcmp(d.detail, LVMPS_DETAIL_UNIT_DUPLICATE) == 0 &&
         s1.units == 1u && s1.registrations == 1u &&
         s1.duplicate_rejects == 1u;
    if (ok) {
        lv_unit_record after;
        lv_err g = m3u_get(&e, "dup", 1u, &after);
        ok = g == LV_OK && after.content_hash == first.content_hash &&
             after.expected_reachable_hash == 0u;
    }
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_TYPE_MISMATCH");
}

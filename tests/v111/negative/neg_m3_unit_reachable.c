/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* MPS-21 negative: expected_reachable_hash that does not match the computed
 * reachable set is rejected with unit.reachable; no layer is reported. */
#include "unit/m3_unit_test_util.h"

int main(void)
{
    m3u_env e;
    m3u_unit u;
    lv_unit_record reg_rec;
    lv_unit_record got;
    lv_unit_key key;
    lv_unit_stats s0;
    lv_unit_stats s1;
    lv_diag d;
    lv_err err;
    int ok;
    if (m3u_start(&e) != LV_OK) {
        return 0;
    }
    m3u_atomic(&u, 7u, "X.bad", 1u, 1u, 0x511u, "xb.op");
    u.decl.expected_reachable_hash = 0x12345678u;
    m3u_done(&u);
    if (m3u_reg(&e, &u, &reg_rec) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.unit_id = "X.bad";
    key.unit_version = 1u;
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    memset(&d, 0, sizeof(d));
    (void)m3u_stats(&e, &s0);
    err = e.ops->get_unit(e.ops->ctx, &key, &got, &d);
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_TYPE_MISMATCH && d.reason == LV_REASON_TYPE_MISMATCH &&
         d.detail != NULL &&
         strcmp(d.detail, LVMPS_DETAIL_UNIT_REACHABLE) == 0 &&
         got.layer_valid == 0u && got.reachable_hash == 0u &&
         s0.units == 1u && s1.units == 1u &&
         s1.reachable_rejects == 1u;
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_TYPE_MISMATCH");
}

/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* MPS-21 negative: an edge whose target unit is not registered is rejected at
 * analysis (register accepts forward references) with unit.unknown_target. */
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
    m3u_atomic(&u, 7u, "S.ghost", 1u, 1u, 0x43u, "sg.op");
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "ghost", 3u, 5u, 0u, 0u);
    m3u_done(&u);
    if (m3u_reg(&e, &u, &reg_rec) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.unit_id = "S.ghost";
    key.unit_version = 1u;
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    memset(&d, 0, sizeof(d));
    (void)m3u_stats(&e, &s0);
    err = e.ops->get_unit(e.ops->ctx, &key, &got, &d);
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
         d.detail != NULL &&
         strcmp(d.detail, LVMPS_DETAIL_UNIT_UNKNOWN_TARGET) == 0 &&
         got.layer_valid == 0u && got.content_hash == reg_rec.content_hash &&
         s1.units == 1u && s1.registrations == 1u &&
         s1.target_rejects == 1u;
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_NOT_READY");
}

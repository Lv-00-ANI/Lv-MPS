/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* MPS-21 negative: a non-zero target_content_hash pin that differs from the
 * registered target's content hash is rejected with unit.edge. */
#include "unit/m3_unit_test_util.h"

int main(void)
{
    m3u_env e;
    m3u_unit t;
    m3u_unit s;
    lv_unit_record rt;
    lv_unit_record rs;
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
    m3u_atomic(&t, 7u, "T.pin", 1u, 1u, 0x61u, "tp.op");
    if (m3u_reg(&e, &t, &rt) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    m3u_atomic(&s, 7u, "S.pin", 1u, 1u, 0x63u, "sp.op");
    (void)m3u_edge(&s, (uint32_t)LV_UNIT_EDGE_REFERENCES, "T.pin", 1u, 1u, 0u, rt.content_hash ^ 1u);
    m3u_done(&s);
    if (m3u_reg(&e, &s, &rs) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.unit_id = "S.pin";
    key.unit_version = 1u;
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    memset(&d, 0, sizeof(d));
    (void)m3u_stats(&e, &s0);
    err = e.ops->get_unit(e.ops->ctx, &key, &got, &d);
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_TYPE_MISMATCH && d.reason == LV_REASON_TYPE_MISMATCH &&
         d.detail != NULL &&
         strcmp(d.detail, LVMPS_DETAIL_UNIT_EDGE) == 0 &&
         got.layer_valid == 0u && got.content_hash == rs.content_hash &&
         s1.units == 2u && s1.target_rejects == 1u;
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_TYPE_MISMATCH");
}

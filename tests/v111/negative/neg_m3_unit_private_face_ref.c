/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* MPS-21 negative: a REFERENCES edge to a PRIVATE target face is rejected at
 * analysis with unit.private_face; get fills no layer and the registry is
 * unchanged. */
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
    m3u_unit_init(&t, 7u, "T.priv", 1u);
    (void)m3u_face(&t, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC, (uint32_t)LV_UNIT_FACE_DOMAIN, 0x11u, "tp.pub", "tp.pub");
    (void)m3u_face(&t, 2u, (uint32_t)LV_UNIT_FACE_PRIVATE, (uint32_t)LV_UNIT_FACE_DOMAIN, 0x12u, "tp.hid", "tp.hid");
    (void)m3u_entry(&t, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    m3u_done(&t);
    m3u_atomic(&s, 7u, "S.priv", 1u, 1u, 0x13u, "sp.op");
    (void)m3u_edge(&s, (uint32_t)LV_UNIT_EDGE_REFERENCES, "T.priv", 1u, 2u, 0u, 0u);
    m3u_done(&s);
    if (m3u_reg(&e, &t, &rt) != LV_OK || m3u_reg(&e, &s, &rs) != LV_OK) {
        m3u_stop(&e);
        return 0;
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.unit_id = "S.priv";
    key.unit_version = 1u;
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    memset(&d, 0, sizeof(d));
    (void)m3u_stats(&e, &s0);
    err = e.ops->get_unit(e.ops->ctx, &key, &got, &d);
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
         d.detail != NULL &&
         strcmp(d.detail, LVMPS_DETAIL_UNIT_PRIVATE_FACE) == 0 &&
         got.layer_valid == 0u && got.content_hash == rs.content_hash &&
         s0.units == 2u && s1.units == 2u &&
         s1.registrations == s0.registrations;
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_OUT_OF_SCOPE");
}

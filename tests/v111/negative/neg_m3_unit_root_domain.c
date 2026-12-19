/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* MPS-21 negative: binding a DOMAIN face as ROOT (root executes domain
 * computation) is rejected with unit.root_domain and no registration. */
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
    m3u_unit_init(&u, 7u, "rdom", 1u);
    (void)m3u_face(&u, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC, (uint32_t)LV_UNIT_FACE_DOMAIN, 0x900u, "rdom.op", "rdom.op");
    (void)m3u_entry(&u, 1u, (uint32_t)LV_UNIT_ENTRY_ROOT);
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "other", 1u, 1u, 1u, 0u);
    m3u_done(&u);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    memset(&d, 0, sizeof(d));
    (void)m3u_stats(&e, &s0);
    err = e.ops->register_unit(e.ops->ctx, &u.decl, &rec, &d);
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
         d.detail != NULL &&
         strcmp(d.detail, LVMPS_DETAIL_UNIT_ROOT_DOMAIN) == 0 &&
         s0.units == 0u && s1.units == 0u && s1.registrations == 0u;
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_OUT_OF_SCOPE");
}

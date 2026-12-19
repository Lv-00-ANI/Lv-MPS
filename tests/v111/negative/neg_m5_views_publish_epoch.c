/* LVMPS-NEG: reason=E_CONSTRAINT_CHANGED exit=1 side_effect=0 */
/* M5 views negative: publish with a stale expected_epoch is rejected and the
 * committed epoch/view is unchanged (CAS). */
#include "unit/m5_deps_test_util.h"

int main(void)
{
    m5_env e;
    lv_cell_id p, c;
    lv_dep_edge ed;
    lv_dep_provider_publication pub;
    lv_dep_refresh_result rr;
    lv_view_publish_result pr;
    lv_view_info vi;
    lv_err err;

    if (m5_start_direct(&e, 16u, 8u, 8u) != LV_OK) {
        return 2;
    }
    if (m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &p) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &c) != LV_OK) {
        return 2;
    }
    m5_fill_pub(&pub, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                (uint32_t)LV_DEP_PROVIDER_DIRECT, p, 1u);
    m5_fill_edge(&ed, c, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    if (m5_announce(&e, &pub, NULL) != LV_OK ||
        m5_declare(&e, &ed, NULL) != LV_OK ||
        m5_refresh_all(&e, &rr) != LV_OK ||
        m5_publish(&e, c, 0u, 0u, &pr) != LV_OK || pr.new_epoch != 1u) {
        return 2;
    }
    err = m5_publish(&e, c, 0u, 0u, &pr);
    if (err != LV_E_CONSTRAINT_CHANGED ||
        e.diag.reason != LV_REASON_BINDING_STALE || e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_DEP_DETAIL_EPOCH) != 0) {
        m5_stop(&e);
        return 2;
    }
    if (m5_get_view(&e, c, &vi) != LV_OK || vi.epoch != 1u ||
        vi.committed_count != 1u || vi.committed_round != rr.round) {
        m5_stop(&e);
        return 2;
    }
    m5_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_CONSTRAINT_CHANGED side_effect=0\n");
    return 1;
}

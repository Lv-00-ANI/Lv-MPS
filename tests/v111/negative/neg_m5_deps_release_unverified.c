/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M5 views negative: release_retiring without CLEANUP_VERIFIED is rejected
 * and the retiring entry is retained. */
#include "unit/m5_deps_test_util.h"

int main(void)
{
    m5_env e;
    lv_cell_id p, c;
    lv_dep_edge ed;
    lv_dep_provider_publication pub;
    lv_dep_refresh_result rr;
    lv_view_publish_result pr;
    lv_view_entry ents[4];
    lv_dep_change ch;
    size_t n = 0u;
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
        m5_publish(&e, c, 0u, 0u, &pr) != LV_OK) {
        return 2;
    }
    pub.provider_gen = 2u;
    if (m5_announce(&e, &pub, NULL) != LV_OK) {
        return 2;
    }
    m5_fill_provider_change(&ch, M5DU_REALM, "svc", p, 2u);
    if (m5_refresh(&e, &ch, 1u, 0u, &rr, NULL, 0u) != LV_OK ||
        m5_publish(&e, c, 1u, 0u, &pr) != LV_OK || pr.retired_added != 1u) {
        return 2;
    }
    if (m5_list_entries(&e, c, (uint32_t)LV_VIEW_KIND_RETIRING, ents, 4u,
                        &n) != LV_OK || n != 1u) {
        return 2;
    }
    err = m5_release_retiring(&e, c, ents[0].resolution.resolution_id,
                              ents[0].resolution.binding_gen, 0u);
    if (err != LV_E_OUT_OF_SCOPE || e.diag.reason != LV_REASON_OUT_OF_SCOPE ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_DEP_DETAIL_CLEANUP_UNVERIFIED) != 0) {
        m5_stop(&e);
        return 2;
    }
    if (m5_list_entries(&e, c, (uint32_t)LV_VIEW_KIND_RETIRING, ents, 4u,
                        &n) != LV_OK || n != 1u) {
        m5_stop(&e);
        return 2;
    }
    m5_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

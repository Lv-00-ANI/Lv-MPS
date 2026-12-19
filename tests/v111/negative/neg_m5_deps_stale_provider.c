/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M5.A negative: a late provider announcement with a non-advancing
 * provider_gen is rejected; the current publication stays gen2. */
#include "unit/m5_deps_test_util.h"

int main(void)
{
    m5_env e;
    lv_cell_id p, q;
    lv_dep_provider_publication pub, late, got;
    lv_err err;

    if (m5_start_direct(&e, 16u, 8u, 8u) != LV_OK) {
        return 2;
    }
    if (m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &p) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &q) != LV_OK) {
        return 2;
    }
    m5_fill_pub(&pub, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                (uint32_t)LV_DEP_PROVIDER_DIRECT, p, 2u);
    if (m5_announce(&e, &pub, NULL) != LV_OK) {
        return 2;
    }
    m5_fill_pub(&late, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                (uint32_t)LV_DEP_PROVIDER_DIRECT, q, 1u);
    err = m5_announce(&e, &late, NULL);
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    lvmps_diag_clear(&e.diag);
    if (err != LV_E_TYPE_MISMATCH ||
        e.ops->get_provider(e.ops->ctx, M5DU_REALM, "svc", &got, &e.diag) !=
            LV_OK ||
        !m5_cell_eq(got.provider, p) || got.provider_gen != 2u) {
        m5_stop(&e);
        return 2;
    }
    {
        lv_diag d;
        lv_dep_provider_publication again;
        lvmps_diag_clear(&d);
        memset(&again, 0, sizeof(again));
        again.struct_size = (uint32_t)sizeof(again);
        err = e.ops->announce_provider(e.ops->ctx, &late, &again, &d);
        if (err != LV_E_TYPE_MISMATCH || d.detail == NULL ||
            strcmp(d.detail, LVMPS_DEP_DETAIL_PROVIDER_GEN) != 0) {
            m5_stop(&e);
            return 2;
        }
    }
    m5_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

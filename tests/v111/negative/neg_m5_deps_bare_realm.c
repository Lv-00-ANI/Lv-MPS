/* LVMPS-NEG: reason=E_INTERNAL exit=1 side_effect=0 */
/* M5.A negative: a dependency edge with realm == 0 (bare-name equivalent) is
 * rejected with deps.args and creates no edge / no view entry. */
#include "unit/m5_deps_test_util.h"

int main(void)
{
    m5_env e;
    lv_cell_id p, a;
    lv_dep_edge ed;
    lv_deps_stats st;
    lv_err err;

    if (m5_start_direct(&e, 16u, 8u, 8u) != LV_OK) {
        return 2;
    }
    if (m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &p) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &a) != LV_OK) {
        return 2;
    }
    {
        lv_dep_provider_publication pub;
        m5_fill_pub(&pub, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                    (uint32_t)LV_DEP_PROVIDER_DIRECT, p, 1u);
        if (m5_announce(&e, &pub, NULL) != LV_OK) {
            return 2;
        }
    }
    m5_fill_edge(&ed, a, 0u, "svc", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_declare(&e, &ed, NULL);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    {
        lv_diag sd;
        lvmps_diag_clear(&sd);
        if (e.ops->stats(e.ops->ctx, &st, &sd) != LV_OK) {
            return 2;
        }
    }
    if (err != LV_E_INTERNAL || e.diag.reason != LV_REASON_INTERNAL ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_DEP_DETAIL_ARGS) != 0 ||
        st.edges_total != 0u || st.edges_active != 0u) {
        m5_stop(&e);
        return 2;
    }
    m5_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_INTERNAL side_effect=0\n");
    return 1;
}

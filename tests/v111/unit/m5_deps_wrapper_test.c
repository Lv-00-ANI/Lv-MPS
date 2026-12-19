/* M5.A unit (wrapper): loads the real kplug_deps.so via the kernel plugin
 * loader and resolves lvmps_deps_ops_v1 (public export), exercises the ops
 * contract as an external consumer and unloads cleanly.
 */
#include "unit/m5_deps_test_util.h"

int main(void)
{
    m5_env e;
    m5_result r = {0, 0};
    lv_cell_id p, c;
    lv_dep_edge ed, out;
    lv_dep_provider_publication pub, pout;
    lv_dep_refresh_result rr;
    lv_view_info vi;
    lv_view_publish_result pr;
    lv_deps_stats st;
    lv_err err;

    if (m5_start_wrapper(&e) != LV_OK) {
        printf("FAIL wrapper start: %s\n", m5_detail(&e));
        return 2;
    }
    m5_check(&r, "wrapper_ops_exported",
             e.ops != NULL &&
                 e.ops->api_version == LVMPS_DEPS_API_VERSION &&
                 e.ops->struct_size == (uint32_t)sizeof(lv_deps_ops),
             "ops=%p", (const void *)e.ops);
    m5_check(&r, "wrapper_ops_complete",
             e.ops != NULL && e.ops->configure != NULL &&
                 e.ops->declare_edge != NULL &&
                 e.ops->withdraw_edge != NULL && e.ops->get_edge != NULL &&
                 e.ops->list_edges != NULL &&
                 e.ops->announce_provider != NULL &&
                 e.ops->withdraw_provider != NULL &&
                 e.ops->get_provider != NULL &&
                 e.ops->resolve_service != NULL && e.ops->refresh != NULL &&
                 e.ops->get_view != NULL &&
                 e.ops->list_view_entries != NULL &&
                 e.ops->publish_view != NULL &&
                 e.ops->release_retiring != NULL &&
                 e.ops->candidate_index != NULL &&
                 e.ops->actual_refs != NULL && e.ops->stats != NULL,
             "missing ops callback");
    if (m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &p) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &c) != LV_OK) {
        printf("FAIL cells\n");
        return 2;
    }
    m5_fill_pub(&pub, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                (uint32_t)LV_DEP_PROVIDER_DIRECT, p, 1u);
    err = m5_announce(&e, &pub, &pout);
    m5_check(&r, "wrapper_announce", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    m5_fill_edge(&ed, c, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_declare(&e, &ed, &out);
    m5_check(&r, "wrapper_declare", err == LV_OK && out.edge_id != 0u,
             "err=%u detail=%s", err, m5_detail(&e));
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "wrapper_refresh",
             err == LV_OK && rr.satisfied_cells == 1u, "err=%u sat=%u", err,
             rr.satisfied_cells);
    err = m5_get_view(&e, c, &vi);
    m5_check(&r, "wrapper_view_desired",
             err == LV_OK && vi.desired_count == 1u &&
                 vi.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                 vi.epoch == 0u,
             "err=%u dc=%u ds=%u ep=%llu", err, vi.desired_count,
             vi.desired_status, (unsigned long long)vi.epoch);
    err = m5_publish(&e, c, 0u, 0u, &pr);
    m5_check(&r, "wrapper_publish",
             err == LV_OK && pr.published == 1u && pr.new_epoch == 1u &&
                 pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
             "err=%u pub=%u ep=%llu st=%u", err, pr.published,
             (unsigned long long)pr.new_epoch, pr.status);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.ops->stats(e.ops->ctx, &st, &e.diag);
    m5_check(&r, "wrapper_stats",
             err == LV_OK && st.declarations == 1u && st.publishes == 1u &&
                 st.provider_announces == 1u,
             "err=%u dec=%llu pub=%llu ann=%llu", err,
             (unsigned long long)st.declarations,
             (unsigned long long)st.publishes,
             (unsigned long long)st.provider_announces);
    m5_stop(&e);
    return m5_finish(&r, "m5_deps_wrapper");
}

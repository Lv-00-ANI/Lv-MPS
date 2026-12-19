/* M5.A unit: per-Cell views/epochs, committed freeze, CAS publish, mixed-round
 * rejection, parent/child isolation and status distinctions (MPS-36).
 */
#include "unit/m5_deps_test_util.h"

int main(void)
{
    m5_env e;
    m5_result r = {0, 0};
    lv_cell_id p, c, d, z;
    lv_dep_edge ed, out, dz;
    lv_dep_provider_publication pub;
    lv_dep_refresh_result rr;
    lv_view_info vi;
    lv_view_publish_result pr;
    lv_view_entry ents[4];
    lv_deps_service *st;
    deps_view *cv;
    lv_dep_change ch;
    size_t n;
    lv_err err;
    uint64_t desired_round_c;

    if (m5_start_direct(&e, 64u, 32u, 32u) != LV_OK) {
        printf("FAIL setup\n");
        return 2;
    }
    if (m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &p) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &c) != LV_OK ||
        m5_add_cell(&e, c, &d) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &z) != LV_OK) {
        printf("FAIL cells\n");
        return 2;
    }
    m5_fill_pub(&pub, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                (uint32_t)LV_DEP_PROVIDER_DIRECT, p, 1u);
    err = m5_announce(&e, &pub, NULL);
    m5_check(&r, "announce", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    m5_fill_edge(&ed, c, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_declare(&e, &ed, &out);
    m5_check(&r, "declare_parent", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    ed.consumer = d;
    err = m5_declare(&e, &ed, NULL);
    m5_check(&r, "declare_child", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "refresh_all", err == LV_OK && rr.satisfied_cells == 2u,
             "err=%u sat=%u detail=%s", err, rr.satisfied_cells,
             m5_detail(&e));
    /* publish parent only; child keeps its own epoch/committed */
    err = m5_publish(&e, c, 0u, 0u, &pr);
    m5_check(&r, "publish_parent_epoch1",
             err == LV_OK && pr.published == 1u && pr.new_epoch == 1u &&
                 pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
             "err=%u ep=%llu st=%u detail=%s", err,
             (unsigned long long)pr.new_epoch, pr.status, m5_detail(&e));
    err = m5_get_view(&e, c, &vi);
    m5_check(&r, "parent_committed_epoch1",
             err == LV_OK && vi.epoch == 1u && vi.committed_count == 1u &&
                 vi.status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                 vi.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
             "err=%u epoch=%llu cc=%u st=%u ds=%u", err,
             (unsigned long long)vi.epoch, vi.committed_count, vi.status,
             vi.desired_status);
    err = m5_get_view(&e, d, &vi);
    m5_check(&r, "child_not_overwritten_by_parent",
             err == LV_OK && vi.epoch == 0u && vi.committed_count == 0u &&
                 vi.desired_count == 1u && vi.desired_round == rr.round &&
                 vi.status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED &&
                 vi.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
             "err=%u epoch=%llu cc=%u dc=%u dr=%llu st=%u ds=%u", err,
             (unsigned long long)vi.epoch, vi.committed_count,
             vi.desired_count, (unsigned long long)vi.desired_round, vi.status,
             vi.desired_status);
    err = m5_publish(&e, d, 0u, 0u, &pr);
    m5_check(&r, "publish_child_own_epoch",
             err == LV_OK && pr.published == 1u && pr.new_epoch == 1u &&
                 pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
             "err=%u pub=%u ep=%llu", err, pr.published,
             (unsigned long long)pr.new_epoch);
    /* refresh with provider gen2: desired of c/d update, committed frozen */
    pub.provider_gen = 2u;
    err = m5_announce(&e, &pub, NULL);
    m5_check(&r, "announce_gen2", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    m5_fill_provider_change(&ch, M5DU_REALM, "svc", p, 2u);
    err = m5_refresh(&e, &ch, 1u, 0u, &rr, NULL, 0u);
    m5_check(&r, "refresh_provider_gen2",
             err == LV_OK && rr.affected_count == 2u && rr.round != 0u,
             "err=%u aff=%u", err, rr.affected_count);
    err = m5_get_view(&e, c, &vi);
    desired_round_c = vi.desired_round;
    m5_check(&r, "committed_frozen_after_refresh",
             err == LV_OK && vi.epoch == 1u && vi.committed_round == 1u &&
                 vi.desired_round > 1u && vi.committed_count == 1u &&
                 vi.desired_count == 1u,
             "err=%u epoch=%llu cr=%llu dr=%llu", err,
             (unsigned long long)vi.epoch,
             (unsigned long long)vi.committed_round,
             (unsigned long long)vi.desired_round);
    err = m5_list_entries(&e, c, (uint32_t)LV_VIEW_KIND_COMMITTED, ents, 4u,
                          &n);
    m5_check(&r, "committed_entries_still_gen1",
             err == LV_OK && n == 1u &&
                 ents[0].resolution.provider_gen == 1u &&
                 ents[0].view_epoch == 1u,
             "err=%u n=%zu pgen=%llu", err, n,
             (unsigned long long)ents[0].resolution.provider_gen);
    /* publish CAS errors leave the committed view untouched */
    err = m5_publish(&e, c, 0u, 0u, &pr);
    m5_check(&r, "publish_stale_epoch_rejected",
             err == LV_E_CONSTRAINT_CHANGED &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_EPOCH) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    err = m5_publish(&e, c, 1u, desired_round_c - 1u, &pr);
    m5_check(&r, "publish_wrong_explicit_round_rejected",
             err == LV_E_CONSTRAINT_CHANGED &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_ROUND) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    err = m5_get_view(&e, c, &vi);
    m5_check(&r, "cas_failure_zero_change",
             err == LV_OK && vi.epoch == 1u && vi.committed_round == 1u &&
                 vi.committed_count == 1u,
             "err=%u epoch=%llu cr=%llu cc=%u", err,
             (unsigned long long)vi.epoch,
             (unsigned long long)vi.committed_round, vi.committed_count);
    /* mixed-round desired is rejected without mutation (tamper internal
     * round to simulate a corrupt/stale producer) */
    st = (lv_deps_service *)e.svc;
    cv = deps_view_find(st, c);
    m5_check(&r, "internal_view_found", cv != NULL && cv->desired_count == 1u,
             "cv=%p", (const void *)cv);
    if (cv != NULL && cv->desired_count == 1u) {
        cv->desired[0].res.round = UINT64_C(999);
        err = m5_publish(&e, c, 1u, 0u, &pr);
        m5_check(&r, "publish_mixed_round_rejected",
                 err == LV_E_TYPE_MISMATCH &&
                     strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_MIXED_ROUND) == 0,
                 "err=%u detail=%s", err, m5_detail(&e));
        cv->desired[0].res.round = desired_round_c;
        err = m5_get_view(&e, c, &vi);
        m5_check(&r, "mixed_round_failure_zero_change",
                 err == LV_OK && vi.epoch == 1u && vi.committed_count == 1u,
                 "err=%u epoch=%llu", err, (unsigned long long)vi.epoch);
    }
    /* correct publish: epoch 2, old gen1 moved to retiring; child unchanged */
    err = m5_publish(&e, c, 1u, desired_round_c, &pr);
    m5_check(&r, "publish_epoch2",
             err == LV_OK && pr.published == 1u && pr.new_epoch == 2u &&
                 pr.round == desired_round_c && pr.retired_added == 1u &&
                 pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
             "err=%u pub=%u ep=%llu retired=%u detail=%s", err, pr.published,
             (unsigned long long)pr.new_epoch, pr.retired_added,
             m5_detail(&e));
    err = m5_get_view(&e, c, &vi);
    m5_check(&r, "parent_epoch2_retiring",
             err == LV_OK && vi.epoch == 2u && vi.retiring_count == 1u &&
                 vi.committed_round == desired_round_c &&
                 vi.cycle_source == 0u,
             "err=%u epoch=%llu ret=%u cr=%llu", err,
             (unsigned long long)vi.epoch, vi.retiring_count,
             (unsigned long long)vi.committed_round);
    err = m5_get_view(&e, d, &vi);
    m5_check(&r, "child_epoch1_still_frozen",
             err == LV_OK && vi.epoch == 1u && vi.retiring_count == 0u &&
                 vi.committed_round == 1u && vi.committed_count == 1u,
             "err=%u epoch=%llu ret=%u cr=%llu", err,
             (unsigned long long)vi.epoch, vi.retiring_count,
             (unsigned long long)vi.committed_round);
    err = m5_announce(&e, &pub, NULL);
    err = m5_publish(&e, c, 2u, 0u, &pr);
    m5_check(&r, "publish_noop_same_round",
             err == LV_OK && pr.published == 0u && pr.new_epoch == 2u &&
                 pr.old_epoch == 2u,
             "err=%u pub=%u ep=%llu", err, pr.published,
             (unsigned long long)pr.new_epoch);
    /* empty vs unsatisfied distinction and status transitions */
    err = m5_get_view(&e, z, &vi);
    m5_check(&r, "empty_view_is_not_failure",
             err == LV_OK && vi.epoch == 0u && vi.declared_edges == 0u &&
                 vi.status == (uint32_t)LV_VIEW_STATUS_EMPTY &&
                 vi.desired_status == (uint32_t)LV_VIEW_STATUS_EMPTY &&
                 vi.desired_count == 0u && vi.committed_count == 0u,
             "err=%u st=%u ds=%u decl=%u", err, vi.status, vi.desired_status,
             vi.declared_edges);
    m5_fill_edge(&dz, z, M5DU_REALM, "absent", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_declare(&e, &dz, NULL);
    m5_check(&r, "declare_unresolved_for_z", err == LV_OK, "err=%u", err);
    err = m5_get_view(&e, z, &vi);
    m5_check(&r, "declared_before_refresh_unsatisfied",
             err == LV_OK && vi.epoch == 0u && vi.declared_edges == 1u &&
                 vi.desired_count == 0u && vi.desired_round == 0u &&
                 vi.status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED &&
                 vi.desired_status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED,
             "err=%u st=%u ds=%u dr=%llu", err, vi.status, vi.desired_status,
             (unsigned long long)vi.desired_round);
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "refresh_z", err == LV_OK && rr.unsatisfied_cells >= 1u,
             "err=%u unsat=%u", err, rr.unsatisfied_cells);
    err = m5_publish(&e, z, 0u, 0u, &pr);
    m5_check(&r, "publish_unsatisfied_allowed_not_satisfied",
             err == LV_OK && pr.published == 1u &&
                 pr.status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED,
             "err=%u pub=%u st=%u detail=%s", err, pr.published, pr.status,
             m5_detail(&e));
    err = m5_list_entries(&e, c, (uint32_t)LV_VIEW_KIND_COMMITTED, NULL, 0u,
                          &n);
    m5_check(&r, "list_short_buffer_reports_total",
             err == LV_E_ARENA_FULL && n == 1u &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_LIST) == 0,
             "err=%u n=%zu detail=%s", err, n, m5_detail(&e));
    err = m5_list_entries(&e, c, (uint32_t)LV_VIEW_KIND_COMMITTED, ents, 1u,
                          &n);
    m5_check(&r, "list_committed_ok", err == LV_OK && n == 1u &&
                                          ents[0].view_epoch == 2u,
             "err=%u n=%zu epoch=%llu", err, n,
             (unsigned long long)ents[0].view_epoch);
    m5_stop(&e);
    return m5_finish(&r, "m5_views_epoch");
}

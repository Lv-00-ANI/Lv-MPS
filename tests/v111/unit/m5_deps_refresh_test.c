/* M5.A unit: incremental refresh closure (candidate + actual-ref indexes,
 * provider/backend propagation, change-key dedup), stable proxy identity,
 * identity sensitivity, wait cycles with chains, publish/retiring/actual_refs
 * and release_retiring (MPS-10/36/37).
 */
#include "unit/m5_deps_test_util.h"

int main(void)
{
    m5_env e;
    m5_result r = {0, 0};
    lv_cell_id p, q1, q2, b, c1, c2, c3, x, y;
    lv_dep_edge e_c1, e_c2, e_c3, e_b1, e_b2, e_h, e_x, e_y;
    lv_dep_edge o_c1, o_c2, o_c3, o_b1, o_b2, o_h, o_x, o_y;
    lv_dep_provider_publication pub, bp, hp, out;
    lv_dep_refresh_result rr;
    lv_view_info vi;
    lv_view_publish_result pr;
    lv_view_entry ents[4];
    lv_dep_actual_ref refs[4];
    lv_dep_ref_query rq;
    lv_dep_change ch[3];
    const char *caps_read[1] = {"read"};
    const char *caps_serve[1] = {"serve"};
    lv_err err;
    uint64_t c1_res_first, c1_gen_first;
    uint64_t b1_res, b1_bgen, b2_res, b2_bgen;
    size_t n;

    if (m5_start_direct(&e, 128u, 32u, 32u) != LV_OK) {
        printf("FAIL setup\n");
        return 2;
    }
    if (m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &p) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &q1) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &q2) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &b) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &c1) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &c2) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &c3) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &x) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &y) != LV_OK) {
        printf("FAIL cells\n");
        return 2;
    }
    /* Realm R, key svc: provider P gen1, consumers c1/c2; c3 waits on other */
    m5_fill_pub(&pub, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                (uint32_t)LV_DEP_PROVIDER_DIRECT, p, 1u);
    pub.capabilities = caps_read;
    pub.capability_count = 1u;
    err = m5_announce(&e, &pub, &out);
    m5_check(&r, "announce_gen1", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    m5_fill_edge(&e_c1, c1, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    e_c1.required_capabilities = caps_read;
    e_c1.required_capability_count = 1u;
    e_c2 = e_c1;
    e_c2.consumer = c2;
    m5_fill_edge(&e_c3, c3, M5DU_REALM, "other", "m5.other", M5DU_PROTO_HASH_B,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_declare(&e, &e_c1, &o_c1);
    m5_check(&r, "declare_c1", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_declare(&e, &e_c2, &o_c2);
    m5_check(&r, "declare_c2", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_declare(&e, &e_c3, &o_c3);
    m5_check(&r, "declare_c3", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    /* refresh ALL: closure = c1,c2,c3; c3 does not affect c1/c2 */
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "refresh_all",
             err == LV_OK && rr.affected_count == 3u && rr.round == 1u &&
                 rr.changed_count == 3u && rr.satisfied_cells == 2u &&
                 rr.unsatisfied_cells == 1u,
             "err=%u aff=%u round=%llu changed=%u sat=%u unsat=%u detail=%s",
             err, rr.affected_count, (unsigned long long)rr.round,
             rr.changed_count, rr.satisfied_cells, rr.unsatisfied_cells,
             m5_detail(&e));
    err = m5_get_view(&e, c1, &vi);
    m5_check(&r, "view_c1_before_publish",
             err == LV_OK && vi.epoch == 0u && vi.desired_round == 1u &&
                 vi.desired_count == 1u && vi.committed_count == 0u &&
                 vi.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                 vi.status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED,
             "err=%u epoch=%llu dr=%llu dc=%u ds=%u st=%u", err,
             (unsigned long long)vi.epoch, (unsigned long long)vi.desired_round,
             vi.desired_count, vi.desired_status, vi.status);
    /* publish c1 epoch 0 -> 1 */
    err = m5_publish(&e, c1, 0u, 0u, &pr);
    m5_check(&r, "publish_c1_epoch1",
             err == LV_OK && pr.published == 1u && pr.old_epoch == 0u &&
                 pr.new_epoch == 1u && pr.round == 1u &&
                 pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                 pr.retired_added == 0u && pr.retired_dropped == 0u,
             "err=%u pub=%u epoch=%llu->%llu status=%u detail=%s", err,
             pr.published, (unsigned long long)pr.old_epoch,
             (unsigned long long)pr.new_epoch, pr.status, m5_detail(&e));
    err = m5_publish(&e, c1, 1u, 0u, &pr);
    m5_check(&r, "publish_c1_noop",
             err == LV_OK && pr.published == 0u && pr.new_epoch == 1u &&
                 pr.old_epoch == 1u,
             "err=%u pub=%u epoch=%llu detail=%s", err, pr.published,
             (unsigned long long)pr.new_epoch, m5_detail(&e));
    /* provider gen2: refresh keeps c3 untouched, committed view frozen */
    pub.provider_gen = 2u;
    err = m5_announce(&e, &pub, &out);
    m5_check(&r, "announce_gen2", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    m5_fill_provider_change(&ch[0], M5DU_REALM, "svc", p, 2u);
    err = m5_refresh(&e, ch, 1u, 0u, &rr, NULL, 0u);
    m5_check(&r, "refresh_provider_gen2",
             err == LV_OK && rr.affected_count == 2u && rr.round == 2u &&
                 rr.changed_count == 2u && rr.changes_received == 1u &&
                 rr.changes_unique == 1u && rr.changes_collapsed == 0u &&
                 rr.satisfied_cells == 2u,
             "err=%u aff=%u round=%llu changed=%u recv=%u uniq=%u detail=%s",
             err, rr.affected_count, (unsigned long long)rr.round,
             rr.changed_count, rr.changes_received, rr.changes_unique,
             m5_detail(&e));
    err = m5_get_view(&e, c3, &vi);
    m5_check(&r, "unaffected_c3_round_kept",
             err == LV_OK && vi.desired_round == 1u && vi.epoch == 0u,
             "err=%u dr=%llu epoch=%llu", err,
             (unsigned long long)vi.desired_round,
             (unsigned long long)vi.epoch);
    err = m5_get_view(&e, c1, &vi);
    m5_check(&r, "c1_committed_frozen_before_publish",
             err == LV_OK && vi.epoch == 1u && vi.committed_round == 1u &&
                 vi.desired_round == 2u && vi.committed_count == 1u,
             "err=%u epoch=%llu cr=%llu dr=%llu cc=%u", err,
             (unsigned long long)vi.epoch,
             (unsigned long long)vi.committed_round,
             (unsigned long long)vi.desired_round, vi.committed_count);
    err = m5_list_entries(&e, c1, (uint32_t)LV_VIEW_KIND_COMMITTED, ents, 4u,
                          &n);
    m5_check(&r, "committed_entry_still_gen1",
             err == LV_OK && n == 1u &&
                 ents[0].resolution.provider_gen == 1u &&
                 ents[0].resolution.binding_gen == 1u &&
                 ents[0].state == (uint32_t)LV_DEP_STATE_SATISFIED,
             "err=%u n=%zu prov_gen=%llu bgen=%llu", err, n,
             (unsigned long long)ents[0].resolution.provider_gen,
             (unsigned long long)ents[0].resolution.binding_gen);
    err = m5_list_entries(&e, c1, (uint32_t)LV_VIEW_KIND_DESIRED, ents, 4u,
                          &n);
    c1_res_first = n > 0u ? ents[0].resolution.resolution_id : 0u;
    c1_gen_first = n > 0u ? ents[0].resolution.binding_gen : 0u;
    m5_check(&r, "desired_entry_gen2_advances_binding",
             err == LV_OK && n == 1u &&
                 ents[0].resolution.provider_gen == 2u && c1_gen_first == 2u &&
                 ents[0].resolution.resolution_id != 0u &&
                 ents[0].resolution.round == 2u,
             "err=%u n=%zu prov_gen=%llu bgen=%llu rid=%llu round=%llu", err,
             n, (unsigned long long)ents[0].resolution.provider_gen,
             (unsigned long long)c1_gen_first,
             (unsigned long long)c1_res_first,
             (unsigned long long)ents[0].resolution.round);
    /* publish round2: old gen1 moves to retiring, actual_refs shows both */
    err = m5_publish(&e, c1, 1u, 2u, &pr);
    m5_check(&r, "publish_c1_epoch2_retires_gen1",
             err == LV_OK && pr.published == 1u && pr.new_epoch == 2u &&
                 pr.round == 2u && pr.retired_added == 1u &&
                 pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
             "err=%u pub=%u epoch=%llu round=%llu retired=%u status=%u", err,
             pr.published, (unsigned long long)pr.new_epoch,
             (unsigned long long)pr.round, pr.retired_added, pr.status);
    err = m5_list_entries(&e, c1, (uint32_t)LV_VIEW_KIND_RETIRING, ents, 4u,
                          &n);
    m5_check(&r, "retiring_old_gen_preserved",
             err == LV_OK && n == 1u &&
                 ents[0].state == (uint32_t)LV_DEP_STATE_RETIRING &&
                 ents[0].resolution.state ==
                     (uint32_t)LV_DEP_STATE_RETIRING &&
                 ents[0].resolution.provider_gen == 1u &&
                 ents[0].resolution.binding_gen == 1u &&
                 ents[0].view_epoch == 1u &&
                 ents[0].resolution.state_detail == NULL,
             "err=%u n=%zu state=%u pgen=%llu bgen=%llu vep=%llu", err, n,
             ents[0].state, (unsigned long long)ents[0].resolution.provider_gen,
             (unsigned long long)ents[0].resolution.binding_gen,
             (unsigned long long)ents[0].view_epoch);
    memset(&rq, 0, sizeof(rq));
    rq.struct_size = (uint32_t)sizeof(rq);
    rq.provider = p;
    rq.provider_gen = 1u;
    err = e.ops->actual_refs(e.ops->ctx, &rq, refs, 4u, &n, &e.diag);
    m5_check(&r, "actual_refs_gen1_returns_retiring",
             err == LV_OK && n == 1u &&
                 refs[0].placement == (uint32_t)LV_VIEW_KIND_RETIRING &&
                 refs[0].state == (uint32_t)LV_DEP_STATE_RETIRING &&
                 refs[0].provider_gen == 1u && refs[0].binding_gen == 1u &&
                 m5_cell_eq(refs[0].consumer, c1) &&
                 strcmp(refs[0].service_key, "svc") == 0,
             "err=%u n=%zu place=%u state=%u pgen=%llu detail=%s", err, n,
             refs[0].placement, refs[0].state,
             (unsigned long long)refs[0].provider_gen, m5_detail(&e));
    rq.provider_gen = 2u;
    err = e.ops->actual_refs(e.ops->ctx, &rq, refs, 4u, &n, &e.diag);
    m5_check(&r, "actual_refs_gen2_returns_committed",
             err == LV_OK && n == 1u &&
                 refs[0].placement == (uint32_t)LV_VIEW_KIND_COMMITTED &&
                 refs[0].provider_gen == 2u && refs[0].binding_gen == 2u &&
                 refs[0].view_epoch == 2u,
             "err=%u n=%zu place=%u pgen=%llu bgen=%llu", err, n,
             refs[0].placement, (unsigned long long)refs[0].provider_gen,
             (unsigned long long)refs[0].binding_gen);
    /* actual_refs rejects bare provider_gen 0 */
    rq.provider_gen = 0u;
    err = e.ops->actual_refs(e.ops->ctx, &rq, refs, 4u, &n, &e.diag);
    m5_check(&r, "actual_refs_zero_gen_rejected",
             err == LV_E_INTERNAL &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_ARGS) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    /* release_retiring requires verified cleanup and the old binding gen */
    err = m5_release_retiring(&e, c1, ents[0].resolution.resolution_id, 1u,
                              0u);
    m5_check(&r, "release_unverified_rejected",
             err == LV_E_OUT_OF_SCOPE &&
                 strcmp(m5_detail(&e),
                        LVMPS_DEP_DETAIL_CLEANUP_UNVERIFIED) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    err = m5_release_retiring(&e, c1, ents[0].resolution.resolution_id, 99u,
                              (uint32_t)LV_DEPS_RELEASE_CLEANUP_VERIFIED);
    m5_check(&r, "release_wrong_gen_rejected",
             err == LV_E_STALE_HANDLE &&
                 strcmp(m5_detail(&e),
                        LVMPS_DEP_DETAIL_RESOLUTION_UNKNOWN) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    err = m5_release_retiring(&e, c1, ents[0].resolution.resolution_id, 1u,
                              (uint32_t)LV_DEPS_RELEASE_CLEANUP_VERIFIED);
    m5_check(&r, "release_verified_ok", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_release_retiring(&e, c1, ents[0].resolution.resolution_id, 1u,
                              (uint32_t)LV_DEPS_RELEASE_CLEANUP_VERIFIED);
    m5_check(&r, "release_twice_rejected",
             err == LV_E_STALE_HANDLE &&
                 strcmp(m5_detail(&e),
                        LVMPS_DEP_DETAIL_RESOLUTION_UNKNOWN) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    /* dedup + no-match + affected short buffer */
    pub.provider_gen = 3u;
    err = m5_announce(&e, &pub, &out);
    m5_check(&r, "announce_gen3", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    m5_fill_provider_change(&ch[0], M5DU_REALM, "svc", p, 3u);
    ch[1] = ch[0];
    err = m5_refresh(&e, ch, 2u, 0u, &rr, NULL, 0u);
    m5_check(&r, "refresh_dedup_changes",
             err == LV_OK && rr.changes_received == 2u &&
                 rr.changes_unique == 1u && rr.changes_collapsed == 1u &&
                 rr.affected_count == 2u,
             "err=%u recv=%u uniq=%u collapsed=%u aff=%u", err,
             rr.changes_received, rr.changes_unique, rr.changes_collapsed,
             rr.affected_count);
    m5_fill_provider_change(&ch[0], M5DU_REALM, "nokey", (lv_cell_id){0, 0, 0},
                            0u);
    err = m5_refresh(&e, ch, 1u, 0u, &rr, NULL, 0u);
    m5_check(&r, "refresh_no_match_round_zero",
             err == LV_OK && rr.affected_count == 0u && rr.round == 0u &&
                 rr.changed_count == 0u && rr.changes_unique == 1u,
             "err=%u aff=%u round=%llu changed=%u detail=%s", err,
             rr.affected_count, (unsigned long long)rr.round,
             rr.changed_count, m5_detail(&e));
    {
        lv_cell_id aff[4];
        err = m5_refresh(&e, NULL, 0u, (uint32_t)LV_DEP_REFRESH_ALL, &rr, aff,
                         1u);
        m5_check(&r, "refresh_short_affected_is_not_error",
                 err == LV_OK && rr.affected_count == 3u &&
                     rr.affected_returned == 1u &&
                     (m5_cell_eq(aff[0], c1) || m5_cell_eq(aff[0], c2) ||
                      m5_cell_eq(aff[0], c3)),
                 "err=%u aff=%u ret=%u detail=%s", err, rr.affected_count,
                 rr.affected_returned, m5_detail(&e));
    }
    /* broker: stable proxy keeps binding for non-sensitive, advances for
     * identity-sensitive; backend identity exposed when visible */
    m5_fill_pub(&bp, M5DU_REALM, "bkey", "m5.broker", M5DU_PROTO_HASH_C,
                (uint32_t)LV_DEP_PROVIDER_BROKER, b, 1u);
    bp.capabilities = caps_serve;
    bp.capability_count = 1u;
    bp.backend = q1;
    bp.backend_gen = 1u;
    bp.backend_visible = 1u;
    bp.flags = (uint32_t)LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED;
    m5_mark_evidence(&bp.evidence);
    err = m5_announce(&e, &bp, &out);
    m5_check(&r, "announce_broker_visible", err == LV_OK, "err=%u detail=%s",
             err, m5_detail(&e));
    m5_fill_edge(&e_b1, c1, M5DU_REALM, "bkey", "m5.broker", M5DU_PROTO_HASH_C,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    m5_fill_edge(&e_b2, c2, M5DU_REALM, "bkey", "m5.broker", M5DU_PROTO_HASH_C,
                 (uint32_t)(LV_DEP_EDGE_FLAG_REQUIRED |
                            LV_DEP_EDGE_FLAG_IDENTITY_SENSITIVE));
    err = m5_declare(&e, &e_b1, &o_b1);
    m5_check(&r, "declare_b1", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_declare(&e, &e_b2, &o_b2);
    m5_check(&r, "declare_b2", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "refresh_broker_satisfied",
             err == LV_OK && rr.satisfied_cells >= 2u,
             "err=%u sat=%u detail=%s", err, rr.satisfied_cells,
             m5_detail(&e));
    err = m5_list_entries(&e, c1, (uint32_t)LV_VIEW_KIND_DESIRED, ents, 4u,
                          &n);
    b1_res = 0u;
    b1_bgen = 0u;
    {
        size_t i;
        for (i = 0u; i < n; ++i) {
            if (ents[i].resolution.edge_id == o_b1.edge_id) {
                b1_res = ents[i].resolution.resolution_id;
                b1_bgen = ents[i].resolution.binding_gen;
                m5_check(&r, "c1_broker_binding",
                         ents[i].state ==
                                 (uint32_t)LV_DEP_STATE_SATISFIED &&
                             ents[i].resolution.backend_gen == 1u &&
                             ents[i].resolution.backend_visible == 1u &&
                             m5_cell_eq(ents[i].resolution.backend, q1),
                         "state=%u bgen=%llu vis=%u", ents[i].state,
                         (unsigned long long)ents[i].resolution.backend_gen,
                         ents[i].resolution.backend_visible);
            }
        }
    }
    err = m5_list_entries(&e, c2, (uint32_t)LV_VIEW_KIND_DESIRED, ents, 4u,
                          &n);
    b2_res = 0u;
    b2_bgen = 0u;
    {
        size_t i;
        for (i = 0u; i < n; ++i) {
            if (ents[i].resolution.edge_id == o_b2.edge_id) {
                b2_res = ents[i].resolution.resolution_id;
                b2_bgen = ents[i].resolution.binding_gen;
            }
        }
    }
    m5_check(&r, "broker_initial_bindings",
             b1_res != 0u && b1_bgen == 1u && b2_res != 0u && b2_bgen == 1u,
             "b1=%llu/%llu b2=%llu/%llu", (unsigned long long)b1_res,
             (unsigned long long)b1_bgen, (unsigned long long)b2_res,
             (unsigned long long)b2_bgen);
    /* backend switch q1 gen1 -> q2 gen2, same provider/gen, revalidated */
    bp.backend = q2;
    bp.backend_gen = 2u;
    bp.flags = (uint32_t)LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED;
    m5_mark_evidence(&bp.evidence);
    err = m5_announce(&e, &bp, &out);
    m5_check(&r, "announce_broker_backend_switch", err == LV_OK,
             "err=%u detail=%s", err, m5_detail(&e));
    m5_fill_provider_change(&ch[0], M5DU_REALM, "bkey", b, 1u);
    err = m5_refresh(&e, ch, 1u, 0u, &rr, NULL, 0u);
    m5_check(&r, "refresh_broker_backend_switch",
             err == LV_OK && rr.satisfied_cells == 2u,
             "err=%u aff=%u sat=%u detail=%s", err, rr.affected_count,
             rr.satisfied_cells, m5_detail(&e));
    err = m5_list_entries(&e, c1, (uint32_t)LV_VIEW_KIND_DESIRED, ents, 4u,
                          &n);
    {
        size_t i;
        int found = 0;
        for (i = 0u; i < n; ++i) {
            if (ents[i].resolution.edge_id == o_b1.edge_id) {
                found = 1;
                m5_check(&r, "nonsensitive_stable_proxy_keeps_binding",
                         ents[i].resolution.resolution_id == b1_res &&
                             ents[i].resolution.binding_gen == b1_bgen &&
                             m5_cell_eq(ents[i].resolution.backend, q2) &&
                             ents[i].resolution.backend_gen == 2u &&
                             ents[i].resolution.provider_gen == 1u &&
                             m5_cell_eq(ents[i].resolution.provider, b),
                         "rid=%llu bgen=%llu bg=%llu prov_gen=%llu", 
                         (unsigned long long)ents[i].resolution.resolution_id,
                         (unsigned long long)ents[i].resolution.binding_gen,
                         (unsigned long long)ents[i].resolution.backend_gen,
                         (unsigned long long)ents[i].resolution.provider_gen);
            }
        }
        m5_check(&r, "c1_broker_entry_found", found == 1, "found=%d", found);
    }
    err = m5_list_entries(&e, c2, (uint32_t)LV_VIEW_KIND_DESIRED, ents, 4u,
                          &n);
    {
        size_t i;
        int found = 0;
        for (i = 0u; i < n; ++i) {
            if (ents[i].resolution.edge_id == o_b2.edge_id) {
                found = 1;
                m5_check(&r, "sensitive_broker_backend_switch_advances",
                         ents[i].state ==
                                 (uint32_t)LV_DEP_STATE_SATISFIED &&
                             ents[i].resolution.resolution_id != b2_res &&
                             ents[i].resolution.binding_gen == b2_bgen + 1u &&
                             m5_cell_eq(ents[i].resolution.backend, q2) &&
                             ents[i].resolution.backend_gen == 2u,
                         "rid=%llu old=%llu bgen=%llu", 
                         (unsigned long long)ents[i].resolution.resolution_id,
                         (unsigned long long)b2_res,
                         (unsigned long long)ents[i].resolution.binding_gen);
            }
        }
        m5_check(&r, "c2_broker_entry_found", found == 1, "found=%d", found);
    }
    /* hidden broker backend: identity-sensitive consumer UNRESOLVABLE */
    m5_fill_pub(&hp, M5DU_REALM, "hkey", "m5.hidden", UINT64_C(0x4004),
                (uint32_t)LV_DEP_PROVIDER_BROKER, b, 1u);
    hp.backend = q1;
    hp.backend_gen = 1u;
    hp.backend_visible = 0u;
    err = m5_announce(&e, &hp, &out);
    m5_check(&r, "announce_hidden_broker", err == LV_OK, "err=%u detail=%s",
             err, m5_detail(&e));
    m5_fill_edge(&e_h, c3, M5DU_REALM, "hkey", "m5.hidden", UINT64_C(0x4004),
                 (uint32_t)(LV_DEP_EDGE_FLAG_REQUIRED |
                            LV_DEP_EDGE_FLAG_IDENTITY_SENSITIVE));
    err = m5_declare(&e, &e_h, &o_h);
    m5_check(&r, "declare_h", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "refresh_hidden_identity_unresolvable",
             err == LV_OK && rr.unresolvable_cells >= 1u,
             "err=%u unres=%u detail=%s", err, rr.unresolvable_cells,
             m5_detail(&e));
    /* wait cycle x <-> y: both become CYCLE with concrete chains */
    m5_fill_pub(&pub, M5DU_REALM, "xsvc", "m5.cy", UINT64_C(0x5005),
                (uint32_t)LV_DEP_PROVIDER_DIRECT, x, 1u);
    err = m5_announce(&e, &pub, &out);
    m5_check(&r, "announce_xsvc", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    m5_fill_pub(&pub, M5DU_REALM, "ysvc", "m5.cy", UINT64_C(0x5005),
                (uint32_t)LV_DEP_PROVIDER_DIRECT, y, 1u);
    err = m5_announce(&e, &pub, &out);
    m5_check(&r, "announce_ysvc", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    m5_fill_edge(&e_x, x, M5DU_REALM, "ysvc", "m5.cy", UINT64_C(0x5005),
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    m5_fill_edge(&e_y, y, M5DU_REALM, "xsvc", "m5.cy", UINT64_C(0x5005),
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_declare(&e, &e_x, &o_x);
    m5_check(&r, "declare_x", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_declare(&e, &e_y, &o_y);
    m5_check(&r, "declare_y", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "refresh_cycle_detected",
             err == LV_OK && rr.cycle_cells == 2u,
             "err=%u cyc=%u aff=%u detail=%s", err, rr.cycle_cells,
             rr.affected_count, m5_detail(&e));
    err = m5_get_view(&e, x, &vi);
    m5_check(&r, "view_x_cycle_chain",
             err == LV_OK &&
                 vi.desired_status == (uint32_t)LV_VIEW_STATUS_CYCLE &&
                 vi.cycle_source == (uint32_t)LV_VIEW_KIND_DESIRED &&
                 vi.cycle_len == 2u && m5_cell_eq(vi.cycle_cells[0], x) &&
                 m5_cell_eq(vi.cycle_cells[1], y) &&
                 vi.cycle_edge_ids[0] == o_x.edge_id &&
                 vi.cycle_edge_ids[1] == o_y.edge_id,
             "err=%u ds=%u src=%u len=%u", err,
             vi.desired_status, vi.cycle_source, vi.cycle_len);
    err = m5_get_view(&e, y, &vi);
    m5_check(&r, "view_y_cycle_chain",
             err == LV_OK &&
                 vi.desired_status == (uint32_t)LV_VIEW_STATUS_CYCLE &&
                 vi.cycle_len == 2u && m5_cell_eq(vi.cycle_cells[0], y) &&
                 m5_cell_eq(vi.cycle_cells[1], x) &&
                 vi.cycle_edge_ids[0] == o_y.edge_id &&
                 vi.cycle_edge_ids[1] == o_x.edge_id,
             "err=%u ds=%u len=%u", err, vi.desired_status, vi.cycle_len);
    err = m5_publish(&e, x, 0u, 0u, &pr);
    m5_check(&r, "publish_cycle_allowed_unsatisfied",
             err == LV_OK && pr.published == 1u &&
                 pr.status == (uint32_t)LV_VIEW_STATUS_CYCLE,
             "err=%u pub=%u status=%u detail=%s", err, pr.published,
             pr.status, m5_detail(&e));
    /* break cycle: withdraw y's edge; y becomes ready, x satisfied */
    err = m5_withdraw_edge(&e, o_y.edge_id, 1u, NULL, NULL);
    m5_check(&r, "withdraw_y_edge", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "refresh_cycle_broken",
             err == LV_OK && rr.cycle_cells == 0u &&
                 rr.satisfied_cells >= 1u,
             "err=%u cyc=%u sat=%u detail=%s", err, rr.cycle_cells,
             rr.satisfied_cells, m5_detail(&e));
    err = m5_get_view(&e, x, &vi);
    m5_check(&r, "view_x_after_break",
             err == LV_OK && vi.desired_status ==
                                 (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                 vi.status == (uint32_t)LV_VIEW_STATUS_CYCLE &&
                 vi.cycle_source == (uint32_t)LV_VIEW_KIND_COMMITTED &&
                 vi.cycle_len == 2u && vi.committed_count == 1u &&
                 m5_cell_eq(vi.cycle_cells[0], x) &&
                 m5_cell_eq(vi.cycle_cells[1], y),
             "err=%u ds=%u st=%u src=%u clen=%u cc=%u", err,
             vi.desired_status, vi.status, vi.cycle_source, vi.cycle_len,
             vi.committed_count);
    /* stats */
    {
        lv_deps_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m5_check(&r, "stats_counters",
                 err == LV_OK && st.refreshes >= 8u &&
                     st.retiring_added == 1u && st.retiring_released == 1u &&
                     st.publishes >= 4u && st.published_epochs >= 3u &&
                     st.backend_switches >= 1u && st.affected_cells > 0u &&
                     st.changed_cells > 0u && st.unsatisfied_states > 0u &&
                     st.conflict_states == 0u &&
                     st.unresolvable_states > 0u,
                 "err=%u refr=%llu pub=%llu ep=%llu ra=%llu rr=%llu cyc=%llu",
                 err, (unsigned long long)st.refreshes,
                 (unsigned long long)st.publishes,
                 (unsigned long long)st.published_epochs,
                 (unsigned long long)st.retiring_added,
                 (unsigned long long)st.retiring_released,
                 (unsigned long long)st.cycle_detections);
    }
    m5_stop(&e);
    return m5_finish(&r, "m5_deps_refresh");
}

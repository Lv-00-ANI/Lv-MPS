/* M5.A adversarial: cross-realm taint. Same service key in realm A and B;
 * only realm A has a provider. Provider changes in A must refresh only A's
 * consumer; realm B stays explicitly UNSATISFIED (provider_absent) with no
 * binding, provider_gen 0, and its desired_round untouched. Realm B refresh
 * never binds A's provider. */
#include "unit/m5_deps_test_util.h"

int main(void)
{
    m5_env e;
    m5_result r = {0, 0};
    lv_cell_id p, ca, cb;
    lv_dep_edge ea, eb, oa;
    lv_dep_provider_publication pub;
    lv_dep_refresh_result rr;
    lv_dep_change ch;
    lv_view_info va, vb;
    lv_view_entry ents[4];
    uint64_t b_round;
    lv_err err;
    size_t n = 0u;

    if (m5_start_direct(&e, 32u, 16u, 16u) != LV_OK) {
        printf("FAIL setup\n");
        return 2;
    }
    if (m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &p) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &ca) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &cb) != LV_OK) {
        return 2;
    }
    m5_fill_pub(&pub, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                (uint32_t)LV_DEP_PROVIDER_DIRECT, p, 1u);
    m5_fill_edge(&ea, ca, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    m5_fill_edge(&eb, cb, M5DU_REALM_B, "svc", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_announce(&e, &pub, NULL);
    m5_check(&r, "announce_a", err == LV_OK, "err=%u", err);
    err = m5_declare(&e, &ea, &oa);
    m5_check(&r, "declare_a", err == LV_OK, "err=%u", err);
    err = m5_declare(&e, &eb, NULL);
    m5_check(&r, "declare_b", err == LV_OK, "err=%u", err);
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "refresh_initial",
             err == LV_OK && rr.satisfied_cells == 1u &&
                 rr.unsatisfied_cells == 1u && rr.affected_count == 2u,
             "err=%u aff=%u sat=%u unsat=%u", err, rr.affected_count,
             rr.satisfied_cells, rr.unsatisfied_cells);
    err = m5_get_view(&e, cb, &vb);
    b_round = vb.desired_round;
    m5_check(&r, "realm_b_unsatisfied",
             err == LV_OK &&
                 vb.desired_status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED &&
                 vb.desired_count == 1u && b_round != 0u,
             "err=%u ds=%u dc=%u round=%llu", err, vb.desired_status,
             vb.desired_count, (unsigned long long)b_round);
    err = m5_list_entries(&e, cb, (uint32_t)LV_VIEW_KIND_DESIRED, ents, 4u,
                          &n);
    m5_check(&r, "realm_b_entry_provider_absent",
             err == LV_OK && n == 1u &&
                 ents[0].state == (uint32_t)LV_DEP_STATE_UNSATISFIED &&
                 ents[0].resolution.state_detail != NULL &&
                 strcmp(ents[0].resolution.state_detail,
                        LVMPS_DEP_DETAIL_PROVIDER_ABSENT) == 0 &&
                 ents[0].resolution.provider_gen == 0u &&
                 ents[0].resolution.provider.instance == 0u,
             "err=%u n=%zu detail=%s pgen=%llu", err, n,
             ents[0].resolution.state_detail
                 ? ents[0].resolution.state_detail
                 : "-",
             (unsigned long long)ents[0].resolution.provider_gen);
    /* provider generation change in realm A only */
    pub.provider_gen = 2u;
    err = m5_announce(&e, &pub, NULL);
    m5_check(&r, "announce_a_gen2", err == LV_OK, "err=%u", err);
    m5_fill_provider_change(&ch, M5DU_REALM, "svc", p, 2u);
    err = m5_refresh(&e, &ch, 1u, 0u, &rr, NULL, 0u);
    m5_check(&r, "refresh_a_only",
             err == LV_OK && rr.affected_count == 1u &&
                 rr.satisfied_cells == 1u,
             "err=%u aff=%u sat=%u", err, rr.affected_count,
             rr.satisfied_cells);
    err = m5_get_view(&e, cb, &vb);
    m5_check(&r, "realm_b_untouched",
             err == LV_OK && vb.desired_round == b_round &&
                 vb.desired_status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED &&
                 vb.desired_count == 1u,
             "err=%u round=%llu old=%llu ds=%u", err,
             (unsigned long long)vb.desired_round,
             (unsigned long long)b_round, vb.desired_status);
    err = m5_get_view(&e, ca, &va);
    m5_check(&r, "realm_a_advanced",
             err == LV_OK && va.desired_round > b_round &&
                 va.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
             "err=%u dra=%llu drb=%llu ds=%u", err,
             (unsigned long long)va.desired_round,
             (unsigned long long)b_round, va.desired_status);
    /* explicit realm B change never pulls realm A's provider */
    memset(&ch, 0, sizeof(ch));
    ch.struct_size = (uint32_t)sizeof(ch);
    ch.kind = (uint32_t)LV_DEP_CHANGE_PROTOCOL_INSTANCE;
    ch.realm = M5DU_REALM_B;
    ch.service_key = "svc";
    err = m5_refresh(&e, &ch, 1u, 0u, &rr, NULL, 0u);
    m5_check(&r, "refresh_b_only",
             err == LV_OK && rr.affected_count == 1u &&
                 rr.satisfied_cells == 0u && rr.unsatisfied_cells == 1u,
             "err=%u aff=%u sat=%u unsat=%u", err, rr.affected_count,
             rr.satisfied_cells, rr.unsatisfied_cells);
    err = m5_list_entries(&e, cb, (uint32_t)LV_VIEW_KIND_DESIRED, ents, 4u,
                          &n);
    m5_check(&r, "realm_b_still_no_provider",
             err == LV_OK && n == 1u &&
                 ents[0].resolution.state_detail != NULL &&
                 strcmp(ents[0].resolution.state_detail,
                        LVMPS_DEP_DETAIL_PROVIDER_ABSENT) == 0 &&
                 ents[0].resolution.provider_gen == 0u,
             "err=%u n=%zu pgen=%llu", err, n,
             (unsigned long long)ents[0].resolution.provider_gen);
    (void)oa;
    m5_stop(&e);
    return m5_finish(&r, "adv_m5_deps_cross_realm");
}

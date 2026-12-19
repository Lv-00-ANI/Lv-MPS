/* M5.A unit: kplug.deps core catalog, provider publications, deterministic
 * resolution, domain isolation (MPS-03) and stats. Drives the public
 * lvmps_deps_ops_v1 contract through the direct service (same ops as wrapper).
 */
#include "unit/m5_deps_test_util.h"

int main(void)
{
    m5_env e;
    m5_result r = {0, 0};
    lv_cell_id a, p, q, b;
    lv_dep_edge ed, out;
    lv_dep_provider_publication pub, pout, got;
    lv_resolution_binding res;
    lv_deps_stats st;
    const char *caps_read[1] = {"read"};
    const char *caps_write[1] = {"write"};
    lv_dep_edge_withdraw wreq;
    lv_dep_edge wout;
    lv_err err;
    lv_dep_refresh_result rr;

    if (m5_start_direct(&e, 64u, 32u, 32u) != LV_OK) {
        printf("FAIL setup\n");
        return 2;
    }
    if (m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &a) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &p) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &q) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &b) != LV_OK) {
        printf("FAIL cells\n");
        return 2;
    }
    /* configure twice -> deps.config */
    {
        lv_deps_config cfg;
        lv_diag d;
        memset(&cfg, 0, sizeof(cfg));
        cfg.struct_size = (uint32_t)sizeof(cfg);
        cfg.arena = e.arena;
        lvmps_diag_clear(&d);
        err = e.ops->configure(e.ops->ctx, &cfg, &d);
        m5_check(&r, "configure_twice_rejected",
                 err == LV_E_NOT_READY && d.detail != NULL &&
                     strcmp(d.detail, LVMPS_DEP_DETAIL_CONFIG) == 0,
                 "err=%u detail=%s", err, d.detail ? d.detail : "-");
    }
    /* protocol identity required */
    m5_fill_edge(&ed, a, M5DU_REALM, "svc", "m5.proto", 0u,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_declare(&e, &ed, NULL);
    m5_check(&r, "declare_protocol_required",
             err == LV_E_OUT_OF_SCOPE &&
                 e.diag.reason == LV_REASON_MISSING_COVERAGE &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_PROTOCOL_REQUIRED) ==
                     0,
             "err=%u reason=%u detail=%s", err, e.diag.reason,
             m5_detail(&e));
    /* zero realm / missing key rejected as args */
    m5_fill_edge(&ed, a, 0u, "svc", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_declare(&e, &ed, NULL);
    m5_check(&r, "declare_zero_realm_rejected",
             err == LV_E_INTERNAL &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_ARGS) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    /* valid required edge (with capability read) */
    m5_fill_edge(&ed, a, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    ed.required_capabilities = caps_read;
    ed.required_capability_count = 1u;
    ed.constraint_ref = UINT64_C(0x1234);
    err = m5_declare(&e, &ed, &out);
    m5_check(&r, "declare_ok",
             err == LV_OK && out.edge_id != 0u && out.edge_gen == 1u &&
                 out.active == 1u && out.realm == M5DU_REALM &&
                 strcmp(out.service_key, "svc") == 0 &&
                 out.constraint_ref == UINT64_C(0x1234),
             "err=%u id=%llu detail=%s", err,
             (unsigned long long)out.edge_id, m5_detail(&e));
    /* duplicate active (consumer, role, realm, key) */
    err = m5_declare(&e, &ed, NULL);
    m5_check(&r, "declare_duplicate_rejected",
             err == LV_E_TYPE_MISMATCH &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_EDGE_DUPLICATE) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    /* resolve with no provider: required UNSATISFIED / provider_absent */
    err = m5_resolve(&e, &ed, &res);
    m5_check(&r, "resolve_provider_absent",
             err == LV_OK && res.state == (uint32_t)LV_DEP_STATE_UNSATISFIED &&
                 res.state_detail != NULL &&
                 strcmp(res.state_detail,
                        LVMPS_DEP_DETAIL_PROVIDER_ABSENT) == 0 &&
                 res.provider_gen == 0u && res.resolution_id == 0u &&
                 res.edge_id == 0u && res.round == 0u &&
                 res.binding_gen == 0u,
             "err=%u state=%u detail=%s", err, res.state,
             res.state_detail ? res.state_detail : "-");
    /* optional edge without provider -> OPTIONAL_ABSENT, NULL detail, OK */
    {
        lv_dep_edge opt;
        m5_fill_edge(&opt, a, M5DU_REALM, "svc2", "m5.proto", M5DU_PROTO_HASH,
                     0u);
        err = m5_resolve(&e, &opt, &res);
        m5_check(&r, "resolve_optional_absent",
                 err == LV_OK &&
                     res.state == (uint32_t)LV_DEP_STATE_OPTIONAL_ABSENT &&
                     res.state_detail == NULL && res.last_error == LV_OK,
                 "err=%u state=%u detail=%s", err, res.state,
                 res.state_detail ? res.state_detail : "-");
    }
    /* announce direct provider P gen 1 with read capability */
    m5_fill_pub(&pub, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                (uint32_t)LV_DEP_PROVIDER_DIRECT, p, 1u);
    pub.capabilities = caps_read;
    pub.capability_count = 1u;
    err = m5_announce(&e, &pub, &pout);
    m5_check(&r, "announce_direct_ok",
             err == LV_OK && pout.publication_id != 0u &&
                 m5_cell_eq(pout.provider, p) && pout.provider_gen == 1u &&
                 pout.capability_count == 1u,
             "err=%u detail=%s", err, m5_detail(&e));
    /* idempotent re-announce keeps publication id */
    err = m5_announce(&e, &pub, &got);
    m5_check(&r, "announce_idempotent",
             err == LV_OK && got.publication_id == pout.publication_id,
             "err=%u detail=%s", err, m5_detail(&e));
    /* same provider/gen with different protocol is a publication conflict */
    {
        lv_dep_provider_publication bad = pub;
        bad.protocol.content_hash = M5DU_PROTO_HASH_B;
        err = m5_announce(&e, &bad, NULL);
        m5_check(&r, "announce_conflict_protocol",
                 err == LV_E_TYPE_MISMATCH &&
                     strcmp(m5_detail(&e),
                            LVMPS_DEP_DETAIL_PUBLICATION_CONFLICT) == 0,
                 "err=%u detail=%s", err, m5_detail(&e));
    }
    /* replacing with a non-advancing generation is rejected */
    {
        lv_dep_provider_publication late = pub;
        late.provider = q;
        late.provider_gen = 1u;
        err = m5_announce(&e, &late, NULL);
        m5_check(&r, "announce_provider_gen_not_advancing",
                 err == LV_E_TYPE_MISMATCH &&
                     strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_PROVIDER_GEN) == 0,
                 "err=%u detail=%s", err, m5_detail(&e));
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        lvmps_diag_clear(&e.diag);
        err = e.ops->get_provider(e.ops->ctx, M5DU_REALM, "svc", &got,
                                  &e.diag);
        m5_check(&r, "old_publication_preserved",
                 err == LV_OK && m5_cell_eq(got.provider, p) &&
                     got.provider_gen == 1u,
                 "err=%u provider=%llu gen=%llu", err,
                 (unsigned long long)got.provider.instance,
                 (unsigned long long)got.provider_gen);
    }
    /* satisfied resolution, capability missing, conflicts, pins */
    err = m5_resolve(&e, &ed, &res);
    m5_check(&r, "resolve_satisfied",
             err == LV_OK && res.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                 res.state_detail == NULL && res.last_error == LV_OK &&
                 res.source == (uint32_t)LV_RESOLUTION_SOURCE_DIRECT &&
                 m5_cell_eq(res.provider, p) && res.provider_gen == 1u &&
                 res.constraint_ref == UINT64_C(0x1234),
             "err=%u state=%u detail=%s", err, res.state,
             res.state_detail ? res.state_detail : "-");
    {
        lv_dep_edge e2 = ed;
        e2.required_capabilities = caps_write;
        err = m5_resolve(&e, &e2, &res);
        m5_check(&r, "resolve_capability_missing",
                 err == LV_OK &&
                     res.state == (uint32_t)LV_DEP_STATE_UNRESOLVABLE &&
                     res.state_detail != NULL &&
                     strcmp(res.state_detail,
                            LVMPS_DEP_DETAIL_CAPABILITY_MISSING) == 0,
                 "state=%u detail=%s", res.state,
                 res.state_detail ? res.state_detail : "-");
        e2 = ed;
        e2.protocol.content_hash = M5DU_PROTO_HASH_B;
        err = m5_resolve(&e, &e2, &res);
        m5_check(&r, "resolve_protocol_conflict",
                 err == LV_OK && res.state == (uint32_t)LV_DEP_STATE_CONFLICT &&
                     res.state_detail != NULL &&
                     strcmp(res.state_detail,
                            LVMPS_DEP_DETAIL_PROTOCOL_CONFLICT) == 0,
                 "state=%u detail=%s", res.state,
                 res.state_detail ? res.state_detail : "-");
        e2 = ed;
        e2.protocol.interface_hash = UINT64_C(0x77);
        err = m5_resolve(&e, &e2, &res);
        m5_check(&r, "resolve_interface_conflict",
                 err == LV_OK && res.state == (uint32_t)LV_DEP_STATE_CONFLICT &&
                     res.state_detail != NULL &&
                     strcmp(res.state_detail,
                            LVMPS_DEP_DETAIL_INTERFACE_CONFLICT) == 0,
                 "state=%u detail=%s", res.state,
                 res.state_detail ? res.state_detail : "-");
        e2 = ed;
        e2.flags |= (uint32_t)LV_DEP_EDGE_FLAG_PIN_PROVIDER;
        e2.required_provider = q;
        e2.required_provider_gen = 1u;
        err = m5_resolve(&e, &e2, &res);
        m5_check(&r, "resolve_pin_conflict",
                 err == LV_OK && res.state == (uint32_t)LV_DEP_STATE_CONFLICT &&
                     res.state_detail != NULL &&
                     strcmp(res.state_detail,
                            LVMPS_DEP_DETAIL_PIN_CONFLICT) == 0,
                 "state=%u detail=%s", res.state,
                 res.state_detail ? res.state_detail : "-");
        e2 = ed;
        e2.flags |= (uint32_t)LV_DEP_EDGE_FLAG_PIN_BACKEND;
        e2.required_backend = q;
        e2.required_backend_gen = 1u;
        err = m5_resolve(&e, &e2, &res);
        m5_check(&r, "resolve_backend_pin_on_direct_conflict",
                 err == LV_OK && res.state == (uint32_t)LV_DEP_STATE_CONFLICT &&
                     res.state_detail != NULL &&
                     strcmp(res.state_detail,
                            LVMPS_DEP_DETAIL_BACKEND_PIN_CONFLICT) == 0,
                 "state=%u detail=%s", res.state,
                 res.state_detail ? res.state_detail : "-");
    }
    /* realm isolation: same key/protocol in realm B has no provider and must
     * never fall back to realm A's provider */
    {
        lv_dep_edge eb = ed;
        eb.realm = M5DU_REALM_B;
        err = m5_resolve(&e, &eb, &res);
        m5_check(&r, "resolve_realm_b_isolated",
                 err == LV_OK &&
                     res.state == (uint32_t)LV_DEP_STATE_UNSATISFIED &&
                     res.state_detail != NULL &&
                     strcmp(res.state_detail,
                            LVMPS_DEP_DETAIL_PROVIDER_ABSENT) == 0,
                 "state=%u detail=%s", res.state,
                 res.state_detail ? res.state_detail : "-");
        {
            lv_diag d;
            lv_dep_provider_publication g;
            memset(&g, 0, sizeof(g));
            g.struct_size = (uint32_t)sizeof(g);
            lvmps_diag_clear(&d);
            err = e.ops->get_provider(e.ops->ctx, M5DU_REALM_B, "svc", &g, &d);
            m5_check(&r, "get_provider_realm_b_absent",
                     err == LV_E_NOT_READY &&
                         d.detail != NULL &&
                         strcmp(d.detail,
                                LVMPS_DEP_DETAIL_PROVIDER_ABSENT) == 0,
                     "err=%u detail=%s", err, d.detail ? d.detail : "-");
        }
    }
    /* broker: backend absent -> UNSATISFIED; identity hidden; pin; switch */
    {
        lv_dep_provider_publication bp;
        lv_dep_edge be;
        const char *caps_b[1] = {"serve"};
        m5_fill_pub(&bp, M5DU_REALM, "bkey", "m5.broker", M5DU_PROTO_HASH_C,
                    (uint32_t)LV_DEP_PROVIDER_BROKER, b, 1u);
        bp.capabilities = caps_b;
        bp.capability_count = 1u;
        bp.backend = (lv_cell_id){0, 0, 0};
        bp.backend_gen = 0u;
        bp.backend_visible = 0u;
        err = m5_announce(&e, &bp, &got);
        m5_check(&r, "announce_broker_no_backend",
                 err == LV_OK && got.provider_kind ==
                                     (uint32_t)LV_DEP_PROVIDER_BROKER,
                 "err=%u detail=%s", err, m5_detail(&e));
        m5_fill_edge(&be, a, M5DU_REALM, "bkey", "m5.broker",
                     M5DU_PROTO_HASH_C,
                     (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
        err = m5_resolve(&e, &be, &res);
        m5_check(&r, "resolve_broker_backend_absent",
                 err == LV_OK &&
                     res.state == (uint32_t)LV_DEP_STATE_UNSATISFIED &&
                     res.state_detail != NULL &&
                     strcmp(res.state_detail,
                            LVMPS_DEP_DETAIL_BACKEND_ABSENT) == 0,
                 "state=%u detail=%s", res.state,
                 res.state_detail ? res.state_detail : "-");
        /* switch to nonzero backend without REVALIDATED must fail closed */
        {
            lv_dep_provider_publication sw = bp;
            sw.backend = q;
            sw.backend_gen = 1u;
            sw.backend_visible = 1u;
            err = m5_announce(&e, &sw, NULL);
            m5_check(&r, "broker_switch_requires_revalidation",
                     err == LV_E_NOT_READY &&
                         strcmp(m5_detail(&e),
                                LVMPS_DEP_DETAIL_REVALIDATION_MISSING) == 0,
                     "err=%u detail=%s", err, m5_detail(&e));
        }
        /* hidden backend with identity-sensitive edge -> identity_hidden */
        {
            lv_dep_provider_publication sw = bp;
            sw.backend = q;
            sw.backend_gen = 1u;
            sw.backend_visible = 0u;
            m5_mark_evidence(&sw.evidence);
            sw.flags = (uint32_t)LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED;
            err = m5_announce(&e, &sw, &got);
            m5_check(&r, "broker_hidden_backend_announced",
                     err == LV_OK && got.backend_visible == 0u &&
                         m5_cell_eq(got.backend, q) &&
                         got.backend_gen == 1u,
                     "err=%u detail=%s", err, m5_detail(&e));
            {
                lv_dep_edge ie = be;
                ie.flags |= (uint32_t)LV_DEP_EDGE_FLAG_IDENTITY_SENSITIVE;
                err = m5_resolve(&e, &ie, &res);
                m5_check(&r, "identity_sensitive_hidden_backend_rejected",
                         err == LV_OK &&
                             res.state ==
                                 (uint32_t)LV_DEP_STATE_UNRESOLVABLE &&
                             res.state_detail != NULL &&
                             strcmp(res.state_detail,
                                    LVMPS_DEP_DETAIL_IDENTITY_HIDDEN) == 0 &&
                             res.backend_gen == 0u,
                         "state=%u detail=%s", res.state,
                         res.state_detail ? res.state_detail : "-");
            }
        }
        /* visibility-only update (same backend/gen) exposes identity */
        {
            lv_dep_provider_publication vis = bp;
            vis.backend = q;
            vis.backend_gen = 1u;
            vis.backend_visible = 1u;
            m5_mark_evidence(&vis.evidence);
            vis.flags = (uint32_t)LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED;
            err = m5_announce(&e, &vis, &got);
            m5_check(&r, "broker_visibility_update",
                     err == LV_OK && got.backend_visible == 1u,
                     "err=%u detail=%s", err, m5_detail(&e));
            {
                lv_dep_edge ie = be;
                ie.flags |= (uint32_t)LV_DEP_EDGE_FLAG_IDENTITY_SENSITIVE;
                err = m5_resolve(&e, &ie, &res);
                m5_check(&r, "identity_sensitive_visible_backend",
                         err == LV_OK &&
                             res.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                             m5_cell_eq(res.backend, q) &&
                             res.backend_gen == 1u &&
                             res.backend_visible == 1u &&
                             (res.flags &
                              (uint32_t)LV_RESOLUTION_FLAG_STABLE_PROXY) !=
                                 0u,
                         "state=%u detail=%s", res.state,
                         res.state_detail ? res.state_detail : "-");
            }
        }
    }
    /* provider not ready: P gains a required declared edge with no provider */
    {
        lv_dep_edge pe;
        lv_dep_refresh_result fr;
        m5_fill_edge(&pe, p, M5DU_REALM, "missing", "m5.other", M5DU_PROTO_HASH_B,
                     (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
        err = m5_declare(&e, &pe, NULL);
        m5_check(&r, "provider_extra_edge_declared", err == LV_OK,
                 "err=%u detail=%s", err, m5_detail(&e));
        err = m5_resolve(&e, &ed, &res);
        m5_check(&r, "resolve_provider_not_ready",
                 err == LV_OK &&
                     res.state == (uint32_t)LV_DEP_STATE_UNSATISFIED &&
                     res.state_detail != NULL &&
                     strcmp(res.state_detail,
                            LVMPS_DEP_DETAIL_PROVIDER_NOT_READY) == 0 &&
                     m5_cell_eq(res.provider, p) && res.provider_gen == 1u,
                 "state=%u detail=%s", res.state,
                 res.state_detail ? res.state_detail : "-");
        (void)fr;
    }
    /* withdraw edge: CAS, one-time, withdrawn record readable */
    err = m5_withdraw_edge(&e, out.edge_id, 999u, NULL, NULL);
    m5_check(&r, "withdraw_edge_gen_mismatch",
             err == LV_E_CONSTRAINT_CHANGED &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_EDGE_GEN) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    err = m5_withdraw_edge(&e, out.edge_id, 1u, &wout, &wreq);
    m5_check(&r, "withdraw_edge_ok",
             err == LV_OK && wout.active == 0u && wout.edge_gen == 2u,
             "err=%u active=%u gen=%llu detail=%s", err, wout.active,
             (unsigned long long)wout.edge_gen, m5_detail(&e));
    err = m5_withdraw_edge(&e, out.edge_id, 0u, NULL, NULL);
    m5_check(&r, "withdraw_edge_twice",
             err == LV_E_STALE_HANDLE &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_EDGE_WITHDRAWN) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    /* get_edge returns withdrawn record with trace */
    {
        lv_dep_edge got_edge;
        lv_diag d;
        memset(&got_edge, 0, sizeof(got_edge));
        got_edge.struct_size = (uint32_t)sizeof(got_edge);
        lvmps_diag_clear(&d);
        err = e.ops->get_edge(e.ops->ctx, out.edge_id, &got_edge, &d);
        m5_check(&r, "get_edge_withdrawn_trace",
                 err == LV_OK && got_edge.active == 0u &&
                     got_edge.edge_gen == 2u,
                 "err=%u detail=%s", err, d.detail ? d.detail : "-");
    }
    /* refresh all + publish a view for a (consumer) to exercise stats/views */
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "refresh_all_ok", err == LV_OK && rr.round != 0u,
             "err=%u detail=%s", err, m5_detail(&e));
    /* candidate index realm isolation */
    {
        lv_dep_edge arr[4];
        size_t n = 0u;
        lv_diag d;
        lvmps_diag_clear(&d);
        err = e.ops->candidate_index(e.ops->ctx, M5DU_REALM, "svc", arr, 4u,
                                     &n, &d);
        m5_check(&r, "candidate_index_realm_a",
                 err == LV_OK && n == 0u, "err=%u n=%zu", err, n);
        lvmps_diag_clear(&d);
        err = e.ops->candidate_index(e.ops->ctx, M5DU_REALM, NULL, arr, 0u,
                                     &n, &d);
        m5_check(&r, "candidate_index_short_buffer",
                 err == LV_E_ARENA_FULL && n > 0u && d.detail != NULL &&
                     strcmp(d.detail, LVMPS_DEP_DETAIL_LIST) == 0,
                 "err=%u n=%zu detail=%s", err, n,
                 d.detail ? d.detail : "-");
    }
    /* withdraw provider: generation check, absent afterwards, old view kept */
    err = m5_withdraw_provider(&e, M5DU_REALM, "svc", 99u);
    m5_check(&r, "withdraw_provider_gen_mismatch",
             err == LV_E_CONSTRAINT_CHANGED &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_PROVIDER_GEN) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    err = m5_withdraw_provider(&e, M5DU_REALM, "svc", 1u);
    m5_check(&r, "withdraw_provider_ok", err == LV_OK, "err=%u detail=%s",
             err, m5_detail(&e));
    err = m5_withdraw_provider(&e, M5DU_REALM, "svc", 0u);
    m5_check(&r, "withdraw_provider_absent",
             err == LV_E_NOT_READY &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_PROVIDER_ABSENT) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    /* late old provider_gen after withdrawal cannot resurrect */
    err = m5_announce(&e, &pub, NULL);
    m5_check(&r, "withdraw_blocks_old_gen_reannounce",
             err == LV_E_TYPE_MISMATCH &&
                 strcmp(m5_detail(&e), LVMPS_DEP_DETAIL_PROVIDER_GEN) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    /* stats */
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.ops->stats(e.ops->ctx, &st, &e.diag);
    m5_check(&r, "stats",
             err == LV_OK && st.edges_total >= 2u && st.edges_withdrawn >= 1u &&
                 st.declarations >= 2u && st.withdrawals >= 1u &&
                 st.provider_announces >= 5u &&
                 st.provider_withdrawals >= 1u &&
                 st.backend_switches >= 1u && st.views >= 1u &&
                 st.args_rejects >= 1u,
             "err=%u edges=%u dec=%llu ann=%llu sw=%llu views=%u args=%llu",
             err, st.edges_total, (unsigned long long)st.declarations,
             (unsigned long long)st.provider_announces,
             (unsigned long long)st.backend_switches, st.views,
             (unsigned long long)st.args_rejects);
    m5_stop(&e);
    return m5_finish(&r, "m5_deps_core");
}

/* M5-P01 independent probe: dependency catalog, domain isolation, resolution
 * states, provider publication rules and error mapping (O1). */
#define _POSIX_C_SOURCE 200809L
#include "m5_probe_common.h"
#include "m5_model.h"
#include "m5_deps_fixture.h"

#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/fixed_point.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define H_MAIN UINT64_C(0x1111222233334444)
#define H_OTHER UINT64_C(0x5555666677778888)

static lv_dep_provider_publication mk_direct(lv_cell_id provider, uint64_t realm,
                                             const char *key, const char *pid,
                                             uint64_t hash, uint64_t gen,
                                             uint64_t seq) {
    lv_dep_provider_publication p;
    memset(&p, 0, sizeof(p));
    p.struct_size = (uint32_t)sizeof(p);
    p.realm = realm;
    p.service_key = key;
    p.protocol = m5_proto(pid, 1u, hash, 0u);
    p.provider_kind = (uint32_t)LV_DEP_PROVIDER_DIRECT;
    p.provider = provider;
    p.provider_gen = gen;
    p.op = m5_op(UINT64_C(0x4d355601), seq);
    p.actor = provider;
    p.evidence = m5_evidence(LV_EVIDENCE_POLICY, "m5v-announce");
    return p;
}

int main(void) {
    const char *backend = getenv("M5_BACKEND");
    m5_ctx c;
    m5_deps_fx fx;
    const lv_cell_id PA = m5_cell(101u, 1u, 1u);
    const lv_cell_id PB = m5_cell(202u, 1u, 1u);
    const lv_cell_id PX = m5_cell(101u, 90u, 1u);
    const lv_cell_id CA = m5_cell(101u, 2u, 1u);
    const lv_cell_id CB = m5_cell(202u, 2u, 1u);
    const lv_cell_id CX = m5_cell(101u, 3u, 1u);
    const lv_cell_id CI = m5_cell(202u, 3u, 1u);
    const lv_cell_id CC = m5_cell(101u, 4u, 1u);
    const lv_cell_id CP = m5_cell(101u, 5u, 1u);
    const lv_cell_id CO = m5_cell(101u, 6u, 1u);
    const lv_cell_id CR = m5_cell(101u, 7u, 1u);
    const lv_cell_id BR = m5_cell(101u, 8u, 1u);
    const lv_cell_id B1 = m5_cell(101u, 81u, 1u);
    const lv_cell_id B2 = m5_cell(101u, 82u, 1u);
    const lv_cell_id PV = m5_cell(101u, 9u, 1u);
    const lv_cell_id CPV = m5_cell(101u, 10u, 1u);
    lv_dep_provider_publication pout;
    lv_dep_edge e, eout;
    lv_resolution_binding r;
    lv_dep_refresh_result rr;
    lv_view_info vi;
    lv_err err;
    lv_diag *dg;

    m5_init(&c, "M5-P01", backend != NULL ? backend : "real-abi");
    if (m5_deps_open(&fx, 128u, 64u, 64u) != 0) {
        m5_blocked(&c, "p01.fixture", "cannot load kplug_deps.so (M5_DEPS_PLUGIN=%s)",
                   getenv("M5_DEPS_PLUGIN") != NULL ? getenv("M5_DEPS_PLUGIN") : "unset");
        return m5_finish(&c);
    }
    dg = &fx.diag;
    m5_check(&c, "model.fnv_matches_public",
             m5v_fnv1a64("kplug.deps", 10u) == lvmps_fnv1a64("kplug.deps", 10u),
             "independent fnv must equal public lvmps_fnv1a64");
    m5_check(&c, "catalog.ops_exported",
             fx.ops != NULL && fx.ops->api_version == LVMPS_DEPS_API_VERSION &&
                 fx.ops->struct_size == (uint32_t)sizeof(lv_deps_ops),
             "api=%u size=%u", fx.ops != NULL ? fx.ops->api_version : 0u,
             fx.ops != NULL ? fx.ops->struct_size : 0u);
    m5_check(&c, "catalog.ops_complete",
             fx.ops->configure != NULL && fx.ops->declare_edge != NULL &&
                 fx.ops->withdraw_edge != NULL && fx.ops->get_edge != NULL &&
                 fx.ops->list_edges != NULL && fx.ops->announce_provider != NULL &&
                 fx.ops->withdraw_provider != NULL && fx.ops->get_provider != NULL &&
                 fx.ops->resolve_service != NULL && fx.ops->refresh != NULL &&
                 fx.ops->get_view != NULL && fx.ops->list_view_entries != NULL &&
                 fx.ops->publish_view != NULL && fx.ops->release_retiring != NULL &&
                 fx.ops->candidate_index != NULL && fx.ops->actual_refs != NULL &&
                 fx.ops->stats != NULL,
             "one or more deps ops missing");

    /* --- announcements in two realms for the same logical key name */
    err = m5_deps_announce_direct(&fx, M5_REALM_A, "svc", "p.a", H_MAIN, PA, 1u, 1u, &pout);
    m5_check(&c, "announce.realm_a", err == LV_OK && pout.publication_id != 0u &&
                 pout.provider_gen == 1u && pout.published_at.ns != 0u,
             "err=%u detail=%s", err, dg->detail != NULL ? dg->detail : "");
    err = m5_deps_announce_direct(&fx, M5_REALM_B, "svc2", "p.a", H_MAIN, PA, 1u, 2u, &pout);
    m5_check(&c, "announce.realm_a_other_key", err == LV_OK, "err=%u detail=%s", err,
             dg->detail != NULL ? dg->detail : "");
    e = m5_edge(CA, M5_REALM_A, "svc", "r1", "p.a", H_MAIN, LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_deps_declare(&fx, &e, &eout);
    m5_check(&c, "declare.edge_assigned_ids",
             err == LV_OK && eout.edge_id != 0u && eout.edge_gen == 1u && eout.active == 1u &&
                 m5_cell_eq(eout.consumer, CA),
             "err=%u id=%llu gen=%llu active=%u", err, (unsigned long long)eout.edge_id,
             (unsigned long long)eout.edge_gen, eout.active);
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    lvmps_diag_clear(dg);
    err = fx.ops->resolve_service(fx.ops->ctx, &eout, &r, dg);
    m5_check(&c, "resolve.direct_satisfied",
             err == LV_OK && r.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                 r.last_error == LV_OK && r.state_detail == NULL &&
                 r.source == (uint32_t)LV_RESOLUTION_SOURCE_DIRECT &&
                 r.provider_kind == (uint32_t)LV_DEP_PROVIDER_DIRECT &&
                 m5_cell_eq(r.provider, PA) && r.provider_gen == 1u &&
                 r.resolution_id == 0u && r.edge_id == 0u && r.round == 0u &&
                 r.binding_gen == 0u && r.backend_visible == 0u &&
                 m5_cell_zero(r.backend) && r.backend_gen == 0u,
             "err=%u state=%u detail=%s prov_gen=%llu bg=%llu", err, r.state,
             r.state_detail != NULL ? r.state_detail : "NULL",
             (unsigned long long)r.provider_gen, (unsigned long long)r.binding_gen);

    /* --- realm isolation: same key name in B, only A has a provider */
    err = m5_deps_announce_direct(&fx, M5_REALM_A, "iso", "p.i", H_MAIN, PA, 1u, 3u, &pout);
    e = m5_edge(CB, M5_REALM_B, "iso", "ri", "p.i", H_MAIN, LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_deps_declare(&fx, &e, &eout);
    m5_check(&c, "isolation.declare_b", err == LV_OK, "err=%u detail=%s", err,
             dg->detail != NULL ? dg->detail : "");
    {
        uint64_t b_edge = eout.edge_id;
        lv_view_entry ve;
        bool found = false;
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_get_view(&fx, CB, &vi);
        m5_check(&c, "isolation.b_missing_provider_unsatisfied",
                 err == LV_OK && vi.desired_count == 1u &&
                     vi.desired_status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED &&
                     vi.epoch == 0u && vi.committed_count == 0u,
                 "err=%u dc=%u ds=%u ep=%llu", err, vi.desired_count, vi.desired_status,
                 (unsigned long long)vi.epoch);
        err = m5_deps_get_entry(&fx, CB, (uint32_t)LV_VIEW_KIND_DESIRED, b_edge, &ve, &found);
        m5_check(&c, "isolation.b_entry_absent_detail",
                 err == LV_OK && found &&
                     ve.resolution.state == (uint32_t)LV_DEP_STATE_UNSATISFIED &&
                     ve.resolution.last_error == LV_E_NOT_READY &&
                     ve.resolution.last_reason == (uint32_t)LV_REASON_NOT_READY &&
                     ve.resolution.state_detail != NULL &&
                     strcmp(ve.resolution.state_detail, LVMPS_DEP_DETAIL_PROVIDER_ABSENT) == 0 &&
                     !m5_cell_eq(ve.resolution.provider, PA) &&
                     m5_cell_zero(ve.resolution.provider),
                 "found=%d state=%u detail=%s prov_zero=%d", found, ve.resolution.state,
                 ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL",
                 m5_cell_zero(ve.resolution.provider) ? 1 : 0);
        m5_check(&c, "isolation.b_not_tainted_by_a",
                 found && m5_cell_zero(ve.resolution.provider) &&
                     ve.resolution.provider_gen == 0u,
                 "provider_gen=%llu", (unsigned long long)ve.resolution.provider_gen);
        /* control: announce B for the same key -> B resolves to PB */
        err = m5_deps_announce_direct(&fx, M5_REALM_B, "iso", "p.i", H_MAIN, PB, 1u, 4u, &pout);
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_get_view(&fx, CB, &vi);
        m5_check(&c, "isolation.control_b_provider_satisfies",
                 err == LV_OK && vi.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                     vi.desired_count == 1u,
                 "err=%u ds=%u dc=%u", err, vi.desired_status, vi.desired_count);
        err = m5_deps_get_entry(&fx, CB, (uint32_t)LV_VIEW_KIND_DESIRED, b_edge, &ve, &found);
        m5_check(&c, "isolation.control_b_uses_pb",
                 found && ve.resolution.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                     m5_cell_eq(ve.resolution.provider, PB) &&
                     ve.resolution.provider_gen == 1u,
                 "found=%d state=%u gen=%llu", found, ve.resolution.state,
                 (unsigned long long)ve.resolution.provider_gen);
    }

    /* --- protocol conflict: same key, different content identity */
    e = m5_edge(CX, M5_REALM_A, "svc", "rx", "p.a", H_OTHER, LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_deps_declare(&fx, &e, &eout);
    {
        uint64_t x_edge = eout.edge_id;
        lv_view_entry ve;
        bool found = false;
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_get_entry(&fx, CX, (uint32_t)LV_VIEW_KIND_DESIRED, x_edge, &ve, &found);
        m5_check(&c, "conflict.protocol_content_hash",
                 err == LV_OK && found &&
                     ve.resolution.state == (uint32_t)LV_DEP_STATE_CONFLICT &&
                     ve.resolution.last_error == LV_E_TYPE_MISMATCH &&
                     ve.resolution.last_reason == (uint32_t)LV_REASON_TYPE_MISMATCH &&
                     ve.resolution.state_detail != NULL &&
                     strcmp(ve.resolution.state_detail, LVMPS_DEP_DETAIL_PROTOCOL_CONFLICT) == 0,
                 "found=%d state=%u err=%u detail=%s", found, ve.resolution.state,
                 ve.resolution.last_error,
                 ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL");
        err = m5_deps_get_view(&fx, CX, &vi);
        m5_check(&c, "conflict.view_status", vi.desired_status == (uint32_t)LV_VIEW_STATUS_CONFLICT,
                 "ds=%u", vi.desired_status);
    }

    /* --- interface conflict (same content hash, non-zero interface mismatch) */
    {
        lv_dep_provider_publication pi = mk_direct(PB, M5_REALM_B, "ifsvc", "p.if", H_MAIN, 1u, 5u);
        pi.protocol.interface_hash = UINT64_C(99);
        err = m5_deps_announce(&fx, &pi, &pout);
        m5_check(&c, "announce.interface_hash", err == LV_OK, "err=%u detail=%s", err,
                 dg->detail != NULL ? dg->detail : "");
        e = m5_edge(CI, M5_REALM_B, "ifsvc", "ri", "p.if", H_MAIN, LV_DEP_EDGE_FLAG_REQUIRED);
        e.protocol.interface_hash = UINT64_C(100);
        err = m5_deps_declare(&fx, &e, &eout);
        {
            lv_view_entry ve;
            bool found = false;
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_get_entry(&fx, CI, (uint32_t)LV_VIEW_KIND_DESIRED, eout.edge_id, &ve, &found);
            m5_check(&c, "conflict.interface_hash",
                     err == LV_OK && found && ve.resolution.state == (uint32_t)LV_DEP_STATE_CONFLICT &&
                         ve.resolution.state_detail != NULL &&
                         strcmp(ve.resolution.state_detail, LVMPS_DEP_DETAIL_INTERFACE_CONFLICT) == 0,
                     "found=%d state=%u detail=%s", found, ve.resolution.state,
                     ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL");
        }
    }

    /* --- capability missing */
    {
        static const char *caps_pub[1] = {"cap.a"};
        static const char *caps_req[1] = {"cap.b"};
        lv_dep_provider_publication pc = mk_direct(PA, M5_REALM_A, "capsvc", "p.cap", H_MAIN, 1u, 6u);
        pc.capability_count = 1u;
        pc.capabilities = caps_pub;
        err = m5_deps_announce(&fx, &pc, &pout);
        m5_check(&c, "announce.with_caps", err == LV_OK && pout.capability_count == 1u,
                 "err=%u cnt=%u", err, pout.capability_count);
        e = m5_edge(CC, M5_REALM_A, "capsvc", "rc", "p.cap", H_MAIN, LV_DEP_EDGE_FLAG_REQUIRED);
        e.required_capabilities = caps_req;
        e.required_capability_count = 1u;
        err = m5_deps_declare(&fx, &e, &eout);
        {
            lv_view_entry ve;
            bool found = false;
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_get_entry(&fx, CC, (uint32_t)LV_VIEW_KIND_DESIRED, eout.edge_id, &ve, &found);
            m5_check(&c, "unresolvable.capability_missing",
                     err == LV_OK && found && ve.resolution.state == (uint32_t)LV_DEP_STATE_UNRESOLVABLE &&
                         ve.resolution.last_error == LV_E_UNJUDGED &&
                         ve.resolution.last_reason == (uint32_t)LV_REASON_MISSING_COVERAGE &&
                         ve.resolution.state_detail != NULL &&
                         strcmp(ve.resolution.state_detail, LVMPS_DEP_DETAIL_CAPABILITY_MISSING) == 0,
                     "found=%d state=%u last_err=%u detail=%s", found, ve.resolution.state,
                     ve.resolution.last_error,
                     ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL");
        }
    }

    /* --- provider pin conflict */
    {
        e = m5_edge(CP, M5_REALM_A, "svc", "rp", "p.a", H_MAIN,
                    LV_DEP_EDGE_FLAG_REQUIRED | LV_DEP_EDGE_FLAG_PIN_PROVIDER);
        e.required_provider = PX;
        err = m5_deps_declare(&fx, &e, &eout);
        {
            lv_view_entry ve;
            bool found = false;
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_get_entry(&fx, CP, (uint32_t)LV_VIEW_KIND_DESIRED, eout.edge_id, &ve, &found);
            m5_check(&c, "conflict.provider_pin",
                     err == LV_OK && found && ve.resolution.state == (uint32_t)LV_DEP_STATE_CONFLICT &&
                         ve.resolution.state_detail != NULL &&
                         strcmp(ve.resolution.state_detail, LVMPS_DEP_DETAIL_PIN_CONFLICT) == 0,
                     "found=%d state=%u detail=%s", found, ve.resolution.state,
                     ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL");
        }
    }

    /* --- optional absent: fields per views.h field rule */
    {
        e = m5_edge(CO, M5_REALM_A, "nosuch", "ro", "p.a", H_MAIN, 0u);
        err = m5_deps_declare(&fx, &e, &eout);
        {
            lv_view_entry ve;
            bool found = false;
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_get_entry(&fx, CO, (uint32_t)LV_VIEW_KIND_DESIRED, eout.edge_id, &ve, &found);
            m5_check(&c, "optional.absent",
                     err == LV_OK && found &&
                         ve.resolution.state == (uint32_t)LV_DEP_STATE_OPTIONAL_ABSENT &&
                         ve.resolution.last_error == LV_OK &&
                         ve.resolution.state_detail == NULL,
                     "found=%d state=%u last_err=%u detail=%s", found, ve.resolution.state,
                     ve.resolution.last_error,
                     ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL");
            err = m5_deps_get_view(&fx, CO, &vi);
            m5_check(&c, "optional.absent_not_failure",
                     vi.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED ||
                         vi.desired_status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED,
                     "ds=%u (oracle: optional-only view must not be CONFLICT/UNRESOLVABLE)",
                     vi.desired_status);
        }
    }

    /* --- broker: hidden backend for identity-sensitive, visible to non-sensitive */
    {
        lv_dep_provider_publication br = mk_direct(BR, M5_REALM_A, "brsvc", "p.br", H_MAIN, 1u, 7u);
        lv_view_entry ve;
        bool found = false;
        br.provider_kind = (uint32_t)LV_DEP_PROVIDER_BROKER;
        br.backend = B1;
        br.backend_gen = 1u;
        br.backend_visible = 0u;
        err = m5_deps_announce(&fx, &br, &pout);
        m5_check(&c, "announce.broker_hidden", err == LV_OK && pout.provider_gen == 1u &&
                     pout.backend_visible == 0u,
                 "err=%u detail=%s", err, dg->detail != NULL ? dg->detail : "");
        e = m5_edge(CR, M5_REALM_A, "brsvc", "ris", "p.br", H_MAIN,
                    LV_DEP_EDGE_FLAG_REQUIRED | LV_DEP_EDGE_FLAG_IDENTITY_SENSITIVE);
        err = m5_deps_declare(&fx, &e, &eout);
        {
            uint64_t ris_edge = eout.edge_id;
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_get_entry(&fx, CR, (uint32_t)LV_VIEW_KIND_DESIRED, ris_edge, &ve, &found);
            m5_check(&c, "identity.hidden_unresolvable",
                     err == LV_OK && found &&
                         ve.resolution.state == (uint32_t)LV_DEP_STATE_UNRESOLVABLE &&
                         ve.resolution.last_error == LV_E_OUT_OF_SCOPE &&
                         ve.resolution.last_reason == (uint32_t)LV_REASON_OUT_OF_SCOPE &&
                         ve.resolution.state_detail != NULL &&
                         strcmp(ve.resolution.state_detail, LVMPS_DEP_DETAIL_IDENTITY_HIDDEN) == 0 &&
                         ve.resolution.backend_visible == 0u &&
                         m5_cell_zero(ve.resolution.backend) &&
                         ve.resolution.backend_gen == 0u,
                     "found=%d state=%u detail=%s bv=%u", found, ve.resolution.state,
                     ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL",
                     ve.resolution.backend_visible);
        }
        e = m5_edge(CA, M5_REALM_A, "brsvc", "rplain", "p.br", H_MAIN, LV_DEP_EDGE_FLAG_REQUIRED);
        err = m5_deps_declare(&fx, &e, &eout);
        {
            uint64_t plain_edge = eout.edge_id;
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_get_entry(&fx, CA, (uint32_t)LV_VIEW_KIND_DESIRED, plain_edge, &ve, &found);
            m5_check(&c, "proxy.non_sensitive_satisfied_hidden_backend",
                     err == LV_OK && found &&
                         ve.resolution.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                         ve.resolution.provider_kind == (uint32_t)LV_DEP_PROVIDER_BROKER &&
                         m5_cell_eq(ve.resolution.provider, BR) &&
                         ve.resolution.backend_visible == 0u &&
                         m5_cell_zero(ve.resolution.backend) && ve.resolution.backend_gen == 0u,
                     "found=%d state=%u bv=%u bkgen=%llu", found, ve.resolution.state,
                     ve.resolution.backend_visible,
                     (unsigned long long)ve.resolution.backend_gen);
        }
    }

    /* --- broker backend absent */
    {
        lv_dep_provider_publication br = mk_direct(BR, M5_REALM_A, "brzero", "p.bz", H_MAIN, 1u, 8u);
        lv_view_entry ve;
        bool found = false;
        br.provider_kind = (uint32_t)LV_DEP_PROVIDER_BROKER;
        br.backend = m5_cell(0u, 0u, 0u);
        br.backend_gen = 0u;
        br.backend_visible = 0u;
        err = m5_deps_announce(&fx, &br, &pout);
        m5_check(&c, "announce.broker_no_backend", err == LV_OK, "err=%u detail=%s", err,
                 dg->detail != NULL ? dg->detail : "");
        e = m5_edge(CC, M5_REALM_A, "brzero", "rz", "p.bz", H_MAIN, LV_DEP_EDGE_FLAG_REQUIRED);
        err = m5_deps_declare(&fx, &e, &eout);
        {
            uint64_t zedge = eout.edge_id;
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_get_entry(&fx, CC, (uint32_t)LV_VIEW_KIND_DESIRED, zedge, &ve, &found);
            m5_check(&c, "broker.backend_absent_unsatisfied",
                     err == LV_OK && found &&
                         ve.resolution.state == (uint32_t)LV_DEP_STATE_UNSATISFIED &&
                         ve.resolution.state_detail != NULL &&
                         strcmp(ve.resolution.state_detail, LVMPS_DEP_DETAIL_BACKEND_ABSENT) == 0,
                     "found=%d state=%u detail=%s", found, ve.resolution.state,
                     ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL");
        }
    }

    /* --- provider not ready driven by committed view of provider cell */
    {
        lv_view_publish_result pr;
        lv_view_entry ve;
        bool found = false;
        err = m5_deps_announce_direct(&fx, M5_REALM_A, "ready_svc", "p.r", H_MAIN, PV, 1u, 9u, &pout);
        e = m5_edge(PV, M5_REALM_A, "missing_for_pv", "rm", "p.r", H_MAIN, LV_DEP_EDGE_FLAG_REQUIRED);
        err = m5_deps_declare(&fx, &e, &eout);
        err = m5_deps_refresh_all(&fx, &rr);
        err = m5_deps_publish(&fx, PV, 0u, 0u, &pr);
        m5_check(&c, "readiness.pv_first_publish_unsatisfied",
                 err == LV_OK && pr.published == 1u &&
                     pr.status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED,
                 "err=%u pub=%u status=%u detail=%s", err, pr.published, pr.status,
                 dg->detail != NULL ? dg->detail : "");
        e = m5_edge(CPV, M5_REALM_A, "ready_svc", "rr", "p.r", H_MAIN, LV_DEP_EDGE_FLAG_REQUIRED);
        err = m5_deps_declare(&fx, &e, &eout);
        {
            uint64_t redge = eout.edge_id;
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_get_entry(&fx, CPV, (uint32_t)LV_VIEW_KIND_DESIRED, redge, &ve, &found);
            m5_check(&c, "readiness.provider_committed_unsatisfied",
                     err == LV_OK && found &&
                         ve.resolution.state == (uint32_t)LV_DEP_STATE_UNSATISFIED &&
                         ve.resolution.state_detail != NULL &&
                         strcmp(ve.resolution.state_detail, LVMPS_DEP_DETAIL_PROVIDER_NOT_READY) == 0 &&
                         ve.resolution.last_error == LV_E_NOT_READY,
                     "found=%d state=%u detail=%s", found, ve.resolution.state,
                     ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL");
            /* give PV's dependency a provider; PV's desired becomes satisfied but its
             * committed view is still UNSATISFIED until PV publishes epoch 2 */
            err = m5_deps_announce_direct(&fx, M5_REALM_A, "missing_for_pv", "p.r", H_MAIN,
                                          PA, 1u, 10u, &pout);
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_get_view(&fx, PV, &vi);
            m5_check(&c, "readiness.pv_desired_now_satisfied",
                     err == LV_OK && vi.desired_status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
                         vi.status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED && vi.epoch == 1u,
                     "ds=%u cs=%u ep=%llu", vi.desired_status, vi.status,
                     (unsigned long long)vi.epoch);
            err = m5_deps_get_entry(&fx, CPV, (uint32_t)LV_VIEW_KIND_DESIRED, redge, &ve, &found);
            m5_check(&c, "readiness.still_not_ready_before_publish",
                     found && ve.resolution.state == (uint32_t)LV_DEP_STATE_UNSATISFIED &&
                         ve.resolution.state_detail != NULL &&
                         strcmp(ve.resolution.state_detail, LVMPS_DEP_DETAIL_PROVIDER_NOT_READY) == 0,
                     "found=%d state=%u detail=%s", found, ve.resolution.state,
                     ve.resolution.state_detail != NULL ? ve.resolution.state_detail : "NULL");
            err = m5_deps_publish(&fx, PV, 1u, 0u, &pr);
            m5_check(&c, "readiness.pv_second_publish_satisfied",
                     err == LV_OK && pr.published == 1u && pr.new_epoch == 2u &&
                         pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
                     "err=%u pub=%u ep=%llu status=%u", err, pr.published,
                     (unsigned long long)pr.new_epoch, pr.status);
            err = m5_deps_refresh_all(&fx, &rr);
            err = m5_deps_get_entry(&fx, CPV, (uint32_t)LV_VIEW_KIND_DESIRED, redge, &ve, &found);
            m5_check(&c, "readiness.provider_ready_after_publish",
                     found && ve.resolution.state == (uint32_t)LV_DEP_STATE_SATISFIED &&
                         m5_cell_eq(ve.resolution.provider, PV),
                     "found=%d state=%u", found, ve.resolution.state);
        }
    }

    /* --- publication generation and conflict rules */
    {
        lv_dep_provider_publication same = mk_direct(PA, M5_REALM_A, "svc", "p.a", H_MAIN, 1u, 1u);
        lv_dep_provider_publication cur;
        lv_dep_provider_publication diff = mk_direct(PA, M5_REALM_A, "svc", "p.a", H_OTHER, 1u, 1u);
        lv_dep_provider_publication nong = mk_direct(PX, M5_REALM_A, "svc", "p.a", H_MAIN, 1u, 11u);
        lv_dep_provider_publication gen2 = mk_direct(PA, M5_REALM_A, "svc", "p.a", H_MAIN, 2u, 12u);
        lv_dep_provider_publication late = mk_direct(PA, M5_REALM_A, "svc", "p.a", H_MAIN, 1u, 13u);
        memset(&cur, 0, sizeof(cur));
        cur.struct_size = (uint32_t)sizeof(cur);
        memset(&pout, 0, sizeof(pout));
        pout.struct_size = (uint32_t)sizeof(pout);
        err = m5_deps_announce(&fx, &same, &pout);
        m5_check(&c, "announce.same_identity_idempotent",
                 err == LV_OK && m5_cell_eq(pout.provider, PA) && pout.provider_gen == 1u,
                 "err=%u detail=%s", err, dg->detail != NULL ? dg->detail : "");
        err = m5_deps_announce(&fx, &diff, &pout);
        m5_check(&c, "announce.same_gen_new_content_conflict",
                 err == LV_E_TYPE_MISMATCH && dg->reason == LV_REASON_TYPE_MISMATCH &&
                     m5_detail_is(dg, LVMPS_DEP_DETAIL_PUBLICATION_CONFLICT),
                 "err=%u reason=%u detail=%s", err, dg->reason,
                 dg->detail != NULL ? dg->detail : "NULL");
        lvmps_diag_clear(dg);
        err = fx.ops->get_provider(fx.ops->ctx, M5_REALM_A, "svc", &cur, dg);
        m5_check(&c, "announce.conflict_keeps_old_publication",
                 err == LV_OK && cur.provider_gen == 1u && m5_cell_eq(cur.provider, PA) &&
                     cur.protocol.content_hash == H_MAIN,
                 "err=%u gen=%llu hash=%llx", err, (unsigned long long)cur.provider_gen,
                 (unsigned long long)cur.protocol.content_hash);
        err = m5_deps_announce(&fx, &nong, &pout);
        m5_check(&c, "announce.replacement_non_advancing_gen",
                 err == LV_E_TYPE_MISMATCH && dg->reason == LV_REASON_TYPE_MISMATCH &&
                     m5_detail_is(dg, LVMPS_DEP_DETAIL_PROVIDER_GEN),
                 "err=%u reason=%u detail=%s", err, dg->reason,
                 dg->detail != NULL ? dg->detail : "NULL");
        lvmps_diag_clear(dg);
        err = m5_deps_announce(&fx, &gen2, &pout);
        m5_check(&c, "announce.advancing_gen_replaces",
                 err == LV_OK && pout.provider_gen == 2u && m5_cell_eq(pout.provider, PA),
                 "err=%u gen=%llu detail=%s", err, (unsigned long long)pout.provider_gen,
                 dg->detail != NULL ? dg->detail : "");
        err = m5_deps_announce(&fx, &late, &pout);
        m5_check(&c, "announce.late_old_generation_rejected",
                 err == LV_E_TYPE_MISMATCH && dg->reason == LV_REASON_TYPE_MISMATCH &&
                     m5_detail_is(dg, LVMPS_DEP_DETAIL_PROVIDER_GEN),
                 "err=%u reason=%u detail=%s", err, dg->reason,
                 dg->detail != NULL ? dg->detail : "NULL");
        lvmps_diag_clear(dg);
        err = fx.ops->get_provider(fx.ops->ctx, M5_REALM_A, "svc", &cur, dg);
        m5_check(&c, "announce.late_old_generation_no_overwrite",
                 err == LV_OK && cur.provider_gen == 2u,
                 "err=%u gen=%llu", err, (unsigned long long)cur.provider_gen);
    }

    /* --- broker backend switch revalidation */
    {
        lv_dep_provider_publication sw = mk_direct(BR, M5_REALM_A, "brsvc", "p.br", H_MAIN, 1u, 14u);
        lv_dep_provider_publication cur;
        sw.provider_kind = (uint32_t)LV_DEP_PROVIDER_BROKER;
        sw.backend = B2;
        sw.backend_gen = 2u;
        sw.backend_visible = 0u;
        err = m5_deps_announce(&fx, &sw, &pout);
        m5_check(&c, "broker.switch_without_revalidation_rejected",
                 err == LV_E_NOT_READY && dg->reason == LV_REASON_NOT_READY &&
                     m5_detail_is(dg, LVMPS_DEP_DETAIL_REVALIDATION_MISSING),
                 "err=%u reason=%u detail=%s", err, dg->reason,
                 dg->detail != NULL ? dg->detail : "NULL");
        lvmps_diag_clear(dg);
        memset(&cur, 0, sizeof(cur));
        cur.struct_size = (uint32_t)sizeof(cur);
        err = fx.ops->get_provider(fx.ops->ctx, M5_REALM_A, "brsvc", &cur, dg);
        m5_check(&c, "broker.rejected_switch_keeps_old_backend",
                 err == LV_OK && m5_cell_eq(cur.backend, B1) && cur.backend_gen == 1u &&
                     cur.provider_gen == 1u,
                 "err=%u backend_gen=%llu", err, (unsigned long long)cur.backend_gen);
        sw.flags = LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED;
        sw.evidence = m5_evidence(LV_EVIDENCE_POLICY, "m5v-revalidated");
        err = m5_deps_announce(&fx, &sw, &pout);
        m5_check(&c, "broker.switch_with_revalidation_keeps_provider_gen",
                 err == LV_OK && m5_cell_eq(pout.backend, B2) && pout.backend_gen == 2u &&
                     pout.provider_gen == 1u && m5_cell_eq(pout.provider, BR),
                 "err=%u pgen=%llu bgen=%llu detail=%s", err,
                 (unsigned long long)pout.provider_gen, (unsigned long long)pout.backend_gen,
                 dg->detail != NULL ? dg->detail : "");
    }

    /* --- errors, edge lifecycle, list short buffer */
    {
        lv_dep_edge bad = m5_edge(CA, 0u, "svc", "rbad", "p.a", H_MAIN, LV_DEP_EDGE_FLAG_REQUIRED);
        err = m5_deps_declare(&fx, &bad, &eout);
        m5_check(&c, "error.zero_realm_args",
                 err == LV_E_INTERNAL && dg->reason == LV_REASON_INTERNAL &&
                     m5_detail_is(dg, LVMPS_DEP_DETAIL_ARGS),
                 "err=%u reason=%u detail=%s", err, dg->reason,
                 dg->detail != NULL ? dg->detail : "NULL");
        bad = m5_edge(CA, M5_REALM_A, "svc2", "rbad2", "p.a", 0u, LV_DEP_EDGE_FLAG_REQUIRED);
        err = m5_deps_declare(&fx, &bad, &eout);
        m5_check(&c, "error.protocol_required",
                 err == LV_E_OUT_OF_SCOPE && dg->reason == LV_REASON_MISSING_COVERAGE &&
                     m5_detail_is(dg, LVMPS_DEP_DETAIL_PROTOCOL_REQUIRED),
                 "err=%u reason=%u detail=%s", err, dg->reason,
                 dg->detail != NULL ? dg->detail : "NULL");
        bad = m5_edge(CA, M5_REALM_A, "svc", "r1", "p.a", H_MAIN, LV_DEP_EDGE_FLAG_REQUIRED);
        err = m5_deps_declare(&fx, &bad, &eout);
        m5_check(&c, "error.duplicate_active_edge",
                 err == LV_E_TYPE_MISMATCH && dg->reason == LV_REASON_TYPE_MISMATCH &&
                     m5_detail_is(dg, LVMPS_DEP_DETAIL_EDGE_DUPLICATE),
                 "err=%u reason=%u detail=%s", err, dg->reason,
                 dg->detail != NULL ? dg->detail : "NULL");
        lvmps_diag_clear(dg);
        err = fx.ops->withdraw_edge(fx.ops->ctx, &(lv_dep_edge_withdraw){0}, &eout, dg);
        m5_check(&c, "error.withdraw_unknown_args_or_unknown",
                 err == LV_E_INTERNAL || err == LV_E_STALE_HANDLE,
                 "err=%u detail=%s", err, dg->detail != NULL ? dg->detail : "");
        {
            lv_dep_edge_withdraw w;
            lv_dep_edge ge;
            memset(&w, 0, sizeof(w));
            w.struct_size = (uint32_t)sizeof(w);
            w.edge_id = UINT64_C(0xdeadbeef);
            w.op = m5_op(UINT64_C(0x4d355605), 1u);
            w.actor = CA;
            lvmps_diag_clear(dg);
            err = fx.ops->withdraw_edge(fx.ops->ctx, &w, &eout, dg);
            m5_check(&c, "error.unknown_edge",
                     err == LV_E_STALE_HANDLE && dg->reason == LV_REASON_HANDLE_STALE &&
                         m5_detail_is(dg, LVMPS_DEP_DETAIL_EDGE_UNKNOWN),
                     "err=%u detail=%s", err, dg->detail != NULL ? dg->detail : "");
            memset(&ge, 0, sizeof(ge));
            lvmps_diag_clear(dg);
            err = fx.ops->get_edge(fx.ops->ctx, 123456789u, &ge, dg);
            m5_check(&c, "error.get_unknown_edge",
                     err == LV_E_STALE_HANDLE && m5_detail_is(dg, LVMPS_DEP_DETAIL_EDGE_UNKNOWN),
                     "err=%u detail=%s", err, dg->detail != NULL ? dg->detail : "");
            /* withdraw CA's realm-A svc edge: wrong gen then right gen */
            memset(&ge, 0, sizeof(ge));
            lvmps_diag_clear(dg);
            err = fx.ops->get_edge(fx.ops->ctx, 0u, &ge, dg);
            /* edge ids are opaque: enumerate via list_edges(CA) */
            {
                lv_dep_edge arr[16];
                size_t cnt = 0;
                uint64_t ca_edge = 0u;
                lvmps_diag_clear(dg);
                err = fx.ops->list_edges(fx.ops->ctx, &CA, arr, 16u, &cnt, dg);
                for (size_t i = 0; i < cnt && i < 16u; i++) {
                    if (arr[i].active == 1u && arr[i].realm == M5_REALM_A &&
                        arr[i].service_key != NULL &&
                        strcmp(arr[i].service_key, "svc") == 0) {
                        ca_edge = arr[i].edge_id;
                    }
                }
                m5_check(&c, "edge.list_contains_declared", err == LV_OK && ca_edge != 0u,
                         "err=%u count=%zu", err, cnt);
                memset(&w, 0, sizeof(w));
                w.struct_size = (uint32_t)sizeof(w);
                w.edge_id = ca_edge;
                w.expected_edge_gen = 99u;
                w.reason = LV_REASON_NONE;
                w.op = m5_op(UINT64_C(0x4d355605), 2u);
                w.actor = CA;
                lvmps_diag_clear(dg);
                err = fx.ops->withdraw_edge(fx.ops->ctx, &w, &eout, dg);
                m5_check(&c, "edge.withdraw_gen_cas",
                         err == LV_E_CONSTRAINT_CHANGED &&
                             dg->reason == LV_REASON_BINDING_STALE &&
                             m5_detail_is(dg, LVMPS_DEP_DETAIL_EDGE_GEN),
                         "err=%u reason=%u detail=%s", err, dg->reason,
                         dg->detail != NULL ? dg->detail : "");
                w.expected_edge_gen = 1u;
                lvmps_diag_clear(dg);
                err = fx.ops->withdraw_edge(fx.ops->ctx, &w, &eout, dg);
                m5_check(&c, "edge.withdraw_success",
                         err == LV_OK && eout.active == 0u && eout.edge_gen == 2u,
                         "err=%u active=%u gen=%llu detail=%s", err, eout.active,
                         (unsigned long long)eout.edge_gen,
                         dg->detail != NULL ? dg->detail : "");
                lvmps_diag_clear(dg);
                err = fx.ops->withdraw_edge(fx.ops->ctx, &w, &eout, dg);
                m5_check(&c, "edge.withdraw_twice_rejected",
                         err == LV_E_STALE_HANDLE &&
                             m5_detail_is(dg, LVMPS_DEP_DETAIL_EDGE_WITHDRAWN),
                         "err=%u detail=%s", err, dg->detail != NULL ? dg->detail : "");
            }
        }
        /* candidate index and list short buffer */
        {
            lv_dep_edge arr[1];
            size_t cnt = 0u;
            lvmps_diag_clear(dg);
            err = fx.ops->candidate_index(fx.ops->ctx, M5_REALM_A, "svc", arr, 1u, &cnt, dg);
            m5_check(&c, "index.candidate_short_buffer",
                     err == LV_E_ARENA_FULL && dg->reason == LV_REASON_CAPACITY &&
                         m5_detail_is(dg, LVMPS_DEP_DETAIL_LIST) && cnt >= 2u,
                     "err=%u reason=%u detail=%s count=%zu", err, dg->reason,
                     dg->detail != NULL ? dg->detail : "", cnt);
            m5_check(&c, "index.candidate_no_cross_realm",
                     err == LV_E_ARENA_FULL && arr[0].realm == M5_REALM_A,
                     "candidate returned %zu first_realm=%llu", cnt,
                     (unsigned long long)arr[0].realm);
        }
    }

    /* --- cfg errors at end */
    {
        lv_deps_config cfg2;
        memset(&cfg2, 0, sizeof(cfg2));
        cfg2.struct_size = (uint32_t)sizeof(cfg2);
        cfg2.arena = fx.arena;
        lvmps_diag_clear(dg);
        err = fx.ops->configure(fx.ops->ctx, &cfg2, dg);
        m5_check(&c, "config.configure_twice",
                 err == LV_E_NOT_READY && dg->reason == LV_REASON_NOT_READY &&
                     m5_detail_is(dg, LVMPS_DEP_DETAIL_CONFIG),
                 "err=%u reason=%u detail=%s", err, dg->reason,
                 dg->detail != NULL ? dg->detail : "");
    }

    m5_deps_close(&fx);
    return m5_finish(&c);
}

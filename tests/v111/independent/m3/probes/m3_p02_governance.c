/* M3-P02 protocol instances / domains / module-group non-ownership / meta
 * governance (EU1/EU2; MPS-04/25/26/27). Independent public-ABI probe.
 * Oracle: O1/O2, D13 5.1.5-5.3.3, frozen public headers.
 */
#include "m3_build.h"
#include "m3_proto_model.h"

#include <stdio.h>
#include <string.h>

static m3_fixture g_fx;
static m3_services g_svc;
static lv_cell_id g_ctrl, g_ctrl2, g_sys, g_actor, g_inst1, g_inst2, g_inst3, g_plain;
static uint64_t g_ctrl_gen = 1u;
static lv_diag *g_diagp;

static int rej(lv_err err, lv_reason rs, lv_err e, lv_reason r) {
    return err == e && (r == LV_REASON_NONE || rs == r);
}
static int tok(const lv_diag *d, const char *t) {
    return d->detail != NULL && strncmp(d->detail, t, strlen(t)) == 0;
}

static lv_protocol_governance gv_at(uint64_t gen, lv_cell_id controller) {
    lv_protocol_governance g;
    lv_op_id op;
    m3_op(&g_fx, &op);
    m3_gov_init(&g, M3_FX_REALM, op, g_actor, gen, controller, 1u);
    return g;
}
static lv_protocol_governance gv(void) { return gv_at(g_ctrl_gen, g_ctrl); }

static lv_err reg_def(const char *id, uint64_t ver, const char *mname,
                      const char *sig, uint64_t *out_hash) {
    static lv_protocol_method m[1];
    lv_protocol_definition d;
    lv_protocol_record rec;
    lv_protocol_governance gov = gv();
    lv_err err;
    memset(g_diagp, 0, sizeof(*g_diagp));
    m[0] = m3_method(mname, sig, 0u, LV_PROTOCOL_EFFECT_NONE);
    m3_def_init(&d, id, ver, LV_PROTOCOL_HANDOVER_STATELESS, m, 1u, NULL, 0u, NULL);
    memset(&rec, 0, sizeof(rec));
    err = g_svc.proto->register_definition(g_svc.proto->ctx, &d, &gov, &rec, g_diagp);
    if (out_hash != NULL) *out_hash = rec.content_hash;
    return err;
}

static lv_err create_inst(uint64_t realm, lv_cell_id cell, const char *id, uint64_t ver,
                          uint64_t chash, lv_protocol_instance_record *out) {
    lv_protocol_instance_spec spec;
    lv_protocol_governance gov;
    memset(g_diagp, 0, sizeof(*g_diagp));
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
    spec.realm = realm;
    spec.cell = cell;
    spec.protocol_id = id;
    spec.protocol_version = ver;
    spec.content_hash = chash;
    if (realm == M3_FX_REALM) {
        gov = gv();
    } else {
        gov = gv_at(0u, (lv_cell_id){0, 0, 0});
        gov.realm = realm;
    }
    spec.gov = gov;
    memset(out, 0, sizeof(*out));
    return g_svc.proto->create_instance(g_svc.proto->ctx, &spec, out, g_diagp);
}

int main(void) {
    m3_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    uint64_t h_p02 = 0, h_comp = 0, h_m1 = 0, h_m2 = 0, h_m3 = 0;
    lv_protocol_instance_record inst1, inst2, rec;
    m3_init(&ctx, "M3-P02", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    g_diagp = &diag;
    lvmps_diag_clear(&diag);

    err = m3_fx_start(&g_fx, m3_plugin_dir(), &diag);
    m3_check(&ctx, "boot_initial_group_committed", err == LV_OK, "start err=%u (%s) %s",
             err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);
    err = m3_svc_load(&g_fx, &g_svc, &diag);
    m3_check(&ctx, "m3_kernel_plugins_loaded_and_ops_resolved", err == LV_OK,
             "load err=%u (%s) %s", err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) {
        m3_blocked(&ctx, "m3_services_available", "M3 ops not available: %s",
                   diag.detail ? diag.detail : "unknown");
        return m3_finish(&ctx);
    }
    err = m3_svc_cfg_protocol(&g_svc, &diag);
    m3_check(&ctx, "protocol_system_configured", err == LV_OK, "cfg err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);

    /* cells */
    err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_ctrl);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_ctrl2);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_sys);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_actor);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0},
                                         LVMPS_ROLE_PROTOCOL_INSTANCE, 4u, 1000u, &g_inst1);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0},
                                         LVMPS_ROLE_PROTOCOL_INSTANCE, 4u, 1000u, &g_inst2);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0},
                                         LVMPS_ROLE_PROTOCOL_INSTANCE, 4u, 1000u, &g_inst3);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_plain);
    m3_check(&ctx, "probe_cells_created", err == LV_OK, "err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);

    /* ---- domains: A = fixture realm with controller; B = other realm no controller ---- */
    {
        lv_protocol_domain_spec ds;
        lv_protocol_domain_record dr;
        memset(&ds, 0, sizeof(ds));
        ds.struct_size = (uint32_t)sizeof(ds);
        ds.flags = LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
        ds.realm = M3_FX_REALM;
        ds.domain_name = "m3v.p02.realmA";
        ds.system_cell = g_sys;
        ds.controller = g_ctrl;
        ds.control_gen = 1u;
        ds.evidence = m3_evidence();
        memset(&dr, 0, sizeof(dr));
        err = g_svc.proto->register_domain(g_svc.proto->ctx, &ds, &dr, &diag);
        m3_check(&ctx, "domain_a_initial_root_registered",
                 err == LV_OK && dr.realm == M3_FX_REALM && dr.control_gen == 1u,
                 "err=%u (%s) %s", err, lvmps_err_name(err),
                 diag.detail ? diag.detail : "");
        if (err != LV_OK) return m3_finish(&ctx);

        /* no controller in spec (initial root trusted material) */
        memset(&ds, 0, sizeof(ds));
        ds.struct_size = (uint32_t)sizeof(ds);
        ds.flags = LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
        ds.realm = 0x4D335202ull;
        ds.domain_name = "m3v.p02.realmB";
        ds.system_cell = g_sys;
        ds.evidence = m3_evidence();
        memset(&dr, 0, sizeof(dr));
        err = g_svc.proto->register_domain(g_svc.proto->ctx, &ds, &dr, &diag);
        m3_check(&ctx, "domain_b_initial_root_registered_without_controller",
                 err == LV_OK && dr.realm == 0x4D335202ull && dr.control_gen == 0u,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err),
                 (int)diag.reason, diag.detail ? diag.detail : "");
        /* missing INITIAL_ROOT flag rejected */
        memset(&ds, 0, sizeof(ds));
        ds.struct_size = (uint32_t)sizeof(ds);
        ds.realm = 0x4D335203ull;
        ds.domain_name = "m3v.p02.realmC";
        ds.system_cell = g_sys;
        ds.evidence = m3_evidence();
        memset(&dr, 0, sizeof(dr));
        err = g_svc.proto->register_domain(g_svc.proto->ctx, &ds, &dr, &diag);
        rs = diag.reason;
        m3_check(&ctx, "domain_without_initial_root_flag_rejected",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "protocol.scope"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* get_domain by realm identity only */
        memset(&dr, 0, sizeof(dr));
        err = g_svc.proto->get_domain(g_svc.proto->ctx, M3_FX_REALM, &dr, &diag);
        m3_check(&ctx, "get_domain_by_realm_identity",
                 err == LV_OK && dr.realm == M3_FX_REALM && dr.control_gen == 1u,
                 "err=%u", err);
        memset(&dr, 0, sizeof(dr));
        err = g_svc.proto->get_domain(g_svc.proto->ctx, 0x4D33FFFFull, &dr, &diag);
        rs = diag.reason;
        m3_check(&ctx, "get_unknown_domain_rejected",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) &&
                 tok(&diag, "protocol.unknown"),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
    }

    /* ---- definitions for instances ---- */
    m3_check(&ctx, "protocol_p02_registered", reg_def("m3v.p02", 1u, "echo",
             "echo(bytes)->bytes", &h_p02) == LV_OK, "def p02");
    m3_check(&ctx, "protocol_comp_registered", reg_def("m3v.comp", 1u, "run",
             "run(bytes)->bytes", &h_comp) == LV_OK, "def comp");
    m3_check(&ctx, "protocol_m1_registered", reg_def("m3v.m1", 1u, "one",
             "one(bytes)->bytes", &h_m1) == LV_OK, "def m1");
    m3_check(&ctx, "protocol_m2_registered", reg_def("m3v.m2", 1u, "two",
             "two(bytes)->bytes", &h_m2) == LV_OK, "def m2");
    m3_check(&ctx, "protocol_m3_registered", reg_def("m3v.m3", 1u, "one",
             "one(int)->int", &h_m3) == LV_OK, "def m3");

    /* ---- instance state machine ---- */
    err = create_inst(M3_FX_REALM, g_inst1, "m3v.p02", 1u, h_p02, &inst1);
    rs = diag.reason;
    m3_check(&ctx, "instance_created_constructed_unpublished",
             err == LV_OK && inst1.instance_id != 0u &&
             inst1.state == LV_PROTOCOL_INSTANCE_CONSTRUCTED &&
             inst1.published_at.ns == 0u && inst1.realm == M3_FX_REALM,
             "err=%u (%s) reason=%d state=%u id=%llu detail=%s", err,
             lvmps_err_name(err), (int)rs, inst1.state,
             (unsigned long long)inst1.instance_id, diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);

    /* unpublished: counts must not advertise; get_instance reports CONSTRUCTED */
    {
        lv_protocol_system_info si;
        memset(&si, 0, sizeof(si));
        si.struct_size = (uint32_t)sizeof(si);
        err = g_svc.proto->get_system_info(g_svc.proto->ctx, M3_FX_REALM, &si, &diag);
        m3_check(&ctx, "unpublished_instance_not_advertised",
                 err == LV_OK && si.instance_count >= 1u && si.published_instances == 0u,
                 "err=%u instances=%llu published=%llu", err,
                 (unsigned long long)si.instance_count,
                 (unsigned long long)si.published_instances);
    }
    {
        lv_protocol_governance gov = gv();
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->publish_instance(g_svc.proto->ctx, inst1.instance_id, &gov, &rec, &diag);
        rs = diag.reason;
        m3_check(&ctx, "publish_instance_published_with_timestamp",
                 err == LV_OK && rec.state == LV_PROTOCOL_INSTANCE_PUBLISHED &&
                 rec.published_at.ns != 0u,
                 "err=%u (%s) reason=%d state=%u published_at=%llu detail=%s", err,
                 lvmps_err_name(err), (int)rs, rec.state,
                 (unsigned long long)rec.published_at.ns,
                 diag.detail ? diag.detail : "");
        /* double publish rejected, state unchanged */
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->publish_instance(g_svc.proto->ctx, inst1.instance_id, &gov, &rec, &diag);
        rs = diag.reason;
        m3_check(&ctx, "double_publish_rejected_state_unchanged",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) &&
                 tok(&diag, "protocol.state"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
    }
    {
        lv_protocol_governance gov = gv();
        lv_protocol_attestation att;
        /* missing attestation fails closed */
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->withdraw_instance(g_svc.proto->ctx, inst1.instance_id, &gov,
                                             NULL, &rec, &diag);
        rs = diag.reason;
        m3_check(&ctx, "withdraw_without_attestation_rejected",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) &&
                 tok(&diag, "protocol.relation"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->get_instance(g_svc.proto->ctx, inst1.instance_id, &rec, &diag);
        m3_check(&ctx, "failed_withdraw_leaves_instance_published",
                 err == LV_OK && rec.state == LV_PROTOCOL_INSTANCE_PUBLISHED,
                 "err=%u state=%u", err, rec.state);
        /* valid attestation */
        m3_attest_init(&att, LV_PROTOCOL_ATTEST_DRAINED | LV_PROTOCOL_ATTEST_NO_USERS, gv().op);
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->withdraw_instance(g_svc.proto->ctx, inst1.instance_id, &gov,
                                             &att, &rec, &diag);
        rs = diag.reason;
        m3_check(&ctx, "withdraw_with_attestation_withdrawn",
                 err == LV_OK && rec.state == LV_PROTOCOL_INSTANCE_WITHDRAWN,
                 "err=%u (%s) reason=%d state=%u detail=%s", err, lvmps_err_name(err),
                 (int)rs, rec.state, diag.detail ? diag.detail : "");
        /* retire from WITHDRAWN */
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->retire_instance(g_svc.proto->ctx, inst1.instance_id, &gov,
                                           &att, &rec, &diag);
        rs = diag.reason;
        m3_check(&ctx, "retire_from_withdrawn_retired_terminal",
                 err == LV_OK && rec.state == LV_PROTOCOL_INSTANCE_RETIRED &&
                 rec.retired_at.ns != 0u,
                 "err=%u (%s) reason=%d state=%u detail=%s", err, lvmps_err_name(err),
                 (int)rs, rec.state, diag.detail ? diag.detail : "");
        /* terminal absorbed: publish/withdraw rejected */
        err = g_svc.proto->publish_instance(g_svc.proto->ctx, inst1.instance_id, &gov,
                                            &rec, &diag);
        m3_check(&ctx, "retired_instance_terminal_no_republish", err != LV_OK,
                 "err=%u", err);
    }

    /* second instance: retire before withdraw rejected; correct order works */
    err = create_inst(M3_FX_REALM, g_inst2, "m3v.p02", 1u, h_p02, &inst2);
    m3_check(&ctx, "second_instance_created", err == LV_OK, "err=%u", err);
    {
        lv_protocol_governance gov = gv();
        lv_protocol_attestation att;
        m3_attest_init(&att, LV_PROTOCOL_ATTEST_NO_USERS, gv().op);
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->retire_instance(g_svc.proto->ctx, inst2.instance_id, &gov,
                                           &att, &rec, &diag);
        rs = diag.reason;
        m3_check(&ctx, "retire_before_withdraw_rejected",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) &&
                 (tok(&diag, "protocol.phase") || tok(&diag, "protocol.state")),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        err = g_svc.proto->publish_instance(g_svc.proto->ctx, inst2.instance_id, &gov, &rec, &diag);
        m3_check(&ctx, "second_instance_published", err == LV_OK, "err=%u", err);
        err = g_svc.proto->withdraw_instance(g_svc.proto->ctx, inst2.instance_id, &gov,
                                             &att, &rec, &diag);
        m3_check(&ctx, "second_instance_withdrawn", err == LV_OK, "err=%u", err);
        err = g_svc.proto->retire_instance(g_svc.proto->ctx, inst2.instance_id, &gov,
                                           &att, &rec, &diag);
        m3_check(&ctx, "second_instance_retired", err == LV_OK, "err=%u", err);
    }

    /* negative creation paths */
    {
        /* missing definition */
        err = create_inst(M3_FX_REALM, g_inst3, "m3v.nodef", 1u, 0x1234ull, &rec);
        rs = diag.reason;
        m3_check(&ctx, "instance_with_missing_definition_rejected",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) &&
                 tok(&diag, "protocol.phase"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* cell without PROTOCOL_INSTANCE role */
        err = create_inst(M3_FX_REALM, g_plain, "m3v.p02", 1u, h_p02, &rec);
        rs = diag.reason;
        m3_check(&ctx, "instance_with_non_role_cell_rejected",
                 err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        /* cross-realm: cell from realm A cannot be an instance in realm B */
        err = create_inst(0x4D335202ull, g_inst3, "m3v.p02", 1u, h_p02, &rec);
        rs = diag.reason;
        m3_check(&ctx, "instance_in_other_realm_with_foreign_cell_rejected",
                 err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        /* unknown instance publish */
        {
            lv_protocol_governance gov = gv();
            err = g_svc.proto->publish_instance(g_svc.proto->ctx, 0xFEEDFACEull, &gov,
                                                &rec, &diag);
            rs = diag.reason;
            m3_check(&ctx, "publish_unknown_instance_rejected",
                     rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) &&
                     tok(&diag, "protocol.unknown"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
    }

    /* ---- cross-realm isolation observables: realm B sees no A instance ---- */
    {
        lv_protocol_instance_record rows[4];
        size_t cnt = 0;
        memset(rows, 0, sizeof(rows));
        err = g_svc.proto->list_instances(g_svc.proto->ctx, 0x4D335202ull, rows, 4u, &cnt, &diag);
        m3_check(&ctx, "list_instances_other_realm_empty", err == LV_OK && cnt == 0u,
                 "err=%u count=%zu", err, cnt);
        memset(rows, 0, sizeof(rows));
        err = g_svc.proto->list_instances(g_svc.proto->ctx, M3_FX_REALM, rows, 4u, &cnt, &diag);
        m3_check(&ctx, "list_instances_realm_a_returns_own_instances",
                 err == LV_OK && cnt == 2u, "err=%u count=%zu", err, cnt);
        memset(rows, 0, sizeof(rows));
        err = g_svc.proto->list_instances(g_svc.proto->ctx, M3_FX_REALM, rows, 1u, &cnt, &diag);
        m3_check(&ctx, "list_instances_short_buffer_arena_full_with_total",
                 err == LV_E_ARENA_FULL && cnt == 2u, "err=%u count=%zu", err, cnt);
        {
            lv_protocol_system_info si;
            memset(&si, 0, sizeof(si));
            si.struct_size = (uint32_t)sizeof(si);
            err = g_svc.proto->get_system_info(g_svc.proto->ctx, 0x4D335202ull, &si, &diag);
            m3_check(&ctx, "system_info_realm_b_has_zero_instances_and_defs_global",
                     err == LV_OK && si.instance_count == 0u &&
                     si.published_instances == 0u && si.definition_count >= 5u,
                     "err=%u inst=%llu pub=%llu defs=%llu", err,
                     (unsigned long long)si.instance_count,
                     (unsigned long long)si.published_instances,
                     (unsigned long long)si.definition_count);
        }
    }

    /* ---- composition members ---- */
    {
        lv_protocol_instance_record m1i, m2i, m3i, comp;
        uint64_t m1_id = 0, m2_id = 0, m3_id = 0;
        err = create_inst(M3_FX_REALM, g_inst1, "m3v.m1", 1u, h_m1, &m1i);
        m1_id = m1i.instance_id;
        if (err == LV_OK) { err = create_inst(M3_FX_REALM, g_inst2, "m3v.m2", 1u, h_m2, &m2i); m2_id = m2i.instance_id; }
        if (err == LV_OK) { err = create_inst(M3_FX_REALM, g_inst3, "m3v.m3", 1u, h_m3, &m3i); m3_id = m3i.instance_id; }
        m3_check(&ctx, "member_instances_created", err == LV_OK, "err=%u", err);
        {
            lv_protocol_member_ref mem[2];
            lv_protocol_instance_spec spec;
            lv_protocol_governance gov = gv();
            memset(mem, 0, sizeof(mem));
            mem[0].instance_id = m1_id; mem[0].realm = M3_FX_REALM; mem[0].content_hash = h_m1;
            mem[1].instance_id = m2_id; mem[1].realm = M3_FX_REALM; mem[1].content_hash = h_m2;
            memset(&spec, 0, sizeof(spec));
            spec.struct_size = (uint32_t)sizeof(spec);
            spec.gov = gov;
            spec.realm = M3_FX_REALM;
            spec.cell = g_inst1; /* role PROTOCOL_INSTANCE */
            spec.protocol_id = "m3v.comp";
            spec.protocol_version = 1u;
            spec.content_hash = h_comp;
            spec.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
            spec.member_count = 2u;
            spec.members = mem;
            memset(&comp, 0, sizeof(comp));
            err = g_svc.proto->create_instance(g_svc.proto->ctx, &spec, &comp, &diag);
            m3_check(&ctx, "composite_instance_with_valid_members_created",
                     err == LV_OK && comp.member_count == 2u,
                     "err=%u (%s) members=%u detail=%s", err, lvmps_err_name(err),
                     comp.member_count, diag.detail ? diag.detail : "");
        }
        /* conflicting same-name methods with different signature rejected */
        {
            static const char *const exposed[] = {"one"};
            lv_protocol_member_ref mem[2];
            lv_protocol_instance_spec spec;
            lv_protocol_governance gov = gv();
            memset(mem, 0, sizeof(mem));
            mem[0].instance_id = m1_id; mem[0].realm = M3_FX_REALM; mem[0].content_hash = h_m1;
            mem[1].instance_id = m3_id; mem[1].realm = M3_FX_REALM; mem[1].content_hash = h_m3;
            memset(&spec, 0, sizeof(spec));
            spec.struct_size = (uint32_t)sizeof(spec);
            spec.gov = gov;
            spec.realm = M3_FX_REALM;
            spec.cell = g_inst2;
            spec.protocol_id = "m3v.comp";
            spec.protocol_version = 1u;
            spec.content_hash = h_comp;
            spec.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
            spec.member_count = 2u;
            spec.members = mem;
            spec.exposed_method_count = 1u;
            spec.exposed_methods = exposed;
            memset(&comp, 0, sizeof(comp));
            err = g_svc.proto->create_instance(g_svc.proto->ctx, &spec, &comp, &diag);
            rs = diag.reason;
            m3_check(&ctx, "composite_conflicting_same_name_methods_rejected",
                     err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                     lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        }
        /* unknown member instance rejected */
        {
            lv_protocol_member_ref mem[1];
            lv_protocol_instance_spec spec;
            lv_protocol_governance gov = gv();
            memset(mem, 0, sizeof(mem));
            mem[0].instance_id = 0xABCDEF01ull; mem[0].realm = M3_FX_REALM; mem[0].content_hash = h_m1;
            memset(&spec, 0, sizeof(spec));
            spec.struct_size = (uint32_t)sizeof(spec);
            spec.gov = gov;
            spec.realm = M3_FX_REALM;
            spec.cell = g_inst2;
            spec.protocol_id = "m3v.comp";
            spec.protocol_version = 1u;
            spec.content_hash = h_comp;
            spec.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
            spec.member_count = 1u;
            spec.members = mem;
            memset(&comp, 0, sizeof(comp));
            err = g_svc.proto->create_instance(g_svc.proto->ctx, &spec, &comp, &diag);
            m3_check(&ctx, "composite_unknown_member_rejected", err != LV_OK,
                     "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                     diag.detail ? diag.detail : "");
        }
    }

    /* ---- module group membership is not ownership: remove_group keeps published instance ---- */
    {
        lv_protocol_instance_record pubinst;
        lv_cell_id cand;
        lv_protocol_governance gov = gv();
        lv_protocol_impl_decl decl;
        lv_protocol_impl_record irec;
        lv_protocol_impl_ref ref;
        lv_group_protocol_req reqs[1];
        lv_module_group grp;
        lv_module_group_record grprec;
        lv_group_member_eval ev;
        lv_protocol_attestation att;
        err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 500u, &cand);
        m3_check(&ctx, "group_candidate_cell_created", err == LV_OK, "err=%u", err);
        /* declare implementation for m3v.p02 */
        memset(&decl, 0, sizeof(decl));
        decl.struct_size = (uint32_t)sizeof(decl);
        decl.gov = gv();
        decl.cell = cand;
        decl.plugin_id = "m3v.p02.plugin";
        decl.plugin_id_hash = m3_fnv1a64(decl.plugin_id, strlen(decl.plugin_id));
        decl.plugin_version = 1u;
        decl.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
        ref = m3_impl_ref("m3v.p02", 1u, h_p02, 0u, NULL, 0u);
        decl.impl_count = 1u;
        decl.impls = &ref;
        decl.declaration_evidence = m3_evidence();
        memset(&irec, 0, sizeof(irec));
        err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &irec, &diag);
        m3_check(&ctx, "group_candidate_impl_registered", err == LV_OK, "err=%u", err);
        /* register group requiring m3v.p02 */
        memset(reqs, 0, sizeof(reqs));
        reqs[0].protocol_id = "m3v.p02";
        reqs[0].protocol_version = 1u;
        reqs[0].content_hash = h_p02;
        memset(&grp, 0, sizeof(grp));
        grp.struct_size = (uint32_t)sizeof(grp);
        grp.group_id = "m3v.p02.group";
        grp.group_version = 1u;
        grp.match_mode = LV_GROUP_MATCH_ALL;
        grp.protocol_count = 1u;
        grp.protocols = reqs;
        memset(&grprec, 0, sizeof(grprec));
        gov = gv();
        err = g_svc.proto->register_group(g_svc.proto->ctx, &grp, &gov, &grprec, &diag);
        m3_check(&ctx, "group_registered", err == LV_OK, "err=%u", err);
        memset(&ev, 0, sizeof(ev));
        err = g_svc.proto->evaluate_member(g_svc.proto->ctx, "m3v.p02.group", 1u,
                                           cand, &ev, &diag);
        m3_check(&ctx, "group_candidate_is_member", err == LV_OK && ev.state == LV_MEMBER_MEMBER,
                 "err=%u state=%u", err, ev.state);
        /* create+publish an instance of m3v.p02 on another cell; group must not own it */
        err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, LVMPS_ROLE_PROTOCOL_INSTANCE,
                           4u, 500u, &g_inst3);
        err = create_inst(M3_FX_REALM, g_inst3, "m3v.p02", 1u, h_p02, &pubinst);
        if (err == LV_OK) {
            gov = gv();
            err = g_svc.proto->publish_instance(g_svc.proto->ctx, pubinst.instance_id,
                                                &gov, &pubinst, &diag);
        }
        m3_check(&ctx, "group_member_instance_published", err == LV_OK, "err=%u", err);
        /* remove group with attestation; instance must stay PUBLISHED */
        m3_attest_init(&att, LV_PROTOCOL_ATTEST_NO_BINDINGS, gv().op);
        gov = gv();
        err = g_svc.proto->remove_group(g_svc.proto->ctx, "m3v.p02.group", 1u, &gov, &att, &diag);
        m3_check(&ctx, "remove_group_succeeds_with_attestation", err == LV_OK, "err=%u", err);
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->get_instance(g_svc.proto->ctx, pubinst.instance_id, &rec, &diag);
        m3_check(&ctx, "remove_group_does_not_destroy_published_instance",
                 err == LV_OK && rec.state == LV_PROTOCOL_INSTANCE_PUBLISHED,
                 "err=%u state=%u", err, rec.state);
        memset(&irec, 0, sizeof(irec));
        err = g_svc.proto->get_implementation(g_svc.proto->ctx, cand, &irec, &diag);
        m3_check(&ctx, "remove_group_does_not_delete_implementation_declaration",
                 err == LV_OK, "err=%u", err);
    }

    /* ---- meta-protocol governance: install_meta rules and control generation ---- */
    {
        lv_meta_install_spec is;
        lv_meta_install_record ir, ir2;
        lv_protocol_governance gov;
        lv_op_id op;
        uint64_t old_gen = 1u;
        uint64_t new_gen = 0u;
        uint32_t passed = LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2 | LV_BOOT_CHECK_A3;

        /* INITIAL_ROOT on existing domain rejected */
        memset(&is, 0, sizeof(is));
        is.struct_size = (uint32_t)sizeof(is);
        is.flags = LV_META_INSTALL_INITIAL_ROOT;
        gov = gv();
        is.gov = gov;
        is.realm = M3_FX_REALM;
        is.candidate_cell = g_ctrl2;
        is.rules_ref = "m3v.rules";
        is.rules_control_gen = 1u;
        is.kernel_auth_ref = 0x1111ull;
        is.checks_passed = passed;
        is.checks_failed = 0u;
        is.mode = LV_MODE_RESTRICTED;
        is.evidence = m3_evidence();
        memset(&ir, 0, sizeof(ir));
        err = g_svc.proto->install_meta(g_svc.proto->ctx, &is, &ir, &diag);
        rs = diag.reason;
        m3_check(&ctx, "install_meta_initial_root_on_existing_domain_rejected",
                 err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");

        /* base REPLACE spec builder */
        #define MK_REPLACE(actor_, gen_, controller_, oldgen_, rulesgen_, candidate_, failed_, passed_, out_) \
            do { \
                memset(&is, 0, sizeof(is)); \
                is.struct_size = (uint32_t)sizeof(is); \
                is.flags = LV_META_INSTALL_REPLACE; \
                m3_op(&g_fx, &op); \
                m3_gov_init(&gov, M3_FX_REALM, op, (actor_), (gen_), (controller_), 1u); \
                is.gov = gov; \
                is.realm = M3_FX_REALM; \
                is.old_control_gen = (oldgen_); \
                is.candidate_cell = (candidate_); \
                is.candidate_instance_id = 0u; \
                is.candidate_protocol_id = "m3v.p02"; \
                is.candidate_protocol_version = 1u; \
                is.candidate_content_hash = h_p02; \
                is.rules_ref = "m3v.rules"; \
                is.rules_control_gen = (rulesgen_); \
                is.kernel_auth_ref = 0x2222ull; \
                is.checks_passed = (passed_); \
                is.checks_failed = (failed_); \
                is.mode = LV_MODE_RESTRICTED; \
                is.evidence = m3_evidence(); \
                memset(&(out_), 0, sizeof(out_)); \
            } while (0)

        /* candidate self-validation rejected */
        MK_REPLACE(g_ctrl2, 1u, g_ctrl, 1u, 1u, g_ctrl2, 0u, passed, ir);
        err = g_svc.proto->install_meta(g_svc.proto->ctx, &is, &ir, &diag);
        rs = diag.reason;
        m3_check(&ctx, "install_meta_candidate_self_approval_rejected",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "protocol.self_publish"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* stale control generation */
        MK_REPLACE(g_actor, 7u, g_ctrl, 1u, 1u, g_ctrl2, 0u, passed, ir);
        err = g_svc.proto->install_meta(g_svc.proto->ctx, &is, &ir, &diag);
        rs = diag.reason;
        m3_check(&ctx, "install_meta_stale_control_gen_rejected",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "protocol.control_stale"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* stale controller identity */
        MK_REPLACE(g_actor, 1u, g_ctrl2, 1u, 1u, g_ctrl2, 0u, passed, ir);
        err = g_svc.proto->install_meta(g_svc.proto->ctx, &is, &ir, &diag);
        rs = diag.reason;
        m3_check(&ctx, "install_meta_wrong_controller_rejected",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "protocol.control_stale"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* rules_control_gen must be current (not candidate new rules) */
        MK_REPLACE(g_actor, 1u, g_ctrl, 1u, 2u, g_ctrl2, 0u, passed, ir);
        err = g_svc.proto->install_meta(g_svc.proto->ctx, &is, &ir, &diag);
        rs = diag.reason;
        m3_check(&ctx, "install_meta_rules_control_gen_not_current_rejected",
                 err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        /* checks_failed != 0 rejected */
        MK_REPLACE(g_actor, 1u, g_ctrl, 1u, 1u, g_ctrl2, 1u, passed, ir);
        err = g_svc.proto->install_meta(g_svc.proto->ctx, &is, &ir, &diag);
        rs = diag.reason;
        m3_check(&ctx, "install_meta_checks_failed_rejected",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "protocol.validate"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* old_control_gen mismatch rejected */
        MK_REPLACE(g_actor, 1u, g_ctrl, 2u, 1u, g_ctrl2, 0u, passed, ir);
        err = g_svc.proto->install_meta(g_svc.proto->ctx, &is, &ir, &diag);
        rs = diag.reason;
        m3_check(&ctx, "install_meta_old_control_gen_mismatch_rejected",
                 err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        /* failed installs left control_gen/controller untouched */
        {
            lv_protocol_domain_record dr;
            memset(&dr, 0, sizeof(dr));
            err = g_svc.proto->get_domain(g_svc.proto->ctx, M3_FX_REALM, &dr, &diag);
            m3_check(&ctx, "failed_meta_installs_leave_control_unchanged",
                     err == LV_OK && dr.controller.instance == g_ctrl.instance &&
                     dr.control_gen == old_gen,
                     "err=%u controller=%llu gen=%llu", err,
                     (unsigned long long)dr.controller.instance,
                     (unsigned long long)dr.control_gen);
        }
        /* valid REPLACE */
        MK_REPLACE(g_actor, 1u, g_ctrl, 1u, 1u, g_ctrl2, 0u, passed, ir);
        err = g_svc.proto->install_meta(g_svc.proto->ctx, &is, &ir, &diag);
        rs = diag.reason;
        new_gen = ir.new_control_gen;
        m3_check(&ctx, "install_meta_replace_commits_and_advances_control_gen",
                 err == LV_OK && ir.outcome == 1u && new_gen > old_gen &&
                 ir.old_control_gen == old_gen &&
                 ir.new_controller.instance == g_ctrl2.instance &&
                 ir.checks_passed == passed && ir.checks_failed == 0u &&
                 ir.kernel_auth_ref == 0x2222ull,
                 "err=%u (%s) reason=%d outcome=%u old=%llu new=%llu ctrl=%llu detail=%s",
                 err, lvmps_err_name(err), (int)rs, ir.outcome,
                 (unsigned long long)ir.old_control_gen,
                 (unsigned long long)ir.new_control_gen,
                 (unsigned long long)ir.new_controller.instance,
                 diag.detail ? diag.detail : "");
        if (err != LV_OK) return m3_finish(&ctx);
        /* audit record readable */
        memset(&ir2, 0, sizeof(ir2));
        err = g_svc.proto->get_meta_install(g_svc.proto->ctx, ir.install_id, &ir2, &diag);
        m3_check(&ctx, "meta_install_audit_record_readable",
                 err == LV_OK && ir2.install_id == ir.install_id &&
                 ir2.new_control_gen == new_gen && ir2.op.sequence != 0u,
                 "err=%u id=%llu gen=%llu", err, (unsigned long long)ir2.install_id,
                 (unsigned long long)ir2.new_control_gen);

        /* old controller command rejected after replacement */
        g_ctrl_gen = old_gen;
        err = reg_def("m3v.oldctrl", 1u, "echo", "echo(bytes)->bytes", NULL);
        rs = diag.reason;
        m3_check(&ctx, "old_controller_command_rejected_after_meta_replace",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "protocol.control_stale"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* new controller command accepted */
        g_ctrl = g_ctrl2;
        g_ctrl_gen = new_gen;
        err = reg_def("m3v.newctrl", 1u, "echo", "echo(bytes)->bytes", NULL);
        rs = diag.reason;
        m3_check(&ctx, "new_controller_command_accepted_after_meta_replace",
                 err == LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        /* candidate (new controller) cannot self-approve another replace:
         * candidate = g_ctrl, actor = g_ctrl (self) -> self_publish */
        MK_REPLACE(g_ctrl, new_gen, g_ctrl2, new_gen, new_gen, g_ctrl, 0u, passed, ir);
        err = g_svc.proto->install_meta(g_svc.proto->ctx, &is, &ir, &diag);
        rs = diag.reason;
        m3_check(&ctx, "install_meta_self_publish_rejected_for_new_controller",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "protocol.self_publish"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        #undef MK_REPLACE

        /* system info reflects new controller/generation */
        {
            lv_protocol_system_info si;
            memset(&si, 0, sizeof(si));
            si.struct_size = (uint32_t)sizeof(si);
            err = g_svc.proto->get_system_info(g_svc.proto->ctx, M3_FX_REALM, &si, &diag);
            m3_check(&ctx, "system_info_reflects_new_controller_and_generation",
                     err == LV_OK && si.control_gen == new_gen &&
                     si.controller.instance == g_ctrl2.instance &&
                     si.meta_install_count >= 1u,
                     "err=%u gen=%llu ctrl=%llu installs=%llu", err,
                     (unsigned long long)si.control_gen,
                     (unsigned long long)si.controller.instance,
                     (unsigned long long)si.meta_install_count);
        }
    }

    /* ---- selfcheck and stats ---- */
    {
        lv_meta_selfcheck_report sc;
        lv_protocol_system_stats st;
        memset(&sc, 0, sizeof(sc));
        sc.struct_size = (uint32_t)sizeof(sc);
        err = g_svc.proto->selfcheck(g_svc.proto->ctx, M3_FX_REALM, LV_META_SELFCHECK_ALL, &sc, &diag);
        m3_check(&ctx, "selfcheck_clean_after_lifecycle_and_meta_replace",
                 err == LV_OK && sc.failed == 0u && sc.domain_count >= 2u &&
                 sc.meta_install_count >= 1u,
                 "err=%u failed=%u domains=%llu installs=%llu", err, sc.failed,
                 (unsigned long long)sc.domain_count,
                 (unsigned long long)sc.meta_install_count);
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = g_svc.proto->stats(g_svc.proto->ctx, &st, &diag);
        m3_check(&ctx, "stats_include_stale_and_self_publish_rejects",
                 err == LV_OK && st.stale_control_rejects >= 2u &&
                 st.self_publish_rejects >= 2u && st.instances >= 3u,
                 "err=%u stale=%llu selfpub=%llu inst=%llu", err,
                 (unsigned long long)st.stale_control_rejects,
                 (unsigned long long)st.self_publish_rejects,
                 (unsigned long long)st.instances);
    }

    return m3_finish(&ctx);
}

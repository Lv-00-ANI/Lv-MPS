/* M2-P05 编译检查视图/重验/缓存失效/view_epoch/gate 版本拒绝 (EU6; MPS-42/47).
 *
 * Independent public-ABI probe (V lane, task-30). Oracle: O6/O3, D13 5.4/6.5/
 * 11.1/12, T5 MPS-42/47, frozen M2 public headers.
 */
#include "m2_helpers.h"
#include <lvmps/kernel/cic.h>

#include <stdio.h>
#include <string.h>

static m2_fixture g_fx;

#define T_ID 0xD001ull
#define T_TAG 0x3401u
#define T_NAME "user.m2v.p05.type"
#define C1_ID "user.m2v.p05.checker.C1"
#define C2_ID "user.m2v.p05.checker.C2"

typedef struct p05_pair {
    uint64_t id;
    uint32_t tag;
    lv_type_record type;
    lv_checker_record checker;
} p05_pair;

static lv_err p05_pair_make(uint64_t type_id, uint64_t type_version, uint32_t tag,
                            const char *checker_id, lv_err (*check)(void *, const lv_checker_query *, lv_verdict *),
                            void *ctx, uint64_t content_hash, const char *scope,
                            p05_pair *out, lv_diag *diag) {
    lv_checker_dep dep;
    lv_checker_ops ops;
    lv_checker_registration creg;
    lv_type_registration treg;
    lv_type_ref memb;
    lv_model_scope mscope;
    lv_type_composition comp;
    lv_type_ownership own;
    static const char *const sc[] = {"construct"};
    static const char *const fl[] = {"field"};
    static const char *const pr[] = {"protocol"};
    static const char *const ef[] = {"effect"};
    static const char *const tr[] = {"transfer by explicit owner grant"};
    static const char *const en[] = {"release on END"};
    static const char *const ob[] = {"holder obligation"};
    uint8_t model[1024];
    size_t mlen;
    lv_err err;
    memset(out, 0, sizeof(*out));
    out->id = type_id;
    out->tag = tag;
    err = m2_root_dep(&g_fx, &dep, NULL, NULL, diag);
    if (err != LV_OK) return err;
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = LV_CHECKER_FAST;
    ops.version = (uint32_t)type_version;
    ops.checker_id = checker_id;
    ops.checker_id_hash = lvmps_fnv1a64(checker_id, strlen(checker_id));
    ops.type_id = type_id;
    ops.type_version = type_version;
    ops.content_hash = content_hash;
    ops.budget.steps = 200000ull;
    ops.budget.bytes = 65536ull;
    ops.budget.depth = 8u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.ctx = ctx;
    ops.check = check;
    memset(&creg, 0, sizeof(creg));
    creg.struct_size = (uint32_t)sizeof(creg);
    creg.origin = LV_TYPE_ORIGIN_USER;
    creg.ops = &ops;
    memset(&out->checker, 0, sizeof(out->checker));
    out->checker.struct_size = (uint32_t)sizeof(out->checker);
    err = g_fx.services.type_system->register_checker(g_fx.services.type_system->ctx,
                                                      &creg, &out->checker, diag);
    if (err != LV_OK) return err;

    mlen = m2_model_minimal(model, sizeof(model), scope, "abstraction", "residual");
    if (mlen == 0u) return LV_E_INTERNAL;
    memset(&treg, 0, sizeof(treg));
    memset(&memb, 0, sizeof(memb));
    memset(&mscope, 0, sizeof(mscope));
    memset(&comp, 0, sizeof(comp));
    memset(&own, 0, sizeof(own));
    treg.struct_size = (uint32_t)sizeof(treg);
    treg.origin = LV_TYPE_ORIGIN_USER;
    treg.handle_type_tag = tag;
    treg.type_id = type_id;
    treg.type_version = type_version;
    treg.type_id_name = T_NAME;
    treg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    treg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
    treg.model.bytes = model;
    treg.model.len = mlen;
    treg.model.content_hash = lvmps_fnv1a64(model, mlen);
    mscope.summary = scope;
    mscope.residual_note = "behavior residual not modeled";
    treg.scope = mscope;
    treg.checker.checker_id = checker_id;
    treg.checker.checker_id_hash = ops.checker_id_hash;
    treg.checker.checker_version = (uint32_t)type_version;
    memb.type_id = LV_BASE_TYPE_MEMORY;
    memb.type_version = 1u;
    memb.role = LV_TYPE_MEMBER_COMPONENT;
    comp.constructors = sc;
    comp.constructor_count = 1u;
    comp.fields = fl;
    comp.field_count = 1u;
    comp.protocols = pr;
    comp.protocol_count = 1u;
    comp.effect_specs = ef;
    comp.effect_spec_count = 1u;
    comp.members = &memb;
    comp.member_count = 1u;
    treg.composition = comp;
    own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_LIFECYCLE;
    own.default_owner = "resource owner";
    own.transfer_rules = tr;
    own.transfer_rule_count = 1u;
    own.obligations = ob;
    own.obligation_count = 1u;
    own.end_actions = en;
    own.end_action_count = 1u;
    treg.ownership = own;
    memset(&out->type, 0, sizeof(out->type));
    out->type.struct_size = (uint32_t)sizeof(out->type);
    return g_fx.services.type_system->register_type(g_fx.services.type_system->ctx,
                                                    &treg, &out->type, diag);
}

static lv_err p05_task_make(uint32_t tag, lv_cell_id *out_task, lv_handle *out_target,
                            lv_diag *diag) {
    lv_allow_entry e;
    lv_cell_id none;
    lv_gate_versions gv;
    lv_auth_binding_record auth;
    lv_allow_binding binding;
    lv_allow_view_spec vs;
    lv_allow_view_info vi;
    lv_err err;
    memset(&none, 0, sizeof(none));
    memset(&e, 0, sizeof(e));
    e.effect_kind = LV_EFFECT_NONE;
    e.target_type = 0u;
    e.flags = LV_ALLOW_ENTRY_ALLOW;
    err = m2_fx_make_task(&g_fx, none, 100u, 4u, out_task, diag);
    if (err != LV_OK) return err;
    memset(&vs, 0, sizeof(vs));
    memset(&vi, 0, sizeof(vi));
    vs.struct_size = (uint32_t)sizeof(vs);
    vs.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    vs.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    vs.entry_count = 1u;
    vs.entry_size = (uint32_t)sizeof(e);
    vs.entries = &e;
    err = g_fx.services.constraint->compile(g_fx.services.constraint->ctx, &vs, &vi, diag);
    if (err != LV_OK) return err;
    memset(&binding, 0, sizeof(binding));
    err = g_fx.services.constraint->install(g_fx.services.constraint->ctx, out_task,
                                            vi.view_id, vi.view_version, &binding, diag);
    if (err != LV_OK) return err;
    memset(&auth, 0, sizeof(auth));
    auth.struct_size = (uint32_t)sizeof(auth);
    auth.kind = LV_AUTH_BINDING_KERNEL_DEFAULT;
    auth.task = *out_task;
    auth.policy_version = 1u;
    auth.binding_gen = 1u;
    auth.task_gen = 1u;
    err = g_fx.services.kernel_auth->bind(g_fx.services.kernel_auth->ctx, &auth, &auth, diag);
    if (err != LV_OK) return err;
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = binding.view_epoch;
    gv.service_gen = 1u;
    gv.binding_gen = 1u;
    gv.task_gen = 1u;
    gv.type_version = 1u;
    gv.auth_version = auth.auth_version;
    gv.constraint_version = binding.constraint_version;
    err = lvmps_gate_set_versions(g_fx.gate, out_task, &gv, diag);
    if (err != LV_OK) return err;
    memset(out_target, 0, sizeof(*out_target));
    return m2_fx_issue_target(&g_fx, *out_task, tag, LV_MODE_RESTRICTED, out_target, diag);
}

static int p05_view_get(uint64_t type_id, uint64_t type_version, lv_check_view_info *out) {
    lv_check_view_filter f;
    lv_diag d;
    lvmps_diag_clear(&d);
    memset(&f, 0, sizeof(f));
    memset(out, 0, sizeof(*out));
    f.struct_size = (uint32_t)sizeof(f);
    f.type_id = type_id;
    f.type_version = type_version;
    out->struct_size = (uint32_t)sizeof(*out);
    return g_fx.services.type_system->get_check_view(g_fx.services.type_system->ctx,
                                                     &f, out, &d) == LV_OK;
}

static lv_err p05_invoke(lv_cell_id task, lv_handle target, uint32_t tag,
                         uint64_t type_version, m2_target_obs *tobs,
                         lv_finish_report *report, lv_diag *diag) {
    lv_gate_request req;
    lv_gate_versions installed;
    lv_err err;
    memset(&installed, 0, sizeof(installed));
    err = lvmps_gate_get_versions(g_fx.gate, &task, &installed, diag);
    if (err != LV_OK) return err;
    err = m2_fx_request(&g_fx, task, target, tag, LV_EFFECT_NONE, 0u, &req, diag);
    if (err != LV_OK) return err;
    req.mode = LV_MODE_RESTRICTED;
    req.versions = installed;
    req.versions.type_version = type_version;
    return lvmps_gate_invoke(g_fx.gate, &req, m2_target_count, tobs, report, diag);
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason reason;
    p05_pair v1, v2;
    lv_cell_id task;
    lv_handle target;
    lv_check_view_info view1, view2, vi;
    lv_check_view_stats vs0, vs1, vs2;
    m2_target_obs tobs;
    lv_finish_report report;
    lv_gate_request req;
    lv_gate_versions gv;
    lv_allow_binding rebind;
    char detail[M2_DETAIL_MAX];
    m2_init(&ctx, "M2-P05", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);
    err = m2_fx_start(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "boot_committed", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);

    err = p05_pair_make(T_ID, 1u, T_TAG, C1_ID, m2_check_legal, NULL, 0xA1A1A1A1ull,
                        "m2v.p05.scope.v1", &v1, &diag);
    m2_check(&ctx, "type_v1_registered_auto_compiles_view", err == LV_OK,
             "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);

    /* --- view descriptor from registration --- */
    m2_check(&ctx, "registered_type_has_valid_check_view",
             p05_view_get(T_ID, 1u, &view1) && view1.state == LV_CHECK_VIEW_VALID &&
             view1.view_format == LVMPS_CHECK_VIEW_FORMAT_V1 &&
             view1.representation == LVMPS_CHECK_VIEW_REPR_V1 &&
             view1.type_id == T_ID && view1.type_version == 1u &&
             view1.type_content_hash == v1.type.content_hash &&
             view1.checker_id != NULL && strcmp(view1.checker_id, C1_ID) == 0 &&
             view1.checker_version == 1u && view1.path_class == LV_CHECKER_FAST &&
             view1.checker_content_hash == 0xA1A1A1A1ull &&
             view1.budget.steps == 200000ull && view1.model_content_hash != 0u &&
             view1.closure_count >= 2u && view1.closure_hash != 0u &&
             view1.root_depth == 1u && view1.root_type_id == LV_BASE_TYPE_MEMORY &&
             view1.cic_evidence_kind == LV_EVIDENCE_CIC &&
             view1.cic_evidence_version == LVMPS_CIC_EVIDENCE_VERSION &&
             view1.cic_evidence_digest != 0u && view1.content_hash != 0u &&
             view1.view_id != 0u && view1.view_version != 0u && view1.view_epoch != 0u,
             "state=%u fmt=%u repr=%u checker=%s v=%u path=%u steps=%llu closure=%u root=%llu/%u ev_kind=%u ev_v=%u",
             view1.state, view1.view_format, view1.representation,
             view1.checker_id ? view1.checker_id : "(null)", view1.checker_version,
             view1.path_class, (unsigned long long)view1.budget.steps,
             view1.closure_count, (unsigned long long)view1.root_type_id,
             view1.root_depth, view1.cic_evidence_kind, view1.cic_evidence_version);

    memset(&vs0, 0, sizeof(vs0));
    vs0.struct_size = (uint32_t)sizeof(vs0);
    g_fx.services.type_system->check_view_stats(g_fx.services.type_system->ctx, &vs0, NULL);

    /* compile idempotent -> hit, same view */
    {
        lv_check_view_spec spec;
        memset(&spec, 0, sizeof(spec));
        memset(&vi, 0, sizeof(vi));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.type_id = T_ID;
        spec.type_version = 1u;
        spec.view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
        spec.representation = LVMPS_CHECK_VIEW_REPR_V1;
        vi.struct_size = (uint32_t)sizeof(vi);
        err = g_fx.services.type_system->compile_check_view(g_fx.services.type_system->ctx,
                                                            &spec, &vi, &diag);
        m2_check(&ctx, "compile_valid_view_idempotent_hit",
                 err == LV_OK && vi.view_id == view1.view_id &&
                 vi.view_version == view1.view_version && vi.state == LV_CHECK_VIEW_VALID &&
                 vi.content_hash == view1.content_hash,
                 "err=%u view=%llu/%llu vs %llu/%llu state=%u", err,
                 (unsigned long long)vi.view_id, (unsigned long long)vi.view_version,
                 (unsigned long long)view1.view_id, (unsigned long long)view1.view_version,
                 vi.state);
        memset(&vs1, 0, sizeof(vs1));
        vs1.struct_size = (uint32_t)sizeof(vs1);
        g_fx.services.type_system->check_view_stats(g_fx.services.type_system->ctx, &vs1, NULL);
        m2_check(&ctx, "compile_hit_counted",
                 vs1.compile_hits >= vs0.compile_hits + 1u && vs1.compiles == vs0.compiles,
                 "hits %llu->%llu compiles %llu->%llu",
                 (unsigned long long)vs0.compile_hits,
                 (unsigned long long)vs1.compile_hits,
                 (unsigned long long)vs0.compiles, (unsigned long long)vs1.compiles);
    }

    /* compile negative: unknown type / bad format / bad representation */
    {
        lv_check_view_spec spec;
        memset(&spec, 0, sizeof(spec));
        memset(&vi, 0, sizeof(vi));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.type_id = 0xDEAD0001ull;
        spec.type_version = 1u;
        spec.view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
        spec.representation = LVMPS_CHECK_VIEW_REPR_V1;
        vi.struct_size = (uint32_t)sizeof(vi);
        err = g_fx.services.type_system->compile_check_view(g_fx.services.type_system->ctx,
                                                            &spec, &vi, &diag);
        reason = diag.reason;
        m2_check(&ctx, "compile_unknown_type_rejected_view_unknown",
                 err == LV_E_OUT_OF_SCOPE && reason == LV_REASON_MISSING_COVERAGE &&
                 diag.detail != NULL && strcmp(diag.detail, LVMPS_DETAIL_VIEW_UNKNOWN) == 0,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err),
                 (int)reason, diag.detail ? diag.detail : "(null)");
        spec.type_id = T_ID;
        spec.view_format = 99u;
        err = g_fx.services.type_system->compile_check_view(g_fx.services.type_system->ctx,
                                                            &spec, &vi, &diag);
        reason = diag.reason;
        m2_check(&ctx, "compile_unknown_view_format_rejected",
                 err == LV_E_TYPE_MISMATCH && reason == LV_REASON_VERSION_MISMATCH,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err),
                 (int)reason, diag.detail ? diag.detail : "(null)");
        spec.view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
        spec.representation = 99u;
        err = g_fx.services.type_system->compile_check_view(g_fx.services.type_system->ctx,
                                                            &spec, &vi, &diag);
        reason = diag.reason;
        m2_check(&ctx, "compile_unknown_representation_rejected",
                 err == LV_E_TYPE_MISMATCH && reason == LV_REASON_VERSION_MISMATCH,
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)reason);
    }

    /* --- positive gate control with v1 view --- */
    err = p05_task_make(T_TAG, &task, &target, &diag);
    m2_check(&ctx, "task_bound", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
    memset(&tobs, 0, sizeof(tobs));
    memset(&report, 0, sizeof(report));
    err = p05_invoke(task, target, T_TAG, 1u, &tobs, &report, &diag);
    m2_check(&ctx, "v1_valid_view_gate_passes_once",
             err == LV_OK && tobs.calls == 1 && tobs.effects == 1 &&
             report.outcome == LV_FINISH_PERFORMED,
             "err=%u calls=%d effects=%d outcome=%u", err, tobs.calls, tobs.effects,
             report.outcome);

    /* --- invalidate bad reason rejected --- */
    {
        lv_check_view_filter f;
        lv_check_view_result r;
        memset(&f, 0, sizeof(f));
        memset(&r, 0, sizeof(r));
        f.struct_size = (uint32_t)sizeof(f);
        f.type_id = T_ID;
        f.type_version = 1u;
        r.struct_size = (uint32_t)sizeof(r);
        err = g_fx.services.type_system->invalidate_check_views(
            g_fx.services.type_system->ctx, &f, LV_REASON_NONE, &r, &diag);
        m2_check(&ctx, "invalidate_none_reason_rejected",
                 err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)diag.reason);
    }

    /* --- explicit invalidation -> STALE -> gate rejects with E_CONSTRAINT_CHANGED --- */
    {
        lv_check_view_filter f;
        lv_check_view_result r;
        uint32_t f0 = 0u, f1 = 0u;
        lv_fault_record frec;
        lv_gate_stats gs0, gs1;
        memset(&f, 0, sizeof(f));
        memset(&r, 0, sizeof(r));
        f.struct_size = (uint32_t)sizeof(f);
        f.type_id = T_ID;
        f.type_version = 1u;
        r.struct_size = (uint32_t)sizeof(r);
        err = g_fx.services.type_system->invalidate_check_views(
            g_fx.services.type_system->ctx, &f, LV_REASON_VERSION_MISMATCH, &r, &diag);
        reason = diag.reason;
        m2_check(&ctx, "invalidate_valid_view_marks_stale",
                 err == LV_OK && r.matched >= 1u && r.invalidated >= 1u &&
                 r.view_epoch > view1.view_epoch,
                 "err=%u matched=%u invalidated=%u epoch=%llu/%llu",
                 err, r.matched, r.invalidated,
                 (unsigned long long)r.view_epoch, (unsigned long long)view1.view_epoch);
        memset(&vi, 0, sizeof(vi));
        m2_check(&ctx, "invalidated_view_is_stale_with_reason",
                 p05_view_get(T_ID, 1u, &vi) && vi.state == LV_CHECK_VIEW_STALE &&
                 vi.stale_reason == LV_REASON_VERSION_MISMATCH,
                 "state=%u stale_reason=%d", vi.state, (int)vi.stale_reason);

        lvmps_fault_count(g_fx.faults, &f0);
        lvmps_gate_stats(g_fx.gate, &gs0);
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        lvmps_diag_clear(&diag);
        err = p05_invoke(task, target, T_TAG, 1u, &tobs, &report, &diag);
        reason = diag.reason;
        snprintf(detail, sizeof(detail), "%s", diag.detail ? diag.detail : "(null)");
        lvmps_gate_stats(g_fx.gate, &gs1);
        lvmps_fault_count(g_fx.faults, &f1);
        memset(&frec, 0, sizeof(frec));
        lvmps_fault_get(g_fx.faults, f1 - 1u, &frec);
        m2_check(&ctx, "stale_view_gate_rejected_e_constraint_changed_zero_effect",
                 err == LV_E_CONSTRAINT_CHANGED && reason == LV_REASON_VERSION_MISMATCH &&
                 tobs.calls == 0 && tobs.effects == 0 &&
                 report.outcome == LV_FINISH_NOT_PERFORMED &&
                 gs1.in_flight == gs0.in_flight &&
                 gs1.reserved_units == gs0.reserved_units &&
                 gs1.admitted == gs0.admitted && gs1.rejected == gs0.rejected + 1u &&
                 f1 == f0 + 1u && frec.phase == LV_FAULT_PHASE_BLOCKED &&
                 frec.mode == LV_MODE_RESTRICTED,
                 "err=%u (%s) reason=%d gate_detail=%s calls=%d in_flight=%llu->%llu rejected=%llu->%llu fault=%u->%u",
                 err, lvmps_err_name(err), (int)reason, detail, tobs.calls,
                 (unsigned long long)gs0.in_flight, (unsigned long long)gs1.in_flight,
                 (unsigned long long)gs0.rejected, (unsigned long long)gs1.rejected, f0, f1);
        memset(&vs2, 0, sizeof(vs2));
        vs2.struct_size = (uint32_t)sizeof(vs2);
        g_fx.services.type_system->check_view_stats(g_fx.services.type_system->ctx, &vs2, NULL);
        m2_check(&ctx, "view_stats_count_invalidation_and_state_reject",
                 vs2.invalidations >= vs1.invalidations + 1u &&
                 vs2.state_rejects >= vs1.state_rejects + 1u,
                 "invalidations %llu->%llu state_rejects %llu->%llu",
                 (unsigned long long)vs1.invalidations,
                 (unsigned long long)vs2.invalidations,
                 (unsigned long long)vs1.state_rejects,
                 (unsigned long long)vs2.state_rejects);
    }

    /* --- revalidate: stale view recompiled -> new valid view -> gate passes --- */
    {
        lv_check_view_filter f;
        lv_check_view_result r;
        lv_check_view_info vnew;
        uint32_t calls_before = 0u;
        memset(&f, 0, sizeof(f));
        memset(&r, 0, sizeof(r));
        f.struct_size = (uint32_t)sizeof(f);
        f.type_id = T_ID;
        f.type_version = 1u;
        r.struct_size = (uint32_t)sizeof(r);
        memset(&vnew, 0, sizeof(vnew));
        vnew.struct_size = (uint32_t)sizeof(vnew);
        err = g_fx.services.type_system->revalidate_check_views(
            g_fx.services.type_system->ctx, &f, &r, &diag);
        reason = diag.reason;
        {
            int got = p05_view_get(T_ID, 1u, &vnew);
            m2_check(&ctx, "revalidate_stale_view_recompiles_new_valid",
                     err == LV_OK && r.matched >= 1u && r.recompiled >= 1u &&
                     r.failed == 0u && got &&
                     vnew.state == LV_CHECK_VIEW_VALID &&
                     vnew.view_id != view1.view_id &&
                     vnew.view_version > view1.view_version &&
                     vnew.content_hash == view1.content_hash,
                     "err=%u (%s) reason=%d matched=%u recompiled=%u failed=%u state=%u new_id=%llu old_id=%llu hash_eq=%d",
                     err, lvmps_err_name(err), (int)reason, r.matched, r.recompiled,
                     r.failed, vnew.state, (unsigned long long)vnew.view_id,
                     (unsigned long long)view1.view_id,
                     vnew.content_hash == view1.content_hash);
        }
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        err = p05_invoke(task, target, T_TAG, 1u, &tobs, &report, &diag);
        m2_check(&ctx, "recompiled_view_gate_passes_once",
                 err == LV_OK && tobs.calls == 1 && tobs.effects == 1,
                 "err=%u calls=%d effects=%d", err, tobs.calls, tobs.effects);
        memset(&vs2, 0, sizeof(vs2));
        vs2.struct_size = (uint32_t)sizeof(vs2);
        g_fx.services.type_system->check_view_stats(g_fx.services.type_system->ctx, &vs2, NULL);
        m2_check(&ctx, "revalidate_stats_counted",
                 vs2.revalidations >= 1u && vs2.recompiled >= 1u && vs2.view_epoch > view1.view_epoch,
                 "revalidations=%llu recompiled=%llu epoch=%llu",
                 (unsigned long long)vs2.revalidations,
                 (unsigned long long)vs2.recompiled,
                 (unsigned long long)vs2.view_epoch);
        memset(&view2, 0, sizeof(view2));
        view2 = vnew;
        calls_before = tobs.calls;
        (void)calls_before;
    }

    /* --- register new type version v2 with PROBLEM checker: v1 view stays VALID --- */
    {
        lv_check_view_info v1_after;
        err = p05_pair_make(T_ID, 2u, T_TAG, C2_ID, m2_check_problem, NULL,
                            0xB2B2B2B2ull, "m2v.p05.scope.v2", &v2, &diag);
        m2_check(&ctx, "type_v2_registered_bound_to_checker_C2", err == LV_OK,
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)diag.reason);
        m2_check(&ctx, "new_version_does_not_invalidate_old_view",
                 p05_view_get(T_ID, 1u, &v1_after) && v1_after.state == LV_CHECK_VIEW_VALID &&
                 v1_after.view_id == view2.view_id,
                 "v1_state=%u v1_id=%llu expected=%llu", v1_after.state,
                 (unsigned long long)v1_after.view_id, (unsigned long long)view2.view_id);
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        err = p05_invoke(task, target, T_TAG, 1u, &tobs, &report, &diag);
        m2_check(&ctx, "old_pinned_version_still_gate_passes_with_old_checker",
                 err == LV_OK && tobs.calls == 1 && tobs.effects == 1,
                 "err=%u calls=%d effects=%d", err, tobs.calls, tobs.effects);
        /* switch installed tuple to v2 -> new version uses C2 (PROBLEM) */
        memset(&gv, 0, sizeof(gv));
        err = lvmps_gate_get_versions(g_fx.gate, &task, &gv, &diag);
        if (err == LV_OK) {
            gv.type_version = 2u;
            err = lvmps_gate_set_versions(g_fx.gate, &task, &gv, &diag);
        }
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        if (err == LV_OK) err = p05_invoke(task, target, T_TAG, 2u, &tobs, &report, &diag);
        m2_check(&ctx, "new_version_uses_new_checker_problem_rejected_zero_effect",
                 err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
                 tobs.calls == 0 && tobs.effects == 0 &&
                 report.outcome == LV_FINISH_NOT_PERFORMED,
                 "err=%u (%s) reason=%d calls=%d", err, lvmps_err_name(err),
                 (int)diag.reason, tobs.calls);
        /* restore installed tuple to v1 */
        memset(&gv, 0, sizeof(gv));
        err = lvmps_gate_get_versions(g_fx.gate, &task, &gv, &diag);
        if (err == LV_OK) {
            gv.type_version = 1u;
            err = lvmps_gate_set_versions(g_fx.gate, &task, &gv, &diag);
        }
        m2_check(&ctx, "installed_tuple_restored_to_v1", err == LV_OK,
                 "err=%u reason=%d", err, (int)diag.reason);
    }

    /* --- gate constraint-view epoch change rejection --- */
    {
        lv_allow_view_spec spec;
        lv_allow_view_info vi2;
        lv_allow_entry e;
        lv_gate_versions gv_old;
        lv_gate_stats gs0, gs1;
        memset(&e, 0, sizeof(e));
        e.effect_kind = LV_EFFECT_NONE;
        e.target_type = 0u;
        e.flags = LV_ALLOW_ENTRY_ALLOW;
        memset(&spec, 0, sizeof(spec));
        memset(&vi2, 0, sizeof(vi2));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
        spec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
        spec.entry_count = 1u;
        spec.entry_size = (uint32_t)sizeof(e);
        spec.entries = &e;
        err = g_fx.services.constraint->compile(g_fx.services.constraint->ctx, &spec, &vi2, &diag);
        memset(&gv_old, 0, sizeof(gv_old));
        if (err == LV_OK) err = lvmps_gate_get_versions(g_fx.gate, &task, &gv_old, &diag);
        memset(&rebind, 0, sizeof(rebind));
        if (err == LV_OK) {
            err = g_fx.services.constraint->install(g_fx.services.constraint->ctx, &task,
                                                    vi2.view_id, vi2.view_version,
                                                    &rebind, &diag);
        }
        m2_check(&ctx, "constraint_reinstall_assigns_new_view_epoch",
                 err == LV_OK && rebind.view_epoch > gv_old.view_epoch,
                 "err=%u epoch %llu->%llu", err,
                 (unsigned long long)gv_old.view_epoch,
                 (unsigned long long)rebind.view_epoch);
        /* request carrying the old epoch while installed tuple has the new one */
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        lvmps_gate_stats(g_fx.gate, &gs0);
        memset(&req, 0, sizeof(req));
        err = m2_fx_request(&g_fx, task, target, T_TAG, LV_EFFECT_NONE, 0u, &req, &diag);
        if (err == LV_OK) {
            req.mode = LV_MODE_RESTRICTED;
            req.versions = gv_old; /* stale epoch/constraint version */
            err = lvmps_gate_invoke(g_fx.gate, &req, m2_target_count, &tobs, &report, &diag);
        }
        lvmps_gate_stats(g_fx.gate, &gs1);
        m2_check(&ctx, "stale_constraint_view_epoch_gate_rejected_zero_effect",
                 (err == LV_E_CONSTRAINT_CHANGED || err == LV_E_UNJUDGED) &&
                 diag.reason == LV_REASON_VERSION_MISMATCH &&
                 tobs.calls == 0 && gs1.admitted == gs0.admitted &&
                 gs1.reserved_units == gs0.reserved_units,
                 "err=%u (%s) reason=%d calls=%d admitted=%llu->%llu",
                 err, lvmps_err_name(err), (int)diag.reason, tobs.calls,
                 (unsigned long long)gs0.admitted, (unsigned long long)gs1.admitted);
    }

    return m2_finish(&ctx);
}

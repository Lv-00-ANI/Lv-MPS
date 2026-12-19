/* M2-P09 故障注入/失败原子性/故障事实不可删/失效视图与 CIC 不可用失败关闭 (EU5/EU6; MPS-42/43/47).
 *
 * Independent public-ABI probe (V lane, task-30). Oracle: O4/O5/O6, D13 6.3/
 * 7.3/12.5, T5 MPS-42/43/47, frozen M2 public headers.
 */
#include "m2_helpers.h"
#include <lvmps/kernel/cic.h>

#include <stdio.h>
#include <string.h>

static m2_fixture g_fx;

#define T_ID 0xF001ull
#define T_TAG 0x3601u
#define T_NAME "user.m2v.p09.type"
#define C_ID "user.m2v.p09.checker"

typedef struct p09_fault_copy {
    uint32_t count;
    lv_fault_record rec[64];
} p09_fault_copy;

static void snapshot_faults(p09_fault_copy *out) {
    uint32_t i, n = 0u;
    memset(out, 0, sizeof(*out));
    if (lvmps_fault_count(g_fx.faults, &n) != LV_OK) return;
    if (n > 64u) n = 64u;
    out->count = n;
    for (i = 0u; i < n; i++) (void)lvmps_fault_get(g_fx.faults, i, &out->rec[i]);
}

static int faults_still_append_only(const p09_fault_copy *before) {
    uint32_t i, n = 0u;
    if (lvmps_fault_count(g_fx.faults, &n) != LV_OK) return 0;
    if (n < before->count) return 0;
    for (i = 0u; i < before->count; i++) {
        lv_fault_record now;
        memset(&now, 0, sizeof(now));
        if (lvmps_fault_get(g_fx.faults, i, &now) != LV_OK) return 0;
        if (now.fault_id != before->rec[i].fault_id ||
            now.reason != before->rec[i].reason ||
            now.phase != before->rec[i].phase ||
            now.mode != before->rec[i].mode ||
            now.subject.instance != before->rec[i].subject.instance ||
            now.default_disposition != before->rec[i].default_disposition ||
            now.actual_disposition != before->rec[i].actual_disposition) return 0;
    }
    return 1;
}

static lv_err p09_checker_reg(uint64_t type_id, uint64_t type_version,
                              const char *id, lv_checker_record *out, lv_diag *diag) {
    lv_checker_dep dep;
    lv_checker_ops ops;
    lv_checker_registration reg;
    lv_err err = m2_root_dep(&g_fx, &dep, NULL, NULL, diag);
    if (err != LV_OK) return err;
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = LV_CHECKER_FAST;
    ops.version = (uint32_t)type_version;
    ops.checker_id = id;
    ops.checker_id_hash = lvmps_fnv1a64(id, strlen(id));
    ops.type_id = type_id;
    ops.type_version = type_version;
    ops.content_hash = 0xF9F9F9F9ull ^ type_version;
    ops.budget.steps = 200000ull;
    ops.budget.bytes = 65536ull;
    ops.budget.depth = 8u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.check = m2_check_legal;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.ops = &ops;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return g_fx.services.type_system->register_checker(g_fx.services.type_system->ctx,
                                                       &reg, out, diag);
}

static lv_err p09_type_reg(uint64_t type_id, uint64_t type_version, uint32_t tag,
                           const char *name, const char *checker_id, uint64_t chash,
                           const uint8_t *model, size_t mlen, lv_type_record *out,
                           lv_diag *diag) {
    static const char *const sc[] = {"construct"};
    static const char *const fl[] = {"field"};
    static const char *const pr[] = {"protocol"};
    static const char *const ef[] = {"effect"};
    static const char *const tr[] = {"transfer by explicit owner grant"};
    static const char *const en[] = {"release on END"};
    static const char *const ob[] = {"holder obligation"};
    lv_type_registration reg;
    lv_type_ref memb;
    lv_model_scope mscope;
    lv_type_composition comp;
    lv_type_ownership own;
    memset(&reg, 0, sizeof(reg));
    memset(&memb, 0, sizeof(memb));
    memset(&mscope, 0, sizeof(mscope));
    memset(&comp, 0, sizeof(comp));
    memset(&own, 0, sizeof(own));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.handle_type_tag = tag;
    reg.type_id = type_id;
    reg.type_version = type_version;
    reg.type_id_name = name;
    reg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    reg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
    reg.model.bytes = model;
    reg.model.len = mlen;
    reg.model.content_hash = lvmps_fnv1a64(model, mlen);
    mscope.summary = "m2v.p09.scope";
    mscope.residual_note = "behavior residual not modeled";
    reg.scope = mscope;
    reg.checker.checker_id = checker_id;
    reg.checker.checker_id_hash = lvmps_fnv1a64(checker_id, strlen(checker_id));
    reg.checker.checker_version = (uint32_t)type_version;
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
    reg.composition = comp;
    own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_LIFECYCLE;
    own.default_owner = "resource owner";
    own.transfer_rules = tr;
    own.transfer_rule_count = 1u;
    own.obligations = ob;
    own.obligation_count = 1u;
    own.end_actions = en;
    own.end_action_count = 1u;
    reg.ownership = own;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return g_fx.services.type_system->register_type(g_fx.services.type_system->ctx,
                                                    &reg, out, diag);
}

static lv_err p09_task(uint32_t tag, lv_cell_id *out_task, lv_handle *out_target,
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

static lv_err p09_invoke(lv_cell_id task, lv_handle target, uint32_t tag,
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
    uint8_t model[16384];
    size_t mlen;
    lv_checker_record crec;
    lv_type_record trec;
    lv_cell_id task;
    lv_handle target;
    m2_target_obs tobs;
    lv_finish_report report;
    p09_fault_copy fc0;
    m2_init(&ctx, "M2-P09", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);
    err = m2_fx_start(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "boot_committed", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);

    /* base pair */
    err = p09_checker_reg(T_ID, 1u, C_ID, &crec, &diag);
    m2_check(&ctx, "checker_registered", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
    mlen = m2_model_minimal(model, sizeof(model), "m2v.p09.scope", "abstraction", "residual");
    err = p09_type_reg(T_ID, 1u, T_TAG, T_NAME, C_ID, crec.content_hash, model, mlen, &trec, &diag);
    m2_check(&ctx, "type_registered", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
    err = p09_task(T_TAG, &task, &target, &diag);
    m2_check(&ctx, "task_bound", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
    memset(&tobs, 0, sizeof(tobs));
    memset(&report, 0, sizeof(report));
    err = p09_invoke(task, target, T_TAG, 1u, &tobs, &report, &diag);
    m2_check(&ctx, "baseline_legal_passes_once", err == LV_OK && tobs.calls == 1,
             "err=%u calls=%d", err, tobs.calls);

    /* ============ M2 rejections append BLOCKED facts; earlier facts immutable ============ */
    snapshot_faults(&fc0);
    {
        lv_check_view_filter f;
        lv_check_view_result vr;
        uint32_t f_before = 0u, f_after = 0u;
        lv_fault_record frec;
        memset(&f, 0, sizeof(f));
        memset(&vr, 0, sizeof(vr));
        f.struct_size = (uint32_t)sizeof(f);
        f.type_id = T_ID;
        f.type_version = 1u;
        vr.struct_size = (uint32_t)sizeof(vr);
        err = g_fx.services.type_system->invalidate_check_views(
            g_fx.services.type_system->ctx, &f, LV_REASON_VERSION_MISMATCH, &vr, &diag);
        m2_check(&ctx, "invalidate_view_for_fault_injection", err == LV_OK && vr.invalidated >= 1u,
                 "err=%u invalidated=%u", err, vr.invalidated);
        lvmps_fault_count(g_fx.faults, &f_before);
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        lvmps_diag_clear(&diag);
        err = p09_invoke(task, target, T_TAG, 1u, &tobs, &report, &diag);
        lvmps_fault_count(g_fx.faults, &f_after);
        memset(&frec, 0, sizeof(frec));
        if (f_after > 0u) lvmps_fault_get(g_fx.faults, f_after - 1u, &frec);
        m2_check(&ctx, "stale_view_rejection_appends_blocked_fact",
                 err == LV_E_CONSTRAINT_CHANGED && tobs.calls == 0 &&
                 f_after == f_before + 1u && frec.phase == LV_FAULT_PHASE_BLOCKED &&
                 frec.mode == LV_MODE_RESTRICTED && frec.reason == LV_REASON_VERSION_MISMATCH &&
                 frec.subject.instance == task.instance,
                 "err=%u (%s) calls=%d faults %u->%u phase=%u reason=%d",
                 err, lvmps_err_name(err), tobs.calls, f_before, f_after,
                 frec.phase, (int)frec.reason);
        /* revalidate back to valid */
        memset(&vr, 0, sizeof(vr));
        vr.struct_size = (uint32_t)sizeof(vr);
        err = g_fx.services.type_system->revalidate_check_views(
            g_fx.services.type_system->ctx, &f, &vr, &diag);
        m2_check(&ctx, "revalidate_restores_valid_view", err == LV_OK && vr.recompiled >= 1u &&
                 vr.failed == 0u, "err=%u recompiled=%u failed=%u", err, vr.recompiled, vr.failed);
    }
    m2_check(&ctx, "fault_history_append_only_after_stale_reject",
             faults_still_append_only(&fc0),
             "earlier facts unchanged/immutable");
    snapshot_faults(&fc0);
    {
        uint32_t f_before = 0u, f_after = 0u;
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        lvmps_diag_clear(&diag);
        err = p09_invoke(task, target, T_TAG, 2u, &tobs, &report, &diag);
        lvmps_fault_count(g_fx.faults, &f_after);
        (void)f_before;
        m2_check(&ctx, "gate_version_mismatch_appends_blocked_fact_zero_effect",
                 err == LV_E_CONSTRAINT_CHANGED && tobs.calls == 0 &&
                 f_after == fc0.count + 1u,
                 "err=%u (%s) calls=%d faults %u->%u", err, lvmps_err_name(err),
                 tobs.calls, fc0.count, f_after);
    }
    m2_check(&ctx, "fault_history_append_only_after_gate_version_reject",
             faults_still_append_only(&fc0), "earlier facts unchanged");
    snapshot_faults(&fc0);
    {
        uint32_t f_after = 0u;
        lv_gate_versions gv;
        memset(&gv, 0, sizeof(gv));
        err = lvmps_gate_get_versions(g_fx.gate, &task, &gv, &diag);
        if (err == LV_OK) { gv.type_version = 77u; err = lvmps_gate_set_versions(g_fx.gate, &task, &gv, &diag); }
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        lvmps_diag_clear(&diag);
        if (err == LV_OK) err = p09_invoke(task, target, T_TAG, 77u, &tobs, &report, &diag);
        lvmps_fault_count(g_fx.faults, &f_after);
        m2_check(&ctx, "unknown_type_version_rejection_appends_blocked_fact",
                 err == LV_E_UNJUDGED && diag.reason == LV_REASON_MISSING_COVERAGE &&
                 tobs.calls == 0 && f_after == fc0.count + 1u,
                 "err=%u (%s) reason=%d calls=%d faults %u->%u", err,
                 lvmps_err_name(err), (int)diag.reason, tobs.calls, fc0.count, f_after);
    }
    m2_check(&ctx, "fault_history_append_only_after_unknown_type_reject",
             faults_still_append_only(&fc0), "earlier facts unchanged");

    /* restore installed tuple to v1 */
    {
        lv_gate_versions gv;
        memset(&gv, 0, sizeof(gv));
        err = lvmps_gate_get_versions(g_fx.gate, &task, &gv, &diag);
        if (err == LV_OK) { gv.type_version = 1u; err = lvmps_gate_set_versions(g_fx.gate, &task, &gv, &diag); }
        m2_check(&ctx, "installed_tuple_restored_v1", err == LV_OK, "err=%u", err);
    }

    /* ============ type registration CIC failures are atomic (PROBLEM / budget) ============ */
    {
        lv_checker_record c2;
        lv_type_record tbad, tdeep;
        lv_type_system_stats s0, s1;
        uint32_t f_before = 0u, f_after = 0u;
        lvmps_fault_count(g_fx.faults, &f_before);
        err = p09_checker_reg(0xF101ull, 1u, "user.m2v.p09.checker.bad", &c2, &diag);
        m2_check(&ctx, "bad_model_checker_registered", err == LV_OK, "err=%u", err);
        memset(&s0, 0, sizeof(s0));
        s0.struct_size = (uint32_t)sizeof(s0);
        g_fx.services.type_system->stats(g_fx.services.type_system->ctx, &s0, NULL);
        mlen = m2_model_bad_obligation(model, sizeof(model), "m2v.p09.bad", "abstraction", "residual");
        memset(&tbad, 0, sizeof(tbad));
        err = p09_type_reg(0xF101ull, 1u, 0x3602u, "user.m2v.p09.badtype",
                           "user.m2v.p09.checker.bad", c2.content_hash, model, mlen, &tbad, &diag);
        reason = diag.reason;
        memset(&s1, 0, sizeof(s1));
        s1.struct_size = (uint32_t)sizeof(s1);
        g_fx.services.type_system->stats(g_fx.services.type_system->ctx, &s1, NULL);
        m2_check(&ctx, "type_registration_cic_problem_rejected_atomic",
                 err == LV_E_TYPE_MISMATCH && reason == LV_REASON_TYPE_MISMATCH &&
                 s1.type_count == s0.type_count && s1.cic_problem == s0.cic_problem + 1u &&
                 s1.rejected_types == s0.rejected_types + 1u,
                 "err=%u (%s) reason=%d types %u->%u cic_problem %llu->%llu rejected %llu->%llu",
                 err, lvmps_err_name(err), (int)reason, s0.type_count, s1.type_count,
                 (unsigned long long)s0.cic_problem, (unsigned long long)s1.cic_problem,
                 (unsigned long long)s0.rejected_types, (unsigned long long)s1.rejected_types);
        {
            lv_type_record probe;
            memset(&probe, 0, sizeof(probe));
            probe.struct_size = (uint32_t)sizeof(probe);
            lv_err ge = g_fx.services.type_system->get_type(
                g_fx.services.type_system->ctx, 0xF101ull, 1u, &probe, &diag);
            m2_check(&ctx, "rejected_problem_type_not_registered_no_view",
                     ge != LV_OK, "get_type err=%u", ge);
        }
        /* deep model > fixed budget depth 128 -> E_UNJUDGED/DEPTH_EXCEEDED */
        err = p09_checker_reg(0xF102ull, 1u, "user.m2v.p09.checker.deep", &c2, &diag);
        memset(&s0, 0, sizeof(s0));
        s0.struct_size = (uint32_t)sizeof(s0);
        g_fx.services.type_system->stats(g_fx.services.type_system->ctx, &s0, NULL);
        mlen = m2_model_deep(model, sizeof(model), "m2v.p09.deep", "abstraction", "residual", 200u);
        memset(&tdeep, 0, sizeof(tdeep));
        err = p09_type_reg(0xF102ull, 1u, 0x3603u, "user.m2v.p09.deeptype",
                           "user.m2v.p09.checker.deep", 0u, model, mlen, &tdeep, &diag);
        /* checker content_hash must match; rebuild with actual hash */
        if (err != LV_OK) {
            /* fetch checker record to get content hash, retry once */
            lv_checker_record cr;
            memset(&cr, 0, sizeof(cr));
            cr.struct_size = (uint32_t)sizeof(cr);
            lv_diag d2;
            lvmps_diag_clear(&d2);
            if (g_fx.services.type_system->get_checker(
                    g_fx.services.type_system->ctx, "user.m2v.p09.checker.deep", 1u,
                    &cr, &d2) == LV_OK) {
                err = p09_type_reg(0xF102ull, 1u, 0x3603u, "user.m2v.p09.deeptype",
                                   "user.m2v.p09.checker.deep", cr.content_hash,
                                   model, mlen, &tdeep, &diag);
            }
        }
        reason = diag.reason;
        memset(&s1, 0, sizeof(s1));
        s1.struct_size = (uint32_t)sizeof(s1);
        g_fx.services.type_system->stats(g_fx.services.type_system->ctx, &s1, NULL);
        m2_check(&ctx, "type_registration_cic_budget_rejected_atomic",
                 err == LV_E_UNJUDGED && reason == LV_REASON_DEPTH_EXCEEDED &&
                 s1.type_count == s0.type_count && s1.cic_undecidable > s0.cic_undecidable,
                 "err=%u (%s) reason=%d budget_kind=%u detail=%s types %u->%u cic_undecidable %llu->%llu",
                 err, lvmps_err_name(err), (int)reason, diag.budget_kind,
                 diag.detail ? diag.detail : "(null)",
                 s0.type_count, s1.type_count,
                 (unsigned long long)s0.cic_undecidable,
                 (unsigned long long)s1.cic_undecidable);
        lvmps_fault_count(g_fx.faults, &f_after);
        m2_check(&ctx, "type_registration_rejections_append_no_gate_faults",
                 f_after == f_before, "faults %u->%u", f_before, f_after);
    }

    /* ============ CIC unavailable: revalidate -> INVALID; gate fails closed ============ */
    {
        lv_check_view_filter f;
        lv_check_view_result vr;
        lv_check_view_info vi;
        uint32_t f_before = 0u, f_after = 0u;
        lv_fault_record frec;
        int i, rec_idx = -1;
        uint64_t decider_load_id = 0u;
        memset(&f, 0, sizeof(f));
        memset(&vr, 0, sizeof(vr));
        f.struct_size = (uint32_t)sizeof(f);
        f.type_id = T_ID;
        f.type_version = 1u;
        vr.struct_size = (uint32_t)sizeof(vr);
        err = g_fx.services.type_system->invalidate_check_views(
            g_fx.services.type_system->ctx, &f, LV_REASON_VERSION_MISMATCH, &vr, &diag);
        m2_check(&ctx, "invalidate_before_cic_unavailable", err == LV_OK && vr.invalidated >= 1u,
                 "err=%u invalidated=%u", err, vr.invalidated);
        for (i = 0; i < (int)g_fx.initial_count; i++) {
            if (g_fx.initial_records[i].plugin_id != NULL &&
                strcmp(g_fx.initial_records[i].plugin_id, "kplug.decider_cic") == 0) {
                rec_idx = i;
                decider_load_id = g_fx.initial_records[i].load_id;
            }
        }
        m2_check(&ctx, "decider_initial_record_found", rec_idx >= 0,
                 "rec_idx=%d load_id=%llu", rec_idx, (unsigned long long)decider_load_id);
        if (rec_idx >= 0) {
            err = lvmps_plugin_loader_unload(g_fx.loader, decider_load_id, &diag);
            m2_check(&ctx, "decider_cic_unloaded_fault_injection", err == LV_OK,
                     "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)diag.reason);
        }
        /* revalidate with CIC unavailable -> INVALID, failed++ */
        memset(&vr, 0, sizeof(vr));
        vr.struct_size = (uint32_t)sizeof(vr);
        err = g_fx.services.type_system->revalidate_check_views(
            g_fx.services.type_system->ctx, &f, &vr, &diag);
        m2_check(&ctx, "revalidate_with_cic_unavailable_marks_view_invalid",
                 err == LV_OK && vr.failed >= 1u &&
                 (vr.last_error == LV_E_UNJUDGED || vr.last_error == LV_E_INTERNAL) &&
                 (vr.last_reason == LV_REASON_CHECKER_UNAVAILABLE ||
                  vr.last_reason == LV_REASON_MISSING_COVERAGE ||
                  vr.last_reason == LV_REASON_INTERNAL),
                 "err=%u failed=%u last_error=%u (%s) last_reason=%d", err, vr.failed,
                 vr.last_error, lvmps_err_name(vr.last_error), (int)vr.last_reason);
        memset(&vi, 0, sizeof(vi));
        {
            lv_check_view_filter gf;
            lv_diag gd;
            lvmps_diag_clear(&gd);
            memset(&gf, 0, sizeof(gf));
            gf.struct_size = (uint32_t)sizeof(gf);
            gf.type_id = T_ID;
            gf.type_version = 1u;
            vi.struct_size = (uint32_t)sizeof(vi);
            err = g_fx.services.type_system->get_check_view(
                g_fx.services.type_system->ctx, &gf, &vi, &gd);
        }
        m2_check(&ctx, "view_state_invalid_after_failed_revalidate",
                 err == LV_OK && vi.state == LV_CHECK_VIEW_INVALID,
                 "err=%u state=%u stale_reason=%d", err, vi.state, (int)vi.stale_reason);
        /* gate must fail closed with the precise binding-failure status (or version change) */
        lvmps_fault_count(g_fx.faults, &f_before);
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        lvmps_diag_clear(&diag);
        err = p09_invoke(task, target, T_TAG, 1u, &tobs, &report, &diag);
        reason = diag.reason;
        lvmps_fault_count(g_fx.faults, &f_after);
        memset(&frec, 0, sizeof(frec));
        if (f_after > 0u) lvmps_fault_get(g_fx.faults, f_after - 1u, &frec);
        m2_check(&ctx, "invalid_view_gate_fails_closed_zero_effect_blocked_fact",
                 (err == LV_E_UNJUDGED || err == LV_E_CONSTRAINT_CHANGED) &&
                 tobs.calls == 0 && tobs.effects == 0 &&
                 report.outcome == LV_FINISH_NOT_PERFORMED &&
                 f_after == f_before + 1u && frec.phase == LV_FAULT_PHASE_BLOCKED,
                 "err=%u (%s) reason=%d detail=%s calls=%d faults %u->%u phase=%u",
                 err, lvmps_err_name(err), (int)reason,
                 diag.detail ? diag.detail : "(null)", tobs.calls, f_before, f_after,
                 frec.phase);
        /* registering a new type while CIC unavailable must fail closed */
        {
            lv_checker_record c3;
            lv_type_record t3;
            lv_type_system_stats s0, s1;
            memset(&c3, 0, sizeof(c3));
            err = p09_checker_reg(0xF103ull, 1u, "user.m2v.p09.checker.nocic", &c3, &diag);
            memset(&s0, 0, sizeof(s0));
            s0.struct_size = (uint32_t)sizeof(s0);
            g_fx.services.type_system->stats(g_fx.services.type_system->ctx, &s0, NULL);
            mlen = m2_model_minimal(model, sizeof(model), "m2v.p09.nocic", "abstraction", "residual");
            memset(&t3, 0, sizeof(t3));
            if (err == LV_OK) {
                err = p09_type_reg(0xF103ull, 1u, 0x3604u, "user.m2v.p09.nocictype",
                                   "user.m2v.p09.checker.nocic", c3.content_hash,
                                   model, mlen, &t3, &diag);
            }
            memset(&s1, 0, sizeof(s1));
            s1.struct_size = (uint32_t)sizeof(s1);
            g_fx.services.type_system->stats(g_fx.services.type_system->ctx, &s1, NULL);
            m2_check(&ctx, "type_registration_with_cic_unavailable_fails_closed",
                     err == LV_E_UNJUDGED && s1.type_count == s0.type_count &&
                     s1.rejected_types > s0.rejected_types,
                     "err=%u (%s) reason=%d types %u->%u rejected %llu->%llu",
                     err, lvmps_err_name(err), (int)diag.reason, s0.type_count,
                     s1.type_count, (unsigned long long)s0.rejected_types,
                     (unsigned long long)s1.rejected_types);
        }
    }

    return m2_finish(&ctx);
}

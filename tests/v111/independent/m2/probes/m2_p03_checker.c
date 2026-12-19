/* M2-P03 检查器预算/依赖/fast-slow/失败关闭/零效果 (EU4; MPS-43).
 *
 * Independent public-ABI probe (V lane, task-30). Oracle: O4, D13 5.4/6.3/7.3/
 * 14, T5 MPS-43, frozen M2 public headers.
 */
#include "m2_helpers.h"

#include <stdio.h>
#include <string.h>

static m2_fixture g_fx;

typedef struct p03_pair {
    uint64_t type_id;
    uint32_t tag;
    char checker_id[96];
    char type_name[96];
    lv_type_record type;
    lv_checker_record checker;
} p03_pair;

static lv_err p03_pair_make(uint64_t type_id, uint32_t tag, const char *tag_name,
                            lv_err (*check)(void *, const lv_checker_query *, lv_verdict *),
                            void *ctx, uint64_t budget_steps, uint64_t budget_bytes,
                            uint32_t budget_depth, lv_checker_path_class path_class,
                            p03_pair *out, lv_diag *diag) {
    lv_checker_dep dep;
    lv_checker_ops ops;
    lv_checker_registration reg;
    lv_type_registration treg;
    lv_type_ref memb;
    lv_model_scope scope;
    lv_type_composition comp;
    lv_type_ownership own;
    static const char *const sc[] = {"construct"};
    static const char *const fl[] = {"field"};
    static const char *const pr[] = {"protocol"};
    static const char *const ef[] = {"effect"};
    static const char *const tr[] = {"transfer by explicit owner grant"};
    static const char *const en[] = {"release on END"};
    static const char *const ob[] = {"holder obligation"};
    uint8_t model[512];
    size_t mlen;
    lv_err err;
    memset(out, 0, sizeof(*out));
    out->type_id = type_id;
    out->tag = tag;
    (void)snprintf(out->checker_id, sizeof(out->checker_id), "user.m2v.p03.checker.%s", tag_name);
    (void)snprintf(out->type_name, sizeof(out->type_name), "user.m2v.p03.type.%s", tag_name);
    err = m2_root_dep(&g_fx, &dep, NULL, NULL, diag);
    if (err != LV_OK) return err;
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = (uint32_t)path_class;
    ops.version = 1u;
    ops.checker_id = out->checker_id;
    ops.checker_id_hash = lvmps_fnv1a64(out->checker_id, strlen(out->checker_id));
    ops.type_id = type_id;
    ops.type_version = 1u;
    ops.content_hash = lvmps_fnv1a64(out->type_name, strlen(out->type_name)) ^ 0x3333ull;
    if (ops.content_hash == 0u) ops.content_hash = 1u;
    ops.budget.steps = budget_steps;
    ops.budget.bytes = budget_bytes;
    ops.budget.depth = budget_depth;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.ctx = ctx;
    ops.check = check;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.ops = &ops;
    memset(&out->checker, 0, sizeof(out->checker));
    out->checker.struct_size = (uint32_t)sizeof(out->checker);
    err = g_fx.services.type_system->register_checker(g_fx.services.type_system->ctx,
                                                      &reg, &out->checker, diag);
    if (err != LV_OK) return err;

    mlen = m2_model_minimal(model, sizeof(model), "m2v.p03.scope", "abstraction", "residual");
    if (mlen == 0u) return LV_E_INTERNAL;
    memset(&treg, 0, sizeof(treg));
    memset(&memb, 0, sizeof(memb));
    memset(&scope, 0, sizeof(scope));
    memset(&comp, 0, sizeof(comp));
    memset(&own, 0, sizeof(own));
    treg.struct_size = (uint32_t)sizeof(treg);
    treg.origin = LV_TYPE_ORIGIN_USER;
    treg.handle_type_tag = tag;
    treg.type_id = type_id;
    treg.type_version = 1u;
    treg.type_id_name = out->type_name;
    treg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    treg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
    treg.model.bytes = model;
    treg.model.len = mlen;
    treg.model.content_hash = lvmps_fnv1a64(model, mlen);
    scope.summary = "p03 type model";
    scope.residual_note = "behavior residual not modeled";
    treg.scope = scope;
    treg.checker.checker_id = out->checker_id;
    treg.checker.checker_id_hash = ops.checker_id_hash;
    treg.checker.checker_version = 1u;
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

static lv_err p03_task_make(uint32_t tag, lv_cell_id *out_task, lv_handle *out_target,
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
    e.max_units = 0u;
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

static lv_err p03_request(lv_cell_id task, lv_handle target, uint32_t tag,
                          uint64_t req_type_version, lv_gate_request *req,
                          lv_diag *diag) {
    lv_gate_versions installed;
    lv_err err;
    memset(&installed, 0, sizeof(installed));
    err = lvmps_gate_get_versions(g_fx.gate, &task, &installed, diag);
    if (err != LV_OK) return err;
    err = m2_fx_request(&g_fx, task, target, tag, LV_EFFECT_NONE, 0u, req, diag);
    if (err != LV_OK) return err;
    req->mode = LV_MODE_RESTRICTED;
    req->versions = installed;
    req->versions.type_version = req_type_version;
    return LV_OK;
}

static int g_faults_ok(uint32_t before, lv_cell_id subject, lv_reason expect_reason) {
    uint32_t after = 0u;
    lv_fault_record rec;
    memset(&rec, 0, sizeof(rec));
    if (lvmps_fault_count(g_fx.faults, &after) != LV_OK) return 0;
    if (after != before + 1u) return 0;
    if (lvmps_fault_get(g_fx.faults, after - 1u, &rec) != LV_OK) return 0;
    if (rec.phase != LV_FAULT_PHASE_BLOCKED) return 0;
    if (rec.subject.instance != subject.instance ||
        rec.subject.realm != subject.realm ||
        rec.subject.generation != subject.generation) return 0;
    if (rec.mode != LV_MODE_RESTRICTED) return 0;
    if (expect_reason != LV_REASON_NONE && rec.reason != expect_reason) return 0;
    return 1;
}

typedef struct p03_rejection {
    lv_err err;
    lv_reason reason;
    int zero_callback;
    int zero_reservation;
    int fault_ok;
    int rejected_inc;
    int callback_calls;
    int fault_count;
    uint32_t budget_kind;
    const char *detail;
} p03_rejection;

static p03_rejection p03_invoke_expect(lv_cell_id task, lv_handle target, uint32_t tag,
                                       uint64_t req_type_version,
                                       lv_reason expect_fault_reason) {
    lv_gate_request req;
    lv_diag diag;
    lv_finish_report report;
    m2_target_obs tobs;
    lv_gate_stats gs0, gs1;
    uint32_t f0 = 0u, f1 = 0u;
    p03_rejection r;
    memset(&r, 0, sizeof(r));
    memset(&tobs, 0, sizeof(tobs));
    lvmps_diag_clear(&diag);
    memset(&report, 0, sizeof(report));
    memset(&gs0, 0, sizeof(gs0));
    memset(&gs1, 0, sizeof(gs1));
    lvmps_gate_stats(g_fx.gate, &gs0);
    lvmps_fault_count(g_fx.faults, &f0);
    if (p03_request(task, target, tag, req_type_version, &req, &diag) != LV_OK) {
        r.err = LV_E_INTERNAL;
        return r;
    }
    r.err = lvmps_gate_invoke(g_fx.gate, &req, m2_target_count, &tobs, &report, &diag);
    r.reason = diag.reason;
    r.budget_kind = diag.budget_kind;
    r.detail = diag.detail;
    lvmps_gate_stats(g_fx.gate, &gs1);
    lvmps_fault_count(g_fx.faults, &f1);
    r.callback_calls = tobs.calls;
    r.fault_count = (int)f1;
    r.zero_callback = tobs.calls == 0 && report.outcome == LV_FINISH_NOT_PERFORMED;
    r.zero_reservation = gs1.in_flight == gs0.in_flight &&
                         gs1.reserved_units == gs0.reserved_units &&
                         gs1.admitted == gs0.admitted;
    r.rejected_inc = gs1.rejected == gs0.rejected + 1u;
    r.fault_ok = g_faults_ok(f0, task, expect_fault_reason);
    return r;
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    p03_pair legal, problem, undec, errck, invalid, budget;
    p03_rejection r;
    lv_cell_id task;
    lv_handle target;
    m2_check_obs obs;
    m2_init(&ctx, "M2-P03", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);
    err = m2_fx_start(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "boot_committed", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);

    /* --- zero budget / slow checker rejection --- */
    {
        lv_checker_dep dep;
        lv_checker_ops ops;
        lv_checker_record crec;
        lv_checker_registration reg;
        uint64_t bad_steps[3] = {0ull, 200000ull, 200000ull};
        uint64_t bad_bytes[3] = {65536ull, 0ull, 65536ull};
        uint32_t bad_depth[3] = {8u, 8u, 0u};
        const char *names[3] = {
            "checker_zero_steps_budget_rejected",
            "checker_zero_bytes_budget_rejected",
            "checker_zero_depth_budget_rejected"};
        int i;
        m2_root_dep(&g_fx, &dep, NULL, NULL, &diag);
        for (i = 0; i < 3; i++) {
            memset(&ops, 0, sizeof(ops));
            ops.api_version = LVMPS_CHECKER_API_VERSION;
            ops.path_class = LV_CHECKER_FAST;
            ops.version = 1u;
            ops.checker_id = "user.m2v.p03.checker.zero";
            ops.checker_id_hash = lvmps_fnv1a64(ops.checker_id, strlen(ops.checker_id));
            ops.type_id = 0xB900ull + (uint64_t)i;
            ops.type_version = 1u;
            ops.content_hash = 0xB900ull + (uint64_t)i;
            ops.budget.steps = bad_steps[i];
            ops.budget.bytes = bad_bytes[i];
            ops.budget.depth = bad_depth[i];
            ops.dependencies = &dep;
            ops.dependency_count = 1u;
            ops.check = m2_check_legal;
            memset(&reg, 0, sizeof(reg));
            reg.struct_size = (uint32_t)sizeof(reg);
            reg.origin = LV_TYPE_ORIGIN_USER;
            reg.ops = &ops;
            memset(&crec, 0, sizeof(crec));
            err = g_fx.services.type_system->register_checker(g_fx.services.type_system->ctx,
                                                              &reg, &crec, &diag);
            rs = diag.reason;
            m2_check(&ctx, names[i],
                     err == LV_E_TYPE_MISMATCH && rs == LV_REASON_MISSING_COVERAGE,
                     "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
        }
    }

    /* --- make pairs for each checker behaviour --- */
    memset(&obs, 0, sizeof(obs));
    err = p03_pair_make(0xB001ull, 0x3201u, "legal", m2_check_legal, &obs,
                        200000ull, 65536ull, 8u, LV_CHECKER_FAST, &legal, &diag);
    m2_check(&ctx, "legal_fast_checker_pair_registered", err == LV_OK,
             "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);
    m2_check(&ctx, "checker_binding_exposes_budget_fast_and_deps",
             legal.type.checker.path_class == LV_CHECKER_FAST &&
             legal.type.checker.budget.steps == 200000ull &&
             legal.type.checker.budget.bytes == 65536ull &&
             legal.type.checker.budget.depth == 8u &&
             legal.type.checker.dependency_count == 1u &&
             legal.type.checker.deps != NULL &&
             legal.checker.budget.steps == 200000ull,
             "path=%u budget=%llu/%llu/%u deps=%u checker_budget=%llu",
             legal.type.checker.path_class,
             (unsigned long long)legal.type.checker.budget.steps,
             (unsigned long long)legal.type.checker.budget.bytes,
             legal.type.checker.budget.depth,
             legal.type.checker.dependency_count,
             (unsigned long long)legal.checker.budget.steps);

    err = p03_pair_make(0xB002ull, 0x3202u, "problem", m2_check_problem, NULL,
                        200000ull, 65536ull, 8u, LV_CHECKER_FAST, &problem, &diag);
    m2_check(&ctx, "problem_checker_pair_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = p03_pair_make(0xB003ull, 0x3203u, "undec", m2_check_undecidable, NULL,
                        200000ull, 65536ull, 8u, LV_CHECKER_FAST, &undec, &diag);
    m2_check(&ctx, "undecidable_checker_pair_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = p03_pair_make(0xB004ull, 0x3204u, "error", m2_check_error, NULL,
                        200000ull, 65536ull, 8u, LV_CHECKER_FAST, &errck, &diag);
    m2_check(&ctx, "error_checker_pair_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = p03_pair_make(0xB005ull, 0x3205u, "invalid", m2_check_invalid_verdict, NULL,
                        200000ull, 65536ull, 8u, LV_CHECKER_FAST, &invalid, &diag);
    m2_check(&ctx, "invalid_verdict_checker_pair_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = p03_pair_make(0xB006ull, 0x3206u, "budget", m2_check_budget, &obs,
                        12345ull, 4096ull, 7u, LV_CHECKER_FAST, &budget, &diag);
    m2_check(&ctx, "budget_checker_pair_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);

    /* --- positive control: legal checker executes once and settles --- */
    {
        lv_gate_request req;
        lv_finish_report report;
        m2_target_obs tobs;
        lv_gate_stats gs0, gs1;
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        lvmps_gate_stats(g_fx.gate, &gs0);
        err = p03_task_make(legal.tag, &task, &target, &diag);
        m2_check(&ctx, "task_binding_ok", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
        err = p03_request(task, target, legal.tag, 1u, &req, &diag);
        if (err == LV_OK) err = lvmps_gate_invoke(g_fx.gate, &req, m2_target_count, &tobs, &report, &diag);
        lvmps_gate_stats(g_fx.gate, &gs1);
        m2_check(&ctx, "legal_checker_admits_executes_once_settles",
                 err == LV_OK && tobs.calls == 1 && tobs.effects == 1 &&
                 report.outcome == LV_FINISH_PERFORMED &&
                 gs1.admitted == gs0.admitted + 1u && gs1.in_flight == gs0.in_flight &&
                 gs1.reserved_units == gs0.reserved_units,
                 "err=%u calls=%d effects=%d outcome=%u admitted %llu->%llu in_flight=%llu",
                 err, tobs.calls, tobs.effects, report.outcome,
                 (unsigned long long)gs0.admitted, (unsigned long long)gs1.admitted,
                 (unsigned long long)gs1.in_flight);
        m2_check(&ctx, "checker_query_carries_declared_budget_type_mode",
                 obs.calls >= 1 && obs.saw_query &&
                 obs.last_budget_steps == 200000ull && obs.last_budget_bytes == 65536ull &&
                 obs.last_budget_depth == 8u && obs.last_type_id == 0xB001ull &&
                 obs.last_type_version == 1u && obs.last_mode == LV_MODE_RESTRICTED,
                 "calls=%d steps=%llu bytes=%llu depth=%u type=%llu v=%llu mode=%u",
                 obs.calls, (unsigned long long)obs.last_budget_steps,
                 (unsigned long long)obs.last_budget_bytes, obs.last_budget_depth,
                 (unsigned long long)obs.last_type_id,
                 (unsigned long long)obs.last_type_version, obs.last_mode);
    }

    /* --- PROBLEM: E_OUT_OF_SCOPE, zero callback/reservation, BLOCKED fault --- */
    err = p03_task_make(problem.tag, &task, &target, &diag);
    r = p03_invoke_expect(task, target, problem.tag, 1u, LV_REASON_OUT_OF_SCOPE);
    m2_check(&ctx, "problem_checker_rejected_e_out_of_scope_zero_effect",
             r.err == LV_E_OUT_OF_SCOPE && r.reason == LV_REASON_OUT_OF_SCOPE &&
             r.zero_callback && r.zero_reservation && r.rejected_inc && r.fault_ok,
             "err=%u (%s) reason=%d cb=%d zero_res=%d rej=%d fault=%d calls=%d",
             r.err, lvmps_err_name(r.err), (int)r.reason, r.zero_callback,
             r.zero_reservation, r.rejected_inc, r.fault_ok, r.callback_calls);

    /* --- UNDECIDABLE: E_UNJUDGED, zero effect --- */
    err = p03_task_make(undec.tag, &task, &target, &diag);
    r = p03_invoke_expect(task, target, undec.tag, 1u, LV_REASON_UNDECIDABLE);
    m2_check(&ctx, "undecidable_checker_rejected_e_unjudged_zero_effect",
             r.err == LV_E_UNJUDGED && r.zero_callback && r.zero_reservation &&
             r.rejected_inc && r.fault_ok,
             "err=%u (%s) reason=%d cb=%d zero_res=%d rej=%d fault=%d",
             r.err, lvmps_err_name(r.err), (int)r.reason, r.zero_callback,
             r.zero_reservation, r.rejected_inc, r.fault_ok);

    /* --- checker error: fail closed, never pass, zero effect --- */
    err = p03_task_make(errck.tag, &task, &target, &diag);
    r = p03_invoke_expect(task, target, errck.tag, 1u, LV_REASON_CHECKER_FAILED);
    m2_check(&ctx, "checker_error_fails_closed_zero_effect",
             r.err != LV_OK && r.err != LV_E_CONSTRAINT_CHANGED &&
             r.zero_callback && r.zero_reservation && r.rejected_inc && r.fault_ok,
             "err=%u (%s) reason=%d cb=%d zero_res=%d rej=%d fault=%d",
             r.err, lvmps_err_name(r.err), (int)r.reason, r.zero_callback,
             r.zero_reservation, r.rejected_inc, r.fault_ok);

    /* --- invalid verdict: fails closed as UNDECIDABLE --- */
    err = p03_task_make(invalid.tag, &task, &target, &diag);
    r = p03_invoke_expect(task, target, invalid.tag, 1u, LV_REASON_NONE);
    m2_check(&ctx, "invalid_verdict_fails_closed_zero_effect",
             r.err != LV_OK && r.err != LV_E_CONSTRAINT_CHANGED &&
             r.zero_callback && r.zero_reservation && r.rejected_inc && r.fault_ok,
             "err=%u (%s) reason=%d cb=%d zero_res=%d rej=%d fault=%d",
             r.err, lvmps_err_name(r.err), (int)r.reason, r.zero_callback,
             r.zero_reservation, r.rejected_inc, r.fault_ok);

    /* --- budget exhaustion: E_UNJUDGED/BUDGET_EXHAUSTED, query budget matches --- */
    err = p03_task_make(budget.tag, &task, &target, &diag);
    r = p03_invoke_expect(task, target, budget.tag, 1u, LV_REASON_BUDGET_EXHAUSTED);
    m2_check(&ctx, "budget_exhausted_checker_e_unjudged_budget_exhausted",
             r.err == LV_E_UNJUDGED && r.reason == LV_REASON_BUDGET_EXHAUSTED &&
             r.zero_callback && r.zero_reservation && r.rejected_inc && r.fault_ok,
             "err=%u (%s) reason=%d budget_kind=%u cb=%d zero_res=%d rej=%d fault=%d",
             r.err, lvmps_err_name(r.err), (int)r.reason, r.budget_kind,
             r.zero_callback, r.zero_reservation, r.rejected_inc, r.fault_ok);
    m2_check(&ctx, "budget_checker_saw_declared_budget",
             obs.last_budget_steps == 12345ull && obs.last_budget_bytes == 4096ull &&
             obs.last_budget_depth == 7u,
             "steps=%llu bytes=%llu depth=%u",
             (unsigned long long)obs.last_budget_steps,
             (unsigned long long)obs.last_budget_bytes, obs.last_budget_depth);

    /* --- unknown type version at gate: fail closed, never LEGAL --- */
    err = p03_task_make(legal.tag, &task, &target, &diag);
    {
        lv_gate_versions gv;
        memset(&gv, 0, sizeof(gv));
        err = lvmps_gate_get_versions(g_fx.gate, &task, &gv, &diag);
        if (err == LV_OK) {
            gv.type_version = 99u;
            err = lvmps_gate_set_versions(g_fx.gate, &task, &gv, &diag);
        }
        m2_check(&ctx, "unknown_type_version_installed_for_probe", err == LV_OK,
                 "err=%u reason=%d", err, (int)diag.reason);
        r = p03_invoke_expect(task, target, legal.tag, 99u, LV_REASON_MISSING_COVERAGE);
        m2_check(&ctx, "unknown_type_version_fails_closed_zero_effect",
                 r.err != LV_OK && r.err != LV_E_CONSTRAINT_CHANGED &&
                 r.zero_callback && r.zero_reservation && r.rejected_inc &&
                 r.fault_ok && r.reason == LV_REASON_MISSING_COVERAGE,
                 "err=%u (%s) reason=%d detail=%s cb=%d zero_res=%d fault=%d",
                 r.err, lvmps_err_name(r.err), (int)r.reason,
                 r.detail ? r.detail : "(null)", r.zero_callback, r.zero_reservation,
                 r.fault_ok);
    }

    /* --- gate version tuple mismatch rejects before/at hook --- */
    err = p03_task_make(legal.tag, &task, &target, &diag);
    r = p03_invoke_expect(task, target, legal.tag, 2u, LV_REASON_VERSION_MISMATCH);
    m2_check(&ctx, "gate_type_version_mismatch_e_constraint_changed_zero_effect",
             r.err == LV_E_CONSTRAINT_CHANGED &&
             r.zero_callback && r.zero_reservation && r.rejected_inc && r.fault_ok,
             "err=%u (%s) reason=%d cb=%d zero_res=%d rej=%d fault=%d",
             r.err, lvmps_err_name(r.err), (int)r.reason, r.zero_callback,
             r.zero_reservation, r.rejected_inc, r.fault_ok);

    return m2_finish(&ctx);
}

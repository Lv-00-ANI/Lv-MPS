/* M1-P03 type registration bound to CIC model + checker; tri-state and
 * budget fail-closed. Real public ABI only.
 */
#include "m1_fixture.h"
#include "m1_helpers.h"
#include "m1_model.h"
#include "m1_probe_common.h"

#include <stdio.h>
#include <string.h>

static lv_err reg_type_with_model(m1_fixture *fx, uint64_t type_id, uint32_t tag,
                                  const char *tag_name, const char *checker_id,
                                  uint64_t checker_hash, const uint8_t *model,
                                  size_t model_len, uint64_t hash_override,
                                  int hash_override_set, lv_type_record *out,
                                  lv_diag *diag) {
    m1_user_type_spec spec;
    m1_user_type_spec_default(&spec, type_id, tag, checker_id, checker_hash, 1u);
    static char namebuf[64];
    (void)snprintf(namebuf, sizeof(namebuf), "user.m1v.type.%s", tag_name);
    spec.name = namebuf;
    spec.model = model;
    spec.model_len = model_len;
    spec.scope = "m1v probe model scope";
    spec.abstractions = "none";
    spec.residuals = "none";
    (void)hash_override;
    (void)hash_override_set;
    return m1_register_user_type(fx, &spec, out, diag);
}

/* Register a valid USER checker bound to type_id (depends on base.memory). */
static lv_err register_checker_for(m1_fixture *fx, uint64_t type_id,
                                   const char *name, lv_diag *diag) {
    lv_checker_dep dep;
    lv_checker_ops ops;
    lv_checker_record rec;
    lv_err e = m1_root_dep(fx, &dep, NULL, NULL, diag);
    if (e != LV_OK) return e;
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = LV_CHECKER_FAST;
    ops.version = 1u;
    ops.checker_id = name;
    ops.checker_id_hash = lvmps_fnv1a64(name, strlen(name));
    ops.type_id = type_id;
    ops.type_version = 1u;
    ops.content_hash = ops.checker_id_hash ^ 0x55AA55AA55AA55AAull;
    if (ops.content_hash == 0u) ops.content_hash = 1u;
    ops.budget.steps = 200000ull;
    ops.budget.bytes = 65536ull;
    ops.budget.depth = 8u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.check = m1_check_legal;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    return m1_register_user_checker(fx, &ops, &rec, diag);
}

static int faults_after(const m1_fixture *fx, uint32_t before, lv_fault_record *last,
                        int *increased) {
    uint32_t n = 0u;
    if (lvmps_fault_count(fx->faults, &n) != LV_OK) return 0;
    *increased = n > before;
    if (n == 0u) return 0;
    if (lvmps_fault_get(fx->faults, n - 1u, last) != LV_OK) return 0;
    return 1;
}

int main(void) {
    m1_ctx tc;
    m1_fixture fx;
    lv_diag diag;
    lv_err err;
    m1_init(&tc, "M1-P03", "real-abi");
    lvmps_diag_clear(&diag);

    err = m1_fx_start(&fx, m1_plugin_dir(), &diag);
    m1_check(&tc, "fixture_start", err == LV_OK && fx.services.type_system != NULL,
             "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);
    const lv_type_system_ops *ts = fx.services.type_system;

    /* --- CIC model validation at type registration ----------------------- */
    m1_user_pair base_pair;
    err = m1_setup_user_pair(&fx, 0x2100u, 0x2100u, "p03base", m1_check_legal, NULL,
                             &base_pair, &diag);
    m1_check(&tc, "valid_minimal_model_registers", err == LV_OK,
             "err=%s reason=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason));

    uint8_t model[16384];
    size_t mlen;
    lv_type_record rec;
    lv_type_system_stats st_before, st_after;

    /* PROBLEM model: ill-typed obligation */
    memset(&st_before, 0, sizeof(st_before));
    st_before.struct_size = (uint32_t)sizeof(st_before);
    (void)ts->stats(ts->ctx, &st_before, &diag);
    mlen = m1_model_bad_obligation(model, sizeof(model), "m1v bad obligation",
                                   "none", "none");
    {
        lv_err ce = register_checker_for(&fx, 0x2110u, "user.m1v.checker.p03problem", &diag);
        if (ce != LV_OK) { m1_check(&tc, "p03_problem_checker_setup", 0, "err=%s", lvmps_err_name(ce)); }
    }
    {
        uint64_t chash = lvmps_fnv1a64("user.m1v.checker.p03problem", 25u);
        err = reg_type_with_model(&fx, 0x2110u, 0x2110u, "p03problem",
                                  "user.m1v.checker.p03problem", chash,
                                  model, mlen, 0u, 0, &rec, &diag);
    }
    lv_reason rsn_problem = diag.reason;
    uint32_t bk_problem = diag.budget_kind;
    memset(&st_after, 0, sizeof(st_after));
    st_after.struct_size = (uint32_t)sizeof(st_after);
    (void)ts->stats(ts->ctx, &st_after, &diag);
    m1_check(&tc, "cic_problem_model_rejected",
             mlen > 0u && err == LV_E_TYPE_MISMATCH &&
             rsn_problem == LV_REASON_TYPE_MISMATCH && bk_problem == 0u &&
             st_after.cic_problem > st_before.cic_problem &&
             st_after.rejected_types > st_before.rejected_types,
             "model_len=%zu err=%s reason=%s budget=%u cic_problem=%llu->%llu",
             mlen, lvmps_err_name(err), lvmps_reason_name(rsn_problem), bk_problem,
             (unsigned long long)st_before.cic_problem,
             (unsigned long long)st_after.cic_problem);

    /* UNDECIDABLE/budget model: term depth beyond the fixed model budget */
    memset(&st_before, 0, sizeof(st_before));
    st_before.struct_size = (uint32_t)sizeof(st_before);
    (void)ts->stats(ts->ctx, &st_before, &diag);
    mlen = m1_model_deep(model, sizeof(model), "m1v deep model", "none", "none", 200u);
    {
        lv_err ce = register_checker_for(&fx, 0x2111u, "user.m1v.checker.p03deep", &diag);
        if (ce != LV_OK) { m1_check(&tc, "p03_deep_checker_setup", 0, "err=%s", lvmps_err_name(ce)); }
    }
    {
        uint64_t chash = lvmps_fnv1a64("user.m1v.checker.p03deep", 22u);
        err = reg_type_with_model(&fx, 0x2111u, 0x2111u, "p03deep",
                                  "user.m1v.checker.p03deep", chash,
                                  model, mlen, 0u, 0, &rec, &diag);
    }
    lv_reason rsn_deep = diag.reason;
    uint32_t bk_deep = diag.budget_kind;
    memset(&st_after, 0, sizeof(st_after));
    st_after.struct_size = (uint32_t)sizeof(st_after);
    (void)ts->stats(ts->ctx, &st_after, &diag);
    m1_check(&tc, "cic_deep_model_undecidable_rejected",
             mlen > 0u && err == LV_E_UNJUDGED &&
             (rsn_deep == LV_REASON_DEPTH_EXCEEDED ||
              rsn_deep == LV_REASON_BUDGET_EXHAUSTED) &&
             bk_deep == LV_BUDGET_DEPTH &&
             st_after.cic_undecidable > st_before.cic_undecidable,
             "model_len=%zu err=%s reason=%s budget_kind=%u cic_undecidable=%llu->%llu",
             mlen, lvmps_err_name(err), lvmps_reason_name(rsn_deep), bk_deep,
             (unsigned long long)st_before.cic_undecidable,
             (unsigned long long)st_after.cic_undecidable);

    /* malformed canonical bytes (bad magic) */
    {
        uint8_t good[1024], bad[1024];
        size_t glen = m1_model_minimal(good, sizeof(good), "m1v good", "none", "none");
        size_t blen = m1_model_bad_magic(bad, sizeof(bad), good, glen);
        (void)register_checker_for(&fx, 0x2112u, "user.m1v.checker.p03badmagic", &diag);
        err = reg_type_with_model(&fx, 0x2112u, 0x2112u, "p03badmagic",
                                  "user.m1v.checker.p03badmagic",
                                  lvmps_fnv1a64("user.m1v.checker.p03badmagic", 28u),
                                  bad, blen, 0u, 0, &rec, &diag);
        m1_check(&tc, "cic_malformed_model_rejected",
                 err == LV_E_TYPE_MISMATCH || err == LV_E_UNJUDGED,
                 "err=%s reason=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason));

        /* trailing bytes are non-canonical */
        blen = m1_model_trailing(bad, sizeof(bad), good, glen);
        (void)register_checker_for(&fx, 0x2113u, "user.m1v.checker.p03trailing", &diag);
        err = reg_type_with_model(&fx, 0x2113u, 0x2113u, "p03trailing",
                                  "user.m1v.checker.p03trailing",
                                  lvmps_fnv1a64("user.m1v.checker.p03trailing", 27u),
                                  bad, blen, 0u, 0, &rec, &diag);
        m1_check(&tc, "cic_noncanonical_model_rejected",
                 err == LV_E_TYPE_MISMATCH || err == LV_E_UNJUDGED,
                 "err=%s reason=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason));
    }

    /* valid model registers; empty model (len 0) is rejected */
    {
        m1_user_pair vp;
        err = m1_setup_user_pair(&fx, 0x2114u, 0x2114u, "p03valid", m1_check_legal, NULL, &vp, &diag);
        m1_check(&tc, "valid_model_with_matching_hash_registers", err == LV_OK,
                 "err=%s", lvmps_err_name(err));
        /* dedicated checker for 0x2115, then a type with an empty model */
        lv_checker_dep dep;
        lv_checker_ops ops;
        lv_checker_record cr;
        memset(&dep, 0, sizeof(dep));
        lv_err e0 = m1_root_dep(&fx, &dep, NULL, NULL, &diag);
        memset(&ops, 0, sizeof(ops));
        ops.api_version = LVMPS_CHECKER_API_VERSION;
        ops.path_class = LV_CHECKER_FAST;
        ops.version = 1u;
        ops.checker_id = "user.m1v.checker.p03empty";
        ops.checker_id_hash = lvmps_fnv1a64(ops.checker_id, strlen(ops.checker_id));
        ops.type_id = 0x2115u;
        ops.type_version = 1u;
        ops.content_hash = lvmps_fnv1a64("empty-checker", 13u);
        if (ops.content_hash == 0u) ops.content_hash = 1u;
        ops.budget.steps = 200000ull;
        ops.budget.bytes = 65536ull;
        ops.budget.depth = 8u;
        ops.budget.reserved = 0u;
        ops.dependencies = &dep;
        ops.dependency_count = 1u;
        ops.check = m1_check_legal;
        memset(&cr, 0, sizeof(cr));
        cr.struct_size = (uint32_t)sizeof(cr);
        lv_err e1 = e0 == LV_OK ? m1_register_user_checker(&fx, &ops, &cr, &diag) : e0;
        m1_user_type_spec spec;
        m1_user_type_spec_default(&spec, 0x2115u, 0x2115u, ops.checker_id,
                                  ops.checker_id_hash, 1u);
        spec.name = "user.m1v.type.p03empty";
        spec.omit_model = 1;
        err = e1 == LV_OK ? m1_register_user_type(&fx, &spec, &rec, &diag) : e1;
        m1_check(&tc, "empty_model_rejected", err == LV_E_TYPE_MISMATCH,
                 "checker=%s register=%s", lvmps_err_name(e1), lvmps_err_name(err));
    }

    /* missing decider -> fail closed; rebind -> control succeeds */
    {
        uint8_t good[1024];
        size_t glen = m1_model_minimal(good, sizeof(good), "m1v nodecider", "none", "none");
        lv_err ub = lvmps_judge_unbind(fx.judge, LV_JUDGE_TYPE, &diag);
        (void)register_checker_for(&fx, 0x2116u, "user.m1v.checker.p03nodecider", &diag);
        err = reg_type_with_model(&fx, 0x2116u, 0x2116u, "p03nodecider",
                                  "user.m1v.checker.p03nodecider",
                                  lvmps_fnv1a64("user.m1v.checker.p03nodecider", 30u),
                                  good, glen, 0u, 0, &rec, &diag);
        m1_check(&tc, "missing_decider_fails_closed",
                 ub == LV_OK && err == LV_E_UNJUDGED &&
                 diag.reason == LV_REASON_CHECKER_UNAVAILABLE,
                 "unbind=%s err=%s reason=%s", lvmps_err_name(ub),
                 lvmps_err_name(err), lvmps_reason_name(diag.reason));
        lv_err rb = lvmps_judge_bind(fx.judge, fx.services.type_decider, &diag);
        lv_type_record rec2;
        lv_err e2 = reg_type_with_model(&fx, 0x2116u, 0x2116u, "p03nodecider",
                                        "user.m1v.checker.p03nodecider",
                                        lvmps_fnv1a64("user.m1v.checker.p03nodecider", 30u),
                                        good, glen, 0u, 0, &rec2, &diag);
        m1_check(&tc, "rebind_decider_control_succeeds", rb == LV_OK && e2 == LV_OK,
                 "rebind=%s reg=%s", lvmps_err_name(rb), lvmps_err_name(e2));
    }

    /* --- tri-state through the gate via USER checkers -------------------- */
    {
        struct {
            const char *name;
            uint64_t type_id;
            uint32_t tag;
            lv_err (*check)(void *, const lv_checker_query *, lv_verdict *);
            lv_err expect_err;
            int expect_reason; /* lv_reason or -1 any */
        } cases[5] = {
            {"legal", 0x2120u, 0x2120u, m1_check_legal, LV_OK, -1},
            {"problem", 0x2121u, 0x2121u, m1_check_problem, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE},
            {"undecidable", 0x2122u, 0x2122u, m1_check_undecidable, LV_E_UNJUDGED, -1},
            {"error", 0x2123u, 0x2123u, m1_check_error, LV_E_INTERNAL, -1},
            {"invalid_verdict", 0x2124u, 0x2124u, m1_check_invalid_verdict, LV_E_UNJUDGED, -1},
        };
        for (uint32_t i = 0; i < 5u; i++) {
            m1_check_obs obs;
            m1_user_pair pair;
            m1_bound_task bt;
            m1_target_obs tobs;
            lv_gate_request req;
            lv_ticket ticket;
            lv_finish_report report;
            lv_allow_entry allow;
            lv_fault_record fr;
            uint32_t fbefore = 0u;
            int finc = 0;
            char cname[96];
            memset(&obs, 0, sizeof(obs));
            memset(&tobs, 0, sizeof(tobs));
            memset(&bt, 0, sizeof(bt));
            err = m1_setup_user_pair(&fx, cases[i].type_id, cases[i].tag,
                                     cases[i].name, cases[i].check, &obs,
                                     &pair, &diag);
            if (err != LV_OK) {
                (void)snprintf(cname, sizeof(cname), "tristate_%s_setup", cases[i].name);
                m1_check(&tc, cname, 0, "pair err=%s", lvmps_err_name(err));
                continue;
            }
            allow = m1_allow(LV_EFFECT_NONE, cases[i].tag, 0u);
            err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, &allow, 1u, 1u, 1u, &bt, &diag);
            if (err != LV_OK) {
                (void)snprintf(cname, sizeof(cname), "tristate_%s_task", cases[i].name);
                m1_check(&tc, cname, 0, "task err=%s", lvmps_err_name(err));
                continue;
            }
            lv_handle target;
            err = m1_fx_issue_target(&fx, bt.task, cases[i].tag, LV_MODE_RESTRICTED, &target, &diag);
            err = err == LV_OK ? m1_fx_request(&fx, bt.task, target, cases[i].tag,
                                               LV_EFFECT_NONE, 0u, &req, &diag) : err;
            req.versions.view_epoch = bt.binding.view_epoch;
            req.versions.service_gen = 1u;
            req.versions.binding_gen = bt.auth.binding_gen;
            req.versions.task_gen = bt.auth.task_gen;
            req.versions.type_version = 1u;
            req.versions.auth_version = bt.auth.auth_version;
            req.versions.constraint_version = bt.binding.constraint_version;
            (void)lvmps_fault_count(fx.faults, &fbefore);
            memset(&report, 0, sizeof(report));
            if (i == 0u) {
                /* legal path: full invoke with a probe target */
                err = lvmps_gate_invoke(fx.gate, &req, m1_target_count, &tobs, &report, &diag);
                (void)snprintf(cname, sizeof(cname), "tristate_%s_invoke", cases[i].name);
                m1_check(&tc, cname,
                         err == LV_OK && tobs.calls == 1 && tobs.effects == 1 &&
                         obs.calls == 1 && obs.saw_query &&
                         obs.last_type_id == cases[i].type_id &&
                         obs.last_type_version == 1u &&
                         obs.last_content_hash == pair.type.content_hash &&
                         obs.last_budget_steps == pair.checker.budget.steps &&
                         obs.last_budget_bytes == pair.checker.budget.bytes &&
                         obs.last_budget_depth == pair.checker.budget.depth &&
                         obs.last_mode == LV_MODE_RESTRICTED,
                         "err=%s calls=%d effects=%d checker_calls=%d type=%llu hash_ok=%d budget=%llu/%llu/%u",
                         lvmps_err_name(err), tobs.calls, tobs.effects, obs.calls,
                         (unsigned long long)obs.last_type_id,
                         obs.last_content_hash == pair.type.content_hash ? 1 : 0,
                         (unsigned long long)obs.last_budget_steps,
                         (unsigned long long)obs.last_budget_bytes, obs.last_budget_depth);
                (void)lvmps_fault_count(fx.faults, &fbefore);
            } else {
                /* rejected classes: admit must fail with zero callback/effect */
                err = lvmps_gate_admit(fx.gate, &req, &ticket, &diag);
                (void)snprintf(cname, sizeof(cname), "tristate_%s_rejected", cases[i].name);
                int reason_ok = cases[i].expect_reason < 0 ||
                                diag.reason == (lv_reason)cases[i].expect_reason;
                int zero_effect = tobs.calls == 0 && tobs.effects == 0;
                int fault_ok = faults_after(&fx, fbefore, &fr, &finc) && finc &&
                               fr.phase == LV_FAULT_PHASE_BLOCKED &&
                               fr.subject.instance == bt.task.instance;
                m1_check(&tc, cname,
                         err == cases[i].expect_err && reason_ok && zero_effect && fault_ok,
                         "err=%s reason=%s zero_effect=%d fault_increased=%d fault_phase=%u",
                         lvmps_err_name(err), lvmps_reason_name(diag.reason),
                         zero_effect, finc, fr.phase);
            }
        }
    }

    /* checker reporting budget exhaustion */
    {
        m1_check_obs obs;
        m1_user_pair pair;
        m1_bound_task bt;
        m1_target_obs tobs;
        lv_gate_request req;
        lv_ticket ticket;
        lv_allow_entry allow;
        lv_fault_record fr;
        uint32_t fbefore = 0u;
        int finc = 0;
        memset(&obs, 0, sizeof(obs));
        memset(&tobs, 0, sizeof(tobs));
        err = m1_setup_user_pair(&fx, 0x2130u, 0x2130u, "budget", m1_check_budget, &obs,
                                 &pair, &diag);
        allow = m1_allow(LV_EFFECT_NONE, 0x2130u, 0u);
        lv_err e2 = err == LV_OK ? m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u,
                                                 &allow, 1u, 1u, 1u, &bt, &diag) : err;
        lv_handle target;
        if (e2 == LV_OK) e2 = m1_fx_issue_target(&fx, bt.task, 0x2130u, LV_MODE_RESTRICTED, &target, &diag);
        if (e2 == LV_OK) e2 = m1_fx_request(&fx, bt.task, target, 0x2130u, LV_EFFECT_NONE, 0u, &req, &diag);
        if (e2 == LV_OK) {
            req.versions.view_epoch = bt.binding.view_epoch;
            req.versions.service_gen = 1u;
            req.versions.binding_gen = bt.auth.binding_gen;
            req.versions.task_gen = bt.auth.task_gen;
            req.versions.type_version = 1u;
            req.versions.auth_version = bt.auth.auth_version;
            req.versions.constraint_version = bt.binding.constraint_version;
        }
        (void)lvmps_fault_count(fx.faults, &fbefore);
        lv_err e3 = e2 == LV_OK ? lvmps_gate_admit(fx.gate, &req, &ticket, &diag) : e2;
        m1_check(&tc, "checker_budget_exhaustion_fails_closed",
                 e3 == LV_E_UNJUDGED && diag.reason == LV_REASON_BUDGET_EXHAUSTED &&
                 obs.calls == 1 && obs.last_budget_steps == pair.checker.budget.steps &&
                 tobs.calls == 0 && faults_after(&fx, fbefore, &fr, &finc) && finc,
                 "setup=%s admit=%s reason=%s checker_calls=%d budget_steps=%llu",
                 lvmps_err_name(e2), lvmps_err_name(e3), lvmps_reason_name(diag.reason),
                 obs.calls, (unsigned long long)obs.last_budget_steps);
    }

    /* unknown type version at the gate fails closed */
    {
        m1_bound_task bt;
        lv_gate_request req;
        lv_ticket ticket;
        lv_allow_entry allow = m1_allow(LV_EFFECT_NONE, 0x2100u, 0u);
        lv_handle target;
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, &allow, 1u, 1u, 1u, &bt, &diag);
        if (err == LV_OK) err = m1_fx_issue_target(&fx, bt.task, 0x2100u, LV_MODE_RESTRICTED, &target, &diag);
        if (err == LV_OK) err = m1_fx_request(&fx, bt.task, target, 0x2100u, LV_EFFECT_NONE, 0u, &req, &diag);
        if (err == LV_OK) {
            lv_gate_versions gv = {bt.binding.view_epoch, 1u, bt.auth.binding_gen,
                                   bt.auth.task_gen, 99u, bt.auth.auth_version,
                                   bt.binding.constraint_version, 0u};
            err = lvmps_gate_set_versions(fx.gate, &bt.task, &gv, &diag);
        }
        if (err == LV_OK) {
            lv_err e2 = lvmps_gate_admit(fx.gate, &req, &ticket, &diag);
            m1_check(&tc, "unknown_type_version_fails_closed",
                     e2 == LV_E_UNJUDGED || e2 == LV_E_CONSTRAINT_CHANGED ||
                     e2 == LV_E_OUT_OF_SCOPE || e2 == LV_E_NOT_READY,
                     "err=%s reason=%s", lvmps_err_name(e2), lvmps_reason_name(diag.reason));
        } else {
            m1_check(&tc, "unknown_type_version_fails_closed", 0, "setup err=%s", lvmps_err_name(err));
        }
    }

    return m1_finish(&tc);
}
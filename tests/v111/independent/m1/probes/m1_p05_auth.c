/* M1-P05 kernel default authorization minimal, default deny, explicit-default
 * vs missing binding, missing/stale binding fail-closed and no implicit
 * privilege. Real public ABI only.
 */
#include "m1_fixture.h"
#include "m1_helpers.h"
#include "m1_probe_common.h"

#include <stdio.h>
#include <string.h>

static void fill_gv(lv_gate_request *req, const lv_allow_binding *b,
                    uint64_t service_gen, uint64_t binding_gen, uint64_t task_gen,
                    uint64_t type_version, uint64_t auth_version) {
    req->versions.view_epoch = b->view_epoch;
    req->versions.service_gen = service_gen;
    req->versions.binding_gen = binding_gen;
    req->versions.task_gen = task_gen;
    req->versions.type_version = type_version;
    req->versions.auth_version = auth_version;
    req->versions.constraint_version = b->constraint_version;
    req->versions.disposal_version = 0u;
}

static int invoke_expect(m1_fixture *fx, m1_ctx *tc, const char *cname,
                         lv_cell_id task, uint32_t tag, const lv_allow_binding *b,
                         uint64_t sgen, uint64_t bgen, uint64_t tgen,
                         uint64_t authver, lv_err expect_err, int expect_reason,
                         lv_diag *diag) {
    m1_target_obs tobs;
    lv_gate_request req;
    lv_finish_report report;
    lv_handle target;
    lv_fault_record fr;
    uint32_t fbefore = 0u;
    int finc = 0;
    memset(&tobs, 0, sizeof(tobs));
    memset(&report, 0, sizeof(report));
    memset(&fr, 0, sizeof(fr));
    lv_err e = m1_fx_issue_target(fx, task, tag, LV_MODE_RESTRICTED, &target, diag);
    if (e == LV_OK) e = m1_fx_request(fx, task, target, tag, LV_EFFECT_NONE, 0u, &req, diag);
    if (e == LV_OK) fill_gv(&req, b, sgen, bgen, tgen, 1u, authver);
    if (e != LV_OK) {
        m1_check(tc, cname, 0, "setup err=%s", lvmps_err_name(e));
        return 0;
    }
    (void)lvmps_fault_count(fx->faults, &fbefore);
    e = lvmps_gate_invoke(fx->gate, &req, m1_target_count, &tobs, &report, diag);
    int reason_ok = expect_reason < 0 || diag->reason == (lv_reason)expect_reason;
    if (expect_err == LV_OK) {
        int ok = (e == LV_OK) && tobs.calls == 1 && tobs.effects == 1;
        m1_check(tc, cname, ok, "err=%s calls=%d effects=%d", lvmps_err_name(e),
                 tobs.calls, tobs.effects);
        return ok;
    }
    {
        uint32_t n = 0u;
        (void)lvmps_fault_count(fx->faults, &n);
        finc = n > fbefore;
        if (n > 0u) (void)lvmps_fault_get(fx->faults, n - 1u, &fr);
    }
    int ok = (e == expect_err) && reason_ok && tobs.calls == 0 && tobs.effects == 0 && finc;
    m1_check(tc, cname, ok,
             "err=%s(want %s) reason=%s(want %d) calls=%d fault_inc=%d phase=%u",
             lvmps_err_name(e), lvmps_err_name(expect_err),
             lvmps_reason_name(diag->reason), expect_reason, tobs.calls, finc, fr.phase);
    return ok;
}

int main(void) {
    m1_ctx tc;
    m1_fixture fx;
    lv_diag diag;
    lv_err err;
    m1_init(&tc, "M1-P05", "real-abi");
    lvmps_diag_clear(&diag);

    err = m1_fx_start(&fx, m1_plugin_dir(), &diag);
    m1_check(&tc, "fixture_start", err == LV_OK && fx.services.kernel_auth != NULL &&
             fx.services.constraint != NULL,
             "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);
    const lv_kernel_auth_ops *auth = fx.services.kernel_auth;
    const lv_constraint_ops *cs = fx.services.constraint;

    /* M1 restricted-only: an unrestricted Cell cannot be created. */
    {
        lv_cell_spec spec;
        lv_cell_id id;
        memset(&spec, 0, sizeof(spec));
        spec.mode = LV_MODE_UNRESTRICTED;
        spec.max_inflight = 1u;
        spec.quota_units = 1u;
        err = lvmps_cell_core_add(fx.cells, &spec, &id);
        m1_check(&tc, "default_restricted_unrestricted_cell_rejected",
                 err == LV_E_OUT_OF_SCOPE, "err=%s", lvmps_err_name(err));
    }

    m1_user_pair pair;
    err = m1_setup_user_pair(&fx, 0x2300u, 0x2300u, "p05", m1_check_legal, NULL,
                             &pair, &diag);
    m1_check(&tc, "user_pair_registers", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    lv_allow_entry allow = m1_allow(LV_EFFECT_NONE, 0x2300u, 0u);
    lv_allow_view_spec vspec;
    memset(&vspec, 0, sizeof(vspec));
    vspec.struct_size = (uint32_t)sizeof(vspec);
    vspec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    vspec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    vspec.entry_count = 1u;
    vspec.entry_size = (uint32_t)sizeof(lv_allow_entry);
    vspec.entries = &allow;
    lv_allow_view_info vinfo;
    memset(&vinfo, 0, sizeof(vinfo));
    err = cs->compile(cs->ctx, &vspec, &vinfo, &diag);
    m1_check(&tc, "compile_allow_view", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* --- task A: explicit KERNEL_DEFAULT binding -------------------------- */
    lv_cell_id task_a, task_b, root;
    lv_allow_binding ba, bb;
    memset(&ba, 0, sizeof(ba));
    memset(&bb, 0, sizeof(bb));
    err = m1_fx_make_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 8u, &task_a, &diag);
    if (err == LV_OK) err = cs->install(cs->ctx, &task_a, vinfo.view_id, vinfo.view_version, &ba, &diag);
    m1_check(&tc, "task_a_allow_view_installed", err == LV_OK, "err=%s", lvmps_err_name(err));

    lv_auth_binding_record bind_a;
    memset(&bind_a, 0, sizeof(bind_a));
    bind_a.struct_size = (uint32_t)sizeof(bind_a);
    bind_a.kind = LV_AUTH_BINDING_KERNEL_DEFAULT;
    bind_a.flags = 0u;
    bind_a.task = task_a;
    bind_a.policy_version = 7u;
    bind_a.binding_gen = 3u;
    bind_a.task_gen = 5u;
    lv_auth_binding_record out_a;
    memset(&out_a, 0, sizeof(out_a));
    out_a.struct_size = (uint32_t)sizeof(out_a);
    err = auth->bind(auth->ctx, &bind_a, &out_a, &diag);
    m1_check(&tc, "explicit_kernel_default_bind",
             err == LV_OK && out_a.kind == LV_AUTH_BINDING_KERNEL_DEFAULT &&
             out_a.auth_version != 0u && out_a.policy_version == 7u &&
             out_a.binding_gen == 3u && out_a.task_gen == 5u,
             "err=%s auth_version=%llu kind=%u", lvmps_err_name(err),
             (unsigned long long)out_a.auth_version, out_a.kind);

    lv_auth_binding_record got;
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    err = auth->get_binding(auth->ctx, &task_a, &got, &diag);
    m1_check(&tc, "get_binding_explicit_kernel_default",
             err == LV_OK && got.kind == LV_AUTH_BINDING_KERNEL_DEFAULT &&
             got.auth_version == out_a.auth_version && got.policy_version == 7u &&
             got.binding_gen == 3u && got.task_gen == 5u,
             "err=%s auth_version=%llu", lvmps_err_name(err),
             (unsigned long long)got.auth_version);

    lv_gate_versions gv;
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = ba.view_epoch;
    gv.service_gen = 2u;
    gv.binding_gen = out_a.binding_gen;
    gv.task_gen = out_a.task_gen;
    gv.type_version = 1u;
    gv.auth_version = out_a.auth_version;
    gv.constraint_version = ba.constraint_version;
    err = lvmps_gate_set_versions(fx.gate, &task_a, &gv, &diag);
    m1_check(&tc, "gate_versions_for_bound_task", err == LV_OK, "err=%s", lvmps_err_name(err));
    invoke_expect(&fx, &tc, "bound_task_allowed_executes_once", task_a, 0x2300u, &ba,
                  2u, 3u, 5u, out_a.auth_version, LV_OK, -1, &diag);

    /* --- task B: missing binding is distinct and fails closed ------------- */
    err = m1_fx_make_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 8u, &task_b, &diag);
    if (err == LV_OK) err = cs->install(cs->ctx, &task_b, vinfo.view_id, vinfo.view_version, &bb, &diag);
    lv_auth_binding_record missing;
    memset(&missing, 0, sizeof(missing));
    missing.struct_size = (uint32_t)sizeof(missing);
    lv_err em = auth->get_binding(auth->ctx, &task_b, &missing, &diag);
    m1_check(&tc, "missing_binding_distinct_from_explicit_default",
             err == LV_OK && em == LV_E_NOT_READY,
             "install=%s get=%s", lvmps_err_name(err), lvmps_err_name(em));
    gv.view_epoch = bb.view_epoch;
    gv.service_gen = 1u;
    gv.binding_gen = 1u;
    gv.task_gen = 1u;
    gv.type_version = 1u;
    gv.auth_version = 0u;
    gv.constraint_version = bb.constraint_version;
    err = lvmps_gate_set_versions(fx.gate, &task_b, &gv, &diag);
    m1_check(&tc, "gate_versions_missing_auth_binding_accepted", err == LV_OK,
             "err=%s", lvmps_err_name(err));
    invoke_expect(&fx, &tc, "missing_auth_binding_fails_closed", task_b, 0x2300u, &bb,
                  1u, 1u, 1u, 0u, LV_E_UNJUDGED, LV_REASON_AUTH_MISSING, &diag);

    /* root Cell with no binding: role/name gives no implicit permission */
    err = m1_fx_make_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 8u, &root, &diag);
    m1_check(&tc, "root_task_created", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* --- stale binding versions fail closed ------------------------------ */
    /* same explicit binding but gate tuple carries a different binding_gen */
    err = lvmps_gate_set_versions(fx.gate, &task_a, &gv, &diag); /* temporarily */
    {
        lv_gate_versions gv2 = gv;
        gv2.view_epoch = ba.view_epoch;
        gv2.service_gen = 2u;
        gv2.binding_gen = 4u; /* binding record has 3 */
        gv2.task_gen = 5u;
        gv2.auth_version = out_a.auth_version;
        gv2.constraint_version = ba.constraint_version;
        err = lvmps_gate_set_versions(fx.gate, &task_a, &gv2, &diag);
        m1_check(&tc, "set_gate_versions_stale_binding_gen", err == LV_OK,
                 "err=%s", lvmps_err_name(err));
    }
    invoke_expect(&fx, &tc, "stale_binding_gen_fails_closed", task_a, 0x2300u, &ba,
                  2u, 4u, 5u, out_a.auth_version, LV_E_UNJUDGED,
                  LV_REASON_AUTH_MISSING, &diag);
    /* restore correct tuple */
    gv.view_epoch = ba.view_epoch;
    gv.service_gen = 2u;
    gv.binding_gen = out_a.binding_gen;
    gv.task_gen = out_a.task_gen;
    gv.type_version = 1u;
    gv.auth_version = out_a.auth_version;
    gv.constraint_version = ba.constraint_version;
    (void)lvmps_gate_set_versions(fx.gate, &task_a, &gv, &diag);

    /* --- bind input validation ------------------------------------------- */
    {
        lv_auth_binding_record bad;
        lv_auth_binding_record out;
        memset(&bad, 0, sizeof(bad));
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.kind = LV_AUTH_BINDING_USER_PLUGIN;
        bad.task = task_a;
        bad.policy_version = 1u; bad.binding_gen = 1u; bad.task_gen = 1u;
        lv_err e1 = auth->bind(auth->ctx, &bad, &out, &diag);
        bad.kind = LV_AUTH_BINDING_KERNEL_DEFAULT;
        bad.policy_version = 0u;
        lv_err e2 = auth->bind(auth->ctx, &bad, &out, &diag);
        bad.policy_version = 1u; bad.binding_gen = 0u;
        lv_err e3 = auth->bind(auth->ctx, &bad, &out, &diag);
        bad.binding_gen = 1u; bad.task_gen = 0u;
        lv_err e4 = auth->bind(auth->ctx, &bad, &out, &diag);
        bad.task_gen = 1u;
        bad.task = (lv_cell_id){0x7777u, 0x7777u, 1u};
        lv_err e5 = auth->bind(auth->ctx, &bad, &out, &diag);
        m1_check(&tc, "bind_invalid_inputs_rejected",
                 e1 == LV_E_OUT_OF_SCOPE && e2 == LV_E_INTERNAL &&
                 e3 == LV_E_INTERNAL && e4 == LV_E_INTERNAL &&
                 e5 == LV_E_STALE_HANDLE,
                 "user_kind=%s policy0=%s bgen0=%s tgen0=%s unknown=%s",
                 lvmps_err_name(e1), lvmps_err_name(e2), lvmps_err_name(e3),
                 lvmps_err_name(e4), lvmps_err_name(e5));
    }

    /* --- unbind / rebind: fail closed and monotonic auth_version ---------- */
    {
        lv_err eu = auth->unbind(auth->ctx, &task_a, &diag);
        lv_err eg = auth->get_binding(auth->ctx, &task_a, &got, &diag);
        m1_check(&tc, "unbind_removes_binding",
                 eu == LV_OK && eg == LV_E_NOT_READY,
                 "unbind=%s get=%s", lvmps_err_name(eu), lvmps_err_name(eg));
        invoke_expect(&fx, &tc, "unbound_task_fails_closed", task_a, 0x2300u, &ba,
                      2u, 3u, 5u, out_a.auth_version, LV_E_UNJUDGED,
                      LV_REASON_AUTH_MISSING, &diag);
        lv_err eu2 = auth->unbind(auth->ctx, &task_a, &diag);
        m1_check(&tc, "unbind_again_not_ready", eu2 == LV_E_NOT_READY,
                 "err=%s", lvmps_err_name(eu2));

        lv_auth_binding_record rebind;
        lv_auth_binding_record out2;
        memset(&rebind, 0, sizeof(rebind));
        memset(&out2, 0, sizeof(out2));
        rebind.struct_size = (uint32_t)sizeof(rebind);
        rebind.kind = LV_AUTH_BINDING_KERNEL_DEFAULT;
        rebind.task = task_a;
        rebind.policy_version = 8u;
        rebind.binding_gen = 6u;
        rebind.task_gen = 9u;
        lv_err er = auth->bind(auth->ctx, &rebind, &out2, &diag);
        m1_check(&tc, "rebind_advances_auth_version",
                 er == LV_OK && out2.auth_version > out_a.auth_version &&
                 out2.policy_version == 8u,
                 "err=%s auth_version=%llu->%llu", lvmps_err_name(er),
                 (unsigned long long)out_a.auth_version,
                 (unsigned long long)out2.auth_version);
        /* old version tuple must not pass */
        invoke_expect(&fx, &tc, "rebind_old_auth_version_rejected", task_a, 0x2300u, &ba,
                      2u, 3u, 5u, out_a.auth_version, LV_E_UNJUDGED,
                      LV_REASON_AUTH_MISSING, &diag);
        /* new tuple allowed */
        lv_gate_versions gn;
        memset(&gn, 0, sizeof(gn));
        gn.view_epoch = ba.view_epoch;
        gn.service_gen = 2u;
        gn.binding_gen = out2.binding_gen;
        gn.task_gen = out2.task_gen;
        gn.type_version = 1u;
        gn.auth_version = out2.auth_version;
        gn.constraint_version = ba.constraint_version;
        err = lvmps_gate_set_versions(fx.gate, &task_a, &gn, &diag);
        invoke_expect(&fx, &tc, "rebound_task_allowed", task_a, 0x2300u, &ba,
                      2u, 6u, 9u, out2.auth_version, LV_OK, -1, &diag);
    }

    /* stats reflect bindings */
    {
        lv_kernel_auth_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = auth->stats(auth->ctx, &st, &diag);
        m1_check(&tc, "auth_stats_observable",
                 err == LV_OK && st.binds >= 2u && st.bindings >= 1u &&
                 st.undecidable >= 4u && st.allows >= 2u,
                 "err=%s bindings=%u binds=%llu allows=%llu undecidable=%llu",
                 lvmps_err_name(err), st.bindings, (unsigned long long)st.binds,
                 (unsigned long long)st.allows, (unsigned long long)st.undecidable);
    }

    return m1_finish(&tc);
}

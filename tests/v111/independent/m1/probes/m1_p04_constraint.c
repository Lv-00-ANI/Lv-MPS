/* M1-P04 base type catalogue/registration completeness and compiled constraint
 * view (allow set) semantics with the gate. Real public ABI only.
 */
#include "m1_fixture.h"
#include "m1_helpers.h"
#include "m1_probe_common.h"

#include <stdio.h>
#include <string.h>

static void fill_versions(lv_gate_request *req, const m1_bound_task *bt,
                          uint64_t type_version) {
    req->versions.view_epoch = bt->binding.view_epoch;
    req->versions.service_gen = 1u;
    req->versions.binding_gen = bt->auth.binding_gen;
    req->versions.task_gen = bt->auth.task_gen;
    req->versions.type_version = type_version;
    req->versions.auth_version = bt->auth.auth_version;
    req->versions.constraint_version = bt->binding.constraint_version;
    req->versions.disposal_version = 0u;
}

static int invoke_reject(m1_fixture *fx, m1_ctx *tc, const char *cname,
                         m1_bound_task *bt, uint32_t tag, uint32_t effect_kind,
                         uint32_t units, lv_err expect_err, int expect_reason,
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
    lv_err e = m1_fx_issue_target(fx, bt->task, tag, LV_MODE_RESTRICTED, &target, diag);
    if (e == LV_OK) e = m1_fx_request(fx, bt->task, target, tag, effect_kind, units, &req, diag);
    if (e == LV_OK) fill_versions(&req, bt, 1u);
    if (e != LV_OK) {
        m1_check(tc, cname, 0, "setup err=%s", lvmps_err_name(e));
        return 0;
    }
    (void)lvmps_fault_count(fx->faults, &fbefore);
    e = lvmps_gate_invoke(fx->gate, &req, m1_target_count, &tobs, &report, diag);
    int reason_ok = expect_reason < 0 || diag->reason == (lv_reason)expect_reason;
    int zero = tobs.calls == 0 && tobs.effects == 0;
    {
        uint32_t n = 0u;
        int fok = lvmps_fault_count(fx->faults, &n) == LV_OK;
        finc = fok && n > fbefore;
        if (fok && n > 0u) (void)lvmps_fault_get(fx->faults, n - 1u, &fr);
    }
    int ok = (e == expect_err) && reason_ok && zero && finc;
    m1_check(tc, cname, ok,
             "err=%s(want %s) reason=%s zero=%d fault_increased=%d calls=%d",
             lvmps_err_name(e), lvmps_err_name(expect_err),
             lvmps_reason_name(diag->reason), zero, finc, tobs.calls);
    return ok;
}

int main(void) {
    m1_ctx tc;
    m1_fixture fx;
    lv_diag diag;
    lv_err err;
    m1_init(&tc, "M1-P04", "real-abi");
    lvmps_diag_clear(&diag);

    err = m1_fx_start(&fx, m1_plugin_dir(), &diag);
    m1_check(&tc, "fixture_start", err == LV_OK && fx.services.type_system != NULL &&
             fx.services.constraint != NULL,
             "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);
    const lv_type_system_ops *ts = fx.services.type_system;
    const lv_constraint_ops *cs = fx.services.constraint;

    /* --- base catalogue vs registered base types ------------------------- */
    const lv_base_type_entry *cat = NULL;
    uint32_t cat_n = 0u;
    err = lvmps_base_type_catalog(&cat, &cat_n);
    uint32_t registered = 0u, required_registered = 0u;
    int names_ok = (err == LV_OK && cat_n == LVMPS_BASE_TYPE_COUNT);
    for (uint32_t i = 0; names_ok && i < cat_n; i++) {
        const char *exp = NULL;
        switch (cat[i].type_id) {
        case LV_BASE_TYPE_MEMORY: exp = LVMPS_BASE_TYPE_MEMORY_NAME; break;
        case LV_BASE_TYPE_CPU: exp = LVMPS_BASE_TYPE_CPU_NAME; break;
        case LV_BASE_TYPE_GPU: exp = LVMPS_BASE_TYPE_GPU_NAME; break;
        case LV_BASE_TYPE_PATH: exp = LVMPS_BASE_TYPE_PATH_NAME; break;
        case LV_BASE_TYPE_HANDLE: exp = LVMPS_BASE_TYPE_HANDLE_NAME; break;
        case LV_BASE_TYPE_QUOTA: exp = LVMPS_BASE_TYPE_QUOTA_NAME; break;
        case LV_BASE_TYPE_EFFECT: exp = LVMPS_BASE_TYPE_EFFECT_NAME; break;
        case LV_BASE_TYPE_OWNERSHIP: exp = LVMPS_BASE_TYPE_OWNERSHIP_NAME; break;
        case LV_BASE_TYPE_SERVICE: exp = LVMPS_BASE_TYPE_SERVICE_NAME; break;
        case LV_BASE_TYPE_EXTERNAL_IO: exp = LVMPS_BASE_TYPE_EXTERNAL_IO_NAME; break;
        case LV_BASE_TYPE_EXEC: exp = LVMPS_BASE_TYPE_EXEC_NAME; break;
        default: exp = NULL; break;
        }
        if (exp == NULL || strcmp(cat[i].name, exp) != 0) names_ok = 0;
        lv_type_record rec;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        if (ts->get_type(ts->ctx, cat[i].type_id, 1u, &rec, &diag) == LV_OK) {
            registered++;
            if (cat[i].required) required_registered++;
        } else if (cat[i].required) {
            names_ok = 0; /* required base type missing */
        }
    }
    m1_check(&tc, "base_catalogue_names_and_required_registered",
             names_ok && required_registered == 4u && registered >= 4u,
             "catalogue=%u registered=%u required_registered=%u",
             cat_n, registered, required_registered);
    lv_type_system_stats st;
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    (void)ts->stats(ts->ctx, &st, &diag);
    m1_check(&tc, "base_type_count_matches_registry",
             st.base_type_count == registered && st.sealed == 1u,
             "stats_base_types=%u registered=%u optional_missing=%u", st.base_type_count,
             registered, (cat_n >= registered) ? cat_n - registered : 0u);

    /* --- constraint compile: identity, versioning, invalid inputs -------- */
    lv_allow_entry entries[3];
    entries[0] = m1_allow(LV_EFFECT_NONE, 0x2200u, 2u);
    entries[1] = m1_allow(LV_EFFECT_NONE, 0u, 0u);
    entries[2] = m1_allow(LVMPS_ALLOW_ANY, 0u, 0u);
    lv_allow_view_spec vspec;
    lv_allow_view_info v1, v2, v3;
    memset(&vspec, 0, sizeof(vspec));
    vspec.struct_size = (uint32_t)sizeof(vspec);
    vspec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    vspec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    vspec.entry_count = 2u;
    vspec.entry_size = (uint32_t)sizeof(lv_allow_entry);
    vspec.entries = entries;
    memset(&v1, 0, sizeof(v1));
    err = cs->compile(cs->ctx, &vspec, &v1, &diag);
    memset(&v2, 0, sizeof(v2));
    lv_err err2 = cs->compile(cs->ctx, &vspec, &v2, &diag);
    m1_check(&tc, "compile_assigns_identity_and_hash",
             err == LV_OK && err2 == LV_OK && v1.view_id != 0u && v1.view_version != 0u &&
             v1.content_hash != 0u && v1.content_hash == v2.content_hash &&
             v1.entry_count == 2u,
             "err=%s id=%llu ver=%llu hash=%llx same_hash=%d",
             lvmps_err_name(err), (unsigned long long)v1.view_id,
             (unsigned long long)v1.view_version, (unsigned long long)v1.content_hash,
             v1.content_hash == v2.content_hash);

    entries[0].max_units = 3u;
    memset(&v3, 0, sizeof(v3));
    lv_err err3 = cs->compile(cs->ctx, &vspec, &v3, &diag);
    m1_check(&tc, "compile_different_entries_different_hash",
             err3 == LV_OK && v3.content_hash != v1.content_hash &&
             v3.view_version != v1.view_version,
             "hash_changed=%d ver=%llu->%llu", v3.content_hash != v1.content_hash,
             (unsigned long long)v1.view_version, (unsigned long long)v3.view_version);
    entries[0].max_units = 2u;

    {
        lv_allow_view_spec bad = vspec;
        lv_allow_view_info out;
        lv_err e1, e2, e3, e4, e5;
        memset(&out, 0, sizeof(out));
        bad.view_format = 99u;
        e1 = cs->compile(cs->ctx, &bad, &out, &diag);
        bad = vspec;
        bad.entry_format = 99u;
        e2 = cs->compile(cs->ctx, &bad, &out, &diag);
        bad = vspec;
        bad.entry_size = 4u;
        e3 = cs->compile(cs->ctx, &bad, &out, &diag);
        bad = vspec;
        bad.entry_count = LVMPS_ALLOW_VIEW_MAX_ENTRIES + 1u;
        e4 = cs->compile(cs->ctx, &bad, &out, &diag);
        bad = vspec;
        bad.flags = 1u;
        e5 = cs->compile(cs->ctx, &bad, &out, &diag);
        m1_check(&tc, "compile_invalid_inputs_rejected",
                 e1 == LV_E_TYPE_MISMATCH && e2 == LV_E_TYPE_MISMATCH &&
                 e3 == LV_E_TYPE_MISMATCH && e4 == LV_E_INTERNAL && e5 == LV_E_INTERNAL,
                 "viewfmt=%s entryfmt=%s entrysize=%s count=%s flags=%s",
                 lvmps_err_name(e1), lvmps_err_name(e2), lvmps_err_name(e3),
                 lvmps_err_name(e4), lvmps_err_name(e5));
    }

    /* --- task allow view binding/versioning ------------------------------ */
    m1_user_pair pair;
    err = m1_setup_user_pair(&fx, 0x2200u, 0x2200u, "p04", m1_check_legal, NULL,
                             &pair, &diag);
    m1_check(&tc, "user_pair_registers", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    m1_bound_task bt;
    err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 8u, entries, 2u, 1u, 1u, &bt, &diag);
    m1_check(&tc, "task_allow_view_bound", err == LV_OK &&
             bt.binding.view_epoch != 0u && bt.binding.view_version != 0u &&
             bt.binding.constraint_version == bt.binding.view_version &&
             bt.binding.content_hash != 0u && bt.auth.auth_version != 0u,
             "err=%s view_epoch=%llu cv=%llu", lvmps_err_name(err),
             (unsigned long long)bt.binding.view_epoch,
             (unsigned long long)bt.binding.constraint_version);

    lv_allow_binding got;
    memset(&got, 0, sizeof(got));
    lv_err eget = cs->get_binding(cs->ctx, &bt.task, &got, &diag);
    m1_check(&tc, "get_binding_matches_installed",
             eget == LV_OK && got.view_id == bt.binding.view_id &&
             got.view_version == bt.binding.view_version &&
             got.view_epoch == bt.binding.view_epoch &&
             got.content_hash == bt.binding.content_hash,
             "err=%s", lvmps_err_name(eget));

    /* install a replacement view -> new epoch, old epoch no longer valid */
    lv_allow_entry e2v[1];
    e2v[0] = m1_allow(LV_EFFECT_NONE, 0x2200u, 1u);
    lv_allow_view_spec vs2 = vspec;
    vs2.entries = e2v;
    vs2.entry_count = 1u;
    lv_allow_view_info vi2;
    memset(&vi2, 0, sizeof(vi2));
    err = cs->compile(cs->ctx, &vs2, &vi2, &diag);
    lv_allow_binding b2;
    memset(&b2, 0, sizeof(b2));
    if (err == LV_OK) err = cs->install(cs->ctx, &bt.task, vi2.view_id, vi2.view_version, &b2, &diag);
    m1_check(&tc, "reinstall_advances_epoch",
             err == LV_OK && b2.view_epoch != bt.binding.view_epoch &&
             b2.view_version != bt.binding.view_version,
             "err=%s epoch=%llu->%llu", lvmps_err_name(err),
             (unsigned long long)bt.binding.view_epoch,
             (unsigned long long)b2.view_epoch);

    /* old version tuple request must fail closed (hook version mismatch) */
    {
        m1_target_obs tobs;
        lv_gate_request req;
        lv_finish_report report;
        lv_handle target;
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        err = m1_fx_issue_target(&fx, bt.task, 0x2200u, LV_MODE_RESTRICTED, &target, &diag);
        if (err == LV_OK) err = m1_fx_request(&fx, bt.task, target, 0x2200u, LV_EFFECT_NONE, 0u, &req, &diag);
        if (err == LV_OK) {
            fill_versions(&req, &bt, 1u); /* old epoch / constraint_version */
            err = lvmps_gate_invoke(fx.gate, &req, m1_target_count, &tobs, &report, &diag);
        }
        m1_check(&tc, "old_view_epoch_request_rejected",
                 (err == LV_E_CONSTRAINT_CHANGED || err == LV_E_UNJUDGED) &&
                 tobs.calls == 0 && tobs.effects == 0,
                 "err=%s reason=%s calls=%d", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), tobs.calls);
    }

    /* restore binding to the original 2-entry view for hook tests */
    memset(&bt.binding, 0, sizeof(bt.binding));
    err = cs->install(cs->ctx, &bt.task, v1.view_id, v1.view_version, &bt.binding, &diag);
    if (err == LV_OK) {
        lv_gate_versions gv = {bt.binding.view_epoch, 1u, bt.auth.binding_gen,
                               bt.auth.task_gen, 1u, bt.auth.auth_version,
                               bt.binding.constraint_version, 0u};
        err = lvmps_gate_set_versions(fx.gate, &bt.task, &gv, &diag);
    }
    m1_check(&tc, "rebind_and_gate_versions", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* --- hook decisions through the gate -------------------------------- */
    {
        m1_target_obs tobs;
        lv_gate_request req;
        lv_finish_report report;
        lv_handle target;
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        lv_err e = m1_fx_issue_target(&fx, bt.task, 0x2200u, LV_MODE_RESTRICTED, &target, &diag);
        if (e == LV_OK) e = m1_fx_request(&fx, bt.task, target, 0x2200u, LV_EFFECT_NONE, 2u, &req, &diag);
        if (e == LV_OK) fill_versions(&req, &bt, 1u);
        if (e == LV_OK) e = lvmps_gate_invoke(fx.gate, &req, m1_target_count, &tobs, &report, &diag);
        m1_check(&tc, "allow_entry_within_max_units_executes_once",
                 e == LV_OK && tobs.calls == 1 && tobs.effects == 1 &&
                 report.outcome == LV_FINISH_PERFORMED,
                 "err=%s calls=%d effects=%d outcome=%u", lvmps_err_name(e),
                 tobs.calls, tobs.effects, report.outcome);
    }
    invoke_reject(&fx, &tc, "allow_entry_over_max_units_rejected", &bt, 0x2200u,
                  LV_EFFECT_NONE, 3u, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, &diag);

    /* DENY entry wins over ALLOW for the same key */
    {
        lv_allow_entry dv[2];
        dv[0] = m1_allow(LV_EFFECT_NONE, 0x2200u, 0u);
        dv[1] = m1_deny(LV_EFFECT_NONE, 0x2200u, 0u);
        m1_bound_task dt;
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, dv, 2u, 1u, 1u, &dt, &diag);
        if (err == LV_OK) {
            invoke_reject(&fx, &tc, "deny_entry_wins", &dt, 0x2200u, LV_EFFECT_NONE, 0u,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, &diag);
        } else {
            m1_check(&tc, "deny_entry_wins", 0, "setup err=%s", lvmps_err_name(err));
        }
    }
    /* explicit empty allow set -> PROBLEM/OUT_OF_SCOPE (distinct from missing key) */
    {
        m1_bound_task et;
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, NULL, 0u, 1u, 1u, &et, &diag);
        if (err == LV_OK) {
            invoke_reject(&fx, &tc, "explicit_empty_allow_set_rejected_problem", &et,
                          0x2200u, LV_EFFECT_NONE, 0u, LV_E_OUT_OF_SCOPE,
                          LV_REASON_OUT_OF_SCOPE, &diag);
        } else {
            m1_check(&tc, "explicit_empty_allow_set_rejected_problem", 0,
                     "empty view compile/install err=%s", lvmps_err_name(err));
        }
    }
    /* missing key -> UNDECIDABLE/MISSING_COVERAGE -> E_UNJUDGED */
    {
        lv_allow_entry mk[1];
        m1_bound_task mt;
        mk[0] = m1_allow(LV_EFFECT_NONE, 0x2299u, 0u);
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, mk, 1u, 1u, 1u, &mt, &diag);
        if (err == LV_OK) {
            invoke_reject(&fx, &tc, "missing_key_undecidable_rejected", &mt, 0x2200u,
                          LV_EFFECT_NONE, 0u, LV_E_UNJUDGED, LV_REASON_MISSING_COVERAGE,
                          &diag);
        } else {
            m1_check(&tc, "missing_key_undecidable_rejected", 0, "setup err=%s",
                     lvmps_err_name(err));
        }
    }
    /* LVMPS_ALLOW_ANY / target_type 0 wildcard matches */
    {
        lv_allow_entry wa[1];
        m1_bound_task wt;
        m1_target_obs tobs;
        lv_gate_request req;
        lv_finish_report report;
        lv_handle target;
        wa[0] = m1_allow(LVMPS_ALLOW_ANY, 0u, 0u);
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, wa, 1u, 1u, 1u, &wt, &diag);
        memset(&tobs, 0, sizeof(tobs));
        memset(&report, 0, sizeof(report));
        if (err == LV_OK) err = m1_fx_issue_target(&fx, wt.task, 0x2200u, LV_MODE_RESTRICTED, &target, &diag);
        if (err == LV_OK) err = m1_fx_request(&fx, wt.task, target, 0x2200u, LV_EFFECT_NONE, 0u, &req, &diag);
        if (err == LV_OK) fill_versions(&req, &wt, 1u);
        if (err == LV_OK) err = lvmps_gate_invoke(fx.gate, &req, m1_target_count, &tobs, &report, &diag);
        m1_check(&tc, "wildcard_allow_entry_matches",
                 err == LV_OK && tobs.calls == 1 && tobs.effects == 1,
                 "err=%s calls=%d", lvmps_err_name(err), tobs.calls);
    }
    /* STATE effect without disposal (M1 has no disposal wiring) -> fail closed */
    {
        lv_allow_entry se[1];
        m1_bound_task stask;
        lv_handle target;
        lv_gate_request req;
        lv_ticket ticket;
        uint32_t fbefore = 0u;
        se[0] = m1_allow(LV_EFFECT_STATE, 0x2200u, 0u);
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, se, 1u, 1u, 1u, &stask, &diag);
        if (err == LV_OK) err = m1_fx_issue_target(&fx, stask.task, 0x2200u, LV_MODE_RESTRICTED, &target, &diag);
        if (err == LV_OK) err = m1_fx_request(&fx, stask.task, target, 0x2200u, LV_EFFECT_STATE, 0u, &req, &diag);
        if (err == LV_OK) fill_versions(&req, &stask, 1u);
        (void)lvmps_fault_count(fx.faults, &fbefore);
        lv_err e2 = err == LV_OK ? lvmps_gate_admit(fx.gate, &req, &ticket, &diag) : err;
        m1_check(&tc, "state_effect_without_disposal_fails_closed",
                 e2 == LV_E_NOT_READY && diag.reason == LV_REASON_DISPOSAL_UNAVAILABLE,
                 "err=%s reason=%s", lvmps_err_name(e2), lvmps_reason_name(diag.reason));
    }

    /* --- install/uninstall edge cases ------------------------------------ */
    {
        lv_allow_binding b3;
        uint32_t fbefore = 0u;
        lv_err eu;
        memset(&b3, 0, sizeof(b3));
        err = cs->install(cs->ctx, &bt.task, 0xDEADu, 7u, &b3, &diag);
        m1_check(&tc, "install_unknown_view_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));
        lv_cell_id unknown = {0x9999u, 0x9999u, 1u};
        err = cs->install(cs->ctx, &unknown, v1.view_id, v1.view_version, &b3, &diag);
        m1_check(&tc, "install_unknown_task_rejected", err == LV_E_STALE_HANDLE,
                 "err=%s", lvmps_err_name(err));

        eu = cs->uninstall(cs->ctx, &bt.task, &diag);
        lv_err eg = cs->get_binding(cs->ctx, &bt.task, &got, &diag);
        m1_check(&tc, "uninstall_removes_binding",
                 eu == LV_OK && eg == LV_E_NOT_READY,
                 "uninstall=%s get=%s", lvmps_err_name(eu), lvmps_err_name(eg));
        /* with the binding removed the constraint hook must fail closed */
        {
            m1_target_obs tobs;
            lv_gate_request req;
            lv_finish_report report;
            lv_handle target;
            memset(&tobs, 0, sizeof(tobs));
            memset(&report, 0, sizeof(report));
            lv_err e = m1_fx_issue_target(&fx, bt.task, 0x2200u, LV_MODE_RESTRICTED, &target, &diag);
            if (e == LV_OK) e = m1_fx_request(&fx, bt.task, target, 0x2200u, LV_EFFECT_NONE, 0u, &req, &diag);
            if (e == LV_OK) {
                fill_versions(&req, &bt, 1u);
                (void)lvmps_fault_count(fx.faults, &fbefore);
                e = lvmps_gate_invoke(fx.gate, &req, m1_target_count, &tobs, &report, &diag);
            }
            m1_check(&tc, "missing_view_binding_fails_closed",
                     e == LV_E_UNJUDGED && diag.reason == LV_REASON_MISSING_COVERAGE &&
                     tobs.calls == 0 && tobs.effects == 0,
                     "err=%s reason=%s calls=%d", lvmps_err_name(e),
                     lvmps_reason_name(diag.reason), tobs.calls);
        }
    }

    /* missing version binding (view_epoch = 0) is rejected at set_versions */
    {
        m1_bound_task vt;
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, entries, 2u, 1u, 1u, &vt, &diag);
        if (err == LV_OK) {
            lv_gate_versions gv = {0u, 1u, vt.auth.binding_gen, vt.auth.task_gen, 1u,
                                   vt.auth.auth_version, vt.binding.constraint_version, 0u};
            lv_err e2 = lvmps_gate_set_versions(fx.gate, &vt.task, &gv, &diag);
            m1_check(&tc, "missing_view_epoch_binding_rejected", e2 == LV_E_INTERNAL,
                     "err=%s", lvmps_err_name(e2));
        } else {
            m1_check(&tc, "missing_view_epoch_binding_rejected", 0, "setup err=%s",
                     lvmps_err_name(err));
        }
    }

    return m1_finish(&tc);
}
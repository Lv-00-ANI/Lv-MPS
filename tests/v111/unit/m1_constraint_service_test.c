/* M1.C constraint unit test: real wrapper loaded through the kernel plugin
 * loader; compiled allow view validation/canonical hashing/identity, task
 * install/epoch/versioning, fast CHECK hook semantics (allow/deny/empty/missing
 * key/max_units/wildcards), reinstall version reconciliation, uninstall and
 * stats. Public ABI only (via util header).
 */
#include "m1_constraint_test_util.h"

static int expect_allow(m1cu_result *r, m1cu_env *e, const char *name,
                        lv_cell_id task, uint32_t tag, uint32_t effect,
                        uint32_t units, uint64_t epoch, uint64_t cver) {
    lv_handle target;
    lv_gate_request req;
    m1cu_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err = m1cu_issue(e, task, tag, &target);
    if (err == LV_OK) {
        err = m1cu_request(e, task, target, tag, effect, units, &req);
    }
    if (err == LV_OK) {
        m1cu_fill_versions(&req, epoch, cver);
        err = m1cu_invoke(e, &req, &obs, &report, &diag);
    }
    int ok = err == LV_OK && obs.calls == 1 && obs.effects == 1 &&
             report.outcome == (uint32_t)LV_FINISH_PERFORMED;
    m1cu_check(r, name, ok, "err=%s calls=%d effects=%d outcome=%u",
               lvmps_err_name(err), obs.calls, obs.effects, report.outcome);
    return ok;
}

static int expect_reject(m1cu_result *r, m1cu_env *e, const char *name,
                         lv_cell_id task, uint32_t tag, uint32_t effect,
                         uint32_t units, uint64_t epoch, uint64_t cver,
                         lv_err xerr, lv_reason xreason) {
    lv_handle target;
    lv_gate_request req;
    m1cu_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    uint32_t f0 = m1cu_fault_count(e);
    lv_err err = m1cu_issue(e, task, tag, &target);
    if (err == LV_OK) {
        err = m1cu_request(e, task, target, tag, effect, units, &req);
    }
    if (err == LV_OK) {
        m1cu_fill_versions(&req, epoch, cver);
        err = m1cu_invoke(e, &req, &obs, &report, &diag);
    }
    uint32_t f1 = m1cu_fault_count(e);
    int ok = err == xerr && diag.reason == xreason && obs.calls == 0 &&
             obs.effects == 0 && f1 == f0 + 1u &&
             report.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED;
    m1cu_check(r, name, ok,
               "err=%s(want %s) reason=%s(want %s) calls=%d effects=%d "
               "faults=%u->%u outcome=%u",
               lvmps_err_name(err), lvmps_err_name(xerr),
               lvmps_reason_name(diag.reason), lvmps_reason_name(xreason),
               obs.calls, obs.effects, f0, f1, report.outcome);
    return ok;
}

int main(void) {
    m1cu_result r;
    m1cu_env e;
    lv_err err;
    memset(&r, 0, sizeof(r));

    err = m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 512u);
    m1cu_check(&r, "wrapper_load_and_ops_resolve",
               err == LV_OK && e.ops != NULL && e.rec.state == LV_PLUGIN_ACTIVE &&
                   e.rec.plugin_version == M1CU_PLUGIN_VERSION &&
                   strcmp(e.rec.plugin_id, M1CU_PLUGIN_ID) == 0 &&
                   e.ops->api_version == LVMPS_CONSTRAINT_API_VERSION &&
                   e.ops->struct_size == (uint32_t)sizeof(lv_constraint_ops) &&
                   e.ops->compile != NULL && e.ops->install != NULL &&
                   e.ops->get_binding != NULL && e.ops->uninstall != NULL &&
                   e.ops->stats != NULL,
               "err=%s detail=%s state=%u", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?", e.rec.state);
    if (err != LV_OK) {
        return m1cu_finish(&r, "constraint_service_test");
    }

    /* --- compile request validation --------------------------------------- */
    {
        lv_allow_entry one = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3200u, 0u);
        lv_allow_entry badent;
        lv_allow_view_spec spec;
        lv_allow_view_info out;
        lv_err e1, e2, e3, e4, e5, e6, e7, e8, e9, e10, e11, e12, e13;

        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
        spec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
        spec.entry_count = 1u;
        spec.entry_size = (uint32_t)sizeof(lv_allow_entry);
        spec.entries = &one;
        memset(&out, 0, sizeof(out));
        spec.view_format = 99u;
        e1 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        spec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
        spec.entry_format = 99u;
        e2 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        spec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
        spec.entry_size = 4u;
        e3 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        spec.entry_size = (uint32_t)sizeof(lv_allow_entry);
        spec.entry_count = LVMPS_ALLOW_VIEW_MAX_ENTRIES + 1u;
        e4 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        spec.entry_count = 1u;
        spec.flags = 1u;
        e5 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        spec.flags = 0u;
        spec.reserved = 1u;
        e6 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        spec.reserved = 0u;
        spec.reserved2 = 1u;
        e7 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        spec.reserved2 = 0u;
        spec.struct_size = 8u;
        e8 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.entries = NULL;
        e9 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        spec.entries = &one;
        badent = one;
        badent.flags = 2u;
        spec.entries = &badent;
        e10 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        badent = one;
        badent.reserved = 1u;
        e11 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        badent = one;
        badent.effect_kind = 7u;
        e12 = e.ops->compile(e.ops->ctx, &spec, &out, &e.diag);
        e13 = e.ops->compile(e.ops->ctx, NULL, &out, &e.diag);
        m1cu_check(&r, "compile_invalid_inputs_rejected",
                   e1 == LV_E_TYPE_MISMATCH && e2 == LV_E_TYPE_MISMATCH &&
                       e3 == LV_E_TYPE_MISMATCH && e4 == LV_E_INTERNAL &&
                       e5 == LV_E_INTERNAL && e6 == LV_E_INTERNAL &&
                       e7 == LV_E_INTERNAL && e8 == LV_E_INTERNAL &&
                       e9 == LV_E_INTERNAL && e10 == LV_E_INTERNAL &&
                       e11 == LV_E_INTERNAL && e12 == LV_E_INTERNAL &&
                       e13 == LV_E_INTERNAL,
                   "fmt=%s/%s/%s count=%s flags=%s res=%s res2=%s size=%s "
                   "null=%s eflags=%s eres=%s eeff=%s outnull=%s",
                   lvmps_err_name(e1), lvmps_err_name(e2), lvmps_err_name(e3),
                   lvmps_err_name(e4), lvmps_err_name(e5), lvmps_err_name(e6),
                   lvmps_err_name(e7), lvmps_err_name(e8), lvmps_err_name(e9),
                   lvmps_err_name(e10), lvmps_err_name(e11),
                   lvmps_err_name(e12), lvmps_err_name(e13));
        {
            lv_constraint_stats st;
            memset(&st, 0, sizeof(st));
            st.struct_size = (uint32_t)sizeof(st);
            lv_err serr = e.ops->stats(e.ops->ctx, &st, &e.diag);
            m1cu_check(&r, "failed_compiles_not_published",
                       serr == LV_OK && st.views_compiled == 0u &&
                           st.installed_views == 0u,
                       "err=%s compiled=%llu installed=%u",
                       lvmps_err_name(serr),
                       (unsigned long long)st.views_compiled,
                       st.installed_views);
        }
    }

    /* --- compile: identity, canonical hash, monotonic version ------------- */
    lv_allow_entry entries[2];
    lv_allow_entry entries_rev[2];
    lv_allow_entry entries_changed[2];
    lv_allow_view_info v1, v2, v3, v4, vempty, vother, vdeny, vstate, vany, v2b;
    entries[0] = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3200u, 2u);
    entries[1] = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0u, 0u);
    entries_rev[0] = entries[1];
    entries_rev[1] = entries[0];
    entries_changed[0] = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3200u, 3u);
    entries_changed[1] = entries[1];
    err = m1cu_compile(&e, entries, 2u, &v1);
    lv_err c2 = m1cu_compile(&e, entries, 2u, &v2);
    lv_err c3 = m1cu_compile(&e, entries_changed, 2u, &v3);
    lv_err c4 = m1cu_compile(&e, entries_rev, 2u, &v4);
    lv_err c5 = m1cu_compile(&e, NULL, 0u, &vempty);
    m1cu_check(&r, "compile_identity_and_canonical_hash",
               err == LV_OK && c2 == LV_OK && c3 == LV_OK && c4 == LV_OK &&
                   c5 == LV_OK && v1.view_id != 0u && v1.view_version != 0u &&
                   v1.content_hash != 0u && v1.entry_count == 2u &&
                   v1.view_format == LVMPS_ALLOW_VIEW_FORMAT_M1 &&
                   v1.entry_format == LVMPS_ALLOW_ENTRY_FORMAT_M1 &&
                   v2.content_hash == v1.content_hash &&
                   v2.view_id != v1.view_id && v2.view_version > v1.view_version &&
                   v3.content_hash != v1.content_hash &&
                   v3.view_version > v2.view_version &&
                   v4.content_hash == v1.content_hash &&
                   v4.view_version > v3.view_version &&
                   vempty.entry_count == 0u && vempty.content_hash != 0u,
               "errs=%s/%s/%s/%s/%s ids=%llu/%llu ver=%llu/%llu/%llu/%llu "
               "hashes=%llx/%llx/%llx/%llx",
               lvmps_err_name(err), lvmps_err_name(c2), lvmps_err_name(c3),
               lvmps_err_name(c4), lvmps_err_name(c5),
               (unsigned long long)v1.view_id, (unsigned long long)v2.view_id,
               (unsigned long long)v1.view_version,
               (unsigned long long)v2.view_version,
               (unsigned long long)v3.view_version,
               (unsigned long long)v4.view_version,
               (unsigned long long)v1.content_hash,
               (unsigned long long)v2.content_hash,
               (unsigned long long)v3.content_hash,
               (unsigned long long)v4.content_hash);

    /* --- tasks and install validation ------------------------------------- */
    lv_cell_id task_a, task_b, task_c, task_d, task_e;
    lv_allow_binding ba, bb, bc, bd, be, got, tmp;
    memset(&ba, 0, sizeof(ba));
    memset(&bb, 0, sizeof(bb));
    memset(&bc, 0, sizeof(bc));
    memset(&bd, 0, sizeof(bd));
    memset(&be, 0, sizeof(be));
    memset(&got, 0, sizeof(got));
    err = m1cu_make_task(&e, 16u, 4u, &task_a);
    lv_err t2 = m1cu_make_task(&e, 16u, 4u, &task_b);
    lv_err t3 = m1cu_make_task(&e, 16u, 4u, &task_c);
    lv_err t4 = m1cu_make_task(&e, 16u, 4u, &task_d);
    lv_err t5 = m1cu_make_task(&e, 16u, 4u, &task_e);
    m1cu_check(&r, "tasks_created",
               err == LV_OK && t2 == LV_OK && t3 == LV_OK && t4 == LV_OK &&
                   t5 == LV_OK,
               "errs=%s/%s/%s/%s/%s", lvmps_err_name(err), lvmps_err_name(t2),
               lvmps_err_name(t3), lvmps_err_name(t4), lvmps_err_name(t5));
    err = m1cu_install(&e, task_a, &v1, &tmp);
    lv_cell_id unknown = {UINT64_C(0x9999), UINT64_C(0x9999), 1u};
    lv_err iv = e.ops->install(e.ops->ctx, &task_a, UINT64_C(0xDEAD), 7u, &tmp,
                               &e.diag);
    lv_err iu = e.ops->install(e.ops->ctx, &unknown, v1.view_id,
                               v1.view_version, &tmp, &e.diag);
    m1cu_check(&r, "install_unknown_view_and_task_rejected",
               err == LV_OK && iv == LV_E_OUT_OF_SCOPE &&
                   iu == LV_E_STALE_HANDLE,
               "valid=%s view=%s task=%s", lvmps_err_name(err),
               lvmps_err_name(iv), lvmps_err_name(iu));
    err = m1cu_install(&e, task_a, &v1, &ba);
    m1cu_check(&r, "install_assigns_epoch_and_versions",
               err == LV_OK && ba.view_epoch != 0u &&
                   ba.view_id == v1.view_id &&
                   ba.view_version == v1.view_version &&
                   ba.constraint_version == v1.view_version &&
                   ba.content_hash == v1.content_hash &&
                   ba.view_format == LVMPS_ALLOW_VIEW_FORMAT_M1 &&
                   ba.entry_format == LVMPS_ALLOW_ENTRY_FORMAT_M1 &&
                   m1cu_cell_eq(ba.task, task_a),
               "err=%s epoch=%llu cver=%llu", lvmps_err_name(err),
               (unsigned long long)ba.view_epoch,
               (unsigned long long)ba.constraint_version);
    err = e.ops->get_binding(e.ops->ctx, &task_a, &got, &e.diag);
    m1cu_check(&r, "get_binding_matches_installed",
               err == LV_OK && got.view_id == ba.view_id &&
                   got.view_version == ba.view_version &&
                   got.view_epoch == ba.view_epoch &&
                   got.constraint_version == ba.constraint_version &&
                   got.content_hash == ba.content_hash,
               "err=%s", lvmps_err_name(err));
    err = m1cu_install(&e, task_a, &v1, &ba);
    m1cu_check(&r, "reinstall_same_view_advances_epoch",
               err == LV_OK && ba.view_epoch > 1u,
               "err=%s epoch=%llu", lvmps_err_name(err),
               (unsigned long long)ba.view_epoch);
    err = m1cu_set_versions(&e, task_a, ba.view_epoch, ba.constraint_version);
    m1cu_check(&r, "gate_versions_set_for_task_a", err == LV_OK, "err=%s",
               lvmps_err_name(err));

    /* --- hook decisions ---------------------------------------------------- */
    expect_allow(&r, &e, "allow_within_max_units", task_a, 0x3200u,
                 (uint32_t)LV_EFFECT_NONE, 2u, ba.view_epoch,
                 ba.constraint_version);
    expect_allow(&r, &e, "allow_zero_units", task_a, 0x3200u,
                 (uint32_t)LV_EFFECT_NONE, 0u, ba.view_epoch,
                 ba.constraint_version);
    expect_reject(&r, &e, "over_max_units_rejected", task_a, 0x3200u,
                  (uint32_t)LV_EFFECT_NONE, 3u, ba.view_epoch,
                  ba.constraint_version, LV_E_OUT_OF_SCOPE,
                  LV_REASON_OUT_OF_SCOPE);
    expect_allow(&r, &e, "wildcard_target_type_matches", task_a, 0x3299u,
                 (uint32_t)LV_EFFECT_NONE, 1u, ba.view_epoch,
                 ba.constraint_version);

    /* explicit empty allow set -> PROBLEM/OUT_OF_SCOPE */
    err = m1cu_install(&e, task_b, &vempty, &bb);
    if (err == LV_OK) {
        err = m1cu_set_versions(&e, task_b, bb.view_epoch, bb.constraint_version);
    }
    expect_reject(&r, &e, "explicit_empty_allow_set_rejected", task_b, 0x3200u,
                  (uint32_t)LV_EFFECT_NONE, 0u, bb.view_epoch,
                  bb.constraint_version, LV_E_OUT_OF_SCOPE,
                  LV_REASON_OUT_OF_SCOPE);

    /* missing key on non-empty allow set -> UNDECIDABLE/MISSING_COVERAGE */
    {
        lv_allow_entry other = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3298u, 0u);
        err = m1cu_compile(&e, &other, 1u, &vother);
        if (err == LV_OK) {
            err = m1cu_install(&e, task_b, &vother, &bb);
        }
        if (err == LV_OK) {
            err = m1cu_set_versions(&e, task_b, bb.view_epoch,
                                    bb.constraint_version);
        }
        expect_reject(&r, &e, "missing_key_rejected_undecidable", task_b,
                      0x3200u, (uint32_t)LV_EFFECT_NONE, 0u, bb.view_epoch,
                      bb.constraint_version, LV_E_UNJUDGED,
                      LV_REASON_MISSING_COVERAGE);
        expect_allow(&r, &e, "matching_key_after_missing_allowed", task_b,
                     0x3298u, (uint32_t)LV_EFFECT_NONE, 0u, bb.view_epoch,
                     bb.constraint_version);
    }

    /* DENY entry wins over ALLOW for the same key */
    {
        lv_allow_entry dv[2];
        dv[0] = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3200u, 0u);
        dv[1] = m1cu_deny((uint32_t)LV_EFFECT_NONE, 0x3200u, 0u);
        err = m1cu_compile(&e, dv, 2u, &vdeny);
        if (err == LV_OK) {
            err = m1cu_install(&e, task_c, &vdeny, &bc);
        }
        if (err == LV_OK) {
            err = m1cu_set_versions(&e, task_c, bc.view_epoch,
                                    bc.constraint_version);
        }
        expect_reject(&r, &e, "deny_entry_wins_rejected", task_c, 0x3200u,
                      (uint32_t)LV_EFFECT_NONE, 0u, bc.view_epoch,
                      bc.constraint_version, LV_E_OUT_OF_SCOPE,
                      LV_REASON_OUT_OF_SCOPE);
    }

    /* effect kind is part of the key: STATE-only allow does not cover NONE */
    {
        lv_allow_entry st[1];
        st[0] = m1cu_allow((uint32_t)LV_EFFECT_STATE, 0x3200u, 0u);
        err = m1cu_compile(&e, st, 1u, &vstate);
        if (err == LV_OK) {
            err = m1cu_install(&e, task_d, &vstate, &bd);
        }
        if (err == LV_OK) {
            err = m1cu_set_versions(&e, task_d, bd.view_epoch,
                                    bd.constraint_version);
        }
        expect_reject(&r, &e, "effect_kind_key_mismatch_missing_coverage",
                      task_d, 0x3200u, (uint32_t)LV_EFFECT_NONE, 0u,
                      bd.view_epoch, bd.constraint_version, LV_E_UNJUDGED,
                      LV_REASON_MISSING_COVERAGE);
    }

    /* wildcard effect/target entry covers any key */
    {
        lv_allow_entry wa[1];
        wa[0] = m1cu_allow(LVMPS_ALLOW_ANY, 0u, 0u);
        err = m1cu_compile(&e, wa, 1u, &vany);
        if (err == LV_OK) {
            err = m1cu_install(&e, task_e, &vany, &be);
        }
        if (err == LV_OK) {
            err = m1cu_set_versions(&e, task_e, be.view_epoch,
                                    be.constraint_version);
        }
        expect_allow(&r, &e, "allow_any_wildcard_matches", task_e, 0x3200u,
                     (uint32_t)LV_EFFECT_NONE, 0u, be.view_epoch,
                     be.constraint_version);
    }

    /* --- reinstall changes epoch; old tuples are rejected ----------------- */
    {
        lv_allow_entry tight[1];
        tight[0] = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3200u, 1u);
        err = m1cu_compile(&e, tight, 1u, &v2b);
        if (err == LV_OK) {
            err = m1cu_install(&e, task_a, &v2b, &tmp);
        }
        m1cu_check(&r, "reinstall_tighter_view_advances_epoch",
                   err == LV_OK && tmp.view_epoch > ba.view_epoch &&
                       tmp.constraint_version == v2b.view_version,
                   "err=%s epoch=%llu->%llu", lvmps_err_name(err),
                   (unsigned long long)ba.view_epoch,
                   (unsigned long long)tmp.view_epoch);
        /* Gate tuple still carries the old epoch: gate pre-check passes, the
         * CHECK hook observes the binding changed -> UNDECIDABLE/VERSION. */
        expect_reject(&r, &e, "old_epoch_hook_version_mismatch", task_a,
                      0x3200u, (uint32_t)LV_EFFECT_NONE, 0u, ba.view_epoch,
                      ba.constraint_version, LV_E_UNJUDGED,
                      LV_REASON_VERSION_MISMATCH);
        /* Gate tuple updated to the installed view: stale request rejects at
         * the gate commit/pre-check boundary with E_CONSTRAINT_CHANGED. */
        err = m1cu_set_versions(&e, task_a, tmp.view_epoch,
                                tmp.constraint_version);
        expect_reject(&r, &e, "old_epoch_gate_constraint_changed", task_a,
                      0x3200u, (uint32_t)LV_EFFECT_NONE, 0u, ba.view_epoch,
                      ba.constraint_version, LV_E_CONSTRAINT_CHANGED,
                      LV_REASON_VERSION_MISMATCH);
        expect_allow(&r, &e, "new_epoch_within_tight_limit", task_a, 0x3200u,
                     (uint32_t)LV_EFFECT_NONE, 1u, tmp.view_epoch,
                     tmp.constraint_version);
        expect_reject(&r, &e, "new_epoch_over_tight_limit", task_a, 0x3200u,
                      (uint32_t)LV_EFFECT_NONE, 2u, tmp.view_epoch,
                      tmp.constraint_version, LV_E_OUT_OF_SCOPE,
                      LV_REASON_OUT_OF_SCOPE);
        ba = tmp;
    }

    /* --- uninstall removes binding; reinstall works ------------------------ */
    {
        err = e.ops->uninstall(e.ops->ctx, &task_a, &e.diag);
        lv_err g1 = e.ops->get_binding(e.ops->ctx, &task_a, &got, &e.diag);
        lv_err u2 = e.ops->uninstall(e.ops->ctx, &task_a, &e.diag);
        m1cu_check(&r, "uninstall_removes_binding",
                   err == LV_OK && g1 == LV_E_NOT_READY &&
                       u2 == LV_E_NOT_READY,
                   "uninstall=%s get=%s again=%s", lvmps_err_name(err),
                   lvmps_err_name(g1), lvmps_err_name(u2));
        /* Gate tuple still matches the request, so the hook must reject the
         * missing binding with MISSING_COVERAGE. */
        expect_reject(&r, &e, "uninstalled_task_fails_closed", task_a,
                      0x3200u, (uint32_t)LV_EFFECT_NONE, 0u, ba.view_epoch,
                      ba.constraint_version, LV_E_UNJUDGED,
                      LV_REASON_MISSING_COVERAGE);
        err = m1cu_install(&e, task_a, &v1, &ba);
        if (err == LV_OK) {
            err = m1cu_set_versions(&e, task_a, ba.view_epoch,
                                    ba.constraint_version);
        }
        if (err == LV_OK) {
            expect_allow(&r, &e, "reinstalled_allow_view_allowed", task_a,
                         0x3200u, (uint32_t)LV_EFFECT_NONE, 2u, ba.view_epoch,
                         ba.constraint_version);
        } else {
            m1cu_check(&r, "reinstalled_allow_view_allowed", 0,
                       "reinstall err=%s", lvmps_err_name(err));
        }
    }

    /* --- stats exact for the sequence ------------------------------------- */
    {
        lv_constraint_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m1cu_check(&r, "constraint_stats_exact",
                   err == LV_OK && st.views_compiled == 10u &&
                       st.installed_views == 5u && st.checks == 15u &&
                       st.allowed == 7u && st.denied == 4u &&
                       st.undecidable == 4u,
                   "err=%s compiled=%llu installed=%u checks=%llu allowed=%llu "
                   "denied=%llu und=%llu",
                   lvmps_err_name(err),
                   (unsigned long long)st.views_compiled, st.installed_views,
                   (unsigned long long)st.checks,
                   (unsigned long long)st.allowed,
                   (unsigned long long)st.denied,
                   (unsigned long long)st.undecidable);
    }

    err = m1cu_stop(&e);
    m1cu_check(&r, "stop_clean", err == LV_OK, "err=%s", lvmps_err_name(err));
    return m1cu_finish(&r, "constraint_service_test");
}

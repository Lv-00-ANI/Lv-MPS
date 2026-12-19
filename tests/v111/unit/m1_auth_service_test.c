/* M1.C kernel_auth unit test: real wrapper loaded through the kernel plugin
 * loader, explicit KERNEL_DEFAULT bindings, fast AUTH hook fail-closed
 * semantics, monotonic auth_version, missing-vs-explicit distinction, task
 * isolation, stats and fini fail-closed. Public ABI only (via util header).
 */
#include "m1_auth_test_util.h"

static int reject_missing(m1au_result *r, m1au_env *e, const char *name,
                          lv_cell_id actor, uint32_t tag, uint64_t epoch,
                          uint64_t sgen, uint64_t bgen, uint64_t tgen,
                          uint64_t authver) {
    lv_handle target;
    lv_gate_request req;
    m1au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    uint32_t f0 = m1au_fault_count(e);
    lv_err err = m1au_issue(e, actor, tag, &target);
    if (err == LV_OK) {
        err = m1au_request(e, actor, target, tag, (uint32_t)LV_EFFECT_NONE, 0u,
                           &req);
    }
    if (err == LV_OK) {
        m1au_fill_versions(&req, epoch, sgen, bgen, tgen, authver);
        err = m1au_invoke(e, &req, &obs, &report, &diag);
    }
    uint32_t f1 = m1au_fault_count(e);
    int ok = err == LV_E_UNJUDGED && diag.reason == LV_REASON_AUTH_MISSING &&
             obs.calls == 0 && obs.effects == 0 && f1 == f0 + 1u &&
             report.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED;
    m1au_check(r, name, ok,
               "err=%s reason=%s calls=%d effects=%d faults=%u->%u outcome=%u",
               lvmps_err_name(err), lvmps_reason_name(diag.reason), obs.calls,
               obs.effects, f0, f1, report.outcome);
    return ok;
}

static int allow_once(m1au_result *r, m1au_env *e, const char *name,
                      lv_cell_id actor, uint32_t tag, uint64_t epoch,
                      uint64_t sgen, uint64_t bgen, uint64_t tgen,
                      uint64_t authver) {
    lv_handle target;
    lv_gate_request req;
    m1au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err = m1au_issue(e, actor, tag, &target);
    if (err == LV_OK) {
        err = m1au_request(e, actor, target, tag, (uint32_t)LV_EFFECT_NONE, 0u,
                           &req);
    }
    if (err == LV_OK) {
        m1au_fill_versions(&req, epoch, sgen, bgen, tgen, authver);
        err = m1au_invoke(e, &req, &obs, &report, &diag);
    }
    int ok = err == LV_OK && obs.calls == 1 && obs.effects == 1 &&
             report.outcome == (uint32_t)LV_FINISH_PERFORMED;
    m1au_check(r, name, ok, "err=%s calls=%d effects=%d outcome=%u",
               lvmps_err_name(err), obs.calls, obs.effects, report.outcome);
    return ok;
}

int main(void) {
    m1au_result r;
    m1au_env e;
    lv_err err;
    lv_cell_id task_a, task_b, task_root, task_c;
    lv_auth_binding_record ba, bb, got, out;
    memset(&r, 0, sizeof(r));
    memset(&ba, 0, sizeof(ba));
    memset(&bb, 0, sizeof(bb));
    memset(&got, 0, sizeof(got));

    err = m1au_start(&e, LV_GATE_REQUIRE_AUTH, 256u);
    m1au_check(&r, "wrapper_load_and_ops_resolve",
               err == LV_OK && e.ops != NULL && e.rec.state == LV_PLUGIN_ACTIVE &&
                   e.rec.plugin_version == M1AU_PLUGIN_VERSION &&
                   strcmp(e.rec.plugin_id, M1AU_PLUGIN_ID) == 0 &&
                   e.ops->api_version == LVMPS_KERNEL_AUTH_API_VERSION &&
                   e.ops->struct_size == (uint32_t)sizeof(lv_kernel_auth_ops) &&
                   e.ops->bind != NULL && e.ops->get_binding != NULL &&
                   e.ops->unbind != NULL && e.ops->stats != NULL,
               "err=%s detail=%s state=%u", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?",
               e.rec.state);
    if (err != LV_OK) {
        return m1au_finish(&r, "auth_service_test");
    }

    err = m1au_make_task(&e, 16u, 4u, &task_a);
    lv_err err2 = m1au_make_task(&e, 16u, 4u, &task_b);
    lv_err err3 = m1au_make_task(&e, 16u, 4u, &task_root);
    lv_err err4 = m1au_make_task(&e, 16u, 4u, &task_c);
    m1au_check(&r, "restricted_tasks_created",
               err == LV_OK && err2 == LV_OK && err3 == LV_OK && err4 == LV_OK,
               "errs=%s/%s/%s/%s", lvmps_err_name(err), lvmps_err_name(err2),
               lvmps_err_name(err3), lvmps_err_name(err4));

    /* --- missing binding (no explicit kernel default) fails closed -------- */
    err = m1au_set_versions(&e, task_a, 1u, 1u, 1u, 1u, 0u);
    m1au_check(&r, "set_versions_missing_auth_accepted", err == LV_OK,
               "err=%s", lvmps_err_name(err));
    reject_missing(&r, &e, "missing_binding_rejected", task_a, 0x3100u, 1u, 1u,
                   1u, 1u, 0u);
    err = e.ops->get_binding(e.ops->ctx, &task_a, &got, &e.diag);
    m1au_check(&r, "missing_binding_get_binding_not_ready",
               err == LV_E_NOT_READY, "err=%s", lvmps_err_name(err));
    {
        lv_kernel_auth_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m1au_check(&r, "stats_after_missing",
                   err == LV_OK && st.bindings == 0u && st.binds == 0u &&
                       st.allows == 0u && st.denies == 0u &&
                       st.undecidable == 1u,
                   "err=%s bindings=%u binds=%llu allows=%llu und=%llu",
                   lvmps_err_name(err), st.bindings,
                   (unsigned long long)st.binds,
                   (unsigned long long)st.allows,
                   (unsigned long long)st.undecidable);
    }

    /* --- bind input validation (no side effects) -------------------------- */
    {
        lv_auth_binding_record bad;
        lv_err b1, b2, b3, b4, b5, b6, b7, b8, b9, b10;
        memset(&bad, 0, sizeof(bad));
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.kind = (uint32_t)LV_AUTH_BINDING_USER_PLUGIN;
        bad.task = task_a;
        bad.policy_version = 1u;
        bad.binding_gen = 1u;
        bad.task_gen = 1u;
        b1 = e.ops->bind(e.ops->ctx, &bad, &out, &e.diag);
        bad.kind = (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT;
        bad.policy_version = 0u;
        b2 = e.ops->bind(e.ops->ctx, &bad, &out, &e.diag);
        bad.policy_version = 1u;
        bad.binding_gen = 0u;
        b3 = e.ops->bind(e.ops->ctx, &bad, &out, &e.diag);
        bad.binding_gen = 1u;
        bad.task_gen = 0u;
        b4 = e.ops->bind(e.ops->ctx, &bad, &out, &e.diag);
        bad.task_gen = 1u;
        bad.struct_size = 8u;
        b5 = e.ops->bind(e.ops->ctx, &bad, &out, &e.diag);
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.flags = 1u;
        b6 = e.ops->bind(e.ops->ctx, &bad, &out, &e.diag);
        bad.flags = 0u;
        bad.reserved = 1u;
        b7 = e.ops->bind(e.ops->ctx, &bad, &out, &e.diag);
        bad.reserved = 0u;
        bad.reserved2 = 1u;
        b8 = e.ops->bind(e.ops->ctx, &bad, &out, &e.diag);
        bad.reserved2 = 0u;
        bad.task = (lv_cell_id){0u, 0u, 0u};
        b9 = e.ops->bind(e.ops->ctx, &bad, &out, &e.diag);
        bad.task = (lv_cell_id){UINT64_C(0x7777), UINT64_C(0x7777), 1u};
        b10 = e.ops->bind(e.ops->ctx, &bad, &out, &e.diag);
        m1au_check(&r, "bind_invalid_inputs_rejected",
                   b1 == LV_E_OUT_OF_SCOPE && b2 == LV_E_INTERNAL &&
                       b3 == LV_E_INTERNAL && b4 == LV_E_INTERNAL &&
                       b5 == LV_E_INTERNAL && b6 == LV_E_INTERNAL &&
                       b7 == LV_E_INTERNAL && b8 == LV_E_INTERNAL &&
                       b9 == LV_E_INTERNAL && b10 == LV_E_STALE_HANDLE,
                   "user=%s pol0=%s bg0=%s tg0=%s size=%s flags=%s r0=%s r1=%s "
                   "id0=%s unk=%s",
                   lvmps_err_name(b1), lvmps_err_name(b2), lvmps_err_name(b3),
                   lvmps_err_name(b4), lvmps_err_name(b5), lvmps_err_name(b6),
                   lvmps_err_name(b7), lvmps_err_name(b8), lvmps_err_name(b9),
                   lvmps_err_name(b10));
        err = e.ops->get_binding(e.ops->ctx, &task_a, &got, &e.diag);
        m1au_check(&r, "bind_invalid_no_side_effect", err == LV_E_NOT_READY,
                   "err=%s", lvmps_err_name(err));
    }

    /* --- explicit KERNEL_DEFAULT binding and allowed execution ------------ */
    err = m1au_bind(&e, task_a, 7u, 3u, 5u, &ba);
    m1au_check(&r, "explicit_kernel_default_bind",
               err == LV_OK && ba.kind == (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT &&
                   ba.flags == 0u && ba.auth_version == 1u &&
                   ba.policy_version == 7u && ba.binding_gen == 3u &&
                   ba.task_gen == 5u,
               "err=%s kind=%u authv=%llu pol=%llu", lvmps_err_name(err),
               ba.kind, (unsigned long long)ba.auth_version,
               (unsigned long long)ba.policy_version);
    err = e.ops->get_binding(e.ops->ctx, &task_a, &got, &e.diag);
    m1au_check(&r, "get_binding_matches_explicit_default",
               err == LV_OK && got.kind == ba.kind &&
                   got.auth_version == ba.auth_version &&
                   got.policy_version == 7u && got.binding_gen == 3u &&
                   got.task_gen == 5u && m1au_cell_eq(got.task, task_a),
               "err=%s authv=%llu", lvmps_err_name(err),
               (unsigned long long)got.auth_version);
    err = m1au_set_versions(&e, task_a, 1u, 2u, 3u, 5u, ba.auth_version);
    m1au_check(&r, "gate_versions_set", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    allow_once(&r, &e, "bound_task_allowed_executes_once", task_a, 0x3100u, 1u,
               2u, 3u, 5u, ba.auth_version);

    /* --- stale version tuples fail closed ---------------------------------
     * The gate tuple is set to the stale tuple so the gate pre-check passes and
     * the AUTH hook itself must reject the mismatching binding. */
    err = m1au_set_versions(&e, task_a, 1u, 2u, 3u, 5u, ba.auth_version + 1u);
    lv_err e1 = m1au_set_versions(&e, task_a, 1u, 2u, 4u, 5u, ba.auth_version);
    lv_err e2 = m1au_set_versions(&e, task_a, 1u, 2u, 3u, 6u, ba.auth_version);
    m1au_check(&r, "stale_gate_tuples_installed",
               err == LV_OK && e1 == LV_OK && e2 == LV_OK,
               "errs=%s/%s/%s", lvmps_err_name(err), lvmps_err_name(e1),
               lvmps_err_name(e2));
    err = m1au_set_versions(&e, task_a, 1u, 2u, 3u, 5u, ba.auth_version + 1u);
    reject_missing(&r, &e, "stale_auth_version_rejected", task_a, 0x3100u, 1u,
                   2u, 3u, 5u, ba.auth_version + 1u);
    err = m1au_set_versions(&e, task_a, 1u, 2u, 4u, 5u, ba.auth_version);
    reject_missing(&r, &e, "stale_binding_gen_rejected", task_a, 0x3100u, 1u, 2u,
                   4u, 5u, ba.auth_version);
    err = m1au_set_versions(&e, task_a, 1u, 2u, 3u, 6u, ba.auth_version);
    reject_missing(&r, &e, "stale_task_gen_rejected", task_a, 0x3100u, 1u, 2u, 3u,
                   6u, ba.auth_version);

    /* --- rebind: auth_version advances monotonically, old tuple stale ----- */
    err = m1au_bind(&e, task_a, 8u, 6u, 9u, &out);
    m1au_check(&r, "rebind_advances_auth_version",
               err == LV_OK && out.auth_version > ba.auth_version &&
                   out.policy_version == 8u && out.binding_gen == 6u &&
                   out.task_gen == 9u,
               "err=%s authv=%llu->%llu", lvmps_err_name(err),
               (unsigned long long)ba.auth_version,
               (unsigned long long)out.auth_version);
    err = e.ops->get_binding(e.ops->ctx, &task_a, &got, &e.diag);
    m1au_check(&r, "get_binding_after_rebind",
               err == LV_OK && got.auth_version == out.auth_version &&
                   got.policy_version == 8u && got.binding_gen == 6u &&
                   got.task_gen == 9u,
               "err=%s", lvmps_err_name(err));
    err = m1au_set_versions(&e, task_a, 1u, 2u, 3u, 5u, ba.auth_version);
    reject_missing(&r, &e, "rebind_old_auth_version_rejected", task_a, 0x3100u,
                   1u, 2u, 3u, 5u, ba.auth_version);
    err = m1au_set_versions(&e, task_a, 1u, 2u, 6u, 9u, out.auth_version);
    if (err == LV_OK) {
        allow_once(&r, &e, "rebound_task_allowed", task_a, 0x3100u, 1u, 2u, 6u,
                   9u, out.auth_version);
    } else {
        m1au_check(&r, "rebound_task_allowed", 0, "set_versions err=%s",
                   lvmps_err_name(err));
    }

    /* --- unbind removes binding; repeated unbind not-ready ---------------- */
    err = e.ops->unbind(e.ops->ctx, &task_a, &e.diag);
    lv_err eg = e.ops->get_binding(e.ops->ctx, &task_a, &got, &e.diag);
    lv_err eu2 = e.ops->unbind(e.ops->ctx, &task_a, &e.diag);
    m1au_check(&r, "unbind_removes_binding",
               err == LV_OK && eg == LV_E_NOT_READY && eu2 == LV_E_NOT_READY,
               "unbind=%s get=%s again=%s", lvmps_err_name(err),
               lvmps_err_name(eg), lvmps_err_name(eu2));
    err = m1au_set_versions(&e, task_a, 1u, 1u, 1u, 1u, 0u);
    reject_missing(&r, &e, "unbound_task_fails_closed", task_a, 0x3100u, 1u, 1u,
                   1u, 1u, 0u);

    /* --- task isolation and no implicit privilege ------------------------- */
    err = m1au_bind(&e, task_b, 9u, 2u, 2u, &bb);
    m1au_check(&r, "bind_second_task", err == LV_OK && bb.auth_version != 0u,
               "err=%s", lvmps_err_name(err));
    err = m1au_set_versions(&e, task_b, 1u, 1u, 2u, 2u, bb.auth_version);
    if (err == LV_OK) {
        allow_once(&r, &e, "second_task_allowed_independently", task_b, 0x3100u,
                   1u, 1u, 2u, 2u, bb.auth_version);
    }
    err = m1au_set_versions(&e, task_root, 1u, 1u, 1u, 1u, 0u);
    lv_err e3 = m1au_set_versions(&e, task_c, 1u, 1u, 1u, 1u, 0u);
    m1au_check(&r, "gate_versions_for_unbound_tasks",
               err == LV_OK && e3 == LV_OK, "errs=%s/%s",
               lvmps_err_name(err), lvmps_err_name(e3));
    reject_missing(&r, &e, "root_without_binding_no_implicit_privilege",
                   task_root, 0x3100u, 1u, 1u, 1u, 1u, 0u);
    reject_missing(&r, &e, "other_task_without_binding_rejected", task_c,
                   0x3100u, 1u, 1u, 1u, 1u, 0u);
    /* A second task's binding is not borrowed by task_a (unbound) or root. */
    reject_missing(&r, &e, "task_c_cannot_borrow_task_b_binding", task_c,
                   0x3100u, 1u, 1u, 1u, 1u, 0u);

    /* --- stats reflect the whole lifetime --------------------------------- */
    {
        lv_kernel_auth_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m1au_check(&r, "auth_stats_exact",
                   err == LV_OK && st.bindings == 1u && st.binds == 3u &&
                       st.allows == 3u && st.denies == 0u &&
                       st.undecidable == 9u,
                   "err=%s bindings=%u binds=%llu allows=%llu denies=%llu und=%llu",
                   lvmps_err_name(err), st.bindings,
                   (unsigned long long)st.binds,
                   (unsigned long long)st.allows,
                   (unsigned long long)st.denies,
                   (unsigned long long)st.undecidable);
    }

    /* --- unload destroys the instance; a stale gate hook fails closed ------ */
    {
        uint64_t load_id = e.rec.load_id;
        lv_plugin_load_record lr;
        memset(&lr, 0, sizeof(lr));
        err = m1au_unload(&e);
        lv_err gerr = lvmps_plugin_loader_get(e.loader, load_id, &lr);
        m1au_check(&r, "unload_succeeds",
                   err == LV_OK && gerr == LV_OK &&
                       lr.state == (uint32_t)LV_PLUGIN_UNLOADED,
                   "err=%s get=%s rec_state=%u", lvmps_err_name(err),
                   lvmps_err_name(gerr), lr.state);
    }
    if (err == LV_OK) {
        reject_missing(&r, &e, "after_destroy_hook_fails_closed", task_b,
                       0x3100u, 1u, 1u, 2u, 2u, bb.auth_version);
    }
    err = m1au_stop(&e);
    m1au_check(&r, "stop_clean", err == LV_OK, "err=%s", lvmps_err_name(err));
    return m1au_finish(&r, "auth_service_test");
}

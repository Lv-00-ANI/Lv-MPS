/* M1.C constraint multi-instance test: two independent constraint service
 * instances in one process (real wrapper loaded from two distinct .so paths)
 * must not share views, entries, bindings or counters; destroying one must not
 * affect the other.
 */
#include "m1_constraint_test_util.h"

static int invoke_expect(m1cu_result *r, const char *name, m1cu_env *e,
                         lv_cell_id task, uint32_t tag, uint32_t units,
                         uint64_t epoch, uint64_t cver, lv_err xerr,
                         lv_reason xreason, int want_calls) {
    lv_handle target;
    lv_gate_request req;
    m1cu_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    uint32_t f0 = m1cu_fault_count(e);
    lv_err err = m1cu_issue(e, task, tag, &target);
    if (err == LV_OK) {
        err = m1cu_request(e, task, target, tag, (uint32_t)LV_EFFECT_NONE,
                           units, &req);
    }
    if (err == LV_OK) {
        m1cu_fill_versions(&req, epoch, cver);
        err = m1cu_invoke(e, &req, &obs, &report, &diag);
    }
    uint32_t f1 = m1cu_fault_count(e);
    int ok;
    if (want_calls) {
        ok = err == LV_OK && obs.calls == 1 && obs.effects == 1;
    } else {
        ok = err == xerr && diag.reason == xreason && obs.calls == 0 &&
             obs.effects == 0 && f1 == f0 + 1u;
    }
    m1cu_check(r, name, ok,
               "err=%s(want %s) reason=%s calls=%d faults=%u->%u",
               lvmps_err_name(err), lvmps_err_name(xerr),
               lvmps_reason_name(diag.reason), obs.calls, f0, f1);
    return ok;
}

int main(void) {
    m1cu_result r;
    m1cu_env a, b;
    char tmp[64];
    lv_err err;
    memset(&r, 0, sizeof(r));

    err = m1cu_start(&a, LV_GATE_REQUIRE_CHECK, 64u);
    int cpy = m1cu_copy_plugin("kplug_constraint.so", tmp, sizeof(tmp));
    m1cu_check(&r, "instance_a_started_and_copy_created",
               err == LV_OK && cpy == 0, "err=%s copy=%d",
               lvmps_err_name(err), cpy);
    if (err != LV_OK || cpy != 0) {
        return m1cu_finish(&r, "constraint_multi_instance_test");
    }
    err = m1cu_start_path(&b, tmp, LV_GATE_REQUIRE_CHECK, 64u);
    m1cu_check(&r, "instance_b_started_independently",
               err == LV_OK && b.ops != NULL && a.ops != NULL &&
                   a.ops != b.ops && a.ops->ctx != b.ops->ctx,
               "err=%s a_ops=%p b_ops=%p", lvmps_err_name(err),
               (const void *)a.ops, (const void *)b.ops);
    if (err != LV_OK) {
        (void)m1cu_stop(&a);
        (void)unlink(tmp);
        return m1cu_finish(&r, "constraint_multi_instance_test");
    }

    lv_cell_id ta, tb;
    lv_allow_entry allow_a = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3400u, 1u);
    lv_allow_entry allow_b = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3400u, 0u);
    lv_allow_view_info va, vb;
    lv_allow_binding ba, bb;
    memset(&va, 0, sizeof(va));
    memset(&vb, 0, sizeof(vb));
    memset(&ba, 0, sizeof(ba));
    memset(&bb, 0, sizeof(bb));
    err = m1cu_make_task(&a, 8u, 2u, &ta);
    lv_err t2 = m1cu_make_task(&b, 8u, 2u, &tb);
    lv_err ca = m1cu_compile(&a, &allow_a, 1u, &va);
    lv_err cb = m1cu_compile(&b, &allow_b, 1u, &vb);
    m1cu_check(&r, "views_compiled_independently",
               err == LV_OK && t2 == LV_OK && ca == LV_OK && cb == LV_OK &&
                   m1cu_cell_eq(ta, tb) && va.view_id == 1u &&
                   vb.view_id == 1u && va.view_version == 1u &&
                   vb.view_version == 1u,
               "errs=%s/%s/%s/%s ids=%llu/%llu", lvmps_err_name(err),
               lvmps_err_name(t2), lvmps_err_name(ca), lvmps_err_name(cb),
               (unsigned long long)va.view_id, (unsigned long long)vb.view_id);
    err = m1cu_install(&a, ta, &va, &ba);
    lv_err ib = m1cu_install(&b, tb, &vb, &bb);
    lv_err sa = m1cu_set_versions(&a, ta, ba.view_epoch, ba.constraint_version);
    lv_err sb = m1cu_set_versions(&b, tb, bb.view_epoch, bb.constraint_version);
    m1cu_check(&r, "bindings_installed_independently",
               err == LV_OK && ib == LV_OK && sa == LV_OK && sb == LV_OK,
               "errs=%s/%s/%s/%s", lvmps_err_name(err), lvmps_err_name(ib),
               lvmps_err_name(sa), lvmps_err_name(sb));

    /* A's view limits units to 1; B's independent view allows any units. */
    invoke_expect(&r, "instance_a_allows_within_own_limit", &a, ta, 0x3400u, 1u,
                  ba.view_epoch, ba.constraint_version, LV_OK, LV_REASON_NONE,
                  1);
    invoke_expect(&r, "instance_a_rejects_over_own_limit", &a, ta, 0x3400u, 2u,
                  ba.view_epoch, ba.constraint_version, LV_E_OUT_OF_SCOPE,
                  LV_REASON_OUT_OF_SCOPE, 0);
    invoke_expect(&r, "instance_b_allows_beyond_a_limit", &b, tb, 0x3400u, 2u,
                  bb.view_epoch, bb.constraint_version, LV_OK, LV_REASON_NONE,
                  1);
    {
        lv_constraint_stats sta, stb;
        memset(&sta, 0, sizeof(sta));
        memset(&stb, 0, sizeof(stb));
        sta.struct_size = (uint32_t)sizeof(sta);
        stb.struct_size = (uint32_t)sizeof(stb);
        lv_err ea = a.ops->stats(a.ops->ctx, &sta, &a.diag);
        lv_err eb = b.ops->stats(b.ops->ctx, &stb, &b.diag);
        m1cu_check(&r, "stats_counters_isolated",
                   ea == LV_OK && eb == LV_OK && sta.views_compiled == 1u &&
                       sta.installed_views == 1u && sta.checks == 2u &&
                       sta.allowed == 1u && sta.denied == 1u &&
                       stb.views_compiled == 1u && stb.installed_views == 1u &&
                       stb.checks == 1u && stb.allowed == 1u &&
                       stb.denied == 0u,
                   "a(compiled=%llu inst=%u checks=%llu allow=%llu deny=%llu) "
                   "b(compiled=%llu inst=%u checks=%llu allow=%llu deny=%llu)",
                   (unsigned long long)sta.views_compiled,
                   sta.installed_views, (unsigned long long)sta.checks,
                   (unsigned long long)sta.allowed,
                   (unsigned long long)sta.denied,
                   (unsigned long long)stb.views_compiled,
                   stb.installed_views, (unsigned long long)stb.checks,
                   (unsigned long long)stb.allowed,
                   (unsigned long long)stb.denied);
    }

    /* Destroy A: stale hook fails closed; B still allowed. */
    err = m1cu_unload(&a);
    m1cu_check(&r, "instance_a_unloaded", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        invoke_expect(&r, "destroyed_a_hook_fails_closed", &a, ta, 0x3400u, 1u,
                      ba.view_epoch, ba.constraint_version, LV_E_UNJUDGED,
                      LV_REASON_MISSING_COVERAGE, 0);
    }
    invoke_expect(&r, "instance_b_unaffected_by_a_destroy", &b, tb, 0x3400u, 2u,
                  bb.view_epoch, bb.constraint_version, LV_OK, LV_REASON_NONE,
                  1);
    err = m1cu_stop(&b);
    lv_err ea2 = m1cu_stop(&a);
    m1cu_check(&r, "both_stopped_clean", err == LV_OK && ea2 == LV_OK,
               "errs=%s/%s", lvmps_err_name(err), lvmps_err_name(ea2));
    (void)unlink(tmp);
    return m1cu_finish(&r, "constraint_multi_instance_test");
}

/* M1.C auth multi-instance test: two independent kernel_auth service
 * instances in one process (real wrapper loaded from two distinct .so paths)
 * must not share bindings, counters or hook state; destroying one must not
 * affect the other.
 */
#include "m1_auth_test_util.h"

static int reject_after_destroy(m1au_result *r, const char *name, m1au_env *e,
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
             obs.calls == 0 && obs.effects == 0 && f1 == f0 + 1u;
    m1au_check(r, name, ok, "err=%s reason=%s calls=%d faults=%u->%u",
               lvmps_err_name(err), lvmps_reason_name(diag.reason), obs.calls,
               f0, f1);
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
    int ok = err == LV_OK && obs.calls == 1 && obs.effects == 1;
    m1au_check(r, name, ok, "err=%s calls=%d", lvmps_err_name(err), obs.calls);
    return ok;
}

int main(void) {
    m1au_result r;
    m1au_env a, b;
    char tmp[64];
    lv_err err;
    memset(&r, 0, sizeof(r));

    err = m1au_start(&a, LV_GATE_REQUIRE_AUTH, 64u);
    int cpy = m1au_copy_plugin("kplug_kernel_auth.so", tmp, sizeof(tmp));
    m1au_check(&r, "instance_a_started_and_copy_created",
               err == LV_OK && cpy == 0, "err=%s copy=%d",
               lvmps_err_name(err), cpy);
    if (err != LV_OK || cpy != 0) {
        return m1au_finish(&r, "auth_multi_instance_test");
    }
    err = m1au_start_path(&b, tmp, LV_GATE_REQUIRE_AUTH, 64u);
    m1au_check(&r, "instance_b_started_independently",
               err == LV_OK && b.ops != NULL && a.ops != NULL &&
                   a.ops != b.ops && a.ops->ctx != b.ops->ctx,
               "err=%s a_ops=%p b_ops=%p", lvmps_err_name(err),
               (const void *)a.ops, (const void *)b.ops);
    if (err != LV_OK) {
        (void)m1au_stop(&a);
        (void)unlink(tmp);
        return m1au_finish(&r, "auth_multi_instance_test");
    }

    lv_cell_id ta, tb;
    lv_auth_binding_record ba, bb, ga, gb;
    memset(&ba, 0, sizeof(ba));
    memset(&bb, 0, sizeof(bb));
    memset(&ga, 0, sizeof(ga));
    memset(&gb, 0, sizeof(gb));
    err = m1au_make_task(&a, 8u, 2u, &ta);
    lv_err t2 = m1au_make_task(&b, 8u, 2u, &tb);
    m1au_check(&r, "tasks_created_in_both_instances",
               err == LV_OK && t2 == LV_OK && m1au_cell_eq(ta, tb),
               "errs=%s/%s same_id=%d", lvmps_err_name(err),
               lvmps_err_name(t2), m1au_cell_eq(ta, tb));
    err = m1au_bind(&a, ta, 11u, 1u, 1u, &ba);
    m1au_check(&r, "bind_only_in_instance_a",
               err == LV_OK && ba.auth_version == 1u &&
                   ba.policy_version == 11u,
               "err=%s authv=%llu", lvmps_err_name(err),
               (unsigned long long)ba.auth_version);
    err = m1au_set_versions(&a, ta, 1u, 1u, 1u, 1u, ba.auth_version);
    lv_err sb = m1au_set_versions(&b, tb, 1u, 1u, 1u, 1u, 0u);
    m1au_check(&r, "gate_versions_set", err == LV_OK && sb == LV_OK,
               "errs=%s/%s", lvmps_err_name(err), lvmps_err_name(sb));
    allow_once(&r, &a, "instance_a_allowed", ta, 0x3500u, 1u, 1u, 1u, 1u,
               ba.auth_version);
    /* Same numeric cell id in instance B has no binding: A's binding must not
     * leak across instances. */
    reject_after_destroy(&r, "instance_b_has_no_a_binding", &b, tb, 0x3500u, 1u,
                         1u, 1u, 1u, 0u);
    err = m1au_bind(&b, tb, 22u, 1u, 1u, &bb);
    m1au_check(&r, "bind_in_instance_b_independent_counter",
               err == LV_OK && bb.auth_version == 1u &&
                   bb.policy_version == 22u,
               "err=%s authv=%llu pol=%llu", lvmps_err_name(err),
               (unsigned long long)bb.auth_version,
               (unsigned long long)bb.policy_version);
    err = a.ops->get_binding(a.ops->ctx, &ta, &ga, &a.diag);
    lv_err gbe = b.ops->get_binding(b.ops->ctx, &tb, &gb, &b.diag);
    m1au_check(&r, "bindings_records_isolated",
               err == LV_OK && gbe == LV_OK && ga.policy_version == 11u &&
                   gb.policy_version == 22u && ga.auth_version == 1u &&
                   gb.auth_version == 1u,
               "a=%s/%llu b=%s/%llu", lvmps_err_name(err),
               (unsigned long long)ga.policy_version, lvmps_err_name(gbe),
               (unsigned long long)gb.policy_version);
    {
        lv_kernel_auth_stats sa, stb;
        memset(&sa, 0, sizeof(sa));
        memset(&stb, 0, sizeof(stb));
        sa.struct_size = (uint32_t)sizeof(sa);
        stb.struct_size = (uint32_t)sizeof(stb);
        lv_err ea = a.ops->stats(a.ops->ctx, &sa, &a.diag);
        lv_err eb = b.ops->stats(b.ops->ctx, &stb, &b.diag);
        m1au_check(&r, "stats_counters_isolated",
                   ea == LV_OK && eb == LV_OK && sa.bindings == 1u &&
                       sa.binds == 1u && sa.allows == 1u &&
                       stb.bindings == 1u && stb.binds == 1u &&
                       stb.allows == 0u && stb.undecidable == 1u,
                   "a(bindings=%u binds=%llu allows=%llu und=%llu) "
                   "b(bindings=%u binds=%llu allows=%llu und=%llu)",
                   sa.bindings, (unsigned long long)sa.binds,
                   (unsigned long long)sa.allows,
                   (unsigned long long)sa.undecidable, stb.bindings,
                   (unsigned long long)stb.binds,
                   (unsigned long long)stb.allows,
                   (unsigned long long)stb.undecidable);
    }

    /* Destroy instance A: its stale hook fails closed; B keeps working. */
    err = m1au_unload(&a);
    m1au_check(&r, "instance_a_unloaded", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        reject_after_destroy(&r, "destroyed_a_hook_fails_closed", &a, ta,
                             0x3500u, 1u, 1u, 1u, 1u, ba.auth_version);
    }
    err = m1au_set_versions(&b, tb, 1u, 1u, 1u, 1u, bb.auth_version);
    if (err == LV_OK) {
        allow_once(&r, &b, "instance_b_unaffected_by_a_destroy", tb, 0x3500u,
                   1u, 1u, 1u, 1u, bb.auth_version);
    } else {
        m1au_check(&r, "instance_b_unaffected_by_a_destroy", 0,
                   "set_versions err=%s", lvmps_err_name(err));
    }
    err = m1au_stop(&b);
    lv_err ea2 = m1au_stop(&a);
    m1au_check(&r, "both_stopped_clean", err == LV_OK && ea2 == LV_OK,
               "errs=%s/%s", lvmps_err_name(err), lvmps_err_name(ea2));
    (void)unlink(tmp);
    return m1au_finish(&r, "auth_multi_instance_test");
}

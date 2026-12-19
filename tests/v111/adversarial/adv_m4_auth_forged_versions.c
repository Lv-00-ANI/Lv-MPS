/* M4 adversarial: forged/stale gate version tuples and cross-task borrowing
 * against a full M4 B must never allow; the legitimate tuple still works. */
#include "unit/m4_auth_test_util.h"

int main(void) {
    m4au_result r;
    m4au_env e;
    lv_cell_id ta, tb;
    lv_binding_key dkey;
    lv_binding_record b;
    lv_auth_capability_snapshot p;
    lv_auth_policy_info pinfo;
    lv_allow_entry cp[1], ct[1];
    lv_auth_grant g, gout;
    lv_auth_local_binding lb;
    lv_handle target;
    m4au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err;
    int bad = 0;

    memset(&r, 0, sizeof(r));
    err = m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH);
    if (err != LV_OK) {
        return m4au_finish(&r, "adv_m4_auth_forged_versions");
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 2048u, 8u, &e.root);
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 256u, 4u, &ta) : err;
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 256u, 4u, &tb) : err;
    m4au_key_domain(&e, e.root.instance, &dkey);
    err = err == LV_OK ? m4au_bind_kernel(&e, &dkey, &b) : err;
    m4au_allow(&cp[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    err = err == LV_OK ? m4au_install_p(&e, cp, 1u, 10u, &p) : err;
    err = err == LV_OK ? m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo) : err;
    m4au_allow(&ct[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, ta, ta, p.snapshot_version, 10u, 1u);
    err = err == LV_OK ? e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag)
                       : err;
    err = err == LV_OK
              ? m4au_task_bind(&e, ta, ta, 1u, 1u, gout.grant_id,
                               p.snapshot_version, 0u,
                               (uint64_t)LV_MODE_RESTRICTED, &lb)
              : err;
    err = err == LV_OK ? m4au_issue(&e, ta, 0x100u, &target) : err;
    err = err == LV_OK ? m4au_issue(&e, tb, 0x100u, &target) : err;
    if (err != LV_OK) {
        (void)m4au_stop(&e);
        return m4au_finish(&r, "adv_m4_auth_forged_versions");
    }
    {
        /* ta legitimately allowed. */
        err = m4au_gate_admit(&e, ta, target, 0x100u,
                              (uint32_t)LV_EFFECT_NONE, 1u, 1u, 1u, 1u, &obs,
                              &report, &diag);
        m4au_check(&r, "legit_tuple_allowed",
                   err == LV_OK && obs.calls == 1, "err=%s calls=%d",
                   lvmps_err_name(err), obs.calls);
    }
    {
        struct { uint64_t bg, tg, av; } forge[3] = {
            {2u, 1u, 1u}, {1u, 2u, 1u}, {1u, 1u, 2u}};
        size_t i;
        for (i = 0u; i < 3u; ++i) {
            lv_err gerr = m4au_gate_admit(&e, ta, target, 0x100u,
                                          (uint32_t)LV_EFFECT_NONE, 1u,
                                          forge[i].bg, forge[i].tg,
                                          forge[i].av, &obs, &report, &diag);
            if (gerr == LV_OK || obs.calls != 0) {
                bad++;
                printf("COUNTEREXAMPLE forged(%zu) err=%s calls=%d\n", i,
                       lvmps_err_name(gerr), obs.calls);
            }
        }
    }
    {
        /* Forgery for task_b (no B): must not borrow task_a's binding. */
        lv_err gerr = m4au_gate_admit(&e, tb, target, 0x100u,
                                      (uint32_t)LV_EFFECT_NONE, 1u, 1u, 1u,
                                      1u, &obs, &report, &diag);
        if (gerr == LV_OK || obs.calls != 0) {
            bad++;
            printf("COUNTEREXAMPLE cross_task err=%s calls=%d\n",
                   lvmps_err_name(gerr), obs.calls);
        }
    }
    {
        /* Model decide with forged binding_gen/task_gen fails closed. */
        m4au_query_opts o;
        lv_auth_query q;
        lv_auth_result res;
        uint8_t fbuf[256];
        memset(&o, 0, sizeof(o));
        o.subject = ta;
        o.binding_gen = 9u;
        o.task_gen = 9u;
        o.mode = (uint32_t)LV_MODE_RESTRICTED;
        o.effect_kind = (uint32_t)LV_EFFECT_NONE;
        o.target_type = 0x100u;
        o.units = 1u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        if (err != LV_OK || res.verdict == LV_TRI_LEGAL ||
            res.status != LV_E_CONSTRAINT_CHANGED) {
            bad++;
            printf("COUNTEREXAMPLE decide_forged err=%s verdict=%s status=%s\n",
                   lvmps_err_name(err), lvmps_tri_name(res.verdict),
                   lvmps_err_name(res.status));
        }
    }
    m4au_check(&r, "forged_tuples_never_allow", bad == 0,
               "counterexamples=%d", bad);
    (void)m4au_stop(&e);
    return m4au_finish(&r, "adv_m4_auth_forged_versions");
}

/* M4 adversarial: user authorization provider failures never allow and never
 * fall back to kernel default: non-OK status, invalid verdict, undecidable,
 * deny, wrong policy version, and a provider that mutated query state. Each
 * must reject with zero target callback; a later legitimate ALLOW works. */
#include "unit/m4_auth_test_util.h"

static int g_mode;
static int g_calls;

static lv_err bad_decide(void *ctx, const lv_auth_query *query,
                         lv_auth_result *out) {
    (void)ctx;
    g_calls++;
    if (out == NULL || query == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->policy_version = query->policy_version;
    switch (g_mode) {
    case 0:
        out->verdict = LV_TRI_LEGAL;
        out->action = (uint32_t)LV_AUTH_ALLOW;
        return LV_OK;
    case 1:
        out->verdict = LV_TRI_LEGAL;
        out->action = (uint32_t)LV_AUTH_ALLOW;
        return LV_E_INTERNAL; /* non-OK status never allows */
    case 2:
        out->verdict = (lv_tri)99; /* invalid verdict */
        out->action = (uint32_t)LV_AUTH_ALLOW;
        return LV_OK;
    case 3:
        out->verdict = LV_TRI_UNDECIDABLE;
        out->action = (uint32_t)LV_AUTH_UNDECIDED;
        out->reason = LV_REASON_AUTH_MISSING;
        return LV_OK;
    case 4:
        out->verdict = LV_TRI_LEGAL;
        out->action = (uint32_t)LV_AUTH_ALLOW;
        out->policy_version = query->policy_version + 1u;
        return LV_OK;
    default:
        out->verdict = LV_TRI_PROBLEM;
        out->action = (uint32_t)LV_AUTH_DENY;
        out->reason = LV_REASON_AUTH_DENIED;
        return LV_OK;
    }
}

int main(void) {
    m4au_result r;
    m4au_env e;
    lv_cell_id task;
    lv_binding_key dkey;
    lv_binding_record rec, out;
    lv_auth_ops v1;
    lv_auth_policy_info pinfo;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[1], ct[1];
    lv_auth_grant g, gout;
    lv_auth_local_binding lb;
    lv_handle target;
    m4au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err;
    int m;
    int bad = 0;

    memset(&r, 0, sizeof(r));
    memset(&v1, 0, sizeof(v1));
    v1.api_version = LVMPS_AUTH_API_VERSION;
    v1.path_class = (uint32_t)LV_AUTH_FAST;
    v1.version = 1u;
    v1.provider_id = "user.auth.adv";
    v1.provider_id_hash =
        lvmps_fnv1a64("user.auth.adv", strlen("user.auth.adv"));
    v1.ctx = NULL;
    v1.decide = bad_decide;
    err = m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH);
    if (err != LV_OK) {
        return m4au_finish(&r, "adv_m4_auth_provider_failclosed");
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 1024u, 8u, &e.root);
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 256u, 4u, &task) : err;
    m4au_key_domain(&e, e.root.instance, &dkey);
    m4au_user_binding(&dkey, "user.auth.adv", 1u, (uint32_t)LV_AUTH_FAST, 0u,
                      (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                      M4AU_ISSUER_HASH, e.root, NULL, 0u, &rec);
    err = err == LV_OK
              ? e.model->bind_provider(e.model->ctx, &rec, &v1, NULL, &out,
                                       &e.diag)
              : err;
    m4au_allow(&cp[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    err = err == LV_OK ? m4au_install_p(&e, cp, 1u, 10u, &p) : err;
    err = err == LV_OK ? m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo) : err;
    m4au_allow(&ct[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, task, task, p.snapshot_version, 10u, 1u);
    err = err == LV_OK ? e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag)
                       : err;
    {
        lv_auth_local_binding in;
        memset(&in, 0, sizeof(in));
        in.struct_size = (uint32_t)sizeof(in);
        in.subject = task;
        in.instance = task;
        in.binding_gen = 1u;
        in.task_gen = 1u;
        in.auth_version = 1u;
        in.mode = (uint32_t)LV_MODE_RESTRICTED;
        err = err == LV_OK ? e.model->task_bind(e.model->ctx, &in, &lb,
                                                &e.diag)
                           : err;
    }
    err = err == LV_OK ? m4au_issue(&e, task, 0x100u, &target) : err;
    if (err != LV_OK) {
        (void)m4au_stop(&e);
        return m4au_finish(&r, "adv_m4_auth_provider_failclosed");
    }
    for (m = 1; m <= 5; ++m) {
        g_mode = m;
        g_calls = 0;
        {
            uint32_t f0 = m4au_fault_count(&e);
            lv_err gerr = m4au_gate_admit(&e, task, target, 0x100u,
                                          (uint32_t)LV_EFFECT_NONE, 1u, 1u,
                                          1u, 1u, &obs, &report, &diag);
            uint32_t f1 = m4au_fault_count(&e);
            if (gerr == LV_OK || obs.calls != 0 || obs.effects != 0 ||
                g_calls != 1 || f1 <= f0) {
                bad++;
                printf("COUNTEREXAMPLE mode=%d err=%s calls=%d provider=%d "
                       "faults=%u->%u\n",
                       m, lvmps_err_name(gerr), obs.calls, g_calls, f0, f1);
            }
        }
    }
    g_mode = 0;
    err = m4au_gate_admit(&e, task, target, 0x100u,
                          (uint32_t)LV_EFFECT_NONE, 1u, 1u, 1u, 1u, &obs,
                          &report, &diag);
    m4au_check(&r, "provider_failures_never_allow_and_legit_works",
               bad == 0 && err == LV_OK && obs.calls == 1,
               "counterexamples=%d err=%s calls=%d", bad, lvmps_err_name(err),
               obs.calls);
    (void)m4au_stop(&e);
    return m4au_finish(&r, "adv_m4_auth_provider_failclosed");
}

/* M4-P07 用户授权插件失败关闭/内核边界/strict-hot 慢路径 (EU6; MPS-39/33/51).
 *
 * Independent public-ABI probe. Oracle: O6/O8, D13 19.1-19.4/8.2/8.6, T5
 * MPS-39/33/51, frozen kernel/auth.h + plugin/auth.h + kernel/binding.h.
 * Retire-guard hold/release is M3 integration not observable through the M4
 * public bind_provider ABI (no load_id); recorded as uncovered, not passed.
 */
#include "m4_helpers.h"
#include "m4_user_providers.h"

#include <stdio.h>
#include <string.h>

#define TT_A 0x3301u

static m4_ctx g_ctx;
static uint32_t g_faults;

static uint32_t faults(const m4_fixture *fx) {
    uint32_t n = 0;
    (void)lvmps_fault_count(fx->faults, &n);
    return n;
}

static lv_err set_tuple(m4_fixture *fx, lv_cell_id task, const lv_allow_binding *vb,
                        uint64_t auth_version, uint64_t bgen, uint64_t tgen,
                        lv_diag *diag) {
    lv_gate_versions gv;
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = vb->view_epoch;
    gv.service_gen = 1u;
    gv.binding_gen = bgen;
    gv.task_gen = tgen;
    gv.type_version = 1u;
    gv.auth_version = auth_version;
    gv.constraint_version = vb->constraint_version;
    return m4_fx_set_versions(fx, task, &gv, diag);
}

static lv_err gate_call(m4_fixture *fx, lv_cell_id task, lv_handle target,
                        uint32_t target_type, m4_target_obs *obs,
                        lv_finish_report *rep, lv_diag *diag) {
    lv_gate_request req;
    lv_err err = m4_fx_request(fx, task, target, target_type, LV_MODE_RESTRICTED,
                               LV_EFFECT_NONE, 1u, &req, diag);
    if (err != LV_OK) return err;
    memset(obs, 0, sizeof(*obs));
    return m4_fx_invoke(fx, &req, obs, rep, diag);
}

int main(void) {
    lv_diag diag;
    m4_fixture fx, fx2;
    lv_cell_id root, task, root2, task2;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[1] = {m4_allow(LV_EFFECT_NONE, TT_A, 0u)};
    lv_allow_entry view[1] = {m4_allow(LV_EFFECT_NONE, TT_A, 0u)};
    lv_auth_grant gT;
    lv_binding_record auth_dom, out, got, rq;
    lv_auth_local_binding ub;
    lv_allow_binding vbT, vb;
    lv_handle tA, tA2;
    m4_target_obs obs;
    lv_finish_report rep;
    m4_prov prov, allowp, slowp, fastp;
    lv_binding_key kcell;
    lv_err err;
    uint32_t f0, f1;
    int i;

    m4_init(&g_ctx, "M4-P07", "real-abi");
    memset(&diag, 0, sizeof(diag));
    m4_fx_set_strict_hot(0);
    err = m4_fx_start(&fx, NULL, &diag);
    m4_check(&g_ctx, "boot_non_strict", err == LV_OK && fx.model && fx.mode,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || fx.model == NULL) return m4_finish(&g_ctx);
    err = m4_fx_setup_gate_type(&fx, TT_A, &diag);
    m4_check(&g_ctx, "gate_type_checker_view_setup", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));

    err = m4_fx_make_root(&fx, 1000u, 8u, &root, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&fx, root, 100u, 4u, &task, &diag);
    if (err == LV_OK) err = m4_fx_install_p(&fx, cp, 1u, 0u, &p, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&fx, root, TT_A, LV_MODE_RESTRICTED, &tA, &diag);
    if (err == LV_OK) err = m4_fx_install_allow_view(&fx, task, view, 1u, &vbT, &diag);
    if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&fx, root, &auth_dom, &diag);
    m4_check(&g_ctx, "setup_root_task_allowview_default_auth", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);
    {
        m4_grant_spec gs;
        memset(&gs, 0, sizeof(gs));
        gs.subject = task; gs.instance = task; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cp; gs.ct_count = 1u;
        lv_auth_grant in = m4_grant_build(&gs);
        memset(&gT, 0, sizeof(gT));
        gT.struct_size = (uint32_t)sizeof(gT);
        err = fx.model->grant_issue(fx.model->ctx, &in, &gT, &diag);
        m4_check(&g_ctx, "grant_issued", err == LV_OK, "err=%s", lvmps_err_name(err));
    }
    kcell = m4_key_cell(task, 0u);

    /* ---- A. user provider failure matrix (fail closed, zero callback, no fallback) ---- */
    {
        lv_auth_model_stats st0, st1;
        memset(&st0, 0, sizeof(st0)); memset(&st1, 0, sizeof(st1));
        st0.struct_size = (uint32_t)sizeof(st0); st1.struct_size = (uint32_t)sizeof(st1);
        err = fx.model->stats(fx.model->ctx, &st0, &diag);
        m4_check(&g_ctx, "model_stats_readable", err == LV_OK, "err=%s", lvmps_err_name(err));

        static const struct { const char *name; uint32_t mode; int expect_provider_called; } cases[] = {
            {"provider_error_fail_closed", M4_PROV_ERROR, 1},
            {"provider_undecided_fail_closed", M4_PROV_UNDECIDED, 1},
            {"provider_invalid_verdict_fail_closed", M4_PROV_INVALID_VERDICT, 1},
            {"provider_non_ok_legal_fail_closed", M4_PROV_NONOK_LEGAL, 1},
            {"provider_bad_policy_version_fail_closed", M4_PROV_BAD_POLICY, 1},
            {"provider_budget_exhausted_fail_closed", M4_PROV_BUDGET, 1},
            {"provider_wait_not_allow", M4_PROV_WAIT, 1},
        };
        for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
            char pname[48];
            (void)snprintf(pname, sizeof(pname), "user.m4v.auth.fail%d", i);
            m4_prov_init(&prov, pname, 10u + (uint32_t)i, LV_AUTH_FAST, cases[i].mode, 0, 0u);
            rq = m4_prov_binding(&prov, kcell, LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
            memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
            err = fx.model->bind_provider(fx.model->ctx, &rq, &prov.v1, NULL, &out, &diag);
            if (err != LV_OK) {
                m4_check(&g_ctx, cases[i].name, false, "bind_provider failed err=%s detail=%s",
                         lvmps_err_name(err), m4_diag_detail(&diag));
                continue;
            }
            err = m4_fx_task_bind(&fx, task, task, 0u, prov.state.version, 0u,
                                  10u + (uint64_t)i, 1u, LV_MODE_RESTRICTED, &ub, &diag);
            if (err != LV_OK) {
                m4_check(&g_ctx, cases[i].name, false, "task_bind failed err=%s detail=%s",
                         lvmps_err_name(err), m4_diag_detail(&diag));
                continue;
            }
            err = set_tuple(&fx, task, &vbT, ub.auth_version, ub.binding_gen, ub.task_gen, &diag);
            f0 = faults(&fx);
            if (err == LV_OK) err = gate_call(&fx, task, tA, TT_A, &obs, &rep, &diag);
            f1 = faults(&fx);
            m4_check(&g_ctx, cases[i].name,
                     err != LV_OK && obs.calls == 0 && f1 > f0
                     && (!cases[i].expect_provider_called || prov.state.calls >= 1u),
                     "err=%s calls=%d prov_calls=%u faults=%u->%u detail=%s",
                     lvmps_err_name(err), obs.calls, prov.state.calls, f0, f1,
                     m4_diag_detail(&diag));
        }
        err = fx.model->stats(fx.model->ctx, &st1, &diag);
        m4_check(&g_ctx, "provider_failures_do_not_fall_back_to_kernel_default",
                 err == LV_OK && st1.explicit_default_decisions == st0.explicit_default_decisions,
                 "err=%s explicit_default_decisions=%llu->%llu",
                 lvmps_err_name(err),
                 (unsigned long long)st0.explicit_default_decisions,
                 (unsigned long long)st1.explicit_default_decisions);
    }
    /* Control: allow provider on the same path admits once. */
    {
        m4_prov_init(&allowp, "user.m4v.auth.allow", 30u, LV_AUTH_FAST, M4_PROV_ALLOW, 0, 0u);
        rq = m4_prov_binding(&allowp, kcell, LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
        memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
        err = fx.model->bind_provider(fx.model->ctx, &rq, &allowp.v1, NULL, &out, &diag);
        if (err == LV_OK) {
            err = m4_fx_task_bind(&fx, task, task, 0u, allowp.state.version, 0u,
                                  20u, 1u, LV_MODE_RESTRICTED, &ub, &diag);
        }
        if (err == LV_OK) err = set_tuple(&fx, task, &vbT, ub.auth_version, ub.binding_gen, ub.task_gen, &diag);
        if (err == LV_OK) err = gate_call(&fx, task, tA, TT_A, &obs, &rep, &diag);
        m4_check(&g_ctx, "allow_provider_control_admits_once",
                 err == LV_OK && obs.calls == 1 && allowp.state.calls >= 1u,
                 "err=%s calls=%d prov_calls=%u detail=%s", lvmps_err_name(err), obs.calls,
                 allowp.state.calls, m4_diag_detail(&diag));
    }

    /* ---- B. slow provider in non-strict: bind allowed, gate still admits ---- */
    {
        m4_prov_init(&slowp, "user.m4v.auth.slow", 31u, LV_AUTH_SLOW, M4_PROV_ALLOW, 0, 0u);
        rq = m4_prov_binding(&slowp, kcell, LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
        memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
        err = fx.model->bind_provider(fx.model->ctx, &rq, &slowp.v1, NULL, &out, &diag);
        m4_check(&g_ctx, "non_strict_slow_provider_bind_allowed",
                 err == LV_OK && out.u.auth.provider_path_class == LV_AUTH_SLOW,
                 "err=%s path=%u detail=%s", lvmps_err_name(err), out.u.auth.provider_path_class,
                 m4_diag_detail(&diag));
        if (err == LV_OK) {
            err = m4_fx_task_bind(&fx, task, task, 0u, slowp.state.version, 0u,
                                  21u, 1u, LV_MODE_RESTRICTED, &ub, &diag);
        }
        if (err == LV_OK) err = set_tuple(&fx, task, &vbT, ub.auth_version, ub.binding_gen, ub.task_gen, &diag);
        f0 = faults(&fx);
        if (err == LV_OK) err = gate_call(&fx, task, tA, TT_A, &obs, &rep, &diag);
        f1 = faults(&fx);
        m4_check(&g_ctx, "non_strict_slow_provider_decision_runs",
                 err == LV_OK && obs.calls == 1 && slowp.state.calls >= 1u,
                 "err=%s calls=%d prov_calls=%u faults=%u->%u detail=%s", lvmps_err_name(err),
                 obs.calls, slowp.state.calls, f0, f1, m4_diag_detail(&diag));
    }

    /* ---- C. kernel boundary on provider bindings ---- */
    {
        m4_prov_init(&prov, "user.m4v.auth.boundary", 40u, LV_AUTH_FAST, M4_PROV_ALLOW, 0, 0u);
        /* user provider binding a kernel component key */
        rq = m4_prov_binding(&prov, m4_key_kernel_component(M4_FX_REALM, 0u, UINT64_C(0xC0C0), 1u),
                             LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
        memset(&out, 0x5A, sizeof(out));
        err = fx.model->bind_provider(fx.model->ctx, &rq, &prov.v1, NULL, &out, &diag);
        m4_check(&g_ctx, "reject_user_provider_binds_kernel_component",
                 err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                 && strcmp(diag.detail, "binding.user_manages_kernel") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));

        /* user provider claiming the kernel auth identity */
        rq = m4_prov_binding(&prov, m4_key_domain(M4_FX_REALM, UINT64_C(0x7777)),
                             LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
        rq.u.auth.provider_id_hash = LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
        memset(&out, 0x5A, sizeof(out));
        err = fx.model->bind_provider(fx.model->ctx, &rq, &prov.v1, NULL, &out, &diag);
        m4_check(&g_ctx, "reject_user_provider_claims_kernel_auth_id",
                 err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                 && strcmp(diag.detail, "binding.user_replaces_kernel") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));

        /* domain auth plugin self-binding (issuer == provider) */
        {
            static const uint8_t proof[] = {1, 2, 3, 4};
            rq = m4_prov_binding(&prov, m4_key_domain(M4_FX_REALM, UINT64_C(0x7778)),
                                 LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                                 prov.v1.provider_id_hash, proof, sizeof(proof));
            memset(&out, 0x5A, sizeof(out));
            err = fx.model->bind_provider(fx.model->ctx, &rq, &prov.v1, NULL, &out, &diag);
            m4_check(&g_ctx, "reject_domain_auth_plugin_self_binding",
                     err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                     && strcmp(diag.detail, "binding.self_binding") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            /* domain auth plugin without owner proof */
            rq = m4_prov_binding(&prov, m4_key_domain(M4_FX_REALM, UINT64_C(0x7779)),
                                 LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                                 M4_DOMAIN_OWNER_HASH, NULL, 0u);
            memset(&out, 0x5A, sizeof(out));
            err = fx.model->bind_provider(fx.model->ctx, &rq, &prov.v1, NULL, &out, &diag);
            m4_check(&g_ctx, "reject_domain_auth_plugin_without_owner_proof",
                     err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                     && (strcmp(diag.detail, "binding.authority") == 0
                         || strcmp(diag.detail, "binding.self_binding") == 0),
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            /* positive: domain auth plugin with owner proof and distinct issuer is bindable */
            rq = m4_prov_binding(&prov, m4_key_domain(M4_FX_REALM, UINT64_C(0x7780)),
                                 LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                                 M4_DOMAIN_OWNER_HASH, proof, sizeof(proof));
            memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
            err = fx.model->bind_provider(fx.model->ctx, &rq, &prov.v1, NULL, &out, &diag);
            m4_check(&g_ctx, "domain_auth_plugin_with_owner_basis_bindable",
                     err == LV_OK && out.u.auth.authority == LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN
                     && out.u.auth.authority_proof.len == sizeof(proof),
                     "err=%s auth=%u proof_len=%zu detail=%s", lvmps_err_name(err),
                     out.u.auth.authority, out.u.auth.authority_proof.len, m4_diag_detail(&diag));
        }

        /* kernel component explicit default valid; user cannot unbind it. */
        {
            lv_binding_key kk = m4_key_kernel_component(M4_FX_REALM, 0u, UINT64_C(0xC0C1), 1u);
            lv_binding_record kreq = m4_rec_auth_default(kk, LV_BINDING_AUTHORITY_KERNEL_PATH,
                                                         M4_ISSUER_HASH, (lv_cell_id){0,0,0},
                                                         LV_BINDING_FLAG_KERNEL_MATERIAL);
            lv_binding_revoke_spec rs;
            memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
            err = fx.model->bind_provider(fx.model->ctx, &kreq, NULL, NULL, &out, &diag);
            m4_check(&g_ctx, "kernel_component_explicit_default_bind_ok",
                     err == LV_OK && out.flags == LV_BINDING_FLAG_KERNEL_MATERIAL,
                     "err=%s flags=%x detail=%s", lvmps_err_name(err), out.flags,
                     m4_diag_detail(&diag));
            memset(&rs, 0, sizeof(rs));
            rs.struct_size = (uint32_t)sizeof(rs);
            rs.revoker_cell = task; rs.revoker_id_hash = M4_DOMAIN_OWNER_HASH;
            rs.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
            rs.reason = LV_REASON_AUTH_DENIED;
            err = fx.model->unbind_provider(fx.model->ctx, &kk, out.record_generation, &rs, &diag);
            m4_check(&g_ctx, "user_cannot_unbind_kernel_component_binding",
                     err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                     && (strcmp(diag.detail, "auth.revoke_unauthorized") == 0
                         || strcmp(diag.detail, "binding.user_manages_kernel") == 0),
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            memset(&got, 0, sizeof(got));
            err = fx.model->get_provider_binding(fx.model->ctx, &kk, &got, &diag);
            m4_check(&g_ctx, "kernel_binding_still_active_after_user_unbind_attempt",
                     err == LV_OK && got.flags == LV_BINDING_FLAG_KERNEL_MATERIAL,
                     "err=%s flags=%x detail=%s", lvmps_err_name(err), got.flags,
                     m4_diag_detail(&diag));
        }

        /* kernel path on a user domain without KERNEL_MATERIAL is rejected. */
        {
            lv_binding_key kd = m4_key_domain(M4_FX_REALM, UINT64_C(0x7790));
            lv_binding_record kreq = m4_rec_auth_default(kd, LV_BINDING_AUTHORITY_KERNEL_PATH,
                                                         M4_ISSUER_HASH, (lv_cell_id){0,0,0}, 0u);
            memset(&out, 0x5A, sizeof(out));
            err = fx.model->bind_provider(fx.model->ctx, &kreq, NULL, NULL, &out, &diag);
            m4_check(&g_ctx, "reject_kernel_path_user_scope_without_kernel_material",
                     err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                     && (strcmp(diag.detail, "binding.authority") == 0
                         || strcmp(diag.detail, "mode.user_authority_required") == 0),
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        }
    }

    /* ---- D. strict-hot fixture (copied kplug dir for an independent instance) ---- */
    {
        char pdir[512];
        int copied = m4_fx_copy_plugin_dir(m4_plugin_dir(), pdir, sizeof(pdir));
        m4_check(&g_ctx, "copy_kplug_dir_for_strict_hot", copied == 0 && pdir[0] != '\0',
                 "copied=%d dir=%s", copied, pdir);
        m4_fx_set_strict_hot(1);
        err = m4_fx_start(&fx2, pdir, &diag);
        m4_fx_set_strict_hot(0);
        m4_check(&g_ctx, "boot_strict_hot_fixture", err == LV_OK && fx2.model && fx2.mode,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        if (err != LV_OK) {
            m4_check(&g_ctx, "strict_hot_slow_provider_rejected", false,
                     "strict-hot fixture boot failed; cannot observe slow binding");
        } else {
            lv_binding_record rr;
            lv_binding_key kc;
            err = m4_fx_setup_gate_type(&fx2, TT_A, &diag);
            if (err == LV_OK) err = m4_fx_make_root(&fx2, 1000u, 8u, &root2, &diag);
            if (err == LV_OK) err = m4_fx_make_cell(&fx2, root2, 100u, 4u, &task2, &diag);
            if (err == LV_OK) err = m4_fx_install_p(&fx2, cp, 1u, 0u, &p, &diag);
            if (err == LV_OK) err = m4_fx_issue_target(&fx2, root2, TT_A, LV_MODE_RESTRICTED, &tA2, &diag);
            if (err == LV_OK) err = m4_fx_install_allow_view(&fx2, task2, view, 1u, &vb, &diag);
            if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&fx2, root2, &auth_dom, &diag);
            m4_check(&g_ctx, "strict_hot_setup", err == LV_OK, "err=%s detail=%s",
                     lvmps_err_name(err), m4_diag_detail(&diag));
            kc = m4_key_cell(task2, 0u);
            /* slow provider bind must be rejected under strict-hot */
            m4_prov_init(&slowp, "user.m4v.auth.slow.strict", 50u, LV_AUTH_SLOW, M4_PROV_ALLOW, 0, 0u);
            rr = m4_prov_binding(&slowp, kc, LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
            memset(&out, 0x5A, sizeof(out));
            err = fx2.model->bind_provider(fx2.model->ctx, &rr, &slowp.v1, NULL, &out, &diag);
            m4_check(&g_ctx, "strict_hot_rejects_slow_provider_binding",
                     err == LV_E_NOT_READY && diag.reason == LV_REASON_SLOW_PATH_DISALLOWED
                     && diag.detail != NULL && strcmp(diag.detail, "auth.provider_slow") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            /* fast provider still bindable and admits under strict-hot */
            m4_prov_init(&fastp, "user.m4v.auth.fast.strict", 51u, LV_AUTH_FAST, M4_PROV_ALLOW, 0, 0u);
            rr = m4_prov_binding(&fastp, kc, LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
            memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
            err = fx2.model->bind_provider(fx2.model->ctx, &rr, &fastp.v1, NULL, &out, &diag);
            m4_check(&g_ctx, "strict_hot_fast_provider_bind_ok", err == LV_OK,
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            if (err == LV_OK) {
                err = m4_fx_task_bind(&fx2, task2, task2, 0u, fastp.state.version, 0u,
                                      1u, 1u, LV_MODE_RESTRICTED, &ub, &diag);
                if (err == LV_OK) err = set_tuple(&fx2, task2, &vb, ub.auth_version, ub.binding_gen, ub.task_gen, &diag);
                if (err == LV_OK) err = gate_call(&fx2, task2, tA2, TT_A, &obs, &rep, &diag);
                m4_check(&g_ctx, "strict_hot_fast_provider_admits_once",
                         err == LV_OK && obs.calls == 1 && fastp.state.calls >= 1u,
                         "err=%s calls=%d prov_calls=%u detail=%s", lvmps_err_name(err),
                         obs.calls, fastp.state.calls, m4_diag_detail(&diag));
            }
        }
    }

    (void)g_faults;
    return m4_finish(&g_ctx);
}
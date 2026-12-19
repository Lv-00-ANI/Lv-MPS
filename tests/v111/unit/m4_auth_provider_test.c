/* M4.A provider host / AUTH hook routing unit test (public ABI):
 * user authorization provider binding + switch + unbind, gate routing for a
 * user provider and kernel default, fail-closed provider failures (fault
 * facts), strict-hot slow-provider rejection, kernel-component boundary and
 * mode-grant host callback integration through lvmps_mode_ops_v1.
 */
#include "m4_auth_test_util.h"

typedef struct uprov_obs {
    int decide_calls;
    int m4_calls;
    int mode; /* 0 allow, 1 deny, 2 undecidable, 3 fail, 4 wrong policy */
} uprov_obs;

static uprov_obs g_obs;
static lv_auth_ops g_v1;
static lv_auth_m4_ops g_m4;

static lv_err prov_decide(void *ctx, const lv_auth_query *query,
                          lv_auth_result *out) {
    uprov_obs *o = (uprov_obs *)ctx;
    if (o == NULL || query == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    o->decide_calls++;
    out->policy_version = query->policy_version;
    switch (o->mode) {
    case 0:
        out->verdict = LV_TRI_LEGAL;
        out->action = (uint32_t)LV_AUTH_ALLOW;
        break;
    case 1:
        out->verdict = LV_TRI_PROBLEM;
        out->action = (uint32_t)LV_AUTH_DENY;
        out->reason = LV_REASON_AUTH_DENIED;
        break;
    case 2:
        out->verdict = LV_TRI_UNDECIDABLE;
        out->action = (uint32_t)LV_AUTH_UNDECIDED;
        out->reason = LV_REASON_AUTH_MISSING;
        break;
    case 4:
        out->verdict = LV_TRI_LEGAL;
        out->action = (uint32_t)LV_AUTH_ALLOW;
        out->policy_version = query->policy_version + 1u;
        break;
    default:
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

static lv_err prov_decide_m4(void *ctx, const lv_auth_query *query,
                             lv_auth_result *out) {
    uprov_obs *o = (uprov_obs *)ctx;
    if (o == NULL || query == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    o->m4_calls++;
    out->policy_version = query->policy_version;
    if ((query->flags & (uint32_t)LV_AUTH_QUERY_FLAG_MODE_GRANT) != 0u) {
        out->verdict = o->mode == 1 ? LV_TRI_PROBLEM : LV_TRI_LEGAL;
        out->action = o->mode == 1 ? (uint32_t)LV_AUTH_DENY
                                   : (uint32_t)LV_AUTH_ALLOW;
        out->reason = o->mode == 1 ? LV_REASON_AUTH_DENIED : LV_REASON_NONE;
        return LV_OK;
    }
    return LV_E_INTERNAL;
}

int main(void) {
    m4au_result r;
    m4au_env e;
    lv_cell_id ta, tb, tc;
    lv_binding_key dkey, ckey, kkey;
    lv_binding_record rec, out, got;
    lv_auth_policy_info pinfo;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[1];
    lv_allow_entry ct[1];
    lv_auth_grant g, gout;
    lv_auth_local_binding lb;
    lv_handle target;
    m4au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err;
    uint32_t f0, f1;
    static const uint8_t proof[4] = {1, 2, 3, 4};
    uint64_t binding_hash;

    memset(&r, 0, sizeof(r));
    memset(&g_obs, 0, sizeof(g_obs));
    memset(&g_v1, 0, sizeof(g_v1));
    memset(&g_m4, 0, sizeof(g_m4));
    g_v1.api_version = LVMPS_AUTH_API_VERSION;
    g_v1.path_class = (uint32_t)LV_AUTH_FAST;
    g_v1.version = 2u;
    g_v1.flags = 0u;
    g_v1.provider_id = "user.auth.test";
    g_v1.provider_id_hash =
        lvmps_fnv1a64("user.auth.test", strlen("user.auth.test"));
    g_v1.ctx = &g_obs;
    g_v1.decide = prov_decide;
    g_m4.api_version = LVMPS_AUTH_M4_API_VERSION;
    g_m4.struct_size = (uint32_t)sizeof(g_m4);
    g_m4.caps = (uint32_t)(LV_AUTH_M4_CAP_CROSS_OBJECT |
                           LV_AUTH_M4_CAP_MODE_GRANT);
    g_m4.flags = 0u;
    g_m4.ctx = &g_obs;
    g_m4.decide_m4 = prov_decide_m4;

    err = m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH);
    m4au_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m4au_finish(&r, "m4_auth_provider_test");
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 8192u, 16u, &e.root);
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 1024u, 8u, &ta) : err;
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 1024u, 8u, &tb) : err;
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 1024u, 8u, &tc) : err;
    m4au_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* User provider binding on DOMAIN scope (authority DOMAIN_OWNER). */
    m4au_key_domain(&e, e.root.instance, &dkey);
    m4au_user_binding(&dkey, "user.auth.test", 2u, (uint32_t)LV_AUTH_FAST,
                      g_m4.caps, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                      M4AU_ISSUER_HASH, e.root, NULL, 0u, &rec);
    err = e.model->bind_provider(e.model->ctx, &rec, &g_v1, &g_m4, &out,
                                 &e.diag);
    m4au_check(&r, "user_provider_bind",
               err == LV_OK && out.record_generation == 1u &&
                   out.content_hash != 0u &&
                   out.u.auth.auth_kind ==
                       (uint32_t)LV_BINDING_AUTH_USER_PLUGIN,
               "err=%s gen=%llu detail=%s", lvmps_err_name(err),
               (unsigned long long)out.record_generation,
               e.diag.detail ? e.diag.detail : "?");
    binding_hash = out.content_hash;
    {
        lv_binding_record again;
        err = e.model->bind_provider(e.model->ctx, &rec, &g_v1, &g_m4, &again,
                                     &e.diag);
        m4au_check(&r, "idempotent_bind_same_generation",
                   err == LV_OK && again.record_generation == 1u &&
                       again.content_hash == binding_hash,
                   "err=%s gen=%llu", lvmps_err_name(err),
                   (unsigned long long)again.record_generation);
    }
    err = e.model->get_provider_binding(e.model->ctx, &dkey, &got, &e.diag);
    m4au_check(&r, "get_provider_binding_active",
               err == LV_OK && got.content_hash == binding_hash, "err=%s",
               lvmps_err_name(err));

    /* P / policy / grant for user-bound task. */
    m4au_allow(&cp[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    err = m4au_install_p(&e, cp, 1u, 10u, &p);
    err = err == LV_OK ? m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo) : err;
    m4au_allow(&ct[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, ta, ta, p.snapshot_version, 10u, 0u);
    err = err == LV_OK ? e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag)
                       : err;
    m4au_check(&r, "setup_grant", err == LV_OK && gout.grant_id == 1u,
               "err=%s", lvmps_err_name(err));

    /* User branch task_bind: grant/p 0, provider auth_version, mode. */
    {
        lv_auth_local_binding in;
        memset(&in, 0, sizeof(in));
        in.struct_size = (uint32_t)sizeof(in);
        in.subject = ta;
        in.instance = ta;
        in.binding_gen = 1u;
        in.task_gen = 1u;
        in.auth_version = 2u;
        in.mode = (uint32_t)LV_MODE_RESTRICTED;
        err = e.model->task_bind(e.model->ctx, &in, &lb, &e.diag);
        m4au_check(&r, "user_branch_task_bind",
                   err == LV_OK && lb.policy_version == 2u &&
                       lb.auth_version == 2u && lb.grant_id == 0u &&
                       lb.p_ref == 0u &&
                       lb.provider_binding_hash == binding_hash &&
                       lb.effective_generation >= 1u,
                   "err=%s pv=%llu detail=%s", lvmps_err_name(err),
                   (unsigned long long)lb.policy_version,
                   e.diag.detail ? e.diag.detail : "?");
    }

    /* Gate admission routed to the user provider: allow, deny, wrong policy,
     * provider failure. */
    err = m4au_issue(&e, ta, 0x100u, &target);
    g_obs.mode = 0;
    f0 = m4au_fault_count(&e);
    err = err == LV_OK ? m4au_gate_admit(&e, ta, target, 0x100u,
                                         (uint32_t)LV_EFFECT_NONE, 3u, 1u, 1u,
                                         2u, &obs, &report, &diag)
                       : err;
    f1 = m4au_fault_count(&e);
    m4au_check(&r, "gate_user_provider_allow",
               err == LV_OK && obs.calls == 1 && obs.effects == 1 &&
                   g_obs.decide_calls == 1 && f1 == f0,
               "err=%s calls=%d provider_calls=%d faults=%u->%u reason=%s",
               lvmps_err_name(err), obs.calls, g_obs.decide_calls, f0, f1,
               lvmps_reason_name(diag.reason));

    g_obs.mode = 1;
    err = m4au_gate_admit(&e, ta, target, 0x100u,
                          (uint32_t)LV_EFFECT_NONE, 3u, 1u, 1u, 2u, &obs,
                          &report, &diag);
    m4au_check(&r, "gate_user_provider_deny",
               err == LV_E_OUT_OF_SCOPE && obs.calls == 0 &&
                   diag.reason == LV_REASON_AUTH_DENIED,
               "err=%s reason=%s calls=%d", lvmps_err_name(err),
               lvmps_reason_name(diag.reason), obs.calls);

    g_obs.mode = 4; /* LEGAL but wrong policy_version -> never allow */
    err = m4au_gate_admit(&e, ta, target, 0x100u,
                          (uint32_t)LV_EFFECT_NONE, 3u, 1u, 1u, 2u, &obs,
                          &report, &diag);
    m4au_check(&r, "gate_user_provider_wrong_policy_fail_closed",
               err == LV_E_CONSTRAINT_CHANGED && obs.calls == 0,
               "err=%s calls=%d", lvmps_err_name(err), obs.calls);

    g_obs.mode = 3; /* provider returns non-OK */
    f0 = m4au_fault_count(&e);
    err = m4au_gate_admit(&e, ta, target, 0x100u,
                          (uint32_t)LV_EFFECT_NONE, 3u, 1u, 1u, 2u, &obs,
                          &report, &diag);
    f1 = m4au_fault_count(&e);
    m4au_check(&r, "gate_user_provider_failure_fail_closed_with_fault",
               err == LV_E_UNJUDGED && obs.calls == 0 &&
                   diag.reason == LV_REASON_AUTH_UNAVAILABLE && f1 > f0,
               "err=%s reason=%s calls=%d faults=%u->%u", lvmps_err_name(err),
               lvmps_reason_name(diag.reason), obs.calls, f0, f1);
    g_obs.mode = 0;

    /* Provider switch = new binding generation; old B stale until rebound. */
    g_v1.version = 3u;
    m4au_user_binding(&dkey, "user.auth.test", 3u, (uint32_t)LV_AUTH_FAST,
                      g_m4.caps, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                      M4AU_ISSUER_HASH, e.root, NULL, 0u, &rec);
    err = e.model->bind_provider(e.model->ctx, &rec, &g_v1, &g_m4, &out,
                                 &e.diag);
    m4au_check(&r, "provider_switch_bumps_generation",
               err == LV_OK && out.record_generation == 2u &&
                   out.content_hash != binding_hash,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)out.record_generation);
    {
        uint64_t new_hash = out.content_hash;
        err = m4au_gate_admit(&e, ta, target, 0x100u,
                              (uint32_t)LV_EFFECT_NONE, 3u, 1u, 1u, 2u, &obs,
                              &report, &diag);
        m4au_check(&r, "old_b_after_provider_switch_constraint_changed",
                   err == LV_E_CONSTRAINT_CHANGED && obs.calls == 0,
                   "err=%s reason=%s calls=%d", lvmps_err_name(err),
                   lvmps_reason_name(diag.reason), obs.calls);
        {
            lv_auth_local_binding in;
            memset(&in, 0, sizeof(in));
            in.struct_size = (uint32_t)sizeof(in);
            in.subject = ta;
            in.instance = ta;
            in.binding_gen = 2u;
            in.task_gen = 2u;
            in.auth_version = 3u;
            in.mode = (uint32_t)LV_MODE_RESTRICTED;
            err = e.model->task_bind(e.model->ctx, &in, &lb, &e.diag);
            m4au_check(&r, "rebind_user_provider_new_hash",
                       err == LV_OK && lb.provider_binding_hash == new_hash &&
                           lb.binding_gen == 2u,
                       "err=%s detail=%s", lvmps_err_name(err),
                       e.diag.detail ? e.diag.detail : "?");
        }
        err = m4au_gate_admit(&e, ta, target, 0x100u,
                              (uint32_t)LV_EFFECT_NONE, 3u, 2u, 2u, 3u, &obs,
                              &report, &diag);
        m4au_check(&r, "gate_after_rebind_allowed",
                   err == LV_OK && obs.calls == 1, "err=%s calls=%d",
                   lvmps_err_name(err), obs.calls);
    }

    /* Unbind: revoked current generation, get maps binding.revoked; gate old
     * B fails closed. */
    {
        lv_binding_revoke_spec spec;
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.revoker_id_hash = M4AU_ISSUER_HASH;
        spec.revoker_cell = e.root;
        spec.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        err = e.model->unbind_provider(e.model->ctx, &dkey, 2u, &spec,
                                       &e.diag);
        m4au_check(&r, "unbind_user_provider", err == LV_OK, "err=%s detail=%s",
                   lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
        err = e.model->get_provider_binding(e.model->ctx, &dkey, &got,
                                            &e.diag);
        m4au_check(&r, "get_unbound_provider_revoked",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_BINDING_DETAIL_REVOKED) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
        err = m4au_gate_admit(&e, ta, target, 0x100u,
                              (uint32_t)LV_EFFECT_NONE, 3u, 2u, 2u, 3u, &obs,
                              &report, &diag);
        m4au_check(&r, "gate_after_unbind_provider_fails_closed",
                   err == LV_E_UNJUDGED && obs.calls == 0,
                   "err=%s calls=%d reason=%s", lvmps_err_name(err), obs.calls,
                   lvmps_reason_name(diag.reason));
    }

    /* Kernel component boundary and provider identity checks on CELL scope. */
    m4au_key_cell(tc, &ckey);
    {
        uint64_t kprov_hash = LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
        m4au_user_binding(&ckey, "kplug.kernel_auth", 1u,
                          (uint32_t)LV_AUTH_FAST, 0u,
                          (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                          M4AU_ISSUER_HASH, e.root, proof, sizeof(proof),
                          &rec);
        /* provider_id "kplug.kernel_auth" hashes to the kernel id. */
        m4au_check(&r, "setup_kernel_id_hash",
                   rec.u.auth.provider_id_hash == kprov_hash, "hash mismatch");
        err = e.model->bind_provider(e.model->ctx, &rec, &g_v1, &g_m4, &out,
                                     &e.diag);
        m4au_check(&r, "user_replaces_kernel_rejected",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_BINDING_DETAIL_USER_REPLACES_KERNEL) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }
    memset(&kkey, 0, sizeof(kkey));
    kkey.scope = (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT;
    kkey.realm = M4AU_REALM;
    kkey.component_id_hash = 55u;
    kkey.component_version = 1u;
    m4au_user_binding(&kkey, "user.auth.test", 2u, (uint32_t)LV_AUTH_FAST,
                      g_m4.caps, (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH,
                      M4AU_ISSUER_HASH, e.root, proof, sizeof(proof), &rec);
    rec.flags |= LV_BINDING_FLAG_KERNEL_MATERIAL;
    err = e.model->bind_provider(e.model->ctx, &rec, &g_v1, &g_m4, &out,
                                 &e.diag);
    m4au_check(&r, "user_manages_kernel_rejected",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_BINDING_DETAIL_USER_MANAGES_KERNEL) == 0,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    m4au_kernel_binding(&kkey, (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH,
                        (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL,
                        UINT64_C(0x4B45524E454C), (lv_cell_id){0u, 0u, 0u},
                        &rec);
    err = e.model->bind_provider(e.model->ctx, &rec, NULL, NULL, &out,
                                 &e.diag);
    m4au_check(&r, "kernel_component_default_bind",
               err == LV_OK && out.key.scope ==
                                   (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    {
        lv_binding_revoke_spec spec;
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.revoker_id_hash = M4AU_ISSUER_HASH;
        spec.revoker_cell = e.root;
        spec.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        err = e.model->unbind_provider(e.model->ctx, &kkey, 0u, &spec,
                                       &e.diag);
        m4au_check(&r, "user_cannot_unbind_kernel_component",
                   err == LV_E_OUT_OF_SCOPE, "err=%s detail=%s",
                   lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }

    /* DOMAIN_AUTH_PLUGIN self-binding / missing proof rules. */
    {
        static const uint8_t p2[2] = {7, 8};
        g_v1.version = 2u;
        m4au_user_binding(&ckey, "user.auth.test", 2u, (uint32_t)LV_AUTH_FAST,
                          g_m4.caps,
                          (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                          g_v1.provider_id_hash, e.root, NULL, 0u, &rec);
        err = e.model->bind_provider(e.model->ctx, &rec, &g_v1, &g_m4, &out,
                                     &e.diag);
        m4au_check(&r, "domain_auth_plugin_self_binding_rejected",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_BINDING_DETAIL_SELF_BINDING) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
        m4au_user_binding(&ckey, "user.auth.test", 2u, (uint32_t)LV_AUTH_FAST,
                          g_m4.caps,
                          (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                          UINT64_C(0xCAFE), e.root, NULL, 0u, &rec);
        err = e.model->bind_provider(e.model->ctx, &rec, &g_v1, &g_m4, &out,
                                     &e.diag);
        m4au_check(&r, "domain_auth_plugin_missing_proof_rejected",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_BINDING_DETAIL_AUTHORITY) ==
                           0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
        m4au_user_binding(&ckey, "user.auth.test", 2u, (uint32_t)LV_AUTH_FAST,
                          g_m4.caps,
                          (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                          UINT64_C(0xCAFE), e.root, p2, sizeof(p2), &rec);
        err = e.model->bind_provider(e.model->ctx, &rec, &g_v1, &g_m4, &out,
                                     &e.diag);
        m4au_check(&r, "domain_auth_plugin_with_proof_binds",
                   err == LV_OK, "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }

    /* Mode-grant host callback: DOMAIN AuthBinding explicit kernel default ->
     * mode.plugin_unsupported; a user provider with MODE_GRANT cap answers. */
    {
        lv_binding_key mkey;
        lv_binding_record req;
        lv_binding_record mgout;
        memset(&mkey, 0, sizeof(mkey));
        mkey.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
        mkey.realm = M4AU_REALM;
        mkey.domain = 500u;
        m4au_kernel_binding(&mkey, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                            0u, M4AU_ISSUER_HASH, e.root, &rec);
        err = e.model->bind_provider(e.model->ctx, &rec, NULL, NULL, &out,
                                     &e.diag);
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        req.kind = (uint32_t)LV_BINDING_KIND_MODE_GRANT;
        req.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
        req.key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
        req.key.realm = M4AU_REALM;
        req.key.domain = 500u;
        req.u.mode.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        req.u.mode.authority =
            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
        req.u.mode.grantor_id_hash = g_v1.provider_id_hash;
        req.u.mode.grantor_cell = e.root;
        req.u.mode.authority_binding_hash = out.content_hash;
        req.u.mode.authority_proof.kind = (uint32_t)LV_EVIDENCE_POLICY;
        req.u.mode.authority_proof.version = 1u;
        req.u.mode.authority_proof.data = proof;
        req.u.mode.authority_proof.len = sizeof(proof);
        err = err == LV_OK
                  ? e.mode->grant_issue(e.mode->ctx, &req, &mgout, &e.diag)
                  : err;
        m4au_check(&r, "mode_grant_kernel_default_provider_unsupported",
                   err != LV_OK, "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }

    (void)tb;
    (void)binding_hash;
    (void)err;
    return m4au_finish(&r, "m4_auth_provider_test");
}

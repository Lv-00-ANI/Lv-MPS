/* M4.B unit (L0-M4-09 end-to-end through the REAL wrapper + real auth host):
 * a user-provider AuthBinding is installed through kplug_kernel_auth's model
 * ops (bind_provider), a DOMAIN_AUTH_PLUGIN ModeGrant is issued and an
 * unrestricted Cell is created; then the AuthBinding is unbound/replaced and
 * the old ModeGrant must fail closed on grant_check/cell_mode and at the gate
 * (mode hook + auth hook), rebinding never revives the old grant, and only a
 * new grant_issue after rebinding restores mode.
 */
#include "unit/m4_modes_test_util.h"

static int g_decide_calls;

static lv_err fake_decide(void *ctx, const lv_auth_query *query,
                          lv_auth_result *out) {
    (void)ctx;
    g_decide_calls++;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->policy_version = query != NULL ? query->policy_version : 0u;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 1u;
    return LV_OK;
}

static const lv_auth_ops g_provider_v1 = {
    LVMPS_AUTH_API_VERSION, (uint32_t)LV_AUTH_FAST, 1u, 0u,
    "user.auth.fake.m4m", UINT64_C(0), NULL, fake_decide, NULL};

static const lv_auth_m4_ops g_provider_m4 = {
    LVMPS_AUTH_M4_API_VERSION, (uint32_t)sizeof(lv_auth_m4_ops),
    (uint32_t)(LV_AUTH_M4_CAP_MODE_GRANT | LV_AUTH_M4_CAP_CROSS_OBJECT),
    0u, NULL, fake_decide};

static lv_err m4rw_bind(m4mu_env *e, const lv_kernel_auth_model_ops *mops,
                        uint64_t domain, uint32_t pver,
                        const lv_auth_ops *v1, const lv_auth_m4_ops *m4,
                        lv_binding_record *out) {
    lv_binding_record req;
    lv_diag d;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.kind = (uint32_t)LV_BINDING_KIND_AUTH_BINDING;
    req.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    req.key = m4mu_key_domain(M4MU_REALM, domain);
    req.u.auth.auth_kind = (uint32_t)LV_BINDING_AUTH_USER_PLUGIN;
    req.u.auth.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    req.u.auth.provider_path_class = (uint32_t)v1->path_class;
    req.u.auth.provider_api_version = v1->api_version;
    req.u.auth.provider_version = pver;
    req.u.auth.provider_caps = m4 != NULL ? m4->caps : 0u;
    req.u.auth.provider_id_hash = v1->provider_id_hash;
    req.u.auth.issuer_id_hash = UINT64_C(0xA1B2C3D4E5F60718);
    lvmps_diag_clear(&d);
    memset(out, 0, sizeof(*out));
    return mops->bind_provider(mops->ctx, &req, v1, m4, out, &d);
}

static lv_err m4rw_unbind(const lv_kernel_auth_model_ops *mops,
                          uint64_t domain, uint64_t issuer_hash) {
    lv_binding_key key = m4mu_key_domain(M4MU_REALM, domain);
    lv_binding_revoke_spec spec;
    lv_diag d;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.revoker_id_hash = issuer_hash;
    spec.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    lvmps_diag_clear(&d);
    return mops->unbind_provider(mops->ctx, &key, 0u, &spec, &d);
}

int main(void) {
    m4mu_env e;
    m4mu_result r = {0, 0};
    lv_kernel_auth_model_ops *mops = NULL;
    lv_auth_ops v1;
    lv_auth_ops v1v2;
    lv_cell_id root, p, u;
    lv_binding_key kd;
    lv_binding_record brec, brec2, req, out, got;
    lv_mode_check_result cr;
    void *sym = NULL;
    uint64_t issuer_hash = UINT64_C(0xA1B2C3D4E5F60718);
    uint64_t owner_id = UINT64_C(0xD0D0D0D0D0D0D0D0);
    static const uint8_t proof[8] = {'o', 'w', 'n', 'e', 'r', 'b', 'a', 's'};
    lv_err err;

    err = m4mu_start_wrapper(&e, 0u);
    if (err != LV_OK) {
        printf("FAIL wrapper start err=%u\n", err);
        return 1;
    }
    err = lvmps_plugin_loader_resolve(e.loader, e.rec.load_id,
                                      "lvmps_kernel_auth_model_ops_v1", &sym);
    m4mu_check(&r, "model_ops_resolved", err == LV_OK && sym != NULL,
               "err=%u", err);
    if (err != LV_OK || sym == NULL) {
        (void)m4mu_stop(&e);
        return m4mu_finish(&r, "m4_modes_revalidate_wrapper");
    }
    {
        lv_kernel_auth_model_ops *(*entry)(void) = NULL;
        memcpy(&entry, &sym, sizeof(entry));
        mops = entry();
    }
    m4mu_check(&r, "model_ops_valid",
               mops != NULL &&
                   mops->api_version == LVMPS_KERNEL_AUTH_MODEL_API_VERSION,
               "mops=%p", (void *)mops);

    /* Fake provider ops: static structs with matching id hash. */
    v1 = g_provider_v1;
    v1.provider_id_hash = lvmps_fnv1a64(v1.provider_id, strlen(v1.provider_id));
    v1v2 = v1;
    v1v2.version = 2u;

    (void)m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root);
    (void)m4mu_add_restricted(&e, root, &p);
    kd = m4mu_key_domain(M4MU_REALM, root.instance);
    err = m4rw_bind(&e, mops, root.instance, 1u, &v1, &g_provider_m4, &brec);
    m4mu_check(&r, "auth_binding_installed",
               err == LV_OK && brec.content_hash != 0u,
               "err=%u hash=%llx", err, (unsigned long long)brec.content_hash);
    if (err != LV_OK) {
        (void)m4mu_stop(&e);
        return m4mu_finish(&r, "m4_modes_revalidate_wrapper");
    }

    m4mu_fill_grant(&req, kd,
                    (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                    v1.provider_id_hash, (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u,
                    brec.content_hash, proof, sizeof(proof), 0u, 0u);
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
    m4mu_check(&r, "plugin_grant_issued_via_real_host",
               err == LV_OK && out.record_generation == 1u &&
                   out.u.mode.authority_binding_hash == brec.content_hash,
               "err=%u gen=%llu detail=%s", err,
               (unsigned long long)out.record_generation,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_add_unrestricted(&e, p, &kd, 1u, &u);
    m4mu_check(&r, "cell_created_with_plugin_grant", err == LV_OK,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "cell_mode_active_with_binding",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
               "err=%u state=%u", err, cr.state);

    /* ---- unbind the AuthBinding: old grant/cell must fail closed ---- */
    err = m4rw_unbind(mops, root.instance, issuer_hash);
    m4mu_check(&r, "auth_binding_unbound", err == LV_OK, "err=%u", err);
    err = m4mu_grant_check(&e, &kd, NULL, &cr);
    m4mu_check(&r, "unbind_grant_check_fails_closed",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0 &&
                   cr.state == LV_BINDING_STATE_REVOKED,
               "err=%u detail=%s state=%u", err,
               e.diag.detail ? e.diag.detail : "-", cr.state);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "unbind_cell_mode_fails_closed",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    memset(&got, 0, sizeof(got));
    err = e.ops->grant_get(e.ops->ctx, &kd, &got, &e.diag);
    m4mu_check(&r, "unbind_grant_get_revoked",
               err == LV_E_OUT_OF_SCOPE && got.record_generation == 2u &&
                   (got.flags & LV_BINDING_FLAG_REVOKED) != 0u,
               "err=%u gen=%llu", err,
               (unsigned long long)got.record_generation);

    /* ---- rebind with a new provider version: old grant must not revive ---- */
    err = m4rw_bind(&e, mops, root.instance, 2u, &v1v2, &g_provider_m4,
                    &brec2);
    m4mu_check(&r, "auth_binding_rebound_v2",
               err == LV_OK && brec2.content_hash != 0u &&
                   brec2.content_hash != brec.content_hash,
               "err=%u hash=%llx", err,
               (unsigned long long)brec2.content_hash);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "rebind_does_not_revive_old_grant",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    /* re-grant against the new binding -> OK */
    m4mu_fill_grant(&req, kd,
                    (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                    v1.provider_id_hash, (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u,
                    brec2.content_hash, proof, sizeof(proof), 0u, 0u);
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
    m4mu_check(&r, "regrant_after_rebind_ok",
               err == LV_OK && out.record_generation == 3u &&
                   out.u.mode.authority_binding_hash == brec2.content_hash,
               "err=%u gen=%llu detail=%s", err,
               (unsigned long long)out.record_generation,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "regrant_cell_mode_active",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
               "err=%u state=%u detail=%s", err, cr.state,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_grant_check(&e, &kd, NULL, &cr);
    m4mu_check(&r, "regrant_grant_check_active",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE &&
                   cr.grant_generation == 3u,
               "err=%u state=%u gen=%llu", err, cr.state,
               (unsigned long long)cr.grant_generation);
    (void)owner_id;
    (void)m4mu_stop(&e);
    return m4mu_finish(&r, "m4_modes_revalidate_wrapper");
}

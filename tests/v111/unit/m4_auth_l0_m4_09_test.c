/* M4 L0-M4-09 unit test: DOMAIN_AUTH_PLUGIN ModeGrants must not survive
 * AuthBinding removal/replacement/expiry; rebinding never revives old grants;
 * explicit re-grant (new generation, new binding hash) is required.
 * Public ABI only: auth ops + mode ops via the real kplug_kernel_auth wrapper.
 */
#define _DEFAULT_SOURCE
#include "m4_auth_test_util.h"

static int g_calls;
static lv_auth_ops g_v1;
static lv_auth_m4_ops g_m4;

static lv_err prov_decide(void *ctx, const lv_auth_query *query,
                          lv_auth_result *out) {
    (void)ctx;
    memset(out, 0, sizeof(*out));
    g_calls++;
    out->verdict = LV_TRI_LEGAL;
    out->action = (uint32_t)LV_AUTH_ALLOW;
    out->policy_version = query->policy_version;
    return LV_OK;
}

static lv_err prov_decide_m4(void *ctx, const lv_auth_query *query,
                             lv_auth_result *out) {
    (void)ctx;
    memset(out, 0, sizeof(*out));
    g_calls++;
    out->verdict = LV_TRI_LEGAL;
    out->action = (uint32_t)LV_AUTH_ALLOW;
    out->policy_version = query->policy_version;
    return LV_OK;
}

static void fill_grant(lv_binding_record *req, const lv_binding_key *dkey,
                       uint64_t authority_binding_hash, uint64_t grantor_hash,
                       const uint8_t *proof, size_t proof_len) {
    memset(req, 0, sizeof(*req));
    req->struct_size = (uint32_t)sizeof(*req);
    req->kind = (uint32_t)LV_BINDING_KIND_MODE_GRANT;
    req->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    req->key = *dkey;
    req->u.mode.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    req->u.mode.authority =
        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
    req->u.mode.scope_flags = (uint32_t)LV_MODE_SCOPE_FLAG_DOMAIN_SUBTREE;
    req->u.mode.subject_relation = (uint32_t)LV_MODE_SUBJECT_REL_NONE;
    req->u.mode.grantor_id_hash = grantor_hash;
    req->u.mode.grantor_cell = (lv_cell_id){0u, 0u, 0u};
    req->u.mode.authority_binding_hash = authority_binding_hash;
    req->u.mode.parent_grant_generation = 0u;
    req->u.mode.authority_proof.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req->u.mode.authority_proof.version = 1u;
    req->u.mode.authority_proof.data = proof;
    req->u.mode.authority_proof.len = proof_len;
}

static lv_err bind_prov(m4au_env *e, const lv_binding_key *dkey,
                        uint32_t version, const uint8_t *proof,
                        size_t proof_len, lv_binding_record *out) {
    lv_binding_record rec;
    g_v1.version = version;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    rec.kind = (uint32_t)LV_BINDING_KIND_AUTH_BINDING;
    rec.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec.key = *dkey;
    rec.u.auth.auth_kind = (uint32_t)LV_BINDING_AUTH_USER_PLUGIN;
    rec.u.auth.authority =
        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
    rec.u.auth.provider_path_class = (uint32_t)LV_AUTH_FAST;
    rec.u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    rec.u.auth.provider_version = version;
    rec.u.auth.provider_caps = g_m4.caps;
    rec.u.auth.provider_id_hash = g_v1.provider_id_hash;
    rec.u.auth.issuer_id_hash = UINT64_C(0xCAFE);
    rec.u.auth.issuer_cell = e->root;
    rec.u.auth.authority_proof.kind = (uint32_t)LV_EVIDENCE_POLICY;
    rec.u.auth.authority_proof.version = 1u;
    rec.u.auth.authority_proof.data = (const uint8_t *)proof;
    rec.u.auth.authority_proof.len = proof_len;
    return e->model->bind_provider(e->model->ctx, &rec, &g_v1, &g_m4, out,
                                   &e->diag);
}

static void init_ops(void) {
    memset(&g_v1, 0, sizeof(g_v1));
    memset(&g_m4, 0, sizeof(g_m4));
    g_v1.api_version = LVMPS_AUTH_API_VERSION;
    g_v1.path_class = (uint32_t)LV_AUTH_FAST;
    g_v1.version = 2u;
    g_v1.provider_id = "user.mode.auth";
    g_v1.provider_id_hash =
        lvmps_fnv1a64("user.mode.auth", strlen("user.mode.auth"));
    g_v1.decide = prov_decide;
    g_m4.api_version = LVMPS_AUTH_M4_API_VERSION;
    g_m4.struct_size = (uint32_t)sizeof(g_m4);
    g_m4.caps = (uint32_t)(LV_AUTH_M4_CAP_CROSS_OBJECT |
                           LV_AUTH_M4_CAP_MODE_GRANT);
    g_m4.decide_m4 = prov_decide_m4;
}

int main(void) {
    m4au_result r;
    m4au_env e;
    lv_binding_key dkey;
    lv_binding_record rec, bout, mg, mg2;
    lv_mode_check_result chk;
    lv_cell_spec cspec;
    lv_cell_id ucell;
    lv_mono_time now;
    lv_err err;
    static const uint8_t proof[4] = {1, 2, 3, 4};
    uint64_t gen_first, hash_first, gen_second;
    lv_binding_revoke_spec spec;

    memset(&r, 0, sizeof(r));
    init_ops();
    err = m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH);
    m4au_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m4au_finish(&r, "m4_auth_l0_m4_09_test");
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 8192u, 16u, &e.root);
    m4au_key_domain(&e, e.root.instance, &dkey);
    m4au_check(&r, "setup_cell", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* 1. Bind user auth provider (DOMAIN, DOMAIN_AUTH_PLUGIN authority). */
    err = bind_prov(&e, &dkey, 2u, proof, sizeof(proof), &bout);
    m4au_check(&r, "bind_domain_auth_plugin",
               err == LV_OK && bout.record_generation == 1u &&
                   bout.content_hash != 0u,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    /* 2. Issue a DOMAIN_AUTH_PLUGIN ModeGrant pinned to that binding. */
    fill_grant(&rec, &dkey, bout.content_hash, g_v1.provider_id_hash, proof,
               sizeof(proof));
    err = e.mode->grant_issue(e.mode->ctx, &rec, &mg, &e.diag);
    gen_first = mg.record_generation;
    hash_first = mg.content_hash;
    m4au_check(&r, "grant_issue_domain_auth_plugin",
               err == LV_OK && mg.record_generation >= 1u &&
                   mg.content_hash != 0u && mg.key.scope ==
                       (uint32_t)LV_BINDING_SCOPE_DOMAIN,
               "err=%s gen=%llu detail=%s", lvmps_err_name(err),
               (unsigned long long)mg.record_generation,
               e.diag.detail ? e.diag.detail : "?");
    memset(&chk, 0, sizeof(chk));
    chk.struct_size = (uint32_t)sizeof(chk);
    err = e.mode->grant_check(e.mode->ctx, &dkey, NULL, &chk, &e.diag);
    m4au_check(&r, "grant_check_active_initial",
               err == LV_OK && chk.state == LV_BINDING_STATE_ACTIVE &&
                   chk.mode == (uint32_t)LV_MODE_UNRESTRICTED,
               "err=%s state=%u mode=%u", lvmps_err_name(err), chk.state,
               chk.mode);

    /* 3. Create an unrestricted cell under the domain with that grant. */
    memset(&cspec, 0, sizeof(cspec));
    cspec.parent = e.root;
    cspec.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    cspec.max_inflight = 4u;
    cspec.quota_units = 64u;
    err = e.mode->cell_add(e.mode->ctx, e.cells, &cspec, &dkey, 0u, &ucell,
                           &e.diag);
    m4au_check(&r, "cell_add_unrestricted",
               err == LV_OK && lvmps_cell_id_valid(ucell), "err=%s detail=%s",
               lvmps_err_name(err), e.diag.detail ? e.diag.detail : "?");
    memset(&chk, 0, sizeof(chk));
    chk.struct_size = (uint32_t)sizeof(chk);
    err = e.mode->cell_mode(e.mode->ctx, &ucell, &chk, &e.diag);
    m4au_check(&r, "cell_mode_active_initial",
               err == LV_OK && chk.state == LV_BINDING_STATE_ACTIVE &&
                   chk.mode == (uint32_t)LV_MODE_UNRESTRICTED,
               "err=%s state=%u", lvmps_err_name(err), chk.state);

    /* 4. Replace the provider binding (version 3): the old grant must be
     * invalidated by the auth-host notification, without any intervening
     * control-path call on the mode service. */
    err = bind_prov(&e, &dkey, 3u, proof, sizeof(proof), &bout);
    m4au_check(&r, "bind_provider_replaced",
               err == LV_OK && bout.record_generation == 2u &&
                   bout.content_hash != hash_first,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)bout.record_generation);
    err = e.mode->grant_get(e.mode->ctx, &dkey, &mg2, &e.diag);
    m4au_check(&r, "old_grant_revoked_immediately_after_rebind",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_BINDING_DETAIL_REVOKED) == 0,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    memset(&chk, 0, sizeof(chk));
    chk.struct_size = (uint32_t)sizeof(chk);
    err = e.mode->grant_check(e.mode->ctx, &dkey, NULL, &chk, &e.diag);
    m4au_check(&r, "old_grant_check_fails_after_rebind",
               err != LV_OK && chk.state == LV_BINDING_STATE_REVOKED,
               "err=%s state=%u", lvmps_err_name(err), chk.state);
    memset(&chk, 0, sizeof(chk));
    chk.struct_size = (uint32_t)sizeof(chk);
    err = e.mode->cell_mode(e.mode->ctx, &ucell, &chk, &e.diag);
    m4au_check(&r, "old_cell_mode_fails_after_rebind",
               err != LV_OK && chk.state == LV_BINDING_STATE_REVOKED,
               "err=%s state=%u", lvmps_err_name(err), chk.state);
    {
        lv_cell_id extra;
        lv_err e2 = e.mode->cell_add(e.mode->ctx, e.cells, &cspec, &dkey,
                                     gen_first, &extra, &e.diag);
        m4au_check(&r, "old_grant_cannot_create_new_cell", e2 != LV_OK,
                   "err=%s detail=%s", lvmps_err_name(e2),
                   e.diag.detail ? e.diag.detail : "?");
    }

    /* 5. Re-grant with the new binding hash: new generation becomes ACTIVE;
     * the old revoked generation stays in history (no revival). */
    fill_grant(&rec, &dkey, bout.content_hash, g_v1.provider_id_hash, proof,
               sizeof(proof));
    err = e.mode->grant_issue(e.mode->ctx, &rec, &mg, &e.diag);
    gen_second = mg.record_generation;
    m4au_check(&r, "regrant_after_rebind_active",
               err == LV_OK && gen_second > gen_first &&
                   mg.content_hash != hash_first,
               "err=%s gen=%llu->%llu detail=%s", lvmps_err_name(err),
               (unsigned long long)gen_first,
               (unsigned long long)gen_second,
               e.diag.detail ? e.diag.detail : "?");
    memset(&chk, 0, sizeof(chk));
    chk.struct_size = (uint32_t)sizeof(chk);
    err = e.mode->grant_check(e.mode->ctx, &dkey, NULL, &chk, &e.diag);
    m4au_check(&r, "grant_check_active_after_regrant",
               err == LV_OK && chk.state == LV_BINDING_STATE_ACTIVE &&
                   chk.grant_generation == gen_second,
               "err=%s state=%u gen=%llu", lvmps_err_name(err), chk.state,
               (unsigned long long)chk.grant_generation);
    memset(&chk, 0, sizeof(chk));
    chk.struct_size = (uint32_t)sizeof(chk);
    err = e.mode->cell_mode(e.mode->ctx, &ucell, &chk, &e.diag);
    m4au_check(&r, "old_cell_mode_active_after_regrant",
               err == LV_OK && chk.state == LV_BINDING_STATE_ACTIVE &&
                   chk.grant_generation == gen_second,
               "err=%s state=%u gen=%llu", lvmps_err_name(err), chk.state,
               (unsigned long long)chk.grant_generation);

    /* 6. Unbind the provider binding: the new grant is invalidated; re-grant
     * requires a provider binding again. */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.revoker_id_hash = UINT64_C(0xCAFE);
    spec.revoker_cell = e.root;
    spec.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
    err = e.model->unbind_provider(e.model->ctx, &dkey, 2u, &spec, &e.diag);
    m4au_check(&r, "unbind_provider_ok", err == LV_OK, "err=%s detail=%s",
               lvmps_err_name(err), e.diag.detail ? e.diag.detail : "?");
    memset(&chk, 0, sizeof(chk));
    chk.struct_size = (uint32_t)sizeof(chk);
    err = e.mode->grant_check(e.mode->ctx, &dkey, NULL, &chk, &e.diag);
    m4au_check(&r, "grant_check_fails_after_unbind",
               err != LV_OK && chk.state == LV_BINDING_STATE_REVOKED,
               "err=%s state=%u", lvmps_err_name(err), chk.state);
    memset(&chk, 0, sizeof(chk));
    chk.struct_size = (uint32_t)sizeof(chk);
    err = e.mode->cell_mode(e.mode->ctx, &ucell, &chk, &e.diag);
    m4au_check(&r, "cell_mode_fails_after_unbind",
               err != LV_OK && chk.state == LV_BINDING_STATE_REVOKED,
               "err=%s state=%u", lvmps_err_name(err), chk.state);
    {
        lv_err e2 = e.mode->grant_issue(e.mode->ctx, &rec, &mg2, &e.diag);
        m4au_check(&r, "regrant_without_binding_rejected", e2 != LV_OK,
                   "err=%s detail=%s", lvmps_err_name(e2),
                   e.diag.detail ? e.diag.detail : "?");
    }

    /* 7. Time-bound binding: after expiry the old grant fails closed (lazy
     * revalidation through the auth host's binding status). */
    {
        lv_binding_record erec;
        lv_mono_time exp;
        if (lvmps_clock_mono(&now) != LV_OK) {
            now.ns = 0u;
            now.boot_generation = e.boot_gen;
        }
        exp.ns = now.ns + UINT64_C(120000000);
        exp.boot_generation = now.boot_generation;
        g_v1.version = 4u;
        memset(&erec, 0, sizeof(erec));
        erec.struct_size = (uint32_t)sizeof(erec);
        erec.kind = (uint32_t)LV_BINDING_KIND_AUTH_BINDING;
        erec.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
        erec.key = dkey;
        erec.expires_at_ns = exp.ns;
        erec.boot_generation = exp.boot_generation;
        erec.u.auth.auth_kind = (uint32_t)LV_BINDING_AUTH_USER_PLUGIN;
        erec.u.auth.authority =
            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
        erec.u.auth.provider_path_class = (uint32_t)LV_AUTH_FAST;
        erec.u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
        erec.u.auth.provider_version = 4u;
        erec.u.auth.provider_caps = g_m4.caps;
        erec.u.auth.provider_id_hash = g_v1.provider_id_hash;
        erec.u.auth.issuer_id_hash = UINT64_C(0xCAFE);
        erec.u.auth.issuer_cell = e.root;
        erec.u.auth.authority_proof.kind = (uint32_t)LV_EVIDENCE_POLICY;
        erec.u.auth.authority_proof.version = 1u;
        erec.u.auth.authority_proof.data = proof;
        erec.u.auth.authority_proof.len = sizeof(proof);
        err = e.model->bind_provider(e.model->ctx, &erec, &g_v1, &g_m4,
                                     &bout, &e.diag);
        fill_grant(&rec, &dkey, bout.content_hash, g_v1.provider_id_hash,
                   proof, sizeof(proof));
        err = err == LV_OK ? e.mode->grant_issue(e.mode->ctx, &rec, &mg2,
                                                 &e.diag)
                           : err;
        memset(&chk, 0, sizeof(chk));
        chk.struct_size = (uint32_t)sizeof(chk);
        err = err == LV_OK
                  ? e.mode->grant_check(e.mode->ctx, &dkey, NULL, &chk,
                                        &e.diag)
                  : err;
        m4au_check(&r, "time_bound_binding_grant_active_before_expiry",
                   err == LV_OK && chk.state == LV_BINDING_STATE_ACTIVE,
                   "err=%s state=%u detail=%s", lvmps_err_name(err), chk.state,
                   e.diag.detail ? e.diag.detail : "?");
        usleep(180000u);
        memset(&chk, 0, sizeof(chk));
        chk.struct_size = (uint32_t)sizeof(chk);
        err = e.mode->grant_check(e.mode->ctx, &dkey, NULL, &chk, &e.diag);
        /* The mode service caps a DOMAIN_AUTH_PLUGIN grant's expiry at the
         * binding's expiry: after the binding expires the grant itself is
         * EXPIRED (E_LEASE_EXPIRED) or REVOKED; either is fail-closed. */
        m4au_check(&r, "expired_binding_grant_fails_closed",
                   err != LV_OK &&
                       (chk.state == LV_BINDING_STATE_REVOKED ||
                        chk.state == LV_BINDING_STATE_EXPIRED),
                   "err=%s state=%u", lvmps_err_name(err), chk.state);
        memset(&chk, 0, sizeof(chk));
        chk.struct_size = (uint32_t)sizeof(chk);
        err = e.mode->cell_mode(e.mode->ctx, &ucell, &chk, &e.diag);
        m4au_check(&r, "expired_binding_cell_mode_fails_closed",
                   err != LV_OK &&
                       (chk.state == LV_BINDING_STATE_REVOKED ||
                        chk.state == LV_BINDING_STATE_EXPIRED),
                   "err=%s state=%u", lvmps_err_name(err), chk.state);
    }

    (void)g_calls;
    (void)mg;
    (void)err;
    (void)m4au_unload(&e);
    (void)m4au_stop(&e);
    return m4au_finish(&r, "m4_auth_l0_m4_09_test");
}
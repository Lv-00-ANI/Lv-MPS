/* M4.B unit: ModeGrant authority, default-restricted, restricted-parent,
 * self-grant/plugin refusal, domain auth plugin, assembly/owner registry,
 * revocation/expiry/idempotency, grant_get/grant_check, stats.
 *
 * Uses the internal mode-service creation API with a deterministic fake auth
 * host (direct mode) so each authority path can be isolated; the public ops
 * contract (kernel/modes.h) is exercised exactly as the kplug wrapper calls
 * it. Real binding codec helpers are linked from the library.
 */
#include "m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    m4mu_result r = {0, 0};
    lv_cell_id root1, p1, u1, root2, p2;
    lv_cell_id uroot, uchild;
    lv_cell_id tmp;
    lv_binding_key k1, kc, kk, kbad;
    lv_binding_record req, out, out2, got;
    lv_mode_check_result cr;
    lv_binding_revoke_spec rs;
    lv_mode_stats st;
    lv_mono_time now;
    lv_mono_time fake;
    lv_handle h_restricted, h_unrestricted;
    lv_gate_request greq;
    m4mu_target_obs obs;
    lv_diag gd;
    lv_err err;
    uint64_t domain1, domain2;
    uint64_t bind_hash = 0u;
    uint64_t pid_hash = UINT64_C(0x1122334455667788);
    uint64_t kp_id = UINT64_C(0x4B45524E454C3031);
    uint64_t owner_id = UINT64_C(0xD0D0D0D0D0D0D0D0);
    uint64_t asm_id = UINT64_C(0xA55E4D424C59A501);
    uint64_t boot = lvmps_boot_generation();
    uint64_t issued_before;
    uint64_t decide_before;
    uint64_t far_exp;

    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        printf("FAIL setup: cannot create mode service\n");
        return 1;
    }
    (void)lvmps_clock_mono(&now);
    far_exp = now.ns + UINT64_C(3600000000000);

    /* ---- default restricted cell + restricted grant refusal */
    err = m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root1);
    m4mu_check(&r, "root1_restricted", err == LV_OK, "err=%u", err);
    {
        lv_cell_spec sp;
        lv_cell_id id;
        memset(&sp, 0, sizeof(sp));
        sp.parent = root1;
        sp.mode = (uint32_t)LV_MODE_RESTRICTED;
        sp.max_inflight = 8u;
        sp.quota_units = 1000u;
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, NULL, 0u, &id, &e.diag);
        m4mu_check(&r, "restricted_cell_add_no_grant", err == LV_OK, "err=%u", err);
        if (err == LV_OK) {
            (void)m4mu_advance(e.cells, id);
        }
        err = m4mu_cell_mode(&e, id, &cr);
        m4mu_check(&r, "default_restricted_mode",
                   err == LV_OK && cr.state == LV_BINDING_STATE_ABSENT &&
                       cr.mode == LV_MODE_RESTRICTED && cr.flags == 0u &&
                       cr.grant_generation == 0u,
                   "err=%u state=%u mode=%u detail=%s", err, cr.state, cr.mode,
                   e.diag.detail ? e.diag.detail : "-");
        /* restricted admission fast path: no grant lookup, hook LEGAL */
        err = m4mu_issue_handle(&e, id, 0x2201u, LV_MODE_RESTRICTED,
                                &h_restricted);
        m4mu_check(&r, "restricted_handle", err == LV_OK, "err=%u", err);
        err = m4mu_set_versions(&e, id);
        m4mu_check(&r, "restricted_versions", err == LV_OK, "err=%u", err);
        m4mu_fill_request(&e, id, h_restricted, LV_MODE_RESTRICTED, &greq);
        err = m4mu_invoke(&e, &greq, &obs, &gd);
        m4mu_check(&r, "restricted_gate_admit_ok",
                   err == LV_OK && obs.calls == 1 && obs.effects == 1,
                   "err=%u calls=%d detail=%s", err, obs.calls,
                   gd.detail ? gd.detail : "-");
    }
    {
        m4mu_fill_grant(&req, m4mu_key_domain(M4MU_REALM, root1.instance),
                        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, owner_id,
                        root1, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
        req.u.mode.mode = (uint32_t)LV_MODE_RESTRICTED;
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "grant_restricted_rejected",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_RESTRICTED_NOT_GRANTED) == 0,
                   "err=%u reason=%s detail=%s", err,
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "-");
    }

    /* ---- checker/type plugin declarations are rejected distinctly */
    {
        lv_binding_revoke_spec dummy;
        (void)dummy;
        m4mu_fill_grant(&req, m4mu_key_domain(M4MU_REALM, root1.instance),
                        (uint32_t)LV_BINDING_AUTHORITY_CHECKER_PLUGIN,
                        0x1111u, root1, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "checker_plugin_declares_rejected",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_PLUGIN_DECLARES) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        m4mu_fill_grant(&req, m4mu_key_kernel(M4MU_REALM, 0x77u, 1u),
                        (uint32_t)LV_BINDING_AUTHORITY_TYPE_PLUGIN, 0x2222u,
                        (lv_cell_id){0u, 0u, 0u},
                        (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL, 0u, 0u, 0u,
                        NULL, 0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "type_plugin_declares_rejected",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_PLUGIN_DECLARES) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
    }

    /* ---- self-grant: grantor == subject cell (CELL key), SELF relation */
    {
        lv_binding_key kc0 = m4mu_key_cell(root1, 0u);
        m4mu_fill_grant(&req, kc0,
                        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0x1111u,
                        root1, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "self_grant_cell_rejected",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_MODE_DETAIL_SELF_GRANT) == 0,
                   "err=%u reason=%s detail=%s", err,
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "-");
        m4mu_fill_grant(&req, m4mu_key_domain(M4MU_REALM, root1.instance),
                        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, owner_id,
                        root1, 0u, 0u, 0u, 0u, NULL, 0u,
                        (uint32_t)LV_MODE_SUBJECT_REL_SELF, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "self_relation_rejected",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_MODE_DETAIL_SELF_GRANT) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m4mu_check(&r, "self_grant_stats",
                   err == LV_OK && st.self_grants_denied >= 2u &&
                       st.plugin_declares_denied >= 2u,
                   "err=%u self=%llu plug=%llu", err,
                   (unsigned long long)st.self_grants_denied,
                   (unsigned long long)st.plugin_declares_denied);
    }

    /* ---- restricted parent: independent domain-owner grant for domain1 */
    domain1 = root1.instance;
    k1 = m4mu_key_domain(M4MU_REALM, domain1);
    err = m4mu_add_restricted(&e, root1, &p1);
    m4mu_check(&r, "p1_restricted", err == LV_OK, "err=%u", err);
    m4mu_fill_grant(&req, k1, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    owner_id, root1, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
    m4mu_check(&r, "owner_grant_issued",
               err == LV_OK && out.record_generation == 1u &&
                   out.content_hash != 0u &&
                   out.u.mode.mode == LV_MODE_UNRESTRICTED,
               "err=%u gen=%llu detail=%s", err,
               (unsigned long long)out.record_generation,
               e.diag.detail ? e.diag.detail : "-");

    /* parent == grantor (restricted root) is rejected */
    {
        lv_cell_spec sp;
        lv_cell_id cid = {0u, 0u, 0u};
        memset(&sp, 0, sizeof(sp));
        sp.parent = root1;
        sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        sp.max_inflight = 8u;
        sp.quota_units = 1000u;
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &k1, 0u, &cid, &e.diag);
        m4mu_check(&r, "restricted_parent_grantor_denied",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_MODE_VIOLATION &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_RESTRICTED_PARENT) == 0 &&
                       cid.instance == 0u,
                   "err=%u reason=%s detail=%s", err,
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "-");
        /* independent grant from the ancestor root under restricted parent P1 */
        sp.parent = p1;
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &k1, 1u, &u1, &e.diag);
        m4mu_check(&r, "restricted_parent_independent_grant_ok",
                   err == LV_OK, "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        if (err == LV_OK) {
            (void)m4mu_advance(e.cells, u1);
            err = m4mu_cell_mode(&e, u1, &cr);
            m4mu_check(&r, "unrestricted_cell_mode_active",
                       err == LV_OK &&
                           cr.state == LV_BINDING_STATE_ACTIVE &&
                           cr.mode == LV_MODE_UNRESTRICTED &&
                           cr.grant_generation == 1u &&
                           cr.grant_content_hash == out.content_hash,
                       "err=%u state=%u mode=%u gen=%llu detail=%s", err,
                       cr.state, cr.mode,
                       (unsigned long long)cr.grant_generation,
                       e.diag.detail ? e.diag.detail : "-");
        }
    }

    /* ---- restricted parent cannot produce derived / parent-authority grant */
    {
        uint8_t proof[4] = {1, 2, 3, 4};
        m4mu_fill_grant(&req, k1, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                        owner_id, p1, 0u, 1u, 0u, 0u, proof, sizeof(proof),
                        0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "derived_grant_restricted_grantor_denied",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_RESTRICTED_PARENT) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        /* CELL key for U1 with the restricted parent as grantor */
        kc = m4mu_key_cell(u1, 0u);
        m4mu_fill_grant(&req, kc,
                        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, owner_id,
                        p1, 0u, 0u, 0u, 0u, proof, sizeof(proof), 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "cell_grant_parent_authority_denied",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_RESTRICTED_PARENT) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m4mu_check(&r, "restricted_parent_stats",
                   err == LV_OK && st.restricted_parent_denied >= 3u,
                   "err=%u rp=%llu", err,
                   (unsigned long long)st.restricted_parent_denied);
    }

    /* ---- revocation, CAS, get/check fail-closed, gate rejection, re-issue */
    err = m4mu_issue_handle(&e, u1, 0x2202u, LV_MODE_UNRESTRICTED,
                            &h_unrestricted);
    m4mu_check(&r, "unrestricted_handle", err == LV_OK, "err=%u", err);
    err = m4mu_set_versions(&e, u1);
    m4mu_check(&r, "unrestricted_versions", err == LV_OK, "err=%u", err);
    m4mu_fill_request(&e, u1, h_unrestricted, LV_MODE_UNRESTRICTED, &greq);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "gate_unrestricted_active_grant_ok",
               err == LV_OK && obs.calls == 1,
               "err=%u calls=%d detail=%s", err, obs.calls,
               gd.detail ? gd.detail : "-");
    {
        m4mu_fill_revoke(&rs, 0x9999u, (lv_cell_id){0u, 0u, 0u},
                         (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        err = m4mu_revoke(&e, &k1, 0u, &rs);
        m4mu_check(&r, "revoke_unauthorized_denied",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_OWNER_MISMATCH &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED) == 0,
                   "err=%u reason=%s detail=%s", err,
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "-");
        m4mu_fill_revoke(&rs, owner_id, root1,
                         (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        err = m4mu_revoke(&e, &k1, 99u, &rs);
        m4mu_check(&r, "revoke_cas_mismatch",
                   err == LV_E_CONSTRAINT_CHANGED &&
                       e.diag.reason == LV_REASON_BINDING_STALE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_BINDING_DETAIL_GENERATION) == 0,
                   "err=%u reason=%s detail=%s", err,
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "-");
        err = m4mu_revoke(&e, &k1, 1u, &rs);
        m4mu_check(&r, "revoke_by_grantor_ok", err == LV_OK, "err=%u detail=%s",
                   err, e.diag.detail ? e.diag.detail : "-");
        err = m4mu_revoke(&e, &k1, 0u, &rs);
        m4mu_check(&r, "revoke_idempotent", err == LV_OK, "err=%u", err);
    }
    {
        lvmps_diag_clear(&e.diag);
        memset(&got, 0, sizeof(got));
        err = e.ops->grant_get(e.ops->ctx, &k1, &got, &e.diag);
        m4mu_check(&r, "grant_get_revoked",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_BINDING_DETAIL_REVOKED) == 0 &&
                       got.record_generation == 2u &&
                       (got.flags & LV_BINDING_FLAG_REVOKED) != 0u,
                   "err=%u detail=%s gen=%llu", err,
                   e.diag.detail ? e.diag.detail : "-",
                   (unsigned long long)got.record_generation);
        err = m4mu_grant_check(&e, &k1, NULL, &cr);
        m4mu_check(&r, "grant_check_revoked",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0 &&
                       cr.state == LV_BINDING_STATE_REVOKED &&
                       cr.mode == LV_MODE_RESTRICTED,
                   "err=%u reason=%s detail=%s state=%u", err,
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "-", cr.state);
        err = m4mu_cell_mode(&e, u1, &cr);
        m4mu_check(&r, "cell_mode_after_revoke_fail_closed",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_MODE_VIOLATION &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0 &&
                       cr.state == LV_BINDING_STATE_REVOKED &&
                       cr.mode == LV_MODE_RESTRICTED,
                   "err=%u reason=%s detail=%s state=%u mode=%u", err,
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "-", cr.state, cr.mode);
    }
    {
        uint32_t f0 = m4mu_fault_count(&e);
        err = m4mu_invoke(&e, &greq, &obs, &gd);
        m4mu_check(&r, "gate_unrestricted_after_revoke_denied",
                   err == LV_E_OUT_OF_SCOPE && obs.calls == 0 &&
                       m4mu_fault_count(&e) == f0 + 1u &&
                       gd.reason == LV_REASON_MODE_VIOLATION,
                   "err=%u calls=%d faults=%u/%u reason=%s", err, obs.calls,
                   m4mu_fault_count(&e), f0 + 1u,
                   lvmps_reason_name(gd.reason));
    }
    {
        m4mu_fill_grant(&req, k1, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                        owner_id, root1, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "reissue_after_revoke_new_generation",
                   err == LV_OK && out.record_generation == 3u &&
                       (out.flags & LV_BINDING_FLAG_REVOKED) == 0u,
                   "err=%u gen=%llu detail=%s", err,
                   (unsigned long long)out.record_generation,
                   e.diag.detail ? e.diag.detail : "-");
        err = m4mu_cell_mode(&e, u1, &cr);
        m4mu_check(&r, "cell_mode_after_reissue_ok",
                   err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE &&
                       cr.grant_generation == 3u,
                   "err=%u state=%u gen=%llu", err, cr.state,
                   (unsigned long long)cr.grant_generation);
        err = m4mu_invoke(&e, &greq, &obs, &gd);
        m4mu_check(&r, "gate_after_reissue_ok", err == LV_OK && obs.calls == 1,
                   "err=%u calls=%d detail=%s", err, obs.calls,
                   gd.detail ? gd.detail : "-");
    }

    /* ---- idempotent re-issue vs supersede */
    {
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(e.ops->ctx, &st, &e.diag);
        issued_before = st.grants_issued;
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
        m4mu_check(&r, "grant_issue_idempotent",
                   err == LV_OK && out2.record_generation == 3u &&
                       out2.content_hash == out.content_hash,
                   "err=%u gen=%llu", err,
                   (unsigned long long)out2.record_generation);
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        (void)e.ops->stats(e.ops->ctx, &st, &e.diag);
        m4mu_check(&r, "idempotent_no_new_generation",
                   st.grants_issued == issued_before,
                   "issued=%llu before=%llu",
                   (unsigned long long)st.grants_issued,
                   (unsigned long long)issued_before);
        req.expires_at_ns = 0u;
        req.u.mode.scope_flags =
            (uint32_t)LV_MODE_SCOPE_FLAG_DOMAIN_SUBTREE;
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
        m4mu_check(&r, "grant_issue_different_content_supersedes",
                   err == LV_OK && out2.record_generation == 4u,
                   "err=%u gen=%llu detail=%s", err,
                   (unsigned long long)out2.record_generation,
                   e.diag.detail ? e.diag.detail : "-");
        /* grant_get missing key */
        lvmps_diag_clear(&e.diag);
        memset(&got, 0, sizeof(got));
        err = e.ops->grant_get(e.ops->ctx, &k1, &got, &e.diag);
        m4mu_check(&r, "grant_get_active_ok",
                   err == LV_OK && got.record_generation == 4u, "err=%u gen=%llu",
                   err, (unsigned long long)got.record_generation);
        kbad = m4mu_key_domain(M4MU_REALM, 0xDEADBEEFu);
        memset(&got, 0, sizeof(got));
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_get(e.ops->ctx, &kbad, &got, &e.diag);
        m4mu_check(&r, "grant_get_missing_absent",
                   err == LV_E_NOT_READY &&
                       e.diag.reason == LV_REASON_NOT_READY &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_BINDING_DETAIL_ABSENT) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        err = m4mu_grant_check(&e, &kbad, NULL, &cr);
        m4mu_check(&r, "grant_check_absent_default_restricted",
                   err == LV_OK && cr.state == LV_BINDING_STATE_ABSENT &&
                       cr.mode == LV_MODE_RESTRICTED &&
                       cr.grant_generation == 0u,
                   "err=%u state=%u mode=%u detail=%s", err, cr.state,
                   cr.mode, e.diag.detail ? e.diag.detail : "-");
    }

    /* ---- kernel path (kernel material): kernel root with DOMAIN{0} */
    {
        lv_binding_key k0 = m4mu_key_domain(M4MU_REALM, 0u);
        lv_cell_spec sp;
        m4mu_fill_grant(&req, k0, (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH,
                        kp_id, (lv_cell_id){0u, 0u, 0u},
                        (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL, 0u, 0u, 0u,
                        NULL, 0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "kernel_path_root_grant_issued",
                   err == LV_OK && out.record_generation == 1u &&
                       out.key.domain == 0u,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        memset(&sp, 0, sizeof(sp));
        sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        sp.max_inflight = 8u;
        sp.quota_units = 1000u;
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &k0, 0u, &uroot,
                              &e.diag);
        m4mu_check(&r, "kernel_path_unrestricted_root_created",
                   err == LV_OK, "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        if (err == LV_OK) {
            (void)m4mu_advance(e.cells, uroot);
            err = m4mu_cell_mode(&e, uroot, &cr);
            m4mu_check(&r, "unrestricted_root_cell_mode_ok",
                       err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE &&
                           cr.mode == LV_MODE_UNRESTRICTED,
                       "err=%u state=%u detail=%s", err, cr.state,
                       e.diag.detail ? e.diag.detail : "-");
            /* unrestricted parent may create a restricted (default) child
             * through the mode service; the public CellCore add still rejects
             * any unrestricted child (M0 unchanged). */
            {
                lv_cell_spec csp;
                lv_cell_id cid;
                memset(&csp, 0, sizeof(csp));
                csp.parent = uroot;
                csp.mode = (uint32_t)LV_MODE_RESTRICTED;
                csp.max_inflight = 8u;
                csp.quota_units = 1000u;
                lvmps_diag_clear(&e.diag);
                err = e.ops->cell_add(e.ops->ctx, e.cells, &csp, NULL, 0u, &cid,
                                      &e.diag);
                m4mu_check(&r, "unrestricted_parent_restricted_child_ok",
                           err == LV_OK, "err=%u detail=%s", err,
                           e.diag.detail ? e.diag.detail : "-");
                csp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
                err = lvmps_cell_core_add(e.cells, &csp, &cid);
                m4mu_check(&r, "public_cell_add_still_rejects_unrestricted",
                           err == LV_E_OUT_OF_SCOPE, "err=%u", err);
            }
            /* a kernel-material child of the kernel root inherits domain 0 */
            {
                lv_cell_id kchild0;
                err = m4mu_add_unrestricted(&e, uroot, &k0, 1u, &kchild0);
                m4mu_check(&r, "kernel_root_child_inherits_domain0",
                           err == LV_OK, "err=%u detail=%s", err,
                           e.diag.detail ? e.diag.detail : "-");
                if (err == LV_OK) {
                    err = m4mu_cell_mode(&e, kchild0, &cr);
                    m4mu_check(&r, "kernel_root_child_mode_ok",
                               err == LV_OK &&
                                   cr.state == LV_BINDING_STATE_ACTIVE,
                               "err=%u state=%u", err, cr.state);
                }
            }
        }
    }

    /* ---- derived grant from an unrestricted root of a named domain */
    {
        lv_cell_id root_d;
        lv_binding_key kchild = m4mu_key_domain(M4MU_REALM, UINT64_C(0x7001));
        m4mu_fill_grant(&req, kchild,
                        (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH, kp_id,
                        (lv_cell_id){0u, 0u, 0u},
                        (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL, 0u, 0u, 0u,
                        NULL, 0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "named_domain_root_grant_issued", err == LV_OK,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        if (err == LV_OK) {
            err = m4mu_add_unrestricted(&e, (lv_cell_id){0u, 0u, 0u}, &kchild,
                                        1u, &root_d);
        }
        m4mu_check(&r, "named_domain_root_created", err == LV_OK,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        if (err == LV_OK) {
            m4mu_fill_grant(&req, kchild,
                            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                            owner_id, root_d, 0u, 1u, 0u, 0u, NULL, 0u, 0u, 0u);
            lvmps_diag_clear(&e.diag);
            err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
            m4mu_check(&r, "derived_grant_from_unrestricted_root_ok",
                       err == LV_OK && out.record_generation == 2u,
                       "err=%u gen=%llu detail=%s", err,
                       (unsigned long long)out.record_generation,
                       e.diag.detail ? e.diag.detail : "-");
            if (err == LV_OK) {
                err = m4mu_add_unrestricted(&e, root_d, &kchild, 2u, &uchild);
                m4mu_check(&r, "derived_grant_creates_child", err == LV_OK,
                           "err=%u detail=%s", err,
                           e.diag.detail ? e.diag.detail : "-");
                if (err == LV_OK) {
                    err = m4mu_cell_mode(&e, uchild, &cr);
                    m4mu_check(&r, "derived_child_mode_ok",
                               err == LV_OK &&
                                   cr.state == LV_BINDING_STATE_ACTIVE,
                               "err=%u state=%u", err, cr.state);
                }
            }
            /* derived grant with wrong parent generation is rejected */
            {
                lv_binding_record req2;
                m4mu_fill_grant(&req2, kchild,
                                (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                owner_id, root_d, 0u, 77u, 0u, 0u, NULL, 0u, 0u,
                                0u);
                lvmps_diag_clear(&e.diag);
                err = e.ops->grant_issue(e.ops->ctx, &req2, &out2, &e.diag);
                m4mu_check(&r, "derived_wrong_parent_generation_denied",
                           err == LV_E_OUT_OF_SCOPE &&
                               e.diag.detail != NULL &&
                               strcmp(e.diag.detail,
                                      LVMPS_MODE_DETAIL_RESTRICTED_PARENT) == 0,
                           "err=%u detail=%s", err,
                           e.diag.detail ? e.diag.detail : "-");
            }
        }
    }
        /* authority/flag mis-combinations */
        {
            lv_binding_key kd = m4mu_key_domain(M4MU_REALM, domain1);
            m4mu_fill_grant(&req, kd,
                            (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH, kp_id,
                            (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u, 0u, NULL, 0u,
                            0u, 0u);
            lvmps_diag_clear(&e.diag);
            err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
            m4mu_check(&r, "kernel_path_without_material_denied",
                       err == LV_E_OUT_OF_SCOPE &&
                           e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED) ==
                               0,
                       "err=%u detail=%s", err,
                       e.diag.detail ? e.diag.detail : "-");
            m4mu_fill_grant(&req, kd,
                            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                            owner_id, root1,
                            (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL, 0u, 0u,
                            0u, NULL, 0u, 0u, 0u);
            lvmps_diag_clear(&e.diag);
            err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
            m4mu_check(&r, "material_with_user_authority_denied",
                       err == LV_E_OUT_OF_SCOPE &&
                           e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED) == 0,
                       "err=%u detail=%s", err,
                       e.diag.detail ? e.diag.detail : "-");
            kk = m4mu_key_kernel(M4MU_REALM, 0x55u, 1u);
            m4mu_fill_grant(&req, kk,
                            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                            owner_id, root1, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
            lvmps_diag_clear(&e.diag);
            err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
            m4mu_check(&r, "kernel_component_user_authority_denied",
                       err == LV_E_OUT_OF_SCOPE &&
                           e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED) == 0,
                       "err=%u detail=%s", err,
                       e.diag.detail ? e.diag.detail : "-");
            m4mu_fill_grant(&req, kk,
                            (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH, kp_id,
                            (lv_cell_id){0u, 0u, 0u},
                            (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL, 0u, 0u,
                            0u, NULL, 0u, 0u, 0u);
            lvmps_diag_clear(&e.diag);
            err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
            m4mu_check(&r, "kernel_component_grant_issued",
                       err == LV_OK && out.record_generation == 1u,
                       "err=%u detail=%s", err,
                       e.diag.detail ? e.diag.detail : "-");
            if (err == LV_OK) {
                err = m4mu_grant_check(&e, &kk, NULL, &cr);
                m4mu_check(&r, "kernel_component_grant_check_ok",
                           err == LV_OK &&
                               cr.state == LV_BINDING_STATE_ACTIVE &&
                               cr.mode == LV_MODE_UNRESTRICTED,
                           "err=%u state=%u", err, cr.state);
                /* a KERNEL_COMPONENT grant does not cover cell creation */
                {
                    lv_cell_spec sp;
                    lv_cell_id cid = {0u, 0u, 0u};
                    memset(&sp, 0, sizeof(sp));
                    sp.parent = root1;
                    sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
                    sp.max_inflight = 8u;
                    sp.quota_units = 1000u;
                    lvmps_diag_clear(&e.diag);
                    err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &kk, 0u,
                                          &cid, &e.diag);
                    m4mu_check(&r, "kernel_component_grant_not_for_cell_add",
                               err == LV_E_OUT_OF_SCOPE &&
                                   e.diag.detail != NULL &&
                                   strcmp(e.diag.detail,
                                          LVMPS_MODE_DETAIL_GRANT_SCOPE) == 0 &&
                                   cid.instance == 0u,
                               "err=%u detail=%s", err,
                               e.diag.detail ? e.diag.detail : "-");
                }
            }
        }

    /* ---- time-bound grant + expiry + boot-generation invalidation */
    {
        lv_cell_id root2b, p2b;
        lv_binding_key kt;
        uint64_t exp;
        (void)lvmps_clock_mono(&now);
        exp = now.ns + UINT64_C(40000000); /* 40 ms */
        err = m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root2);
        m4mu_check(&r, "root2_restricted", err == LV_OK, "err=%u", err);
        domain2 = root2.instance;
        err = m4mu_add_restricted(&e, root2, &p2);
        m4mu_check(&r, "p2_restricted", err == LV_OK, "err=%u", err);
        kt = m4mu_key_domain(M4MU_REALM, domain2);
        m4mu_fill_grant(&req, kt,
                        (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH, kp_id,
                        (lv_cell_id){0u, 0u, 0u},
                        (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL, 0u, exp, 0u,
                        NULL, 0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "time_bound_grant_issued",
                   err == LV_OK && out.expires_at_ns == exp &&
                       out.boot_generation == boot,
                   "err=%u boot=%llu/%llu detail=%s", err,
                   (unsigned long long)out.boot_generation,
                   (unsigned long long)boot,
                   e.diag.detail ? e.diag.detail : "-");
        err = m4mu_add_unrestricted(&e, p2, &kt, 1u, &tmp);
        m4mu_check(&r, "time_bound_cell_created", err == LV_OK, "err=%u detail=%s",
                   err, e.diag.detail ? e.diag.detail : "-");
        err = m4mu_cell_mode(&e, tmp, &cr);
        m4mu_check(&r, "time_bound_active_before_expiry",
                   err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
                   "err=%u state=%u", err, cr.state);
        m4mu_sleep_ns(UINT64_C(80000000));
        err = m4mu_cell_mode(&e, tmp, &cr);
        m4mu_check(&r, "cell_mode_expired_fail_closed",
                   err == LV_E_LEASE_EXPIRED &&
                       e.diag.reason == LV_REASON_LEASE_EXPIRED &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_GRANT_EXPIRED) == 0 &&
                       cr.state == LV_BINDING_STATE_EXPIRED &&
                       cr.mode == LV_MODE_RESTRICTED,
                   "err=%u reason=%s detail=%s state=%u", err,
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "-", cr.state);
        err = m4mu_grant_check(&e, &kt, NULL, &cr);
        m4mu_check(&r, "grant_check_expired",
                   err == LV_E_LEASE_EXPIRED && e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_GRANT_EXPIRED) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        {
            lv_handle th;
            lv_gate_request gr2;
            err = m4mu_issue_handle(&e, tmp, 0x2203u, LV_MODE_UNRESTRICTED, &th);
            if (err == LV_OK) {
                (void)m4mu_set_versions(&e, tmp);
            }
            m4mu_fill_request(&e, tmp, th, LV_MODE_UNRESTRICTED, &gr2);
            err = m4mu_invoke(&e, &gr2, &obs, &gd);
            m4mu_check(&r, "gate_expired_grant_denied",
                       err == LV_E_LEASE_EXPIRED && obs.calls == 0 &&
                           gd.reason == LV_REASON_LEASE_EXPIRED,
                       "err=%u calls=%d reason=%s detail=%s", err, obs.calls,
                       lvmps_reason_name(gd.reason),
                       gd.detail ? gd.detail : "-");
        }
        /* re-issue non-expiring: boot-generation mismatch only affects
         * time-bound grants. */
        m4mu_fill_grant(&req, kt,
                        (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH, kp_id,
                        (lv_cell_id){0u, 0u, 0u},
                        (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL, 0u, 0u, 0u,
                        NULL, 0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "non_expiring_reissue_ok", err == LV_OK, "err=%u", err);
        err = m4mu_cell_mode(&e, tmp, &cr);
        m4mu_check(&r, "non_expiring_cell_mode_ok",
                   err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
                   "err=%u state=%u", err, cr.state);
        fake = now;
        fake.boot_generation = now.boot_generation + 1u;
        err = m4mu_grant_check(&e, &kt, &fake, &cr);
        m4mu_check(&r, "non_expiring_survives_boot_generation",
                   err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
                   "err=%u state=%u", err, cr.state);
        /* time-bound grant crossing boot generation is expired */
        exp = now.ns + UINT64_C(3600000000000);
        m4mu_fill_grant(&req, kt,
                        (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH, kp_id,
                        (lv_cell_id){0u, 0u, 0u},
                        (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL, 0u, exp, 0u,
                        NULL, 0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        if (err == LV_OK) {
            fake = now;
            fake.boot_generation = now.boot_generation + 1u;
            err = m4mu_grant_check(&e, &kt, &fake, &cr);
            m4mu_check(&r, "time_bound_cross_boot_expired",
                       err == LV_E_LEASE_EXPIRED &&
                           cr.state == LV_BINDING_STATE_EXPIRED &&
                           e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_GRANT_EXPIRED) == 0,
                       "err=%u state=%u detail=%s", err, cr.state,
                       e.diag.detail ? e.diag.detail : "-");
        } else {
            m4mu_check(&r, "time_bound_cross_boot_expired", 0, "issue err=%u",
                       err);
        }
        (void)root2b;
        (void)p2b;
    }

    /* ---- domain-bound user authorization plugin (owner basis + caps/decide) */
    {
        lv_binding_key kd = m4mu_key_domain(M4MU_REALM, domain2);
        uint32_t cap = (uint32_t)LV_AUTH_M4_CAP_MODE_GRANT;
        err = m4mu_install_plugin_binding(&e, domain2, cap,
                                          (uint32_t)LV_BINDING_AUTH_USER_PLUGIN,
                                          pid_hash, &bind_hash);
        m4mu_check(&r, "plugin_binding_installed",
                   err == LV_OK && bind_hash != 0u, "err=%u hash=%llx", err,
                   (unsigned long long)bind_hash);

        e.decide_calls = 0u;
        e.resolve_calls = 0u;
        lvmps_diag_clear(&e.diag);
        err = m4mu_issue_plugin_grant(&e, domain2, 0u, 0u, 0u, &out);
        m4mu_check(&r, "plugin_grant_ok",
                   err == LV_OK && e.decide_calls == 1u &&
                       e.resolve_calls == 2u &&
                       e.last_facts.requested_mode == LV_MODE_UNRESTRICTED &&
                       e.last_facts.subject_domain == domain2 &&
                       e.last_facts.policy_version == 0u &&
                       out.u.mode.authority ==
                           (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                   "err=%u decide=%llu resolve=%llu domain=%llu detail=%s", err,
                   (unsigned long long)e.decide_calls,
                   (unsigned long long)e.resolve_calls,
                   (unsigned long long)e.last_facts.subject_domain,
                   e.diag.detail ? e.diag.detail : "-");
        err = m4mu_cell_mode(&e, tmp, &cr);
        m4mu_check(&r, "plugin_grant_governs_cell",
                   err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
                   "err=%u state=%u", err, cr.state);

        /* provider denial / undecided / policy mismatch / error -> denied */
        decide_before = e.decide_calls;
        e.decide_verdict = LV_TRI_PROBLEM;
        e.decide_status = LV_OK;
        lvmps_diag_clear(&e.diag);
        err = m4mu_issue_plugin_grant(&e, domain2, 0u, far_exp, 0u, &out2);
        m4mu_check(&r, "plugin_deny_blocks_grant",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_MODE_VIOLATION &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED) == 0 &&
                       e.decide_calls == decide_before + 1u,
                   "err=%u reason=%s detail=%s", err,
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "-");
        e.decide_verdict = LV_TRI_LEGAL;
        e.decide_status = LV_OK;
        e.decide_policy = 7u;
        lvmps_diag_clear(&e.diag);
        err = m4mu_issue_plugin_grant(&e, domain2, 0u, far_exp, 0u, &out2);
        m4mu_check(&r, "plugin_policy_mismatch_blocks_grant",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        e.decide_policy = 0u;
        e.decide_ret = LV_E_OUT_OF_SCOPE;
        lvmps_diag_clear(&e.diag);
        err = m4mu_issue_plugin_grant(&e, domain2, 0u, far_exp, 0u, &out2);
        m4mu_check(&r, "plugin_error_blocks_grant",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        e.decide_ret = LV_OK;

        /* provider lacks CAP_MODE_GRANT */
        err = m4mu_install_plugin_binding(&e, domain2, 0u,
                                          (uint32_t)LV_BINDING_AUTH_USER_PLUGIN,
                                          pid_hash, &bind_hash);
        if (err == LV_OK) {
            lvmps_diag_clear(&e.diag);
            err = m4mu_issue_plugin_grant(&e, domain2, 0u, 0u, 0u, &out2);
            m4mu_check(&r, "plugin_without_mode_cap_denied",
                       err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED) == 0,
                       "err=%u detail=%s", err,
                       e.diag.detail ? e.diag.detail : "-");
        } else {
            m4mu_check(&r, "plugin_without_mode_cap_denied", 0,
                       "binding install err=%u", err);
        }
        /* explicit kernel default binding is not a mode authority */
        err = m4mu_install_plugin_binding(
            &e, domain2, 0u, (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT,
            LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH, &bind_hash);
        if (err == LV_OK) {
            lvmps_diag_clear(&e.diag);
            err = m4mu_issue_plugin_grant(&e, domain2, 0u, 0u, 0u, &out2);
            m4mu_check(&r, "kernel_default_binding_not_mode_authority",
                       err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED) == 0,
                       "err=%u detail=%s", err,
                       e.diag.detail ? e.diag.detail : "-");
        } else {
            m4mu_check(&r, "kernel_default_binding_not_mode_authority", 0,
                       "binding install err=%u", err);
        }

        /* restore user binding with cap; test owner-basis/self/relation cases */
        err = m4mu_install_plugin_binding(&e, domain2, cap,
                                          (uint32_t)LV_BINDING_AUTH_USER_PLUGIN,
                                          pid_hash, &bind_hash);
        if (err != LV_OK) {
            m4mu_check(&r, "plugin_binding_restore", 0, "err=%u", err);
        }
        {
            static const uint8_t proof[8] = {'o', 'w', 'n', 'e', 'r', 'b', 'a',
                                             's'};
            m4mu_fill_grant(&req, kd,
                            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                            pid_hash, (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u,
                            bind_hash ^ 1u, proof, sizeof(proof), 0u, 0u);
            lvmps_diag_clear(&e.diag);
            err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
            m4mu_check(&r, "plugin_wrong_binding_hash_owner_basis",
                       err == LV_E_OUT_OF_SCOPE &&
                           e.diag.reason == LV_REASON_OWNER_MISMATCH &&
                           e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_OWNER_BASIS) == 0,
                       "err=%u reason=%s detail=%s", err,
                       lvmps_reason_name(e.diag.reason),
                       e.diag.detail ? e.diag.detail : "-");
            m4mu_fill_grant(&req, kd,
                            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                            pid_hash ^ 5u, (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u,
                            bind_hash, proof, sizeof(proof), 0u, 0u);
            lvmps_diag_clear(&e.diag);
            err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
            m4mu_check(&r, "plugin_grantor_not_bound_provider",
                       err == LV_E_OUT_OF_SCOPE &&
                           e.diag.reason == LV_REASON_OWNER_MISMATCH &&
                           e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_OWNER_BASIS) == 0,
                       "err=%u detail=%s", err,
                       e.diag.detail ? e.diag.detail : "-");
            m4mu_fill_grant(&req, kd,
                            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                            pid_hash, (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u,
                            bind_hash, NULL, 0u, 0u, 0u);
            lvmps_diag_clear(&e.diag);
            err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
            m4mu_check(&r, "plugin_missing_owner_proof_denied",
                       err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_OWNER_BASIS) == 0,
                       "err=%u detail=%s", err,
                       e.diag.detail ? e.diag.detail : "-");
            m4mu_fill_grant(&req, kd,
                            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                            pid_hash, (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u,
                            bind_hash, proof, sizeof(proof),
                            (uint32_t)LV_MODE_SUBJECT_REL_INSTALLED_BY_GRANTOR,
                            0u);
            lvmps_diag_clear(&e.diag);
            err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
            m4mu_check(&r, "plugin_installed_relation_self_grant_denied",
                       err == LV_E_OUT_OF_SCOPE &&
                           e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                           e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_SELF_GRANT) == 0,
                       "err=%u reason=%s detail=%s", err,
                       lvmps_reason_name(e.diag.reason),
                       e.diag.detail ? e.diag.detail : "-");
            /* host callback derives SELF relation for a zero-bit request */
            e.relation_bits =
                (uint64_t)LV_MODE_SUBJECT_REL_BOUND_BY_GRANTOR;
            m4mu_fill_grant(&req, kd,
                            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                            pid_hash, (lv_cell_id){0u, 0u, 0u}, 0u, 0u, far_exp,
                            bind_hash, proof, sizeof(proof), 0u, 0u);
            lvmps_diag_clear(&e.diag);
            err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
            m4mu_check(&r, "plugin_host_bound_relation_denied",
                       err == LV_E_OUT_OF_SCOPE &&
                           e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_SELF_GRANT) == 0,
                       "err=%u detail=%s", err,
                       e.diag.detail ? e.diag.detail : "-");
            e.relation_bits = 0u;
        }
        /* binding absent -> fail closed */
        e.binding_set = 0;
        lvmps_diag_clear(&e.diag);
        err = m4mu_issue_plugin_grant(&e, domain2, 0u, far_exp, 0u, &out2);
        m4mu_check(&r, "plugin_missing_binding_denied",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
    }

    /* ---- assembly registry */
    {
        lv_binding_key kd = m4mu_key_domain(M4MU_REALM, domain2);
        lv_mode_authority_record rec;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        rec.kind = (uint32_t)LV_MODE_AUTHORITY_KIND_ASSEMBLY;
        rec.boot_generation = boot + 1u;
        rec.realm = M4MU_REALM;
        rec.domain = domain2;
        rec.authority_id_hash = asm_id;
        lvmps_diag_clear(&e.diag);
        err = lvmps_mode_service_register_authority(e.mode_state, &rec, &e.diag);
        m4mu_check(&r, "assembly_stale_boot_registration_rejected",
                   err == LV_E_CONSTRAINT_CHANGED, "err=%u", err);
        rec.boot_generation = boot;
        lvmps_diag_clear(&e.diag);
        err = lvmps_mode_service_register_authority(e.mode_state, &rec, &e.diag);
        m4mu_check(&r, "assembly_registered", err == LV_OK, "err=%u detail=%s",
                   err, e.diag.detail ? e.diag.detail : "-");
        m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_ASSEMBLY,
                        asm_id, (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u, 0u, NULL,
                        0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "assembly_grant_ok", err == LV_OK, "err=%u detail=%s",
                   err, e.diag.detail ? e.diag.detail : "-");
        req.u.mode.grantor_id_hash = asm_id ^ 3u;
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
        m4mu_check(&r, "assembly_unknown_id_denied",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        lvmps_diag_clear(&e.diag);
        err = lvmps_mode_service_unregister_authority(
            e.mode_state, (uint32_t)LV_MODE_AUTHORITY_KIND_ASSEMBLY,
            M4MU_REALM, domain2, asm_id, &e.diag);
        m4mu_check(&r, "assembly_unregistered", err == LV_OK, "err=%u", err);
        m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_ASSEMBLY,
                        asm_id, (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u, 0u, NULL,
                        0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "assembly_after_unregister_denied",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        lvmps_diag_clear(&e.diag);
        err = lvmps_mode_service_unregister_authority(
            e.mode_state, (uint32_t)LV_MODE_AUTHORITY_KIND_ASSEMBLY,
            M4MU_REALM, domain2, asm_id, &e.diag);
        m4mu_check(&r, "assembly_unregister_missing_absent",
                   err == LV_E_NOT_READY &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_BINDING_DETAIL_ABSENT) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
    }

    /* ---- cell_add argument/scope/CAS/grant-missing errors */
    {
        lv_cell_spec sp;
        lv_cell_id cid = {0u, 0u, 0u};
        lv_binding_key kc0 = m4mu_key_cell(u1, 0u);
        lv_binding_key kwrong = m4mu_key_domain(M4MU_REALM, 0xABCDEFu);
        memset(&sp, 0, sizeof(sp));
        sp.parent = p1;
        sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        sp.max_inflight = 8u;
        sp.quota_units = 1000u;
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &kc0, 0u, &cid, &e.diag);
        m4mu_check(&r, "cell_add_cell_scope_key_rejected",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_GRANT_SCOPE) == 0 &&
                       cid.instance == 0u,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &kwrong, 0u, &cid,
                              &e.diag);
        m4mu_check(&r, "cell_add_wrong_domain_rejected",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_GRANT_SCOPE) == 0 &&
                       cid.instance == 0u,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &k1, 99u, &cid, &e.diag);
        m4mu_check(&r, "cell_add_grant_generation_cas",
                   err == LV_E_CONSTRAINT_CHANGED &&
                       e.diag.reason == LV_REASON_BINDING_STALE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_BINDING_DETAIL_GENERATION) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, NULL, 0u, &cid, &e.diag);
        m4mu_check(&r, "cell_add_missing_grant_key_rejected",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_MODE_VIOLATION &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_GRANT_MISSING) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        sp.mode = (uint32_t)LV_MODE_RESTRICTED;
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &k1, 0u, &cid, &e.diag);
        m4mu_check(&r, "restricted_cell_add_with_grant_rejected",
                   err == LV_E_INTERNAL, "err=%u", err);
        /* a grant with DOMAIN_SUBTREE scope flag is still a valid domain grant;
         * the superseded generation 4 (scope_flags DOMAIN_SUBTREE) is current
         * for domain1. */
        sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &k1, 4u, &cid, &e.diag);
        m4mu_check(&r, "cell_add_current_generation_ok",
                   err == LV_OK && cid.instance != 0u, "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        if (err == LV_OK) {
            (void)m4mu_advance(e.cells, cid);
        }
        (void)tmp;
    }

    /* ---- final stats sanity */
    {
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m4mu_check(&r, "stats_final",
                   err == LV_OK && st.active_grants >= 1u &&
                       st.grants_issued >= 8u && st.grants_revoked >= 1u &&
                       st.cells_created_unrestricted >= 4u &&
                       st.checks >= 5u && st.self_grants_denied >= 3u &&
                       st.plugin_declares_denied >= 2u &&
                       st.restricted_parent_denied >= 4u,
                   "err=%u active=%u issued=%llu revoked=%llu created=%llu "
                   "checks=%llu self=%llu plug=%llu rp=%llu",
                   err, st.active_grants, (unsigned long long)st.grants_issued,
                   (unsigned long long)st.grants_revoked,
                   (unsigned long long)st.cells_created_unrestricted,
                   (unsigned long long)st.checks,
                   (unsigned long long)st.self_grants_denied,
                   (unsigned long long)st.plugin_declares_denied,
                   (unsigned long long)st.restricted_parent_denied);
    }

    (void)m4mu_stop(&e);
    return m4mu_finish(&r, "m4_modes_grant");
}

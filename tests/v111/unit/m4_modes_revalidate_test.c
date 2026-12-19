/* M4.B unit (L0-M4-09): AuthBinding removal/replacement/corruption/provider
 * failure invalidates existing DOMAIN_AUTH_PLUGIN ModeGrants. Covered on
 * notify_lifecycle, the host revalidate helper and the lazy grant_get/
 * grant_check/cell_mode paths; the fast gate hook must fail closed once a
 * grant is invalidated; restoration never auto-revives (re-grant required);
 * non-plugin authorities are unaffected.
 */
#include "unit/m4_modes_test_util.h"

static lv_err m4rv_notify(m4mu_env *e, uint32_t kind, lv_cell_id cell,
                          uint32_t flags) {
    lv_binding_lifecycle_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.struct_size = (uint32_t)sizeof(ev);
    ev.kind = kind;
    ev.flags = flags;
    ev.cell = cell;
    lvmps_diag_clear(&e->diag);
    return e->ops->notify_lifecycle(e->ops->ctx, &ev, &e->diag);
}

static lv_err m4rv_rehash(m4mu_env *e) {
    lv_binding_validation val;
    lv_diag d;
    lv_err err;
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    lvmps_diag_clear(&d);
    e->binding.content_hash = 0u;
    err = lvmps_binding_validate(&e->binding, NULL, &val, &d);
    if (err == LV_OK) {
        e->binding.content_hash = val.content_hash;
    }
    return err;
}

int main(void) {
    m4mu_env e;
    m4mu_result r = {0, 0};
    lv_cell_id root, p, u, root2, p2, u2, other;
    lv_binding_key kd, kd2, kc;
    lv_binding_record req, out, out2, got;
    lv_mode_check_result cr;
    lv_handle hu, hu2;
    lv_gate_request greq;
    m4mu_target_obs obs;
    lv_diag gd;
    lv_mode_stats st;
    uint64_t bind_hash = 0u;
    uint64_t pid = UINT64_C(0x1122334455667788);
    uint64_t owner_id = UINT64_C(0xD0D0D0D0D0D0D0D0);
    uint64_t decide0;
    uint32_t f0;
    lv_err err;
    static const uint8_t proof[8] = {'o', 'w', 'n', 'e', 'r', 'b', 'a', 's'};

    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        printf("FAIL setup\n");
        return 1;
    }
    (void)m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root);
    (void)m4mu_add_restricted(&e, root, &p);
    kd = m4mu_key_domain(M4MU_REALM, root.instance);
    err = m4mu_install_plugin_binding(
        &e, root.instance, (uint32_t)LV_AUTH_M4_CAP_MODE_GRANT,
        (uint32_t)LV_BINDING_AUTH_USER_PLUGIN, pid, &bind_hash);
    m4mu_check(&r, "plugin_binding_ready", err == LV_OK && bind_hash != 0u,
               "err=%u", err);
    decide0 = e.decide_calls;
    err = m4mu_issue_plugin_grant(&e, root.instance, 0u, 0u, 0u, &out);
    m4mu_check(&r, "plugin_grant_gen1", err == LV_OK &&
                   out.record_generation == 1u && e.decide_calls == decide0 + 1u,
               "err=%u gen=%llu", err,
               (unsigned long long)out.record_generation);
    err = m4mu_add_unrestricted(&e, p, &kd, 1u, &u);
    m4mu_check(&r, "plugin_cell_created", err == LV_OK, "err=%u detail=%s",
               err, e.diag.detail ? e.diag.detail : "-");
    err = m4mu_issue_handle(&e, u, 0x7101u, LV_MODE_UNRESTRICTED, &hu);
    err = m4mu_set_versions(&e, u);
    m4mu_check(&r, "plugin_cell_active", err == LV_OK, "err=%u", err);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "cell_mode_plugin_active",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
               "err=%u state=%u", err, cr.state);
    m4mu_fill_request(&e, u, hu, LV_MODE_UNRESTRICTED, &greq);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "gate_plugin_active_ok", err == LV_OK && obs.calls == 1,
               "err=%u calls=%d", err, obs.calls);

    /* non-plugin domain for the unaffected control */
    (void)m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root2);
    kd2 = m4mu_key_domain(M4MU_REALM, root2.instance);
    m4mu_fill_grant(&req, kd2, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    owner_id, root2, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out2);
    (void)m4mu_add_restricted(&e, root2, &p2);
    err = m4mu_add_unrestricted(&e, p2, &kd2, 1u, &u2);
    (void)m4mu_issue_handle(&e, u2, 0x7102u, LV_MODE_UNRESTRICTED, &hu2);
    (void)m4mu_set_versions(&e, u2);
    m4mu_check(&r, "owner_domain_ready", err == LV_OK, "err=%u detail=%s",
               err, e.diag.detail ? e.diag.detail : "-");

    /* ---- A: binding removed -> eager revalidate -> old grant revoked ---- */
    e.binding_set = 0;
    lvmps_diag_clear(&e.diag);
    err = lvmps_mode_service_revalidate_bindings(e.mode_state, &e.diag);
    m4mu_check(&r, "revalidate_helper_ok", err == LV_OK, "err=%u", err);
    memset(&got, 0, sizeof(got));
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_get(e.ops->ctx, &kd, &got, &e.diag);
    m4mu_check(&r, "binding_removed_grant_get_revoked",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_BINDING_DETAIL_REVOKED) == 0 &&
                   got.record_generation == 2u &&
                   (got.flags & LV_BINDING_FLAG_REVOKED) != 0u,
               "err=%u detail=%s gen=%llu", err,
               e.diag.detail ? e.diag.detail : "-",
               (unsigned long long)got.record_generation);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "binding_removed_cell_mode_denied",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.reason == LV_REASON_MODE_VIOLATION &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0 &&
                   cr.state == LV_BINDING_STATE_REVOKED,
               "err=%u reason=%s detail=%s state=%u", err,
               lvmps_reason_name(e.diag.reason),
               e.diag.detail ? e.diag.detail : "-", cr.state);
    f0 = m4mu_fault_count(&e);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "binding_removed_gate_denied",
               err == LV_E_OUT_OF_SCOPE && obs.calls == 0 &&
                   m4mu_fault_count(&e) == f0 + 1u &&
                   gd.reason == LV_REASON_MODE_VIOLATION,
               "err=%u calls=%d faults=%u/%u", err, obs.calls,
               m4mu_fault_count(&e), f0 + 1u);
    /* non-plugin authority unaffected */
    err = m4mu_cell_mode(&e, u2, &cr);
    m4mu_check(&r, "non_plugin_unaffected_cell_mode",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
               "err=%u state=%u", err, cr.state);
    m4mu_fill_request(&e, u2, hu2, LV_MODE_UNRESTRICTED, &greq);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "non_plugin_unaffected_gate",
               err == LV_OK && obs.calls == 1, "err=%u calls=%d", err,
               obs.calls);

    /* restore identical binding: no auto-revive; re-grant required */
    e.binding_set = 1;
    lvmps_diag_clear(&e.diag);
    err = lvmps_mode_service_revalidate_bindings(e.mode_state, &e.diag);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "restore_does_not_revive",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    m4mu_fill_request(&e, u, hu, LV_MODE_UNRESTRICTED, &greq);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "restore_gate_still_denied",
               err == LV_E_OUT_OF_SCOPE && obs.calls == 0,
               "err=%u calls=%d", err, obs.calls);
    decide0 = e.decide_calls;
    err = m4mu_issue_plugin_grant(&e, root.instance, 0u, 0u, 0u, &out);
    m4mu_check(&r, "regrant_after_restore_active",
               err == LV_OK && out.record_generation == 3u &&
                   e.decide_calls == decide0 + 1u,
               "err=%u gen=%llu detail=%s", err,
               (unsigned long long)out.record_generation,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "regrant_cell_mode_active",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE &&
                   cr.grant_generation == 3u,
               "err=%u state=%u gen=%llu", err, cr.state,
               (unsigned long long)cr.grant_generation);
    m4mu_fill_request(&e, u, hu, LV_MODE_UNRESTRICTED, &greq);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "regrant_gate_ok", err == LV_OK && obs.calls == 1,
               "err=%u calls=%d", err, obs.calls);

    /* ---- B: provider version change -> new binding hash; lazy check detects */
    e.binding.u.auth.provider_version = 2u;
    err = m4rv_rehash(&e);
    m4mu_check(&r, "binding_v2_rehashed",
               err == LV_OK && e.binding.content_hash != bind_hash,
               "err=%u hash=%llx", err,
               (unsigned long long)e.binding.content_hash);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "binding_version_change_lazy_invalidation",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.reason == LV_REASON_MODE_VIOLATION &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    memset(&got, 0, sizeof(got));
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_get(e.ops->ctx, &kd, &got, &e.diag);
    m4mu_check(&r, "binding_version_change_grant_revoked",
               err == LV_E_OUT_OF_SCOPE && got.record_generation == 4u &&
                   (got.flags & LV_BINDING_FLAG_REVOKED) != 0u,
               "err=%u gen=%llu", err,
               (unsigned long long)got.record_generation);
    m4mu_fill_request(&e, u, hu, LV_MODE_UNRESTRICTED, &greq);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "binding_version_change_gate_denied",
               err == LV_E_OUT_OF_SCOPE && obs.calls == 0,
               "err=%u calls=%d", err, obs.calls);
    err = m4mu_issue_plugin_grant(&e, root.instance, 0u, 0u, 0u, &out);
    m4mu_check(&r, "regrant_after_version_change_ok",
               err == LV_OK && out.record_generation == 5u,
               "err=%u gen=%llu detail=%s", err,
               (unsigned long long)out.record_generation,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "regrant_v2_cell_mode_active",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
               "err=%u state=%u", err, cr.state);

    /* ---- C: corrupt / expired binding from resolve -> fail closed ---- */
    e.resolve_err_set = 1;
    e.resolve_err = LV_E_TYPE_MISMATCH;
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "binding_corrupt_lazy_invalidation",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    e.resolve_err_set = 0;
    err = m4mu_issue_plugin_grant(&e, root.instance, 0u, 0u, 0u, &out);
    if (err != LV_OK) {
        m4mu_check(&r, "regrant_after_corrupt", 0, "err=%u", err);
    }
    e.resolve_err_set = 1;
    e.resolve_err = LV_E_LEASE_EXPIRED;
    err = m4mu_grant_check(&e, &kd, NULL, &cr);
    m4mu_check(&r, "binding_expired_grant_check_invalidates",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0 &&
                   cr.state == LV_BINDING_STATE_REVOKED,
               "err=%u detail=%s state=%u", err,
               e.diag.detail ? e.diag.detail : "-", cr.state);
    e.resolve_err_set = 0;
    err = m4mu_issue_plugin_grant(&e, root.instance, 0u, 0u, 0u, &out);
    m4mu_check(&r, "regrant_after_expired_binding", err == LV_OK,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "regrant_after_expired_active",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
               "err=%u state=%u", err, cr.state);

    /* ---- D: notify_lifecycle re-verifies (binding removed, unrelated cell) */
    (void)m4mu_add_restricted(&e, root2, &other);
    e.binding_set = 0;
    err = m4rv_notify(&e, (uint32_t)LV_BINDING_LIFECYCLE_STOP_REQUESTED,
                      other, 0u);
    m4mu_check(&r, "notify_ok", err == LV_OK, "err=%u", err);
    memset(&got, 0, sizeof(got));
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_get(e.ops->ctx, &kd, &got, &e.diag);
    m4mu_check(&r, "notify_invalidated_plugin_grant",
               err == LV_E_OUT_OF_SCOPE &&
                   (got.flags & LV_BINDING_FLAG_REVOKED) != 0u,
               "err=%u flags=%u detail=%s", err, got.flags,
               e.diag.detail ? e.diag.detail : "-");
    e.binding_set = 1;
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "notify_restore_no_revive",
               err == LV_E_OUT_OF_SCOPE, "err=%u", err);
    err = m4mu_issue_plugin_grant(&e, root.instance, 0u, 0u, 0u, &out);
    m4mu_check(&r, "notify_regrant_ok", err == LV_OK, "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "notify_regrant_active",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
               "err=%u state=%u", err, cr.state);

    /* ---- E: CELL-scope plugin grant is invalidated too and shadows DOMAIN */
    kc = m4mu_key_cell(u, root.instance);
    m4mu_fill_grant(&req, kc,
                    (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN, pid,
                    (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u,
                    e.binding.content_hash, proof, sizeof(proof), 0u, 0u);
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
    m4mu_check(&r, "cell_scope_plugin_grant_ok",
               err == LV_OK && out2.record_generation == 1u,
               "err=%u gen=%llu detail=%s", err,
               (unsigned long long)out2.record_generation,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "cell_scope_preferred",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE &&
                   cr.grant_generation == 1u,
               "err=%u state=%u gen=%llu", err, cr.state,
               (unsigned long long)cr.grant_generation);
    e.binding_set = 0;
    lvmps_diag_clear(&e.diag);
    err = lvmps_mode_service_revalidate_bindings(e.mode_state, &e.diag);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "cell_scope_invalidated",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    memset(&got, 0, sizeof(got));
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_get(e.ops->ctx, &kc, &got, &e.diag);
    m4mu_check(&r, "cell_scope_grant_get_revoked",
               err == LV_E_OUT_OF_SCOPE && got.record_generation == 2u &&
                   (got.flags & LV_BINDING_FLAG_REVOKED) != 0u,
               "err=%u gen=%llu", err,
               (unsigned long long)got.record_generation);
    e.binding_set = 1;
    /* a DOMAIN re-grant does not clear the revoked CELL-scope record; the
     * Cell-specific grant must be re-issued. */
    err = m4mu_issue_plugin_grant(&e, root.instance, 0u, 0u, 0u, &out);
    if (err == LV_OK) {
        err = m4mu_cell_mode(&e, u, &cr);
    }
    m4mu_check(&r, "cell_scope_shadows_domain_regrant",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
    m4mu_check(&r, "cell_scope_regrant_ok",
               err == LV_OK && out2.record_generation == 3u,
               "err=%u gen=%llu detail=%s", err,
               (unsigned long long)out2.record_generation,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "cell_scope_regrant_active",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE &&
                   cr.grant_generation == 3u,
               "err=%u state=%u gen=%llu", err, cr.state,
               (unsigned long long)cr.grant_generation);

    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.ops->stats(e.ops->ctx, &st, &e.diag);
    m4mu_check(&r, "revalidate_stats",
               err == LV_OK && st.grants_revoked >= 6u &&
                   st.grants_issued >= 9u && st.active_grants >= 2u,
               "err=%u revoked=%llu issued=%llu active=%u", err,
               (unsigned long long)st.grants_revoked,
               (unsigned long long)st.grants_issued, st.active_grants);
    (void)root;
    (void)u2;
    (void)kd2;
    (void)m4mu_stop(&e);
    return m4mu_finish(&r, "m4_modes_revalidate");
}

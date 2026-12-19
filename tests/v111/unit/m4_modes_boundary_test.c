/* M4.B unit: cross-mode/capability-transfer checks, lifecycle notifications
 * (STOP/ADMISSION_CLOSED/REAUTH/NEW_GENERATION/OWNER_TRANSFERRED/DESTROYED),
 * gate mode hook (unrestricted grant active/revoked/expired/missing, stale
 * service, restricted fast path, restricted actor + unrestricted target),
 * and constraint allow-view exemption for unrestricted actors (public CHECK
 * hook from kplug.constraint, exercised through the real constraint service).
 */
#include "m4_modes_test_util.h"

#include "internal/cell/cell_internal.h"
#include "internal/constraint/constraint_internal.h"

static lv_err m4mu_cross(m4mu_env *e, lv_cell_id actor, uint32_t actor_mode,
                         lv_handle target, uint32_t requested_mode,
                         uint32_t target_mode, uint32_t direction,
                         lv_cell_id dest, uint32_t dest_mode) {
    lv_mode_cross_check req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.actor = actor;
    req.actor_mode = actor_mode;
    req.requested_mode = requested_mode;
    req.target = target;
    req.target_mode = target_mode;
    req.effect_kind = (uint32_t)LV_EFFECT_NONE;
    req.destination = dest;
    req.destination_mode = dest_mode;
    req.direction = direction;
    lvmps_diag_clear(&e->diag);
    return e->ops->cross_check(e->ops->ctx, &req, &e->diag);
}

static lv_err m4mu_notify(m4mu_env *e, uint32_t kind, lv_cell_id cell,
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

int main(void) {
    m4mu_env e;
    m4mu_result r = {0, 0};
    lv_cell_id root, p, u, r2, u3, u4, u5, dcell, recovered;
    lv_cell_info info;
    lv_binding_key kd;
    lv_binding_record req, out, out2;
    lv_mode_check_result cr;
    lv_handle h_u, h_r, h_u2, h_bad;
    lv_gate_request greq;
    m4mu_target_obs obs;
    lv_diag gd;
    lv_gate_stats gs, gs2;
    lv_constraint_ops *cops = NULL;
    lv_arena *carena = NULL;
    void *cmem = NULL;
    uint64_t owner_id = UINT64_C(0xD0D0D0D0D0D0D0D0);
    uint64_t asm_id = UINT64_C(0xA55E4D424C59A501);
    lv_binding_key kk_asm;
    lv_err err;
    uint64_t cross0, launder0, checks0;
    lv_mode_stats ms;

    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        printf("FAIL setup\n");
        return 1;
    }
    (void)m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root);
    kd = m4mu_key_domain(M4MU_REALM, root.instance);
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    owner_id, root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    m4mu_check(&r, "domain_grant", err == LV_OK, "err=%u", err);
    (void)m4mu_add_restricted(&e, root, &p);
    err = m4mu_add_unrestricted(&e, p, &kd, 1u, &u);
    m4mu_check(&r, "unrestricted_child", err == LV_OK, "err=%u detail=%s",
               err, e.diag.detail ? e.diag.detail : "-");
    /* restricted child under the unrestricted parent (default restricted) */
    {
        lv_cell_spec sp;
        memset(&sp, 0, sizeof(sp));
        sp.parent = u;
        sp.mode = (uint32_t)LV_MODE_RESTRICTED;
        sp.max_inflight = 8u;
        sp.quota_units = 1000u;
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, NULL, 0u, &r2, &e.diag);
        m4mu_check(&r, "restricted_child_of_unrestricted",
                   err == LV_OK, "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        if (err == LV_OK) {
            (void)m4mu_advance(e.cells, r2);
        }
    }

    /* ---------------- cross_check matrix ---------------- */
    err = m4mu_issue_handle(&e, r2, 0x3101u, LV_MODE_RESTRICTED, &h_r);
    m4mu_check(&r, "restricted_handle", err == LV_OK, "err=%u", err);
    err = m4mu_issue_handle(&e, u, 0x3102u, LV_MODE_UNRESTRICTED, &h_u);
    m4mu_check(&r, "unrestricted_handle", err == LV_OK, "err=%u", err);
    err = m4mu_issue_handle(&e, u, 0x3103u, LV_MODE_UNRESTRICTED, &h_u2);
    m4mu_check(&r, "unrestricted_handle2", err == LV_OK, "err=%u", err);
    err = m4mu_issue_handle(&e, r2, 0x3104u, LV_MODE_RESTRICTED, &h_bad);
    m4mu_check(&r, "restricted_handle2", err == LV_OK, "err=%u", err);
    h_bad.generation ^= 1u; /* mutate token: stale */

    err = m4mu_cross(&e, r2, LV_MODE_RESTRICTED, h_r, LV_MODE_RESTRICTED,
                     LV_MODE_RESTRICTED, LV_MODE_CROSS_SAME,
                     (lv_cell_id){0u, 0u, 0u}, 0u);
    m4mu_check(&r, "cross_same_restricted_ok", err == LV_OK, "err=%u detail=%s",
               err, e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, u, LV_MODE_UNRESTRICTED, h_u, LV_MODE_UNRESTRICTED,
                     LV_MODE_UNRESTRICTED, LV_MODE_CROSS_SAME,
                     (lv_cell_id){0u, 0u, 0u}, 0u);
    m4mu_check(&r, "cross_same_unrestricted_ok", err == LV_OK, "err=%u", err);
    err = m4mu_cross(&e, u, LV_MODE_UNRESTRICTED, h_r, LV_MODE_RESTRICTED,
                     LV_MODE_RESTRICTED, LV_MODE_CROSS_UNRESTRICTED_TO_RESTRICTED,
                     (lv_cell_id){0u, 0u, 0u}, 0u);
    m4mu_check(&r, "cross_unrestricted_to_restricted_boundary_ok",
               err == LV_OK, "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");

    memset(&ms, 0, sizeof(ms));
    ms.struct_size = (uint32_t)sizeof(ms);
    (void)e.ops->stats(e.ops->ctx, &ms, &e.diag);
    cross0 = ms.cross_denied;
    launder0 = ms.capability_launder_denied;
    checks0 = ms.checks;

    err = m4mu_cross(&e, r2, LV_MODE_RESTRICTED, h_u, LV_MODE_UNRESTRICTED,
                     LV_MODE_UNRESTRICTED,
                     LV_MODE_CROSS_RESTRICTED_TO_UNRESTRICTED,
                     (lv_cell_id){0u, 0u, 0u}, 0u);
    m4mu_check(&r, "cross_restricted_to_unrestricted_denied",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.reason == LV_REASON_MODE_VIOLATION &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_CROSS_DENIED) == 0,
               "err=%u reason=%s detail=%s", err,
               lvmps_reason_name(e.diag.reason),
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, u, LV_MODE_UNRESTRICTED, h_r, LV_MODE_UNRESTRICTED,
                     LV_MODE_RESTRICTED, LV_MODE_CROSS_SAME,
                     (lv_cell_id){0u, 0u, 0u}, 0u);
    m4mu_check(&r, "cross_requested_target_launder",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_LAUNDER) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, u, LV_MODE_UNRESTRICTED, h_r, LV_MODE_UNRESTRICTED,
                     LV_MODE_UNRESTRICTED, LV_MODE_CROSS_SAME,
                     (lv_cell_id){0u, 0u, 0u}, 0u);
    m4mu_check(&r, "cross_target_tag_mismatch",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_TAG_MISMATCH) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, r2, LV_MODE_UNRESTRICTED, h_r, LV_MODE_RESTRICTED,
                     LV_MODE_RESTRICTED, LV_MODE_CROSS_SAME,
                     (lv_cell_id){0u, 0u, 0u}, 0u);
    m4mu_check(&r, "cross_actor_tag_mismatch",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_TAG_MISMATCH) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, u, LV_MODE_UNRESTRICTED, h_r, LV_MODE_RESTRICTED,
                     LV_MODE_RESTRICTED, LV_MODE_CROSS_SAME,
                     (lv_cell_id){0u, 0u, 0u}, 0u);
    m4mu_check(&r, "cross_direction_inconsistent_launder",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_LAUNDER) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, u, LV_MODE_UNRESTRICTED, h_u, LV_MODE_UNRESTRICTED,
                     LV_MODE_UNRESTRICTED, LV_MODE_CROSS_CAPABILITY_TRANSFER,
                     r2, LV_MODE_RESTRICTED);
    m4mu_check(&r, "cross_capability_launder_denied",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.reason == LV_REASON_MODE_VIOLATION &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_CAPABILITY_LAUNDER) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, u, LV_MODE_UNRESTRICTED, h_u, LV_MODE_UNRESTRICTED,
                     LV_MODE_UNRESTRICTED, LV_MODE_CROSS_CAPABILITY_TRANSFER,
                     u, LV_MODE_UNRESTRICTED);
    m4mu_check(&r, "cross_transfer_to_unrestricted_ok", err == LV_OK,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, u, LV_MODE_UNRESTRICTED, h_r, LV_MODE_RESTRICTED,
                     LV_MODE_RESTRICTED, LV_MODE_CROSS_CAPABILITY_TRANSFER,
                     u, LV_MODE_UNRESTRICTED);
    m4mu_check(&r, "cross_transfer_restricted_capability_ok", err == LV_OK,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, r2, LV_MODE_RESTRICTED, h_u, LV_MODE_UNRESTRICTED,
                     LV_MODE_UNRESTRICTED, LV_MODE_CROSS_CAPABILITY_TRANSFER,
                     r2, LV_MODE_RESTRICTED);
    m4mu_check(&r, "cross_transfer_restricted_actor_cross_denied",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_CROSS_DENIED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, r2, LV_MODE_RESTRICTED, h_u, LV_MODE_UNRESTRICTED,
                     LV_MODE_UNRESTRICTED, LV_MODE_CROSS_RESTRICTED_TO_UNRESTRICTED,
                     (lv_cell_id){0u, 0u, 0u}, 0u);
    m4mu_check(&r, "cross_direction_cross_denied",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_CROSS_DENIED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, u, LV_MODE_UNRESTRICTED, h_r, LV_MODE_RESTRICTED,
                     LV_MODE_RESTRICTED,
                     LV_MODE_CROSS_UNRESTRICTED_TO_RESTRICTED, u, 0u);
    m4mu_check(&r, "cross_nontransfer_destination_launder",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_LAUNDER) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_cross(&e, u, LV_MODE_UNRESTRICTED, h_u, LVMPS_MODE_ANY,
                     LV_MODE_UNRESTRICTED,
                     LV_MODE_CROSS_CAPABILITY_TRANSFER, u, LV_MODE_UNRESTRICTED);
    m4mu_check(&r, "cross_sentinel_mode_rejected",
               err == LV_E_INTERNAL, "err=%u", err);
    err = m4mu_cross(&e, r2, LV_MODE_RESTRICTED, h_bad,
                     LV_MODE_RESTRICTED, LV_MODE_RESTRICTED, LV_MODE_CROSS_SAME,
                     (lv_cell_id){0u, 0u, 0u}, 0u);
    m4mu_check(&r, "cross_stale_handle_rejected",
               err == LV_E_STALE_HANDLE &&
                   e.diag.reason == LV_REASON_HANDLE_STALE &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_TAG_MISMATCH) == 0,
               "err=%u reason=%s detail=%s", err,
               lvmps_reason_name(e.diag.reason),
               e.diag.detail ? e.diag.detail : "-");
    {
        lv_cell_id ghost = {(uint64_t)M4MU_REALM, 9999u, 1u};
        err = m4mu_cross(&e, ghost, LV_MODE_RESTRICTED, h_r,
                         LV_MODE_RESTRICTED, LV_MODE_RESTRICTED,
                         LV_MODE_CROSS_SAME, (lv_cell_id){0u, 0u, 0u}, 0u);
        m4mu_check(&r, "cross_unknown_actor_rejected",
                   err == LV_E_STALE_HANDLE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_CELL_UNKNOWN) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
    }
    memset(&ms, 0, sizeof(ms));
    ms.struct_size = (uint32_t)sizeof(ms);
    (void)e.ops->stats(e.ops->ctx, &ms, &e.diag);
    m4mu_check(&r, "cross_stats",
               ms.cross_denied >= cross0 + 3u &&
                   ms.capability_launder_denied >= launder0 + 1u &&
                   ms.checks >= checks0 + 13u,
               "cross=%llu/%llu launder=%llu/%llu checks=%llu/%llu",
               (unsigned long long)ms.cross_denied,
               (unsigned long long)cross0,
               (unsigned long long)ms.capability_launder_denied,
               (unsigned long long)launder0, (unsigned long long)ms.checks,
               (unsigned long long)checks0);

    /* ---------------- gate mode hook ---------------- */
    err = m4mu_set_versions(&e, u);
    m4mu_check(&r, "u_versions", err == LV_OK, "err=%u", err);
    err = lvmps_gate_stats(e.gate, &gs);
    m4mu_fill_request(&e, u, h_u, LV_MODE_UNRESTRICTED, &greq);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "gate_unrestricted_ok", err == LV_OK && obs.calls == 1,
               "err=%u detail=%s", err, gd.detail ? gd.detail : "-");
    /* unrestricted actor using a restricted target (boundary) */
    m4mu_fill_request(&e, u, h_r, LV_MODE_RESTRICTED, &greq);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "gate_unrestricted_actor_restricted_target_ok",
               err == LV_OK && obs.calls == 1, "err=%u calls=%d reason=%s", err,
               obs.calls, lvmps_reason_name(gd.reason));
    err = lvmps_gate_stats(e.gate, &gs2);
    m4mu_check(&r, "no_slow_hook_calls",
               err == LV_OK && gs2.slow_hook_calls == gs.slow_hook_calls,
               "slow=%llu->%llu", (unsigned long long)gs.slow_hook_calls,
               (unsigned long long)gs2.slow_hook_calls);
    /* restricted actor + unrestricted target: gate rejects before hooks */
    err = m4mu_set_versions(&e, r2);
    if (err == LV_OK) {
        uint32_t f0 = m4mu_fault_count(&e);
        m4mu_fill_request(&e, r2, h_u, LV_MODE_UNRESTRICTED, &greq);
        err = m4mu_invoke(&e, &greq, &obs, &gd);
        m4mu_check(&r, "gate_restricted_actor_unrestricted_target_denied",
                   err == LV_E_OUT_OF_SCOPE && obs.calls == 0 &&
                       m4mu_fault_count(&e) == f0 + 1u,
                   "err=%u calls=%d faults=%u/%u", err, obs.calls,
                   m4mu_fault_count(&e), f0 + 1u);
    } else {
        m4mu_check(&r, "gate_restricted_actor_unrestricted_target_denied", 0,
                   "set versions err=%u", err);
    }

    /* missing grant at check/hook: an unrestricted Cell without a current
     * grant (simulated recovery state) fails closed. */
    {
        lv_cell_spec sp;
        lv_cell_id miss_root;
        (void)m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &miss_root);
        memset(&sp, 0, sizeof(sp));
        sp.parent = miss_root;
        sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        sp.max_inflight = 8u;
        sp.quota_units = 1000u;
        err = lvmps_cell_internal_add_ex(e.cells, &sp,
                                         (uint32_t)LV_MODE_UNRESTRICTED,
                                         &recovered);
        m4mu_check(&r, "recovered_unrestricted_cell_created", err == LV_OK,
                   "err=%u", err);
        if (err == LV_OK) {
            lv_handle h_rec;
            (void)m4mu_advance(e.cells, recovered);
            err = m4mu_cell_mode(&e, recovered, &cr);
            m4mu_check(&r, "cell_mode_missing_grant_fail_closed",
                       err == LV_E_NOT_READY &&
                           e.diag.reason == LV_REASON_AUTH_MISSING &&
                           e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_GRANT_MISSING) == 0 &&
                           cr.state == LV_BINDING_STATE_ABSENT &&
                           cr.mode == LV_MODE_RESTRICTED,
                       "err=%u reason=%s detail=%s state=%u", err,
                       lvmps_reason_name(e.diag.reason),
                       e.diag.detail ? e.diag.detail : "-", cr.state);
            err = m4mu_issue_handle(&e, recovered, 0x3201u,
                                    LV_MODE_UNRESTRICTED, &h_rec);
            if (err == LV_OK) {
                (void)m4mu_set_versions(&e, recovered);
            }
            {
                uint32_t f0 = m4mu_fault_count(&e);
                m4mu_fill_request(&e, recovered, h_rec, LV_MODE_UNRESTRICTED,
                                  &greq);
                err = m4mu_invoke(&e, &greq, &obs, &gd);
                m4mu_check(&r, "gate_missing_grant_fail_closed",
                           err == LV_E_NOT_READY && obs.calls == 0 &&
                               m4mu_fault_count(&e) == f0 + 1u &&
                               gd.reason == LV_REASON_AUTH_MISSING,
                           "err=%u calls=%d faults=%u/%u reason=%s", err,
                           obs.calls, m4mu_fault_count(&e), f0 + 1u,
                           lvmps_reason_name(gd.reason));
            }
        }
    }

    /* ---------------- lifecycle ---------------- */
    /* unknown cell */
    {
        lv_cell_id ghost = {(uint64_t)M4MU_REALM, 8888u, 1u};
        err = m4mu_notify(&e, (uint32_t)LV_BINDING_LIFECYCLE_STOP_REQUESTED,
                          ghost, 0u);
        m4mu_check(&r, "lifecycle_unknown_cell",
                   err == LV_E_STALE_HANDLE &&
                       e.diag.reason == LV_REASON_HANDLE_STALE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_CELL_UNKNOWN) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
    }
    /* STOP_REQUESTED on u: checks fail closed, grant history kept, CellCore
     * tag unchanged, gate denied. */
    err = m4mu_notify(&e, (uint32_t)LV_BINDING_LIFECYCLE_STOP_REQUESTED, u,
                      0u);
    m4mu_check(&r, "notify_stop_ok", err == LV_OK, "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_notify(&e, (uint32_t)LV_BINDING_LIFECYCLE_STOP_REQUESTED, u,
                      0u);
    m4mu_check(&r, "notify_stop_idempotent", err == LV_OK, "err=%u", err);
    (void)lvmps_cell_core_get(e.cells, &u, &info);
    m4mu_check(&r, "revocation_or_stop_keeps_cell_mode_tag",
               info.mode == LV_MODE_UNRESTRICTED, "mode=%u", info.mode);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "cell_mode_stopped_fail_closed",
               err == LV_E_DRAINING &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    m4mu_fill_request(&e, u, h_u, LV_MODE_UNRESTRICTED, &greq);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "gate_stopped_denied",
               err == LV_E_DRAINING && obs.calls == 0,
               "err=%u calls=%d reason=%s", err, obs.calls,
               lvmps_reason_name(gd.reason));
    err = m4mu_notify(&e, (uint32_t)LV_BINDING_LIFECYCLE_DESTROYED, u, 0u);
    m4mu_check(&r, "notify_destroyed_ok", err == LV_OK, "err=%u", err);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "cell_mode_destroyed_fail_closed",
               err == LV_E_DESTROYED &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");

    /* REAUTH / NEW_GENERATION on u3: old Cell fails closed; re-issued domain
     * grant + new Cell works; old Cell stays fail-closed. */
    err = m4mu_add_unrestricted(&e, p, &kd, 1u, &u3);
    m4mu_check(&r, "u3_created", err == LV_OK, "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_notify(&e, (uint32_t)LV_BINDING_LIFECYCLE_REAUTH_REQUIRED, u3,
                      (uint32_t)LV_BINDING_LIFECYCLE_FLAG_NEW_GENERATION);
    m4mu_check(&r, "notify_reauth_ok", err == LV_OK, "err=%u", err);
    err = m4mu_cell_mode(&e, u3, &cr);
    m4mu_check(&r, "cell_mode_reauth_fail_closed",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.reason == LV_REASON_MODE_VIOLATION &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u reason=%s detail=%s", err,
               lvmps_reason_name(e.diag.reason),
               e.diag.detail ? e.diag.detail : "-");
    /* re-issue the domain grant (new generation) and create a new Cell */
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    owner_id, root, 0u, 0u, 0u, 0u, NULL, 0u,
                    (uint32_t)LV_MODE_SCOPE_FLAG_DOMAIN_SUBTREE, 0u);
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
    m4mu_check(&r, "reissue_grant_after_reauth",
               err == LV_OK && out2.record_generation == 2u,
               "err=%u gen=%llu detail=%s", err,
               (unsigned long long)out2.record_generation,
               e.diag.detail ? e.diag.detail : "-");
    {
        lv_cell_spec sp;
        memset(&sp, 0, sizeof(sp));
        sp.parent = p;
        sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        sp.max_inflight = 8u;
        sp.quota_units = 1000u;
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &kd, 2u, &u4, &e.diag);
        m4mu_check(&r, "new_cell_after_reauth_created", err == LV_OK,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        if (err == LV_OK) {
            (void)m4mu_advance(e.cells, u4);
            err = m4mu_cell_mode(&e, u4, &cr);
            m4mu_check(&r, "new_cell_after_reauth_active",
                       err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
                       "err=%u state=%u", err, cr.state);
        }
    }
    err = m4mu_cell_mode(&e, u3, &cr);
    m4mu_check(&r, "old_cell_stays_fail_closed_after_reissue",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");

    /* OWNER_TRANSFERRED SAME_GENERATION does not disturb mode; NEW_GENERATION
     * flag marks stale. FAILED/END_TERMINAL mapping. */
    err = m4mu_add_unrestricted(&e, p, &kd, 2u, &u5);
    m4mu_check(&r, "u5_created", err == LV_OK, "err=%u", err);
    err = m4mu_notify(&e, (uint32_t)LV_BINDING_LIFECYCLE_OWNER_TRANSFERRED,
                      u5, (uint32_t)LV_BINDING_LIFECYCLE_FLAG_SAME_GENERATION);
    m4mu_check(&r, "notify_transfer_same_generation_ok", err == LV_OK,
               "err=%u", err);
    err = m4mu_cell_mode(&e, u5, &cr);
    m4mu_check(&r, "transfer_same_generation_keeps_mode",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
               "err=%u state=%u", err, cr.state);
    err = m4mu_notify(&e, (uint32_t)LV_BINDING_LIFECYCLE_END_TERMINAL, u5, 0u);
    m4mu_check(&r, "notify_end_terminal_ok", err == LV_OK, "err=%u", err);
    err = m4mu_cell_mode(&e, u5, &cr);
    m4mu_check(&r, "cell_mode_end_terminal_fail_closed",
               err == LV_E_DRAINING, "err=%u", err);

    /* DESTROYED prunes authority registrations pinned to that Cell. */
    {
        lv_mode_authority_record arec;
        lv_cell_id dcell_u;
        err = m4mu_add_restricted(&e, root, &dcell);
        if (err == LV_OK) {
            memset(&arec, 0, sizeof(arec));
            arec.struct_size = (uint32_t)sizeof(arec);
            arec.kind = (uint32_t)LV_MODE_AUTHORITY_KIND_ASSEMBLY;
            arec.boot_generation = lvmps_boot_generation();
            arec.realm = M4MU_REALM;
            arec.domain = root.instance;
            arec.authority_id_hash = asm_id;
            arec.authority_cell = dcell;
            lvmps_diag_clear(&e.diag);
            err = lvmps_mode_service_register_authority(e.mode_state, &arec,
                                                        &e.diag);
            m4mu_check(&r, "assembly_with_cell_registered", err == LV_OK,
                       "err=%u", err);
        }
        kk_asm = m4mu_key_domain(M4MU_REALM, root.instance);
        m4mu_fill_grant(&req, kk_asm, (uint32_t)LV_BINDING_AUTHORITY_ASSEMBLY,
                        asm_id, dcell, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out, &e.diag);
        m4mu_check(&r, "assembly_grant_with_cell_ok", err == LV_OK,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        err = m4mu_notify(&e, (uint32_t)LV_BINDING_LIFECYCLE_DESTROYED, dcell,
                          0u);
        m4mu_check(&r, "notify_destroyed_dcell_ok", err == LV_OK, "err=%u",
                   err);
        lvmps_diag_clear(&e.diag);
        err = e.ops->grant_issue(e.ops->ctx, &req, &out2, &e.diag);
        m4mu_check(&r, "destroyed_cell_authority_pruned",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        dcell_u = dcell;
        (void)dcell_u;
    }

    /* invalid lifecycle args */
    {
        lv_binding_lifecycle_event ev;
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = 1u;
        ev.kind = (uint32_t)LV_BINDING_LIFECYCLE_STOP_REQUESTED;
        ev.cell = r2;
        lvmps_diag_clear(&e.diag);
        err = e.ops->notify_lifecycle(e.ops->ctx, &ev, &e.diag);
        m4mu_check(&r, "notify_bad_struct_size", err == LV_E_INTERNAL,
                   "err=%u", err);
        ev.struct_size = (uint32_t)sizeof(ev);
        ev.cell = (lv_cell_id){0u, 0u, 0u};
        lvmps_diag_clear(&e.diag);
        err = e.ops->notify_lifecycle(e.ops->ctx, &ev, &e.diag);
        m4mu_check(&r, "notify_zero_cell", err == LV_E_INTERNAL, "err=%u", err);
        ev.cell = r2;
        ev.kind = 0u;
        lvmps_diag_clear(&e.diag);
        err = e.ops->notify_lifecycle(e.ops->ctx, &ev, &e.diag);
        m4mu_check(&r, "notify_bad_kind", err == LV_E_INTERNAL, "err=%u", err);
    }

    /* ---------------- constraint allow-view exemption ---------------- */
    {
        m4mu_env ce;
        lv_cell_id croot, cp, c_unres, c_res, c_noview;
        lv_handle ch_unres, ch_res, ch_noview;
        lv_binding_record creq, cout;
        lv_gate_request creq_g;
        m4mu_target_obs cobs;
        lv_diag cd;
        lv_allow_binding cb;
        lv_allow_view_info cvinfo;
        lv_allow_view_spec cvs;
        lv_allow_entry centry;
        lv_binding_key ck;
        lv_constraint_stats cst0, cst1;
        lv_cell_info cinfo;
        void *cstate = NULL;
        uint64_t cowner = UINT64_C(0xC0C0C0C0C0C0C0C0);
        lv_err cerr;

        if (m4mu_start_direct(&ce, 0u) != LV_OK) {
            m4mu_check(&r, "constraint_env_setup", 0, "start failed");
        } else {
            cmem = aligned_alloc(64u, 2u * 1024u * 1024u);
            if (cmem == NULL ||
                lvmps_arena_create(cmem, 2u * 1024u * 1024u, &carena) !=
                    LV_OK) {
                m4mu_check(&r, "constraint_env_setup", 0, "arena failed");
            }
            {
                lv_kernel_plugin_env cenv;
                memset(&cenv, 0, sizeof(cenv));
                cenv.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
                cenv.struct_size = (uint32_t)sizeof(cenv);
                cenv.arena = carena;
                cenv.handles = ce.handles;
                cenv.cells = ce.cells;
                cenv.gate = ce.gate;
                cenv.faults = ce.faults;
                cenv.mechanisms = &ce.mech;
                cenv.plugin_id = "kplug.constraint";
                cenv.plugin_id_hash =
                    lvmps_fnv1a64("kplug.constraint", 15u);
                cenv.plugin_version = 1u;
                cerr = lvmps_constraint_service_create(&cenv, &cstate, &cops);
            }
            m4mu_check(&r, "constraint_service_created",
                       cerr == LV_OK && cops != NULL, "err=%u", cerr);
            (void)m4mu_add_restricted(&ce, (lv_cell_id){0u, 0u, 0u}, &croot);
            ck = m4mu_key_domain(M4MU_REALM, croot.instance);
            m4mu_fill_grant(&creq, ck,
                            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                            cowner, croot, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
            cerr = m4mu_issue(&ce, &creq, &cout);
            m4mu_check(&r, "constraint_grant", cerr == LV_OK, "err=%u", cerr);
            (void)m4mu_add_restricted(&ce, croot, &cp);
            (void)m4mu_add_unrestricted(&ce, cp, &ck, 1u, &c_unres);
            (void)m4mu_add_restricted(&ce, croot, &c_res);
            (void)m4mu_add_restricted(&ce, croot, &c_noview);
            (void)lvmps_cell_core_get(ce.cells, &c_noview, &cinfo);
            m4mu_check(&r, "constraint_cells_ready",
                       cinfo.state == (uint32_t)LV_CELL_RUNNING,
                       "state=%u", cinfo.state);

            memset(&centry, 0, sizeof(centry));
            centry.effect_kind = LVMPS_ALLOW_ANY;
            centry.target_type = 0x3401u;
            centry.flags = (uint32_t)LV_ALLOW_ENTRY_ALLOW;
            centry.max_units = 0u;
            memset(&cvs, 0, sizeof(cvs));
            cvs.struct_size = (uint32_t)sizeof(cvs);
            cvs.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
            cvs.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
            cvs.entry_count = 1u;
            cvs.entry_size = (uint32_t)sizeof(lv_allow_entry);
            cvs.entries = &centry;
            memset(&cvinfo, 0, sizeof(cvinfo));
            cvinfo.struct_size = (uint32_t)sizeof(cvinfo);
            lvmps_diag_clear(&cd);
            cerr = cops->compile(cops->ctx, &cvs, &cvinfo, &cd);
            m4mu_check(&r, "constraint_view_compiled",
                       cerr == LV_OK && cvinfo.view_id != 0u, "err=%u", cerr);
            memset(&cb, 0, sizeof(cb));
            cb.struct_size = (uint32_t)sizeof(cb);
            lvmps_diag_clear(&cd);
            cerr = cops->install(cops->ctx, &c_res, cvinfo.view_id,
                                 cvinfo.view_version, &cb, &cd);
            m4mu_check(&r, "constraint_view_installed",
                       cerr == LV_OK && cb.constraint_version != 0u,
                       "err=%u", cerr);

            (void)m4mu_issue_handle(&ce, c_unres, 0x3401u,
                                    LV_MODE_UNRESTRICTED, &ch_unres);
            (void)m4mu_issue_handle(&ce, c_res, 0x3401u, LV_MODE_RESTRICTED,
                                    &ch_res);
            (void)m4mu_issue_handle(&ce, c_noview, 0x3401u, LV_MODE_RESTRICTED,
                                    &ch_noview);
            {
                lv_gate_versions gv;
                memset(&gv, 0, sizeof(gv));
                gv.view_epoch = 1u;
                gv.service_gen = 1u;
                gv.binding_gen = 1u;
                gv.task_gen = 1u;
                gv.type_version = 1u;
                gv.auth_version = 1u;
                gv.constraint_version = 0u;
                gv.disposal_version = 0u;
                lvmps_diag_clear(&cd);
                cerr = lvmps_gate_set_versions(ce.gate, &c_unres, &gv, &cd);
                m4mu_check(&r, "constraint_unres_versions_no_view",
                           cerr == LV_OK, "err=%u", cerr);
                gv.view_epoch = cb.view_epoch;
                gv.constraint_version = cb.constraint_version;
                cerr = lvmps_gate_set_versions(ce.gate, &c_res, &gv, &cd);
                m4mu_check(&r, "constraint_res_versions_with_view",
                           cerr == LV_OK, "err=%u", cerr);
                gv.view_epoch = 1u;
                gv.constraint_version = 0u;
                cerr = lvmps_gate_set_versions(ce.gate, &c_noview, &gv, &cd);
                m4mu_check(&r, "constraint_noview_versions", cerr == LV_OK,
                           "err=%u", cerr);
            }
            memset(&cst0, 0, sizeof(cst0));
            cst0.struct_size = (uint32_t)sizeof(cst0);
            (void)cops->stats(cops->ctx, &cst0, &cd);
            /* unrestricted Cell without an allow view: gate admits because the
             * CHECK hook exempts unrestricted actors from allow-set coverage. */
            m4mu_fill_request(&ce, c_unres, ch_unres, LV_MODE_UNRESTRICTED,
                              &creq_g);
            creq_g.versions.view_epoch = 1u;
            creq_g.versions.constraint_version = 0u;
            cerr = m4mu_invoke(&ce, &creq_g, &cobs, &cd);
            m4mu_check(&r, "constraint_unrestricted_no_view_admitted",
                       cerr == LV_OK && cobs.calls == 1,
                       "err=%u calls=%d reason=%s", cerr, cobs.calls,
                       lvmps_reason_name(cd.reason));
            memset(&cst1, 0, sizeof(cst1));
            cst1.struct_size = (uint32_t)sizeof(cst1);
            (void)cops->stats(cops->ctx, &cst1, &cd);
            m4mu_check(&r, "constraint_unrestricted_not_undecidable",
                       cst1.undecidable == cst0.undecidable,
                       "undecidable=%llu->%llu",
                       (unsigned long long)cst0.undecidable,
                       (unsigned long long)cst1.undecidable);
            /* restricted Cell with the installed allow view: admitted. */
            m4mu_fill_request(&ce, c_res, ch_res, LV_MODE_RESTRICTED,
                              &creq_g);
            creq_g.versions.view_epoch = cb.view_epoch;
            creq_g.versions.constraint_version = cb.constraint_version;
            cerr = m4mu_invoke(&ce, &creq_g, &cobs, &cd);
            m4mu_check(&r, "constraint_restricted_with_view_admitted",
                       cerr == LV_OK && cobs.calls == 1,
                       "err=%u calls=%d reason=%s", cerr, cobs.calls,
                       lvmps_reason_name(cd.reason));
            /* restricted Cell without a view: still rejected (M1 unchanged). */
            m4mu_fill_request(&ce, c_noview, ch_noview, LV_MODE_RESTRICTED,
                              &creq_g);
            creq_g.versions.view_epoch = 1u;
            creq_g.versions.constraint_version = 0u;
            cerr = m4mu_invoke(&ce, &creq_g, &cobs, &cd);
            m4mu_check(&r, "constraint_restricted_no_view_rejected",
                       cerr == LV_E_UNJUDGED && cobs.calls == 0,
                       "err=%u calls=%d reason=%s", cerr, cobs.calls,
                       lvmps_reason_name(cd.reason));
            if (cstate != NULL) {
                (void)lvmps_constraint_service_destroy(cstate);
            }
            (void)m4mu_stop(&ce);
            free(cmem);
            cmem = NULL;
        }
    }

    /* ---------------- stale hook after destroy ---------------- */
    {
        lv_cell_id sroot;
        lv_handle sh;
        lv_gate_request sreq;
        m4mu_target_obs sobs;
        lv_diag sd;
        err = m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &sroot);
        if (err == LV_OK) {
            err = m4mu_issue_handle(&e, sroot, 0x3301u, LV_MODE_RESTRICTED,
                                    &sh);
        }
        if (err == LV_OK) {
            (void)m4mu_set_versions(&e, sroot);
        }
        m4mu_fill_request(&e, sroot, sh, LV_MODE_RESTRICTED, &sreq);
        /* Destroy only the mode service: the host (gate/CellCore) stays alive
         * so the retained hook token is still invoked by the gate. */
        err = lvmps_mode_service_destroy(e.mode_state);
        e.mode_state = NULL;
        e.started = 0;
        m4mu_check(&r, "mode_service_destroyed", err == LV_OK, "err=%u", err);
        lvmps_diag_clear(&sd);
        memset(&sobs, 0, sizeof(sobs));
        err = m4mu_invoke(&e, &sreq, &sobs, &sd);
        m4mu_check(&r, "stale_hook_after_destroy_fails_closed",
                   err == LV_E_NOT_READY && sobs.calls == 0,
                   "err=%u calls=%d reason=%s", err, sobs.calls,
                   lvmps_reason_name(sd.reason));
        free(e.arena_mem);
        e.arena_mem = NULL;
    }
    return m4mu_finish(&r, "m4_modes_boundary");
}

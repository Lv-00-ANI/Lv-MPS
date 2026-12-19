/* M4-P10 非受限 Cell 创建与 gate mode hook 强制执行 (EU7; MPS-51/33).
 *
 * Independent public-ABI probe. Oracle: O7/O8, D13 6.7/8.4/12.5, T5 MPS-51,
 * frozen kernel/modes.h + kernel/gate.h + kernel/auth.h.
 */
#include "m4_helpers.h"

#include <stdio.h>
#include <string.h>

#define TT_A 0x3501u

static m4_fixture g_fx;
static m4_ctx g_ctx;

static uint32_t faults(void) {
    uint32_t n = 0;
    (void)lvmps_fault_count(g_fx.faults, &n);
    return n;
}

static lv_err set_tuple(lv_cell_id task, uint64_t view_epoch, uint64_t auth_ver,
                        uint64_t bgen, uint64_t tgen, uint64_t constraint_ver,
                        lv_diag *diag) {
    lv_gate_versions gv;
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = view_epoch;
    gv.service_gen = 1u;
    gv.binding_gen = bgen;
    gv.task_gen = tgen;
    gv.type_version = 1u;
    gv.auth_version = auth_ver;
    gv.constraint_version = constraint_ver;
    return m4_fx_set_versions(&g_fx, task, &gv, diag);
}

static lv_err gate_call(lv_cell_id actor, lv_handle target, uint32_t mode,
                        m4_target_obs *obs, lv_finish_report *rep, lv_diag *diag) {
    lv_gate_request req;
    lv_err err = m4_fx_request(&g_fx, actor, target, TT_A, mode, LV_EFFECT_NONE, 1u, &req, diag);
    if (err != LV_OK) return err;
    memset(obs, 0, sizeof(*obs));
    return m4_fx_invoke(&g_fx, &req, obs, rep, diag);
}

int main(void) {
    lv_diag diag;
    lv_cell_id root, u, uc, uc2, uc3;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[1] = {m4_allow(LV_EFFECT_NONE, TT_A, 0u)};
    lv_auth_grant g, g3;
    lv_binding_record out, kreq;
    uint64_t mode_gen = 0u;
    lv_binding_key mode_key;
    lv_auth_local_binding b;
    lv_handle tU, tU2, tR;
    m4_mode_grant_spec ms;
    m4_grant_spec gs;
    lv_mode_check_result mc;
    m4_target_obs obs;
    lv_finish_report rep;
    lv_gate_stats gs0, gs1;
    lv_err err;
    uint32_t f0, c0;
    lv_cell_info ci;

    m4_init(&g_ctx, "M4-P10", "real-abi");
    memset(&diag, 0, sizeof(diag));
    err = m4_fx_start(&g_fx, NULL, &diag);
    m4_check(&g_ctx, "boot_resolve_ops", err == LV_OK && g_fx.model && g_fx.mode,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || g_fx.mode == NULL) return m4_finish(&g_ctx);
    err = m4_fx_setup_gate_type(&g_fx, TT_A, &diag);
    m4_check(&g_ctx, "gate_type_checker_view_setup", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));

    /* Restricted root R and target tR; unrestricted root U via kernel path. */
    err = m4_fx_make_root(&g_fx, 1000u, 8u, &root, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_A, LV_MODE_RESTRICTED, &tR, &diag);
    if (err == LV_OK) {
        memset(&ms, 0, sizeof(ms));
        ms.key = m4_key_domain(M4_FX_REALM, 0u);
        ms.authority = LV_BINDING_AUTHORITY_KERNEL_PATH;
        ms.flags = LV_BINDING_FLAG_KERNEL_MATERIAL;
        ms.grantor_hash = M4_ISSUER_HASH;
        kreq = m4_rec_mode_grant(&ms);
        mode_key = kreq.key;
        memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
        err = g_fx.mode->grant_issue(g_fx.mode->ctx, &kreq, &out, &diag);
        if (err == LV_OK) mode_gen = out.record_generation;
        if (err == LV_OK) {
            err = m4_fx_make_unrestricted(&g_fx, (lv_cell_id){0,0,0}, 1000u, 8u,
                                          &kreq.key, out.record_generation, &u, &diag);
        }
    }
    if (err == LV_OK) err = m4_fx_make_unrestricted(&g_fx, u, 100u, 4u, &kreq.key, out.record_generation, &uc, &diag);
    if (err == LV_OK) err = m4_fx_make_unrestricted(&g_fx, u, 100u, 4u, &kreq.key, out.record_generation, &uc2, &diag);
    if (err == LV_OK) err = m4_fx_make_unrestricted(&g_fx, u, 100u, 4u, &kreq.key, out.record_generation, &uc3, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, u, TT_A, LV_MODE_UNRESTRICTED, &tU, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, u, TT_A, LV_MODE_UNRESTRICTED, &tU2, &diag);
    m4_check(&g_ctx, "setup_unrestricted_cells_and_targets", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);
    memset(&ci, 0, sizeof(ci));
    err = lvmps_cell_core_get(g_fx.cells, &uc, &ci);
    m4_check(&g_ctx, "unrestricted_cell_mode_tag", err == LV_OK && ci.mode == LV_MODE_UNRESTRICTED,
             "err=%s mode=%u", lvmps_err_name(err), ci.mode);

    /* Cell-scope AuthBinding (kernel-path root owns domain 0; CELL scope avoids
     * the domain-key ambiguity) + P + grant for uc; no allow view on purpose. */
    {
        lv_binding_record rq = m4_rec_auth_cell_default(uc, M4_DOMAIN_OWNER_HASH);
        memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
        err = g_fx.model->bind_provider(g_fx.model->ctx, &rq, NULL, NULL, &out, &diag);
    }
    if (err == LV_OK) err = m4_fx_install_p(&g_fx, cp, 1u, 0u, &p, &diag);
    if (err == LV_OK) {
        memset(&gs, 0, sizeof(gs));
        gs.subject = uc; gs.instance = uc; gs.resource_owner = u;
        gs.issuer_cell = u; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cp; gs.ct_count = 1u;
        lv_auth_grant in = m4_grant_build(&gs);
        memset(&g, 0, sizeof(g)); g.struct_size = (uint32_t)sizeof(g);
        err = g_fx.model->grant_issue(g_fx.model->ctx, &in, &g, &diag);
    }
    if (err == LV_OK) {
        err = m4_fx_task_bind(&g_fx, uc, uc, g.grant_id, g.auth_version, p.snapshot_version,
                              1u, 1u, LV_MODE_UNRESTRICTED, &b, &diag);
    }
    m4_check(&g_ctx, "unrestricted_binding_and_grant_setup", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);

    /* No allow view for uc: gate_set_versions with constraint_version=0. */
    err = set_tuple(uc, 1u, b.auth_version, b.binding_gen, b.task_gen, 0u, &diag);
    m4_check(&g_ctx, "gate_tuple_without_allow_view", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));

    /* A. valid grant + B: unrestricted actor admitted once without allow-set coverage. */
    {
        memset(&gs0, 0, sizeof(gs0)); memset(&gs1, 0, sizeof(gs1));
        (void)lvmps_gate_stats(g_fx.gate, &gs0);
        f0 = faults();
        err = gate_call(uc, tU, LV_MODE_UNRESTRICTED, &obs, &rep, &diag);
        (void)lvmps_gate_stats(g_fx.gate, &gs1);
        m4_check(&g_ctx, "unrestricted_admitted_once_without_allow_view",
                 err == LV_OK && obs.calls == 1 && rep.outcome == LV_FINISH_PERFORMED
                 && faults() == f0,
                 "err=%s calls=%d outcome=%u faults=%u->%u detail=%s", lvmps_err_name(err),
                 obs.calls, (unsigned)rep.outcome, f0, faults(), m4_diag_detail(&diag));
        m4_check(&g_ctx, "mode_and_auth_hooks_are_fast_no_slow_calls",
                 gs1.slow_hook_calls == gs0.slow_hook_calls,
                 "slow_hook_calls=%llu->%llu", (unsigned long long)gs0.slow_hook_calls,
                 (unsigned long long)gs1.slow_hook_calls);
        /* An unrestricted actor's B is bound with mode=UNRESTRICTED; a request
         * carrying mode=RESTRICTED (required for a restricted target) does not
         * match B.mode and is a mode mismatch: governed gate fails closed. */
        {
            lv_gate_request req;
            f0 = faults();
            err = m4_fx_request(&g_fx, uc, tR, TT_A, LV_MODE_RESTRICTED, LV_EFFECT_NONE, 1u, &req, &diag);
            memset(&obs, 0, sizeof(obs));
            if (err == LV_OK) err = m4_fx_invoke(&g_fx, &req, &obs, &rep, &diag);
            m4_check(&g_ctx, "unrestricted_B_mode_restricted_target_request_fail_closed",
                     err != LV_OK && obs.calls == 0 && faults() == f0 + 1u,
                     "err=%s reason=%s calls=%d detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), obs.calls, m4_diag_detail(&diag));
        }
    }

    /* B. unrestricted does not replace authorization: uc2 has valid grant but no B -> fail closed. */
    {
        memset(&gs, 0, sizeof(gs));
        gs.subject = uc2; gs.instance = uc2; gs.resource_owner = u;
        gs.issuer_cell = u; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cp; gs.ct_count = 1u;
        lv_auth_grant in = m4_grant_build(&gs);
        lv_auth_grant g2;
        memset(&g2, 0, sizeof(g2)); g2.struct_size = (uint32_t)sizeof(g2);
        err = g_fx.model->grant_issue(g_fx.model->ctx, &in, &g2, &diag);
        if (err == LV_OK) err = set_tuple(uc2, 1u, g2.auth_version, 1u, 1u, 0u, &diag);
        f0 = faults();
        if (err == LV_OK) err = gate_call(uc2, tU2, LV_MODE_UNRESTRICTED, &obs, &rep, &diag);
        m4_check(&g_ctx, "unrestricted_without_B_fails_closed_zero_callback",
                 err == LV_E_UNJUDGED && diag.reason == LV_REASON_AUTH_MISSING
                 && obs.calls == 0 && faults() == f0 + 1u,
                 "err=%s reason=%s calls=%d faults=%u->%u detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), obs.calls, f0, faults(), m4_diag_detail(&diag));
    }

    /* C. request mode mismatch on unrestricted target -> refused zero callback. */
    {
        f0 = faults();
        err = gate_call(uc, tU, LV_MODE_RESTRICTED, &obs, &rep, &diag);
        m4_check(&g_ctx, "unrestricted_target_mode_mismatch_zero_callback",
                 err != LV_OK && obs.calls == 0 && faults() == f0 + 1u,
                 "err=%s reason=%s calls=%d faults=%u->%u detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), obs.calls, f0, faults(), m4_diag_detail(&diag));
    }

    /* D. grant revocation blocks new admissions; mode tag unchanged; fail closed. */
    {
        lv_binding_revoke_spec rs;
        memset(&rs, 0, sizeof(rs));
        rs.struct_size = (uint32_t)sizeof(rs);
        rs.revoker_cell = u;
        rs.revoker_id_hash = M4_RESOURCE_OWNER_HASH;
        rs.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        rs.reason = LV_REASON_AUTH_DENIED;
        err = g_fx.model->grant_revoke(g_fx.model->ctx, g.grant_id, g.auth_version, &rs, &diag);
        m4_check(&g_ctx, "resource_owner_revokes_unrestricted_grant", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        memset(&ci, 0, sizeof(ci));
        (void)lvmps_cell_core_get(g_fx.cells, &uc, &ci);
        m4_check(&g_ctx, "revocation_does_not_rewrite_cell_mode_tag",
                 ci.mode == LV_MODE_UNRESTRICTED, "mode=%u", ci.mode);
        /* Revoking T blocks authorization; the ModeGrant is independent and
         * remains active until explicitly revoked (block F). */
        memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
        err = g_fx.mode->cell_mode(g_fx.mode->ctx, &uc, &mc, &diag);
        m4_check(&g_ctx, "cell_mode_unaffected_by_auth_grant_revoke",
                 err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE,
                 "err=%s state=%u detail=%s", lvmps_err_name(err), mc.state, m4_diag_detail(&diag));
        f0 = faults();
        c0 = (uint32_t)f0;
        err = gate_call(uc, tU, LV_MODE_UNRESTRICTED, &obs, &rep, &diag);
        m4_check(&g_ctx, "gate_new_admission_blocked_after_revoke",
                 err != LV_OK && obs.calls == 0 && faults() > c0,
                 "err=%s reason=%s calls=%d faults=%u->%u detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), obs.calls, c0, faults(), m4_diag_detail(&diag));
    }

    /* E. expiry fails closed at check time (time-bound grant on uc3). */
    {
        lv_mono_time now;
        lv_auth_grant g3r;
        memset(&now, 0, sizeof(now));
        err = m4_fx_now(&g_fx, &now);
        memset(&gs, 0, sizeof(gs));
        gs.subject = uc3; gs.instance = uc3; gs.resource_owner = u;
        gs.issuer_cell = u; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cp; gs.ct_count = 1u;
        gs.expires_ns = now.ns + 1000000000000ull; /* +1000s */
        gs.boot_gen = now.boot_generation;
        lv_auth_grant in = m4_grant_build(&gs);
        memset(&g3, 0, sizeof(g3)); g3.struct_size = (uint32_t)sizeof(g3);
        err = g_fx.model->grant_issue(g_fx.model->ctx, &in, &g3, &diag);
        m4_check(&g_ctx, "time_bound_unrestricted_grant_issued",
                 err == LV_OK && g3.expires_at.ns == gs.expires_ns,
                 "err=%s exp=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)g3.expires_at.ns, m4_diag_detail(&diag));
        if (err == LV_OK) {
            lv_binding_record rq3 = m4_rec_auth_cell_default(uc3, M4_DOMAIN_OWNER_HASH);
            lv_binding_record rec3;
            memset(&rec3, 0, sizeof(rec3)); rec3.struct_size = (uint32_t)sizeof(rec3);
            err = g_fx.model->bind_provider(g_fx.model->ctx, &rq3, NULL, NULL, &rec3, &diag);
        }
        if (err == LV_OK) {
            err = m4_fx_task_bind(&g_fx, uc3, uc3, g3.grant_id, g3.auth_version, p.snapshot_version,
                                  1u, 1u, LV_MODE_UNRESTRICTED, &b, &diag);
            if (err == LV_OK) err = set_tuple(uc3, 1u, b.auth_version, b.binding_gen, b.task_gen, 0u, &diag);
            if (err == LV_OK) err = gate_call(uc3, tU2, LV_MODE_UNRESTRICTED, &obs, &rep, &diag);
            m4_check(&g_ctx, "time_bound_unrestricted_admits_before_expiry",
                     err == LV_OK && obs.calls == 1, "err=%s calls=%d detail=%s",
                     lvmps_err_name(err), obs.calls, m4_diag_detail(&diag));
            /* grant_get at current time is ACTIVE; explicit expired now is covered in P08.
             * Here corrupt/expired via clock is not fast to reach; verify record expiry field. */
            memset(&g3r, 0, sizeof(g3r));
            err = g_fx.model->grant_get(g_fx.model->ctx, g3.grant_id, 0u, &g3r, &diag);
            m4_check(&g_ctx, "time_bound_grant_get_exposes_expiry",
                     err == LV_OK && g3r.expires_at.ns == gs.expires_ns,
                     "err=%s exp=%llu det=%s", lvmps_err_name(err),
                     (unsigned long long)g3r.expires_at.ns, m4_diag_detail(&diag));
        }
    }

    /* F. ModeGrant revocation fails closed at cell_mode and mode gate hook. */
    {
        lv_binding_revoke_spec rs;
        f0 = faults();
        memset(&rs, 0, sizeof(rs));
        rs.struct_size = (uint32_t)sizeof(rs);
        rs.revoker_id_hash = M4_ISSUER_HASH;
        rs.authority = LV_BINDING_AUTHORITY_KERNEL_PATH;
        rs.reason = LV_REASON_AUTH_DENIED;
        err = g_fx.mode->grant_revoke(g_fx.mode->ctx, &mode_key, mode_gen, &rs, &diag);
        m4_check(&g_ctx, "mode_grant_revoke_kernel_path_ok", err == LV_OK,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        memset(&ci, 0, sizeof(ci));
        (void)lvmps_cell_core_get(g_fx.cells, &uc, &ci);
        m4_check(&g_ctx, "mode_grant_revoke_does_not_rewrite_cell_mode_tag",
                 ci.mode == LV_MODE_UNRESTRICTED, "mode=%u", ci.mode);
        memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
        err = g_fx.mode->cell_mode(g_fx.mode->ctx, &uc, &mc, &diag);
        m4_check(&g_ctx, "cell_mode_fails_closed_after_mode_grant_revoke",
                 err != LV_OK, "err=%s state=%u reason=%s detail=%s", lvmps_err_name(err),
                 mc.state, lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        err = gate_call(uc, tU, LV_MODE_UNRESTRICTED, &obs, &rep, &diag);
        m4_check(&g_ctx, "gate_unrestricted_blocked_after_mode_grant_revoke",
                 err != LV_OK && obs.calls == 0 && faults() > f0,
                 "err=%s reason=%s calls=%d fault=%u->%u detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), obs.calls, f0, faults(), m4_diag_detail(&diag));
    }

    (void)u; (void)uc3; (void)tR;
    return m4_finish(&g_ctx);
}

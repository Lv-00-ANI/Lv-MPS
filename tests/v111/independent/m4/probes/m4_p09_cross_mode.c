/* M4-P09 跨模式/句柄模式洗白/模式≠信任 (EU7; MPS-51/33).
 *
 * Independent public-ABI probe. Oracle: O8, D13 6.7/11.2/19.4, T5 MPS-51,
 * frozen kernel/modes.h + kernel/handle.h + kernel/gate.h + kernel/auth.h.
 */
#include "m4_helpers.h"

#include <stdio.h>
#include <string.h>

#define TT_A 0x3401u

static m4_fixture g_fx;
static m4_ctx g_ctx;

static uint32_t faults(void) {
    uint32_t n = 0;
    (void)lvmps_fault_count(g_fx.faults, &n);
    return n;
}

static lv_mode_cross_check cc_base(lv_cell_id actor, uint32_t actor_mode,
                                   uint32_t requested, lv_handle target,
                                   uint32_t target_mode, uint32_t direction) {
    lv_mode_cross_check cc;
    memset(&cc, 0, sizeof(cc));
    cc.struct_size = (uint32_t)sizeof(cc);
    cc.actor = actor;
    cc.actor_mode = actor_mode;
    cc.requested_mode = requested;
    cc.target = target;
    cc.target_mode = target_mode;
    cc.effect_kind = LV_EFFECT_NONE;
    cc.direction = direction;
    return cc;
}

static lv_err cross(const lv_mode_cross_check *cc, lv_diag *diag) {
    return g_fx.mode->cross_check(g_fx.mode->ctx, cc, diag);
}

static void expect_launder(const char *tag, const lv_mode_cross_check *cc, const char *detail) {
    lv_diag diag;
    lv_err err;
    memset(&diag, 0, sizeof(diag));
    err = cross(cc, &diag);
    m4_check(&g_ctx, tag,
             err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_MODE_VIOLATION
             && diag.detail != NULL && strcmp(diag.detail, detail) == 0,
             "err=%s reason=%s detail=%s want=%s", lvmps_err_name(err),
             lvmps_reason_name(diag.reason), m4_diag_detail(&diag), detail);
}

int main(void) {
    lv_diag diag;
    lv_cell_id root, c, c2, u, u2;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[1] = {m4_allow(LV_EFFECT_NONE, TT_A, 0u)};
    lv_allow_entry view[1] = {m4_allow(LV_EFFECT_NONE, TT_A, 0u)};
    lv_auth_grant g;
    lv_binding_record out, kreq;
    lv_auth_local_binding b;
    lv_allow_binding vb;
    lv_handle tR, tU, tR2;
    lv_mode_cross_check cc;
    lv_mode_stats st0, st1;
    m4_grant_spec gs;
    m4_mode_grant_spec ms;
    lv_gate_request req;
    m4_target_obs obs;
    lv_finish_report rep;
    lv_err err;
    uint32_t c0;

    m4_init(&g_ctx, "M4-P09", "real-abi");
    memset(&diag, 0, sizeof(diag));
    err = m4_fx_start(&g_fx, NULL, &diag);
    m4_check(&g_ctx, "boot_resolve_ops", err == LV_OK && g_fx.model && g_fx.mode,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || g_fx.mode == NULL) return m4_finish(&g_ctx);
    err = m4_fx_setup_gate_type(&g_fx, TT_A, &diag);
    m4_check(&g_ctx, "gate_type_checker_view_setup", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    memset(&st0, 0, sizeof(st0)); st0.struct_size = (uint32_t)sizeof(st0);
    (void)g_fx.mode->stats(g_fx.mode->ctx, &st0, &diag);

    /* Setup: restricted root R, children C/C2; unrestricted root U + child U2 via kernel path. */
    err = m4_fx_make_root(&g_fx, 1000u, 8u, &root, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &c, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &c2, &diag);
    if (err == LV_OK) {
        memset(&ms, 0, sizeof(ms));
        ms.key = m4_key_domain(M4_FX_REALM, 0u);
        ms.authority = LV_BINDING_AUTHORITY_KERNEL_PATH;
        ms.flags = LV_BINDING_FLAG_KERNEL_MATERIAL;
        ms.grantor_hash = M4_ISSUER_HASH;
        kreq = m4_rec_mode_grant(&ms);
        memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
        err = g_fx.mode->grant_issue(g_fx.mode->ctx, &kreq, &out, &diag);
        if (err == LV_OK) {
            err = m4_fx_make_unrestricted(&g_fx, (lv_cell_id){0,0,0}, 1000u, 8u,
                                          &kreq.key, out.record_generation, &u, &diag);
        }
        if (err == LV_OK) {
            err = m4_fx_make_unrestricted(&g_fx, u, 100u, 4u, &kreq.key,
                                          out.record_generation, &u2, &diag);
        }
    }
    m4_check(&g_ctx, "setup_restricted_and_unrestricted_cells", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);
    {
        lv_cell_info ci;
        memset(&ci, 0, sizeof(ci));
        err = lvmps_cell_core_get(g_fx.cells, &u, &ci);
        m4_check(&g_ctx, "unrestricted_root_mode_tag", err == LV_OK && ci.mode == LV_MODE_UNRESTRICTED,
                 "err=%s mode=%u", lvmps_err_name(err), ci.mode);
        memset(&ci, 0, sizeof(ci));
        err = lvmps_cell_core_get(g_fx.cells, &u2, &ci);
        m4_check(&g_ctx, "unrestricted_child_mode_tag", err == LV_OK && ci.mode == LV_MODE_UNRESTRICTED,
                 "err=%s mode=%u", lvmps_err_name(err), ci.mode);
    }

    err = m4_fx_issue_target(&g_fx, root, TT_A, LV_MODE_RESTRICTED, &tR, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_A, LV_MODE_RESTRICTED, &tR2, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, u, TT_A, LV_MODE_UNRESTRICTED, &tU, &diag);
    m4_check(&g_ctx, "targets_issued", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));

    /* ---- A. cross_check matrix ---- */
    /* same-mode restricted */
    cc = cc_base(c, LV_MODE_RESTRICTED, LV_MODE_RESTRICTED, tR, LV_MODE_RESTRICTED, LV_MODE_CROSS_SAME);
    memset(&diag, 0, sizeof(diag));
    err = cross(&cc, &diag);
    m4_check(&g_ctx, "cross_same_mode_restricted_ok", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    /* unrestricted -> restricted boundary call allowed */
    cc = cc_base(u, LV_MODE_UNRESTRICTED, LV_MODE_RESTRICTED, tR, LV_MODE_RESTRICTED,
                 LV_MODE_CROSS_UNRESTRICTED_TO_RESTRICTED);
    memset(&diag, 0, sizeof(diag));
    err = cross(&cc, &diag);
    m4_check(&g_ctx, "cross_unrestricted_to_restricted_boundary_ok", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    /* requested != target_mode -> launder */
    cc = cc_base(c, LV_MODE_RESTRICTED, LV_MODE_UNRESTRICTED, tR, LV_MODE_RESTRICTED, LV_MODE_CROSS_SAME);
    expect_launder("cross_requested_mode_mismatch_launder", &cc, "mode.launder");
    /* target handle tag differs from authoritative target_mode -> tag_mismatch */
    cc = cc_base(u, LV_MODE_UNRESTRICTED, LV_MODE_UNRESTRICTED, tR, LV_MODE_UNRESTRICTED, LV_MODE_CROSS_SAME);
    expect_launder("cross_handle_tag_forgery_tag_mismatch", &cc, "mode.tag_mismatch");
    /* restricted actor using unrestricted target -> cross_denied */
    cc = cc_base(c, LV_MODE_RESTRICTED, LV_MODE_UNRESTRICTED, tU, LV_MODE_UNRESTRICTED,
                 LV_MODE_CROSS_RESTRICTED_TO_UNRESTRICTED);
    expect_launder("cross_restricted_actor_to_unrestricted_denied", &cc, "mode.cross_denied");
    /* capability transfer of unrestricted capability into restricted destination -> capability_launder */
    cc = cc_base(u, LV_MODE_UNRESTRICTED, LV_MODE_UNRESTRICTED, tU, LV_MODE_UNRESTRICTED,
                 LV_MODE_CROSS_CAPABILITY_TRANSFER);
    cc.effect_kind = LV_EFFECT_STATE;
    cc.destination = c;
    cc.destination_mode = LV_MODE_RESTRICTED;
    expect_launder("cross_capability_transfer_into_restricted_launder", &cc, "mode.capability_launder");
    /* capability transfer into unrestricted destination allowed as boundary check */
    cc = cc_base(u, LV_MODE_UNRESTRICTED, LV_MODE_UNRESTRICTED, tU, LV_MODE_UNRESTRICTED,
                 LV_MODE_CROSS_CAPABILITY_TRANSFER);
    cc.destination = u2;
    cc.destination_mode = LV_MODE_UNRESTRICTED;
    memset(&diag, 0, sizeof(diag));
    err = cross(&cc, &diag);
    m4_check(&g_ctx, "cross_capability_transfer_into_unrestricted_ok", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    /* inconsistent direction -> launder */
    cc = cc_base(c, LV_MODE_RESTRICTED, LV_MODE_RESTRICTED, tR, LV_MODE_RESTRICTED,
                 LV_MODE_CROSS_RESTRICTED_TO_UNRESTRICTED);
    expect_launder("cross_inconsistent_direction_launder", &cc, "mode.launder");
    /* LVMPS_MODE_ANY is a lookup sentinel only, never a grant */
    cc = cc_base(c, LV_MODE_RESTRICTED, LVMPS_MODE_ANY, tR, LV_MODE_RESTRICTED, LV_MODE_CROSS_SAME);
    {
        lv_diag d2;
        memset(&d2, 0, sizeof(d2));
        err = cross(&cc, &d2);
        m4_check(&g_ctx, "cross_mode_any_not_granted", err != LV_OK,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(d2.reason), m4_diag_detail(&d2));
    }

    /* ---- B. gate mode enforcement: restricted actor cannot use unrestricted target ---- */
    err = m4_fx_bind_default_auth_domain(&g_fx, root, &out, &diag);
    if (err == LV_OK) err = m4_fx_install_p(&g_fx, cp, 1u, 0u, &p, &diag);
    if (err == LV_OK) err = m4_fx_install_allow_view(&g_fx, c, view, 1u, &vb, &diag);
    if (err == LV_OK) {
        memset(&gs, 0, sizeof(gs));
        gs.subject = c; gs.instance = c; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cp; gs.ct_count = 1u;
        lv_auth_grant in = m4_grant_build(&gs);
        memset(&g, 0, sizeof(g)); g.struct_size = (uint32_t)sizeof(g);
        err = g_fx.model->grant_issue(g_fx.model->ctx, &in, &g, &diag);
    }
    if (err == LV_OK) err = m4_fx_task_bind(&g_fx, c, c, g.grant_id, g.auth_version, p.snapshot_version,
                                            1u, 1u, LV_MODE_RESTRICTED, &b, &diag);
    if (err == LV_OK) {
        lv_gate_versions gv;
        memset(&gv, 0, sizeof(gv));
        gv.view_epoch = vb.view_epoch; gv.service_gen = 1u;
        gv.binding_gen = b.binding_gen; gv.task_gen = b.task_gen;
        gv.type_version = 1u; gv.auth_version = b.auth_version;
        gv.constraint_version = vb.constraint_version;
        err = m4_fx_set_versions(&g_fx, c, &gv, &diag);
    }
    m4_check(&g_ctx, "gate_setup_for_restricted_c", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    /* control: restricted target through gate admits once */
    if (err == LV_OK) {
        c0 = faults();
        memset(&obs, 0, sizeof(obs));
        err = m4_fx_request(&g_fx, c, tR, TT_A, LV_MODE_RESTRICTED, LV_EFFECT_NONE, 1u, &req, &diag);
        if (err == LV_OK) err = m4_fx_invoke(&g_fx, &req, &obs, &rep, &diag);
        m4_check(&g_ctx, "gate_restricted_actor_restricted_target_admits_once",
                 err == LV_OK && obs.calls == 1 && faults() == c0,
                 "err=%s calls=%d detail=%s", lvmps_err_name(err), obs.calls, m4_diag_detail(&diag));
    }
    /* restricted actor with unrestricted target -> mode check fails closed, zero callback/reserve */
    if (err == LV_OK) {
        lv_gate_stats gs0, gs1;
        memset(&gs0, 0, sizeof(gs0)); memset(&gs1, 0, sizeof(gs1));
        (void)lvmps_gate_stats(g_fx.gate, &gs0);
        c0 = faults();
        memset(&obs, 0, sizeof(obs));
        err = m4_fx_request(&g_fx, c, tU, TT_A, LV_MODE_UNRESTRICTED, LV_EFFECT_NONE, 1u, &req, &diag);
        if (err == LV_OK) err = m4_fx_invoke(&g_fx, &req, &obs, &rep, &diag);
        (void)lvmps_gate_stats(g_fx.gate, &gs1);
        m4_check(&g_ctx, "gate_restricted_actor_unrestricted_target_denied",
                 err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_MODE_VIOLATION
                 && obs.calls == 0 && faults() == c0 + 1u
                 && gs1.admitted == gs0.admitted && gs1.reserved_units == gs0.reserved_units,
                 "err=%s reason=%s calls=%d admitted=%llu->%llu faults=%u->%u detail=%s",
                 lvmps_err_name(err), lvmps_reason_name(diag.reason), obs.calls,
                 (unsigned long long)gs0.admitted, (unsigned long long)gs1.admitted, c0, faults(),
                 m4_diag_detail(&diag));
    }
    /* handle tag mismatch at gate: request restricted against unrestricted target (request.mode != target.mode) */
    if (err == LV_OK) {
        c0 = faults();
        memset(&obs, 0, sizeof(obs));
        err = m4_fx_request(&g_fx, c, tU, TT_A, LV_MODE_RESTRICTED, LV_EFFECT_NONE, 1u, &req, &diag);
        if (err == LV_OK) err = m4_fx_invoke(&g_fx, &req, &obs, &rep, &diag);
        m4_check(&g_ctx, "gate_request_mode_tag_mismatch_denied",
                 err != LV_OK && obs.calls == 0 && faults() == c0 + 1u,
                 "err=%s reason=%s calls=%d faults=%u->%u detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), obs.calls, c0, faults(), m4_diag_detail(&diag));
    }

    /* ---- C. mode != trust: unrestricted actor still needs authorization ---- */
    {
        uint32_t f0 = faults();
        uint32_t f1 = 0;
        /* Unrestricted actors are exempt from the compiled allow-set coverage
         * (only). No allow view can be installed for them; set a gate tuple
         * with constraint_version=0 and auth_version=0 so the CHECK hook is
         * exempt and the missing AUTH binding is the failure cause. */
        {
            lv_gate_versions gvU;
            memset(&gvU, 0, sizeof(gvU));
            gvU.view_epoch = 1u; gvU.service_gen = 1u;
            gvU.binding_gen = 1u; gvU.task_gen = 1u; gvU.type_version = 1u;
            gvU.auth_version = 0u; gvU.constraint_version = 0u;
            err = m4_fx_set_versions(&g_fx, u, &gvU, &diag);
        }
        memset(&obs, 0, sizeof(obs));
        if (err == LV_OK) err = m4_fx_request(&g_fx, u, tU, TT_A, LV_MODE_UNRESTRICTED, LV_EFFECT_NONE, 1u, &req, &diag);
        if (err == LV_OK) err = m4_fx_invoke(&g_fx, &req, &obs, &rep, &diag);
        f1 = faults();
        m4_check(&g_ctx, "unrestricted_actor_without_authorization_fail_closed",
                 err == LV_E_UNJUDGED && diag.reason == LV_REASON_AUTH_MISSING
                 && obs.calls == 0 && f1 > f0,
                 "err=%s reason=%s calls=%d faults=%u->%u detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), obs.calls, f0, f1, m4_diag_detail(&diag));
        /* unrestricted actor model decide without B: fail closed (mode grants no rights). */
        {
            m4_query_spec qs;
            lv_auth_result res;
            memset(&qs, 0, sizeof(qs));
            qs.subject = u; qs.target_owner = u; qs.target = tU; qs.effect_kind = LV_EFFECT_NONE;
            qs.target_type = TT_A; qs.mode = LV_MODE_UNRESTRICTED; qs.units = 1u;
            qs.binding_gen = 1u; qs.task_gen = 1u; qs.view_epoch = 1u; qs.policy_version = 1u;
            memset(&res, 0, sizeof(res));
            err = m4_model_decide(&g_fx, &qs, &res, &diag);
            m4_check(&g_ctx, "unrestricted_actor_model_decide_without_B_not_legal",
                     res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                     "err=%s verdict=%s action=%u reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_tri_name(res.verdict), res.action, lvmps_reason_name(res.reason),
                     m4_diag_detail(&diag));
        }
    }

    /* stats: cross/capability-launder denials counted */
    {
        memset(&st1, 0, sizeof(st1)); st1.struct_size = (uint32_t)sizeof(st1);
        err = g_fx.mode->stats(g_fx.mode->ctx, &st1, &diag);
        m4_check(&g_ctx, "mode_stats_cross_and_launder_denied_counted",
                 err == LV_OK && st1.cross_denied > st0.cross_denied
                 && st1.capability_launder_denied > st0.capability_launder_denied,
                 "err=%s cross=%llu->%llu launder=%llu->%llu", lvmps_err_name(err),
                 (unsigned long long)st0.cross_denied, (unsigned long long)st1.cross_denied,
                 (unsigned long long)st0.capability_launder_denied,
                 (unsigned long long)st1.capability_launder_denied);
    }

    return m4_finish(&g_ctx);
}

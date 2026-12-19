/* M4-P11 生命周期与独立授权连续性 (EU8; MPS-46/33/40).
 *
 * Independent public-ABI probe. Oracle: O9, D13 9.5/6.1/6.6/19.2, T5 MPS-46/33,
 * frozen kernel/auth.h + kernel/modes.h + kernel/binding.h. M3 full lifecycle
 * orchestration and M6b crash recovery are outside M4; this probe verifies the
 * auth/mode consumption semantics and public-ABI observable combinations.
 */
#include "m4_helpers.h"

#include <stdio.h>
#include <string.h>

#define TT_A 0x3601u
#define TT_B 0x3602u
#define TT_X 0x3609u

static m4_fixture g_fx;
static m4_ctx g_ctx;

static lv_err issue_grant(const m4_grant_spec *gs, lv_auth_grant *out, lv_diag *diag) {
    lv_auth_grant in = m4_grant_build(gs);
    lv_auth_grant res;
    memset(&res, 0, sizeof(res));
    res.struct_size = (uint32_t)sizeof(res);
    lv_err err = g_fx.model->grant_issue(g_fx.model->ctx, &in, &res, diag);
    if (err == LV_OK && out != NULL) *out = res;
    return err;
}

static lv_binding_lifecycle_event make_event(uint32_t kind, uint32_t flags,
                                             lv_cell_id cell, lv_cell_id parent,
                                             lv_cell_id old_owner, lv_cell_id new_owner) {
    lv_binding_lifecycle_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.struct_size = (uint32_t)sizeof(ev);
    ev.kind = kind;
    ev.flags = flags;
    ev.reason = LV_REASON_NONE;
    ev.cell = cell;
    ev.parent = parent;
    ev.old_owner = old_owner;
    ev.new_owner = new_owner;
    ev.lifecycle_owner = new_owner;
    ev.generation = cell.generation;
    ev.new_generation = cell.generation;
    return ev;
}

static lv_err auth_notify(const lv_binding_lifecycle_event *ev, lv_diag *diag) {
    return g_fx.model->notify_lifecycle(g_fx.model->ctx, ev, diag);
}

static lv_err mode_notify(const lv_binding_lifecycle_event *ev, lv_diag *diag) {
    return g_fx.mode->notify_lifecycle(g_fx.mode->ctx, ev, diag);
}

static lv_err decide_for(lv_cell_id subject, lv_cell_id owner, lv_handle target,
                         uint32_t tt, uint32_t bgen, uint32_t tgen, uint64_t pv,
                         lv_auth_result *res, lv_diag *diag) {
    m4_query_spec qs;
    memset(&qs, 0, sizeof(qs));
    qs.subject = subject; qs.target_owner = owner; qs.target = target;
    qs.effect_kind = LV_EFFECT_NONE; qs.target_type = tt; qs.mode = LV_MODE_RESTRICTED;
    qs.units = 1u; qs.binding_gen = bgen; qs.task_gen = tgen;
    qs.view_epoch = 1u; qs.policy_version = pv;
    memset(res, 0, sizeof(*res));
    return m4_model_decide(&g_fx, &qs, res, diag);
}

int main(void) {
    lv_diag diag;
    lv_cell_id root, c, c2, c3, rb, rc, r3, r5, c5, u, u3, target_owner;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[3];
    lv_auth_grant gpar, gpar2, gdel, gind, gind2, gind3, gind5;
    lv_binding_record auth_dom, kreq, out;
    lv_auth_local_binding b, b2, b3, b5;
    lv_handle tA, tB, tX;
    lv_auth_result res;
    lv_binding_lifecycle_event ev;
    lv_mode_check_result mc;
    m4_mode_grant_spec ms;
    lv_err err;

    m4_init(&g_ctx, "M4-P11", "real-abi");
    memset(&diag, 0, sizeof(diag));
    err = m4_fx_start(&g_fx, NULL, &diag);
    m4_check(&g_ctx, "boot_resolve_ops", err == LV_OK && g_fx.model && g_fx.mode,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || g_fx.model == NULL) return m4_finish(&g_ctx);

    err = m4_fx_make_root(&g_fx, 1000u, 8u, &root, &diag);
    if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&g_fx, root, &auth_dom, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &c, &diag);
    if (err == LV_OK) err = m4_fx_make_root(&g_fx, 1000u, 8u, &rb, &diag);
    if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&g_fx, rb, &auth_dom, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, rb, 100u, 4u, &c2, &diag);
    if (err == LV_OK) err = m4_fx_make_root(&g_fx, 1000u, 8u, &rc, &diag);
    if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&g_fx, rc, &auth_dom, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, rc, 100u, 4u, &c3, &diag);
    if (err == LV_OK) err = m4_fx_make_root(&g_fx, 1000u, 8u, &r3, &diag);
    if (err == LV_OK) err = m4_fx_make_root(&g_fx, 1000u, 8u, &r5, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, r5, 100u, 4u, &c5, &diag);
    if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&g_fx, r5, &auth_dom, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_A, LV_MODE_RESTRICTED, &tA, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_B, LV_MODE_RESTRICTED, &tB, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_X, LV_MODE_RESTRICTED, &tX, &diag);
    m4_check(&g_ctx, "setup_cells_targets_domain_bindings", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);
    (void)target_owner;

    cp[0] = m4_allow(LV_EFFECT_NONE, TT_A, 0u);
    cp[1] = m4_allow(LV_EFFECT_NONE, TT_B, 0u);
    cp[2] = m4_allow(LV_EFFECT_NONE, TT_X, 0u);
    err = m4_fx_install_p(&g_fx, cp, 3u, 0u, &p, &diag);
    m4_check(&g_ctx, "P_installed", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));

    /* ---- A. STOP: parent/child rights blocked; independent grant account retained ---- */
    {
        m4_grant_spec gs;
        /* parent delegable grant over TT_A (subject=root) */
        memset(&gs, 0, sizeof(gs));
        gs.subject = root; gs.instance = c; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
        gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE; gs.ct = &cp[0]; gs.ct_count = 1u;
        err = issue_grant(&gs, &gpar, &diag);
        m4_check(&g_ctx, "parent_grant_issued", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        /* delegated child T for c over TT_A */
        memset(&gs, 0, sizeof(gs));
        gs.subject = c; gs.instance = c; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
        gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.parent_ref = gpar.grant_id; gs.parent_ver = gpar.auth_version;
        gs.ct = &cp[0]; gs.ct_count = 1u;
        err = issue_grant(&gs, &gdel, &diag);
        m4_check(&g_ctx, "delegated_grant_issued", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        /* independent T over TT_B */
        memset(&gs, 0, sizeof(gs));
        gs.subject = c; gs.instance = c; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = &cp[1]; gs.ct_count = 1u;
        err = issue_grant(&gs, &gind, &diag);
        m4_check(&g_ctx, "independent_grant_issued", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        err = m4_fx_task_bind(&g_fx, c, c, gind.grant_id, gind.auth_version, p.snapshot_version,
                              1u, 1u, LV_MODE_RESTRICTED, &b, &diag);
        m4_check(&g_ctx, "B_bound_for_stop_case", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        /* parent cannot borrow/bind the child's independent grant (before stop) */
        {
            lv_auth_local_binding bx;
            err = m4_fx_task_bind(&g_fx, root, c, gind.grant_id, gind.auth_version, p.snapshot_version,
                                  1u, 1u, LV_MODE_RESTRICTED, &bx, &diag);
            m4_check(&g_ctx, "parent_cannot_bind_child_independent_grant",
                     err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OWNER_MISMATCH,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        }
        err = decide_for(c, root, tA, TT_A, 1u, 1u, b.policy_version, &res, &diag);
        m4_check(&g_ctx, "before_stop_TT_A_allowed", err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s", lvmps_err_name(err), lvmps_tri_name(res.verdict));
        err = decide_for(c, root, tB, TT_B, 1u, 1u, b.policy_version, &res, &diag);
        m4_check(&g_ctx, "before_stop_TT_B_independent_allowed",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL, "err=%s verdict=%s",
                 lvmps_err_name(err), lvmps_tri_name(res.verdict));

        /* parent stop event for root (subtree) */
        ev = make_event(LV_BINDING_LIFECYCLE_STOP_REQUESTED, LV_BINDING_LIFECYCLE_FLAG_PARENT_STOP,
                        root, (lv_cell_id){0,0,0}, root, root);
        err = auth_notify(&ev, &diag);
        m4_check(&g_ctx, "auth_notify_parent_stop_ok", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        /* same event again: idempotent */
        {
            lv_err e2 = auth_notify(&ev, &diag);
            m4_check(&g_ctx, "auth_notify_stop_idempotent", e2 == LV_OK,
                     "err=%s detail=%s", lvmps_err_name(e2), m4_diag_detail(&diag));
        }
        /* child c must fail closed for both delegated and independent rights */
        err = decide_for(c, root, tB, TT_B, 1u, 1u, b.policy_version, &res, &diag);
        m4_check(&g_ctx, "after_parent_stop_child_independent_rights_blocked",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s action=%u reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), res.action, lvmps_reason_name(res.reason),
                 m4_diag_detail(&diag));
        /* independent grant account retained: grant_get still returns it; list includes it */
        {
            lv_auth_grant got;
            lv_auth_grant list[16];
            size_t cnt = 0;
            memset(&got, 0, sizeof(got)); got.struct_size = (uint32_t)sizeof(got);
            err = g_fx.model->grant_get(g_fx.model->ctx, gind.grant_id, gind.auth_version, &got, &diag);
            /* After STOP the grant is unusable (stale) while the record/account
             * is retained; both "still readable" and "stale existing record" are
             * acceptable; grant_unknown would mean the account was erased. */
            m4_check(&g_ctx, "stop_retains_independent_grant_account",
                     (err == LV_OK && got.grant_id == gind.grant_id)
                     || (err == LV_E_CONSTRAINT_CHANGED && diag.detail != NULL
                         && strcmp(diag.detail, "auth.grant_stale") == 0),
                     "err=%s id=%llu detail=%s", lvmps_err_name(err),
                     (unsigned long long)got.grant_id, m4_diag_detail(&diag));
            memset(list, 0, sizeof(list));
            for (size_t i = 0; i < 16u; i++) list[i].struct_size = (uint32_t)sizeof(list[i]);
            err = g_fx.model->grant_list(g_fx.model->ctx, &c, list, 16u, &cnt, &diag);
            int found = 0;
            for (size_t i = 0; i < cnt && i < 16u; i++) if (list[i].grant_id == gind.grant_id) found = 1;
            m4_check(&g_ctx, "stop_grant_list_retains_independent_entry",
                     err == LV_OK && found, "err=%s count=%zu found=%d", lvmps_err_name(err), cnt, found);
        }
    }
    /* DESTROYED on a fresh cell (not previously STOPped): B/L dropped, independent
     * grant account retained and still readable (grant_get -> LV_OK). */
    {
        lv_cell_id rd, cd;
        lv_auth_grant gd;
        lv_auth_local_binding bd, gotb;
        m4_grant_spec gs;
        err = m4_fx_make_root(&g_fx, 1000u, 8u, &rd, &diag);
        if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&g_fx, rd, &auth_dom, &diag);
        if (err == LV_OK) err = m4_fx_make_cell(&g_fx, rd, 100u, 4u, &cd, &diag);
        m4_check(&g_ctx, "destroyed_case_setup", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        if (err == LV_OK) {
            memset(&gs, 0, sizeof(gs));
            gs.subject = cd; gs.instance = cd; gs.resource_owner = rd;
            gs.issuer_cell = rd; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
            gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
            gs.ct = &cp[1]; gs.ct_count = 1u;
            err = issue_grant(&gs, &gd, &diag);
        }
        if (err == LV_OK) {
            err = m4_fx_task_bind(&g_fx, cd, cd, gd.grant_id, gd.auth_version, p.snapshot_version,
                                  1u, 1u, LV_MODE_RESTRICTED, &bd, &diag);
        }
        if (err == LV_OK) err = decide_for(cd, rd, tB, TT_B, 1u, 1u, bd.policy_version, &res, &diag);
        m4_check(&g_ctx, "before_destroyed_cd_allowed", err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), m4_diag_detail(&diag));
        ev = make_event(LV_BINDING_LIFECYCLE_DESTROYED, LV_BINDING_LIFECYCLE_FLAG_TERMINAL,
                        cd, rd, rd, rd);
        err = auth_notify(&ev, &diag);
        m4_check(&g_ctx, "auth_notify_destroyed_ok", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        memset(&gotb, 0, sizeof(gotb)); gotb.struct_size = (uint32_t)sizeof(gotb);
        err = g_fx.model->task_get_binding(g_fx.model->ctx, &cd, &gotb, &diag);
        m4_check(&g_ctx, "destroyed_drops_local_binding",
                 err != LV_OK, "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        {
            lv_auth_grant got;
            memset(&got, 0, sizeof(got)); got.struct_size = (uint32_t)sizeof(got);
            err = g_fx.model->grant_get(g_fx.model->ctx, gd.grant_id, gd.auth_version, &got, &diag);
            m4_check(&g_ctx, "destroyed_retains_independent_grant_account",
                     err == LV_OK && got.grant_id == gd.grant_id,
                     "err=%s id=%llu detail=%s", lvmps_err_name(err),
                     (unsigned long long)got.grant_id, m4_diag_detail(&diag));
        }
        err = decide_for(cd, rd, tB, TT_B, 1u, 1u, bd.policy_version, &res, &diag);
        m4_check(&g_ctx, "destroyed_child_cannot_decide",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason),
                 m4_diag_detail(&diag));
    }

    /* ---- B. SAME_GENERATION owner transfer: independent survives, delegation does not ---- */
    {
        m4_grant_spec gs;
        /* delegable parent grant on rb, then delegated T2 over TT_A only */
        memset(&gs, 0, sizeof(gs));
        gs.subject = rb; gs.instance = c2; gs.resource_owner = rb;
        gs.issuer_cell = rb; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
        gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE; gs.ct = &cp[0]; gs.ct_count = 1u;
        err = issue_grant(&gs, &gpar2, &diag);
        m4_check(&g_ctx, "rb_parent_delegable_grant_issued", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        memset(&gs, 0, sizeof(gs));
        gs.subject = c2; gs.instance = c2; gs.resource_owner = rb;
        gs.issuer_cell = rb; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
        gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.parent_ref = gpar2.grant_id; gs.parent_ver = gpar2.auth_version;
        gs.ct = &cp[0]; gs.ct_count = 1u;
        err = issue_grant(&gs, &gdel, &diag);
        m4_check(&g_ctx, "c2_delegated_grant_over_TT_A_issued", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        /* independent T2 over TT_B only */
        memset(&gs, 0, sizeof(gs));
        gs.subject = c2; gs.instance = c2; gs.resource_owner = rb;
        gs.issuer_cell = rb; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = &cp[1]; gs.ct_count = 1u;
        err = issue_grant(&gs, &gind2, &diag);
        m4_check(&g_ctx, "c2_independent_grant_over_TT_B_issued", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        err = m4_fx_task_bind(&g_fx, c2, c2, gind2.grant_id, gind2.auth_version, p.snapshot_version,
                              1u, 1u, LV_MODE_RESTRICTED, &b2, &diag);
        m4_check(&g_ctx, "c2_B_bound", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        err = decide_for(c2, rb, tA, TT_A, 1u, 1u, b2.policy_version, &res, &diag);
        m4_check(&g_ctx, "before_transfer_c2_TT_A_delegated_allowed",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL, "err=%s verdict=%s",
                 lvmps_err_name(err), lvmps_tri_name(res.verdict));
        err = decide_for(c2, rb, tB, TT_B, 1u, 1u, b2.policy_version, &res, &diag);
        m4_check(&g_ctx, "before_transfer_c2_TT_B_independent_allowed",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL, "err=%s verdict=%s",
                 lvmps_err_name(err), lvmps_tri_name(res.verdict));

        ev = make_event(LV_BINDING_LIFECYCLE_OWNER_TRANSFERRED, LV_BINDING_LIFECYCLE_FLAG_SAME_GENERATION,
                        c2, rb, rb, r3);
        err = auth_notify(&ev, &diag);
        m4_check(&g_ctx, "auth_notify_same_generation_transfer_ok", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        err = decide_for(c2, rb, tB, TT_B, 1u, 1u, b2.policy_version, &res, &diag);
        m4_check(&g_ctx, "after_same_gen_transfer_independent_TT_B_still_allowed",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        err = decide_for(c2, rb, tA, TT_A, 1u, 1u, b2.policy_version, &res, &diag);
        m4_check(&g_ctx, "after_same_gen_transfer_delegated_TT_A_not_carried",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* new parent must re-delegate: reissue delegated grant from new parent r3? R3 is root; issue new
         * delegation from r3 to c2 (r3 is root ancestor? c2's root is root, r3 is not ancestor of c2).
         * Instead reissue independent/delegated semantics are covered by new-generation case below. */
    }

    /* ---- C. NEW_GENERATION/REAUTH: old T/B stale; reissue required ---- */
    {
        m4_grant_spec gs;
        memset(&gs, 0, sizeof(gs));
        gs.subject = c3; gs.instance = c3; gs.resource_owner = rc;
        gs.issuer_cell = rc; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = &cp[1]; gs.ct_count = 1u;
        err = issue_grant(&gs, &gind3, &diag);
        m4_check(&g_ctx, "c3_independent_grant_issued", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        err = m4_fx_task_bind(&g_fx, c3, c3, gind3.grant_id, gind3.auth_version, p.snapshot_version,
                              1u, 1u, LV_MODE_RESTRICTED, &b3, &diag);
        m4_check(&g_ctx, "c3_B_bound", err == LV_OK, "err=%s", lvmps_err_name(err));
        err = decide_for(c3, rc, tB, TT_B, 1u, 1u, b3.policy_version, &res, &diag);
        m4_check(&g_ctx, "before_reauth_c3_TT_B_allowed", err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s", lvmps_err_name(err), lvmps_tri_name(res.verdict));
        ev = make_event(LV_BINDING_LIFECYCLE_REAUTH_REQUIRED,
                        LV_BINDING_LIFECYCLE_FLAG_NEW_GENERATION,
                        c3, rc, rc, rc);
        err = auth_notify(&ev, &diag);
        m4_check(&g_ctx, "auth_notify_reauth_new_generation_ok", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        err = decide_for(c3, root, tB, TT_B, 1u, 1u, b3.policy_version, &res, &diag);
        m4_check(&g_ctx, "after_new_generation_old_rights_not_carried",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s status=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason),
                 lvmps_err_name(res.status), m4_diag_detail(&diag));
        /* issuer must reissue: new grant + new B -> allowed (re-authorization works) */
        {
            lv_auth_grant gnew;
            lv_auth_local_binding bnew;
            memset(&gs, 0, sizeof(gs));
            gs.subject = c3; gs.instance = c3; gs.resource_owner = rc;
            gs.issuer_cell = rc; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
            gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
            gs.ct = &cp[1]; gs.ct_count = 1u;
            err = issue_grant(&gs, &gnew, &diag);
            if (err == LV_OK) {
                err = m4_fx_task_bind(&g_fx, c3, c3, gnew.grant_id, gnew.auth_version, p.snapshot_version,
                                      2u, 2u, LV_MODE_RESTRICTED, &bnew, &diag);
            }
            if (err == LV_OK) {
                err = decide_for(c3, rc, tB, TT_B, 2u, 2u, bnew.policy_version, &res, &diag);
            }
            m4_check(&g_ctx, "reissued_grant_and_B_restore_new_generation_access",
                     err == LV_OK && res.verdict == LV_TRI_LEGAL,
                     "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        }
    }

    /* ---- D. parent stop (r5 -> c5) via notify; unknown cell; mode side ---- */
    {
        m4_grant_spec gs;
        memset(&gs, 0, sizeof(gs));
        gs.subject = c5; gs.instance = c5; gs.resource_owner = r5;
        gs.issuer_cell = r5; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = &cp[1]; gs.ct_count = 1u;
        err = issue_grant(&gs, &gind5, &diag);
        if (err == LV_OK) {
            err = m4_fx_task_bind(&g_fx, c5, c5, gind5.grant_id, gind5.auth_version, p.snapshot_version,
                                  1u, 1u, LV_MODE_RESTRICTED, &b5, &diag);
        }
        m4_check(&g_ctx, "r5_c5_setup", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        if (err == LV_OK) {
            err = decide_for(c5, r5, tB, TT_B, 1u, 1u, b5.policy_version, &res, &diag);
            m4_check(&g_ctx, "before_r5_stop_c5_allowed", err == LV_OK && res.verdict == LV_TRI_LEGAL,
                     "err=%s verdict=%s", lvmps_err_name(err), lvmps_tri_name(res.verdict));
            ev = make_event(LV_BINDING_LIFECYCLE_STOP_REQUESTED, LV_BINDING_LIFECYCLE_FLAG_PARENT_STOP,
                            r5, (lv_cell_id){0,0,0}, r5, r5);
            err = auth_notify(&ev, &diag);
            m4_check(&g_ctx, "auth_notify_r5_stop_ok", err == LV_OK, "err=%s detail=%s",
                     lvmps_err_name(err), m4_diag_detail(&diag));
            err = decide_for(c5, r5, tB, TT_B, 1u, 1u, b5.policy_version, &res, &diag);
            m4_check(&g_ctx, "after_r5_stop_c5_rights_blocked",
                     res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                     "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        }
        /* unknown cell notify -> E_STALE_HANDLE (auth and mode) */
        {
            lv_cell_id fake = {M4_FX_REALM, UINT64_C(0xEEE1), 1u};
            ev = make_event(LV_BINDING_LIFECYCLE_STOP_REQUESTED, 0u, fake, (lv_cell_id){0,0,0}, fake, fake);
            err = auth_notify(&ev, &diag);
            m4_check(&g_ctx, "auth_notify_unknown_cell_rejected",
                     err == LV_E_STALE_HANDLE && diag.reason == LV_REASON_HANDLE_STALE,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            err = mode_notify(&ev, &diag);
            m4_check(&g_ctx, "mode_notify_unknown_cell_rejected",
                     err == LV_E_STALE_HANDLE && diag.reason == LV_REASON_HANDLE_STALE,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        }
    }

    /* ---- E. mode lifecycle: REAUTH invalidates old cell grant; STOP fails closed ---- */
    {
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
        m4_check(&g_ctx, "unrestricted_u_created_for_lifecycle", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        if (err == LV_OK) {
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            err = g_fx.mode->cell_mode(g_fx.mode->ctx, &u, &mc, &diag);
            m4_check(&g_ctx, "mode_before_reauth_active",
                     err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE
                     && mc.mode == LV_MODE_UNRESTRICTED,
                     "err=%s state=%u mode=%u detail=%s", lvmps_err_name(err), mc.state, mc.mode,
                     m4_diag_detail(&diag));
            ev = make_event(LV_BINDING_LIFECYCLE_REAUTH_REQUIRED,
                            LV_BINDING_LIFECYCLE_FLAG_NEW_GENERATION, u,
                            (lv_cell_id){0,0,0}, u, u);
            err = mode_notify(&ev, &diag);
            m4_check(&g_ctx, "mode_notify_reauth_ok", err == LV_OK, "err=%s detail=%s",
                     lvmps_err_name(err), m4_diag_detail(&diag));
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            err = g_fx.mode->cell_mode(g_fx.mode->ctx, &u, &mc, &diag);
            m4_check(&g_ctx, "mode_after_reauth_fails_closed", err != LV_OK,
                     "err=%s state=%u mode=%u detail=%s", lvmps_err_name(err), mc.state, mc.mode,
                     m4_diag_detail(&diag));
            /* Re-authorization: new root u3 via new explicit grant -> active */
            memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
            err = g_fx.mode->grant_issue(g_fx.mode->ctx, &kreq, &out, &diag);
            if (err == LV_OK) {
                err = m4_fx_make_unrestricted(&g_fx, (lv_cell_id){0,0,0}, 1000u, 8u,
                                              &kreq.key, out.record_generation, &u3, &diag);
            }
            m4_check(&g_ctx, "reauthorized_unrestricted_u3_created", err == LV_OK,
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            if (err == LV_OK) {
                memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
                err = g_fx.mode->cell_mode(g_fx.mode->ctx, &u3, &mc, &diag);
                m4_check(&g_ctx, "mode_u3_active_after_reauthorization",
                         err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE,
                         "err=%s state=%u detail=%s", lvmps_err_name(err), mc.state,
                         m4_diag_detail(&diag));
                ev = make_event(LV_BINDING_LIFECYCLE_STOP_REQUESTED, 0u, u3, (lv_cell_id){0,0,0}, u3, u3);
                err = mode_notify(&ev, &diag);
                m4_check(&g_ctx, "mode_notify_stop_u3_ok", err == LV_OK, "err=%s detail=%s",
                         lvmps_err_name(err), m4_diag_detail(&diag));
                memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
                err = g_fx.mode->cell_mode(g_fx.mode->ctx, &u3, &mc, &diag);
                m4_check(&g_ctx, "mode_after_stop_fails_closed", err != LV_OK,
                         "err=%s state=%u detail=%s", lvmps_err_name(err), mc.state,
                         m4_diag_detail(&diag));
            }
        }
    }

    return m4_finish(&g_ctx);
}
/* M4-P02 多来源委托/独立、父不可借用、独立可超父 (EU2; MPS-33/40/46).
 *
 * Independent public-ABI probe. Oracle: O2, D13 6.1/19.2, T5 MPS-33/40, frozen
 * kernel/auth.h. No implementation expected table is used.
 */
#include "m4_helpers.h"

#include <stdio.h>
#include <string.h>

#define TT_A 0x3101u
#define TT_B 0x3102u
#define TT_X 0x3109u

static m4_fixture g_fx;
static m4_ctx g_ctx;

static lv_err p_issue(const m4_grant_spec *gs, lv_auth_grant *out, lv_diag *diag) {
    lv_auth_grant in = m4_grant_build(gs);
    lv_auth_grant res;
    memset(&res, 0, sizeof(res));
    res.struct_size = (uint32_t)sizeof(res);
    lv_err err = g_fx.model->grant_issue(g_fx.model->ctx, &in, &res, diag);
    if (err == LV_OK && out != NULL) *out = res;
    return err;
}

static lv_binding_revoke_spec revoke_spec(lv_cell_id cell, uint64_t hash, uint32_t authority) {
    lv_binding_revoke_spec s;
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.flags = 0u;
    s.revoker_cell = cell;
    s.revoker_id_hash = hash;
    s.authority = authority;
    s.reason = LV_REASON_AUTH_DENIED;
    return s;
}

int main(void) {
    lv_diag diag;
    lv_cell_id root, root2, c, sib, target_owner;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[3];
    lv_auth_grant gpar, gdel, gind, gind2, gsib, gdeny;
    lv_binding_record auth_dom;
    lv_auth_local_binding b, b2;
    lv_handle tA, tB, tX;
    m4_query_spec qs;
    lv_auth_result res;
    lv_err err;
    size_t count = 0;
    int ok;

    m4_init(&g_ctx, "M4-P02", "real-abi");
    memset(&diag, 0, sizeof(diag));
    err = m4_fx_start(&g_fx, NULL, &diag);
    m4_check(&g_ctx, "boot_resolve_ops", err == LV_OK && g_fx.model && g_fx.mode,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || g_fx.model == NULL) return m4_finish(&g_ctx);

    err = m4_fx_make_root(&g_fx, 1000u, 8u, &root, &diag);
    if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&g_fx, root, &auth_dom, &diag);
    if (err == LV_OK) err = m4_fx_make_root(&g_fx, 1000u, 8u, &root2, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &c, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &sib, &diag);
    m4_check(&g_ctx, "setup_root_root2_c_sibling", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);
    (void)target_owner;

    cp[0] = m4_allow(LV_EFFECT_STATE, TT_A, 0u);
    cp[1] = m4_allow(LV_EFFECT_STATE, TT_B, 0u);
    cp[2] = m4_allow(LV_EFFECT_STATE, TT_X, 0u);
    err = m4_fx_install_p(&g_fx, cp, 3u, 0u, &p, &diag);
    m4_check(&g_ctx, "P_installed", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));

    /* Parent grant (subject=root, delegable) over TT_A only. */
    {
        m4_grant_spec gs;
        lv_allow_entry pct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 10u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = root; gs.instance = c; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
        gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
        gs.ct = pct; gs.ct_count = 1u;
        err = p_issue(&gs, &gpar, &diag);
        m4_check(&g_ctx, "parent_delegable_grant_issued", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    }
    /* Delegated child T (delegation scope TT_A). */
    {
        m4_grant_spec gs;
        lv_allow_entry cct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 5u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = c; gs.instance = c; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
        gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.parent_ref = gpar.grant_id; gs.parent_ver = gpar.auth_version;
        gs.ct = cct; gs.ct_count = 1u;
        err = p_issue(&gs, &gdel, &diag);
        m4_check(&g_ctx, "delegated_child_grant_issued",
                 err == LV_OK && gdel.source_kind == LV_AUTH_SOURCE_DELEGATED,
                 "err=%s src=%u detail=%s", lvmps_err_name(err), gdel.source_kind, m4_diag_detail(&diag));
    }
    /* Independent grant from resource owner root: TT_A + TT_B (exceeds parent scope TT_A). */
    {
        m4_grant_spec gs;
        lv_allow_entry ict[2] = {m4_allow(LV_EFFECT_STATE, TT_A, 0u), m4_allow(LV_EFFECT_STATE, TT_B, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = c; gs.instance = c; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = ict; gs.ct_count = 2u;
        err = p_issue(&gs, &gind, &diag);
        m4_check(&g_ctx, "independent_grant_exceeds_parent_scope",
                 err == LV_OK && gind.source_kind == LV_AUTH_SOURCE_INDEPENDENT,
                 "err=%s src=%u id=%llu detail=%s", lvmps_err_name(err), gind.source_kind,
                 (unsigned long long)gind.grant_id, m4_diag_detail(&diag));
    }
    /* Second independent from another root (domain owner) over TT_X only. */
    {
        m4_grant_spec gs;
        lv_allow_entry ict[1] = {m4_allow(LV_EFFECT_STATE, TT_X, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = c; gs.instance = c; gs.resource_owner = root2;
        gs.issuer_cell = root2; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
        gs.issuer_hash = M4_OTHER_ISSUER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = ict; gs.ct_count = 1u;
        err = p_issue(&gs, &gind2, &diag);
        m4_check(&g_ctx, "second_independent_from_other_root",
                 err == LV_OK && gind2.source_kind == LV_AUTH_SOURCE_INDEPENDENT,
                 "err=%s src=%u detail=%s", lvmps_err_name(err), gind2.source_kind, m4_diag_detail(&diag));
    }
    /* Sibling grant (borrow target) over TT_X. */
    {
        m4_grant_spec gs;
        lv_allow_entry sct[1] = {m4_allow(LV_EFFECT_STATE, TT_X, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = sib; gs.instance = sib; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = sct; gs.ct_count = 1u;
        err = p_issue(&gs, &gsib, &diag);
        m4_check(&g_ctx, "sibling_grant_issued", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    }

    err = m4_fx_issue_target(&g_fx, root, TT_A, LV_MODE_RESTRICTED, &tA, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_B, LV_MODE_RESTRICTED, &tB, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_X, LV_MODE_RESTRICTED, &tX, &diag);
    m4_check(&g_ctx, "targets_issued", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* B bound to the independent grant. */
    err = m4_fx_task_bind(&g_fx, c, c, gind.grant_id, gind.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_RESTRICTED, &b, &diag);
    m4_check(&g_ctx, "B_bound_to_independent_grant", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));

    memset(&qs, 0, sizeof(qs));
    qs.subject = c; qs.target_owner = root; qs.target = tA; qs.effect_kind = LV_EFFECT_STATE;
    qs.target_type = TT_A; qs.mode = LV_MODE_RESTRICTED; qs.units = 5u;
    qs.binding_gen = 1u; qs.task_gen = 1u; qs.view_epoch = 1u; qs.policy_version = b.policy_version;

    /* 1. TT_A within both delegated (max 5) and independent: LEGAL. */
    err = m4_model_decide(&g_fx, &qs, &res, &diag);
    m4_check(&g_ctx, "multi_source_TT_A_allowed",
             err == LV_OK && res.verdict == LV_TRI_LEGAL && res.action == LV_AUTH_ALLOW,
             "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));

    /* explain: lists delegated and independent sources, both matched for TT_A. */
    {
        lv_auth_source_info srcs[16];
        lv_auth_result er;
        m4_query_facts qf;
        lv_auth_query q;
        int saw_del = 0, saw_ind = 0, saw_other_root = 0;
        memset(srcs, 0, sizeof(srcs));
        memset(&er, 0, sizeof(er));
        for (size_t i = 0; i < 16u; i++) srcs[i].struct_size = (uint32_t)sizeof(srcs[i]);
        err = m4_query_make_facts(&g_fx, &qs, &qf, &diag);
        if (err == LV_OK) err = m4_query_make(&g_fx, &qs, &qf, &q, &diag);
        count = 0;
        if (err == LV_OK) {
            err = g_fx.model->explain(g_fx.model->ctx, &q, srcs, 16u, &count, &er, &diag);
        }
        for (size_t i = 0; i < count && i < 16u; i++) {
            if (srcs[i].source_kind == LV_AUTH_SOURCE_DELEGATED && srcs[i].matched) saw_del = 1;
            if (srcs[i].source_kind == LV_AUTH_SOURCE_INDEPENDENT && srcs[i].matched) saw_ind = 1;
            if (srcs[i].source_kind == LV_AUTH_SOURCE_INDEPENDENT
                && srcs[i].grant_id == gind2.grant_id) saw_other_root = 1;
        }
        m4_check(&g_ctx, "explain_lists_delegated_and_independent_sources",
                 err == LV_OK && count >= 3u && saw_del && saw_ind && saw_other_root
                 && er.verdict == LV_TRI_LEGAL,
                 "err=%s count=%zu del=%d ind=%d other_root=%d verdict=%s detail=%s",
                 lvmps_err_name(err), count, saw_del, saw_ind, saw_other_root,
                 lvmps_tri_name(er.verdict), m4_diag_detail(&diag));
    }

    /* 2. TT_B is outside parent scope; independent source alone allows it. */
    qs.target = tB; qs.target_type = TT_B; qs.units = 1u;
    err = m4_model_decide(&g_fx, &qs, &res, &diag);
    m4_check(&g_ctx, "independent_exceeds_parent_TT_B_allowed",
             err == LV_OK && res.verdict == LV_TRI_LEGAL,
             "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));

    /* 3. TT_X covered only by the other root's independent grant. */
    qs.target = tX; qs.target_type = TT_X; qs.units = 1u;
    err = m4_model_decide(&g_fx, &qs, &res, &diag);
    m4_check(&g_ctx, "other_root_independent_TT_X_allowed",
             err == LV_OK && res.verdict == LV_TRI_LEGAL,
             "err=%s verdict=%s reason=%s", lvmps_err_name(err),
             lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));

    /* 4. Non-borrowing: sibling C cannot bind/use C2's grant; parent cannot bind C's grant. */
    {
        lv_auth_local_binding bx;
        err = m4_fx_task_bind(&g_fx, c, c, gsib.grant_id, gsib.auth_version, p.snapshot_version,
                              1u, 1u, LV_MODE_RESTRICTED, &bx, &diag);
        m4_check(&g_ctx, "reject_sibling_borrows_sibling_grant",
                 err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OWNER_MISMATCH,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        err = m4_fx_task_bind(&g_fx, root, c, gind.grant_id, gind.auth_version, p.snapshot_version,
                              1u, 1u, LV_MODE_RESTRICTED, &bx, &diag);
        m4_check(&g_ctx, "reject_parent_borrows_child_grant",
                 err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OWNER_MISMATCH,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    }
    /* sibling's own decision on TT_X: C2's independent grants: it has its own grant (TT_X) -> LEGAL,
     * while C cannot borrow; check C2 sees only its grant, not C's. (C2 has no B; bind C2.) */
    {
        lv_auth_local_binding bx;
        lv_auth_result r2;
        err = m4_fx_task_bind(&g_fx, sib, sib, gsib.grant_id, gsib.auth_version, p.snapshot_version,
                              1u, 1u, LV_MODE_RESTRICTED, &bx, &diag);
        m4_check(&g_ctx, "sibling_own_binding_ok", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        qs.subject = sib; qs.target = tB; qs.target_type = TT_B; qs.units = 1u;
        qs.binding_gen = 1u; qs.task_gen = 1u; qs.policy_version = bx.policy_version;
        err = m4_model_decide(&g_fx, &qs, &r2, &diag);
        m4_check(&g_ctx, "sibling_cannot_use_subject_C_independent_TT_B",
                 r2.verdict != LV_TRI_LEGAL && r2.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(r2.verdict), lvmps_reason_name(r2.reason), m4_diag_detail(&diag));
        qs.subject = c; qs.binding_gen = 1u; qs.policy_version = b.policy_version;
    }

    /* 5. Revocation independence: parent revokes its delegation -> independent still allows. */
    {
        lv_binding_revoke_spec rs = revoke_spec(root, M4_DOMAIN_OWNER_HASH, LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        /* Unauthorized revoker first. */
        lv_binding_revoke_spec bad = revoke_spec(sib, UINT64_C(0x9999), LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        err = g_fx.model->grant_revoke(g_fx.model->ctx, gdel.grant_id, gdel.auth_version, &bad, &diag);
        m4_check(&g_ctx, "reject_unauthorized_revoke",
                 err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OWNER_MISMATCH
                 && diag.detail != NULL && strcmp(diag.detail, "auth.revoke_unauthorized") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        /* CAS mismatch. */
        err = g_fx.model->grant_revoke(g_fx.model->ctx, gdel.grant_id, gdel.auth_version + 5u, &rs, &diag);
        m4_check(&g_ctx, "reject_revoke_cas_mismatch",
                 err == LV_E_CONSTRAINT_CHANGED && diag.reason == LV_REASON_VERSION_MISMATCH
                 && diag.detail != NULL && strcmp(diag.detail, "auth.version_changed") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        /* Authorized revoke of the parent's own delegation. */
        err = g_fx.model->grant_revoke(g_fx.model->ctx, gdel.grant_id, gdel.auth_version, &rs, &diag);
        m4_check(&g_ctx, "parent_revokes_own_delegation_ok", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        /* TT_A still allowed via independent source. */
        qs.subject = c; qs.target = tA; qs.target_type = TT_A; qs.units = 1u;
        qs.binding_gen = 1u; qs.task_gen = 1u; qs.policy_version = b.policy_version;
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "parent_revoke_delegation_keeps_independent_TT_A",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s reason=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));
        /* TT_B still allowed via independent. */
        qs.target = tB; qs.target_type = TT_B; qs.units = 1u;
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "parent_revoke_delegation_keeps_independent_TT_B",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s reason=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));
    }

    /* 6. Revoke the pinned independent grant (B.grant_id): pinned revoked -> explicit deny. */
    {
        lv_binding_revoke_spec rs = revoke_spec(root, M4_RESOURCE_OWNER_HASH, LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        err = g_fx.model->grant_revoke(g_fx.model->ctx, gind.grant_id, gind.auth_version, &rs, &diag);
        m4_check(&g_ctx, "resource_owner_revokes_independent_ok", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        qs.target = tB; qs.target_type = TT_B; qs.units = 1u;
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "revoked_pinned_grant_explicit_deny",
                 err == LV_OK && res.verdict == LV_TRI_PROBLEM && res.reason == LV_REASON_AUTH_DENIED,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    }

    /* 7. Fresh independent grant + rebind B -> TT_B allowed again (recovers by reissue, not reuse). */
    {
        m4_grant_spec gs;
        lv_allow_entry ict[1] = {m4_allow(LV_EFFECT_STATE, TT_B, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = c; gs.instance = c; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = ict; gs.ct_count = 1u;
        err = p_issue(&gs, &gind, &diag);
        m4_check(&g_ctx, "reissue_independent_grant_after_revoke", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        err = m4_fx_task_bind(&g_fx, c, c, gind.grant_id, gind.auth_version, p.snapshot_version,
                              2u, 1u, LV_MODE_RESTRICTED, &b2, &diag);
        m4_check(&g_ctx, "rebind_after_reissue", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        qs.target = tB; qs.target_type = TT_B; qs.units = 1u;
        qs.binding_gen = 2u; qs.task_gen = 1u; qs.policy_version = b2.policy_version;
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "rebound_fresh_grant_allows_TT_B",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s reason=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));
        /* stale old binding_gen -> not LEGAL */
        qs.binding_gen = 1u;
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "stale_binding_gen_fails_closed",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s status=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason),
                 lvmps_err_name(res.status), m4_diag_detail(&diag));
        qs.binding_gen = 2u;
    }

    /* 8. grant_list by subject sees all C grants; filtered list of sibling does not. */
    {
        lv_auth_grant list[32];
        memset(list, 0, sizeof(list));
        for (size_t i = 0; i < 32u; i++) list[i].struct_size = (uint32_t)sizeof(list[i]);
        count = 0;
        err = g_fx.model->grant_list(g_fx.model->ctx, &c, list, 32u, &count, &diag);
        int saw_gdel = 0, saw_gind2 = 0;
        for (size_t i = 0; i < count && i < 32u; i++) {
            if (list[i].grant_id == gdel.grant_id) saw_gdel = 1;
            if (list[i].grant_id == gind2.grant_id) saw_gind2 = 1;
        }
        m4_check(&g_ctx, "grant_list_subject_contains_history",
                 err == LV_OK && count >= 3u && saw_gdel && saw_gind2,
                 "err=%s count=%zu del=%d ind2=%d", lvmps_err_name(err), count, saw_gdel, saw_gind2);
    }

    /* 9. Explicit DENY in one source wins over allows in others. */
    {
        m4_grant_spec gs;
        lv_allow_entry dct[1] = {m4_deny(LV_EFFECT_STATE, TT_A, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = c; gs.instance = c; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = dct; gs.ct_count = 1u;
        err = p_issue(&gs, &gdeny, &diag);
        m4_check(&g_ctx, "explicit_deny_grant_issued", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        qs.target = tA; qs.target_type = TT_A; qs.units = 1u;
        qs.binding_gen = 2u; qs.task_gen = 1u; qs.policy_version = b2.policy_version;
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "explicit_deny_wins_over_allows",
                 err == LV_OK && res.verdict == LV_TRI_PROBLEM && res.reason == LV_REASON_AUTH_DENIED,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    }

    ok = 0;
    (void)ok;
    return m4_finish(&g_ctx);
}

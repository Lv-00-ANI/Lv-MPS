/* M10 WP-13 / MPS-20: nested authorization chain + reference cycle independent probe.
 *
 * Independent oracle (D13 3.5/6.5/6.6, Appendix C MPS-20; C7):
 *  - Every delegated grant at layer i must be contained in its pinned parent
 *    grant (Ct subset, unit ceiling <= parent ceiling, same target/owner/p_ref);
 *    missing key is never the universe; empty Ct is explicit deny.
 *  - A grandchild decision may use father-delegated scope only inside the
 *    intersection E_i subset E_{i-1} ∩ D_i ∩ C_i ∩ T_i; independent grants
 *    signed directly by another owner/authority may exceed the parent scope;
 *    parent/sibling cannot borrow a child grant; removing/revoking a mid-chain
 *    grant fails the delegated source closed while independent sources remain.
 *  - An auth-level attempt to create a reference cycle by superseding a parent
 *    grant with one of its descendants is rejected (no cycle accepted).
 *  - Deep delegation chains must fail closed with a bounded, NAMED depth
 *    rejection (lead ruling 2026-12-20); a generic grant_stale does not pass.
 *
 * Public headers only; uses the independent m4 fixture/helpers (public ABI).
 */
#include "m4_helpers.h"

#include <stdio.h>
#include <string.h>

#define TT_A 0x3301u
#define TT_B 0x3302u
#define TT_X 0x3303u

static m4_fixture g_fx;
static m4_ctx g_ctx;

static lv_err issue(const m4_grant_spec *gs, lv_auth_grant *out, lv_diag *diag) {
    lv_auth_grant in = m4_grant_build(gs);
    lv_auth_grant res;
    memset(&res, 0, sizeof(res));
    res.struct_size = (uint32_t)sizeof(res);
    lv_err err = g_fx.model->grant_issue(g_fx.model->ctx, &in, &res, diag);
    if (err == LV_OK && out != NULL) *out = res;
    return err;
}

static lv_binding_revoke_spec revoke_spec(lv_cell_id cell, uint64_t hash) {
    lv_binding_revoke_spec s;
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.revoker_cell = cell;
    s.revoker_id_hash = hash;
    s.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    s.reason = LV_REASON_AUTH_DENIED;
    return s;
}

static lv_err bind_grant(lv_cell_id subject, lv_cell_id instance,
                         const lv_auth_grant *g, lv_cell_id who,
                         uint64_t binding_gen, uint64_t task_gen,
                         lv_auth_local_binding *out, lv_diag *diag) {
    (void)who;
    return m4_fx_task_bind(&g_fx, subject, instance, g->grant_id, g->auth_version,
                           g->p_ref, binding_gen, task_gen, LV_MODE_RESTRICTED,
                           out, diag);
}

int main(void) {
    lv_diag diag;
    lv_cell_id root1 = {0, 0, 0}, root2 = {0, 0, 0}, child = {0, 0, 0};
    lv_cell_id grand = {0, 0, 0}, sibling = {0, 0, 0};
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[3];
    lv_auth_grant g_root, g_child, g_grand, g_ind, g_sib, g_root2, g_bad;
    lv_auth_local_binding b_child, b_grand, b_tmp;
    lv_binding_record auth_dom;
    lv_handle tA, tB, tX;
    lv_auth_result res;
    lv_err err;
    memset(&g_sib, 0, sizeof(g_sib));
    memset(&g_root, 0, sizeof(g_root)); memset(&g_child, 0, sizeof(g_child));
    memset(&g_grand, 0, sizeof(g_grand)); memset(&g_ind, 0, sizeof(g_ind));
    memset(&g_root2, 0, sizeof(g_root2));

    m4_init(&g_ctx, "M10-WP13-AUTH", "real-abi");
    memset(&diag, 0, sizeof(diag));
    err = m4_fx_start(&g_fx, NULL, &diag);
    m4_check(&g_ctx, "boot_resolve_ops", err == LV_OK && g_fx.model != NULL,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || g_fx.model == NULL) return m4_finish(&g_ctx);

    memset(&root1, 0, sizeof(root1)); memset(&root2, 0, sizeof(root2));
    memset(&child, 0, sizeof(child)); memset(&grand, 0, sizeof(grand));
    memset(&sibling, 0, sizeof(sibling));
    err = m4_fx_make_root(&g_fx, 1000u, 8u, &root1, &diag);
    memset(&auth_dom, 0, sizeof(auth_dom));
    if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&g_fx, root1, &auth_dom, &diag);
    if (err == LV_OK) err = m4_fx_make_root(&g_fx, 1000u, 8u, &root2, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root1, 200u, 6u, &child, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, child, 100u, 6u, &grand, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root1, 100u, 6u, &sibling, &diag);
    m4_check(&g_ctx, "setup_root1_root2_child_grand_sibling", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);

    cp[0] = m4_allow(LV_EFFECT_STATE, TT_A, 0u);
    cp[1] = m4_allow(LV_EFFECT_STATE, TT_B, 0u);
    cp[2] = m4_allow(LV_EFFECT_STATE, TT_X, 0u);
    err = m4_fx_install_p(&g_fx, cp, 3u, 0u, &p, &diag);
    m4_check(&g_ctx, "P_installed", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);
    err = m4_fx_issue_target(&g_fx, root1, TT_A, LV_MODE_RESTRICTED, &tA, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root1, TT_B, LV_MODE_RESTRICTED, &tB, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root1, TT_X, LV_MODE_RESTRICTED, &tX, &diag);
    m4_check(&g_ctx, "targets_issued_by_root1", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m4_finish(&g_ctx);

    /* ---- construct the 3-layer delegation chain root1 -> child -> grand ---- */
    {
        m4_grant_spec gs;
        lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 10u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = root1; gs.instance = child; gs.resource_owner = root1;
        gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
        gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
        gs.p_ref = p.snapshot_version; gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
        gs.resource_limit = 10u; gs.ct = ct; gs.ct_count = 1u;
        err = issue(&gs, &g_root, &diag);
        m4_check(&g_ctx, "layer0_root_grant_delegable_issued", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    }
    {
        m4_grant_spec gs;
        lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 5u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = child; gs.instance = child; gs.resource_owner = root1;
        gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
        gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
        gs.p_ref = p.snapshot_version; gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
        gs.resource_limit = 5u; gs.ct = ct; gs.ct_count = 1u;
        gs.parent_ref = g_root.grant_id; gs.parent_ver = g_root.auth_version;
        err = issue(&gs, &g_child, &diag);
        m4_check(&g_ctx, "layer1_child_delegated_subset_issued",
                 err == LV_OK && g_child.source_kind == LV_AUTH_SOURCE_DELEGATED,
                 "err=%s src=%u detail=%s", lvmps_err_name(err), g_child.source_kind,
                 m4_diag_detail(&diag));
    }
    {
        m4_grant_spec gs;
        lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 3u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = grand; gs.instance = child; gs.resource_owner = root1;
        gs.issuer_cell = child; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
        gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
        gs.p_ref = p.snapshot_version; gs.resource_limit = 3u;
        gs.ct = ct; gs.ct_count = 1u;
        gs.parent_ref = g_child.grant_id; gs.parent_ver = g_child.auth_version;
        err = issue(&gs, &g_grand, &diag);
        m4_check(&g_ctx, "layer2_grandchild_delegated_subset_issued",
                 err == LV_OK && g_grand.source_kind == LV_AUTH_SOURCE_DELEGATED,
                 "err=%s src=%u detail=%s", lvmps_err_name(err), g_grand.source_kind,
                 m4_diag_detail(&diag));
    }

    /* ---- negative grant containment: child/grandchild cannot widen ---- */
    {
        m4_grant_spec gs;
        lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_B, 1u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = child; gs.instance = child; gs.resource_owner = root1;
        gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
        gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
        gs.p_ref = p.snapshot_version; gs.resource_limit = 5u;
        gs.ct = ct; gs.ct_count = 1u;
        gs.parent_ref = g_root.grant_id; gs.parent_ver = g_root.auth_version;
        memset(&diag, 0, sizeof(diag));
        err = issue(&gs, &g_bad, &diag);
        m4_check(&g_ctx, "neg_child_delegation_scope_exceeds_parent_rejected",
                 err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
                 (strcmp(diag.detail, LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS) == 0 ||
                  strcmp(diag.detail, LVMPS_AUTH_DETAIL_RESOURCE_LIMIT) == 0),
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    }
    {
        m4_grant_spec gs;
        lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 10u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = grand; gs.instance = child; gs.resource_owner = root1;
        gs.issuer_cell = child; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
        gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
        gs.p_ref = p.snapshot_version; gs.resource_limit = 8u;
        gs.ct = ct; gs.ct_count = 1u;
        gs.parent_ref = g_child.grant_id; gs.parent_ver = g_child.auth_version;
        memset(&diag, 0, sizeof(diag));
        err = issue(&gs, &g_bad, &diag);
        m4_check(&g_ctx, "neg_grandchild_delegation_ceiling_exceeds_parent_rejected",
                 err == LV_E_OUT_OF_SCOPE, "err=%s reason=%s detail=%s",
                 lvmps_err_name(err), lvmps_reason_name(diag.reason),
                 m4_diag_detail(&diag));
    }
    {
        m4_grant_spec gs;
        lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 3u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = grand; gs.instance = sibling; gs.resource_owner = root1;
        gs.issuer_cell = child; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
        gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
        gs.p_ref = p.snapshot_version; gs.resource_limit = 3u;
        gs.ct = ct; gs.ct_count = 1u;
        gs.parent_ref = g_child.grant_id; gs.parent_ver = g_child.auth_version;
        memset(&diag, 0, sizeof(diag));
        err = issue(&gs, &g_bad, &diag);
        m4_check(&g_ctx, "neg_grandchild_target_instance_mismatch_rejected",
                 err == LV_E_OUT_OF_SCOPE, "err=%s reason=%s detail=%s",
                 lvmps_err_name(err), lvmps_reason_name(diag.reason),
                 m4_diag_detail(&diag));
    }

    /* ---- bind child/grand and positive within-scope decisions ---- */
    memset(&b_child, 0, sizeof(b_child));
    err = bind_grant(child, child, &g_child, child, 1u, 1u, &b_child, &diag);
    m4_check(&g_ctx, "child_bound_to_delegated_grant", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    memset(&b_grand, 0, sizeof(b_grand));
    if (err == LV_OK) err = bind_grant(grand, child, &g_grand, grand, 1u, 1u, &b_grand, &diag);
    m4_check(&g_ctx, "grandchild_bound_to_delegated_grant", err == LV_OK || err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);

    {
        /* query target_owner is root1; decide_on uses zero owner, patch via spec */
        m4_query_spec qs;
        memset(&qs, 0, sizeof(qs));
        qs.subject = grand; qs.target_owner = root1; qs.target = tA;
        qs.effect_kind = LV_EFFECT_STATE; qs.target_type = TT_A;
        qs.mode = LV_MODE_RESTRICTED; qs.units = 3u;
        qs.binding_gen = b_grand.binding_gen; qs.task_gen = b_grand.task_gen;
        qs.view_epoch = 1u; qs.policy_version = b_grand.policy_version;
        memset(&res, 0, sizeof(res));
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "pos_nested_within_three_layers_legal",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL && res.action == LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason),
                 m4_diag_detail(&res.diag));
        qs.units = 4u;
        memset(&res, 0, sizeof(res));
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "neg_grandchild_units_exceed_inherited_ceiling_not_legal",
                 err == LV_OK && res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason),
                 m4_diag_detail(&res.diag));
        qs.target = tX; qs.target_type = TT_X; qs.units = 1u;
        memset(&res, 0, sizeof(res));
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "neg_missing_key_not_treated_as_universe",
                 err == LV_OK && res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason),
                 m4_diag_detail(&res.diag));
    }

    /* ---- independent grants may exceed parent and cannot be borrowed ---- */
    {
        m4_grant_spec gs;
        lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_B, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = grand; gs.instance = child; gs.resource_owner = root1;
        gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_RESOURCE_OWNER_HASH;
        gs.p_ref = p.snapshot_version; gs.ct = ct; gs.ct_count = 1u;
        err = issue(&gs, &g_ind, &diag);
        m4_check(&g_ctx, "independent_grant_for_grandchild_issued_beyond_parent",
                 err == LV_OK && g_ind.source_kind == LV_AUTH_SOURCE_INDEPENDENT &&
                 g_ind.parent_auth_ref == 0u,
                 "err=%s src=%u parent=%llu detail=%s", lvmps_err_name(err),
                 g_ind.source_kind, (unsigned long long)g_ind.parent_auth_ref,
                 m4_diag_detail(&diag));
    }
    {
        m4_grant_spec gs;
        lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_X, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = grand; gs.instance = child; gs.resource_owner = root2;
        gs.issuer_cell = root2; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
        gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_OTHER_ISSUER_HASH;
        gs.p_ref = p.snapshot_version; gs.ct = ct; gs.ct_count = 1u;
        err = issue(&gs, &g_root2, &diag);
        m4_check(&g_ctx, "second_independent_grant_from_other_root_issued",
                 err == LV_OK && g_root2.source_kind == LV_AUTH_SOURCE_INDEPENDENT,
                 "err=%s src=%u detail=%s", lvmps_err_name(err), g_root2.source_kind,
                 m4_diag_detail(&diag));
    }
    {
        m4_query_spec qs;
        memset(&qs, 0, sizeof(qs));
        qs.subject = grand; qs.target_owner = root1; qs.target = tB;
        qs.effect_kind = LV_EFFECT_STATE; qs.target_type = TT_B;
        qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
        qs.binding_gen = b_grand.binding_gen; qs.task_gen = b_grand.task_gen;
        qs.view_epoch = 1u; qs.policy_version = b_grand.policy_version;
        memset(&res, 0, sizeof(res));
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "pos_independent_exceeds_parent_scope_legal",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL && res.action == LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason),
                 m4_diag_detail(&res.diag));
        qs.target = tX; qs.target_type = TT_X;
        memset(&res, 0, sizeof(res));
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "pos_other_root_independent_TT_X_legal",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s reason=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));
    }
    {
        /* parent/sibling cannot bind a grandchild independent grant */
        memset(&b_tmp, 0, sizeof(b_tmp));
        memset(&diag, 0, sizeof(diag));
        err = bind_grant(root1, child, &g_ind, root1, 1u, 1u, &b_tmp, &diag);
        m4_check(&g_ctx, "neg_parent_cannot_borrow_grandchild_independent_grant",
                 err != LV_OK, "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        memset(&diag, 0, sizeof(diag));
        err = bind_grant(sibling, sibling, &g_ind, sibling, 1u, 1u, &b_tmp, &diag);
        m4_check(&g_ctx, "neg_sibling_cannot_borrow_grandchild_independent_grant",
                 err != LV_OK, "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        memset(&diag, 0, sizeof(diag));
        err = bind_grant(grand, child, &g_sib, grand, 1u, 1u, &b_tmp, &diag);
        m4_check(&g_ctx, "neg_missing_grant_binding_rejected", err != LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    }

    /* ---- auth-level cycle attempt: supersede a parent grant with descendant parent ---- */
    {
        m4_grant_spec gs;
        lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 5u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = child; gs.instance = child; gs.resource_owner = root1;
        gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
        gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
        gs.p_ref = p.snapshot_version; gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
        gs.resource_limit = 5u; gs.ct = ct; gs.ct_count = 1u;
        gs.parent_ref = g_grand.grant_id; gs.parent_ver = g_grand.auth_version;
        gs.predecessor_ref = g_child.grant_id;
        memset(&diag, 0, sizeof(diag));
        memset(&g_bad, 0, sizeof(g_bad));
        {
            lv_auth_grant in = m4_grant_build(&gs);
            in.grant_id = g_child.grant_id;
            in.auth_version = g_child.auth_version;
            err = g_fx.model->grant_issue(g_fx.model->ctx, &in, &g_bad, &diag);
        }
        m4_check(&g_ctx, "neg_auth_reference_cycle_supersede_rejected",
                 err != LV_OK, "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    }

    /* ---- mid-chain revoke: delegated source fails closed, independent survives ---- */
    {
        lv_binding_revoke_spec rs = revoke_spec(root1, M4_DOMAIN_OWNER_HASH);
        lv_auth_grant g2;
        err = g_fx.model->grant_revoke(g_fx.model->ctx, g_child.grant_id,
                                       g_child.auth_version, &rs, &diag);
        m4_check(&g_ctx, "fault_mid_revoke_child_grant_ok", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        m4_query_spec qs;
        memset(&qs, 0, sizeof(qs));
        qs.subject = grand; qs.target_owner = root1; qs.target = tA;
        qs.effect_kind = LV_EFFECT_STATE; qs.target_type = TT_A;
        qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
        qs.binding_gen = b_grand.binding_gen; qs.task_gen = b_grand.task_gen;
        qs.view_epoch = 1u; qs.policy_version = b_grand.policy_version;
        memset(&res, 0, sizeof(res));
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "fault_mid_revoke_blocks_delegated_grandchild_A",
                 err == LV_OK && res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason),
                 m4_diag_detail(&res.diag));
        qs.target = tB; qs.target_type = TT_B;
        memset(&res, 0, sizeof(res));
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "fault_mid_revoke_independent_grandchild_B_still_legal",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s reason=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));
        /* reissue child delegation must fail: parent revoked is not delegable */
        {
            m4_grant_spec gs;
            lv_allow_entry ct2[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 2u)};
            memset(&gs, 0, sizeof(gs));
            gs.subject = grand; gs.instance = child; gs.resource_owner = root1;
            gs.issuer_cell = child; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
            gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
            gs.p_ref = p.snapshot_version; gs.resource_limit = 2u;
            gs.ct = ct2; gs.ct_count = 1u;
            gs.parent_ref = g_child.grant_id; gs.parent_ver = g_child.auth_version;
            memset(&diag, 0, sizeof(diag));
            err = issue(&gs, &g2, &diag);
            m4_check(&g_ctx, "neg_delegation_from_revoked_parent_rejected", err != LV_OK,
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        }
    }


    /* ---- parent change: superseding a mid-chain grant invalidates descendants pinned to old version ---- */
    {
        lv_cell_id sc = {0, 0, 0}, sg = {0, 0, 0};
        lv_auth_grant sk0, sk1, sk1v2, sk2, sk3;
        lv_auth_local_binding sb;
        m4_grant_spec gs;
        memset(&sk0, 0, sizeof(sk0)); memset(&sk1, 0, sizeof(sk1));
        memset(&sk1v2, 0, sizeof(sk1v2)); memset(&sk2, 0, sizeof(sk2));
        memset(&sk3, 0, sizeof(sk3)); memset(&sb, 0, sizeof(sb));
        memset(&diag, 0, sizeof(diag));
        err = m4_fx_make_cell(&g_fx, root1, 20u, 4u, &sc, &diag);
        if (err == LV_OK) err = m4_fx_make_cell(&g_fx, sc, 20u, 4u, &sg, &diag);
        m4_check(&g_ctx, "parent_change_cells_created", err == LV_OK, "err=%s", lvmps_err_name(err));
        if (err == LV_OK) {
            lv_allow_entry ct0[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 10u)};
            lv_allow_entry ct1[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 5u)};
            lv_allow_entry ct2[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 3u)};
            memset(&gs, 0, sizeof(gs));
            gs.subject = root1; gs.instance = sc; gs.resource_owner = root1;
            gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
            gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
            gs.p_ref = p.snapshot_version; gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
            gs.resource_limit = 10u; gs.ct = ct0; gs.ct_count = 1u;
            err = issue(&gs, &sk0, &diag);
            memset(&gs, 0, sizeof(gs));
            gs.subject = sc; gs.instance = sc; gs.resource_owner = root1;
            gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
            gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
            gs.p_ref = p.snapshot_version; gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
            gs.resource_limit = 5u; gs.ct = ct1; gs.ct_count = 1u;
            gs.parent_ref = sk0.grant_id; gs.parent_ver = sk0.auth_version;
            if (err == LV_OK) err = issue(&gs, &sk1, &diag);
            memset(&gs, 0, sizeof(gs));
            gs.subject = sg; gs.instance = sc; gs.resource_owner = root1;
            gs.issuer_cell = sc; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
            gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
            gs.p_ref = p.snapshot_version; gs.resource_limit = 3u;
            gs.ct = ct2; gs.ct_count = 1u;
            gs.parent_ref = sk1.grant_id; gs.parent_ver = sk1.auth_version;
            if (err == LV_OK) err = issue(&gs, &sk2, &diag);
            m4_check(&g_ctx, "parent_change_chain_grants_issued", err == LV_OK,
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            if (err == LV_OK) {
                err = bind_grant(sg, sc, &sk2, sg, 1u, 1u, &sb, &diag);
                m4_query_spec qs;
                lv_auth_result rr;
                memset(&qs, 0, sizeof(qs));
                qs.subject = sg; qs.target_owner = root1; qs.target = tA;
                qs.effect_kind = LV_EFFECT_STATE; qs.target_type = TT_A;
                qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
                qs.binding_gen = sb.binding_gen; qs.task_gen = sb.task_gen;
                qs.view_epoch = 1u; qs.policy_version = sb.policy_version;
                memset(&rr, 0, sizeof(rr));
                err = m4_model_decide(&g_fx, &qs, &rr, &diag);
                m4_check(&g_ctx, "parent_change_before_supersede_delegated_legal",
                         err == LV_OK && rr.verdict == LV_TRI_LEGAL,
                         "err=%s verdict=%s detail=%s", lvmps_err_name(err),
                         lvmps_tri_name(rr.verdict),
                         rr.diag.detail != NULL ? rr.diag.detail : "(null)");
                /* supersede mid-chain sk1 (same issuer/domain/kind, same subject); new version 2 */
                memset(&gs, 0, sizeof(gs));
                gs.subject = sc; gs.instance = sc; gs.resource_owner = root1;
                gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
                gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
                gs.p_ref = p.snapshot_version; gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
                gs.resource_limit = 5u; gs.ct = ct1; gs.ct_count = 1u;
                gs.parent_ref = sk0.grant_id; gs.parent_ver = sk0.auth_version;
                gs.predecessor_ref = sk1.grant_id;
                memset(&diag, 0, sizeof(diag));
                {
                    lv_auth_grant gin = m4_grant_build(&gs);
                    gin.grant_id = sk1.grant_id; gin.auth_version = sk1.auth_version;
                    err = g_fx.model->grant_issue(g_fx.model->ctx, &gin, &sk1v2, &diag);
                }
                m4_check(&g_ctx, "parent_change_supersede_mid_chain_grant_to_v2",
                         err == LV_OK && sk1v2.auth_version == sk1.auth_version + 1u,
                         "err=%s ver1=%llu ver2=%llu detail=%s", lvmps_err_name(err),
                         (unsigned long long)sk1.auth_version,
                         (unsigned long long)sk1v2.auth_version, m4_diag_detail(&diag));
                memset(&rr, 0, sizeof(rr));
                err = m4_model_decide(&g_fx, &qs, &rr, &diag);
                m4_check(&g_ctx, "parent_change_old_pinned_descendant_fails_closed",
                         err == LV_OK && rr.verdict != LV_TRI_LEGAL &&
                         rr.action != LV_AUTH_ALLOW,
                         "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                         lvmps_tri_name(rr.verdict), lvmps_reason_name(rr.reason),
                         rr.diag.detail != NULL ? rr.diag.detail : "(null)");
                /* reissue grandchild delegation against the new mid-chain version -> legal again */
                memset(&gs, 0, sizeof(gs));
                gs.subject = sg; gs.instance = sc; gs.resource_owner = root1;
                gs.issuer_cell = sc; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
                gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
                gs.p_ref = p.snapshot_version; gs.resource_limit = 3u;
                gs.ct = ct2; gs.ct_count = 1u;
                gs.parent_ref = sk1v2.grant_id; gs.parent_ver = sk1v2.auth_version;
                if (err == LV_OK) err = issue(&gs, &sk3, &diag);
                m4_check(&g_ctx, "parent_change_reissued_descendant_grant_issued",
                         err == LV_OK, "err=%s detail=%s", lvmps_err_name(err),
                         m4_diag_detail(&diag));
                if (err == LV_OK) {
                    memset(&sb, 0, sizeof(sb));
                    err = bind_grant(sg, sc, &sk3, sg, 1u, 1u, &sb, &diag);
                    if (err == LV_OK) {
                        qs.binding_gen = sb.binding_gen; qs.task_gen = sb.task_gen;
                        qs.policy_version = sb.policy_version;
                        memset(&rr, 0, sizeof(rr));
                        err = m4_model_decide(&g_fx, &qs, &rr, &diag);
                        m4_check(&g_ctx, "parent_change_reissued_descendant_legal_again",
                                 err == LV_OK && rr.verdict == LV_TRI_LEGAL,
                                 "err=%s verdict=%s detail=%s", lvmps_err_name(err),
                                 lvmps_tri_name(rr.verdict),
                                 rr.diag.detail != NULL ? rr.diag.detail : "(null)");
                    } else {
                        m4_check(&g_ctx, "parent_change_reissued_descendant_legal_again", false,
                                 "bind err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
                    }
                }
            }
        }
    }

    /* ---- bounded recursion: 20-hop delegation must fail closed with a NAMED depth token ---- */
    {
        enum { MAXD = 20 };
        lv_cell_id d[MAXD + 1];
        lv_auth_grant h[MAXD + 1];
        lv_auth_local_binding bd;
        m4_grant_spec gs;
        lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 1u)};
        int made = 1;
        memset(d, 0, sizeof(d));
        d[0] = root1;
        for (int i = 1; i <= MAXD && made; i++) {
            memset(&diag, 0, sizeof(diag));
            if (m4_fx_make_cell(&g_fx, d[i - 1], 20u, 4u, &d[i], &diag) != LV_OK) made = 0;
        }
        m4_check(&g_ctx, "deep_chain_20_cells_created", made == 1, "made=%d", made);
        if (made) {
            int all = 1;
            for (int i = 0; i <= MAXD; i++) {
                memset(&gs, 0, sizeof(gs));
                gs.subject = (i == 0) ? root1 : d[i];
                gs.instance = d[1]; gs.resource_owner = root1;
                if (i == 0) {
                    gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
                } else {
                    gs.issuer_cell = d[i - 1]; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
                    gs.parent_ref = h[i - 1].grant_id; gs.parent_ver = h[i - 1].auth_version;
                }
                gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
                gs.p_ref = p.snapshot_version; gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
                gs.ct = ct; gs.ct_count = 1u;
                memset(&diag, 0, sizeof(diag));
                if (issue(&gs, &h[i], &diag) != LV_OK) { all = 0; break; }
            }
            m4_check(&g_ctx, "deep_chain_20_delegated_grants_issued", all == 1, "all=%d", all);
            if (all) {
                memset(&diag, 0, sizeof(diag));
                memset(&bd, 0, sizeof(bd));
                err = bind_grant(d[MAXD], d[1], &h[MAXD], d[MAXD], 1u, 1u, &bd, &diag);
                m4_check(&g_ctx, "deep_chain_deepest_binding", err == LV_OK,
                         "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
                if (err == LV_OK) {
                    m4_query_spec qs;
                    memset(&qs, 0, sizeof(qs));
                    qs.subject = d[MAXD]; qs.target_owner = root1; qs.target = tA;
                    qs.effect_kind = LV_EFFECT_STATE; qs.target_type = TT_A;
                    qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
                    qs.binding_gen = bd.binding_gen; qs.task_gen = bd.task_gen;
                    qs.view_epoch = 1u; qs.policy_version = bd.policy_version;
                    memset(&res, 0, sizeof(res));
                    err = m4_model_decide(&g_fx, &qs, &res, &diag);
                    const char *det = res.diag.detail;
                    int named_depth = (res.status == LV_E_DEPTH_EXCEEDED) ||
                        (res.reason == LV_REASON_DEPTH_EXCEEDED) ||
                        (det != NULL && (strstr(det, "depth") != NULL ||
                                         strstr(det, "DEPTH") != NULL ||
                                         strstr(det, "auth.depth") != NULL));
                    m4_check(&g_ctx, "deep_chain_20_bounded_named_depth_rejection",
                             err == LV_OK && res.verdict != LV_TRI_LEGAL &&
                             res.action != LV_AUTH_ALLOW && named_depth,
                             "err=%s verdict=%s status=%s reason=%s detail=%s",
                             lvmps_err_name(err), lvmps_tri_name(res.verdict),
                             lvmps_err_name(res.status), lvmps_reason_name(res.reason),
                             det != NULL ? det : "(null)");
                }
            }
        }
    }

    /* ---- empty Ct is explicit deny, not unlimited ---- */
    {
        m4_grant_spec gs;
        memset(&gs, 0, sizeof(gs));
        gs.subject = sibling; gs.instance = sibling; gs.resource_owner = root1;
        gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_RESOURCE_OWNER_HASH;
        gs.p_ref = p.snapshot_version; gs.ct = NULL; gs.ct_count = 0u;
        err = issue(&gs, &g_sib, &diag);
        m4_check(&g_ctx, "empty_ct_grant_issued", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        if (err == LV_OK) {
            memset(&b_tmp, 0, sizeof(b_tmp));
            err = bind_grant(sibling, sibling, &g_sib, sibling, 1u, 1u, &b_tmp, &diag);
            if (err == LV_OK) {
                m4_query_spec qs;
                memset(&qs, 0, sizeof(qs));
                qs.subject = sibling; qs.target_owner = root1; qs.target = tA;
                qs.effect_kind = LV_EFFECT_STATE; qs.target_type = TT_A;
                qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
                qs.binding_gen = b_tmp.binding_gen; qs.task_gen = b_tmp.task_gen;
                qs.view_epoch = 1u; qs.policy_version = b_tmp.policy_version;
                memset(&res, 0, sizeof(res));
                err = m4_model_decide(&g_fx, &qs, &res, &diag);
                m4_check(&g_ctx, "neg_empty_ct_is_explicit_deny_not_unlimited",
                         err == LV_OK && res.verdict == LV_TRI_PROBLEM &&
                         res.reason == LV_REASON_AUTH_DENIED,
                         "err=%s verdict=%s reason=%s", lvmps_err_name(err),
                         lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));
            } else {
                m4_check(&g_ctx, "neg_empty_ct_is_explicit_deny_not_unlimited", false,
                         "bind err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            }
        } else {
            m4_check(&g_ctx, "neg_empty_ct_is_explicit_deny_not_unlimited", false,
                     "issue err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        }
    }


    /* ---- boundary: 16 PARENT_DELEGATE hops allowed, 17th hop named depth rejection ---- */
    {
        enum { BH = 17 };
        lv_cell_id c[BH + 1];
        lv_auth_grant q[BH + 1];
        int made = 1;
        memset(c, 0, sizeof(c)); memset(q, 0, sizeof(q)); c[0] = root1;
        for (int i = 1; i <= BH && made; i++) {
            memset(&diag, 0, sizeof(diag));
            if (m4_fx_make_cell(&g_fx, c[i - 1], 20u, 4u, &c[i], &diag) != LV_OK) made = 0;
        }
        m4_check(&g_ctx, "boundary_chain_17_cells_created", made == 1, "made=%d", made);
        if (made) {
            int all = 1;
            for (int i = 0; i <= BH; i++) {
                m4_grant_spec gs;
                lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 1u)};
                memset(&gs, 0, sizeof(gs));
                gs.subject = (i == 0) ? root1 : c[i];
                gs.instance = c[1]; gs.resource_owner = root1;
                if (i == 0) {
                    gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
                } else {
                    gs.issuer_cell = c[i - 1]; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
                    gs.parent_ref = q[i - 1].grant_id; gs.parent_ver = q[i - 1].auth_version;
                }
                gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_DOMAIN_OWNER_HASH;
                gs.p_ref = p.snapshot_version; gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
                gs.ct = ct; gs.ct_count = 1u;
                memset(&diag, 0, sizeof(diag));
                if (issue(&gs, &q[i], &diag) != LV_OK) { all = 0; break; }
            }
            m4_check(&g_ctx, "boundary_chain_17_delegated_grants_issued", all == 1, "all=%d", all);
            if (all) {
                lv_auth_local_binding b16, b17;
                lv_auth_result r16, r17;
                m4_query_spec qs;
                memset(&b16, 0, sizeof(b16));
                err = bind_grant(c[16], c[1], &q[16], c[16], 1u, 1u, &b16, &diag);
                m4_check(&g_ctx, "boundary_16_hop_binding", err == LV_OK, "err=%s detail=%s",
                         lvmps_err_name(err), m4_diag_detail(&diag));
                if (err == LV_OK) {
                    memset(&qs, 0, sizeof(qs));
                    qs.subject = c[16]; qs.target_owner = root1; qs.target = tA;
                    qs.effect_kind = LV_EFFECT_STATE; qs.target_type = TT_A;
                    qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
                    qs.binding_gen = b16.binding_gen; qs.task_gen = b16.task_gen;
                    qs.view_epoch = 1u; qs.policy_version = b16.policy_version;
                    memset(&r16, 0, sizeof(r16));
                    err = m4_model_decide(&g_fx, &qs, &r16, &diag);
                    m4_check(&g_ctx, "boundary_16_parent_delegation_hops_legal",
                             err == LV_OK && r16.verdict == LV_TRI_LEGAL &&
                             r16.action == LV_AUTH_ALLOW,
                             "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                             lvmps_tri_name(r16.verdict), lvmps_reason_name(r16.reason),
                             r16.diag.detail != NULL ? r16.diag.detail : "(null)");
                }
                memset(&b17, 0, sizeof(b17));
                err = bind_grant(c[17], c[1], &q[17], c[17], 1u, 1u, &b17, &diag);
                if (err == LV_OK) {
                    memset(&qs, 0, sizeof(qs));
                    qs.subject = c[17]; qs.target_owner = root1; qs.target = tA;
                    qs.effect_kind = LV_EFFECT_STATE; qs.target_type = TT_A;
                    qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
                    qs.binding_gen = b17.binding_gen; qs.task_gen = b17.task_gen;
                    qs.view_epoch = 1u; qs.policy_version = b17.policy_version;
                    memset(&r17, 0, sizeof(r17));
                    err = m4_model_decide(&g_fx, &qs, &r17, &diag);
                    const char *d17 = r17.diag.detail;
                    m4_check(&g_ctx, "boundary_17th_parent_delegation_hop_named_depth_rejected",
                             err == LV_OK && r17.verdict == LV_TRI_UNDECIDABLE &&
                             r17.action == LV_AUTH_UNDECIDED &&
                             r17.status == LV_E_DEPTH_EXCEEDED &&
                             r17.reason == LV_REASON_DEPTH_EXCEEDED && d17 != NULL &&
                             strncmp(d17, "auth.parent_depth", 17u) == 0,
                             "err=%s verdict=%s status=%s reason=%s detail=%s",
                             lvmps_err_name(err), lvmps_tri_name(r17.verdict),
                             lvmps_err_name(r17.status), lvmps_reason_name(r17.reason),
                             d17 != NULL ? d17 : "(null)");
                } else {
                    m4_check(&g_ctx, "boundary_17th_parent_delegation_hop_named_depth_rejected",
                             false, "bind err=%s detail=%s", lvmps_err_name(err),
                             m4_diag_detail(&diag));
                }
                /* independent ALLOW at the same 17-hop subject still overrides a depth-failed
                 * delegated source (fail-closed source, not explicit deny). */
                {
                    m4_grant_spec gs;
                    lv_allow_entry ct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 0u)};
                    lv_auth_grant gind17;
                    lv_auth_local_binding bi;
                    lv_auth_result ri;
                    memset(&gs, 0, sizeof(gs));
                    gs.subject = c[17]; gs.instance = c[1]; gs.resource_owner = root1;
                    gs.issuer_cell = root1; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
                    gs.issuer_domain = M4_ISSUER_DOMAIN; gs.issuer_hash = M4_RESOURCE_OWNER_HASH;
                    gs.p_ref = p.snapshot_version; gs.ct = ct; gs.ct_count = 1u;
                    memset(&diag, 0, sizeof(diag));
                    err = issue(&gs, &gind17, &diag);
                    m4_check(&g_ctx, "boundary_17_independent_grant_issued", err == LV_OK,
                             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
                    if (err == LV_OK) {
                        memset(&bi, 0, sizeof(bi));
                        err = bind_grant(c[17], c[1], &gind17, c[17], 1u, 1u, &bi, &diag);
                        if (err == LV_OK) {
                            memset(&qs, 0, sizeof(qs));
                            qs.subject = c[17]; qs.target_owner = root1; qs.target = tA;
                            qs.effect_kind = LV_EFFECT_STATE; qs.target_type = TT_A;
                            qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
                            qs.binding_gen = bi.binding_gen; qs.task_gen = bi.task_gen;
                            qs.view_epoch = 1u; qs.policy_version = bi.policy_version;
                            memset(&ri, 0, sizeof(ri));
                            err = m4_model_decide(&g_fx, &qs, &ri, &diag);
                            m4_check(&g_ctx, "boundary_17_independent_source_allows_despite_depth",
                                     err == LV_OK && ri.verdict == LV_TRI_LEGAL &&
                                     ri.action == LV_AUTH_ALLOW,
                                     "err=%s verdict=%s reason=%s detail=%s",
                                     lvmps_err_name(err), lvmps_tri_name(ri.verdict),
                                     lvmps_reason_name(ri.reason),
                                     ri.diag.detail != NULL ? ri.diag.detail : "(null)");
                        } else {
                            m4_check(&g_ctx, "boundary_17_independent_source_allows_despite_depth",
                                     false, "bind err=%s detail=%s", lvmps_err_name(err),
                                     m4_diag_detail(&diag));
                        }
                    }
                }
            }
        }
    }

    return m4_finish(&g_ctx);
}

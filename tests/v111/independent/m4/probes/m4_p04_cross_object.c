/* M4-P04 跨对象修改与无隐式特权 (EU4; MPS-40/34).
 *
 * Independent public-ABI probe. Oracle: O4, D13 19.2/6.3/6.5/6.6, T5 MPS-40/34,
 * frozen kernel/auth.h + plugin/auth.h. Governed-process execution and the
 * resource-entry revision revalidation belong to M3/M5 and are recorded as
 * uncovered; this probe verifies the model/facts boundary and zero-effect
 * failure-closed behavior.
 */
#include "m4_helpers.h"

#include <stdio.h>
#include <string.h>

#define TT_A 0x3801u
#define TT_B 0x3802u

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

typedef struct xq {
    lv_cell_id subject;
    lv_cell_id target_owner;
    lv_handle target;
    uint32_t facts_tt;
    uint32_t query_flags;
    uint32_t op_flags;
    uint64_t units;
    uint64_t required_process;
    uint64_t target_revision;
    uint64_t process_version;
    uint64_t authority_ref;
    uint64_t bgen;
    uint64_t tgen;
    uint64_t pv;
    uint32_t facts_codec; /* 0 = OP_V1 */
} xq;

static lv_err cross_decide(const xq *x, lv_auth_result *res, lv_diag *diag) {
    m4_query_spec qs;
    m4_query_facts qf;
    lv_auth_query q;
    lv_err err;
    memset(&qs, 0, sizeof(qs));
    qs.subject = x->subject;
    qs.target_owner = x->target_owner;
    qs.target = x->target;
    qs.effect_kind = LV_EFFECT_STATE;
    qs.target_type = x->facts_tt;
    qs.mode = LV_MODE_RESTRICTED;
    qs.units = x->units;
    qs.binding_gen = x->bgen;
    qs.task_gen = x->tgen;
    qs.view_epoch = 1u;
    qs.policy_version = x->pv;
    qs.target_object_id = UINT64_C(0x5001);
    qs.target_revision = x->target_revision;
    qs.required_process = x->required_process;
    qs.process_version = x->process_version;
    qs.authority_ref = x->authority_ref;
    qs.op_flags = x->op_flags;
    qs.flags = x->query_flags;
    memset(res, 0, sizeof(*res));
    err = m4_query_make_facts(&g_fx, &qs, &qf, diag);
    if (err != LV_OK) return err;
    memset(&q, 0, sizeof(q));
    err = m4_query_make(&g_fx, &qs, &qf, &q, diag);
    if (err != LV_OK) return err;
    if (x->facts_codec != 0u) q.facts_codec = x->facts_codec;
    return g_fx.model->decide(g_fx.model->ctx, &q, res, diag);
}

static xq xq_base(lv_cell_id subject, lv_cell_id owner, lv_handle target,
                  uint64_t bgen, uint64_t tgen, uint64_t pv) {
    xq x;
    memset(&x, 0, sizeof(x));
    x.subject = subject; x.target_owner = owner; x.target = target;
    x.facts_tt = TT_A; x.query_flags = LV_AUTH_QUERY_FLAG_CROSS_OBJECT;
    x.op_flags = LV_AUTH_OP_FLAG_CROSS_OBJECT | LV_AUTH_OP_FLAG_REQUIRE_PROCESS
                 | LV_AUTH_OP_FLAG_REVISION_BOUND | LV_AUTH_OP_FLAG_TARGET_OWNER_KNOWN;
    x.units = 10u;
    x.required_process = UINT64_C(0x9001);
    x.target_revision = 1u;
    x.process_version = 2u;
    x.authority_ref = UINT64_C(0x7001);
    x.bgen = bgen; x.tgen = tgen; x.pv = pv;
    return x;
}

int main(void) {
    lv_diag diag;
    lv_cell_id root, r2, c, c2, m, m0, owner_other;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[2];
    lv_allow_entry cta[1];
    lv_auth_grant g = {0};
    lv_auth_local_binding b;
    lv_binding_record auth_dom;
    lv_handle hA, hB;
    lv_auth_result res;
    m4_grant_spec gs;
    xq x;
    lv_err err;
    int ok;

    m4_init(&g_ctx, "M4-P04", "real-abi");
    memset(&diag, 0, sizeof(diag));
    err = m4_fx_start(&g_fx, NULL, &diag);
    m4_check(&g_ctx, "boot_resolve_ops", err == LV_OK && g_fx.model != NULL,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || g_fx.model == NULL) return m4_finish(&g_ctx);

    err = m4_fx_make_root(&g_fx, 1000u, 8u, &root, &diag);
    if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&g_fx, root, &auth_dom, &diag);
    if (err == LV_OK) err = m4_fx_make_root(&g_fx, 1000u, 8u, &r2, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &c, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &c2, &diag);
    /* meta/role-identity cell: roles bits set, no grant, no B */
    if (err == LV_OK) {
        lv_cell_spec sp;
        memset(&sp, 0, sizeof(sp));
        sp.parent = root; sp.mode = LV_MODE_RESTRICTED; sp.roles = 0xFFFFFFFFu;
        sp.max_inflight = 4u; sp.quota_units = 100u;
        err = lvmps_cell_core_add(g_fx.cells, &sp, &m0);
        if (err == LV_OK) err = m4_fx_activate_cell(&g_fx, m0, &diag);
        m = m0;
    }
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_A, LV_MODE_RESTRICTED, &hA, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_B, LV_MODE_RESTRICTED, &hB, &diag);
    m4_check(&g_ctx, "setup_cells_targets", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);
    owner_other = r2;

    cp[0] = m4_allow(LV_EFFECT_STATE, TT_A, 0u);
    cp[1] = m4_allow(LV_EFFECT_STATE, TT_B, 0u);
    cta[0] = m4_allow(LV_EFFECT_STATE, TT_A, 20u);
    err = m4_fx_install_p(&g_fx, cp, 2u, 0u, &p, &diag);
    m4_check(&g_ctx, "P_installed", err == LV_OK, "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    memset(&gs, 0, sizeof(gs));
    gs.subject = c; gs.instance = c; gs.resource_owner = root;
    gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
    gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
    gs.ct = cta; gs.ct_count = 1u;
    memset(&g, 0, sizeof(g)); g.struct_size = (uint32_t)sizeof(g);
    err = issue_grant(&gs, &g, &diag);
    m4_check(&g_ctx, "cross_grant_issued", err == LV_OK && g.grant_id != 0u,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    err = m4_fx_task_bind(&g_fx, c, c, g.grant_id, g.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_RESTRICTED, &b, &diag);
    m4_check(&g_ctx, "cross_B_bound", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));

    /* ---- A. positive: non-owner with grant + governed process may modify ---- */
    x = xq_base(c, root, hA, 1u, 1u, b.policy_version);
    err = cross_decide(&x, &res, &diag);
    m4_check(&g_ctx, "non_owner_cross_object_with_grant_and_process_allowed",
             err == LV_OK && res.verdict == LV_TRI_LEGAL && res.action == LV_AUTH_ALLOW,
             "err=%s verdict=%s action=%u reason=%s detail=%s", lvmps_err_name(err),
             lvmps_tri_name(res.verdict), res.action, lvmps_reason_name(res.reason),
             m4_diag_detail(&diag));
    /* target owner may differ (pass-through; no owner-only hard rule) */
    {
        xq x2 = x;
        x2.target_owner = owner_other;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "target_owner_passthrough_not_owner_only",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    }
    /* same authorized actor without process metadata is denied (control) */
    {
        xq x2 = x;
        x2.required_process = 0u;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_object_require_process_missing_denied",
                 err == LV_OK && res.verdict == LV_TRI_PROBLEM && res.action == LV_AUTH_DENY
                 && res.reason == LV_REASON_AUTH_DENIED,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    }

    /* ---- B. no authorization / no implicit privilege ---- */
    {
        /* c2 has no grant and no B */
        xq x2 = xq_base(c2, root, hA, 1u, 1u, 1u);
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_object_without_authorization_not_legal",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s action=%u reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), res.action, lvmps_reason_name(res.reason),
                 m4_diag_detail(&diag));
        /* meta/role identity cell (all role bits set) without authorization */
        x2 = xq_base(m, root, hA, 1u, 1u, 1u);
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "meta_role_identity_no_implicit_permission",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* root domain-owner cell itself without B: no kernel/owner implicit privilege */
        x2 = xq_base(root, root, hA, 1u, 1u, 1u);
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "kernel_or_owner_identity_no_implicit_permission",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    }
    /* ---- C. facts / process / revision fail-closed matrix ---- */
    {
        /* missing required process even though authorized -> process_required */
        xq x2 = x;
        x2.required_process = 0u;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_require_process_zero_denied_process_required",
                 err == LV_OK && res.verdict == LV_TRI_PROBLEM
                 && res.reason == LV_REASON_AUTH_DENIED,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* REVISION_BOUND with revision 0 -> not legal (missing coverage/facts) */
        x2 = x;
        x2.target_revision = 0u;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_revision_bound_zero_fail_closed",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* query CROSS_OBJECT without OP CROSS_OBJECT -> inconsistent, fail closed */
        x2 = x;
        x2.op_flags &= ~(uint32_t)LV_AUTH_OP_FLAG_CROSS_OBJECT;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_query_flag_without_op_flag_fail_closed",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* OP CROSS_OBJECT without query flag -> inconsistent, fail closed */
        x2 = x;
        x2.query_flags = 0u;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_op_flag_without_query_flag_fail_closed",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* unknown OP flags -> fail closed */
        x2 = x;
        x2.op_flags |= 0x8000u;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_unknown_op_flags_fail_closed",
                 err != LV_OK || (res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW),
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* unknown facts codec -> fail closed */
        x2 = x;
        x2.facts_codec = 99u;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_unknown_facts_codec_fail_closed",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* target type mismatch: facts says TT_A but handle is TT_B */
        x2 = x;
        x2.target = hB;
        x2.facts_tt = TT_A;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_target_type_mismatch_fail_closed",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* coverage: target type outside grant Ct (TT_B) -> no valid source */
        x2 = x;
        x2.target = hB;
        x2.facts_tt = TT_B;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_object_out_of_grant_scope_not_legal",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* units over grant entry limit (20) -> denied */
        x2 = x;
        x2.units = 21u;
        err = cross_decide(&x2, &res, &diag);
        m4_check(&g_ctx, "cross_object_over_units_denied",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* facts field inconsistency: facts.policy_version != query policy -> deny or fail closed */
        x2 = x;
        /* build via direct facts override is complex; leave to P03/P06 policy tests */
    }

    ok = 0;
    (void)ok;
    return m4_finish(&g_ctx);
}

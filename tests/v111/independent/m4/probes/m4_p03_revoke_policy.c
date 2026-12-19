/* M4-P03 撤销/到期/响应期限/策略版本/决策计划/前驱版本 (EU3; MPS-33/40/46).
 *
 * Independent public-ABI probe. Oracle: O3, D13 6.6/7/8.3/19.2, T5
 * MPS-33/40/46, frozen kernel/auth.h. In-flight settlement/effects belong to
 * M6a and are recorded as uncovered; this probe verifies the authorization
 * boundary and record-level convergence fields.
 */
#include "m4_helpers.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define TT_A 0x3701u
#define TT_B 0x3702u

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

static lv_err decide_at(lv_cell_id subject, lv_handle target, uint32_t tt,
                        uint64_t bgen, uint64_t tgen, uint64_t pv,
                        const lv_mono_time *at, lv_auth_result *res, lv_diag *diag) {
    m4_query_spec qs;
    m4_query_facts qf;
    lv_auth_query q;
    lv_err err;
    memset(&qs, 0, sizeof(qs));
    qs.subject = subject; qs.target_owner = (lv_cell_id){M4_FX_REALM, 0x10, 1u};
    qs.target = target; qs.effect_kind = LV_EFFECT_NONE; qs.target_type = tt;
    qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
    qs.binding_gen = bgen; qs.task_gen = tgen; qs.view_epoch = 1u; qs.policy_version = pv;
    memset(res, 0, sizeof(*res));
    memset(&qf, 0, sizeof(qf));
    err = m4_query_make_facts(&g_fx, &qs, &qf, diag);
    if (err != LV_OK) return err;
    memset(&q, 0, sizeof(q));
    err = m4_query_make(&g_fx, &qs, &qf, &q, diag);
    if (err != LV_OK) return err;
    if (at != NULL) q.now = *at;
    return g_fx.model->decide(g_fx.model->ctx, &q, res, diag);
}

static lv_binding_revoke_spec revspec(lv_cell_id cell, uint64_t hash, uint32_t authority) {
    lv_binding_revoke_spec s;
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.revoker_cell = cell;
    s.revoker_id_hash = hash;
    s.authority = authority;
    s.reason = LV_REASON_AUTH_DENIED;
    return s;
}

int main(void) {
    lv_diag diag;
    lv_cell_id root, t1, t2, t3, t4, owner;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[2];
    lv_allow_entry cta[1];
    lv_auth_grant g1, gexp, gold, gnew, grev, out;
    lv_auth_local_binding b1, b2, b3, b4, bx;
    lv_binding_record auth_dom;
    lv_handle hA, hB;
    lv_mono_time now;
    lv_auth_result res;
    lv_auth_policy_spec ps;
    lv_auth_policy_info pi0, pi1;
    lv_auth_decision_plan plan0, plan1;
    m4_grant_spec gs;
    lv_err err;
    int save = 0;

    m4_init(&g_ctx, "M4-P03", "real-abi");
    memset(&diag, 0, sizeof(diag));
    err = m4_fx_start(&g_fx, NULL, &diag);
    m4_check(&g_ctx, "boot_resolve_ops", err == LV_OK && g_fx.model != NULL,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || g_fx.model == NULL) return m4_finish(&g_ctx);

    err = m4_fx_make_root(&g_fx, 1000u, 8u, &root, &diag);
    if (err == LV_OK) err = m4_fx_bind_default_auth_domain(&g_fx, root, &auth_dom, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &t1, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &t2, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &t3, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &t4, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_A, LV_MODE_RESTRICTED, &hA, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_B, LV_MODE_RESTRICTED, &hB, &diag);
    if (err == LV_OK) err = m4_fx_now(&g_fx, &now);
    m4_check(&g_ctx, "setup_cells_targets_clock", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);
    owner = root;
    cp[0] = m4_allow(LV_EFFECT_NONE, TT_A, 0u);
    cp[1] = m4_allow(LV_EFFECT_NONE, TT_B, 0u);
    cta[0] = m4_allow(LV_EFFECT_NONE, TT_A, 10u);
    err = m4_fx_install_p(&g_fx, cp, 2u, 0u, &p, &diag);
    m4_check(&g_ctx, "P_installed", err == LV_OK, "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));

    /* ---- A. revocation authority / CAS / terminal / pinned-deny ---- */
    memset(&gs, 0, sizeof(gs));
    gs.subject = t1; gs.instance = t1; gs.resource_owner = owner;
    gs.issuer_cell = owner; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
    gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
    gs.ct = cta; gs.ct_count = 1u;
    gs.response_deadline_ns = now.ns + 60000000000ull;
    gs.boot_gen = now.boot_generation;
    err = issue_grant(&gs, &g1, &diag);
    m4_check(&g_ctx, "grant_with_response_deadline_issued",
             err == LV_OK && g1.response_deadline.ns == gs.response_deadline_ns,
             "err=%s rdl=%llu detail=%s", lvmps_err_name(err),
             (unsigned long long)g1.response_deadline.ns, m4_diag_detail(&diag));
    {
        lv_auth_grant got;
        memset(&got, 0, sizeof(got)); got.struct_size = (uint32_t)sizeof(got);
        err = g_fx.model->grant_get(g_fx.model->ctx, g1.grant_id, g1.auth_version, &got, &diag);
        m4_check(&g_ctx, "grant_get_exposes_response_deadline",
                 err == LV_OK && got.response_deadline.ns == gs.response_deadline_ns,
                 "err=%s rdl=%llu want=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)got.response_deadline.ns,
                 (unsigned long long)gs.response_deadline_ns, m4_diag_detail(&diag));
    }
    err = m4_fx_task_bind(&g_fx, t1, t1, g1.grant_id, g1.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_RESTRICTED, &b1, &diag);
    m4_check(&g_ctx, "t1_B_bound", err == LV_OK, "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    err = decide_at(t1, hA, TT_A, 1u, 1u, b1.policy_version, NULL, &res, &diag);
    m4_check(&g_ctx, "before_revoke_allowed", res.verdict == LV_TRI_LEGAL,
             "err=%s verdict=%s", lvmps_err_name(err), lvmps_tri_name(res.verdict));
    {
        lv_binding_revoke_spec bad = revspec(t2, UINT64_C(0x9999), LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        err = g_fx.model->grant_revoke(g_fx.model->ctx, g1.grant_id, g1.auth_version, &bad, &diag);
        m4_check(&g_ctx, "revoke_unauthorized_rejected",
                 err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OWNER_MISMATCH
                 && diag.detail != NULL && strcmp(diag.detail, "auth.revoke_unauthorized") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        err = g_fx.model->grant_revoke(g_fx.model->ctx, g1.grant_id, g1.auth_version + 3u,
                                       &(lv_binding_revoke_spec){0}, &diag);
        m4_check(&g_ctx, "revoke_invalid_args_or_cas_rejected", err != LV_OK,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        {
            lv_binding_revoke_spec rs = revspec(owner, M4_RESOURCE_OWNER_HASH, LV_BINDING_AUTHORITY_DOMAIN_OWNER);
            err = g_fx.model->grant_revoke(g_fx.model->ctx, g1.grant_id, g1.auth_version + 3u, &rs, &diag);
            m4_check(&g_ctx, "revoke_cas_mismatch_rejected",
                     err == LV_E_CONSTRAINT_CHANGED && diag.reason == LV_REASON_VERSION_MISMATCH
                     && diag.detail != NULL && strcmp(diag.detail, "auth.version_changed") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            /* authorized revoke */
            err = g_fx.model->grant_revoke(g_fx.model->ctx, g1.grant_id, g1.auth_version, &rs, &diag);
            m4_check(&g_ctx, "revoke_authorized_ok", err == LV_OK, "err=%s detail=%s",
                     lvmps_err_name(err), m4_diag_detail(&diag));
            /* pinned revoked grant is explicit deny */
            err = decide_at(t1, hA, TT_A, 1u, 1u, b1.policy_version, NULL, &res, &diag);
            m4_check(&g_ctx, "revoked_pinned_grant_denied",
                     err == LV_OK && res.verdict == LV_TRI_PROBLEM
                     && res.reason == LV_REASON_AUTH_DENIED,
                     "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
            /* grant_get reports revoked */
            {
                lv_auth_grant got;
                memset(&got, 0, sizeof(got)); got.struct_size = (uint32_t)sizeof(got);
                err = g_fx.model->grant_get(g_fx.model->ctx, g1.grant_id, 1u, &got, &diag);
                m4_check(&g_ctx, "grant_get_revoked_reports_grant_revoked",
                         err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE
                         && diag.detail != NULL && strcmp(diag.detail, "auth.grant_revoked") == 0
                         && (got.flags & LV_AUTH_GRANT_FLAG_REVOKED) != 0u,
                         "err=%s reason=%s detail=%s flags=%x", lvmps_err_name(err),
                         lvmps_reason_name(diag.reason), m4_diag_detail(&diag), got.flags);
            }
            /* revoked grant is terminal: cannot be superseded */
            {
                m4_grant_spec sup;
                memset(&sup, 0, sizeof(sup));
                sup.subject = t1; sup.instance = t1; sup.resource_owner = owner;
                sup.issuer_cell = owner; sup.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
                sup.issuer_hash = M4_RESOURCE_OWNER_HASH; sup.p_ref = p.snapshot_version;
                sup.predecessor_ref = g1.grant_id;
                sup.ct = cta; sup.ct_count = 1u;
                err = issue_grant(&sup, &out, &diag);
                m4_check(&g_ctx, "revoked_predecessor_cannot_be_superseded",
                         err != LV_OK, "err=%s reason=%s detail=%s", lvmps_err_name(err),
                         lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            }
        }
    }

    /* ---- B. expiry boundary + boot generation + grant_get expiry ---- */
    memset(&gs, 0, sizeof(gs));
    gs.subject = t2; gs.instance = t2; gs.resource_owner = owner;
    gs.issuer_cell = owner; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
    gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
    gs.ct = cta; gs.ct_count = 1u;
    (void)m4_fx_now(&g_fx, &now);
    gs.expires_ns = now.ns + 600000000ull; /* +600ms: sleep past expiry */
    gs.boot_gen = now.boot_generation;
    err = issue_grant(&gs, &gexp, &diag);
    m4_check(&g_ctx, "expiring_grant_issued", err == LV_OK && gexp.expires_at.ns == gs.expires_ns,
             "err=%s exp=%llu detail=%s", lvmps_err_name(err),
             (unsigned long long)gexp.expires_at.ns, m4_diag_detail(&diag));
    err = m4_fx_task_bind(&g_fx, t2, t2, gexp.grant_id, gexp.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_RESTRICTED, &b2, &diag);
    m4_check(&g_ctx, "t2_B_bound", err == LV_OK, "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    err = decide_at(t2, hA, TT_A, 1u, 1u, b2.policy_version, NULL, &res, &diag);
    m4_check(&g_ctx, "expiry_before_boundary_allowed", err == LV_OK && res.verdict == LV_TRI_LEGAL,
             "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    {
        struct timespec ts;
        ts.tv_sec = 0; ts.tv_nsec = 750000000L; /* 750ms > 600ms expiry */
        (void)nanosleep(&ts, NULL);
    }
    err = decide_at(t2, hA, TT_A, 1u, 1u, b2.policy_version, NULL, &res, &diag);
    m4_check(&g_ctx, "expiry_after_boundary_denied",
             err == LV_OK && res.verdict == LV_TRI_PROBLEM && res.action == LV_AUTH_DENY
             && res.reason == LV_REASON_AUTH_DENIED,
             "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    /* grant_get at clock past expiry */
    {
        lv_auth_grant got;
        memset(&got, 0, sizeof(got)); got.struct_size = (uint32_t)sizeof(got);
        err = g_fx.model->grant_get(g_fx.model->ctx, gexp.grant_id, gexp.auth_version, &got, &diag);
        m4_check(&g_ctx, "grant_get_expired_reports_grant_expired",
                 err == LV_E_LEASE_EXPIRED && diag.reason == LV_REASON_LEASE_EXPIRED
                 && diag.detail != NULL && strcmp(diag.detail, "auth.grant_expired") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    }
    /* cross boot generation: grant issued on a different clock basis is expired */
    {
        lv_cell_id t6;
        lv_auth_grant gxb;
        lv_auth_local_binding b6;
        err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &t6, &diag);
        if (err == LV_OK) {
            memset(&gs, 0, sizeof(gs));
            gs.subject = t6; gs.instance = t6; gs.resource_owner = owner;
            gs.issuer_cell = owner; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
            gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
            gs.ct = cta; gs.ct_count = 1u;
            gs.expires_ns = now.ns + 3600000000000ull;
            gs.boot_gen = now.boot_generation + 1u; /* different boot generation */
            err = issue_grant(&gs, &gxb, &diag);
        }
        if (err == LV_OK) {
            err = m4_fx_task_bind(&g_fx, t6, t6, gxb.grant_id, gxb.auth_version, p.snapshot_version,
                                  1u, 1u, LV_MODE_RESTRICTED, &b6, &diag);
        }
        if (err == LV_OK) {
            err = decide_at(t6, hA, TT_A, 1u, 1u, b6.policy_version, NULL, &res, &diag);
        }
        /* A grant issued on a different boot-generation clock basis is expired:
         * task_bind fails closed with E_LEASE_EXPIRED/auth.grant_expired (or a
         * decision would deny it). */
        m4_check(&g_ctx, "expiry_cross_boot_generation_denied",
                 (err == LV_E_LEASE_EXPIRED && diag.detail != NULL
                  && strcmp(diag.detail, "auth.grant_expired") == 0)
                 || (err == LV_OK && res.verdict == LV_TRI_PROBLEM
                     && res.reason == LV_REASON_AUTH_DENIED),
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    }

    /* ---- C. supersede: new version, old stale, old B denied, rebind allowed ---- */
    memset(&gs, 0, sizeof(gs));
    gs.subject = t3; gs.instance = t3; gs.resource_owner = owner;
    gs.issuer_cell = owner; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
    gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
    gs.ct = cta; gs.ct_count = 1u;
    err = issue_grant(&gs, &gold, &diag);
    m4_check(&g_ctx, "gold_issued", err == LV_OK, "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    err = m4_fx_task_bind(&g_fx, t3, t3, gold.grant_id, gold.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_RESTRICTED, &b3, &diag);
    m4_check(&g_ctx, "t3_B_bound", err == LV_OK, "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    {
        m4_grant_spec sup;
        lv_auth_grant got;
        memset(&sup, 0, sizeof(sup));
        sup.subject = t3; sup.instance = t3; sup.resource_owner = owner;
        sup.issuer_cell = owner; sup.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        sup.issuer_hash = M4_RESOURCE_OWNER_HASH; sup.p_ref = p.snapshot_version;
        sup.predecessor_ref = gold.grant_id; sup.predecessor_ref = gold.grant_id;
        sup.ct = cta; sup.ct_count = 1u;
        err = issue_grant(&sup, &gnew, &diag);
        m4_check(&g_ctx, "supersede_creates_new_version_same_grant_id",
                 err == LV_OK && gnew.grant_id == gold.grant_id
                 && gnew.auth_version == gold.auth_version + 1u,
                 "err=%s id=%llu/%llu ver=%llu/%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)gold.grant_id, (unsigned long long)gnew.grant_id,
                 (unsigned long long)gold.auth_version, (unsigned long long)gnew.auth_version,
                 m4_diag_detail(&diag));
        memset(&got, 0, sizeof(got)); got.struct_size = (uint32_t)sizeof(got);
        err = g_fx.model->grant_get(g_fx.model->ctx, gold.grant_id, gold.auth_version, &got, &diag);
        m4_check(&g_ctx, "old_version_get_reports_grant_stale",
                 err == LV_E_CONSTRAINT_CHANGED && diag.reason == LV_REASON_VERSION_MISMATCH
                 && diag.detail != NULL && strcmp(diag.detail, "auth.grant_stale") == 0
                 && (got.flags & LV_AUTH_GRANT_FLAG_SUPERSEDED) != 0u,
                 "err=%s reason=%s detail=%s flags=%x", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag), got.flags);
        /* old B pinned to old version -> denied */
        err = decide_at(t3, hA, TT_A, 1u, 1u, b3.policy_version, NULL, &res, &diag);
        m4_check(&g_ctx, "old_pinned_version_denied_after_supersede",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s status=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason),
                 lvmps_err_name(res.status), m4_diag_detail(&diag));
        /* rebind to new version -> allowed */
        err = m4_fx_task_bind(&g_fx, t3, t3, gnew.grant_id, gnew.auth_version, p.snapshot_version,
                              2u, 1u, LV_MODE_RESTRICTED, &bx, &diag);
        m4_check(&g_ctx, "rebind_to_superseding_version_ok", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        err = decide_at(t3, hA, TT_A, 2u, 1u, bx.policy_version, NULL, &res, &diag);
        m4_check(&g_ctx, "new_version_allows_after_supersede",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    }

    /* ---- D. policy versions + decision plan staleness/recompile ---- */
    {
        uint64_t h1 = UINT64_C(0xA11CE001), h2 = UINT64_C(0xA11CE002);
        memset(&ps, 0, sizeof(ps));
        ps.struct_size = (uint32_t)sizeof(ps);
        ps.policy_version = 1u;
        ps.content_hash = h1;
        memset(&pi0, 0, sizeof(pi0)); pi0.struct_size = (uint32_t)sizeof(pi0);
        err = g_fx.model->policy_install(g_fx.model->ctx, &ps, &pi0, &diag);
        m4_check(&g_ctx, "policy_install_v1_generation",
                 err == LV_OK && pi0.policy_version == 1u && pi0.policy_generation == 1u,
                 "err=%s gen=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)pi0.policy_generation, m4_diag_detail(&diag));
        /* idempotent same version + same hash */
        memset(&pi1, 0, sizeof(pi1)); pi1.struct_size = (uint32_t)sizeof(pi1);
        err = g_fx.model->policy_install(g_fx.model->ctx, &ps, &pi1, &diag);
        m4_check(&g_ctx, "policy_install_same_version_same_hash_idempotent",
                 err == LV_OK && pi1.policy_generation == pi0.policy_generation,
                 "err=%s gen=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)pi1.policy_generation, m4_diag_detail(&diag));
        /* same version + different hash -> conflict */
        ps.content_hash = h2;
        memset(&pi1, 0, sizeof(pi1)); pi1.struct_size = (uint32_t)sizeof(pi1);
        err = g_fx.model->policy_install(g_fx.model->ctx, &ps, &pi1, &diag);
        m4_check(&g_ctx, "policy_install_same_version_diff_hash_conflict",
                 err == LV_E_TYPE_MISMATCH && diag.reason == LV_REASON_VERSION_MISMATCH
                 && diag.detail != NULL && strcmp(diag.detail, "auth.policy_conflict") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));

        /* issue grant + bind B under policy 1 */
        memset(&gs, 0, sizeof(gs));
        gs.subject = t4; gs.instance = t4; gs.resource_owner = owner;
        gs.issuer_cell = owner; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cta; gs.ct_count = 1u;
        err = issue_grant(&gs, &grev, &diag);
        m4_check(&g_ctx, "t4_grant_issued", err == LV_OK, "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        err = m4_fx_task_bind(&g_fx, t4, t4, grev.grant_id, grev.auth_version, p.snapshot_version,
                              1u, 1u, LV_MODE_RESTRICTED, &b4, &diag);
        m4_check(&g_ctx, "t4_B_bound_under_policy1",
                 err == LV_OK && b4.policy_version == 1u && b4.plan_version != 0u,
                 "err=%s pv=%llu plv=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)b4.policy_version, (unsigned long long)b4.plan_version,
                 m4_diag_detail(&diag));
        memset(&plan0, 0, sizeof(plan0)); plan0.struct_size = (uint32_t)sizeof(plan0);
        err = g_fx.model->plan_get(g_fx.model->ctx, &t4, &plan0, &diag);
        m4_check(&g_ctx, "plan_get_matches_bound_plan",
                 err == LV_OK && plan0.plan_version == b4.plan_version
                 && plan0.policy_version == 1u,
                 "err=%s plv=%llu pv=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)plan0.plan_version, (unsigned long long)plan0.policy_version,
                 m4_diag_detail(&diag));
        err = decide_at(t4, hA, TT_A, 1u, 1u, b4.policy_version, NULL, &res, &diag);
        m4_check(&g_ctx, "decide_allowed_under_policy1", err == LV_OK && res.verdict == LV_TRI_LEGAL,
                 "err=%s verdict=%s reason=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));

        /* install policy 2 -> old plan/B stale; old permit never rides new policy */
        ps.policy_version = 2u; ps.content_hash = h2;
        memset(&pi1, 0, sizeof(pi1)); pi1.struct_size = (uint32_t)sizeof(pi1);
        err = g_fx.model->policy_install(g_fx.model->ctx, &ps, &pi1, &diag);
        m4_check(&g_ctx, "policy_install_v2_advances_generation",
                 err == LV_OK && pi1.policy_version == 2u && pi1.policy_generation == 2u,
                 "err=%s gen=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)pi1.policy_generation, m4_diag_detail(&diag));
        err = decide_at(t4, hA, TT_A, 1u, 1u, b4.policy_version, NULL, &res, &diag);
        m4_check(&g_ctx, "old_B_stale_after_policy_install",
                 err == LV_OK && res.status == LV_E_CONSTRAINT_CHANGED
                 && res.verdict != LV_TRI_LEGAL,
                 "err=%s verdict=%s status=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_err_name(res.status),
                 lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* plan_compile redecides under new policy */
        memset(&plan1, 0, sizeof(plan1)); plan1.struct_size = (uint32_t)sizeof(plan1);
        err = g_fx.model->plan_compile(g_fx.model->ctx, &t4, &plan1, &diag);
        m4_check(&g_ctx, "plan_compile_redecides_under_new_policy",
                 err == LV_OK && plan1.plan_version > plan0.plan_version
                 && plan1.policy_version == 2u,
                 "err=%s plv=%llu->%llu pv=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)plan0.plan_version, (unsigned long long)plan1.plan_version,
                 (unsigned long long)plan1.policy_version, m4_diag_detail(&diag));
        /* fetch B (updated by plan_compile) and decide under policy 2 */
        {
            lv_auth_local_binding bnew;
            memset(&bnew, 0, sizeof(bnew)); bnew.struct_size = (uint32_t)sizeof(bnew);
            err = g_fx.model->task_get_binding(g_fx.model->ctx, &t4, &bnew, &diag);
            m4_check(&g_ctx, "task_get_binding_after_plan_compile",
                     err == LV_OK && bnew.policy_version == 2u
                     && bnew.plan_version == plan1.plan_version,
                     "err=%s pv=%llu plv=%llu detail=%s", lvmps_err_name(err),
                     (unsigned long long)bnew.policy_version,
                     (unsigned long long)bnew.plan_version, m4_diag_detail(&diag));
            if (err == LV_OK) {
                err = decide_at(t4, hA, TT_A, 1u, 1u, bnew.policy_version, NULL, &res, &diag);
                m4_check(&g_ctx, "decide_allowed_after_plan_compile_policy2",
                         err == LV_OK && res.verdict == LV_TRI_LEGAL,
                         "err=%s verdict=%s status=%s reason=%s detail=%s", lvmps_err_name(err),
                         lvmps_tri_name(res.verdict), lvmps_err_name(res.status),
                         lvmps_reason_name(res.reason), m4_diag_detail(&diag));
            }
        }
        /* policy decrease refused */
        ps.policy_version = 1u; ps.content_hash = h1;
        memset(&pi1, 0, sizeof(pi1)); pi1.struct_size = (uint32_t)sizeof(pi1);
        err = g_fx.model->policy_install(g_fx.model->ctx, &ps, &pi1, &diag);
        m4_check(&g_ctx, "policy_install_decrease_refused",
                 err == LV_E_CONSTRAINT_CHANGED && diag.reason == LV_REASON_VERSION_MISMATCH
                 && diag.detail != NULL && strcmp(diag.detail, "auth.version_changed") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        /* plan_get for a subject without B -> plan_missing / binding missing */
        {
            lv_cell_id t5;
            lv_auth_decision_plan pn;
            err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &t5, &diag);
            if (err == LV_OK) {
                memset(&pn, 0, sizeof(pn)); pn.struct_size = (uint32_t)sizeof(pn);
                err = g_fx.model->plan_get(g_fx.model->ctx, &t5, &pn, &diag);
            }
            m4_check(&g_ctx, "plan_get_missing_plan_rejected",
                     err != LV_OK, "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        }
    }

    (void)save;
    return m4_finish(&g_ctx);
}

/* M4-P01 内核默认模型 P/T/B/L 与签发不越权 (EU1; MPS-33/40/39).
 *
 * Independent public-ABI probe. Oracle: O1, D13 6.1/6.2/6.6/19.2, T5
 * MPS-33/40, frozen kernel/auth.h + kernel/binding.h. No implementation
 * expected table is used.
 */
#include "m4_helpers.h"

#include <stdio.h>
#include <string.h>

#define TT_A 0x3001u
#define TT_B 0x3002u
#define TT_X 0x3009u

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

static int p_reject(const char *tag, lv_err err, lv_err want_err, lv_reason want_reason,
                    const char *want_detail, const lv_diag *diag) {
    int ok = (err == want_err) && (diag == NULL || diag->reason == want_reason);
    if (want_detail != NULL && diag != NULL && diag->detail != NULL) {
        ok = ok && (strcmp(diag->detail, want_detail) == 0);
    } else if (want_detail != NULL && diag != NULL && diag->detail == NULL) {
        ok = 0;
    }
    m4_check(&g_ctx, tag, ok, "err=%s(%d) reason=%s(%d) detail=%s want=%s/%s/%s",
             lvmps_err_name(err), (int)err,
             diag != NULL ? lvmps_reason_name(diag->reason) : "?",
             diag != NULL ? (int)diag->reason : -1,
             m4_diag_detail(diag), lvmps_err_name(want_err),
             lvmps_reason_name(want_reason), want_detail != NULL ? want_detail : "(any)");
    return ok;
}

int main(void) {
    lv_diag diag;
    lv_cell_id root, task, task2, task3, root2, m1task;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[2];
    lv_auth_grant ga, gd, gk, gempty, gpar, gdel;
    lv_auth_grant out;
    lv_binding_record auth_dom;
    lv_auth_local_binding b, b2;
    lv_handle target, target_x;
    m4_query_spec qs;
    lv_auth_result res;
    lv_err err;
    int ok;

    m4_init(&g_ctx, "M4-P01", "real-abi");
    memset(&diag, 0, sizeof(diag));
    err = m4_fx_start(&g_fx, NULL, &diag);
    m4_check(&g_ctx, "boot_resolve_model_and_mode_ops",
             err == LV_OK && g_fx.model != NULL && g_fx.mode != NULL,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || g_fx.model == NULL || g_fx.mode == NULL) {
        return m4_finish(&g_ctx);
    }
    err = m4_fx_setup_gate_type(&g_fx, TT_A, &diag);
    m4_check(&g_ctx, "gate_type_checker_view_setup", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));

    /* Setup: root R, domain AuthBinding (explicit kernel default), task T. */
    err = m4_fx_make_root(&g_fx, 1000u, 8u, &root, &diag);
    m4_check(&g_ctx, "root_cell_created_restricted", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    err = m4_fx_bind_default_auth_domain(&g_fx, root, &auth_dom, &diag);
    m4_check(&g_ctx, "explicit_kernel_default_auth_binding_domain",
             err == LV_OK && auth_dom.record_generation >= 1u && auth_dom.content_hash != 0u
             && auth_dom.u.auth.auth_kind == LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT,
             "err=%s gen=%llu hash=%llx detail=%s", lvmps_err_name(err),
             (unsigned long long)auth_dom.record_generation,
             (unsigned long long)auth_dom.content_hash, m4_diag_detail(&diag));
    err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &task, &diag);
    m4_check(&g_ctx, "task_cell_created_restricted", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &task2, &diag);
    m4_check(&g_ctx, "task2_cell_created", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &task3, &diag);
    m4_check(&g_ctx, "task3_cell_created", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));

    /* P: install capability snapshot with Cp and a param ceiling. */
    cp[0] = m4_allow(LV_EFFECT_STATE, TT_A, 0u);
    cp[1] = m4_allow(LV_EFFECT_STATE, TT_B, 0u);
    err = m4_fx_install_p(&g_fx, cp, 2u, 50u, &p, &diag);
    m4_check(&g_ctx, "P_install_assigns_version_and_hash",
             err == LV_OK && p.snapshot_version != 0u && p.content_hash != 0u
             && p.cp_count == 2u && p.param_limit_units == 50u,
             "err=%s ver=%llu hash=%llx cp=%u detail=%s", lvmps_err_name(err),
             (unsigned long long)p.snapshot_version, (unsigned long long)p.content_hash,
             p.cp_count, m4_diag_detail(&diag));
    {
        lv_auth_capability_snapshot got;
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        err = g_fx.model->capability_get(g_fx.model->ctx, p.snapshot_version, &got, &diag);
        m4_check(&g_ctx, "P_get_exact_version_fields",
                 err == LV_OK && got.snapshot_version == p.snapshot_version
                 && got.content_hash == p.content_hash && got.cp_count == 2u
                 && got.param_limit_units == 50u && got.cp != NULL,
                 "err=%s ver=%llu hash=%llx", lvmps_err_name(err),
                 (unsigned long long)got.snapshot_version, (unsigned long long)got.content_hash);
        err = g_fx.model->capability_get(g_fx.model->ctx, 0xDEADBEEFull, &got, &diag);
        p_reject("P_get_unknown_refused", err, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                 "auth.cp_unknown", &diag);
    }
    {
        /* Empty Cp is an explicitly empty capability range, never unlimited. */
        lv_auth_capability_snapshot pe;
        memset(&pe, 0, sizeof(pe));
        pe.struct_size = (uint32_t)sizeof(pe);
        err = g_fx.model->capability_install(g_fx.model->ctx, (const lv_auth_capability_snapshot *)&(lv_auth_capability_snapshot){
                 .struct_size = (uint32_t)sizeof(lv_auth_capability_snapshot),
                 .cp_count = 0u, .cp_format = LVMPS_ALLOW_ENTRY_FORMAT_M1,
                 .type_content_hash = M4_TYPE_HASH, .impl_version = M4_IMPL_VERSION,
                 .compiled_rule_version = M4_RULE_VERSION, .cp_view_id = 1u,
                 .cp_view_version = 1u, .source_ref = 1u }, &pe, &diag);
        m4_check(&g_ctx, "P_empty_cp_installs_explicit_empty_range", err == LV_OK && pe.snapshot_version != 0u,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        if (err == LV_OK) {
            lv_auth_grant e;
            m4_grant_spec es;
            memset(&es, 0, sizeof(es));
            es.subject = task3; es.instance = task3; es.resource_owner = root;
            es.issuer_cell = root; es.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
            es.issuer_hash = M4_RESOURCE_OWNER_HASH; es.p_ref = pe.snapshot_version;
            es.ct = cp; es.ct_count = 1u;
            err = p_issue(&es, &e, &diag);
            m4_check(&g_ctx, "P_empty_cp_rejects_grant_coverage",
                     err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        }
    }

    /* T positive: resource owner independent (ceiling from P.param_limit=50). */
    {
        m4_grant_spec gs;
        lv_allow_entry cta[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = task; gs.instance = task; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cta; gs.ct_count = 1u;
        err = p_issue(&gs, &ga, &diag);
        m4_check(&g_ctx, "T_issue_resource_owner_independent",
                 err == LV_OK && ga.grant_id != 0u && ga.auth_version == 1u
                 && ga.source_kind == LV_AUTH_SOURCE_INDEPENDENT && ga.content_hash != 0u,
                 "err=%s id=%llu ver=%llu src=%u hash=%llx detail=%s", lvmps_err_name(err),
                 (unsigned long long)ga.grant_id, (unsigned long long)ga.auth_version,
                 ga.source_kind, (unsigned long long)ga.content_hash, m4_diag_detail(&diag));
    }
    /* T positive: domain owner (same-realm root). */
    {
        m4_grant_spec gs;
        lv_allow_entry cta[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = task; gs.instance = task; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
        gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cta; gs.ct_count = 1u;
        err = p_issue(&gs, &gd, &diag);
        m4_check(&g_ctx, "T_issue_domain_owner_root_independent",
                 err == LV_OK && gd.grant_id != 0u && gd.source_kind == LV_AUTH_SOURCE_INDEPENDENT,
                 "err=%s id=%llu src=%u detail=%s", lvmps_err_name(err),
                 (unsigned long long)gd.grant_id, gd.source_kind, m4_diag_detail(&diag));
    }
    /* T positive: kernel root authority. */
    {
        m4_grant_spec gs;
        lv_allow_entry cta[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = task; gs.instance = task; gs.resource_owner = root;
        gs.issuer_cell = (lv_cell_id){0,0,0}; gs.issuer_kind = LV_AUTH_ISSUER_KERNEL;
        gs.issuer_hash = M4_ISSUER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cta; gs.ct_count = 1u;
        err = p_issue(&gs, &gk, &diag);
        m4_check(&g_ctx, "T_issue_kernel_root",
                 err == LV_OK && gk.grant_id != 0u && gk.source_kind == LV_AUTH_SOURCE_ROOT,
                 "err=%s id=%llu src=%u detail=%s", lvmps_err_name(err),
                 (unsigned long long)gk.grant_id, gk.source_kind, m4_diag_detail(&diag));
    }

    /* T negative: issuer authority / limits. */
    {
        m4_grant_spec gs;
        lv_allow_entry cta[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 0u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = task; gs.instance = task; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = 0xDEADBEEFull;
        gs.ct = cta; gs.ct_count = 1u;
        err = p_issue(&gs, &out, &diag);
        p_reject("T_reject_unknown_P", err, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                 "auth.cp_unknown", &diag);

        /* Domain owner must be a root Cell of the same realm. */
        memset(&gs, 0, sizeof(gs));
        gs.subject = task; gs.instance = task; gs.resource_owner = root;
        gs.issuer_cell = task2; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
        gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cta; gs.ct_count = 1u;
        err = p_issue(&gs, &out, &diag);
        p_reject("T_reject_non_root_domain_owner", err, LV_E_OUT_OF_SCOPE,
                 LV_REASON_OWNER_MISMATCH, "auth.issuer_unauthorized", &diag);

        /* Resource owner must equal issuer_cell. */
        memset(&gs, 0, sizeof(gs));
        gs.subject = task; gs.instance = task; gs.resource_owner = task2;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cta; gs.ct_count = 1u;
        err = p_issue(&gs, &out, &diag);
        p_reject("T_reject_resource_owner_mismatch", err, LV_E_OUT_OF_SCOPE,
                 LV_REASON_OWNER_MISMATCH, "auth.issuer_unauthorized", &diag);

        /* resource_limit smaller than entry max_units -> resource_limit. */
        memset(&gs, 0, sizeof(gs));
        {
            lv_allow_entry big[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 20u)};
            gs.subject = task; gs.instance = task; gs.resource_owner = root;
            gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
            gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
            gs.resource_limit = 10u;
            gs.ct = big; gs.ct_count = 1u;
            err = p_issue(&gs, &out, &diag);
            m4_check(&g_ctx, "T_reject_resource_limit_inflation",
                     err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE
                     && diag.detail != NULL
                     && (strcmp(diag.detail, "auth.resource_limit") == 0
                         || strcmp(diag.detail, "auth.delegation_exceeds") == 0),
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        }

        /* Ct not subset of Cp. */
        memset(&gs, 0, sizeof(gs));
        {
            lv_allow_entry outside[1] = {m4_allow(LV_EFFECT_STATE, TT_X, 0u)};
            gs.subject = task; gs.instance = task; gs.resource_owner = root;
            gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
            gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
            gs.ct = outside; gs.ct_count = 1u;
            err = p_issue(&gs, &out, &diag);
            m4_check(&g_ctx, "T_reject_ct_outside_cp",
                     err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        }
    }

    /* Parent delegation: positive and boundary rejections. */
    {
        m4_grant_spec gs;
        lv_allow_entry pct[2] = {m4_allow(LV_EFFECT_STATE, TT_A, 10u), m4_allow(LV_EFFECT_STATE, TT_B, 10u)};
        memset(&gs, 0, sizeof(gs));
        gs.subject = root; gs.instance = task; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
        gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
        gs.ct = pct; gs.ct_count = 2u;
        err = p_issue(&gs, &gpar, &diag);
        m4_check(&g_ctx, "T_issue_parent_delegable_grant", err == LV_OK && gpar.grant_id != 0u,
                 "err=%s id=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)gpar.grant_id, m4_diag_detail(&diag));

        /* positive delegated child (T2): subset + lower ceiling */
        memset(&gs, 0, sizeof(gs));
        {
            lv_allow_entry cct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 5u)};
            gs.subject = task2; gs.instance = task; gs.resource_owner = root;
            gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
            gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
            gs.parent_ref = gpar.grant_id; gs.parent_ver = gpar.auth_version;
            gs.ct = cct; gs.ct_count = 1u;
            err = p_issue(&gs, &gdel, &diag);
            m4_check(&g_ctx, "T_issue_delegated_child_subset",
                     err == LV_OK && gdel.source_kind == LV_AUTH_SOURCE_DELEGATED
                     && gdel.parent_auth_ref == gpar.grant_id,
                     "err=%s src=%u parent=%llu detail=%s", lvmps_err_name(err),
                     gdel.source_kind, (unsigned long long)gdel.parent_auth_ref, m4_diag_detail(&diag));

            /* child exceeds parent entry ceiling */
            {
                lv_allow_entry over[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 20u)};
                gs.ct = over; gs.ct_count = 1u;
                err = p_issue(&gs, &out, &diag);
                p_reject("T_reject_delegation_ceiling_exceeds_parent", err, LV_E_OUT_OF_SCOPE,
                         LV_REASON_OUT_OF_SCOPE, "auth.delegation_exceeds", &diag);
            }
            /* child outside parent Ct scope */
            {
                lv_allow_entry outside[1] = {m4_allow(LV_EFFECT_STATE, TT_X, 0u)};
                gs.ct = outside; gs.ct_count = 1u;
                err = p_issue(&gs, &out, &diag);
                p_reject("T_reject_delegation_scope_exceeds_parent", err, LV_E_OUT_OF_SCOPE,
                         LV_REASON_OUT_OF_SCOPE, "auth.delegation_exceeds", &diag);
            }
            /* parent ref missing */
            {
                lv_allow_entry cct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 5u)};
                gs.ct = cct; gs.ct_count = 1u;
                gs.parent_ref = 0xDEADBEEFull;
                err = p_issue(&gs, &out, &diag);
                p_reject("T_reject_parent_grant_missing", err, LV_E_OUT_OF_SCOPE,
                         LV_REASON_MISSING_COVERAGE, "auth.parent_grant_missing", &diag);
            }
            /* parent grant not delegable */
            {
                m4_grant_spec ngs;
                lv_allow_entry nct[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 10u)};
                lv_auth_grant gnd;
                memset(&ngs, 0, sizeof(ngs));
                ngs.subject = root; ngs.instance = task; ngs.resource_owner = root;
                ngs.issuer_cell = root; ngs.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
                ngs.issuer_hash = M4_DOMAIN_OWNER_HASH; ngs.p_ref = p.snapshot_version;
                ngs.ct = nct; ngs.ct_count = 1u;
                err = p_issue(&ngs, &gnd, &diag);
                m4_check(&g_ctx, "T_issue_parent_without_delegable_flag", err == LV_OK,
                         "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
                if (err == LV_OK) {
                    memset(&gs, 0, sizeof(gs));
                    gs.subject = task2; gs.instance = task; gs.resource_owner = root;
                    gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
                    gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
                    gs.parent_ref = gnd.grant_id; gs.parent_ver = gnd.auth_version;
                    gs.ct = cct; gs.ct_count = 1u;
                    err = p_issue(&gs, &out, &diag);
                    p_reject("T_reject_parent_not_delegable", err, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE, "auth.parent_not_delegable", &diag);
                }
            }
            /* non-parent issuer for delegation */
            {
                lv_err e2;
                lv_auth_grant g;
                /* gpar2 issued on root2 (different root); cannot delegate to T2 under root. */
                m4_grant_spec g2;
                lv_allow_entry c2[1] = {m4_allow(LV_EFFECT_STATE, TT_A, 10u)};
                memset(&g2, 0, sizeof(g2));
                e2 = m4_fx_make_root(&g_fx, 100u, 4u, &root2, &diag);
                m4_check(&g_ctx, "root2_created", e2 == LV_OK, "err=%s", lvmps_err_name(e2));
                g2.subject = root2; g2.instance = task2; g2.resource_owner = root2;
                g2.issuer_cell = root2; g2.issuer_kind = LV_AUTH_ISSUER_DOMAIN_OWNER;
                g2.issuer_hash = M4_DOMAIN_OWNER_HASH; g2.p_ref = p.snapshot_version;
                g2.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
                g2.ct = c2; g2.ct_count = 1u;
                err = p_issue(&g2, &g, &diag);
                m4_check(&g_ctx, "root2_parent_grant_issued", err == LV_OK, "err=%s", lvmps_err_name(err));
                if (err == LV_OK) {
                    memset(&gs, 0, sizeof(gs));
                    gs.subject = task2; gs.instance = task2; gs.resource_owner = root2;
                    gs.issuer_cell = root2; gs.issuer_kind = LV_AUTH_ISSUER_PARENT_DELEGATE;
                    gs.issuer_hash = M4_DOMAIN_OWNER_HASH; gs.p_ref = p.snapshot_version;
                    gs.parent_ref = g.grant_id; gs.parent_ver = g.auth_version;
                    gs.ct = cct; gs.ct_count = 1u;
                    err = p_issue(&gs, &out, &diag);
                    p_reject("T_reject_delegation_not_parent", err, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OWNER_MISMATCH, "auth.not_parent", &diag);
                }
            }
        }
    }

    /* B: second binding and negatives. */
    err = m4_fx_task_bind(&g_fx, task, task, ga.grant_id, ga.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_RESTRICTED, &b, &diag);
    m4_check(&g_ctx, "B_task_bind_success",
             err == LV_OK && b.subject.instance == task.instance
             && b.grant_id == ga.grant_id && b.auth_version == ga.auth_version
             && b.p_ref == p.snapshot_version
             && b.provider_binding_hash == auth_dom.content_hash
             && b.plan_version != 0u
             && b.effective_generation != 0u && b.mode == LV_MODE_RESTRICTED,
             "err=%s effgen=%llu policy=%llu plan=%llu provhash=%llx want=%llx detail=%s",
             lvmps_err_name(err), (unsigned long long)b.effective_generation,
             (unsigned long long)b.policy_version, (unsigned long long)b.plan_version,
             (unsigned long long)b.provider_binding_hash,
             (unsigned long long)auth_dom.content_hash, m4_diag_detail(&diag));

    /* B subject mismatch: grant belongs to task2 (delegated); task is not its descendant. */
    err = m4_fx_task_bind(&g_fx, task, task, gdel.grant_id, gdel.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_RESTRICTED, &b2, &diag);
    p_reject("B_reject_subject_not_bound_to_grant", err, LV_E_OUT_OF_SCOPE,
             LV_REASON_OWNER_MISMATCH, "auth.subject_mismatch", &diag);
    /* B target instance mismatch */
    err = m4_fx_task_bind(&g_fx, task, root, ga.grant_id, ga.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_RESTRICTED, &b2, &diag);
    m4_check(&g_ctx, "B_reject_target_instance_mismatch",
             err != LV_OK && (diag.reason == LV_REASON_OWNER_MISMATCH
                              || (diag.detail != NULL && strcmp(diag.detail, "auth.target_mismatch") == 0)),
             "err=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    /* B p_ref mismatch */
    err = m4_fx_task_bind(&g_fx, task, task, ga.grant_id, ga.auth_version, p.snapshot_version + 100u,
                          1u, 1u, LV_MODE_RESTRICTED, &b2, &diag);
    m4_check(&g_ctx, "B_reject_p_ref_mismatch",
             err != LV_OK, "err=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    /* B mode mismatch: unrestricted B on a restricted Cell */
    err = m4_fx_task_bind(&g_fx, task, task, ga.grant_id, ga.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_UNRESTRICTED, &b2, &diag);
    m4_check(&g_ctx, "B_reject_mode_mismatch",
             err != LV_OK && diag.reason == LV_REASON_MODE_VIOLATION,
             "err=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_reason_name(diag.reason), m4_diag_detail(&diag));

    /* decide: positive, boundary, over-limit, missing key, missing B. */
    err = m4_fx_issue_target(&g_fx, root, TT_A, LV_MODE_RESTRICTED, &target, &diag);
    m4_check(&g_ctx, "target_handle_issued", err == LV_OK, "err=%s", lvmps_err_name(err));
    memset(&qs, 0, sizeof(qs));
    qs.subject = task; qs.target_owner = root; qs.target = target; qs.effect_kind = LV_EFFECT_STATE;
    qs.target_type = TT_A; qs.mode = LV_MODE_RESTRICTED; qs.units = 10u;
    qs.binding_gen = 1u; qs.task_gen = 1u; qs.view_epoch = 1u; qs.policy_version = b.policy_version;
    memset(&res, 0, sizeof(res));
    err = m4_model_decide(&g_fx, &qs, &res, &diag);
    m4_check(&g_ctx, "decide_allow_within_ceiling",
             err == LV_OK && res.verdict == LV_TRI_LEGAL && res.action == LV_AUTH_ALLOW
             && res.status == LV_OK && res.reason == LV_REASON_NONE
             && res.policy_version == b.policy_version,
             "err=%s verdict=%s action=%u status=%s reason=%s pv=%llu want=%llu detail=%s",
             lvmps_err_name(err), lvmps_tri_name(res.verdict), res.action,
             lvmps_err_name(res.status), lvmps_reason_name(res.reason),
             (unsigned long long)res.policy_version, (unsigned long long)b.policy_version,
             m4_diag_detail(&diag));

    qs.units = 50u;
    err = m4_model_decide(&g_fx, &qs, &res, &diag);
    m4_check(&g_ctx, "decide_allow_at_ceiling_boundary",
             err == LV_OK && res.verdict == LV_TRI_LEGAL,
             "err=%s verdict=%s reason=%s", lvmps_err_name(err),
             lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));

    qs.units = 51u;
    err = m4_model_decide(&g_fx, &qs, &res, &diag);
    m4_check(&g_ctx, "decide_deny_over_ceiling",
             err == LV_OK && res.verdict == LV_TRI_PROBLEM && res.action == LV_AUTH_DENY
             && res.reason == LV_REASON_AUTH_DENIED,
             "err=%s verdict=%s action=%u reason=%s detail=%s", lvmps_err_name(err),
             lvmps_tri_name(res.verdict), res.action, lvmps_reason_name(res.reason),
             m4_diag_detail(&diag));

    /* missing key -> UNDECIDABLE/AUTH_MISSING */
    err = m4_fx_issue_target(&g_fx, root, TT_X, LV_MODE_RESTRICTED, &target_x, &diag);
    qs.units = 1u; qs.target = target_x; qs.target_type = TT_X;
    err = m4_model_decide(&g_fx, &qs, &res, &diag);
    m4_check(&g_ctx, "decide_missing_key_undecidable",
             err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE && res.reason == LV_REASON_AUTH_MISSING,
             "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    qs.target = target; qs.target_type = TT_A;

    /* empty Ct is explicit deny (deny entry / empty set), distinct from missing key */
    {
        m4_grant_spec es;
        memset(&es, 0, sizeof(es));
        es.subject = task; es.instance = task; es.resource_owner = root;
        es.issuer_cell = root; es.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        es.issuer_hash = M4_RESOURCE_OWNER_HASH; es.p_ref = p.snapshot_version;
        es.ct = NULL; es.ct_count = 0u;
        err = p_issue(&es, &gempty, &diag);
        m4_check(&g_ctx, "T_issue_empty_ct_explicit_empty_set", err == LV_OK,
                 "err=%s id=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)gempty.grant_id, m4_diag_detail(&diag));
        qs.units = 1u;
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "empty_ct_deny_wins",
                 err == LV_OK && res.verdict == LV_TRI_PROBLEM && res.reason == LV_REASON_AUTH_DENIED,
                 "err=%s verdict=%s reason=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));
    }

    /* rebind B (new binding generation); old binding_gen is stale. */
    err = m4_fx_task_bind(&g_fx, task, task, ga.grant_id, ga.auth_version, p.snapshot_version,
                          2u, 1u, LV_MODE_RESTRICTED, &b2, &diag);
    m4_check(&g_ctx, "B_rebind_bumps_effective_generation",
             err == LV_OK && b2.effective_generation > b.effective_generation,
             "err=%s old=%llu new=%llu detail=%s", lvmps_err_name(err),
             (unsigned long long)b.effective_generation,
             (unsigned long long)b2.effective_generation, m4_diag_detail(&diag));
    {
        lv_auth_runtime_ledger led;
        memset(&led, 0, sizeof(led));
        led.struct_size = (uint32_t)sizeof(led);
        err = g_fx.model->ledger_get(g_fx.model->ctx, &task, &led, &diag);
        m4_check(&g_ctx, "L_ledger_get_readable",
                 err == LV_OK && led.subject.instance == task.instance
                 && led.binding_gen == 2u && led.task_gen == 1u,
                 "err=%s bgen=%llu tgen=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)led.binding_gen, (unsigned long long)led.task_gen,
                 m4_diag_detail(&diag));
    }

    /* missing B -> not LEGAL (auth.binding_missing), fail closed. */
    {
        m4_query_spec q2 = qs;
        q2.subject = task3; q2.target_owner = root; q2.target = target; q2.units = 1u;
        q2.binding_gen = 1u; q2.task_gen = 1u; q2.policy_version = 1u;
        err = m4_model_decide(&g_fx, &q2, &res, &diag);
        m4_check(&g_ctx, "decide_missing_B_fail_closed",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s action=%u reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), res.action, lvmps_reason_name(res.reason),
                 m4_diag_detail(&diag));
    }

    /* M1 explicit kernel-default v1 binding remains valid (regression). */
    {
        lv_allow_entry m1v[1] = {m4_allow(LV_EFFECT_NONE, TT_A, 0u)};
        lv_allow_binding vb;
        lv_auth_binding_record v1;
        lv_gate_versions gv;
        m4_target_obs obs;
        lv_gate_request req;
        lv_finish_report rep;
        memset(&obs, 0, sizeof(obs));
        err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &m1task, &diag);
        m4_check(&g_ctx, "m1_task_created", err == LV_OK, "err=%s", lvmps_err_name(err));
        err = m4_fx_install_allow_view(&g_fx, m1task, m1v, 1u, &vb, &diag);
        m4_check(&g_ctx, "m1_allow_view_installed", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        memset(&v1, 0, sizeof(v1));
        v1.struct_size = (uint32_t)sizeof(v1);
        v1.kind = LV_AUTH_BINDING_KERNEL_DEFAULT;
        v1.flags = 0u;
        v1.task = m1task;
        v1.policy_version = 1u;
        v1.binding_gen = 1u;
        v1.task_gen = 1u;
        v1.auth_version = 0u;
        err = g_fx.services.kernel_auth->bind(g_fx.services.kernel_auth->ctx, &v1, &v1, &diag);
        m4_check(&g_ctx, "m1_explicit_default_binding_ok", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        memset(&gv, 0, sizeof(gv));
        gv.view_epoch = vb.view_epoch;
        gv.service_gen = 1u;
        gv.binding_gen = v1.binding_gen;
        gv.task_gen = v1.task_gen;
        gv.type_version = 1u;
        gv.auth_version = v1.auth_version;
        gv.constraint_version = vb.constraint_version;
        err = m4_fx_set_versions(&g_fx, m1task, &gv, &diag);
        m4_check(&g_ctx, "m1_gate_versions_installed", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        err = m4_fx_request(&g_fx, m1task, target, TT_A, LV_MODE_RESTRICTED,
                            LV_EFFECT_NONE, 1u, &req, &diag);
        if (err == LV_OK) {
            err = m4_fx_invoke(&g_fx, &req, &obs, &rep, &diag);
        }
        m4_check(&g_ctx, "m1_explicit_default_gate_admits_once",
                 err == LV_OK && obs.calls == 1 && rep.outcome == LV_FINISH_PERFORMED,
                 "err=%s reason=%s calls=%d outcome=%u detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), obs.calls,
                 (unsigned)rep.outcome, m4_diag_detail(&diag));
    }

    ok = 0;
    (void)ok;
    return m4_finish(&g_ctx);
}

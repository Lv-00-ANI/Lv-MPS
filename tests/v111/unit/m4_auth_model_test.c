/* M4.A full kernel default authorization model unit test (public ABI):
 * P/T/B/L, independent + delegated multi-source, revocation, expiry,
 * policy/plan, cross-object OP facts, explain, rebind, lifecycle marks.
 */
#define _DEFAULT_SOURCE
#include "m4_auth_test_util.h"

static void fill_allow_ct(lv_allow_entry *ct, uint32_t effect, uint32_t target,
                          uint64_t max_units) {
    m4au_allow(&ct[0], effect, target, max_units);
}

int main(void) {
    m4au_result r;
    m4au_env e;
    lv_cell_id task_a, task_b, task_c, task_d, task_e, task_f, task_h, task_i;
    lv_binding_key dkey;
    lv_binding_record b;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[2];
    lv_allow_entry ct[2];
    lv_auth_grant g, gout, gget;
    lv_auth_policy_info pinfo;
    lv_auth_local_binding lb, lb2, lget;
    lv_auth_query q;
    lv_auth_result res;
    lv_auth_source_info si[4];
    m4au_query_opts o;
    uint8_t fbuf[256];
    lv_handle target;
    m4au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err;
    size_t nsrc = 0;
    uint64_t now_ns;
    lv_mono_time now;
    uint64_t ind_grant = 0u, del_grant = 0u, g7 = 0u, g8 = 0u, gt = 0u;
    lv_auth_runtime_ledger led;
    memset(&r, 0, sizeof(r));
    memset(&g, 0, sizeof(g));

    err = m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH);
    m4au_check(&r, "kplug_loads_exports",
               err == LV_OK && e.v1 != NULL && e.model != NULL &&
                   e.mode != NULL &&
                   e.model->api_version ==
                       LVMPS_KERNEL_AUTH_MODEL_API_VERSION &&
                   e.model->struct_size ==
                       (uint32_t)sizeof(lv_kernel_auth_model_ops),
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m4au_finish(&r, "m4_auth_model_test");
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 8192u, 16u, &e.root);
    m4au_check(&r, "root_cell", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        (void)m4au_stop(&e);
        return m4au_finish(&r, "m4_auth_model_test");
    }
    err = m4au_add_cell(&e, e.root, 1024u, 8u, &task_a);
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 1024u, 8u, &task_b) : err;
    err = err == LV_OK ? m4au_add_cell(&e, task_a, 512u, 8u, &task_c) : err;
    err = err == LV_OK ? m4au_add_cell(&e, task_a, 512u, 8u, &task_d) : err;
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 512u, 8u, &task_e) : err;
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 512u, 8u, &task_f) : err;
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 512u, 8u, &task_h) : err;
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 512u, 8u, &task_i) : err;
    m4au_check(&r, "cells_created", err == LV_OK, "err=%s",
               lvmps_err_name(err));

    /* Domain AuthBinding: explicit kernel default, DOMAIN_OWNER root. */
    m4au_key_domain(&e, e.root.instance, &dkey);
    err = m4au_bind_kernel(&e, &dkey, &b);
    m4au_check(&r, "explicit_kernel_default_binding",
               err == LV_OK && b.record_generation == 1u &&
                   b.content_hash != 0u &&
                   b.u.auth.auth_kind ==
                       (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT,
               "err=%s gen=%llu detail=%s", lvmps_err_name(err),
               (unsigned long long)b.record_generation,
               e.diag.detail ? e.diag.detail : "?");

    /* P: allow NONE/0x100 up to 10 units, plus wildcard target. */
    m4au_allow(&cp[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    m4au_allow(&cp[1], (uint32_t)LV_EFFECT_NONE, 0u, 0u);
    memset(&p, 0, sizeof(p));
    err = m4au_install_p(&e, cp, 2u, 10u, &p);
    m4au_check(&r, "capability_install",
               err == LV_OK && p.snapshot_version != 0u &&
                   p.content_hash != 0u && p.cp_count == 2u,
               "err=%s ver=%llu", lvmps_err_name(err),
               (unsigned long long)p.snapshot_version);

    /* Unknown P ref rejected. */
    {
        lv_allow_entry c1[1];
        fill_allow_ct(c1, (uint32_t)LV_EFFECT_NONE, 0x100u, 5u);
        m4au_grant_init(&g, c1, 1u, (uint32_t)LV_AUTH_ISSUER_RESOURCE_OWNER,
                        e.root, M4AU_ISSUER_HASH, task_a, task_a, 999u, 10u,
                        0u);
        g.resource_owner = e.root;
        err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
        m4au_check(&r, "grant_issue_unknown_cp_rejected",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_AUTH_DETAIL_CP_UNKNOWN) == 0,
                   "err=%s reason=%s detail=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "?");
    }

    /* Policy version 1. */
    err = m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo);
    m4au_check(&r, "policy_install_v1",
               err == LV_OK && pinfo.policy_version == 1u &&
                   pinfo.policy_generation == 1u &&
                   pinfo.previous_policy_version == 0u,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)pinfo.policy_generation);

    /* T1: independent RESOURCE_OWNER grant root -> task_a, delegable. */
    fill_allow_ct(ct, (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_RESOURCE_OWNER, e.root,
                    M4AU_ISSUER_HASH, task_a, task_a, p.snapshot_version, 10u,
                    0u);
    g.resource_owner = e.root;
    g.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    m4au_check(&r, "independent_grant_issue",
               err == LV_OK && gout.grant_id != 0u && gout.auth_version == 1u &&
                   gout.source_kind == (uint32_t)LV_AUTH_SOURCE_INDEPENDENT &&
                   gout.content_hash != 0u,
               "err=%s id=%llu av=%llu sk=%u detail=%s", lvmps_err_name(err),
               (unsigned long long)gout.grant_id,
               (unsigned long long)gout.auth_version, gout.source_kind,
               e.diag.detail ? e.diag.detail : "?");
    {
        uint64_t id1 = gout.grant_id;
        err = e.model->grant_get(e.model->ctx, id1, 0u, &gget, &e.diag);
        m4au_check(&r, "grant_get_current",
                   err == LV_OK && gget.grant_id == id1 && gget.ct_count == 1u &&
                       gget.ct != NULL && gget.ct[0].max_units == 10u,
                   "err=%s", lvmps_err_name(err));
        err = e.model->grant_get(e.model->ctx, 9999u, 0u, &gget, &e.diag);
        m4au_check(&r, "grant_get_unknown",
                   err == LV_E_STALE_HANDLE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_AUTH_DETAIL_GRANT_UNKNOWN) ==
                           0,
                   "err=%s", lvmps_err_name(err));
    }

    /* B: bind task_a onto instance task_a. */
    err = m4au_task_bind(&e, task_a, task_a, 1u, 1u, gout.grant_id, p.snapshot_version,
                         0u, (uint64_t)LV_MODE_RESTRICTED, &lb);
    m4au_check(&r, "task_bind_kernel_default",
               err == LV_OK && lb.auth_version == gout.auth_version &&
                   lb.policy_version == 1u && lb.plan_version >= 1u &&
                   lb.effective_generation >= 1u &&
                   lb.binding_gen == 1u && lb.task_gen == 1u &&
                   lb.provider_binding_hash == b.content_hash &&
                   lb.grant_id == gout.grant_id,
               "err=%s av=%llu pv=%llu eg=%llu detail=%s", lvmps_err_name(err),
               (unsigned long long)lb.auth_version,
               (unsigned long long)lb.policy_version,
               (unsigned long long)lb.effective_generation,
               e.diag.detail ? e.diag.detail : "?");

    /* decide ALLOW / over-limit / missing key / target mismatch. */
    memset(&o, 0, sizeof(o));
    o.subject = task_a;
    o.binding_gen = 1u;
    o.task_gen = 1u;
    o.mode = (uint32_t)LV_MODE_RESTRICTED;
    o.effect_kind = (uint32_t)LV_EFFECT_NONE;
    o.target_type = 0x100u;
    o.units = 5u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "decide_independent_allow",
               err == LV_OK && res.verdict == LV_TRI_LEGAL &&
                   res.status == LV_OK && res.action == LV_AUTH_ALLOW &&
                   res.policy_version == 1u &&
                   (res.flags & LV_AUTH_RESULT_FLAG_INDEPENDENT_SOURCE) != 0u &&
                   (res.flags & LV_AUTH_RESULT_FLAG_EXPLICIT_DEFAULT) != 0u &&
                   res.evidence.digest != 0u &&
                   res.evidence.version == LVMPS_AUTH_EVIDENCE_VERSION,
               "err=%s verdict=%s status=%s flags=%x", lvmps_err_name(err),
               lvmps_tri_name(res.verdict), lvmps_err_name(res.status),
               res.flags);

    err = e.model->explain(e.model->ctx, &q, si, 4u, &nsrc, &res, &e.diag);
    m4au_check(&r, "explain_lists_source",
               err == LV_OK && nsrc == 1u && si[0].matched == 1u &&
                   si[0].grant_id == gout.grant_id &&
                   si[0].source_kind == (uint32_t)LV_AUTH_SOURCE_INDEPENDENT &&
                   si[0].verdict == (uint32_t)LV_TRI_LEGAL,
               "err=%s n=%zu matched=%u", lvmps_err_name(err), nsrc,
               nsrc > 0 ? si[0].matched : 0u);
    {
        lv_auth_source_info one;
        size_t n1 = 0;
        err = e.model->explain(e.model->ctx, &q, &one, 0u, &n1, &res, &e.diag);
        m4au_check(&r, "explain_short_cap_reports_total",
                   err == LV_E_ARENA_FULL && n1 == 1u &&
                       res.verdict == LV_TRI_LEGAL,
                   "err=%s n=%zu", lvmps_err_name(err), n1);
    }

    o.units = 11u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "decide_units_over_limit_denied",
               err == LV_OK && res.verdict == LV_TRI_PROBLEM &&
                   res.reason == LV_REASON_AUTH_DENIED,
               "err=%s verdict=%s reason=%s", lvmps_err_name(err),
               lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));

    o.units = 5u;
    o.target_type = 0x999u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "decide_missing_key_undecidable",
               err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
                   res.reason == LV_REASON_AUTH_MISSING &&
                   res.status == LV_OK,
               "err=%s verdict=%s reason=%s", lvmps_err_name(err),
               lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));

    o.target_type = 0x100u;
    err = m4au_issue(&e, task_a, 0x200u, &target);
    o.target = target;
    o.target_type = 0x100u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = err == LV_OK ? e.model->decide(e.model->ctx, &q, &res, &e.diag) : err;
    m4au_check(&r, "decide_target_mismatch_fail_closed",
               err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
                   res.reason == LV_REASON_MISSING_COVERAGE &&
                   res.diag.detail != NULL &&
                   strcmp(res.diag.detail, LVMPS_AUTH_DETAIL_TARGET_MISMATCH) ==
                       0,
               "err=%s verdict=%s detail=%s", lvmps_err_name(err),
               lvmps_tri_name(res.verdict),
               res.diag.detail ? res.diag.detail : "?");
    memset(&o.target, 0, sizeof(o.target));

    /* Cross-object OP facts. */
    o.query_flags = LV_AUTH_QUERY_FLAG_CROSS_OBJECT;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "cross_object_flag_mismatch_fail_closed",
               err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
                   res.reason == LV_REASON_MISSING_COVERAGE &&
                   res.diag.detail != NULL &&
                   strcmp(res.diag.detail, LVMPS_AUTH_DETAIL_FACTS) == 0,
               "err=%s verdict=%s detail=%s", lvmps_err_name(err),
               lvmps_tri_name(res.verdict),
               res.diag.detail ? res.diag.detail : "?");
    o.op_flags = LV_AUTH_OP_FLAG_CROSS_OBJECT |
                 LV_AUTH_OP_FLAG_TARGET_OWNER_KNOWN |
                 LV_AUTH_OP_FLAG_REQUIRE_PROCESS;
    o.target_owner = task_b;
    o.required_process = 0u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "cross_object_missing_process_denied",
               err == LV_OK && res.verdict == LV_TRI_PROBLEM &&
                   res.reason == LV_REASON_AUTH_DENIED &&
                   res.diag.detail != NULL &&
                   strcmp(res.diag.detail, LVMPS_AUTH_DETAIL_PROCESS_REQUIRED) ==
                       0,
               "err=%s verdict=%s detail=%s", lvmps_err_name(err),
               lvmps_tri_name(res.verdict),
               res.diag.detail ? res.diag.detail : "?");
    o.required_process = 77u;
    o.target_revision = 5u;
    o.op_flags |= LV_AUTH_OP_FLAG_REVISION_BOUND;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "cross_object_with_process_allowed",
               err == LV_OK && res.verdict == LV_TRI_LEGAL,
               "err=%s verdict=%s", lvmps_err_name(err),
               lvmps_tri_name(res.verdict));
    o.target_revision = 0u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "cross_object_revision_bound_missing",
               err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
                   res.reason == LV_REASON_MISSING_COVERAGE &&
                   res.diag.detail != NULL &&
                   strcmp(res.diag.detail, LVMPS_AUTH_DETAIL_FACTS) == 0,
               "err=%s verdict=%s", lvmps_err_name(err),
               lvmps_tri_name(res.verdict));
    memset(&o, 0, sizeof(o));
    o.subject = task_a;
    o.binding_gen = 1u;
    o.task_gen = 1u;
    o.mode = (uint32_t)LV_MODE_RESTRICTED;
    o.effect_kind = (uint32_t)LV_EFFECT_NONE;
    o.target_type = 0x100u;
    o.units = 5u;

    /* Sibling borrowing: task_b cannot bind task_a's grant; no B -> missing. */
    err = m4au_task_bind(&e, task_b, task_b, 1u, 1u, gout.grant_id,
                         p.snapshot_version, 0u, (uint64_t)LV_MODE_RESTRICTED,
                         &lb2);
    m4au_check(&r, "sibling_bind_rejected_subject_mismatch",
               err == LV_E_OUT_OF_SCOPE && e.diag.reason == LV_REASON_OWNER_MISMATCH &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_AUTH_DETAIL_SUBJECT_MISMATCH) == 0,
               "err=%s reason=%s", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason));
    {
        m4au_query_opts ob = o;
        ob.subject = task_b;
        ob.binding_gen = 1u;
        ob.task_gen = 1u;
        m4au_query(&e, &ob, fbuf, sizeof(fbuf), &q);
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        m4au_check(&r, "no_binding_no_source_undecidable",
                   err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
                       res.reason == LV_REASON_AUTH_MISSING &&
                       res.diag.detail != NULL &&
                       strcmp(res.diag.detail,
                              LVMPS_AUTH_DETAIL_BINDING_MISSING) == 0,
                   "err=%s verdict=%s detail=%s", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict),
                   res.diag.detail ? res.diag.detail : "?");
    }

    /* Multi-source: task_c (grandchild of task_a) holds delegated T2 from
     * task_a plus independent T4 from root. */
    {
        lv_allow_entry c2[1];
        lv_allow_entry c4[1];
        uint64_t parent_id = gout.grant_id;
        fill_allow_ct(c2, (uint32_t)LV_EFFECT_NONE, 0x100u, 8u);
        m4au_grant_init(&g, c2, 1u, (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE,
                        task_a, M4AU_ISSUER_HASH, task_c, task_a,
                        p.snapshot_version, 10u, 0u);
        g.resource_owner = e.root;
        g.parent_auth_ref = parent_id;
        g.parent_auth_version = 1u;
        g.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
        err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
        m4au_check(&r, "delegated_grant_issue",
                   err == LV_OK &&
                       gout.source_kind == (uint32_t)LV_AUTH_SOURCE_DELEGATED &&
                       gout.parent_auth_ref == parent_id &&
                       gout.parent_auth_version == 1u,
                   "err=%s sk=%u detail=%s", lvmps_err_name(err),
                   gout.source_kind, e.diag.detail ? e.diag.detail : "?");
        del_grant = gout.grant_id;
        fill_allow_ct(c4, (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
        m4au_grant_init(&g, c4, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                        M4AU_ISSUER_HASH, task_c, task_a, p.snapshot_version,
                        10u, 0u);
        g.flags = 0u;
        err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
        m4au_check(&r, "independent_grant_for_task_c",
                   err == LV_OK &&
                       gout.source_kind == (uint32_t)LV_AUTH_SOURCE_INDEPENDENT,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
        ind_grant = gout.grant_id;
        err = m4au_task_bind(&e, task_c, task_a, 2u, 2u, ind_grant,
                             p.snapshot_version, 0u,
                             (uint64_t)LV_MODE_RESTRICTED, &lb2);
        m4au_check(&r, "task_c_bind_pinned_independent",
                   err == LV_OK && lb2.grant_id == ind_grant &&
                       lb2.binding_gen == 2u,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
        o.subject = task_c;
        o.binding_gen = 2u;
        o.task_gen = 2u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        m4au_check(&r, "multi_source_both_flags",
                   err == LV_OK && res.verdict == LV_TRI_LEGAL &&
                       (res.flags & LV_AUTH_RESULT_FLAG_DELEGATED_SOURCE) != 0u &&
                       (res.flags & LV_AUTH_RESULT_FLAG_INDEPENDENT_SOURCE) != 0u,
                   "err=%s verdict=%s flags=%x", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict), res.flags);
        err = e.model->explain(e.model->ctx, &q, si, 4u, &nsrc, &res, &e.diag);
        m4au_check(&r, "explain_multi_source_two_entries",
                   err == LV_OK && nsrc == 2u,
                   "err=%s n=%zu", lvmps_err_name(err), nsrc);
    }

    /* Empty Ct = explicit deny (distinct from missing key). */
    {
        lv_auth_grant ge;
        uint64_t eid;
        m4au_grant_init(&ge, NULL, 0u, (uint32_t)LV_AUTH_ISSUER_RESOURCE_OWNER,
                        e.root, M4AU_ISSUER_HASH, task_b, task_b,
                        p.snapshot_version, 10u, 0u);
        ge.resource_owner = e.root;
        err = e.model->grant_issue(e.model->ctx, &ge, &gout, &e.diag);
        m4au_check(&r, "empty_ct_grant_issue",
                   err == LV_OK && gout.ct_count == 0u,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
        eid = gout.grant_id;
        err = m4au_task_bind(&e, task_b, task_b, 1u, 1u, eid,
                             p.snapshot_version, 0u,
                             (uint64_t)LV_MODE_RESTRICTED, &lb2);
        o.subject = task_b;
        o.binding_gen = 1u;
        o.task_gen = 1u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = err == LV_OK ? e.model->decide(e.model->ctx, &q, &res, &e.diag)
                           : err;
        m4au_check(&r, "empty_ct_denies",
                   err == LV_OK && res.verdict == LV_TRI_PROBLEM &&
                       res.reason == LV_REASON_AUTH_DENIED,
                   "err=%s verdict=%s reason=%s", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict),
                   lvmps_reason_name(res.reason));
        o.subject = task_a;
    }

    /* Explicit deny wins over an allowing source (task_e: T7 allow + T8 deny). */
    {
        lv_allow_entry c7[1];
        lv_allow_entry c8[1];
        uint64_t gid7;
        fill_allow_ct(c7, (uint32_t)LV_EFFECT_NONE, 0x100u, 5u);
        m4au_grant_init(&g, c7, 1u, (uint32_t)LV_AUTH_ISSUER_RESOURCE_OWNER,
                        e.root, M4AU_ISSUER_HASH, task_e, task_e,
                        p.snapshot_version, 10u, 0u);
        g.resource_owner = e.root;
        err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
        gid7 = gout.grant_id;
        m4au_deny(&c8[0], (uint32_t)LV_EFFECT_NONE, 0x100u);
        m4au_grant_init(&g, c8, 1u, (uint32_t)LV_AUTH_ISSUER_RESOURCE_OWNER,
                        e.root, M4AU_ISSUER_HASH, task_e, task_e,
                        p.snapshot_version, 10u, 0u);
        g.resource_owner = e.root;
        err = err == LV_OK ? e.model->grant_issue(e.model->ctx, &g, &gout,
                                                  &e.diag)
                           : err;
        err = err == LV_OK
                  ? m4au_task_bind(&e, task_e, task_e, 1u, 1u, gid7,
                                   p.snapshot_version, 0u,
                                   (uint64_t)LV_MODE_RESTRICTED, &lb2)
                  : err;
        o.subject = task_e;
        o.binding_gen = 1u;
        o.task_gen = 1u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = err == LV_OK ? e.model->decide(e.model->ctx, &q, &res, &e.diag)
                           : err;
        m4au_check(&r, "explicit_deny_wins_over_allow",
                   err == LV_OK && res.verdict == LV_TRI_PROBLEM &&
                       res.reason == LV_REASON_AUTH_DENIED,
                   "err=%s verdict=%s reason=%s", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict),
                   lvmps_reason_name(res.reason));
        g7 = gid7;
        o.subject = task_a;
    }

    /* Parent delegation revoked: delegated-only subject fails closed; the
     * independent source of task_c keeps allowing. */
    {
        lv_allow_entry c2[1];
        uint64_t parent_id = gout.grant_id; /* placeholder overwritten below */
        (void)c2;
        (void)parent_id;
    }
    {
        /* delegation from task_a to task_d pinned to T1 */
        lv_allow_entry c5[1];
        uint64_t t1_id = 0u;
        /* recover T1's id: first issued grant (grant ids start at 1) */
        t1_id = 1u;
        fill_allow_ct(c5, (uint32_t)LV_EFFECT_NONE, 0x100u, 6u);
        m4au_grant_init(&g, c5, 1u, (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE,
                        task_a, M4AU_ISSUER_HASH, task_d, task_a,
                        p.snapshot_version, 10u, 0u);
        g.resource_owner = e.root;
        g.parent_auth_ref = t1_id;
        g.parent_auth_version = 1u;
        g.flags = 0u;
        err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
        m4au_check(&r, "delegated_grant_for_task_d",
                   err == LV_OK &&
                       gout.source_kind == (uint32_t)LV_AUTH_SOURCE_DELEGATED,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
        {
            uint64_t t5 = gout.grant_id;
            err = m4au_task_bind(&e, task_d, task_a, 1u, 1u, t5,
                                 p.snapshot_version, 0u,
                                 (uint64_t)LV_MODE_RESTRICTED, &lb2);
            o.subject = task_d;
            o.binding_gen = 1u;
            o.task_gen = 1u;
            m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
            err = err == LV_OK
                      ? e.model->decide(e.model->ctx, &q, &res, &e.diag)
                      : err;
            m4au_check(&r, "delegated_child_allowed_before_revoke",
                       err == LV_OK && res.verdict == LV_TRI_LEGAL &&
                           (res.flags &
                            LV_AUTH_RESULT_FLAG_DELEGATED_SOURCE) != 0u,
                       "err=%s verdict=%s flags=%x", lvmps_err_name(err),
                       lvmps_tri_name(res.verdict), res.flags);
        }
    }
    {
        lv_binding_revoke_spec spec;
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.revoker_id_hash = UINT64_C(0xDEAD); /* not the issuer */
        spec.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        err = e.model->grant_revoke(e.model->ctx, 1u, 0u, &spec, &e.diag);
        m4au_check(&r, "revoke_unauthorized_rejected",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_OWNER_MISMATCH &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_AUTH_DETAIL_REVOKE_UNAUTHORIZED) == 0,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        spec.revoker_id_hash = M4AU_ISSUER_HASH;
        spec.revoker_cell = e.root;
        err = e.model->grant_revoke(e.model->ctx, 1u, 1u, &spec, &e.diag);
        m4au_check(&r, "revoke_by_issuer_ok", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
        err = e.model->grant_get(e.model->ctx, 1u, 0u, &gget, &e.diag);
        m4au_check(&r, "grant_get_revoked_maps",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_AUTH_DETAIL_GRANT_REVOKED) ==
                           0 &&
                       (gget.flags & LV_AUTH_GRANT_FLAG_REVOKED) != 0u,
                   "err=%s flags=%x", lvmps_err_name(err), gget.flags);
    }
    {
        o.subject = task_d;
        o.binding_gen = 1u;
        o.task_gen = 1u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        m4au_check(&r, "delegated_child_fails_closed_after_parent_revoke",
                   err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
                       res.status == LV_OK,
                   "err=%s verdict=%s status=%s reason=%s",
                   lvmps_err_name(err), lvmps_tri_name(res.verdict),
                   lvmps_err_name(res.status),
                   lvmps_reason_name(res.reason));
        /* task_c still holds its independent pinned source. */
        o.subject = task_c;
        o.binding_gen = 2u;
        o.task_gen = 2u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        m4au_check(&r, "independent_source_unaffected_by_parent_revoke",
                   err == LV_OK && res.verdict == LV_TRI_LEGAL &&
                       (res.flags & LV_AUTH_RESULT_FLAG_INDEPENDENT_SOURCE) !=
                           0u &&
                       (res.flags & LV_AUTH_RESULT_FLAG_DELEGATED_SOURCE) == 0u,
                   "err=%s verdict=%s flags=%x", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict), res.flags);
    }
    {
        /* task_a's pinned T1 is revoked -> explicit deny. */
        o.subject = task_a;
        o.binding_gen = 1u;
        o.task_gen = 1u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        m4au_check(&r, "pinned_revoked_grant_denied",
                   err == LV_OK && res.verdict == LV_TRI_PROBLEM &&
                       res.reason == LV_REASON_AUTH_DENIED &&
                       res.diag.detail != NULL &&
                       strcmp(res.diag.detail, LVMPS_AUTH_DETAIL_GRANT_REVOKED) ==
                           0,
                   "err=%s verdict=%s detail=%s", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict),
                   res.diag.detail ? res.diag.detail : "?");
    }

    /* Expiry: now >= expires -> expired; grant_get maps E_LEASE_EXPIRED. */
    {
        lv_allow_entry cexp[1];
        uint64_t gid;
        lv_mono_time exp;
        fill_allow_ct(cexp, (uint32_t)LV_EFFECT_NONE, 0x100u, 5u);
        m4au_grant_init(&g, cexp, 1u, (uint32_t)LV_AUTH_ISSUER_RESOURCE_OWNER,
                        e.root, M4AU_ISSUER_HASH, task_f, task_f,
                        p.snapshot_version, 10u, 0u);
        g.resource_owner = e.root;
        if (lvmps_clock_mono(&now) != LV_OK) {
            now.ns = 0u;
            now.boot_generation = e.boot_gen;
        }
        exp.ns = now.ns + UINT64_C(80000000);
        exp.boot_generation = now.boot_generation;
        g.expires_at = exp;
        err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
        gid = gout.grant_id;
        err = err == LV_OK
                  ? m4au_task_bind(&e, task_f, task_f, 1u, 1u, gid,
                                   p.snapshot_version, 0u,
                                   (uint64_t)LV_MODE_RESTRICTED, &lb2)
                  : err;
        o.subject = task_f;
        o.binding_gen = 1u;
        o.task_gen = 1u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = err == LV_OK ? e.model->decide(e.model->ctx, &q, &res, &e.diag)
                           : err;
        m4au_check(&r, "not_expired_yet_allowed",
                   err == LV_OK && res.verdict == LV_TRI_LEGAL,
                   "err=%s verdict=%s", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict));
        usleep(120000u);
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        m4au_check(&r, "expired_decision_denied",
                   err == LV_OK && res.verdict == LV_TRI_PROBLEM &&
                       res.reason == LV_REASON_AUTH_DENIED &&
                       res.diag.detail != NULL &&
                       strcmp(res.diag.detail, LVMPS_AUTH_DETAIL_GRANT_EXPIRED) ==
                           0,
                   "err=%s verdict=%s detail=%s", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict),
                   res.diag.detail ? res.diag.detail : "?");
        err = e.model->grant_get(e.model->ctx, gid, 0u, &gget, &e.diag);
        m4au_check(&r, "grant_get_expired_maps",
                   err == LV_E_LEASE_EXPIRED &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_AUTH_DETAIL_GRANT_EXPIRED) ==
                           0 &&
                       (gget.flags & LV_AUTH_GRANT_FLAG_EXPIRED) != 0u,
                   "err=%s flags=%x gid=%llu gotid=%llu av=%llu detail=%s",
                   lvmps_err_name(err), gget.flags, (unsigned long long)gid,
                   (unsigned long long)gget.grant_id,
                   (unsigned long long)gget.auth_version,
                   e.diag.detail ? e.diag.detail : "?");
        o.subject = task_a;
    }

    /* Policy 2: stale plans -> E_CONSTRAINT_CHANGED until plan_compile. */
    {
        lv_auth_decision_plan plan;
        err = m4au_policy(&e, 2u, UINT64_C(0x2222), &pinfo);
        m4au_check(&r, "policy_install_v2",
                   err == LV_OK && pinfo.policy_version == 2u &&
                       pinfo.policy_generation == 2u &&
                       pinfo.previous_policy_version == 1u,
                   "err=%s gen=%llu", lvmps_err_name(err),
                   (unsigned long long)pinfo.policy_generation);
        err = m4au_policy(&e, 2u, UINT64_C(0x2222), &pinfo);
        m4au_check(&r, "policy_same_version_same_hash_idempotent",
                   err == LV_OK && pinfo.policy_generation == 2u,
                   "err=%s gen=%llu", lvmps_err_name(err),
                   (unsigned long long)pinfo.policy_generation);
        err = m4au_policy(&e, 2u, UINT64_C(0x3333), &pinfo);
        m4au_check(&r, "policy_conflict_maps",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_AUTH_DETAIL_POLICY_CONFLICT) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
        err = m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo);
        m4au_check(&r, "policy_lower_version_rejected",
                   err == LV_E_CONSTRAINT_CHANGED &&
                       e.diag.reason == LV_REASON_VERSION_MISMATCH,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        err = e.model->plan_get(e.model->ctx, &task_c, &plan, &e.diag);
        m4au_check(&r, "plan_get_stale_after_policy",
                   err == LV_E_CONSTRAINT_CHANGED &&
                       e.diag.reason == LV_REASON_CONSTRAINT_CHANGED &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_AUTH_DETAIL_PLAN_STALE) == 0,
                   "err=%s reason=%s detail=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail ? e.diag.detail : "?");
        o.subject = task_c;
        o.binding_gen = 2u;
        o.task_gen = 2u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        m4au_check(&r, "decide_stale_plan_constraint_changed",
                   err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
                       res.status == LV_E_CONSTRAINT_CHANGED &&
                       res.reason == LV_REASON_CONSTRAINT_CHANGED,
                   "err=%s verdict=%s status=%s", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict), lvmps_err_name(res.status));
        err = e.model->plan_compile(e.model->ctx, &task_c, &plan, &e.diag);
        m4au_check(&r, "plan_compile_redecides",
                   err == LV_OK && plan.policy_version == 2u &&
                       plan.basis ==
                           (uint32_t)LV_AUTH_PLAN_BASIS_KERNEL_MODEL &&
                       plan.plan_version > 0u && plan.source_count >= 1u,
                   "err=%s pv=%llu basis=%u sc=%u detail=%s",
                   lvmps_err_name(err),
                   (unsigned long long)plan.policy_version, plan.basis,
                   plan.source_count,
                   e.diag.detail ? e.diag.detail : "?");
        err = e.model->plan_get(e.model->ctx, &task_c, &plan, &e.diag);
        m4au_check(&r, "plan_get_current", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        m4au_check(&r, "decide_after_plan_compile_allowed",
                   err == LV_OK && res.verdict == LV_TRI_LEGAL,
                   "err=%s verdict=%s detail=%s", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict),
                   res.diag.detail ? res.diag.detail : "?");
    }

    /* Rebind B: effective_generation advances; old binding_gen fails closed. */
    {
        lv_auth_local_binding old = lb2;
        uint64_t old_eg = lb2.effective_generation;
        err = m4au_task_bind(&e, task_c, task_a, 3u, 4u, ind_grant,
                             p.snapshot_version, 0u,
                             (uint64_t)LV_MODE_RESTRICTED, &lb2);
        (void)old;
        m4au_check(&r, "rebind_effective_generation_advances",
                   err == LV_OK && lb2.effective_generation > old_eg &&
                       lb2.binding_gen == 3u && lb2.task_gen == 4u,
                   "err=%s eg=%llu->%llu detail=%s", lvmps_err_name(err),
                   (unsigned long long)old_eg,
                   (unsigned long long)lb2.effective_generation,
                   e.diag.detail ? e.diag.detail : "?");
        o.subject = task_c;
        o.binding_gen = 2u;
        o.task_gen = 2u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        m4au_check(&r, "old_binding_gen_fails_closed",
                   err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
                       res.status == LV_E_CONSTRAINT_CHANGED,
                   "err=%s verdict=%s status=%s", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict), lvmps_err_name(res.status));
        o.binding_gen = 3u;
        o.task_gen = 4u;
        m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
        err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
        m4au_check(&r, "new_binding_allowed",
                   err == LV_OK && res.verdict == LV_TRI_LEGAL,
                   "err=%s verdict=%s detail=%s", lvmps_err_name(err),
                   lvmps_tri_name(res.verdict),
                   res.diag.detail ? res.diag.detail : "?");
        memset(&led, 0, sizeof(led));
        err = e.model->ledger_get(e.model->ctx, &task_c, &led, &e.diag);
        m4au_check(&r, "ledger_get_mirrors_binding",
                   err == LV_OK && led.binding_gen == 3u && led.task_gen == 4u &&
                       led.struct_size == (uint32_t)sizeof(led),
                   "err=%s bg=%llu tg=%llu", lvmps_err_name(err),
                   (unsigned long long)led.binding_gen,
                   (unsigned long long)led.task_gen);
    }

    (void)err;
    (void)g7;
    (void)g8;
    (void)gt;
    (void)del_grant;
    (void)now_ns;
    (void)task_i;
    (void)task_h;
    (void)lget;
    (void)obs;
    (void)report;
    (void)diag;
    (void)target;
    (void)lb;
    return m4au_finish(&r, "m4_auth_model_test");
}
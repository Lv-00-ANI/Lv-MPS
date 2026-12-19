/* M4.A lifecycle marks unit test: owner transfer (same generation keeps
 * independent grants, invalidates delegated ones), reauth/new generation
 * invalidates T/B and requires reissue, parent stop blocks descendants,
 * destroyed drops B/L but retains grant records, unknown/invalid events.
 */
#define _DEFAULT_SOURCE
#include "m4_auth_test_util.h"

static lv_binding_lifecycle_event mk_event(uint32_t kind, uint32_t flags,
                                           lv_cell_id cell) {
    lv_binding_lifecycle_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.struct_size = (uint32_t)sizeof(ev);
    ev.kind = kind;
    ev.flags = flags;
    ev.cell = cell;
    ev.reason = (uint32_t)LV_REASON_AUTH_MISSING;
    return ev;
}

int main(void) {
    m4au_result r;
    m4au_env e;
    lv_cell_id th, ti, tp, tk;
    lv_binding_key dkey;
    lv_binding_record b;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[1];
    lv_allow_entry c10[1], c8[1];
    lv_auth_policy_info pinfo;
    lv_auth_grant g, gout;
    lv_auth_local_binding lb;
    lv_auth_query q;
    lv_auth_result res;
    m4au_query_opts o;
    uint8_t fbuf[256];
    lv_binding_lifecycle_event ev;
    lv_err err;
    uint64_t t_parent = 0u, t_del = 0u, t_ind = 0u, t_new = 0u, t_i = 0u, t_k = 0u;

    memset(&r, 0, sizeof(r));
    err = m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH);
    m4au_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m4au_finish(&r, "m4_auth_lifecycle_test");
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 8192u, 16u, &e.root);
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 1024u, 8u, &th) : err;
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 1024u, 8u, &ti) : err;
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 1024u, 8u, &tp) : err;
    err = err == LV_OK ? m4au_add_cell(&e, tp, 1024u, 8u, &tk) : err;
    m4au_key_domain(&e, e.root.instance, &dkey);
    err = err == LV_OK ? m4au_bind_kernel(&e, &dkey, &b) : err;
    m4au_allow(&cp[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    err = err == LV_OK ? m4au_install_p(&e, cp, 1u, 10u, &p) : err;
    err = err == LV_OK ? m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo) : err;
    m4au_check(&r, "setup", err == LV_OK, "err=%s detail=%s",
               lvmps_err_name(err), e.diag.detail ? e.diag.detail : "?");

    /* Parent T (root -> task_h, delegable) + delegated T + independent T. */
    m4au_allow(&c10[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    m4au_grant_init(&g, c10, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, e.root, th, p.snapshot_version, 10u, 1u);
    g.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    t_parent = gout.grant_id;
    m4au_check(&r, "parent_grant_issued",
               err == LV_OK && t_parent != 0u &&
                   gout.source_kind == (uint32_t)LV_AUTH_SOURCE_INDEPENDENT,
               "err=%s id=%llu detail=%s", lvmps_err_name(err),
               (unsigned long long)t_parent,
               e.diag.detail ? e.diag.detail : "?");
    m4au_allow(&c8[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 8u);
    m4au_grant_init(&g, c8, 1u, (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE,
                    e.root, M4AU_ISSUER_HASH, th, th, p.snapshot_version, 10u,
                    1u);
    g.parent_auth_ref = t_parent;
    g.parent_auth_version = 1u;
    g.flags = 0u;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    t_del = gout.grant_id;
    m4au_check(&r, "delegated_grant_issued",
               err == LV_OK &&
                   gout.source_kind == (uint32_t)LV_AUTH_SOURCE_DELEGATED,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    m4au_grant_init(&g, c10, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, th, th, p.snapshot_version, 10u, 1u);
    g.flags = 0u;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    t_ind = gout.grant_id;
    m4au_check(&r, "independent_grant_issued", err == LV_OK, "err=%s",
               lvmps_err_name(err));

    err = m4au_task_bind(&e, th, th, 1u, 1u, t_ind, p.snapshot_version, 0u,
                         (uint64_t)LV_MODE_RESTRICTED, &lb);
    m4au_check(&r, "task_h_bind_pinned_independent", err == LV_OK, "err=%s",
               lvmps_err_name(err));

    memset(&o, 0, sizeof(o));
    o.subject = th;
    o.binding_gen = 1u;
    o.task_gen = 1u;
    o.mode = (uint32_t)LV_MODE_RESTRICTED;
    o.effect_kind = (uint32_t)LV_EFFECT_NONE;
    o.target_type = 0x100u;
    o.units = 5u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "initial_multi_source_allow",
               err == LV_OK && res.verdict == LV_TRI_LEGAL &&
                   (res.flags & LV_AUTH_RESULT_FLAG_DELEGATED_SOURCE) != 0u &&
                   (res.flags & LV_AUTH_RESULT_FLAG_INDEPENDENT_SOURCE) != 0u,
               "err=%s verdict=%s flags=%x", lvmps_err_name(err),
               lvmps_tri_name(res.verdict), res.flags);

    /* OWNER_TRANSFERRED + SAME_GENERATION: independent remains, delegated
     * becomes stale; existing B still allows through the independent source. */
    ev = mk_event((uint32_t)LV_BINDING_LIFECYCLE_OWNER_TRANSFERRED,
                  (uint32_t)LV_BINDING_LIFECYCLE_FLAG_SAME_GENERATION, th);
    err = e.model->notify_lifecycle(e.model->ctx, &ev, &e.diag);
    m4au_check(&r, "notify_transfer_same_generation", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "same_generation_transfer_independent_still_allows",
               err == LV_OK && res.verdict == LV_TRI_LEGAL &&
                   (res.flags & LV_AUTH_RESULT_FLAG_INDEPENDENT_SOURCE) != 0u &&
                   (res.flags & LV_AUTH_RESULT_FLAG_DELEGATED_SOURCE) == 0u,
               "err=%s verdict=%s flags=%x", lvmps_err_name(err),
               lvmps_tri_name(res.verdict), res.flags);
    {
        lv_auth_grant gg;
        err = e.model->grant_get(e.model->ctx, t_del, 0u, &gg, &e.diag);
        m4au_check(&r, "delegated_grant_stale_after_transfer",
                   err == LV_E_CONSTRAINT_CHANGED &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_AUTH_DETAIL_GRANT_STALE) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }

    /* REAUTH_REQUIRED: all affected T stale, B dropped, no allow until reissue. */
    ev = mk_event((uint32_t)LV_BINDING_LIFECYCLE_REAUTH_REQUIRED,
                  (uint32_t)LV_BINDING_LIFECYCLE_FLAG_NEW_GENERATION, th);
    err = e.model->notify_lifecycle(e.model->ctx, &ev, &e.diag);
    m4au_check(&r, "notify_reauth", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    {
        lv_auth_local_binding got;
        err = e.model->task_get_binding(e.model->ctx, &th, &got, &e.diag);
        m4au_check(&r, "reauth_drops_b",
                   err == LV_E_NOT_READY &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_AUTH_DETAIL_BINDING_MISSING) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }
    err = e.model->grant_get(e.model->ctx, t_ind, 0u, &gout, &e.diag);
    m4au_check(&r, "reauth_invalidates_old_t",
               err == LV_E_CONSTRAINT_CHANGED &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_AUTH_DETAIL_GRANT_STALE) == 0,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    m4au_grant_init(&g, c10, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, th, th, p.snapshot_version, 10u, 1u);
    g.flags = 0u;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    t_new = gout.grant_id;
    err = err == LV_OK
              ? m4au_task_bind(&e, th, th, 2u, 2u, t_new, p.snapshot_version,
                               0u, (uint64_t)LV_MODE_RESTRICTED, &lb)
              : err;
    m4au_check(&r, "reissued_grant_rebinds", err == LV_OK && t_new != 0u,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    o.binding_gen = 2u;
    o.task_gen = 2u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "reauth_reissue_allows",
               err == LV_OK && res.verdict == LV_TRI_LEGAL, "err=%s verdict=%s",
               lvmps_err_name(err), lvmps_tri_name(res.verdict));

    /* STOP_REQUESTED: cell blocked; existing B no longer usable. */
    ev = mk_event((uint32_t)LV_BINDING_LIFECYCLE_STOP_REQUESTED, 0u, th);
    err = e.model->notify_lifecycle(e.model->ctx, &ev, &e.diag);
    err = err == LV_OK ? e.model->notify_lifecycle(e.model->ctx, &ev, &e.diag)
                       : err; /* idempotent */
    m4au_check(&r, "notify_stop_idempotent", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "stop_blocks_subject",
               err == LV_OK && res.verdict == LV_TRI_PROBLEM &&
                   res.reason == LV_REASON_AUTH_DENIED,
               "err=%s verdict=%s reason=%s", lvmps_err_name(err),
               lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));

    /* DESTROYED: B dropped, grants retained (grant_get LV_OK) but unusable. */
    m4au_grant_init(&g, c10, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, ti, ti, p.snapshot_version, 10u, 1u);
    g.flags = 0u;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    t_i = gout.grant_id;
    err = err == LV_OK ? m4au_task_bind(&e, ti, ti, 1u, 1u, t_i,
                                        p.snapshot_version, 0u,
                                        (uint64_t)LV_MODE_RESTRICTED, &lb)
                       : err;
    ev = mk_event((uint32_t)LV_BINDING_LIFECYCLE_DESTROYED, 0u, ti);
    err = err == LV_OK ? e.model->notify_lifecycle(e.model->ctx, &ev, &e.diag)
                       : err;
    m4au_check(&r, "notify_destroyed", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    {
        lv_auth_local_binding got;
        lv_auth_grant gg;
        lv_err e1 = e.model->task_get_binding(e.model->ctx, &ti, &got,
                                              &e.diag);
        lv_err e2 = e.model->grant_get(e.model->ctx, t_i, 0u, &gg, &e.diag);
        m4au_check(&r, "destroyed_drops_b_but_retains_grant",
                   e1 == LV_E_NOT_READY && e2 == LV_OK &&
                       gg.grant_id == t_i,
                   "get_binding=%s grant_get=%s", lvmps_err_name(e1),
                   lvmps_err_name(e2));
    }
    o.subject = ti;
    o.binding_gen = 1u;
    o.task_gen = 1u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "destroyed_grant_unusable",
               err == LV_OK && res.verdict != LV_TRI_LEGAL,
               "err=%s verdict=%s", lvmps_err_name(err),
               lvmps_tri_name(res.verdict));

    /* Parent STOP blocks descendant decisions through the ancestor chain. */
    m4au_grant_init(&g, c10, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, tk, tk, p.snapshot_version, 10u, 1u);
    g.flags = 0u;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    t_k = gout.grant_id;
    err = err == LV_OK ? m4au_task_bind(&e, tk, tk, 1u, 1u, t_k,
                                        p.snapshot_version, 0u,
                                        (uint64_t)LV_MODE_RESTRICTED, &lb)
                       : err;
    o.subject = tk;
    o.binding_gen = 1u;
    o.task_gen = 1u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = err == LV_OK ? e.model->decide(e.model->ctx, &q, &res, &e.diag)
                       : err;
    m4au_check(&r, "child_allowed_before_parent_stop",
               err == LV_OK && res.verdict == LV_TRI_LEGAL, "err=%s verdict=%s",
               lvmps_err_name(err), lvmps_tri_name(res.verdict));
    ev = mk_event((uint32_t)LV_BINDING_LIFECYCLE_STOP_REQUESTED,
                  (uint32_t)LV_BINDING_LIFECYCLE_FLAG_PARENT_STOP, tp);
    err = e.model->notify_lifecycle(e.model->ctx, &ev, &e.diag);
    err = err == LV_OK ? e.model->decide(e.model->ctx, &q, &res, &e.diag)
                       : err;
    m4au_check(&r, "parent_stop_blocks_child_decision",
               err == LV_OK && res.verdict == LV_TRI_PROBLEM &&
                   res.reason == LV_REASON_AUTH_DENIED,
               "err=%s verdict=%s reason=%s", lvmps_err_name(err),
               lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason));

    /* Unknown cell / malformed event. */
    {
        lv_cell_id fake = {M4AU_REALM, 999999u, 1u};
        ev = mk_event((uint32_t)LV_BINDING_LIFECYCLE_FAILED, 0u, fake);
        err = e.model->notify_lifecycle(e.model->ctx, &ev, &e.diag);
        m4au_check(&r, "notify_unknown_cell_stale",
                   err == LV_E_STALE_HANDLE &&
                       e.diag.reason == LV_REASON_HANDLE_STALE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        ev = mk_event((uint32_t)LV_BINDING_LIFECYCLE_FAILED, 0u, tp);
        ev.struct_size = 8u;
        err = e.model->notify_lifecycle(e.model->ctx, &ev, &e.diag);
        m4au_check(&r, "notify_bad_struct_internal", err == LV_E_INTERNAL,
                   "err=%s", lvmps_err_name(err));
    }

    return m4au_finish(&r, "m4_auth_lifecycle_test");
}

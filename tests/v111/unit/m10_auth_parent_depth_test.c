/* M10 WP-13 (MPS-20) regression: bounded, named rejection of an over-deep
 * PARENT_DELEGATE chain in the kernel default authorization model decide().
 * Exactly LVMPS_AUTH_MAX_PARENT_DEPTH (16) delegated hops are verified; the
 * 17th hop fails closed as LV_E_DEPTH_EXCEEDED / LV_REASON_DEPTH_EXCEEDED /
 * auth.parent_depth (not AUTH_UNAVAILABLE/auth.grant_stale). An independent
 * source that allows still yields LEGAL (independent authorization may exceed
 * the parent). The gate path rejects the deep request with no effect. */
#define _DEFAULT_SOURCE
#include "m4_auth_test_util.h"

#define M10_CHAIN_CELLS 18u /* C0 .. C17 */
#define M10_MAX_HOPS 17u

int main(void)
{
    m4au_env e;
    m4au_result r;
    lv_cell_id cells[M10_CHAIN_CELLS];
    lv_cell_id prev;
    lv_binding_key dkey;
    lv_binding_record b;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[1];
    lv_allow_entry ct[1];
    lv_auth_policy_info pinfo;
    lv_auth_grant g;
    lv_auth_grant gout;
    uint64_t gid[M10_MAX_HOPS + 1u];
    lv_auth_local_binding lb16;
    lv_auth_local_binding lb17;
    m4au_query_opts o;
    lv_auth_query q;
    lv_auth_result res;
    lv_auth_source_info si[4];
    uint8_t fbuf[256];
    size_t nsrc = 0u;
    lv_handle target;
    m4au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err;
    uint32_t i;
    int hops;
    int chain_ok = 1;

    memset(&r, 0, sizeof(r));
    memset(&g, 0, sizeof(g));
    memset(gid, 0, sizeof(gid));
    err = m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH);
    m4au_check(&r, "kplug_loads_model",
               err == LV_OK && e.model != NULL && e.v1 != NULL &&
                   e.model->api_version == LVMPS_KERNEL_AUTH_MODEL_API_VERSION,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m4au_finish(&r, "m10_auth_parent_depth_test");
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 8192u, 16u, &e.root);
    prev = e.root;
    for (i = 0u; i < M10_CHAIN_CELLS && err == LV_OK; ++i) {
        err = m4au_add_cell(&e, prev, 512u, 8u, &cells[i]);
        prev = cells[i];
    }
    m4au_check(&r, "nested_cells_c0_to_c17", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        (void)m4au_stop(&e);
        return m4au_finish(&r, "m10_auth_parent_depth_test");
    }
    m4au_key_domain(&e, e.root.instance, &dkey);
    err = m4au_bind_kernel(&e, &dkey, &b);
    m4au_check(&r, "explicit_kernel_default_binding",
               err == LV_OK && b.content_hash != 0u, "err=%s detail=%s",
               lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    m4au_allow(&cp[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    err = m4au_install_p(&e, cp, 1u, 10u, &p);
    m4au_check(&r, "capability_install", err == LV_OK && p.snapshot_version != 0u,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    err = err == LV_OK ? m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo) : err;
    m4au_check(&r, "policy_install", err == LV_OK && pinfo.policy_version == 1u,
               "err=%s", lvmps_err_name(err));
    m4au_allow(&ct[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);

    /* G0: independent root grant for C0, delegable. */
    m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_RESOURCE_OWNER,
                    e.root, M4AU_ISSUER_HASH, cells[0], cells[0],
                    p.snapshot_version, 10u, 0u);
    g.resource_owner = e.root;
    g.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    gid[0] = gout.grant_id;
    m4au_check(&r, "root_grant_issued",
               err == LV_OK && gid[0] != 0u &&
                   gout.source_kind == (uint32_t)LV_AUTH_SOURCE_INDEPENDENT,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");

    /* G1..G17: PARENT_DELEGATE chain C0 -> C1 -> ... -> C17; all target the
     * same instance C0 and stay within the parent Ct/ceiling. */
    for (hops = 1; hops <= (int)M10_MAX_HOPS; ++hops) {
        if (err != LV_OK) {
            chain_ok = 0;
            break;
        }
        m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE,
                        cells[hops - 1], M4AU_ISSUER_HASH, cells[hops],
                        cells[0], p.snapshot_version, 10u, 0u);
        g.resource_owner = e.root;
        g.parent_auth_ref = gid[hops - 1];
        g.parent_auth_version = 1u;
        g.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
        err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
        if (err != LV_OK ||
            gout.source_kind != (uint32_t)LV_AUTH_SOURCE_DELEGATED) {
            chain_ok = 0;
            break;
        }
        gid[hops] = gout.grant_id;
    }
    m4au_check(&r, "delegated_chain_17_grants_issued",
               chain_ok && hops == (int)M10_MAX_HOPS + 1 && err == LV_OK,
               "err=%s hops=%d detail=%s", lvmps_err_name(err), hops,
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (!chain_ok || err != LV_OK) {
        (void)m4au_stop(&e);
        return m4au_finish(&r, "m10_auth_parent_depth_test");
    }

    err = m4au_task_bind(&e, cells[16], cells[0], 1u, 1u, gid[16],
                         p.snapshot_version, 0u,
                         (uint64_t)LV_MODE_RESTRICTED, &lb16);
    m4au_check(&r, "bind_c16_on_16_hop_chain",
               err == LV_OK && lb16.grant_id == gid[16],
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    err = err == LV_OK
              ? m4au_task_bind(&e, cells[17], cells[0], 1u, 1u, gid[17],
                               p.snapshot_version, 0u,
                               (uint64_t)LV_MODE_RESTRICTED, &lb17)
              : err;
    m4au_check(&r, "bind_c17_on_17_hop_chain",
               err == LV_OK && lb17.grant_id == gid[17],
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");

    memset(&o, 0, sizeof(o));
    o.binding_gen = 1u;
    o.task_gen = 1u;
    o.mode = (uint32_t)LV_MODE_RESTRICTED;
    o.effect_kind = (uint32_t)LV_EFFECT_NONE;
    o.target_type = 0x100u;
    o.units = 5u;

    /* Exactly 16 PARENT_DELEGATE hops: verified in full and allowed. */
    o.subject = cells[16];
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "exactly_16_hops_allowed",
               err == LV_OK && res.verdict == LV_TRI_LEGAL &&
                   res.status == LV_OK && res.action == (uint32_t)LV_AUTH_ALLOW &&
                   (res.flags & LV_AUTH_RESULT_FLAG_DELEGATED_SOURCE) != 0u,
               "err=%s verdict=%s status=%s action=%u detail=%s",
               lvmps_err_name(err), lvmps_tri_name(res.verdict),
               lvmps_err_name(res.status), res.action,
               res.diag.detail != NULL ? res.diag.detail : "?");
    err = e.model->explain(e.model->ctx, &q, si, 4u, &nsrc, &res, &e.diag);
    m4au_check(&r, "explain_16_hops_allowed_source",
               err == LV_OK && nsrc == 1u &&
                   si[0].verdict == (uint32_t)LV_TRI_LEGAL &&
                   si[0].matched == 1u && si[0].status == LV_OK &&
                   si[0].reason == LV_REASON_NONE,
               "err=%s nsrc=%zu verdict=%u status=%s reason=%s",
               lvmps_err_name(err), nsrc, si[0].verdict,
               lvmps_err_name(si[0].status),
               lvmps_reason_name(si[0].reason));

    /* 17 hops: named bounded rejection, not AUTH_UNAVAILABLE/grant_stale. */
    o.subject = cells[17];
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    m4au_check(&r, "17_hops_named_depth_rejection",
               err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
                   res.status == LV_E_DEPTH_EXCEEDED &&
                   res.reason == LV_REASON_DEPTH_EXCEEDED &&
                   res.action == (uint32_t)LV_AUTH_UNDECIDED &&
                   res.diag.detail != NULL &&
                   strcmp(res.diag.detail, LVMPS_AUTH_DETAIL_PARENT_DEPTH) == 0 &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_AUTH_DETAIL_PARENT_DEPTH) == 0 &&
                   res.reason != LV_REASON_AUTH_UNAVAILABLE &&
                   strcmp(res.diag.detail, LVMPS_AUTH_DETAIL_GRANT_STALE) != 0,
               "err=%s verdict=%s status=%s reason=%s action=%u detail=%s",
               lvmps_err_name(err), lvmps_tri_name(res.verdict),
               lvmps_err_name(res.status), lvmps_reason_name(res.reason),
               res.action,
               res.diag.detail != NULL ? res.diag.detail : "?");
    m4au_check(&r, "api_detail_token_is_parent_depth",
               strcmp("auth.parent_depth",
                      LVMPS_AUTH_DETAIL_PARENT_DEPTH) == 0 &&
                   LVMPS_AUTH_MAX_PARENT_DEPTH == 16u,
               "token=%s bound=%u", LVMPS_AUTH_DETAIL_PARENT_DEPTH,
               (unsigned)LVMPS_AUTH_MAX_PARENT_DEPTH);
    err = e.model->explain(e.model->ctx, &q, si, 4u, &nsrc, &res, &e.diag);
    m4au_check(&r, "explain_17_hops_source_depth_status",
               err == LV_OK && nsrc == 1u &&
                   si[0].verdict == (uint32_t)LV_TRI_UNDECIDABLE &&
                   si[0].matched == 0u &&
                   si[0].status == LV_E_DEPTH_EXCEEDED &&
                   si[0].reason == LV_REASON_DEPTH_EXCEEDED &&
                   res.status == LV_E_DEPTH_EXCEEDED &&
                   res.reason == LV_REASON_DEPTH_EXCEEDED,
               "err=%s nsrc=%zu src_status=%s src_reason=%s agg_status=%s",
               lvmps_err_name(err), nsrc, lvmps_err_name(si[0].status),
               lvmps_reason_name(si[0].reason), lvmps_err_name(res.status));

    /* Gate/AUTH hook path: same named depth rejection, no target effect. */
    err = m4au_issue(&e, cells[0], 0x100u, &target);
    memset(&obs, 0, sizeof(obs));
    memset(&report, 0, sizeof(report));
    memset(&diag, 0, sizeof(diag));
    if (err == LV_OK) {
        err = m4au_gate_admit(&e, cells[17], target, 0x100u,
                              (uint32_t)LV_EFFECT_NONE, 5u, 1u, 1u,
                              lb17.auth_version, &obs, &report, &diag);
    }
    m4au_check(&r, "gate_17_hops_depth_rejected_no_effect",
               err == LV_E_DEPTH_EXCEEDED && obs.calls == 0 &&
                   obs.effects == 0 && diag.reason == LV_REASON_DEPTH_EXCEEDED,
               "err=%s reason=%s calls=%d effects=%d", lvmps_err_name(err),
               lvmps_reason_name(diag.reason), obs.calls, obs.effects);

    /* An independent authorization for C17 (root domain owner, same target)
     * still allows: the depth bound only invalidates the delegated source. */
    m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, cells[17], cells[0], p.snapshot_version,
                    10u, 0u);
    g.flags = LV_AUTH_GRANT_FLAG_NONE;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    m4au_check(&r, "independent_grant_for_c17_issued",
               err == LV_OK &&
                   gout.source_kind == (uint32_t)LV_AUTH_SOURCE_INDEPENDENT,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = err == LV_OK ? e.model->decide(e.model->ctx, &q, &res, &e.diag) : err;
    m4au_check(&r, "independent_allow_overrides_depth_rejection",
               err == LV_OK && res.verdict == LV_TRI_LEGAL &&
                   res.status == LV_OK && res.action == (uint32_t)LV_AUTH_ALLOW &&
                   (res.flags & LV_AUTH_RESULT_FLAG_INDEPENDENT_SOURCE) != 0u &&
                   (res.flags & LV_AUTH_RESULT_FLAG_DELEGATED_SOURCE) == 0u,
               "err=%s verdict=%s status=%s flags=%x detail=%s",
               lvmps_err_name(err), lvmps_tri_name(res.verdict),
               lvmps_err_name(res.status), res.flags,
               res.diag.detail != NULL ? res.diag.detail : "?");

    (void)m4au_stop(&e);
    return m4au_finish(&r, "m10_auth_parent_depth_test");
}

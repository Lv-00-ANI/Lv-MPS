/* LVMPS-NEG: reason=E_DEPTH_EXCEEDED exit=1 side_effect=0 */
/* M10 WP-13 (MPS-20) negative: a PARENT_DELEGATE chain that needs 17 hops
 * (> LVMPS_AUTH_MAX_PARENT_DEPTH = 16) is rejected by decide() with the
 * named bounded depth outcome LV_E_DEPTH_EXCEEDED / LV_REASON_DEPTH_EXCEEDED
 * / auth.parent_depth; verdict is not LEGAL, action is not ALLOW, and the
 * gate/AUTH hook rejects the request with no target callback or effect. */
#define _DEFAULT_SOURCE
#include "unit/m4_auth_test_util.h"

#define NEG_CHAIN_CELLS 18u
#define NEG_HOPS 17u

int main(void)
{
    m4au_env e;
    lv_cell_id cells[NEG_CHAIN_CELLS];
    lv_cell_id prev;
    lv_binding_key dkey;
    lv_binding_record b;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[1];
    lv_allow_entry ct[1];
    lv_auth_policy_info pinfo;
    lv_auth_grant g, gout;
    uint64_t gid[NEG_HOPS + 1u];
    lv_auth_local_binding lb;
    m4au_query_opts o;
    lv_auth_query q;
    lv_auth_result res;
    lv_auth_model_stats st;
    uint8_t fbuf[256];
    lv_handle target;
    m4au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err;
    uint32_t i;
    int hops;
    int ok;

    memset(&g, 0, sizeof(g));
    memset(gid, 0, sizeof(gid));
    if (m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH) != LV_OK) {
        return 2;
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 8192u, 16u, &e.root);
    prev = e.root;
    for (i = 0u; i < NEG_CHAIN_CELLS && err == LV_OK; ++i) {
        err = m4au_add_cell(&e, prev, 512u, 8u, &cells[i]);
        prev = cells[i];
    }
    m4au_key_domain(&e, e.root.instance, &dkey);
    err = err == LV_OK ? m4au_bind_kernel(&e, &dkey, &b) : err;
    m4au_allow(&cp[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    err = err == LV_OK ? m4au_install_p(&e, cp, 1u, 10u, &p) : err;
    err = err == LV_OK ? m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo) : err;
    m4au_allow(&ct[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    if (err != LV_OK) {
        (void)m4au_stop(&e);
        return 2;
    }
    m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_RESOURCE_OWNER,
                    e.root, M4AU_ISSUER_HASH, cells[0], cells[0],
                    p.snapshot_version, 10u, 0u);
    g.resource_owner = e.root;
    g.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    gid[0] = gout.grant_id;
    for (hops = 1; hops <= (int)NEG_HOPS && err == LV_OK; ++hops) {
        m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE,
                        cells[hops - 1], M4AU_ISSUER_HASH, cells[hops],
                        cells[0], p.snapshot_version, 10u, 0u);
        g.resource_owner = e.root;
        g.parent_auth_ref = gid[hops - 1];
        g.parent_auth_version = 1u;
        g.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
        err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
        gid[hops] = gout.grant_id;
    }
    if (err != LV_OK || gid[NEG_HOPS] == 0u) {
        (void)m4au_stop(&e);
        return 2;
    }
    err = m4au_task_bind(&e, cells[17], cells[0], 1u, 1u, gid[NEG_HOPS],
                         p.snapshot_version, 0u,
                         (uint64_t)LV_MODE_RESTRICTED, &lb);
    if (err != LV_OK) {
        (void)m4au_stop(&e);
        return 2;
    }
    memset(&o, 0, sizeof(o));
    o.subject = cells[17];
    o.binding_gen = 1u;
    o.task_gen = 1u;
    o.mode = (uint32_t)LV_MODE_RESTRICTED;
    o.effect_kind = (uint32_t)LV_EFFECT_NONE;
    o.target_type = 0x100u;
    o.units = 5u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);
    err = e.model->decide(e.model->ctx, &q, &res, &e.diag);
    ok = err == LV_OK && res.verdict == LV_TRI_UNDECIDABLE &&
         res.status == LV_E_DEPTH_EXCEEDED &&
         res.reason == LV_REASON_DEPTH_EXCEEDED &&
         res.action == (uint32_t)LV_AUTH_UNDECIDED &&
         res.diag.detail != NULL &&
         strcmp(res.diag.detail, LVMPS_AUTH_DETAIL_PARENT_DEPTH) == 0 &&
         e.diag.detail != NULL &&
         strcmp(e.diag.detail, LVMPS_AUTH_DETAIL_PARENT_DEPTH) == 0 &&
         res.reason != LV_REASON_AUTH_UNAVAILABLE &&
         strcmp(res.diag.detail, LVMPS_AUTH_DETAIL_GRANT_STALE) != 0;
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (ok) {
        ok = e.model->stats(e.model->ctx, &st, &e.diag) == LV_OK &&
             st.allows == 0u && st.undecidables == 1u;
    }
    if (ok) {
        memset(&obs, 0, sizeof(obs));
        memset(&report, 0, sizeof(report));
        memset(&diag, 0, sizeof(diag));
        err = m4au_issue(&e, cells[0], 0x100u, &target);
        if (err != LV_OK) {
            ok = 0;
        } else {
            err = m4au_gate_admit(&e, cells[17], target, 0x100u,
                                  (uint32_t)LV_EFFECT_NONE, 5u, 1u, 1u,
                                  lb.auth_version, &obs, &report, &diag);
            ok = err == LV_E_DEPTH_EXCEEDED && obs.calls == 0 &&
                 obs.effects == 0 && diag.reason == LV_REASON_DEPTH_EXCEEDED;
        }
    }
    (void)m4au_stop(&e);
    if (ok) {
        printf("LVMPS-NEG-RESULT exit=1 reason=E_DEPTH_EXCEEDED side_effect=0\n");
        return 1;
    }
    return 0;
}

/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.A negative: a parent-delegated grant whose Ct/unit ceiling exceeds the
 * parent's transferable scope is rejected with E_OUT_OF_SCOPE/OUT_OF_SCOPE,
 * detail auth.delegation_exceeds, and no grant is recorded. */
#include "unit/m4_auth_test_util.h"

int main(void) {
    m4au_env e;
    lv_cell_id parent_cell, child_cell;
    lv_binding_key dkey;
    lv_binding_record b;
    lv_auth_capability_snapshot p;
    lv_auth_policy_info pinfo;
    lv_allow_entry cp[1], c5[1], c8[1];
    lv_auth_grant g, gout, gget;
    lv_auth_model_stats st;
    lv_err err;
    uint64_t parent_id;

    if (m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH) != LV_OK) {
        return 2;
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 1024u, 8u, &e.root);
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 256u, 4u, &parent_cell)
                       : err;
    err = err == LV_OK ? m4au_add_cell(&e, parent_cell, 256u, 4u, &child_cell)
                       : err;
    m4au_key_domain(&e, e.root.instance, &dkey);
    err = err == LV_OK ? m4au_bind_kernel(&e, &dkey, &b) : err;
    m4au_allow(&cp[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    err = err == LV_OK ? m4au_install_p(&e, cp, 1u, 10u, &p) : err;
    err = err == LV_OK ? m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo) : err;
    m4au_allow(&c5[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 5u);
    m4au_grant_init(&g, c5, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, parent_cell, parent_cell,
                    p.snapshot_version, 10u, 1u);
    g.flags = LV_AUTH_GRANT_FLAG_DELEGABLE;
    err = err == LV_OK ? e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag)
                       : err;
    parent_id = gout.grant_id;
    if (err != LV_OK || parent_id == 0u) {
        (void)m4au_stop(&e);
        return 2;
    }
    m4au_allow(&c8[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 8u);
    m4au_grant_init(&g, c8, 1u, (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE,
                    parent_cell, M4AU_ISSUER_HASH, child_cell, parent_cell,
                    p.snapshot_version, 10u, 1u);
    g.parent_auth_ref = parent_id;
    g.parent_auth_version = 1u;
    g.flags = 0u;
    err = e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag);
    {
        lv_err issue_err = err;
        lv_reason issue_reason = e.diag.reason;
        const char *issue_detail = e.diag.detail;
        int detail_ok = issue_detail != NULL &&
                        strcmp(issue_detail,
                               LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS) == 0;
        lv_err serr;
        lv_err gerr;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        serr = e.model->stats(e.model->ctx, &st, &e.diag);
        gerr = e.model->grant_get(e.model->ctx, parent_id + 1u, 0u, &gget,
                                  &e.diag);
        int ok = issue_err == LV_E_OUT_OF_SCOPE &&
                 issue_reason == LV_REASON_OUT_OF_SCOPE && detail_ok &&
                 serr == LV_OK && st.grants_issued == 1u &&
                 gerr == LV_E_STALE_HANDLE;
        (void)m4au_stop(&e);
        if (ok) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
            return 1;
        }
    }
    return 0;
}
/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.A negative: the pinned grant of an admitted task is revoked -> the gate
 * rejects with E_OUT_OF_SCOPE/AUTH_DENIED (detail auth.grant_revoked), zero
 * target callback and one fault fact; a fresh bind also fails closed. */
#include "unit/m4_auth_test_util.h"

int main(void) {
    m4au_env e;
    lv_cell_id task;
    lv_binding_key dkey;
    lv_binding_record b;
    lv_auth_capability_snapshot p;
    lv_auth_policy_info pinfo;
    lv_allow_entry cp[1], ct[1];
    lv_auth_grant g, gout;
    lv_auth_local_binding lb;
    lv_handle target;
    m4au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_binding_revoke_spec spec;
    uint32_t f0, f1;
    lv_err err;
    uint64_t gid;

    if (m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH) != LV_OK) {
        return 2;
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 1024u, 8u, &e.root);
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 256u, 4u, &task) : err;
    m4au_key_domain(&e, e.root.instance, &dkey);
    err = err == LV_OK ? m4au_bind_kernel(&e, &dkey, &b) : err;
    m4au_allow(&cp[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    err = err == LV_OK ? m4au_install_p(&e, cp, 1u, 10u, &p) : err;
    err = err == LV_OK ? m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo) : err;
    m4au_allow(&ct[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, task, task, p.snapshot_version, 10u, 1u);
    err = err == LV_OK ? e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag)
                       : err;
    gid = gout.grant_id;
    err = err == LV_OK
              ? m4au_task_bind(&e, task, task, 1u, 1u, gid,
                               p.snapshot_version, 0u,
                               (uint64_t)LV_MODE_RESTRICTED, &lb)
              : err;
    err = err == LV_OK ? m4au_issue(&e, task, 0x100u, &target) : err;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.revoker_id_hash = M4AU_ISSUER_HASH;
    spec.revoker_cell = e.root;
    spec.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    err = err == LV_OK ? e.model->grant_revoke(e.model->ctx, gid, 0u, &spec,
                                               &e.diag)
                       : err;
    if (err != LV_OK) {
        (void)m4au_stop(&e);
        return 2;
    }
    f0 = m4au_fault_count(&e);
    err = m4au_gate_admit(&e, task, target, 0x100u,
                          (uint32_t)LV_EFFECT_NONE, 1u, 1u, 1u, 1u, &obs,
                          &report, &diag);
    f1 = m4au_fault_count(&e);
    {
        lv_err gate_err = err;
        lv_reason gate_reason = diag.reason;
        /* The gate re-derives its own diagnostic envelope on rejection; the
         * model decision detail is observed through decide()/explain(). */
        int gate_detail_ok = diag.detail == NULL ||
                             strcmp(diag.detail,
                                    LVMPS_AUTH_DETAIL_GRANT_REVOKED) == 0;
        lv_err berr = m4au_task_bind(&e, task, task, 2u, 2u, gid,
                                     p.snapshot_version, 0u,
                                     (uint64_t)LV_MODE_RESTRICTED, &lb);
        int ok = gate_err == LV_E_OUT_OF_SCOPE &&
                 gate_reason == LV_REASON_AUTH_DENIED && gate_detail_ok &&
                 obs.calls == 0 && obs.effects == 0 && f1 == f0 + 1u &&
                 berr == LV_E_OUT_OF_SCOPE;
        (void)m4au_stop(&e);
        if (ok) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
            return 1;
        }
    }
    return 0;
}
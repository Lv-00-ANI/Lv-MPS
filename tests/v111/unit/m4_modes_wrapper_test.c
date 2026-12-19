/* M4.B unit (wrapper integration): loads the REAL kplug_kernel_auth.so through
 * the kernel plugin loader and resolves lvmps_mode_ops_v1 (public export);
 * exercises the ops contract exactly as an external consumer would: default
 * restricted, explicit domain-owner/kernel-path grants, governed unrestricted
 * cell creation, cell_mode, revocation/supersede, stats and clean unload.
 * The fake auth host paths (DOMAIN_AUTH_PLUGIN with a test provider) are
 * covered by m4_modes_grant_test; this test verifies the real wrapper wiring.
 */
#include "unit/m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    m4mu_result r = {0, 0};
    lv_cell_id root, p, u, cid = {0u, 0u, 0u};
    lv_binding_key kd, k0;
    lv_binding_record req, out, got;
    lv_mode_check_result cr;
    lv_binding_revoke_spec rs;
    lv_mode_stats st;
    lv_cell_spec sp;
    uint64_t owner_id = UINT64_C(0xD0D0D0D0D0D0D0D0);
    uint64_t kp_id = UINT64_C(0x4B45524E454C3031);
    lv_err err;

    err = m4mu_start_wrapper(&e, 0u);
    if (err != LV_OK) {
        printf("FAIL wrapper start err=%u detail=%s\n", err,
               e.diag.detail ? e.diag.detail : "-");
        return 1;
    }
    m4mu_check(&r, "wrapper_mode_ops_exported",
               e.ops != NULL && e.ops->api_version == LVMPS_MODE_API_VERSION &&
                   e.ops->struct_size == (uint32_t)sizeof(lv_mode_service_ops),
               "ops=%p", (void *)e.ops);
    m4mu_check(&r, "wrapper_ops_complete",
               e.ops->grant_issue != NULL && e.ops->grant_get != NULL &&
                   e.ops->grant_revoke != NULL && e.ops->grant_check != NULL &&
                   e.ops->cell_add != NULL && e.ops->cell_mode != NULL &&
                   e.ops->cross_check != NULL &&
                   e.ops->notify_lifecycle != NULL && e.ops->stats != NULL,
               "function pointers missing");

    err = m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root);
    m4mu_check(&r, "wrapper_root_restricted", err == LV_OK, "err=%u", err);
    kd = m4mu_key_domain(M4MU_REALM, root.instance);
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    owner_id, root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    m4mu_check(&r, "wrapper_grant_issue",
               err == LV_OK && out.record_generation == 1u &&
                   out.content_hash != 0u,
               "err=%u gen=%llu detail=%s", err,
               (unsigned long long)out.record_generation,
               e.diag.detail ? e.diag.detail : "-");
    err = m4mu_grant_check(&e, &kd, NULL, &cr);
    m4mu_check(&r, "wrapper_grant_check",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE &&
                   cr.mode == LV_MODE_UNRESTRICTED &&
                   cr.grant_generation == 1u,
               "err=%u state=%u", err, cr.state);
    err = m4mu_add_restricted(&e, root, &p);
    m4mu_check(&r, "wrapper_parent_restricted", err == LV_OK, "err=%u", err);
    err = m4mu_add_unrestricted(&e, p, &kd, 1u, &u);
    m4mu_check(&r, "wrapper_cell_add_unrestricted", err == LV_OK,
               "err=%u detail=%s", err, e.diag.detail ? e.diag.detail : "-");
    if (err == LV_OK) {
        err = m4mu_cell_mode(&e, u, &cr);
        m4mu_check(&r, "wrapper_cell_mode_active",
                   err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE &&
                       cr.mode == LV_MODE_UNRESTRICTED,
                   "err=%u state=%u detail=%s", err, cr.state,
                   e.diag.detail ? e.diag.detail : "-");
    }
    /* restricted default path through the wrapper */
    memset(&sp, 0, sizeof(sp));
    sp.parent = p;
    sp.mode = (uint32_t)LV_MODE_RESTRICTED;
    sp.max_inflight = 8u;
    sp.quota_units = 1000u;
    lvmps_diag_clear(&e.diag);
    err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, NULL, 0u, &cid, &e.diag);
    m4mu_check(&r, "wrapper_cell_add_restricted", err == LV_OK,
               "err=%u detail=%s", err, e.diag.detail ? e.diag.detail : "-");
    if (err == LV_OK) {
        (void)m4mu_advance(e.cells, cid);
        err = m4mu_cell_mode(&e, cid, &cr);
        m4mu_check(&r, "wrapper_restricted_cell_mode",
                   err == LV_OK && cr.state == LV_BINDING_STATE_ABSENT &&
                       cr.mode == LV_MODE_RESTRICTED,
                   "err=%u state=%u", err, cr.state);
    }
    /* self-grant through the wrapper is still rejected */
    {
        lv_binding_key kc = m4mu_key_cell(root, 0u);
        m4mu_fill_grant(&req, kc,
                        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, owner_id,
                        root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
        err = m4mu_issue(&e, &req, &out);
        m4mu_check(&r, "wrapper_self_grant_denied",
                   err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_MODE_DETAIL_SELF_GRANT) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
    }
    /* kernel root via DOMAIN{0} + KERNEL_MATERIAL through the real wrapper */
    k0 = m4mu_key_domain(M4MU_REALM, 0u);
    m4mu_fill_grant(&req, k0, (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH,
                    kp_id, (lv_cell_id){0u, 0u, 0u},
                    (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL, 0u, 0u, 0u, NULL,
                    0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    m4mu_check(&r, "wrapper_kernel_root_grant",
               err == LV_OK && out.record_generation == 1u,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    {
        lv_cell_spec ksp;
        lv_cell_id kroot;
        memset(&ksp, 0, sizeof(ksp));
        ksp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        ksp.max_inflight = 8u;
        ksp.quota_units = 1000u;
        lvmps_diag_clear(&e.diag);
        err = e.ops->cell_add(e.ops->ctx, e.cells, &ksp, &k0, 0u, &kroot,
                              &e.diag);
        m4mu_check(&r, "wrapper_kernel_root_created", err == LV_OK,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        if (err == LV_OK) {
            (void)m4mu_advance(e.cells, kroot);
            err = m4mu_cell_mode(&e, kroot, &cr);
            m4mu_check(&r, "wrapper_kernel_root_active",
                       err == LV_OK &&
                           cr.state == LV_BINDING_STATE_ACTIVE,
                       "err=%u state=%u", err, cr.state);
        }
    }
    /* revoke the domain grant and verify fail-closed + stats */
    m4mu_fill_revoke(&rs, owner_id, root,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER);
    err = m4mu_revoke(&e, &kd, 1u, &rs);
    m4mu_check(&r, "wrapper_revoke", err == LV_OK, "err=%u", err);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "wrapper_cell_mode_after_revoke",
               err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
               "err=%u detail=%s", err,
               e.diag.detail ? e.diag.detail : "-");
    memset(&got, 0, sizeof(got));
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_get(e.ops->ctx, &kd, &got, &e.diag);
    m4mu_check(&r, "wrapper_grant_get_revoked",
               err == LV_E_OUT_OF_SCOPE && got.record_generation == 2u &&
                   (got.flags & LV_BINDING_FLAG_REVOKED) != 0u,
               "err=%u gen=%llu detail=%s", err,
               (unsigned long long)got.record_generation,
               e.diag.detail ? e.diag.detail : "-");
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.ops->stats(e.ops->ctx, &st, &e.diag);
    m4mu_check(&r, "wrapper_stats",
               err == LV_OK && st.grants_issued == 2u &&
                   st.grants_revoked == 1u &&
                   st.cells_created_unrestricted == 2u &&
                   st.active_grants == 1u && st.self_grants_denied == 1u,
               "err=%u issued=%llu revoked=%llu created=%llu active=%u",
               err, (unsigned long long)st.grants_issued,
               (unsigned long long)st.grants_revoked,
               (unsigned long long)st.cells_created_unrestricted,
               st.active_grants);
    err = m4mu_stop(&e);
    m4mu_check(&r, "wrapper_unload_clean", err == LV_OK, "err=%u", err);
    return m4mu_finish(&r, "m4_modes_wrapper");
}

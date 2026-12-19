/* M4.B adversarial: forged/laundering inputs against the mode service, the
 * governed Cell creation and the gate. Every forged attempt must be rejected
 * with a closed error and produce zero state: no grant, no Cell, no target
 * callback. After the whole matrix the grant/cell counters must still be 0.
 */
#include "unit/m4_modes_test_util.h"

int main(void) {
    m4mu_env e;
    m4mu_result r = {0, 0};
    lv_cell_id root, root2, p, cid = {0u, 0u, 0u};
    lv_binding_key kd, kd2, kc, kk;
    lv_binding_record req, out;
    lv_cell_spec sp;
    lv_mode_stats st;
    lv_cell_id chbuf[16];
    size_t before = 0u, after = 0u;
    static uint8_t proof[LVMPS_BINDING_PROOF_MAX + 8u];
    uint8_t cond_byte = 0xAAu;
    lv_err err;
    lv_handle h_u = {0}, h_r = {0};
    lv_gate_request greq;
    m4mu_target_obs obs;
    lv_diag gd;
    uint32_t faults0;
    int fail_count = 0;

    memset(proof, 0x5A, sizeof(proof));
    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        printf("FAIL setup\n");
        return 1;
    }
    (void)m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root);
    (void)m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root2);
    (void)m4mu_add_restricted(&e, root, &p);
    kd = m4mu_key_domain(M4MU_REALM, root.instance);
    kd2 = m4mu_key_domain(M4MU_REALM, root2.instance);
    kc = m4mu_key_cell(root, 0u);
    kk = m4mu_key_kernel(M4MU_REALM, 0x1234u, 1u);
    if (lvmps_cell_core_children(e.cells, &root, chbuf, 16u, &before) !=
        LV_OK) {
        return 1;
    }

#define ADV_EXPECT(cond, name)                                               \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("FAIL %s: err=%u reason=%s detail=%s\n", name, err,       \
                   lvmps_reason_name(e.diag.reason),                         \
                   e.diag.detail ? e.diag.detail : "-");                     \
            fail_count++;                                                    \
        } else {                                                             \
            printf("PASS %s\n", name);                                       \
        }                                                                    \
    } while (0)

    /* 1: non-zero request generation / content hash are rejected as args */
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    req.record_generation = 5u;
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_INTERNAL && e.diag.reason == LV_REASON_INTERNAL,
               "forge_request_generation");
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    req.content_hash = 0xDEADBEEFu;
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_INTERNAL && e.diag.reason == LV_REASON_INTERNAL,
               "forge_request_content_hash");

    /* 2: unknown flag / relation / grantor / key reserved bits */
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0x80u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_INTERNAL, "forge_unknown_flag");
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0x80u, 0u);
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_INTERNAL, "forge_unknown_relation");
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    0u, root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_INTERNAL, "forge_zero_grantor");
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    req.key.reserved = 1u;
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_INTERNAL, "forge_key_reserved");

    /* 3: DOMAIN{0} without KERNEL_MATERIAL; oversized proof; bad conditions */
    {
        lv_binding_key k0 = m4mu_key_domain(M4MU_REALM, 0u);
        m4mu_fill_grant(&req, k0, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                        UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
        err = m4mu_issue(&e, &req, &out);
        ADV_EXPECT(err == LV_E_INTERNAL, "forge_domain_zero_non_material");
    }
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, proof,
                    sizeof(proof), 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_TYPE_MISMATCH, "forge_oversized_proof");
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    req.u.mode.conditions.ptr = &cond_byte;
    req.u.mode.conditions.len = 1u;
    req.u.mode.conditions_codec = 0u;
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_TYPE_MISMATCH, "forge_conditions_codec");

    /* 4: wrong authority / restricted-parent / self / kernel component */
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_CHECKER_PLUGIN,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_PLUGIN_DECLARES) == 0,
               "forge_checker_authority");
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), p, 0u, 1u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_RESTRICTED_PARENT) == 0,
               "forge_derived_restricted_grantor");
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH,
                    UINT64_C(0x77), (lv_cell_id){0u, 0u, 0u}, 0u, 0u, 0u, 0u,
                    NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED) == 0,
               "forge_kernel_path_no_material");
    m4mu_fill_grant(&req, kk, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail,
                          LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED) == 0,
               "forge_kernel_component_user_authority");
    m4mu_fill_grant(&req, kc, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_SELF_GRANT) == 0,
               "forge_self_cell_grant");

    /* 5: cell_add with forged/foreign keys and generation */
    memset(&sp, 0, sizeof(sp));
    sp.parent = p;
    sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    sp.max_inflight = 8u;
    sp.quota_units = 1000u;
    err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &kc, 0u, &cid, &e.diag);
    ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_GRANT_SCOPE) == 0 &&
                   cid.instance == 0u,
               "forge_cell_add_cell_scope_key");
    err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &kd2, 0u, &cid, &e.diag);
    ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_GRANT_SCOPE) == 0 &&
                   cid.instance == 0u,
               "forge_cell_add_foreign_domain");
    err = e.ops->cell_add(e.ops->ctx, e.cells, &sp, &kd, 0u, &cid, &e.diag);
    ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_MODE_DETAIL_GRANT_MISSING) == 0 &&
                   cid.instance == 0u,
               "forge_cell_add_no_grant");

    /* 6: gate laundering attempts (restricted actor / forged target tags) */
    {
        lv_binding_key kd_b = kd;
        lv_cell_id u;
        lv_handle hu_good;
        lv_binding_record breq;
        /* first create a legitimate unrestricted Cell for target handles */
        m4mu_fill_grant(&breq, kd_b,
                        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                        UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
        if (m4mu_issue(&e, &breq, &out) != LV_OK ||
            m4mu_add_unrestricted(&e, p, &kd_b, 1u, &u) != LV_OK ||
            m4mu_issue_handle(&e, u, 0x6101u, LV_MODE_UNRESTRICTED,
                              &hu_good) != LV_OK) {
            printf("FAIL setup legitimate cell\n");
            return 1;
        }
        (void)m4mu_issue_handle(&e, root, 0x6102u, LV_MODE_RESTRICTED, &h_r);
        h_u = hu_good;
        if (m4mu_set_versions(&e, p) != LV_OK) {
            return 1;
        }
        /* restricted actor p using an unrestricted target */
        faults0 = m4mu_fault_count(&e);
        m4mu_fill_request(&e, p, h_u, LV_MODE_UNRESTRICTED, &greq);
        err = m4mu_invoke(&e, &greq, &obs, &gd);
        ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && obs.calls == 0 &&
                       gd.reason == LV_REASON_MODE_VIOLATION &&
                       m4mu_fault_count(&e) == faults0 + 1u,
                   "gate_restricted_actor_unrestricted_target");
        /* request mode says restricted while the target tag is unrestricted */
        m4mu_fill_request(&e, p, h_u, LV_MODE_RESTRICTED, &greq);
        err = m4mu_invoke(&e, &greq, &obs, &gd);
        ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && obs.calls == 0 &&
                       gd.reason == LV_REASON_MODE_VIOLATION,
                   "gate_target_mode_tag_mismatch");
        /* mutated handle token */
        {
            lv_handle mutated = h_r;
            mutated.generation ^= 1u;
            m4mu_fill_request(&e, p, mutated, LV_MODE_RESTRICTED, &greq);
            err = m4mu_invoke(&e, &greq, &obs, &gd);
            ADV_EXPECT(err == LV_E_STALE_HANDLE && obs.calls == 0,
                       "gate_mutated_handle");
        }
        /* cross_check with forged tags is rejected */
        {
            lv_mode_cross_check cc;
            memset(&cc, 0, sizeof(cc));
            cc.struct_size = (uint32_t)sizeof(cc);
            cc.actor = p;
            cc.actor_mode = (uint32_t)LV_MODE_UNRESTRICTED;
            cc.requested_mode = (uint32_t)LV_MODE_UNRESTRICTED;
            cc.target = h_u;
            cc.target_mode = (uint32_t)LV_MODE_UNRESTRICTED;
            cc.effect_kind = (uint32_t)LV_EFFECT_NONE;
            cc.direction = (uint32_t)LV_MODE_CROSS_SAME;
            lvmps_diag_clear(&e.diag);
            err = e.ops->cross_check(e.ops->ctx, &cc, &e.diag);
            ADV_EXPECT(err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                           strcmp(e.diag.detail,
                                  LVMPS_MODE_DETAIL_TAG_MISMATCH) == 0,
                       "cross_forged_actor_mode");
            cc.actor_mode = (uint32_t)LV_MODE_RESTRICTED;
            cc.target_mode = (uint32_t)LV_MODE_RESTRICTED;
            cc.requested_mode = LVMPS_MODE_ANY;
            lvmps_diag_clear(&e.diag);
            err = e.ops->cross_check(e.ops->ctx, &cc, &e.diag);
            ADV_EXPECT(err == LV_E_INTERNAL, "cross_sentinel_mode");
        }
    }

    /* 7: state must reflect only the legitimate baseline (1 grant, 1 cell) */
    if (lvmps_cell_core_children(e.cells, &root, chbuf, 16u, &after) != LV_OK) {
        return 1;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.ops->stats(e.ops->ctx, &st, &e.diag);
    ADV_EXPECT(after == before, "no_forged_cell_created");
    ADV_EXPECT(st.grants_issued == 1u && st.active_grants == 1u,
               "no_forged_grant_stored");
    ADV_EXPECT(st.cells_created_unrestricted == 1u, "only_baseline_cell");
    ADV_EXPECT(st.restricted_parent_denied == 1u && st.self_grants_denied == 1u &&
                   st.plugin_declares_denied == 1u,
               "denial_counters");

    (void)m4mu_stop(&e);
    r.passed = 26 - fail_count;
    r.failed = fail_count;
    return m4mu_finish(&r, "m4_modes_adv_tamper");
}

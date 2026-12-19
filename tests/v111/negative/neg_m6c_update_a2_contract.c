/* LVMPS-NEG: reason=OWNER_MISMATCH exit=1 side_effect=0 */
/* A2: a candidate-supplied weaker contract (same rule generation but changed
 * item expectation, recomputed contract_hash) must be rejected as
 * update.self_approval before any per-item evaluation. */
#include "unit/m6c_update_test_util.h"
int main(void)
{
    static m6cu_env e; lv_diag d; lv_err err;
    lv_program_image img; lv_initial_material_entry entries[8]; lv_initial_plan plan;
    lv_deployment_record dep; lv_update_rule_ref nr; lv_update_candidate cand;
    lv_update_governance gov; lv_update_stage_request sr; lv_update_attempt att, st;
    lv_update_compat_decl decl; lv_update_current_bottom cur; lv_update_compat_request cr;
    lv_update_compat_result cres; lv_update_a0_request a0r; lv_update_a1_request a1r;
    lv_update_check_result ck; lv_update_product_item pitems[3]; lv_update_product prod;
    lv_update_a2_item unwanted[3]; lv_update_a2_contract weak; lv_update_a2_request a2r;
    uint64_t h = 0u;
    if (!m6cu_env_init(&e, "a2self")) return 2;
    if (!m6cu_open_update(&e)) return 2;
    m6cu_make_image(&e, &img, 0u, M6CU_NEW_IMAGE_COMMIT);
    m6cu_make_plan(&e, &plan, entries, 0u);
    m6cu_make_deployment(&e, &dep, &img, 0u, "deploy-a2self");
    m6cu_make_rules(&e, &nr, 2u, M6CU_NEW_IMAGE_COMMIT, "rules:gen2",
                    UINT64_C(0x2222222222222222), UINT64_C(0xDDDDDDDDDDDDDDDD),
                    UINT64_C(0xEEEEEEEEEEEEEEEE));
    m6cu_make_candidate(&cand, &img, &plan, &nr, &dep, e.staging_dir,
                        LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP);
    m6cu_make_gov(&e, &gov);
    memset(&sr, 0, sizeof(sr)); sr.struct_size = (uint32_t)sizeof(sr);
    sr.gov = gov; sr.candidate = &cand;
    if (lvmps_update_service_ops_v1()->stage(e.upd, &sr, &att, &d) != LV_OK) return 2;
    m6cu_make_compat_requests(&decl, &cur);
    memset(&cr, 0, sizeof(cr)); cr.struct_size = (uint32_t)sizeof(cr); cr.attempt_id = att.attempt_id;
    cr.decl = &decl; cr.current = &cur;
    if (lvmps_update_service_ops_v1()->check_compat(e.upd, &cr, &cres, &d) != LV_OK) return 2;
    memset(&a0r, 0, sizeof(a0r)); a0r.struct_size = (uint32_t)sizeof(a0r);
    a0r.flags = LV_UPDATE_CHECK_FLAG_VERIFY_ARTIFACTS; a0r.attempt_id = att.attempt_id;
    if (lvmps_update_service_ops_v1()->check_a0(e.upd, &a0r, &ck, &d) != LV_OK) return 2;
    memset(&a1r, 0, sizeof(a1r)); a1r.struct_size = (uint32_t)sizeof(a1r);
    a1r.attempt_id = att.attempt_id; a1r.budget_steps = 4096u;
    a1r.budget_bytes = 65536u; a1r.budget_depth = 8u; a1r.staging_path = e.staging_dir;
    if (lvmps_update_service_ops_v1()->check_a1(e.upd, &a1r, &ck, &d) != LV_OK) return 2;
    m6cu_make_product(&e, &prod, &img, 0u, pitems);
    memcpy(unwanted, e.contract.items, sizeof(unwanted));
    unwanted[1].required = 0u;
    unwanted[1].expectation = "weakened old rule";
    weak = e.contract; weak.items = unwanted;
    if (upd_a2_contract_hash(&weak, &h) != LV_OK || h == 0u) return 2;
    weak.contract_hash = h;
    memset(&a2r, 0, sizeof(a2r)); a2r.struct_size = (uint32_t)sizeof(a2r);
    a2r.attempt_id = att.attempt_id; a2r.contract = &weak; a2r.product = &prod;
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->check_a2(e.upd, &a2r, &ck, &d);
    if (!(err == LV_E_OUT_OF_SCOPE && d.status == LV_E_OUT_OF_SCOPE &&
          d.reason == LV_REASON_OWNER_MISMATCH && d.detail != NULL &&
          strcmp(d.detail, "update.self_approval") == 0)) {
        m6cu_fail("A2 weaker candidate contract must be self_approval", &d);
        return 2;
    }
    if (lvmps_update_service_ops_v1()->status(e.upd, &st, &d) != LV_OK ||
        (st.checks_passed & LV_BOOT_CHECK_A2) != 0u) {
        fprintf(stderr, "A2 must not be recorded as passed\n");
        return 2;
    }
    m6cu_env_fini(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=OWNER_MISMATCH side_effect=0\n");
    return 1;
}

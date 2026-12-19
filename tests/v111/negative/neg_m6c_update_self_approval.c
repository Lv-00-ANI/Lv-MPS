/* LVMPS-NEG: reason=OWNER_MISMATCH exit=1 side_effect=0 */
/* A candidate whose new_rules claim the already-current rule generation is
 * using itself as validating rules and must be rejected at stage with
 * update.self_approval; no attempt is created. */
#include "unit/m6c_update_test_util.h"
int main(void)
{
    static m6cu_env e; lv_diag d; lv_err err;
    lv_program_image img; lv_initial_material_entry entries[8]; lv_initial_plan plan;
    lv_deployment_record dep; lv_update_rule_ref self_rules; lv_update_candidate cand;
    lv_update_governance gov; lv_update_stage_request sr; lv_update_attempt att, st;
    if (!m6cu_env_init(&e, "self")) return 2;
    if (!m6cu_open_update(&e)) return 2;
    m6cu_make_image(&e, &img, 0u, M6CU_NEW_IMAGE_COMMIT);
    m6cu_make_plan(&e, &plan, entries, 0u);
    m6cu_make_deployment(&e, &dep, &img, 0u, "deploy-self");
    self_rules = e.rules; /* candidate-supplied validating generation == old */
    m6cu_make_candidate(&cand, &img, &plan, &self_rules, &dep, e.staging_dir,
                        LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP);
    m6cu_make_gov(&e, &gov);
    memset(&sr, 0, sizeof(sr)); sr.struct_size = (uint32_t)sizeof(sr);
    sr.gov = gov; sr.candidate = &cand;
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->stage(e.upd, &sr, &att, &d);
    if (!(err == LV_E_OUT_OF_SCOPE && d.status == LV_E_OUT_OF_SCOPE &&
          d.reason == LV_REASON_OWNER_MISMATCH && d.detail != NULL &&
          strcmp(d.detail, "update.self_approval") == 0)) {
        m6cu_fail("self-approval stage rejection", &d);
        return 2;
    }
    if (lvmps_update_service_ops_v1()->status(e.upd, &st, &d) != LV_OK ||
        st.state != (uint32_t)LV_UPDATE_IDLE || st.attempt_id != 0u) {
        fprintf(stderr, "no attempt may be created for self-approval\n");
        return 2;
    }
    m6cu_env_fini(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=OWNER_MISMATCH side_effect=0\n");
    return 1;
}

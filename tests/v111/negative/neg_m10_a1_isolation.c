/* LVMPS-NEG: reason=MODE_VIOLATION exit=1 side_effect=0 */
/* A1 with observation-only staging isolation must be refused before launch
 * (update.deployment_refused), never pass and never activate candidate rules. */
#include "unit/m10_a1_test_util.h"
int main(void)
{
    m10a1_env e; lv_diag d; lv_err err; lv_update_attempt st; uint32_t lcount = 99u;
    if (!m10a1_env_ready(&e, "neg-a1iso", "loader_ok.so")) return 2;
    e.si.observed_only = 1u;
    lvmps_diag_clear(&d);
    err = (lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d);
    if (!(err == LV_E_OUT_OF_SCOPE && d.status == LV_E_OUT_OF_SCOPE &&
          d.reason == LV_REASON_MODE_VIOLATION && d.detail != NULL &&
          strcmp(d.detail, "update.deployment_refused") == 0 &&
          e.ck.passed == 0u && e.ck.a1_started == 0u &&
          e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_REFUSED &&
          e.ck.candidate_rules_active == 0u &&
          lvmps_plugin_loader_count(e.loader, &lcount) == LV_OK && lcount == 0u &&
          lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_UPDATE_REJECTED && st.candidate_rules_active == 0u)) {
        fprintf(stderr, "A1 observation-only isolation refusal assertion failed\n");
        return 2;
    }
    m10a1_env_fini(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=MODE_VIOLATION side_effect=0\n");
    return 1;
}

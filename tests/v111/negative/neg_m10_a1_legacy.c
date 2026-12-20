/* LVMPS-NEG: reason=NOT_READY exit=1 side_effect=0 */
/* A1 legacy request without an execution context must fail closed (update.a1),
 * never pass, never launch a candidate and never activate candidate rules. */
#include "unit/m10_a1_test_util.h"
int main(void)
{
    m10a1_env e; lv_diag d; lv_err err; lv_update_attempt st; uint32_t lcount = 99u;
    if (!m10a1_env_ready(&e, "neg-a1legacy", "loader_ok.so")) return 2;
    m10a1_fill_a1_request(&e, 4096u, 65536u, 8u);
    e.a1r.exec = NULL;
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->check_a1(e.u.upd, &e.a1r, &e.ck, &d);
    if (!(err == LV_E_NOT_READY && d.status == LV_E_NOT_READY &&
          d.reason == LV_REASON_NOT_READY && d.detail != NULL &&
          strcmp(d.detail, "update.a1") == 0 &&
          e.ck.passed == 0u && e.ck.a1_started == 0u &&
          e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_NOT_STARTED &&
          e.ck.candidate_rules_active == 0u &&
          lvmps_plugin_loader_count(e.loader, &lcount) == LV_OK && lcount == 0u &&
          lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_UPDATE_REJECTED &&
          (st.checks_failed & LV_BOOT_CHECK_A1) != 0u &&
          (st.checks_passed & LV_BOOT_CHECK_A1) == 0u &&
          st.candidate_rules_active == 0u && st.new_generation == 0u)) {
        fprintf(stderr, "legacy A1 fail-closed assertion failed\n");
        return 2;
    }
    m10a1_env_fini(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=NOT_READY side_effect=0\n");
    return 1;
}

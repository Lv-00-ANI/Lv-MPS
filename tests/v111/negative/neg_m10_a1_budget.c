/* LVMPS-NEG: reason=BUDGET_EXHAUSTED exit=1 side_effect=0 */
/* A1 with a real candidate launch that exceeds the tiny byte budget must stop
 * and clean the candidate, report actual usage and update.a1_budget, reject
 * the attempt and leave candidate rules inactive. */
#include "unit/m10_a1_test_util.h"
int main(void)
{
    m10a1_env e; lv_diag d; lv_err err; lv_update_attempt st;
    lv_plugin_load_record rec; lv_cell_info ci;
    if (!m10a1_env_ready(&e, "neg-a1budget", "loader_ok.so")) return 2;
    lvmps_diag_clear(&d);
    err = (lv_err)m10a1_run_a1(&e, 4096u, 1u, 8u, &d);
    memset(&rec, 0, sizeof(rec)); memset(&ci, 0, sizeof(ci));
    if (!(err == LV_E_NOT_READY && d.status == LV_E_NOT_READY &&
          d.reason == LV_REASON_BUDGET_EXHAUSTED && d.detail != NULL &&
          strcmp(d.detail, "update.a1_budget") == 0 &&
          e.ck.passed == 0u && e.ck.a1_started == 1u &&
          e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_BUDGET_EXHAUSTED &&
          e.ck.a1_cleanup_done == 1u && e.ck.budget_used_bytes > 1u &&
          e.ck.candidate_rules_active == 0u &&
          lvmps_plugin_loader_get(e.loader, e.ck.a1_load_id, &rec) == LV_OK &&
          rec.state == (uint32_t)LV_PLUGIN_UNLOADED &&
          lvmps_cell_core_get(e.u.cells, &e.ck.a1_cell, &ci) == LV_OK &&
          ci.state == (uint32_t)LV_CELL_DESTROYED &&
          lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_UPDATE_REJECTED &&
          (st.checks_failed & LV_BOOT_CHECK_A1) != 0u &&
          st.candidate_rules_active == 0u && st.new_generation == 0u)) {
        fprintf(stderr, "A1 real budget exhaustion assertion failed\n");
        return 2;
    }
    m10a1_env_fini(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=BUDGET_EXHAUSTED side_effect=0\n");
    return 1;
}

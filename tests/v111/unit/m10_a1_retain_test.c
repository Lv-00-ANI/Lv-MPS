/* M10 WP-15 unit: a failed A1 (real launch + budget exhaustion + cleanup) on
 * an update that already has an active generation keeps the old generation
 * active and retained; candidate rules stay inactive and git history does not
 * move. */
#include "unit/m10_a1_test_util.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, (msg)); return 0; } \
} while (0)

int main(void)
{
    m10a1_env e; lv_diag d; lv_err err; lv_git_oid oid1, oid2;
    lv_update_generation gen, gl[4]; uint32_t gcount = 0u; lv_update_attempt st;
    if (!m10a1_env_ready(&e, "a1retain", "loader_ok.so")) return 1;
    if ((lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d) != LV_OK) return m6cu_fail("retain A1 gen1", &d) ? 1 : 1;
    if (!m10a1_check_a2_a3(&e)) return 1;
    m10a1_fill_commit_request(&e, 0u, 1u, M6CU_KERNEL_AUTH_REF);
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->commit(e.u.upd, &e.cmr, &e.cmres, &d);
    if (err != LV_OK) return m6cu_fail("retain first commit", &d) ? 1 : 1;
    CHECK(e.cmres.new_generation == 1u && e.cmres.candidate_rules_active == 1u, "generation 1 committed");
    CHECK(lvmps_git_resolve(e.u.kernel_repo, "refs/heads/main", &oid1, &d) == LV_OK, "resolve tip after gen1");
    if (lvmps_update_service_ops_v1()->close(e.u.upd, &d) != LV_OK) return 1;
    e.u.upd = NULL;
    /* Reopen against generation 1: rule generation 2 is now old/current. */
    m6cu_make_rules(&e.u, &e.u.rules, 2u, M6CU_NEW_IMAGE_COMMIT, "rules:gen2",
                    UINT64_C(0x2222222222222222), UINT64_C(0xDDDDDDDDDDDDDDDD),
                    UINT64_C(0xEEEEEEEEEEEEEEEE));
    m6cu_make_contract(&e.u, 2u);
    if (!m6cu_open_update(&e.u)) return 1;
    m10a1_fill_context(&e);
    m10a1_make_candidate(&e, 1u, "deploy-a1-retain");
    if (!m10a1_stage_compat_a0(&e)) return 1;
    CHECK(e.att.old_generation == 1u && e.att.old_rule_generation == 2u, "attempt based on old gen 1");
    /* Real launch of the good candidate, but the actual byte usage exceeds 1. */
    err = (lv_err)m10a1_run_a1(&e, 4096u, 1u, 8u, &d);
    CHECK(err == LV_E_NOT_READY && d.reason == LV_REASON_BUDGET_EXHAUSTED &&
          d.detail != NULL && strcmp(d.detail, "update.a1_budget") == 0, "A1 budget failure on gen2");
    CHECK(e.ck.passed == 0u && e.ck.a1_started == 1u &&
          e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_BUDGET_EXHAUSTED &&
          e.ck.a1_cleanup_done == 1u && e.ck.candidate_rules_active == 0u, "real launch, cleaned, no pass");
    memset(&st, 0, sizeof(st));
    CHECK(lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_UPDATE_REJECTED && st.old_generation == 1u &&
          st.old_generation_retained == 1u && st.candidate_rules_active == 0u &&
          st.new_generation == 0u && st.active_generation_after == 0u, "attempt rejected, old gen retained");
    memset(&gen, 0, sizeof(gen));
    CHECK(lvmps_update_service_ops_v1()->get_active_generation(e.u.upd, &gen, &d) == LV_OK &&
          gen.generation == 1u && gen.state == (uint32_t)LV_UPDATE_GEN_ACTIVE &&
          gen.rules.rule_generation == 2u && gen.rules.image_commit != NULL &&
          strcmp(gen.rules.image_commit, M6CU_NEW_IMAGE_COMMIT) == 0, "old generation still active with old rules");
    CHECK(lvmps_update_service_ops_v1()->list_generations(e.u.upd, gl, 4u, &gcount, &d) == LV_OK &&
          gcount == 1u && gl[0].generation == 1u && gl[0].state == (uint32_t)LV_UPDATE_GEN_ACTIVE, "no new generation created");
    CHECK(lvmps_git_resolve(e.u.kernel_repo, "refs/heads/main", &oid2, &d) == LV_OK &&
          strcmp(oid1.hex, oid2.hex) == 0, "git tip unchanged after failed A1");
    m10a1_env_fini(&e);
    printf("m10_a1_retain_test: PASS\n");
    return 0;
}

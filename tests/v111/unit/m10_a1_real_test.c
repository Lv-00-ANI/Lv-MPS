/* M10 WP-15 unit: A1 real candidate execution context/executor.
 * Covers legacy fail-closed, real launch/self-check/cleanup via real loader and
 * CellCore, candidate init failure, budget exhaustion, isolation refusal,
 * cleanup residual, old-rule tamper and no candidate activation before commit. */
#include "unit/m10_a1_test_util.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, (msg)); return 0; } \
} while (0)

static uint32_t root_children(m10a1_env *e)
{
    lv_cell_id zero; size_t total = 0u;
    memset(&zero, 0, sizeof(zero));
    (void)lvmps_cell_core_children(e->u.cells, &zero, NULL, 0u, &total);
    return (uint32_t)total;
}

/* CellCore keeps DESTROYED cells in the registry. Every extra root child
 * created by A1 staging must be DESTROYED after stop (the original env cell
 * stays). */
static int extra_root_cells_destroyed(m10a1_env *e)
{
    lv_cell_id ids[64]; lv_cell_id zero; size_t n = 0u; uint32_t i;
    memset(&zero, 0, sizeof(zero));
    if (lvmps_cell_core_children(e->u.cells, &zero, ids, 64u, &n) != LV_OK) return 0;
    if (n > 64u) return 0;
    for (i = 0u; i < (uint32_t)n; ++i) {
        lv_cell_info ci;
        if (memcmp(&ids[i], &e->u.cell, sizeof(e->u.cell)) == 0) continue;
        memset(&ci, 0, sizeof(ci));
        if (lvmps_cell_core_get(e->u.cells, &ids[i], &ci) != LV_OK) return 0;
        if (ci.state != (uint32_t)LV_CELL_DESTROYED) return 0;
    }
    return 1;
}

static int legacy_null_context(void)
{
    m10a1_env e; lv_diag d; lv_err err; lv_update_attempt st; uint32_t lcount = 99u;
    uint32_t before, after;
    if (!m10a1_env_ready(&e, "a1legacy", "loader_ok.so")) return 0;
    before = root_children(&e);
    m10a1_fill_a1_request(&e, 4096u, 65536u, 8u);
    e.a1r.exec = NULL; e.a1r.struct_size = (uint32_t)sizeof(e.a1r);
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->check_a1(e.u.upd, &e.a1r, &e.ck, &d);
    CHECK(err == LV_E_NOT_READY, "legacy exec==NULL must fail with E_NOT_READY");
    CHECK(d.status == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY, "legacy diag NOT_READY/NOT_READY");
    CHECK(d.detail != NULL && strcmp(d.detail, "update.a1") == 0, "legacy detail update.a1");
    CHECK(e.ck.passed == 0u && e.ck.criterion == LV_BOOT_CHECK_A1, "legacy passed=0");
    CHECK(e.ck.a1_started == 0u && e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_NOT_STARTED, "legacy a1 not started");
    CHECK(e.ck.a1_launch_id == 0u && e.ck.a1_load_id == 0u && e.ck.a1_plugins_loaded == 0u, "legacy no launch/load evidence");
    CHECK(e.ck.a1_cleanup_done == 1u && e.ck.candidate_rules_active == 0u, "legacy cleanup trivially done, candidate inactive");
    CHECK(e.ck.budget_used_steps == 0u && e.ck.budget_used_bytes == 0u, "legacy executed nothing");
    CHECK(lvmps_plugin_loader_count(e.loader, &lcount) == LV_OK && lcount == 0u, "legacy must not load candidate");
    after = root_children(&e);
    CHECK(after == before, "legacy must not create staging cells");
    CHECK(lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_UPDATE_REJECTED &&
          (st.checks_failed & LV_BOOT_CHECK_A1) != 0u &&
          (st.checks_passed & LV_BOOT_CHECK_A1) == 0u &&
          st.candidate_rules_active == 0u && st.new_generation == 0u, "legacy attempt rejected, no activation");
    m10a1_env_fini(&e);
    return 1;
}

static int legacy_short_struct(void)
{
    m10a1_env e; lv_diag d; lv_err err; uint32_t lcount = 99u;
    if (!m10a1_env_ready(&e, "a1legacy2", "loader_ok.so")) return 0;
    m10a1_fill_a1_request(&e, 4096u, 65536u, 8u);
    e.a1r.struct_size = (uint32_t)offsetof(lv_update_a1_request, exec);
    e.a1r.exec = &e.ex;
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->check_a1(e.u.upd, &e.a1r, &e.ck, &d);
    CHECK(err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "update.a1") == 0, "short legacy struct fails closed update.a1");
    CHECK(e.ck.passed == 0u && e.ck.a1_started == 0u &&
          e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_NOT_STARTED, "short legacy not started");
    CHECK(lvmps_plugin_loader_count(e.loader, &lcount) == LV_OK && lcount == 0u, "short legacy no load");
    m10a1_env_fini(&e);
    return 1;
}

static int real_pass(void)
{
    m10a1_env e; lv_diag d; lv_err err; lv_update_attempt st;
    lv_plugin_load_record rec; lv_cell_info ci; lv_gate_stats gs;
    lv_update_a1_exec_record probe; lv_cell_id zero; size_t total = 0u;
    uint32_t before, after, lcount = 0u;
    if (!m10a1_env_ready(&e, "a1pass", "loader_ok.so")) return 0;
    before = root_children(&e);
    err = (lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d);
    CHECK(err == LV_OK && d.status == LV_OK, "A1 real pass must return LV_OK");
    CHECK(e.ck.passed == 1u && e.ck.criterion == LV_BOOT_CHECK_A1, "A1 passed bit");
    CHECK((e.ck.checks_passed & (LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1)) == (LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1), "A0|A1 passed bits");
    CHECK(e.ck.a1_started == 1u && e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_PASSED, "a1 started/PASSED");
    CHECK(e.ck.a1_cleanup_done == 1u && e.ck.a1_isolation_form == (uint32_t)LV_ISOLATION_SAME_PROCESS, "cleanup done + actual isolation");
    CHECK(e.ck.a1_launch_id != 0u && e.ck.a1_load_id != 0u && e.ck.a1_plugins_loaded == 1u, "launch/load ids + plugins_loaded");
    CHECK(lvmps_cell_id_valid(e.ck.a1_cell), "a1 cell valid");
    CHECK(e.ck.a1_budget_used_depth >= 2u && e.ck.a1_budget_used_depth <= 8u, "actual depth 2");
    CHECK(e.ck.a1_elapsed_ns > 0u && e.ck.budget_used_steps > 0u && e.ck.budget_used_bytes > 0u, "actual elapsed/steps/bytes");
    CHECK(e.ck.candidate_rules_active == 0u && e.ck.validated_rule_generation == 1u &&
          e.ck.validated_kernel_auth_ref == M6CU_KERNEL_AUTH_REF, "old rules validate; candidate inactive");
    CHECK(lvmps_plugin_loader_count(e.loader, &lcount) == LV_OK && lcount == 1u, "exactly one real loader record");
    memset(&rec, 0, sizeof(rec));
    CHECK(lvmps_plugin_loader_get(e.loader, e.ck.a1_load_id, &rec) == LV_OK &&
          rec.load_id == e.ck.a1_load_id && rec.state == (uint32_t)LV_PLUGIN_UNLOADED, "candidate plugin really unloaded");
    memset(&ci, 0, sizeof(ci));
    CHECK(lvmps_cell_core_get(e.u.cells, &e.ck.a1_cell, &ci) == LV_OK &&
          ci.state == (uint32_t)LV_CELL_DESTROYED, "staging cell destroyed after stop");
    after = root_children(&e);
    CHECK(after <= before + 2u, "no live extra root cells after cleanup");
    CHECK(extra_root_cells_destroyed(&e), "all staging cells destroyed after cleanup");
    memset(&gs, 0, sizeof(gs));
    CHECK(lvmps_gate_stats(e.gate, &gs) == LV_OK && gs.admitted == 0u && gs.in_flight == 0u, "old gate untouched, no candidate admission");
    CHECK(lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_UPDATE_CHECKING && st.new_generation == 0u &&
          st.candidate_rules_active == 0u && st.old_generation == 0u, "attempt CHECKING, no generation, candidate inactive");
    memset(&zero, 0, sizeof(zero));
    (void)lvmps_cell_core_children(e.u.cells, &zero, NULL, 0u, &total);
    CHECK(total == (size_t)after, "root cell count stable");
    (void)probe;
    m10a1_env_fini(&e);
    return 1;
}

static int real_init_failure(void)
{
    m10a1_env e; lv_diag d; lv_err err; lv_update_attempt st;
    lv_plugin_load_record rec; lv_cell_info ci; uint32_t fc = 0u;
    if (!m10a1_env_ready(&e, "a1fail", "loader_init_fail.so")) return 0;
    err = (lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d);
    CHECK(err == LV_E_NOT_READY, "candidate init failure fails A1 with E_NOT_READY");
    CHECK(e.ck.passed == 0u && d.detail != NULL && strcmp(d.detail, "update.a1") == 0, "A1 failure detail update.a1");
    CHECK(e.ck.a1_started == 1u && e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_FAILED, "candidate actually started then FAILED");
    CHECK(e.ck.a1_cleanup_done == 1u && e.ck.a1_launch_id != 0u && e.ck.a1_load_id != 0u &&
          e.ck.a1_plugins_loaded == 1u, "failed candidate still launched, recorded and cleaned");
    memset(&rec, 0, sizeof(rec));
    CHECK(lvmps_plugin_loader_get(e.loader, e.ck.a1_load_id, &rec) == LV_OK &&
          rec.state == (uint32_t)LV_PLUGIN_FAILED, "failed init leaves named loader record");
    memset(&ci, 0, sizeof(ci));
    CHECK(lvmps_cell_core_get(e.u.cells, &e.ck.a1_cell, &ci) == LV_OK &&
          ci.state == (uint32_t)LV_CELL_DESTROYED, "failed candidate staging cell destroyed");
    CHECK(lvmps_fault_count(e.faults, &fc) == LV_OK && fc >= 1u, "A1 failure emits a fault fact");
    CHECK(lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_UPDATE_REJECTED && (st.checks_failed & LV_BOOT_CHECK_A1) != 0u &&
          (st.checks_passed & LV_BOOT_CHECK_A1) == 0u && st.candidate_rules_active == 0u, "attempt rejected, candidate inactive");
    m10a1_env_fini(&e);
    return 1;
}

static int budget_exhausted(void)
{
    m10a1_env e; lv_diag d; lv_err err; lv_update_attempt st;
    lv_plugin_load_record rec; lv_cell_info ci;
    if (!m10a1_env_ready(&e, "a1budget", "loader_ok.so")) return 0;
    err = (lv_err)m10a1_run_a1(&e, 4096u, 1u, 8u, &d);
    CHECK(err == LV_E_NOT_READY && d.reason == LV_REASON_BUDGET_EXHAUSTED, "tiny byte budget -> BUDGET_EXHAUSTED");
    CHECK(d.detail != NULL && strcmp(d.detail, "update.a1_budget") == 0, "budget detail update.a1_budget");
    CHECK(e.ck.passed == 0u && e.ck.a1_started == 1u &&
          e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_BUDGET_EXHAUSTED, "real launch observed, state BUDGET_EXHAUSTED");
    CHECK(e.ck.a1_cleanup_done == 1u && e.ck.budget_used_bytes > 1u && e.ck.budget_used_steps > 0u, "actual usage recorded and cleaned");
    memset(&rec, 0, sizeof(rec));
    CHECK(lvmps_plugin_loader_get(e.loader, e.ck.a1_load_id, &rec) == LV_OK &&
          rec.state == (uint32_t)LV_PLUGIN_UNLOADED, "budget-exhausted candidate unloaded");
    memset(&ci, 0, sizeof(ci));
    CHECK(lvmps_cell_core_get(e.u.cells, &e.ck.a1_cell, &ci) == LV_OK &&
          ci.state == (uint32_t)LV_CELL_DESTROYED, "budget-exhausted staging cell destroyed");
    CHECK(lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_UPDATE_REJECTED && st.candidate_rules_active == 0u &&
          st.new_generation == 0u, "budget failure rejects, no activation");
    m10a1_env_fini(&e);
    return 1;
}

static int zero_budget_prelaunch(void)
{
    m10a1_env e; lv_diag d; lv_err err; uint32_t lcount = 99u;
    if (!m10a1_env_ready(&e, "a1budget0", "loader_ok.so")) return 0;
    err = (lv_err)m10a1_run_a1(&e, 0u, 65536u, 8u, &d);
    CHECK(err == LV_E_NOT_READY && d.reason == LV_REASON_BUDGET_EXHAUSTED &&
          d.detail != NULL && strcmp(d.detail, "update.a1_budget") == 0, "zero budget rejected update.a1_budget");
    CHECK(e.ck.passed == 0u && e.ck.a1_started == 0u &&
          e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_NOT_STARTED &&
          e.ck.budget_used_steps == 0u, "no launch for invalid zero budget");
    CHECK(lvmps_plugin_loader_count(e.loader, &lcount) == LV_OK && lcount == 0u, "zero budget loads nothing");
    m10a1_env_fini(&e);
    return 1;
}

static int isolation_refusals(void)
{
    m10a1_env e; lv_diag d; lv_err err; uint32_t lcount = 99u; lv_update_attempt st;
    if (!m10a1_env_ready(&e, "a1iso1", "loader_ok.so")) return 0;
    e.si.observed_only = 1u;
    err = (lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d);
    CHECK(err == LV_E_OUT_OF_SCOPE && d.detail != NULL && strcmp(d.detail, "update.deployment_refused") == 0, "observation-only isolation refused");
    CHECK(e.ck.passed == 0u && e.ck.a1_started == 0u && e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_REFUSED, "refused before launch");
    CHECK(e.ck.a1_cleanup_done == 1u && e.ck.candidate_rules_active == 0u, "refusal leaves nothing to clean, candidate inactive");
    CHECK(lvmps_plugin_loader_count(e.loader, &lcount) == LV_OK && lcount == 0u, "refusal loads no candidate");
    CHECK(lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK && st.state == (uint32_t)LV_UPDATE_REJECTED, "refusal rejects attempt");
    m10a1_env_fini(&e);
    if (!m10a1_env_ready(&e, "a1iso2", "loader_ok.so")) return 0;
    e.si.flags = 0u; /* unverified isolation claim */
    err = (lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d);
    CHECK(err == LV_E_OUT_OF_SCOPE && d.detail != NULL && strcmp(d.detail, "update.deployment_refused") == 0, "unverified isolation refused");
    CHECK(e.ck.passed == 0u && e.ck.a1_started == 0u && e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_REFUSED, "unverified isolation no launch");
    m10a1_env_fini(&e);
    return 1;
}

/* stop() that fails without cleaning: check_a1 must record cleanup_done=0, keep
 * residual responsibility, never pass, and a later retry of the real stop cleans. */
static lv_err failing_stop(void *ctx, const lv_update_a1_exec_record *launched,
                           lv_update_a1_exec_record *out, lv_diag *diag)
{
    (void)ctx; (void)launched;
    if (out != NULL) { memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out); }
    if (diag != NULL) { lvmps_diag_clear(diag); diag->status = LV_E_NOT_READY; diag->reason = LV_REASON_NOT_READY; }
    return LV_E_NOT_READY;
}

static int cleanup_residual_and_retry(void)
{
    m10a1_env e; lv_diag d; lv_err err; lv_update_a1_exec_ops bad;
    lv_update_attempt st; lv_cell_info ci; lv_plugin_load_record rec;
    lv_update_a1_exec_record launched, stopped; uint32_t fc = 0u;
    if (!m10a1_env_ready(&e, "a1clean", "loader_ok.so")) return 0;
    bad = e.iops; bad.stop = failing_stop; e.ex.exec = &bad;
    err = (lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d);
    CHECK(err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "update.a1") == 0, "cleanup failure fails A1");
    CHECK(e.ck.passed == 0u && e.ck.a1_started == 1u &&
          e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_UNKNOWN && e.ck.a1_cleanup_done == 0u, "cleanup failure -> UNKNOWN, cleanup_done=0");
    CHECK(e.ck.a1_launch_id != 0u && e.ck.a1_load_id != 0u && lvmps_cell_id_valid(e.ck.a1_cell), "residual launch identity retained");
    memset(&ci, 0, sizeof(ci));
    CHECK(lvmps_cell_core_get(e.u.cells, &e.ck.a1_cell, &ci) == LV_OK &&
          ci.state != (uint32_t)LV_CELL_DESTROYED, "staging cell really still exists (residual)");
    memset(&rec, 0, sizeof(rec));
    CHECK(lvmps_plugin_loader_get(e.loader, e.ck.a1_load_id, &rec) == LV_OK &&
          rec.state == (uint32_t)LV_PLUGIN_ACTIVE, "candidate plugin still loaded (residual)");
    CHECK(lvmps_fault_count(e.faults, &fc) == LV_OK && fc >= 1u, "cleanup residual recorded as fault fact");
    CHECK(lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_UPDATE_REJECTED && st.candidate_rules_active == 0u && st.new_generation == 0u, "cleanup residual never activates candidate");
    CHECK(lvmps_update_a1_inproc_exec_destroy(e.iex, &d) == LV_E_NOT_READY, "adapter refuses destroy while residual active");
    /* Retry the real stop: residual responsibility can be discharged. */
    memset(&launched, 0, sizeof(launched)); memset(&stopped, 0, sizeof(stopped));
    launched.struct_size = (uint32_t)sizeof(launched); launched.started = 1u;
    launched.state = (uint32_t)LV_UPDATE_A1_EXEC_PASSED; launched.status = LV_OK;
    launched.launch_id = e.ck.a1_launch_id; launched.load_id = e.ck.a1_load_id; launched.cell = e.ck.a1_cell;
    e.ex.exec = &e.iops;
    CHECK(e.iops.stop(e.iops.ctx, &launched, &stopped, &d) == LV_OK &&
          stopped.state == (uint32_t)LV_UPDATE_A1_EXEC_STOPPED && stopped.started == 1u, "retry stop succeeds");
    memset(&ci, 0, sizeof(ci));
    CHECK(lvmps_cell_core_get(e.u.cells, &e.ck.a1_cell, &ci) == LV_OK &&
          ci.state == (uint32_t)LV_CELL_DESTROYED, "retry destroys staging cell");
    memset(&rec, 0, sizeof(rec));
    CHECK(lvmps_plugin_loader_get(e.loader, e.ck.a1_load_id, &rec) == LV_OK &&
          rec.state == (uint32_t)LV_PLUGIN_UNLOADED, "retry unloads candidate");
    m10a1_env_fini(&e);
    return 1;
}

static int old_rule_tamper_fails_closed(void)
{
    m10a1_env e; lv_diag d; lv_err err; uint32_t lcount = 99u; lv_update_attempt st;
    if (!m10a1_env_ready(&e, "a1tamper", "loader_ok.so")) return 0;
    /* Capture-time old authority no longer matches the active authority. */
    e.u.upd->active_rules.rule_generation += 1u;
    err = (lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d);
    CHECK(err == LV_E_CONSTRAINT_CHANGED && d.detail != NULL && strcmp(d.detail, "update.a1") == 0, "stale old rules fail A1");
    CHECK(e.ck.passed == 0u && e.ck.a1_started == 0u && e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_NOT_STARTED, "old-rule failure starts no candidate");
    CHECK(lvmps_plugin_loader_count(e.loader, &lcount) == LV_OK && lcount == 0u, "no candidate load on old-rule failure");
    CHECK(lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK && st.state == (uint32_t)LV_UPDATE_REJECTED && st.candidate_rules_active == 0u, "attempt rejected, candidate inactive");
    m10a1_env_fini(&e);
    return 1;
}

int main(void)
{
    if (!legacy_null_context()) return 1;
    if (!legacy_short_struct()) return 1;
    if (!real_pass()) return 1;
    if (!real_init_failure()) return 1;
    if (!budget_exhausted()) return 1;
    if (!zero_budget_prelaunch()) return 1;
    if (!isolation_refusals()) return 1;
    if (!cleanup_residual_and_retry()) return 1;
    if (!old_rule_tamper_fails_closed()) return 1;
    printf("m10_a1_real_test: PASS\n");
    return 0;
}

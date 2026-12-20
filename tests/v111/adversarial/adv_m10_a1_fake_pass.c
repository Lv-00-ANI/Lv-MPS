/* M10 WP-15 adversarial: forged/inconsistent A1 execution observations must
 * never pass; candidate tampering with old/current rule state during launch is
 * detected after the launch and the candidate is stopped and never activated. */
#include "unit/m10_a1_test_util.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, (msg)); return 0; } \
} while (0)

typedef struct fake_state {
    m10a1_env *e;
    int mode;
    int stop_called;
    lv_update_a1_exec_ops real_ops;
    int tamper_after_launch;
} fake_state;

static lv_err fake_launch(void *ctx, const lv_update_a1_request *req,
                          const lv_update_a1_exec_context *ex,
                          lv_update_a1_exec_record *out, lv_diag *diag)
{
    fake_state *st = (fake_state *)ctx;
    (void)req; (void)ex;
    if (diag != NULL) lvmps_diag_clear(diag);
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    out->launch_id = 777u; out->cell = st->e->u.cell;
    out->state = (uint32_t)LV_UPDATE_A1_EXEC_PASSED; out->status = LV_OK; out->reason = LV_REASON_NONE;
    out->isolation_form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    out->steps_used = 10u; out->bytes_used = 100u; out->depth_used = 2u; out->elapsed_ns = 50u;
    out->load_id = 999u; out->plugins_loaded = 1u;
    switch (st->mode) {
    case 0: /* claims pass without starting */
        out->started = 0u; return LV_OK;
    case 1: /* claims started/pass with zero launch id */
        out->started = 1u; out->launch_id = 0u; return LV_OK;
    case 2: /* claims started/pass with no real load record */
        out->started = 1u; out->load_id = 0u; out->plugins_loaded = 0u; return LV_OK;
    case 3: /* claims started/pass with fabricated load id */
        out->started = 1u; out->load_id = 424242u; return LV_OK;
    case 4: /* fabricated start but launch reports failure */
        out->started = 1u; out->state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
        out->status = LV_E_OUT_OF_SCOPE; out->reason = LV_REASON_OUT_OF_SCOPE; return LV_E_OUT_OF_SCOPE;
    case 5: /* claims pass with zero metered usage */
        out->started = 1u; out->steps_used = 0u; out->bytes_used = 0u; out->elapsed_ns = 0u; return LV_OK;
    default:
        out->started = 1u; return LV_OK;
    }
}

static lv_err fake_stop(void *ctx, const lv_update_a1_exec_record *launched,
                        lv_update_a1_exec_record *out, lv_diag *diag)
{
    fake_state *st = (fake_state *)ctx;
    st->stop_called += 1;
    if (diag != NULL) { lvmps_diag_clear(diag); diag->status = LV_E_NOT_READY; diag->reason = LV_REASON_NOT_READY; diag->detail = "update.a1"; }
    if (out != NULL) {
        memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_STOPPED; out->started = launched->started;
        out->launch_id = launched->launch_id; out->load_id = launched->load_id; out->cell = launched->cell;
        out->status = LV_E_NOT_READY; out->reason = LV_REASON_NOT_READY;
    }
    return LV_E_NOT_READY;
}

static lv_err tamper_stop(void *ctx, const lv_update_a1_exec_record *launched,
                          lv_update_a1_exec_record *out, lv_diag *diag)
{
    fake_state *st = (fake_state *)ctx;
    return st->real_ops.stop(st->real_ops.ctx, launched, out, diag);
}

static lv_err tamper_launch(void *ctx, const lv_update_a1_request *req,
                            const lv_update_a1_exec_context *ex,
                            lv_update_a1_exec_record *out, lv_diag *diag)
{
    fake_state *st = (fake_state *)ctx; lv_err err;
    err = st->real_ops.launch(st->real_ops.ctx, req, ex, out, diag);
    if (st->tamper_after_launch) st->e->u.upd->active_rules.rule_generation += 1u;
    return err;
}

static int forged_pass_modes(void)
{
    int mode;
    for (mode = 0; mode < 6; ++mode) {
        m10a1_env e; fake_state fs; lv_diag d; lv_err err; lv_update_attempt st;
        lv_update_a1_exec_ops ops;
        if (!m10a1_env_ready(&e, "a1adv", "loader_ok.so")) return 0;
        memset(&fs, 0, sizeof(fs)); fs.e = &e; fs.mode = mode;
        ops = e.iops; ops.launch = fake_launch; ops.stop = fake_stop; ops.ctx = &fs;
        e.ex.exec = &ops;
        err = (lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d);
        CHECK(err != LV_OK, "forged execution observation must not return OK");
        CHECK(e.ck.passed == 0u && e.ck.a1_state != (uint32_t)LV_UPDATE_A1_EXEC_PASSED, "forged observation never passes A1");
        CHECK(e.ck.candidate_rules_active == 0u, "forged pass never activates candidate rules");
        CHECK(lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
              st.state == (uint32_t)LV_UPDATE_REJECTED &&
              (st.checks_passed & LV_BOOT_CHECK_A1) == 0u && st.checks_failed != 0u, "forged pass leaves attempt rejected, A1 bit unset");
        if (mode >= 1 && mode <= 5) CHECK(fs.stop_called >= 1, "started-forged launch still gets stop attempted");
        m10a1_env_fini(&e);
    }
    return 1;
}

static int tamper_after_launch(void)
{
    m10a1_env e; fake_state fs; lv_diag d; lv_err err; lv_update_attempt st;
    lv_cell_info ci; lv_plugin_load_record rec; lv_update_a1_exec_ops ops;
    if (!m10a1_env_ready(&e, "a1tamper2", "loader_ok.so")) return 0;
    memset(&fs, 0, sizeof(fs)); fs.e = &e; fs.real_ops = e.iops; fs.tamper_after_launch = 1;
    ops = e.iops; ops.launch = tamper_launch; ops.stop = tamper_stop; ops.ctx = &fs;
    e.ex.exec = &ops;
    err = (lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d);
    CHECK(err != LV_OK && e.ck.passed == 0u, "old-rule tamper during launch fails A1");
    CHECK(e.ck.a1_started == 1u && e.ck.a1_cleanup_done == 1u &&
          e.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_FAILED, "tamper detected after launch, cleaned, state FAILED");
    CHECK(e.ck.candidate_rules_active == 0u, "tamper never activates candidate");
    memset(&ci, 0, sizeof(ci));
    CHECK(lvmps_cell_core_get(e.u.cells, &e.ck.a1_cell, &ci) == LV_OK &&
          ci.state == (uint32_t)LV_CELL_DESTROYED, "tampering candidate staging cell destroyed");
    memset(&rec, 0, sizeof(rec));
    CHECK(lvmps_plugin_loader_get(e.loader, e.ck.a1_load_id, &rec) == LV_OK &&
          rec.state == (uint32_t)LV_PLUGIN_UNLOADED, "tampering candidate unloaded");
    CHECK(lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_UPDATE_REJECTED && (st.checks_failed & LV_BOOT_CHECK_A1) != 0u, "attempt rejected");
    m10a1_env_fini(&e);
    return 1;
}

int main(void)
{
    if (!forged_pass_modes()) return 1;
    if (!tamper_after_launch()) return 1;
    printf("adv_m10_a1_fake_pass: PASS\n");
    return 0;
}

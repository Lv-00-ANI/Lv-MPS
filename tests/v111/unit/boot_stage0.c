/* Stage-0 boot attempt unit tests: SELECTED -> VERIFYING -> STAGING ->
 * CHECKED -> COMMITTED -> ACTIVE, A0-only claims, initial material loading
 * and cleanup, load failure semantics, stage guards, abort/commit rules and
 * cleanup retry through abort. */
#include "boot_env_util.h"

static char g_tmp[512];
static char g_trace[600];

static void reset_trace(void)
{
    unlink(g_trace);
}

static int trace_count(const char *line)
{
    return t_trace_count(g_trace, line);
}

static int cell_is_zero(const lv_cell_id *id)
{
    return id->realm == 0u && id->instance == 0u && id->generation == 0u;
}

static lv_err make_boot(t_env *e, const char *trusted, lv_boot **out)
{
    lv_boot_config bc;
    memset(&bc, 0, sizeof(bc));
    bc.arena = e->arena;
    bc.cells = e->cells;
    bc.handles = e->handles;
    bc.loader = e->loader;
    bc.faults = NULL;
    bc.mechanisms = &e->mech;
    bc.trusted_commit = trusted;
    bc.issuance_domain = 1u;
    bc.flags = 0u;
    return lvmps_boot_create(&bc, out);
}

static int stage_of(lv_boot *boot)
{
    lv_boot_attempt st;
    if (lvmps_boot_status(boot, &st) != LV_OK) {
        return -1;
    }
    return (int)st.stage;
}

static lv_err load_initial_name(t_env *e, lv_boot *boot, const char *fixture,
                                const lv_plugin_load_spec *spec,
                                lv_plugin_load_record *rec, lv_diag *diag)
{
    char path[1024];
    if (t_fixture_path(path, sizeof(path), fixture) != 0) {
        return LV_E_INTERNAL;
    }
    return lvmps_boot_load_initial(boot, path, spec, rec, diag);
}

static const char *g_trusted = "abcdefabcdefabcdefabcdefabcdefabcdefabcd";

static lv_err ready_boot(t_env *e, lv_boot **boot)
{
    lv_artifact art;
    lv_program_image img;
    lv_diag diag;
    lv_err err;

    memset(&art, 0, sizeof(art));
    art.name = "artifacts/kernel.so";
    t_digest_fill(&art.digest, 7u);
    t_image_default(&img, g_trusted, &art, 1u, NULL);
    err = make_boot(e, g_trusted, boot);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_boot_select(*boot, &img, &diag);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_boot_verify_image(*boot, &diag);
}

static void test_positive_flow(void)
{
    t_env e;

    if (t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) != 0) {
        T_CHECK(0);
        return;
    }
    lv_boot *boot = NULL;
    lv_plugin_load_spec spec;
    lv_plugin_load_record r1;
    lv_plugin_load_record r2;
    lv_plugin_load_record got;
    lv_diag diag;
    lv_boot_attempt st;
    lv_cell_info info;
    uint32_t count_before = 0u;

    reset_trace();
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count_before), LV_OK);
    T_CHECK_EQ_INT(ready_boot(&e, &boot), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);

    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_initial_name(&e, boot, "loader_ok.so", &spec, &r1, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(r1.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
    T_CHECK_EQ_INT(trace_count("init:ok"), 1);
    T_CHECK_EQ_INT(load_initial_name(&e, boot, "loader_ok_alt.so", &spec, &r2,
                                     &diag),
                   LV_OK);
    T_CHECK_EQ_INT(r2.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(trace_count("init:alt"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count_before), LV_OK);
    T_CHECK_EQ_INT(count_before, 2);

    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(diag.status, LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ACTIVE);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(st.checks_failed, 0);
    T_CHECK((st.checks_passed & (LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2 |
                                 LV_BOOT_CHECK_A3)) == 0);
    T_CHECK_EQ_INT(st.last_error, LV_OK);
    T_CHECK_EQ_INT(st.reason, LV_REASON_NONE);
    T_CHECK(st.image_commit == g_trusted);
    T_CHECK(st.old_image_commit == NULL);

    /* Loader leaves plugin Cells READY; boot does not activate them. */
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, r1.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &r1.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_READY);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &r2.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_READY);

    /* Post-commit abort is refused and does not clean up or change the stage. */
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ACTIVE);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, r1.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, r2.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ACTIVE);

    t_env_fini(&e);
}

static void test_stage_guards_and_abort(void)
{
    t_env e;

    if (t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) != 0) {
        T_CHECK(0);
        return;
    }
    lv_boot *boot = NULL;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_boot_attempt st;
    uint32_t count = 0u;

    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(make_boot(&e, g_trusted, &boot), LV_OK);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    {
        uint32_t before = count;
        T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_NOT_READY);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_SELECTED);
        T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_SELECTED);
        T_CHECK_EQ_INT(load_initial_name(&e, boot, "loader_ok.so", &spec, &rec,
                                         &diag),
                       LV_E_NOT_READY);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_SELECTED);
        T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
        T_CHECK_EQ_INT(count, before);
    }
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);

    /* STAGING with no initial plugins: commit fails closed to FAILED. */
    T_CHECK_EQ_INT(ready_boot(&e, &boot), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_FAILED);
    T_CHECK_EQ_INT(st.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(st.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);

    t_env_fini(&e);
}

static void test_load_initial_failures(void)
{
    t_env e;

    if (t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) != 0) {
        T_CHECK(0);
        return;
    }
    lv_boot *boot = NULL;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_plugin_load_record got;
    lv_diag diag;
    lv_boot_attempt st;
    lv_cell_info info;
    uint32_t count = 0u;

    t_spec_default(&spec);

    /* Missing artifact path: FAILED stage, FAILED record, no Cell. */
    reset_trace();
    T_CHECK_EQ_INT(ready_boot(&e, &boot), LV_OK);
    {
        char path[1024];
        T_CHECK_EQ_INT(t_fixture_path(path, sizeof(path), "does_not_exist.so"),
                       0);
        T_CHECK_EQ_INT(lvmps_boot_load_initial(boot, path, &spec, &rec, &diag),
                       LV_E_NOT_READY);
    }
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(st.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    T_CHECK(rec.load_id != 0u);
    T_CHECK(cell_is_zero(&rec.cell));
    T_CHECK_EQ_INT(trace_count("init:ok"), 0);
    T_CHECK_EQ_INT(lvmps_boot_load_initial(boot, "/no/such.so", &spec, &rec,
                                           &diag),
                   LV_E_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);

    /* USER role: rejected before touching the loader, stage FAILED. */
    reset_trace();
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    {
        uint32_t before = count;
        T_CHECK_EQ_INT(ready_boot(&e, &boot), LV_OK);
        spec.role = LV_PLUGIN_ROLE_USER;
        T_CHECK_EQ_INT(load_initial_name(&e, boot, "loader_ok.so", &spec, &rec,
                                         &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
        T_CHECK_EQ_INT(count, before);
        T_CHECK_EQ_INT(trace_count("init:ok"), 0);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    }

    /* First plugin loads, second fails: first is unloaded, stage FAILED. */
    reset_trace();
    T_CHECK_EQ_INT(ready_boot(&e, &boot), LV_OK);
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_initial_name(&e, boot, "loader_ok.so", &spec, &rec, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(trace_count("init:ok"), 1);
    T_CHECK_EQ_INT(load_initial_name(&e, boot, "loader_bad_abi.so", &spec, &got,
                                     &diag),
                   LV_E_TYPE_MISMATCH);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.last_error, LV_E_TYPE_MISMATCH);
    T_CHECK_EQ_INT(st.reason, LV_REASON_ABI_INCOMPATIBLE);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(trace_count("fini:ok:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);

    /* Invalid arguments are preconditions: no stage change, no load. */
    T_CHECK_EQ_INT(ready_boot(&e, &boot), LV_OK);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    {
        uint32_t before = count;
        T_CHECK_EQ_INT(lvmps_boot_load_initial(boot, NULL, &spec, &rec, &diag),
                       LV_E_INTERNAL);
        T_CHECK_EQ_INT(lvmps_boot_load_initial(boot, "", &spec, &rec, &diag),
                       LV_E_INTERNAL);
        T_CHECK_EQ_INT(lvmps_boot_load_initial(boot, "/tmp/x.so", NULL, &rec,
                                               &diag),
                       LV_E_INTERNAL);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
        T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
        T_CHECK_EQ_INT(count, before);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    }

    /* External unload after load_initial: commit must not count it as active. */
    reset_trace();
    T_CHECK_EQ_INT(ready_boot(&e, &boot), LV_OK);
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_initial_name(&e, boot, "loader_ok.so", &spec, &rec, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);

    t_env_fini(&e);
}

static void test_cleanup_retry_via_abort(void)
{
    t_env e;

    if (t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) != 0) {
        T_CHECK(0);
        return;
    }
    lv_boot *boot = NULL;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_plugin_load_record bad;
    lv_plugin_load_record got;
    lv_diag diag;
    lv_boot_attempt st;
    lv_cell_info info;

    t_spec_default(&spec);

    /* Abort with a plugin whose fini fails: abort reports the error, stage
     * becomes ABORTED, and a second abort retries successfully. */
    reset_trace();
    T_CHECK_EQ_INT(ready_boot(&e, &boot), LV_OK);
    T_CHECK_EQ_INT(load_initial_name(&e, boot, "loader_unload_fini_fail.so",
                                     &spec, &rec, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(trace_count("init:unload-fini-fail"), 1);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(trace_count("fini:fail-first:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOAD_FAILED);
    T_CHECK_EQ_INT(got.flags, LV_PLUGIN_RECORD_FINI_FAILED);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DRAINED);

    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(trace_count("fini:ok-retry:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);

    /* load_initial failure while the already-loaded plugin's fini fails:
     * cleanup is left pending and abort retries it to completion. */
    reset_trace();
    T_CHECK_EQ_INT(ready_boot(&e, &boot), LV_OK);
    T_CHECK_EQ_INT(load_initial_name(&e, boot, "loader_unload_fini_fail.so",
                                     &spec, &rec, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(load_initial_name(&e, boot, "does_not_exist.so", &spec, &bad,
                                     &diag),
                   LV_E_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(bad.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(trace_count("fini:fail-first:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOAD_FAILED);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DRAINED);

    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(trace_count("fini:ok-retry:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);

    t_env_fini(&e);
}

static void test_abort_after_rejection(void)
{
    t_env e;

    if (t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) != 0) {
        T_CHECK(0);
        return;
    }
    lv_boot *boot = NULL;
    lv_program_image img;
    lv_artifact art;
    lv_diag diag;
    lv_boot_attempt st;

    memset(&art, 0, sizeof(art));
    art.name = "a.so";
    t_digest_fill(&art.digest, 1u);
    t_image_default(&img, "other-commit", &art, 1u, NULL);
    T_CHECK_EQ_INT(make_boot(&e, g_trusted, &boot), LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(st.last_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(st.reason, LV_REASON_OUT_OF_SCOPE);

    t_env_fini(&e);
}

int main(void)
{
    T_CHECK(t_mkdtemp(g_tmp, sizeof(g_tmp), "boot-stage0") == 0);
    if (snprintf(g_trace, sizeof(g_trace), "%s/trace.txt", g_tmp) >=
        (int)sizeof(g_trace)) {
        return 1;
    }
    setenv("LVMPS_TEST_TRACE", g_trace, 1);
    T_CHECK(t_check_fixture_exists("loader_ok.so"));
    T_CHECK(t_check_fixture_exists("loader_ok_alt.so"));
    T_CHECK(t_check_fixture_exists("loader_bad_abi.so"));
    T_CHECK(t_check_fixture_exists("loader_unload_fini_fail.so"));

    test_positive_flow();
    test_stage_guards_and_abort();
    test_load_initial_failures();
    test_cleanup_retry_via_abort();
    test_abort_after_rejection();

    unsetenv("LVMPS_TEST_TRACE");
    (void)t_rm_rf(g_tmp);
    return t_finish("boot_stage0");
}
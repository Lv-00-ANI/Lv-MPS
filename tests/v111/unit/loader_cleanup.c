/* Loader cleanup/retry unit tests: init failure with failing fini, unload
 * with failing fini, retry semantics, Cell states (FAILED / DRAINED /
 * DESTROYED), record flags, failed-id reuse and record history. */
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

static lv_err load_fixture(lv_plugin_loader *loader, const char *name,
                           const lv_plugin_load_spec *spec,
                           lv_plugin_load_record *rec, lv_diag *diag)
{
    char path[1024];
    if (t_fixture_path(path, sizeof(path), name) != 0) {
        return LV_E_INTERNAL;
    }
    return lvmps_plugin_loader_load(loader, path, spec, rec, diag);
}

static void test_init_fail_fini_fail_retry(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_plugin_load_record got;
    lv_diag diag;
    lv_cell_info info;
    uint32_t count = 0u;
    uint32_t roots;

    T_CHECK(t_env_init(&e, 8u, 4u * 1024u * 1024u, 1) == 0);
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_init_fail_fini_fail.so", &spec,
                                &rec, &diag),
                   LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.status, LV_E_NOT_READY);
    T_CHECK(rec.load_id != 0u);
    T_CHECK(lvmps_cell_id_valid(rec.cell));
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(rec.flags, LV_PLUGIN_RECORD_FINI_FAILED);
    T_CHECK_EQ_INT(rec.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(rec.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(trace_count("init:fail-fini-fail"), 1);
    T_CHECK_EQ_INT(trace_count("fini:fail-first:magic"), 1);
    T_CHECK_EQ_INT(trace_count("fini:ok-retry:magic"), 0);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_FAILED);
    T_CHECK_EQ_INT(info.in_flight, 0);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 1);

    /* Cleanup retry: fini is invoked a second time and then the Cell is
     * destroyed. The original init error remains in the record. */
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag), LV_OK);
    T_CHECK_EQ_INT(trace_count("fini:fail-first:magic"), 1);
    T_CHECK_EQ_INT(trace_count("fini:ok-retry:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(got.flags, LV_PLUGIN_RECORD_NONE);
    T_CHECK_EQ_INT(got.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(got.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag),
                   LV_E_NOT_READY);

    /* Failed ids do not stay reserved: the same id can now be loaded. */
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok_reuse.so", &spec, &rec,
                                &diag),
                   LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(trace_count("init:reuse"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 2);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag), LV_OK);
    T_CHECK_EQ_INT(trace_count("fini:reuse:magic"), 1);
    roots = 0u;
    {
        lv_cell_id zero;
        size_t total = 0u;
        memset(&zero, 0, sizeof(zero));
        (void)lvmps_cell_core_children(e.cells, &zero, NULL, 0u, &total);
        roots = (uint32_t)total;
    }
    /* The destroyed Cell slot is reused with a higher generation, so the
     * registry still holds a single root Cell. */
    T_CHECK_EQ_INT(roots, 1);
    t_env_fini(&e);
}

static void test_unload_fini_fail_retry(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_plugin_load_record got;
    lv_diag diag;
    lv_cell_info info;

    T_CHECK(t_env_init(&e, 8u, 4u * 1024u * 1024u, 1) == 0);
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_unload_fini_fail.so", &spec,
                                &rec, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(trace_count("init:unload-fini-fail"), 1);

    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag),
                   LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.status, LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(trace_count("fini:fail-first:magic"), 1);
    T_CHECK_EQ_INT(trace_count("fini:ok-retry:magic"), 0);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOAD_FAILED);
    T_CHECK_EQ_INT(got.flags, LV_PLUGIN_RECORD_FINI_FAILED);
    T_CHECK_EQ_INT(got.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DRAINED);
    T_CHECK_EQ_INT(info.in_flight, 0);

    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag), LV_OK);
    T_CHECK_EQ_INT(trace_count("fini:fail-first:magic"), 1);
    T_CHECK_EQ_INT(trace_count("fini:ok-retry:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(got.flags, LV_PLUGIN_RECORD_NONE);
    T_CHECK_EQ_INT(got.last_error, LV_OK);
    T_CHECK_EQ_INT(got.reason, LV_REASON_NONE);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag),
                   LV_E_NOT_READY);
    t_env_fini(&e);
}

static void test_failed_id_reuse(t_env *e)
{
    lv_plugin_load_spec spec;
    lv_plugin_load_record failed;
    lv_plugin_load_record ok;
    lv_diag diag;
    lv_cell_info info;
    uint32_t count_before = 0u;
    uint32_t count_after = 0u;

    reset_trace();
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e->loader, &count_before), LV_OK);
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e->loader, "loader_init_fail.so", &spec, &failed,
                                &diag),
                   LV_E_NOT_READY);
    T_CHECK_EQ_INT(failed.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(trace_count("init:fail"), 1);
    T_CHECK_EQ_INT(trace_count("fini:after-init-fail:magic"), 1);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e->cells, &failed.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);

    T_CHECK_EQ_INT(load_fixture(e->loader, "loader_ok_reuse.so", &spec, &ok,
                                &diag),
                   LV_OK);
    T_CHECK_EQ_INT(ok.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(trace_count("init:reuse"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e->loader, &count_after), LV_OK);
    T_CHECK_EQ_INT(count_after, count_before + 2u);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e->loader, ok.load_id, &diag), LV_OK);
    T_CHECK_EQ_INT(trace_count("fini:reuse:magic"), 1);
}

int main(void)
{
    t_env e;

    T_CHECK(t_mkdtemp(g_tmp, sizeof(g_tmp), "loader-cleanup") == 0);
    if (snprintf(g_trace, sizeof(g_trace), "%s/trace.txt", g_tmp) >=
        (int)sizeof(g_trace)) {
        return 1;
    }
    setenv("LVMPS_TEST_TRACE", g_trace, 1);
    T_CHECK(t_check_fixture_exists("loader_init_fail_fini_fail.so"));
    T_CHECK(t_check_fixture_exists("loader_unload_fini_fail.so"));
    T_CHECK(t_check_fixture_exists("loader_ok_reuse.so"));

    test_init_fail_fini_fail_retry();
    test_unload_fini_fail_retry();
    T_CHECK(t_env_init(&e, 8u, 4u * 1024u * 1024u, 1) == 0);
    test_failed_id_reuse(&e);
    t_env_fini(&e);

    unsetenv("LVMPS_TEST_TRACE");
    (void)t_rm_rf(g_tmp);
    return t_finish("loader_cleanup");
}
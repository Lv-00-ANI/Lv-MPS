/* Loader failure-path unit tests: descriptor/ABI/metadata/symbol/expected
 * checks, mechanism capability gating, init failure with fini cleanup, and
 * unknown init error normalization. Every rejection must leave no ACTIVE or
 * LOADING record and no live Cell. */
#include "boot_env_util.h"

static char g_tmp[512];
static char g_trace[600];

static int cell_is_zero(const lv_cell_id *id)
{
    return id->realm == 0u && id->instance == 0u && id->generation == 0u;
}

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

static uint32_t root_count(t_env *e)
{
    lv_cell_id zero;
    size_t total = 0u;
    memset(&zero, 0, sizeof(zero));
    (void)lvmps_cell_core_children(e->cells, &zero, NULL, 0u, &total);
    return (uint32_t)total;
}

/* Assert that no record is ACTIVE or LOADING, and return the record count. */
static uint32_t assert_no_active_records(lv_plugin_loader *loader)
{
    uint32_t count = 0u;
    uint64_t id;
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(loader, &count), LV_OK);
    for (id = 1u; id <= (uint64_t)count; ++id) {
        lv_plugin_load_record rec;
        if (lvmps_plugin_loader_get(loader, id, &rec) == LV_OK) {
            T_CHECK(rec.state != (uint32_t)LV_PLUGIN_ACTIVE);
            T_CHECK(rec.state != (uint32_t)LV_PLUGIN_LOADING);
        }
    }
    return count;
}

/* Expect a pre-Cell failure: no init/fini executed, no Cell created, one
 * FAILED record stored, and the expected error/reason reported. */
static void expect_pre_cell_failure(t_env *e, const char *fixture,
                                    const lv_plugin_load_spec *spec,
                                    lv_err want_err, lv_reason want_diag_reason,
                                    lv_reason want_rec_reason,
                                    const char *want_id)
{
    lv_plugin_load_record rec;
    lv_diag diag;
    uint32_t before = 0u;
    uint32_t after = 0u;
    uint32_t roots_before = root_count(e);
    lv_err err;

    reset_trace();
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e->loader, &before), LV_OK);
    memset(&rec, 0xAA, sizeof(rec));
    err = load_fixture(e->loader, fixture, spec, &rec, &diag);
    T_CHECK_EQ_INT(err, want_err);
    T_CHECK_EQ_INT(diag.status, want_err);
    T_CHECK_EQ_INT(diag.reason, want_diag_reason);
    T_CHECK(rec.load_id != 0u);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(rec.last_error, want_err);
    T_CHECK_EQ_INT(rec.reason, want_rec_reason);
    T_CHECK_EQ_INT(rec.flags, LV_PLUGIN_RECORD_NONE);
    T_CHECK(cell_is_zero(&rec.cell));
    if (want_id != NULL) {
        T_CHECK(rec.plugin_id != NULL && strcmp(rec.plugin_id, want_id) == 0);
    }
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-abi"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-api"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-hash"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-id"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-kind"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-flags"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-version"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-deps"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-init"), 0);
    T_CHECK_EQ_INT(trace_count("fini:UNEXPECTED-bad-init"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-abi"), 0);
    T_CHECK_EQ_INT(trace_count("init:ok"), 0);
    T_CHECK_EQ_INT(trace_count("init:alt"), 0);
    T_CHECK_EQ_INT(root_count(e), roots_before);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e->loader, &after), LV_OK);
    T_CHECK_EQ_INT(after, before + 1u);
    (void)assert_no_active_records(e->loader);
}

static void test_descriptor_and_metadata(t_env *e)
{
    lv_plugin_load_spec spec;
    t_spec_default(&spec);

    expect_pre_cell_failure(e, "loader_bad_abi.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_ABI_INCOMPATIBLE, LV_REASON_ABI_INCOMPATIBLE,
                            NULL);
    expect_pre_cell_failure(e, "loader_bad_api.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_ABI_INCOMPATIBLE, LV_REASON_ABI_INCOMPATIBLE,
                            NULL);
    expect_pre_cell_failure(e, "loader_bad_hash.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            NULL);
    expect_pre_cell_failure(e, "loader_bad_id.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            NULL);
    expect_pre_cell_failure(e, "loader_bad_kind.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            NULL);
    expect_pre_cell_failure(e, "loader_bad_flags.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            NULL);
    expect_pre_cell_failure(e, "loader_bad_version.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            NULL);
    expect_pre_cell_failure(e, "loader_bad_deps.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            NULL);
    expect_pre_cell_failure(e, "loader_bad_init.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            NULL);
    expect_pre_cell_failure(e, "loader_no_entry.so", &spec, LV_E_NOT_READY,
                            LV_REASON_NOT_READY, LV_REASON_NOT_READY, NULL);
}

static void test_expected_values(t_env *e)
{
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_diag diag;
    uint64_t ok_hash = lvmps_fnv1a64("kplug.test.ok", strlen("kplug.test.ok"));

    reset_trace();
    t_spec_default(&spec);
    spec.expected_id = "kplug.test.ok";
    spec.expected_id_hash = ok_hash;
    spec.expected_version = 1u;
    T_CHECK_EQ_INT(load_fixture(e->loader, "loader_ok.so", &spec, &rec, &diag), LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e->loader, rec.load_id, &diag), LV_OK);

    spec.expected_id = "kplug.test.other";
    spec.expected_id_hash = 0u;
    spec.expected_version = 0u;
    expect_pre_cell_failure(e, "loader_ok.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            NULL);

    t_spec_default(&spec);
    spec.expected_id = NULL;
    spec.expected_id_hash = ok_hash + 1u;
    expect_pre_cell_failure(e, "loader_ok.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            NULL);

    t_spec_default(&spec);
    spec.expected_version = 9u;
    expect_pre_cell_failure(e, "loader_ok.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_VERSION_MISMATCH,
                            LV_REASON_VERSION_MISMATCH, NULL);

    t_spec_default(&spec);
    spec.expected_id = "";
    expect_pre_cell_failure(e, "loader_ok.so", &spec, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            NULL);

    /* Correct hash + version with no expected_id string is a valid load. */
    reset_trace();
    t_spec_default(&spec);
    spec.expected_id = NULL;
    spec.expected_id_hash = ok_hash;
    spec.expected_version = 1u;
    T_CHECK_EQ_INT(load_fixture(e->loader, "loader_ok.so", &spec, &rec, &diag), LV_OK);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e->loader, rec.load_id, &diag), LV_OK);
}

static void test_mechanism_capability(void)
{
    t_env missing;
    t_env present;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_cell_info info;

    T_CHECK(t_env_init(&missing, 4u, 4u * 1024u * 1024u, 0) == 0);
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(missing.loader, "loader_mech.so", &spec, &rec,
                                &diag),
                   LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_MISSING_COVERAGE);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(rec.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(rec.reason, LV_REASON_MISSING_COVERAGE);
    T_CHECK(cell_is_zero(&rec.cell));
    T_CHECK_EQ_INT(trace_count("init:mech-ok"), 0);
    T_CHECK_EQ_INT(trace_count("init:mech-bad"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-abi"), 0);
    T_CHECK_EQ_INT(root_count(&missing), 0);
    T_CHECK_EQ_INT(assert_no_active_records(missing.loader), 1);
    t_env_fini(&missing);

    T_CHECK(t_env_init(&present, 4u, 4u * 1024u * 1024u, 1) == 0);
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(present.loader, "loader_mech.so", &spec, &rec,
                                &diag),
                   LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(trace_count("init:mech-ok"), 1);
    T_CHECK_EQ_INT(lvmps_cell_core_get(present.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_READY);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(present.loader, rec.load_id, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(trace_count("fini:mech:magic"), 1);
    t_env_fini(&present);
}

static void test_init_failure_calls_fini(t_env *e)
{
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_cell_info info;
    uint32_t before = 0u;
    uint32_t after = 0u;
    uint32_t roots_before = root_count(e);

    reset_trace();
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e->loader, &before), LV_OK);
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e->loader, "loader_init_fail.so", &spec, &rec,
                                &diag),
                   LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.status, LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK(rec.load_id != 0u);
    T_CHECK(lvmps_cell_id_valid(rec.cell));
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(rec.flags, LV_PLUGIN_RECORD_NONE);
    T_CHECK_EQ_INT(rec.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(rec.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(trace_count("init:fail"), 1);
    T_CHECK_EQ_INT(trace_count("fini:after-init-fail:magic"), 1);
    T_CHECK_EQ_INT(trace_count("fini:after-init-fail:badstate"), 0);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e->cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
    T_CHECK_EQ_INT(info.in_flight, 0);
    T_CHECK_EQ_INT(root_count(e), roots_before);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e->loader, &after), LV_OK);
    T_CHECK_EQ_INT(after, before + 1u);
    T_CHECK_EQ_INT(assert_no_active_records(e->loader), after);
    /* Cleanup already completed: a second cleanup attempt is refused. */
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e->loader, rec.load_id, &diag),
                   LV_E_NOT_READY);

    /* Unknown numeric error from init is never treated as success. */
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e->loader, "loader_init_badcode.so", &spec, &rec,
                                &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_INTERNAL);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(rec.last_error, LV_E_INTERNAL);
    T_CHECK_EQ_INT(rec.flags, LV_PLUGIN_RECORD_NONE);
    T_CHECK_EQ_INT(trace_count("init:badcode"), 1);
    T_CHECK_EQ_INT(trace_count("fini:badcode:magic"), 1);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e->cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
}

int main(void)
{
    t_env e;

    T_CHECK(t_mkdtemp(g_tmp, sizeof(g_tmp), "loader-failure") == 0);
    if (snprintf(g_trace, sizeof(g_trace), "%s/trace.txt", g_tmp) >=
        (int)sizeof(g_trace)) {
        return 1;
    }
    setenv("LVMPS_TEST_TRACE", g_trace, 1);
    T_CHECK(t_check_fixture_exists("loader_bad_abi.so"));
    T_CHECK(t_check_fixture_exists("loader_no_entry.so"));
    T_CHECK(t_check_fixture_exists("loader_init_fail.so"));
    T_CHECK(t_env_init(&e, 64u, 12u * 1024u * 1024u, 1) == 0);

    test_descriptor_and_metadata(&e);
    test_expected_values(&e);
    test_mechanism_capability();
    test_init_failure_calls_fini(&e);

    t_env_fini(&e);
    unsetenv("LVMPS_TEST_TRACE");
    (void)t_rm_rf(g_tmp);
    return t_finish("loader_failure");
}
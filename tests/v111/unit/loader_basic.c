/* Loader basic unit tests: create config validation, positive load/unload,
 * records, cells, user-role rejection, argument validation, duplicate ids and
 * capacity. Real .so fixtures are loaded via dlopen. */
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

static lv_err unload_id(lv_plugin_loader *loader, uint64_t id, lv_diag *diag)
{
    return lvmps_plugin_loader_unload(loader, id, diag);
}

static uint32_t root_count(t_env *e)
{
    lv_cell_id zero;
    size_t total = 0u;
    memset(&zero, 0, sizeof(zero));
    (void)lvmps_cell_core_children(e->cells, &zero, NULL, 0u, &total);
    return (uint32_t)total;
}

static void test_create_validation(void)
{
    t_env e;
    lv_plugin_loader_config cfg;
    lv_plugin_loader *l = NULL;
    lv_mechanism_table bad;

    T_CHECK(t_env_init(&e, 4u, 2u * 1024u * 1024u, 1) == 0);
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = e.arena;
    cfg.cells = e.cells;
    cfg.handles = e.handles;
    cfg.mechanisms = &e.mech;
    cfg.issuance_domain = 1u;
    cfg.max_plugins = 4u;

    T_CHECK(lvmps_plugin_loader_create(NULL, &l) == LV_E_INTERNAL);
    T_CHECK(lvmps_plugin_loader_create(&cfg, NULL) == LV_E_INTERNAL);
    T_CHECK(l == NULL);

    {
        lv_plugin_loader_config c = cfg;
        c.arena = NULL;
        T_CHECK(lvmps_plugin_loader_create(&c, &l) == LV_E_INTERNAL);
        c = cfg;
        c.cells = NULL;
        T_CHECK(lvmps_plugin_loader_create(&c, &l) == LV_E_INTERNAL);
        c = cfg;
        c.handles = NULL;
        T_CHECK(lvmps_plugin_loader_create(&c, &l) == LV_E_INTERNAL);
        c = cfg;
        c.mechanisms = NULL;
        T_CHECK(lvmps_plugin_loader_create(&c, &l) == LV_E_INTERNAL);
        c = cfg;
        c.issuance_domain = 0u;
        T_CHECK(lvmps_plugin_loader_create(&c, &l) == LV_E_INTERNAL);
        c = cfg;
        c.max_plugins = 0u;
        T_CHECK(lvmps_plugin_loader_create(&c, &l) == LV_E_INTERNAL);
        c = cfg;
        c.flags = 1u;
        T_CHECK(lvmps_plugin_loader_create(&c, &l) == LV_E_INTERNAL);
    }
    bad = e.mech;
    bad.api_version = 99u;
    cfg.mechanisms = &bad;
    T_CHECK(lvmps_plugin_loader_create(&cfg, &l) == LV_E_TYPE_MISMATCH);
    bad = e.mech;
    bad.struct_size = 1u;
    T_CHECK(lvmps_plugin_loader_create(&cfg, &l) == LV_E_INTERNAL);
    T_CHECK(l == NULL);
    t_env_fini(&e);
}

static void test_positive_and_unload(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_plugin_load_record got;
    lv_diag diag;
    lv_cell_info info;
    uint32_t count = 0u;
    lv_err err;

    T_CHECK(t_env_init(&e, 8u, 4u * 1024u * 1024u, 1) == 0);
    reset_trace();
    t_spec_default(&spec);
    memset(&rec, 0xAA, sizeof(rec));
    err = load_fixture(e.loader, "loader_ok.so", &spec, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(diag.status, LV_OK);
    T_CHECK(rec.load_id != 0u);
    T_CHECK(lvmps_cell_id_valid(rec.cell));
    T_CHECK(rec.plugin_id != NULL && strcmp(rec.plugin_id, "kplug.test.ok") == 0);
    T_CHECK(rec.plugin_id_hash ==
            lvmps_fnv1a64("kplug.test.ok", strlen("kplug.test.ok")));
    T_CHECK_EQ_INT(rec.plugin_version, 1);
    T_CHECK_EQ_INT(rec.kind, LV_KPLUG_KIND_GENERIC);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(rec.flags, LV_PLUGIN_RECORD_NONE);
    T_CHECK_EQ_INT(rec.last_error, LV_OK);
    T_CHECK_EQ_INT(rec.reason, LV_REASON_NONE);
    T_CHECK_EQ_INT(trace_count("init:ok"), 1);
    T_CHECK_EQ_INT(trace_count("fini:ok:magic"), 0);

    err = lvmps_cell_core_get(e.cells, &rec.cell, &info);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_READY);
    T_CHECK_EQ_INT(info.mode, LV_MODE_RESTRICTED);
    T_CHECK_EQ_INT(info.max_inflight, 2);
    T_CHECK_EQ_INT(info.quota_units, 100);
    T_CHECK_EQ_INT(info.in_flight, 0);
    T_CHECK_EQ_INT(info.reserved_units, 0);
    T_CHECK_EQ_INT(info.children, 0);
    T_CHECK_EQ_INT(info.roles, 0);
    T_CHECK(cell_is_zero(&info.parent));
    T_CHECK_EQ_INT(root_count(&e), 1);

    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(NULL, &count), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, NULL), LV_E_INTERNAL);

    memset(&got, 0, sizeof(got));
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK(got.load_id == rec.load_id);
    T_CHECK(got.plugin_id == rec.plugin_id);
    T_CHECK(got.cell.instance == rec.cell.instance);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, 999999u, &got),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, NULL),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(NULL, rec.load_id, &got),
                   LV_E_INTERNAL);

    /* Unknown unload ids. */
    T_CHECK_EQ_INT(unload_id(e.loader, 999999u, &diag), LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_HANDLE_STALE);
    T_CHECK_EQ_INT(unload_id(e.loader, 0u, &diag), LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(unload_id(NULL, rec.load_id, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(unload_id(e.loader, rec.load_id, &diag), LV_OK);
    T_CHECK_EQ_INT(trace_count("fini:ok:magic"), 1);
    err = lvmps_cell_core_get(e.cells, &rec.cell, &info);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(got.flags, LV_PLUGIN_RECORD_NONE);
    T_CHECK_EQ_INT(got.last_error, LV_OK);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 1);
    T_CHECK_EQ_INT(unload_id(e.loader, rec.load_id, &diag), LV_E_NOT_READY);
    t_env_fini(&e);
}

static void test_multi_plugin(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record r1;
    lv_plugin_load_record r2;
    lv_plugin_load_record got;
    lv_diag diag;
    uint32_t count = 0u;
    lv_cell_info info;

    T_CHECK(t_env_init(&e, 8u, 4u * 1024u * 1024u, 1) == 0);
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok.so", &spec, &r1, &diag), LV_OK);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok_alt.so", &spec, &r2, &diag), LV_OK);
    T_CHECK(r1.load_id != r2.load_id);
    T_CHECK(r1.cell.instance != r2.cell.instance);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 2);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &r1.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_READY);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &r2.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_READY);
    T_CHECK_EQ_INT(trace_count("init:ok"), 1);
    T_CHECK_EQ_INT(trace_count("init:alt"), 1);

    T_CHECK_EQ_INT(unload_id(e.loader, r2.load_id, &diag), LV_OK);
    T_CHECK_EQ_INT(trace_count("fini:alt:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, r1.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, r2.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(unload_id(e.loader, r1.load_id, &diag), LV_OK);
    T_CHECK_EQ_INT(trace_count("fini:ok:magic"), 1);
    t_env_fini(&e);
}

static void test_user_role_rejected(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_diag diag;
    uint32_t count_before = 0u;
    uint32_t count_after = 0u;
    uint32_t roots_before;
    lv_err err;

    T_CHECK(t_env_init(&e, 8u, 4u * 1024u * 1024u, 1) == 0);
    reset_trace();
    roots_before = root_count(&e);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count_before), LV_OK);
    t_spec_default(&spec);
    spec.role = LV_PLUGIN_ROLE_USER;
    err = load_fixture(e.loader, "loader_ok.so", &spec, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.status, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK(rec.load_id != 0u);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(rec.last_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(rec.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK(rec.plugin_id == NULL);
    T_CHECK(cell_is_zero(&rec.cell));
    T_CHECK_EQ_INT(trace_count("init:ok"), 0);
    T_CHECK_EQ_INT(trace_count("init:UNEXPECTED-bad-abi"), 0);
    T_CHECK_EQ_INT(root_count(&e), roots_before);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count_after), LV_OK);
    T_CHECK_EQ_INT(count_after, count_before + 1u);
    /* A FAILED record without pending cleanup cannot be unloaded. */
    T_CHECK_EQ_INT(unload_id(e.loader, rec.load_id, &diag), LV_E_NOT_READY);
    t_env_fini(&e);
}

static void test_argument_validation(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_diag diag;
    uint32_t count_before = 0u;
    uint32_t count_after = 0u;
    char path[1024];
    lv_err err;

    T_CHECK(t_env_init(&e, 8u, 4u * 1024u * 1024u, 1) == 0);
    T_CHECK(t_fixture_path(path, sizeof(path), "loader_ok.so") == 0);
    reset_trace();
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count_before), LV_OK);
    t_spec_default(&spec);

    memset(&rec, 0xAA, sizeof(rec));
    T_CHECK_EQ_INT(lvmps_plugin_loader_load(NULL, path, &spec, &rec, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(rec.load_id, 0u);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_INTERNAL);
    T_CHECK_EQ_INT(lvmps_plugin_loader_load(e.loader, NULL, &spec, &rec, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_plugin_loader_load(e.loader, "", &spec, &rec, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_plugin_loader_load(e.loader, path, NULL, &rec, &diag),
                   LV_E_INTERNAL);

    {
        lv_plugin_load_spec s = spec;
        s.flags = 1u;
        T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok.so", &s, &rec, &diag),
                       LV_E_INTERNAL);
        s = spec;
        s.reserved = 1u;
        T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok.so", &s, &rec, &diag),
                       LV_E_INTERNAL);
        s = spec;
        s.role = 99u;
        T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok.so", &s, &rec, &diag),
                       LV_E_INTERNAL);
        s = spec;
        s.cell_max_inflight = 0u;
        T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok.so", &s, &rec, &diag),
                       LV_E_INTERNAL);
        s = spec;
        s.parent.realm = 1u;
        s.parent.instance = 0u;
        s.parent.generation = 1u;
        T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok.so", &s, &rec, &diag),
                       LV_E_INTERNAL);
    }
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count_after), LV_OK);
    T_CHECK_EQ_INT(count_after, count_before);
    T_CHECK_EQ_INT(trace_count("init:ok"), 0);

    /* Missing artifact path: a FAILED record is stored, no Cell is created. */
    err = lvmps_plugin_loader_load(e.loader, "/nonexistent/lvmps/plugin.so",
                                   &spec, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK(rec.load_id != 0u);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(rec.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(rec.reason, LV_REASON_NOT_READY);
    T_CHECK(cell_is_zero(&rec.cell));
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count_after), LV_OK);
    T_CHECK_EQ_INT(count_after, count_before + 1u);
    T_CHECK_EQ_INT(trace_count("init:ok"), 0);
    t_env_fini(&e);
}

static void test_duplicate_active_id(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record r1;
    lv_plugin_load_record dup;
    lv_plugin_load_record got;
    lv_diag diag;
    uint32_t count = 0u;
    lv_cell_info info;

    T_CHECK(t_env_init(&e, 8u, 4u * 1024u * 1024u, 1) == 0);
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok.so", &spec, &r1, &diag), LV_OK);
    T_CHECK_EQ_INT(trace_count("init:ok"), 1);

    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok_dup.so", &spec, &dup, &diag),
                   LV_E_TYPE_MISMATCH);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_TYPE_MISMATCH);
    T_CHECK(dup.load_id != 0u && dup.load_id != r1.load_id);
    T_CHECK_EQ_INT(dup.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(dup.last_error, LV_E_TYPE_MISMATCH);
    T_CHECK(dup.plugin_id != NULL && strcmp(dup.plugin_id, "kplug.test.ok") == 0);
    T_CHECK_EQ_INT(dup.plugin_version, 2);
    T_CHECK(cell_is_zero(&dup.cell));
    T_CHECK_EQ_INT(trace_count("init:dup"), 0);
    T_CHECK_EQ_INT(trace_count("init:ok"), 1);

    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, r1.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(got.plugin_version, 1);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &r1.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_READY);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 2);

    /* After the original is unloaded the same id can be loaded again. */
    T_CHECK_EQ_INT(unload_id(e.loader, r1.load_id, &diag), LV_OK);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok_dup.so", &spec, &got, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(got.plugin_version, 2);
    T_CHECK_EQ_INT(trace_count("init:dup"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 3);
    T_CHECK_EQ_INT(unload_id(e.loader, got.load_id, &diag), LV_OK);
    t_env_fini(&e);
}

static void test_table_full(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record r1;
    lv_plugin_load_record r2;
    lv_diag diag;
    uint32_t count = 0u;
    lv_err err;

    T_CHECK(t_env_init(&e, 1u, 4u * 1024u * 1024u, 1) == 0);
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok.so", &spec, &r1, &diag), LV_OK);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 1);

    memset(&r2, 0xAA, sizeof(r2));
    err = load_fixture(e.loader, "loader_ok_alt.so", &spec, &r2, &diag);
    T_CHECK_EQ_INT(err, LV_E_POOL_FULL);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_CAPACITY);
    T_CHECK_EQ_INT(r2.load_id, 0u);
    T_CHECK_EQ_INT(r2.state, 0);
    T_CHECK_EQ_INT(trace_count("init:alt"), 0);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 1);
    T_CHECK_EQ_INT(unload_id(e.loader, r1.load_id, &diag), LV_OK);
    /* Records are history: even after unload the table stays full. */
    err = load_fixture(e.loader, "loader_ok_alt.so", &spec, &r2, &diag);
    T_CHECK_EQ_INT(err, LV_E_POOL_FULL);
    t_env_fini(&e);
}

static void test_failed_attempt_consumes_capacity(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record r1;
    lv_plugin_load_record r2;
    lv_diag diag;

    T_CHECK(t_env_init(&e, 1u, 4u * 1024u * 1024u, 1) == 0);
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_init_fail.so", &spec, &r1, &diag),
                   LV_E_NOT_READY);
    T_CHECK_EQ_INT(r1.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok.so", &spec, &r2, &diag),
                   LV_E_POOL_FULL);
    t_env_fini(&e);
}


static void test_unload_blocked_by_live_child(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_plugin_load_record got;
    lv_cell_spec child_spec;
    lv_cell_id child;
    lv_cell_info info;
    lv_diag diag;

    T_CHECK(t_env_init(&e, 4u, 4u * 1024u * 1024u, 1) == 0);
    reset_trace();
    t_spec_default(&spec);
    T_CHECK_EQ_INT(load_fixture(e.loader, "loader_ok.so", &spec, &rec, &diag),
                   LV_OK);
    memset(&child_spec, 0, sizeof(child_spec));
    child_spec.parent = rec.cell;
    child_spec.mode = LV_MODE_RESTRICTED;
    child_spec.max_inflight = 1u;
    child_spec.quota_units = 1u;
    memset(&child, 0, sizeof(child));
    T_CHECK_EQ_INT(lvmps_cell_core_add(e.cells, &child_spec, &child), LV_OK);
    T_CHECK_EQ_INT(lvmps_cell_core_transition(e.cells, &child, LV_CELL_LOADING),
                   LV_OK);
    T_CHECK_EQ_INT(lvmps_cell_core_transition(e.cells, &child, LV_CELL_READY),
                   LV_OK);

    /* A live child Cell blocks unload; the record stays ACTIVE and fini is
     * not invoked. */
    T_CHECK_EQ_INT(unload_id(e.loader, rec.load_id, &diag), LV_E_DRAINING);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(trace_count("fini:ok:magic"), 0);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_READY);

    /* Retire the child; the historical child slot no longer blocks unload. */
    T_CHECK_EQ_INT(lvmps_cell_core_transition(e.cells, &child, LV_CELL_DRAINING),
                   LV_OK);
    T_CHECK_EQ_INT(lvmps_cell_core_transition(e.cells, &child, LV_CELL_DRAINED),
                   LV_OK);
    T_CHECK_EQ_INT(lvmps_cell_core_transition(e.cells, &child, LV_CELL_DESTROYED),
                   LV_OK);
    T_CHECK_EQ_INT(unload_id(e.loader, rec.load_id, &diag), LV_OK);
    T_CHECK_EQ_INT(trace_count("fini:ok:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
    t_env_fini(&e);
}

int main(void)
{
    T_CHECK(t_mkdtemp(g_tmp, sizeof(g_tmp), "loader-basic") == 0);
    if (snprintf(g_trace, sizeof(g_trace), "%s/trace.txt", g_tmp) >=
        (int)sizeof(g_trace)) {
        return 1;
    }
    setenv("LVMPS_TEST_TRACE", g_trace, 1);
    T_CHECK(t_check_fixture_exists("loader_ok.so"));
    T_CHECK(t_check_fixture_exists("loader_ok_dup.so"));
    T_CHECK(t_check_fixture_exists("loader_init_fail.so"));
    T_CHECK(t_check_fixture_exists("loader_ok_alt.so"));

    test_create_validation();
    test_positive_and_unload();
    test_multi_plugin();
    test_user_role_rejected();
    test_argument_validation();
    test_duplicate_active_id();
    test_table_full();
    test_failed_attempt_consumes_capacity();
    test_unload_blocked_by_live_child();

    unsetenv("LVMPS_TEST_TRACE");
    (void)t_rm_rf(g_tmp);
    return t_finish("loader_basic");
}
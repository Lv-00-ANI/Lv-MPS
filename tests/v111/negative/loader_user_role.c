/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* Negative: M0 kernel loader rejects a USER-role load request. Zero plugin
 * side effects: init is never called, no Cell is created, no ACTIVE/LOADING
 * record exists. A FAILED audit record is expected and counted. */
#include "unit/boot_env_util.h"

int main(void)
{
    char tmp[512];
    char trace[600];
    char path[1024];
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_diag diag;
    uint32_t count = 0u;
    lv_cell_id zero;
    size_t roots = 0u;
    lv_err err;

    if (t_mkdtemp(tmp, sizeof(tmp), "neg-loader-user") != 0) {
        return 2;
    }
    if (snprintf(trace, sizeof(trace), "%s/trace.txt", tmp) >=
        (int)sizeof(trace)) {
        return 2;
    }
    setenv("LVMPS_TEST_TRACE", trace, 1);
    if (t_env_init(&e, 4u, 2u * 1024u * 1024u, 1) != 0) {
        return 2;
    }
    if (t_fixture_path(path, sizeof(path), "loader_ok.so") != 0) {
        return 2;
    }
    t_spec_default(&spec);
    spec.role = LV_PLUGIN_ROLE_USER;
    memset(&rec, 0xAA, sizeof(rec));

    err = lvmps_plugin_loader_load(e.loader, path, &spec, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.status, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    T_CHECK_EQ_INT(rec.last_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(rec.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK(rec.cell.realm == 0u && rec.cell.instance == 0u &&
            rec.cell.generation == 0u);
    T_CHECK_EQ_INT(t_trace_count(trace, "init:ok"), 0);
    memset(&zero, 0, sizeof(zero));
    (void)lvmps_cell_core_children(e.cells, &zero, NULL, 0u, &roots);
    T_CHECK_EQ_INT(roots, 0u);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 1u);
    {
        lv_plugin_load_record got;
        T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got),
                       LV_OK);
        T_CHECK(got.state == (uint32_t)LV_PLUGIN_FAILED);
        T_CHECK_EQ_INT(got.flags, LV_PLUGIN_RECORD_NONE);
    }
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag),
                   LV_E_NOT_READY);

    t_env_fini(&e);
    unsetenv("LVMPS_TEST_TRACE");
    (void)t_rm_rf(tmp);
    if (g_t_fails != 0) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

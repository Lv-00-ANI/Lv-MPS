/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M7 negative (D-M7-02): a Python checker declaring a malformed dependency
 * (min_version=0) is rejected at load time with E_TYPE_MISMATCH before the
 * class is instantiated/initialized; no plugin stays active and no Python
 * trace (init/fini) is produced. */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>
#include "internal/bridge/bridge_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
    lv_bridge_ops *ops = NULL;
    lv_bridge_python_plugin_spec spec;
    lv_bridge_python_plugin *p = NULL;
    lv_diag diag;
    lv_bridge_stats sb;
    lv_bridge_stats sa;
    lv_err err;
    char trace[256];
    FILE *f;

    (void)snprintf(trace, sizeof(trace), "/var/tmp/m7-neg-dep-trace-%ld.txt",
                   (long)getpid());
    (void)unlink(trace);
    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    (void)setenv("LVMPS_M7_TRACE_FILE", trace, 1);
    if (lvmps_bridge_python_session_open(&ops) != LV_OK || ops == NULL ||
        ops->init(ops->ctx) != LV_OK) {
        return 2;
    }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = "examples/v111/python/py_checker_bad_dep.py";
    spec.plugin_id = "example.py.checker.baddep";
    spec.plugin_version = 1u;
    spec.timeout_ms = 1000u;
    spec.cell = (lv_cell_id){1u, 2u, 1u};
    memset(&diag, 0, sizeof(diag));
    memset(&sb, 0, sizeof(sb));
    (void)lvmps_bridge_session_stats(ops, &sb);
    err = lvmps_bridge_python_plugin_load(ops, &spec, &p, &diag);
    memset(&sa, 0, sizeof(sa));
    (void)lvmps_bridge_session_stats(ops, &sa);
    f = fopen(trace, "r");
    if (f != NULL) {
        (void)fclose(f);
        (void)unlink(trace);
        (void)ops->fini(ops->ctx);
        (void)lvmps_bridge_python_session_close(ops);
        return 2;
    }
    if (err != LV_E_TYPE_MISMATCH || p != NULL ||
        diag.reason != LV_REASON_TYPE_MISMATCH ||
        sa.active_plugins != sb.active_plugins ||
        sa.outstanding_handles != 0u || sa.failures != sb.failures + 1u) {
        (void)ops->fini(ops->ctx);
        (void)lvmps_bridge_python_session_close(ops);
        return 2;
    }
    (void)ops->fini(ops->ctx);
    (void)lvmps_bridge_python_session_close(ops);
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

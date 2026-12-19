/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M7 negative: a Python checker that declares path_class="fast" is rejected at
 * load time with E_TYPE_MISMATCH before instantiation/init; no Python code of
 * the plugin runs and no plugin remains active. */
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
    lv_err err;
    lv_bridge_stats st;
    char trace[256];
    FILE *f;

    (void)snprintf(trace, sizeof(trace), "/var/tmp/m7-neg-trace-%ld.txt",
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
    spec.path = "examples/v111/python/py_checker_fast.py";
    spec.plugin_id = "example.py.checker.fast";
    spec.plugin_version = 1u;
    spec.timeout_ms = 1000u;
    spec.cell.realm = 1u;
    spec.cell.instance = 2u;
    spec.cell.generation = 1u;
    memset(&diag, 0, sizeof(diag));
    err = lvmps_bridge_python_plugin_load(ops, &spec, &p, &diag);
    memset(&st, 0, sizeof(st));
    (void)lvmps_bridge_session_stats(ops, &st);
    f = fopen(trace, "r");
    if (f != NULL) {
        (void)fclose(f);
        (void)unlink(trace);
        (void)ops->fini(ops->ctx);
        (void)lvmps_bridge_python_session_close(ops);
        return 2;
    }
    if (err != LV_E_TYPE_MISMATCH || p != NULL ||
        diag.reason != LV_REASON_TYPE_MISMATCH || st.active_plugins != 0u ||
        st.outstanding_handles != 0u) {
        (void)ops->fini(ops->ctx);
        (void)lvmps_bridge_python_session_close(ops);
        return 2;
    }
    (void)ops->fini(ops->ctx);
    (void)lvmps_bridge_python_session_close(ops);
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

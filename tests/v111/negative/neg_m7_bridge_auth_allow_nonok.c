/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M7 negative: an auth plugin returning a non-OK status together with
 * verdict=LEGAL/action=ALLOW must fail closed; the bridge normalizes it to
 * UNDECIDABLE/UNDECIDED with status E_TYPE_MISMATCH, never ALLOW. */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/auth.h>
#include "internal/bridge/bridge_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_knobs[256];

int main(void)
{
    lv_bridge_ops *ops = NULL;
    lv_bridge_python_plugin_spec spec;
    lv_bridge_python_plugin *p = NULL;
    const lv_auth_ops *aops = NULL;
    lv_auth_query q;
    lv_auth_result r;
    lv_diag diag;
    lv_err err;
    FILE *f;

    (void)snprintf(g_knobs, sizeof(g_knobs), "/var/tmp/m7-neg-auth-knobs-%ld.txt",
                   (long)getpid());
    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    (void)setenv("LVMPS_M7_KNOB_FILE", g_knobs, 1);
    f = fopen(g_knobs, "w");
    if (f != NULL) {
        (void)fprintf(f, "LVMPS_M7_PY_AUTH_MODE=allow_nonok\n");
        (void)fclose(f);
    }
    if (lvmps_bridge_python_session_open(&ops) != LV_OK || ops == NULL ||
        ops->init(ops->ctx) != LV_OK) {
        return 2;
    }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = "examples/v111/python/py_auth.py";
    spec.plugin_id = "example.py.auth";
    spec.plugin_version = 1u;
    spec.timeout_ms = 2000u;
    spec.cell.realm = 1u;
    spec.cell.instance = 2u;
    spec.cell.generation = 1u;
    err = lvmps_bridge_python_plugin_load(ops, &spec, &p, &diag);
    if (err != LV_OK || p == NULL) {
        (void)unlink(g_knobs);
        return 2;
    }
    err = lvmps_bridge_python_plugin_auth_ops(p, &aops, &diag);
    if (err != LV_OK || aops == NULL) {
        (void)unlink(g_knobs);
        return 2;
    }
    memset(&q, 0, sizeof(q));
    q.op.issuance_domain = 11u;
    q.op.boot_generation = 22u;
    q.op.sequence = 33u;
    q.subject.realm = 1u;
    q.subject.instance = 2u;
    q.subject.generation = 1u;
    q.kind = 1u;
    q.mode = (uint32_t)LV_MODE_RESTRICTED;
    q.policy_version = 7u;
    q.budget.steps = 1000u;
    q.budget.bytes = 4096u;
    q.budget.depth = 16u;
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    if (err != LV_E_TYPE_MISMATCH || r.status != LV_E_TYPE_MISMATCH ||
        r.verdict == LV_TRI_LEGAL || r.action == (uint32_t)LV_AUTH_ALLOW ||
        r.verdict != LV_TRI_UNDECIDABLE ||
        r.action != (uint32_t)LV_AUTH_UNDECIDED) {
        (void)lvmps_bridge_python_plugin_unload(p, &diag);
        (void)ops->fini(ops->ctx);
        (void)lvmps_bridge_python_session_close(ops);
        (void)unlink(g_knobs);
        return 2;
    }
    (void)lvmps_bridge_python_plugin_unload(p, &diag);
    (void)ops->fini(ops->ctx);
    (void)lvmps_bridge_python_session_close(ops);
    (void)unlink(g_knobs);
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

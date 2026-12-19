/* LVMPS-NEG: reason=E_UNJUDGED exit=1 side_effect=0 */
/* M7 negative: a Python plugin call() exception maps fail-closed to outcome
 * UNKNOWN with status E_UNJUDGED and EFFECT_UNKNOWN. The failing call raised
 * before mutating plugin state (no business effect); no output is reported. */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/plugin.h>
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
    lv_user_call call;
    lv_user_call_result res;
    lv_diag diag;
    uint8_t arg[16];
    uint8_t out[32];
    lv_bytes_out enc;
    lv_err err;
    FILE *f;

    (void)snprintf(g_knobs, sizeof(g_knobs), "/var/tmp/m7-neg-knobs-%ld.txt",
                   (long)getpid());
    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    (void)setenv("LVMPS_M7_KNOB_FILE", g_knobs, 1);
    f = fopen(g_knobs, "w");
    if (f != NULL) {
        (void)fprintf(f, "LVMPS_M7_PY_CALL_RAISE=1\n");
        (void)fclose(f);
    }
    if (lvmps_bridge_python_session_open(&ops) != LV_OK || ops == NULL ||
        ops->init(ops->ctx) != LV_OK) {
        return 2;
    }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = "examples/v111/python/py_business.py";
    spec.plugin_id = "example.py.business";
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
    memset(&enc, 0, sizeof(enc));
    enc.buf = arg;
    enc.cap = sizeof(arg);
    (void)lvmps_bridge_value_encode_int(5, &enc);
    memset(&call, 0, sizeof(call));
    call.struct_size = (uint32_t)sizeof(call);
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.subject = spec.cell;
    call.args.ptr = arg;
    call.args.len = enc.len;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.out.buf = out;
    call.out.cap = sizeof(out);
    memset(out, 0xDD, sizeof(out));
    memset(&res, 0, sizeof(res));
    err = lvmps_bridge_python_plugin_call(p, &call, &res, &diag);
    if (err != LV_E_UNJUDGED || res.status != LV_E_UNJUDGED ||
        res.outcome != (uint32_t)LV_USER_OUTCOME_UNKNOWN ||
        (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) == 0u ||
        call.out.len != 0u || out[0] != 0xDDu || res.diag.detail == NULL ||
        strstr(res.diag.detail, "ValueError") == NULL) {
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
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_UNJUDGED side_effect=0\n");
    return 1;
}

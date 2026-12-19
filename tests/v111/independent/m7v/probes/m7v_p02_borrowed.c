/* M7V P02: borrowed host CPython interpreter + init failure closed.
 *
 * Oracle O1 I3/I7: a host-initialized interpreter is borrowed (never
 * finalized by the bridge); a host-owned lv_mps module is never overwritten
 * (init fails closed) and can be retried once cleared.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>

#include "internal/bridge/bridge_service.h"
#include "m7v_helpers.h"
#include "m7v_probe_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_trace[256];
static char g_knob[256];

int main(void)
{
    m7v_ctx ctx;
    lv_bridge_ops *s = NULL;
    lv_bridge_stats st;
    lv_err err;
    uint8_t arg[16];
    uint8_t out[32];
    m7v_buf b;
    lv_bridge_result res;
    char entry[512];
    int64_t got = 0;
    int rc;

    m7v_init(&ctx, "M7-P02", "real-abi");
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7v-p02-%ld.trace", (long)getpid());
    (void)snprintf(g_knob, sizeof(g_knob), "/var/tmp/m7v-p02-%ld.knob", (long)getpid());
    m7v_trace_reset(g_trace);
    m7v_knob_clear(g_knob);
    m7v_probe_env(g_trace, g_knob);

    /* Host owns the interpreter. */
    Py_InitializeEx(0);
    m7v_check(&ctx, "host initialized CPython", Py_IsInitialized() == 1,
              "Py_IsInitialized=%d", Py_IsInitialized());
    m7v_check(&ctx, "bridge owns nothing before attach",
              lvmps_bridge_python_interpreter_owned() == 0u &&
                  lvmps_bridge_python_sessions() == 0u,
              "owned=%u sessions=%u", lvmps_bridge_python_interpreter_owned(),
              lvmps_bridge_python_sessions());

    rc = PyRun_SimpleString("import sys, types\n_d = types.ModuleType('lv_mps')\n_d.m7v_dummy = 123\nsys.modules['lv_mps'] = _d\n");
    m7v_check(&ctx, "host installs its own lv_mps module", rc == 0, "rc=%d", rc);
    if (rc != 0) {
        PyErr_Print();
    }

    err = lvmps_bridge_python_session_open(&s);
    m7v_check(&ctx, "open session in borrowed mode", err == LV_OK && s != NULL,
              "err=%s", m7v_errname(err));
    if (s == NULL) {
        return 1;
    }
    err = s->init(s->ctx);
    m7v_check(&ctx, "init fails closed when host already has lv_mps",
              err == LV_E_NOT_READY, "err=%s (%u)", m7v_errname(err), (unsigned)err);
    m7v_check(&ctx, "failed borrow leaves bridge unowned and host interpreter alive",
              lvmps_bridge_python_interpreter_owned() == 0u &&
                  lvmps_bridge_python_sessions() == 0u && Py_IsInitialized() == 1,
              "owned=%u sessions=%u PyInit=%d",
              lvmps_bridge_python_interpreter_owned(),
              lvmps_bridge_python_sessions(), Py_IsInitialized());
    rc = PyRun_SimpleString("import sys\nassert sys.modules['lv_mps'].m7v_dummy == 123\nassert not hasattr(sys.modules['lv_mps'], 'Handle')\n");
    m7v_check(&ctx, "host lv_mps module preserved (not overwritten)", rc == 0,
              "rc=%d", rc);
    if (rc != 0) {
        PyErr_Print();
    }

    rc = PyRun_SimpleString("import sys\ndel sys.modules['lv_mps']\n");
    m7v_check(&ctx, "remove host dummy lv_mps", rc == 0, "rc=%d", rc);

    err = s->init(s->ctx);
    m7v_check(&ctx, "retry init borrows host interpreter (not owned)",
              err == LV_OK && lvmps_bridge_python_interpreter_owned() == 0u &&
                  lvmps_bridge_python_sessions() == 1u && Py_IsInitialized() == 1,
              "err=%s owned=%u sessions=%u PyInit=%d", m7v_errname(err),
              lvmps_bridge_python_interpreter_owned(),
              lvmps_bridge_python_sessions(), Py_IsInitialized());
    err = lvmps_bridge_session_stats(s, &st);
    m7v_check(&ctx, "borrowed stats: ACTIVE, interpreter_owned=0, sessions=1",
              err == LV_OK && st.state == 1u && st.interpreter_owned == 0u &&
                  st.interpreter_sessions == 1u,
              "state=%u owned=%u isess=%u", st.state, st.interpreter_owned,
              st.interpreter_sessions);

    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, 77);
    (void)snprintf(entry, sizeof(entry), "call:m7v_py_calls:echo_gil");
    memset(out, 0, sizeof(out));
    err = m7v_invoke(s, &res, out, sizeof(out), entry, arg, b.len, 0u,
                     (uint32_t)LV_MODE_RESTRICTED, NULL);
    if (err == LV_OK && res.out.len == 9u && out[0] == (uint8_t)LV_VALUE_INT) {
        uint64_t u = 0u;
        unsigned i;
        for (i = 0u; i < 8u; ++i) {
            u |= ((uint64_t)out[1 + i]) << (8u * i);
        }
        got = (int64_t)u;
    }
    m7v_check(&ctx, "borrowed invoke works and Python ran with GIL held",
              err == LV_OK && got == 77,
              "err=%s got=%lld outlen=%zu", m7v_errname(err), (long long)got,
              res.out.len);
    m7v_check(&ctx, "borrowed invoke entered fixture", m7v_trace_count(g_trace, "py_call") == 1,
              "trace=%d", m7v_trace_count(g_trace, "py_call"));

    err = s->fini(s->ctx);
    m7v_check(&ctx, "borrowed fini leaves host interpreter alive and unowned",
              err == LV_OK && Py_IsInitialized() == 1 &&
                  lvmps_bridge_python_sessions() == 0u &&
                  lvmps_bridge_python_interpreter_owned() == 0u,
              "err=%s PyInit=%d sessions=%u owned=%u", m7v_errname(err),
              Py_IsInitialized(), lvmps_bridge_python_sessions(),
              lvmps_bridge_python_interpreter_owned());
    rc = PyRun_SimpleString("assert 1 + 1 == 2\n");
    m7v_check(&ctx, "host still executes Python after bridge fini", rc == 0, "rc=%d", rc);

    err = m7v_echo_int(s, 5, &got);
    m7v_check(&ctx, "finished borrowed session refuses invoke", err == LV_E_NOT_READY,
              "err=%s", m7v_errname(err));

    err = lvmps_bridge_python_session_close(s);
    m7v_check(&ctx, "close borrowed session OK", err == LV_OK, "err=%s", m7v_errname(err));

    rc = Py_FinalizeEx();
    m7v_check(&ctx, "host finalizes its own interpreter", rc == 0 && Py_IsInitialized() == 0,
              "rc=%d PyInit=%d", rc, Py_IsInitialized());

    (void)unlink(g_trace);
    (void)unlink(g_knob);
    return m7v_finish(&ctx);
}

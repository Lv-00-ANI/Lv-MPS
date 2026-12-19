/* M7V P01: own CPython interpreter lifecycle, multi-session, owner thread.
 *
 * Oracle O1 (D13 11/14; T5 MPS-13; P-013 D3/D6; bridge.h; M7 contract).
 * Observes documented M7 service surface + process-level Py_IsInitialized.
 * Note: only the *last* owning session finalizes the interpreter and only its
 * initializing thread may do so; earlier sessions detach without finalizing.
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

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_trace[256];
static char g_knob[256];

static lv_err session_stats(const lv_bridge_ops *ops, lv_bridge_stats *st)
{
    memset(st, 0, sizeof(*st));
    return lvmps_bridge_session_stats(ops, st);
}

typedef struct fini_job {
    lv_bridge_ops *ops;
    lv_err err;
} fini_job;

static void *fini_thread(void *arg)
{
    fini_job *j = (fini_job *)arg;

    j->err = j->ops->fini(j->ops->ctx);
    return NULL;
}

static lv_err run_fini_in_thread(lv_bridge_ops *ops, lv_err *out)
{
    pthread_t th;
    fini_job job;

    memset(&job, 0, sizeof(job));
    job.ops = ops;
    job.err = LV_OK;
    if (pthread_create(&th, NULL, fini_thread, &job) != 0) {
        return LV_E_INTERNAL;
    }
    (void)pthread_join(th, NULL);
    *out = job.err;
    return LV_OK;
}

int main(void)
{
    m7v_ctx ctx;
    lv_bridge_ops *s1 = NULL;
    lv_bridge_ops *s2 = NULL;
    lv_bridge_ops *s3 = NULL;
    lv_bridge_ops *s4 = NULL;
    lv_bridge_stats st;
    lv_err err;
    lv_err other = LV_OK;
    int64_t got = 0;
    const lv_bridge_ops *def;

    m7v_init(&ctx, "M7-P01", "real-abi");
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7v-p01-%ld.trace", (long)getpid());
    (void)snprintf(g_knob, sizeof(g_knob), "/var/tmp/m7v-p01-%ld.knob", (long)getpid());
    m7v_trace_reset(g_trace);
    m7v_knob_clear(g_knob);
    m7v_probe_env(g_trace, g_knob);

    m7v_check(&ctx, "pre: process CPython not initialized", Py_IsInitialized() == 0,
              "Py_IsInitialized=%d", Py_IsInitialized());
    m7v_check(&ctx, "pre: bridge reports not owned and zero sessions",
              lvmps_bridge_python_interpreter_owned() == 0u &&
                  lvmps_bridge_python_sessions() == 0u,
              "owned=%u sessions=%u", lvmps_bridge_python_interpreter_owned(),
              lvmps_bridge_python_sessions());

    err = lvmps_bridge_python_session_open(&s1);
    m7v_check(&ctx, "open s1", err == LV_OK && s1 != NULL, "err=%s", m7v_errname(err));
    err = lvmps_bridge_python_session_open(&s2);
    m7v_check(&ctx, "open s2", err == LV_OK && s2 != NULL, "err=%s", m7v_errname(err));
    if (s1 == NULL || s2 == NULL) {
        return 1;
    }
    err = session_stats(s1, &st);
    m7v_check(&ctx, "new session state NEW and interpreter not yet held",
              err == LV_OK && st.state == 0u && st.interpreter_owned == 0u &&
                  lvmps_bridge_python_sessions() == 0u,
              "state=%u owned=%u sessions=%u", st.state, st.interpreter_owned,
              lvmps_bridge_python_sessions());

    err = s1->init(s1->ctx);
    m7v_check(&ctx, "s1 init owns interpreter", err == LV_OK &&
                  lvmps_bridge_python_interpreter_owned() == 1u &&
                  lvmps_bridge_python_sessions() == 1u &&
                  Py_IsInitialized() == 1,
              "err=%s owned=%u sessions=%u PyInit=%d", m7v_errname(err),
              lvmps_bridge_python_interpreter_owned(),
              lvmps_bridge_python_sessions(), Py_IsInitialized());
    err = session_stats(s1, &st);
    m7v_check(&ctx, "s1 stats ACTIVE/owned/sessions=1",
              err == LV_OK && st.state == 1u && st.interpreter_owned == 1u &&
                  st.interpreter_sessions == 1u &&
                  st.language == (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON,
              "state=%u owned=%u isess=%u lang=%u", st.state, st.interpreter_owned,
              st.interpreter_sessions, st.language);
    err = m7v_echo_int(s1, 41, &got);
    m7v_check(&ctx, "s1 invoke", err == LV_OK && got == 41,
              "err=%s got=%lld", m7v_errname(err), (long long)got);
    m7v_check(&ctx, "s1 invoke actually entered Python",
              m7v_trace_count(g_trace, "py_call") == 1, "trace=%d",
              m7v_trace_count(g_trace, "py_call"));

    err = s2->init(s2->ctx);
    m7v_check(&ctx, "s2 init shares interpreter (sessions=2, not re-owned)",
              err == LV_OK && lvmps_bridge_python_interpreter_owned() == 1u &&
                  lvmps_bridge_python_sessions() == 2u,
              "err=%s owned=%u sessions=%u", m7v_errname(err),
              lvmps_bridge_python_interpreter_owned(),
              lvmps_bridge_python_sessions());
    err = m7v_echo_int(s2, 42, &got);
    m7v_check(&ctx, "s2 invoke on shared interpreter", err == LV_OK && got == 42,
              "err=%s got=%lld", m7v_errname(err), (long long)got);

    /* Non-last session detaches without finalizing the shared interpreter. */
    err = run_fini_in_thread(s1, &other);
    m7v_check(&ctx, "non-last session fini from other thread detaches without finalize",
              err == LV_OK && other == LV_OK &&
                  lvmps_bridge_python_sessions() == 1u &&
                  lvmps_bridge_python_interpreter_owned() == 1u &&
                  Py_IsInitialized() == 1,
              "other_err=%s sessions=%u owned=%u PyInit=%d", m7v_errname(other),
              lvmps_bridge_python_sessions(),
              lvmps_bridge_python_interpreter_owned(), Py_IsInitialized());
    err = session_stats(s1, &st);
    m7v_check(&ctx, "s1 FINISHED after detach; s1 invoke E_NOT_READY; s2 still works",
              err == LV_OK && st.state == 3u &&
                  m7v_echo_int(s1, 1, &got) == LV_E_NOT_READY &&
                  m7v_echo_int(s2, 43, &got) == LV_OK && got == 43,
              "state=%u got=%lld", st.state, (long long)got);
    err = lvmps_bridge_python_session_close(s1);
    m7v_check(&ctx, "close detached s1 OK", err == LV_OK, "err=%s", m7v_errname(err));

    /* Last owning session: only the initializing thread may finalize. */
    err = run_fini_in_thread(s2, &other);
    m7v_check(&ctx, "last session fini from non-owner thread -> E_OWNER_MISMATCH",
              err == LV_OK && other == LV_E_OWNER_MISMATCH,
              "other_err=%s (%u)", m7v_errname(other), (unsigned)other);
    err = session_stats(s2, &st);
    m7v_check(&ctx, "non-owner fini leaves s2 ACTIVE, sessions=1, interpreter owned",
              err == LV_OK && st.state == 1u && lvmps_bridge_python_sessions() == 1u &&
                  lvmps_bridge_python_interpreter_owned() == 1u &&
                  Py_IsInitialized() == 1,
              "state=%u sessions=%u owned=%u PyInit=%d", st.state,
              lvmps_bridge_python_sessions(),
              lvmps_bridge_python_interpreter_owned(), Py_IsInitialized());
    err = m7v_echo_int(s2, 44, &got);
    m7v_check(&ctx, "s2 still usable after refused non-owner fini",
              err == LV_OK && got == 44, "err=%s got=%lld", m7v_errname(err),
              (long long)got);

    err = lvmps_bridge_python_session_close(s2);
    m7v_check(&ctx, "close ACTIVE session -> E_NOT_READY", err == LV_E_NOT_READY,
              "err=%s", m7v_errname(err));

    err = s2->fini(s2->ctx);
    m7v_check(&ctx, "owner fini last session finalizes CPython",
              err == LV_OK && lvmps_bridge_python_sessions() == 0u &&
                  lvmps_bridge_python_interpreter_owned() == 0u &&
                  Py_IsInitialized() == 0,
              "err=%s sessions=%u owned=%u PyInit=%d", m7v_errname(err),
              lvmps_bridge_python_sessions(),
              lvmps_bridge_python_interpreter_owned(), Py_IsInitialized());
    err = m7v_echo_int(s2, 1, &got);
    m7v_check(&ctx, "FINISHED session refuses invoke E_NOT_READY",
              err == LV_E_NOT_READY, "err=%s", m7v_errname(err));
    err = s2->fini(s2->ctx);
    m7v_check(&ctx, "repeat fini on FINISHED is idempotent OK", err == LV_OK,
              "err=%s", m7v_errname(err));
    err = lvmps_bridge_python_session_close(s2);
    m7v_check(&ctx, "close FINISHED s2 OK", err == LV_OK, "err=%s", m7v_errname(err));

    /* A FINISHED session can be re-initialized: interpreter is rebuilt. */
    err = lvmps_bridge_python_session_open(&s3);
    if (err == LV_OK) {
        err = s3->init(s3->ctx);
    }
    m7v_check(&ctx, "open+init s3 after full finalize (interpreter rebuilt)",
              err == LV_OK && s3 != NULL &&
                  lvmps_bridge_python_interpreter_owned() == 1u &&
                  lvmps_bridge_python_sessions() == 1u && Py_IsInitialized() == 1,
              "err=%s owned=%u sessions=%u PyInit=%d", m7v_errname(err),
              lvmps_bridge_python_interpreter_owned(),
              lvmps_bridge_python_sessions(), Py_IsInitialized());
    if (s3 != NULL) {
        err = m7v_echo_int(s3, 46, &got);
        m7v_check(&ctx, "invoke on rebuilt interpreter", err == LV_OK && got == 46,
                  "err=%s got=%lld", m7v_errname(err), (long long)got);
        err = s3->fini(s3->ctx);
        m7v_check(&ctx, "fini rebuilt interpreter", err == LV_OK &&
                      lvmps_bridge_python_sessions() == 0u && Py_IsInitialized() == 0,
                  "err=%s sessions=%u PyInit=%d", m7v_errname(err),
                  lvmps_bridge_python_sessions(), Py_IsInitialized());
        err = lvmps_bridge_python_session_close(s3);
        m7v_check(&ctx, "close s3 OK", err == LV_OK, "err=%s", m7v_errname(err));
    }

    /* FINISHED -> init on the same session object also rebuilds. */
    err = lvmps_bridge_python_session_open(&s4);
    if (err == LV_OK) {
        err = s4->init(s4->ctx);
    }
    if (s4 != NULL && err == LV_OK) {
        err = s4->fini(s4->ctx);
    }
    {
        lv_err e2 = s4 != NULL ? s4->init(s4->ctx) : LV_E_INTERNAL;
        int64_t g2 = 0;
        lv_err e3 = e2 == LV_OK ? m7v_echo_int(s4, 47, &g2) : e2;
        lv_err e4 = e2 == LV_OK ? s4->fini(s4->ctx) : e2;
        m7v_check(&ctx, "FINISHED session re-init rebuilds and serves (47), then finalizes",
                  e2 == LV_OK && e3 == LV_OK && g2 == 47 && e4 == LV_OK &&
                      lvmps_bridge_python_sessions() == 0u &&
                      lvmps_bridge_python_interpreter_owned() == 0u &&
                      Py_IsInitialized() == 0,
                  "reinit=%s invoke=%s got=%lld fini=%s", m7v_errname(e2),
                  m7v_errname(e3), (long long)g2, m7v_errname(e4));
        if (s4 != NULL) {
            err = lvmps_bridge_python_session_close(s4);
            m7v_check(&ctx, "close s4 OK", err == LV_OK, "err=%s", m7v_errname(err));
        }
    }

    /* Static default entry: language/path identity, init/invoke/fini. */
    def = lvmps_bridge_v1();
    m7v_check(&ctx, "static default bridge: PYTHON/SLOW identity",
              def != NULL && def->api_version == LVMPS_BRIDGE_API_VERSION &&
                  def->language == (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON &&
                  def->path_class == (uint32_t)LV_BRIDGE_SLOW &&
                  def->bridge_id != NULL && def->bridge_id[0] != '\0' &&
                  def->bridge_id_hash ==
                      lvmps_fnv1a64(def->bridge_id, strlen(def->bridge_id)),
              "lang=%u path=%u id=%s", def != NULL ? def->language : 0u,
              def != NULL ? def->path_class : 0u,
              def != NULL && def->bridge_id != NULL ? def->bridge_id : "(null)");
    if (def != NULL) {
        err = def->init(def->ctx);
        m7v_check(&ctx, "static default init owns interpreter",
                  err == LV_OK && lvmps_bridge_python_interpreter_owned() == 1u &&
                      lvmps_bridge_python_sessions() == 1u,
                  "err=%s owned=%u sessions=%u", m7v_errname(err),
                  lvmps_bridge_python_interpreter_owned(),
                  lvmps_bridge_python_sessions());
        err = m7v_echo_int(def, 48, &got);
        m7v_check(&ctx, "static default invoke", err == LV_OK && got == 48,
                  "err=%s got=%lld", m7v_errname(err), (long long)got);
        err = def->fini(def->ctx);
        m7v_check(&ctx, "static default fini releases interpreter",
                  err == LV_OK && lvmps_bridge_python_sessions() == 0u &&
                      lvmps_bridge_python_interpreter_owned() == 0u &&
                      Py_IsInitialized() == 0,
                  "err=%s sessions=%u owned=%u PyInit=%d", m7v_errname(err),
                  lvmps_bridge_python_sessions(),
                  lvmps_bridge_python_interpreter_owned(), Py_IsInitialized());
    }

    (void)unlink(g_trace);
    (void)unlink(g_knob);
    return m7v_finish(&ctx);
}

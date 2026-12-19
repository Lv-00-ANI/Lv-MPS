/* M7V P08: init-fail fini, fini retry/unload, in-flight unload E_DRAINING,
 * session detach refusal (no silent discard), stale handles.
 *
 * Oracle O6 (D13 11; T5 MPS-13 failure/cleanup; lv_plugin_state semantics).
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/plugin.h>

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

static void knob_set(const char *k, const char *v)
{
    m7v_knob_set(g_knob, k, v);
}

static void knob_clear_all(void)
{
    m7v_knob_clear(g_knob);
}

static lv_bridge_python_plugin_spec biz_spec(void)
{
    lv_bridge_python_plugin_spec sp;
    static char path[512];

    memset(&sp, 0, sizeof(sp));
    (void)snprintf(path, sizeof(path), "%s/m7v_py_business.py", m7v_fixture_dir());
    sp.struct_size = (uint32_t)sizeof(sp);
    sp.path = path;
    sp.plugin_id = "m7v.py.business";
    sp.plugin_id_hash = 0u;
    sp.plugin_version = 1u;
    sp.timeout_ms = 1500u;
    sp.cell.realm = 0x5501u;
    sp.cell.instance = 0x5502u;
    sp.cell.generation = 1u;
    return sp;
}

static lv_err load_biz(lv_bridge_ops *ops, lv_bridge_python_plugin **p, lv_diag *diag)
{
    lv_bridge_python_plugin_spec sp = biz_spec();

    *p = NULL;
    return lvmps_bridge_python_plugin_load(ops, &sp, p, diag);
}

static int64_t out_int(const uint8_t *out, size_t len)
{
    uint64_t u = 0u;
    unsigned i;

    if (len != 9u || out[0] != (uint8_t)LV_VALUE_INT) {
        return INT64_MIN;
    }
    for (i = 0u; i < 8u; ++i) {
        u |= ((uint64_t)out[1 + i]) << (8u * i);
    }
    return (int64_t)u;
}

static lv_err call_delta(lv_bridge_python_plugin *p, int64_t delta, int64_t *got,
                         uint8_t *out, size_t cap, size_t *req,
                         lv_user_call_result *ures)
{
    lv_user_call call;
    m7v_buf b;
    uint8_t arg[16];

    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, delta);
    memset(&call, 0, sizeof(call));
    call.struct_size = (uint32_t)sizeof(call);
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.effect_kind = (uint32_t)LV_EFFECT_STATE;
    call.op.issuance_domain = 0x6001u;
    call.op.boot_generation = 0x6002u;
    call.op.sequence = 0x6003u;
    call.subject.realm = 0x5501u;
    call.subject.instance = 0x5509u;
    call.subject.generation = 1u;
    call.args.ptr = arg;
    call.args.len = b.len;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    memset(out, 0xAA, cap);
    call.out.buf = out;
    call.out.cap = cap;
    memset(ures, 0, sizeof(*ures));
    ures->struct_size = (uint32_t)sizeof(*ures);
    lv_err err = lvmps_bridge_python_plugin_call(p, &call, ures, NULL);
    if (req != NULL) {
        *req = call.out.len;
    }
    if (got != NULL) {
        *got = INT64_MIN;
        if (err == LV_OK) {
            *got = out_int(out, call.out.len);
        }
    }
    return err;
}

typedef struct call_job {
    lv_bridge_python_plugin *p;
    int64_t delta;
    lv_err err;
    int64_t got;
} call_job;

static void *call_thread(void *arg)
{
    call_job *j = (call_job *)arg;
    uint8_t out[32];
    size_t req = 0u;
    lv_user_call_result ures;

    j->err = call_delta(j->p, j->delta, &j->got, out, sizeof(out), &req, &ures);
    return NULL;
}

typedef struct raw_job {
    lv_bridge_ops *ops;
    lv_err err;
} raw_job;

static void *raw_sleep_thread(void *arg)
{
    raw_job *j = (raw_job *)arg;
    uint8_t args[16];
    uint8_t out[32];
    m7v_buf b;
    lv_bridge_result res;

    m7v_buf_init(&b, args, sizeof(args));
    m7v_put_int(&b, 250);
    j->err = m7v_invoke(j->ops, &res, out, sizeof(out),
                        "call:m7v_py_calls:sleep_echo", args, b.len, 0u,
                        (uint32_t)LV_MODE_RESTRICTED, NULL);
    return NULL;
}

int main(void)
{
    m7v_ctx ctx;
    lv_bridge_ops *ops = NULL;
    lv_bridge_stats st;
    lv_bridge_python_plugin_info info;
    lv_diag diag;
    lv_err err;

    m7v_init(&ctx, "M7-P08", "real-abi");
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7v-p08-%ld.trace", (long)getpid());
    (void)snprintf(g_knob, sizeof(g_knob), "/var/tmp/m7v-p08-%ld.knob", (long)getpid());
    m7v_trace_reset(g_trace);
    m7v_knob_clear(g_knob);
    m7v_probe_env(g_trace, g_knob);

    err = lvmps_bridge_python_session_open(&ops);
    if (err == LV_OK) {
        err = ops->init(ops->ctx);
    }
    m7v_check(&ctx, "session init", err == LV_OK && ops != NULL, "err=%s",
              m7v_errname(err));
    if (ops == NULL || err != LV_OK) {
        return 1;
    }

    /* ---- A: init failure still calls fini (partial-init cleanup) ---- */
    {
        lv_bridge_python_plugin *p = NULL;

        m7v_trace_reset(g_trace);
        knob_clear_all();
        knob_set("biz_init_fail", "raise");
        memset(&diag, 0, sizeof(diag));
        err = load_biz(ops, &p, &diag);
        m7v_check(&ctx, "init failure: load fails closed (E_UNJUDGED), no handle",
                  err == LV_E_UNJUDGED && p == NULL &&
                      diag.reason == LV_REASON_UNDECIDABLE,
                  "err=%s p=%p reason=%u detail=%s", m7v_errname(err), (void *)p,
                  (unsigned)diag.reason, diag.detail != NULL ? diag.detail : "");
        m7v_check(&ctx, "init failure: fini still invoked exactly once after init",
                  m7v_trace_count(g_trace, "biz_init") == 1 &&
                      m7v_trace_count(g_trace, "biz_fini") == 1 &&
                      m7v_trace_has_seq(g_trace, "biz_init", "biz_fini"),
                  "init=%d fini=%d", m7v_trace_count(g_trace, "biz_init"),
                  m7v_trace_count(g_trace, "biz_fini"));
        err = lvmps_bridge_session_stats(ops, &st);
        m7v_check(&ctx, "init failure leaves no active plugin/inflight/handle",
                  err == LV_OK && st.active_plugins == 0u && st.inflight == 0u &&
                      st.outstanding_handles == 0u,
                  "active=%u inflight=%u outstanding=%u", st.active_plugins,
                  st.inflight, st.outstanding_handles);
        knob_clear_all();
    }

    /* ---- B: fini failure keeps UNLOAD_FAILED, retry succeeds, stale ---- */
    {
        lv_bridge_python_plugin *p = NULL;
        uint8_t out[32];
        size_t req = 0u;
        lv_user_call_result ures;
        int64_t got = 0;

        knob_clear_all();
        memset(&diag, 0, sizeof(diag));
        err = load_biz(ops, &p, &diag);
        m7v_check(&ctx, "B: load plugin after failed-load cleanup", err == LV_OK && p != NULL,
                  "err=%s", m7v_errname(err));
        if (p == NULL) {
            return m7v_finish(&ctx);
        }
        m7v_trace_reset(g_trace);
        knob_set("biz_fini_fail", "raise");
        memset(&diag, 0, sizeof(diag));
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        m7v_check(&ctx, "B: fini failure -> unload fails E_UNJUDGED, failure not swallowed",
                  err == LV_E_UNJUDGED && diag.detail != NULL &&
                      m7v_trace_count(g_trace, "biz_fini") == 1,
                  "err=%s detail=%s fini_trace=%d", m7v_errname(err),
                  diag.detail != NULL ? diag.detail : "(null)",
                  m7v_trace_count(g_trace, "biz_fini"));
        err = lvmps_bridge_python_plugin_info(p, &info, &diag);
        m7v_check(&ctx, "B: state UNLOAD_FAILED(3), retryable",
                  err == LV_OK && info.state == (uint32_t)LV_PLUGIN_UNLOAD_FAILED &&
                      info.inflight == 0u,
                  "state=%u inflight=%u", info.state, info.inflight);
        {
            int calls_before = m7v_trace_count(g_trace, "biz_call");

            err = call_delta(p, 1, &got, out, sizeof(out), &req, &ures);
            m7v_check(&ctx, "B: call while UNLOAD_FAILED -> E_NOT_READY, Python not invoked",
                      err == LV_E_NOT_READY && ures.status == LV_E_NOT_READY &&
                          m7v_trace_count(g_trace, "biz_call") == calls_before,
                      "err=%s trace=%d before=%d", m7v_errname(err),
                      m7v_trace_count(g_trace, "biz_call"), calls_before);
        }
        knob_clear_all();
        memset(&diag, 0, sizeof(diag));
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        m7v_check(&ctx, "B: retry unload succeeds; fini invoked twice total",
                  err == LV_OK && m7v_trace_count(g_trace, "biz_fini") == 2,
                  "err=%s fini_trace=%d", m7v_errname(err),
                  m7v_trace_count(g_trace, "biz_fini"));
        err = lvmps_bridge_python_plugin_info(p, &info, &diag);
        m7v_check(&ctx, "B: state UNLOADED(4)",
                  err == LV_OK && info.state == (uint32_t)LV_PLUGIN_UNLOADED,
                  "state=%u", info.state);
        err = call_delta(p, 1, &got, out, sizeof(out), &req, &ures);
        m7v_check(&ctx, "B: old handle stale after unload -> E_STALE_HANDLE",
                  err == LV_E_STALE_HANDLE && ures.outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                  "err=%s outcome=%u", m7v_errname(err), ures.outcome);
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        m7v_check(&ctx, "B: repeat unload -> E_STALE_HANDLE",
                  err == LV_E_STALE_HANDLE, "err=%s", m7v_errname(err));
    }

    /* ---- C: in-flight unload -> E_DRAINING; call completes; then unload ---- */
    {
        lv_bridge_python_plugin *p = NULL;
        pthread_t th;
        call_job job;
        uint8_t out[32];
        size_t req = 0u;
        lv_user_call_result ures;

        knob_clear_all();
        memset(&diag, 0, sizeof(diag));
        err = load_biz(ops, &p, &diag);
        m7v_check(&ctx, "C: load plugin for in-flight unload", err == LV_OK && p != NULL,
                  "err=%s", m7v_errname(err));
        if (p == NULL) {
            return m7v_finish(&ctx);
        }
        knob_set("biz_call_sleep_ms", "250");
        m7v_trace_reset(g_trace);
        memset(&job, 0, sizeof(job));
        job.p = p;
        job.delta = 5;
        job.err = LV_E_INTERNAL;
        if (pthread_create(&th, NULL, call_thread, &job) == 0) {
            bool started = m7v_trace_wait(g_trace, "biz_call_start", 2000);

            m7v_check(&ctx, "C: in-flight call started", started, "biz_call_start=%d",
                      m7v_trace_count(g_trace, "biz_call_start"));
            memset(&diag, 0, sizeof(diag));
            err = lvmps_bridge_python_plugin_unload(p, &diag);
            m7v_check(&ctx, "C: unload while in-flight -> E_DRAINING/NOT_READY",
                      started && err == LV_E_DRAINING &&
                          diag.reason == LV_REASON_NOT_READY,
                      "err=%s reason=%u", m7v_errname(err), (unsigned)diag.reason);
            {
                lv_bridge_python_plugin_info i2;
                lv_err ie = lvmps_bridge_python_plugin_info(p, &i2, &diag);
                m7v_check(&ctx, "C: plugin still ACTIVE with inflight=1 (not half-unloaded)",
                          ie == LV_OK && i2.state == (uint32_t)LV_PLUGIN_ACTIVE &&
                              i2.inflight == 1u,
                          "state=%u inflight=%u", i2.state, i2.inflight);
            }
            (void)pthread_join(th, NULL);
            m7v_check(&ctx, "C: in-flight call completed OK with effect (got=5)",
                      job.err == LV_OK && job.got == 5,
                      "err=%s got=%lld", m7v_errname(job.err), (long long)job.got);
            m7v_check(&ctx, "C: sleep actually executed", m7v_trace_count(g_trace, "biz_call_slept") == 1,
                      "slept=%d", m7v_trace_count(g_trace, "biz_call_slept"));
            knob_clear_all();
            memset(&diag, 0, sizeof(diag));
            err = lvmps_bridge_python_plugin_unload(p, &diag);
            m7v_check(&ctx, "C: unload after in-flight completes OK",
                      err == LV_OK, "err=%s", m7v_errname(err));
            err = call_delta(p, 1, &job.got, out, sizeof(out), &req, &ures);
            m7v_check(&ctx, "C: handle stale after unload -> E_STALE_HANDLE",
                      err == LV_E_STALE_HANDLE, "err=%s", m7v_errname(err));
        } else {
            knob_clear_all();
            m7v_check(&ctx, "C: spawn in-flight thread", false, "pthread_create failed");
        }
    }

    /* ---- D: session detach refuses to drop active plugins/in-flight work ---- */
    {
        lv_bridge_python_plugin *p = NULL;
        pthread_t th;
        call_job job;
        uint8_t out[32];
        size_t req = 0u;
        lv_user_call_result ures;

        knob_clear_all();
        memset(&diag, 0, sizeof(diag));
        err = load_biz(ops, &p, &diag);
        m7v_check(&ctx, "D: load plugin for detach test", err == LV_OK && p != NULL,
                  "err=%s", m7v_errname(err));
        if (p == NULL) {
            return m7v_finish(&ctx);
        }
        err = lvmps_bridge_python_session_close(ops);
        m7v_check(&ctx, "D: close ACTIVE session -> E_NOT_READY",
                  err == LV_E_NOT_READY, "err=%s", m7v_errname(err));

        knob_set("biz_call_sleep_ms", "250");
        m7v_trace_reset(g_trace);
        memset(&job, 0, sizeof(job));
        job.p = p;
        job.delta = 1;
        job.err = LV_E_INTERNAL;
        if (pthread_create(&th, NULL, call_thread, &job) == 0) {
            bool started = m7v_trace_wait(g_trace, "biz_call_start", 2000);

            err = ops->fini(ops->ctx);
            m7v_check(&ctx, "D: session fini while plugin call in-flight -> E_NOT_READY (active plugin; no silent discard)",
                      started && err == LV_E_NOT_READY, "err=%s started=%d",
                      m7v_errname(err), started ? 1 : 0);
            (void)pthread_join(th, NULL);
            m7v_check(&ctx, "D: in-flight call completed OK during refused detach",
                      job.err == LV_OK && job.got == 1,
                      "err=%s got=%lld", m7v_errname(job.err), (long long)job.got);
            knob_clear_all();
            err = lvmps_bridge_session_stats(ops, &st);
            m7v_check(&ctx, "D: session still ACTIVE with plugin after refused fini",
                      err == LV_OK && st.state == 1u && st.active_plugins == 1u &&
                          lvmps_bridge_python_sessions() == 1u,
                      "state=%u active=%u sessions=%u", st.state, st.active_plugins,
                      lvmps_bridge_python_sessions());
            err = call_delta(p, 2, &job.got, out, sizeof(out), &req, &ures);
            m7v_check(&ctx, "D: plugin still usable after refused detach (counter 1+2=3)",
                      err == LV_OK && job.got == 3, "err=%s got=%lld",
                      m7v_errname(err), (long long)job.got);
            /* Raw bridge invoke in-flight: session fini must fail with E_DRAINING. */
            {
                raw_job rj;
                pthread_t th2;

                m7v_trace_reset(g_trace);
                memset(&rj, 0, sizeof(rj));
                rj.ops = ops;
                rj.err = LV_E_INTERNAL;
                if (pthread_create(&th2, NULL, raw_sleep_thread, &rj) == 0) {
                    bool rstarted = m7v_trace_wait(g_trace, "sleep_enter", 2000);
                    err = ops->fini(ops->ctx);
                    m7v_check(&ctx, "D: session fini while raw invoke in-flight -> E_DRAINING",
                              rstarted && err == LV_E_DRAINING,
                              "err=%s rstarted=%d", m7v_errname(err), rstarted ? 1 : 0);
                    (void)pthread_join(th2, NULL);
                    m7v_check(&ctx, "D: raw in-flight call completed OK during refused detach",
                              rj.err == LV_OK, "err=%s", m7v_errname(rj.err));
                } else {
                    m7v_check(&ctx, "D: spawn raw in-flight thread", false, "pthread_create failed");
                }
            }
            err = ops->fini(ops->ctx);
            m7v_check(&ctx, "D: fini with active plugin -> E_NOT_READY (no silent discard)",
                      err == LV_E_NOT_READY, "err=%s", m7v_errname(err));
            memset(&diag, 0, sizeof(diag));
            err = lvmps_bridge_python_plugin_unload(p, &diag);
            m7v_check(&ctx, "D: unload active plugin", err == LV_OK, "err=%s",
                      m7v_errname(err));
            err = call_delta(p, 1, &job.got, out, sizeof(out), &req, &ures);
            m7v_check(&ctx, "D: stale plugin handle after unload (before session fini)",
                      err == LV_E_STALE_HANDLE, "err=%s", m7v_errname(err));
            err = ops->fini(ops->ctx);
            m7v_check(&ctx, "D: fini after unload succeeds; sessions zero",
                      err == LV_OK && lvmps_bridge_python_sessions() == 0u,
                      "err=%s sessions=%u", m7v_errname(err),
                      lvmps_bridge_python_sessions());
            err = lvmps_bridge_python_session_close(ops);
            m7v_check(&ctx, "D: close FINISHED session OK", err == LV_OK, "err=%s",
                      m7v_errname(err));
        } else {
            knob_clear_all();
            m7v_check(&ctx, "D: spawn in-flight thread", false, "pthread_create failed");
        }
    }

    (void)unlink(g_trace);
    (void)unlink(g_knob);
    return m7v_finish(&ctx);
}

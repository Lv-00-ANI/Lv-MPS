/* M7V P03: GIL, reference counts, exceptions, timeouts, cleanup.
 *
 * Oracle O2 (D13 11; T5 MPS-13 gil_states/neg_py_exception_halfstate; M7
 * contract failure semantics). Uses probe-owned fixture + real CPython.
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
#include <time.h>
#include <unistd.h>

static char g_trace[256];
static char g_knob[256];

static lv_err call_fn(lv_bridge_ops *ops, const char *fn, const uint8_t *args,
                      size_t n, uint32_t timeout_ms, lv_bridge_result *res,
                      uint8_t *out, size_t cap)
{
    char entry[512];

    (void)snprintf(entry, sizeof(entry), "call:m7v_py_calls:%s", fn);
    memset(out, 0xAA, cap);
    return m7v_invoke(ops, res, out, cap, entry, args, n, timeout_ms,
                      (uint32_t)LV_MODE_RESTRICTED, NULL);
}

static bool canary_ok(const uint8_t *out, size_t n)
{
    for (size_t i = 0u; i < n; ++i) {
        if (out[i] != 0xAAu) {
            return false;
        }
    }
    return true;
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

typedef struct sleep_job {
    lv_bridge_ops *ops;
    lv_err err;
    int64_t got;
} sleep_job;

static void *sleep_thread(void *arg)
{
    sleep_job *j = (sleep_job *)arg;
    uint8_t args[16];
    uint8_t out[32];
    m7v_buf b;
    lv_bridge_result res;

    m7v_buf_init(&b, args, sizeof(args));
    m7v_put_int(&b, 250);
    j->err = call_fn(j->ops, "sleep_echo", args, b.len, 0u, &res, out,
                     sizeof(out));
    j->got = j->err == LV_OK ? out_int(out, res.out.len) : 0;
    return NULL;
}

static uint64_t now_ns(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

int main(void)
{
    m7v_ctx ctx;
    lv_bridge_ops *ops = NULL;
    lv_bridge_stats st;
    lv_err err;
    lv_bridge_result res;
    uint8_t arg[2048];
    uint8_t out[4096];
    m7v_buf b;
    int before_refs = 0, after_refs = 0;
    int gc_before = 0, gc_after = 0;
    sleep_job job;
    pthread_t th;
    uint64_t t0, t1, dt_ms;

    m7v_init(&ctx, "M7-P03", "real-abi");
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7v-p03-%ld.trace", (long)getpid());
    (void)snprintf(g_knob, sizeof(g_knob), "/var/tmp/m7v-p03-%ld.knob", (long)getpid());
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

    /* GIL is not held by the caller before/after bridge calls, and is held
     * inside Python. */
    m7v_check(&ctx, "caller holds no GIL before invoke", PyGILState_Check() == 0,
              "PyGILState_Check=%d", PyGILState_Check());
    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, 5);
    err = call_fn(ops, "echo_gil", arg, b.len, 0u, &res, out, sizeof(out));
    m7v_check(&ctx, "echo_gil OK (Python saw GIL held)", err == LV_OK &&
                  out_int(out, res.out.len) == 5,
              "err=%s got=%lld", m7v_errname(err), (long long)out_int(out, res.out.len));
    m7v_check(&ctx, "caller holds no GIL after invoke", PyGILState_Check() == 0,
              "PyGILState_Check=%d", PyGILState_Check());

    /* Python sleep releases the GIL: another thread enters Python quickly. */
    memset(&job, 0, sizeof(job));
    job.ops = ops;
    job.err = LV_E_INTERNAL;
    m7v_trace_reset(g_trace);
    if (pthread_create(&th, NULL, sleep_thread, &job) == 0) {
        bool started = m7v_trace_wait(g_trace, "sleep_enter", 2000);
        m7v_buf_init(&b, arg, sizeof(arg));
        m7v_put_int(&b, 9);
        t0 = now_ns();
        err = call_fn(ops, "echo", arg, b.len, 0u, &res, out, sizeof(out));
        t1 = now_ns();
        dt_ms = (t1 - t0) / UINT64_C(1000000);
        (void)pthread_join(th, NULL);
        m7v_check(&ctx, "sleeping Python call started", started, "sleep_enter=%d",
                  m7v_trace_count(g_trace, "sleep_enter"));
        m7v_check(&ctx, "second thread enters Python during time.sleep (GIL released)",
                  err == LV_OK && dt_ms < 180u,
                  "err=%s echo_dt_ms=%llu (sleep=250ms)", m7v_errname(err),
                  (unsigned long long)dt_ms);
        m7v_check(&ctx, "sleeping worker call completed OK",
                  job.err == LV_OK && job.got == 1,
                  "err=%s got=%lld", m7v_errname(job.err), (long long)job.got);
        m7v_check(&ctx, "sleep completed after", m7v_trace_count(g_trace, "sleep_exit") == 1,
                  "sleep_exit=%d", m7v_trace_count(g_trace, "sleep_exit"));
    } else {
        m7v_check(&ctx, "spawn sleep thread", false, "pthread_create failed");
    }

    /* Reference-count / object-growth checks across normal, container,
     * exception and BaseException calls. */
    err = call_fn(ops, "ref_sentinel", NULL, 0u, 0u, &res, out, sizeof(out));
    before_refs = err == LV_OK ? (int)out_int(out, res.out.len) : -1;
    err = call_fn(ops, "gc_objects", NULL, 0u, 0u, &res, out, sizeof(out));
    gc_before = err == LV_OK ? (int)out_int(out, res.out.len) : -1;
    m7v_check(&ctx, "ref/gc baseline readable", before_refs > 0 && gc_before > 0,
              "refs=%d gc=%d", before_refs, gc_before);

    for (int i = 0; i < 60; ++i) {
        /* mixed values echoed 60 times */
        m7v_buf_init(&b, arg, sizeof(arg));
        if (i % 6 == 0) {
            uint8_t raw[5] = {0u, 1u, 0xFFu, 0u, 2u};
            m7v_put_bytes(&b, raw, sizeof(raw));
        } else if (i % 6 == 1) {
            m7v_put_string(&b, "m7v-utf8-\xE4\xB8\xAD");
        } else if (i % 6 == 2) {
            m7v_put_int(&b, -1234567890123LL);
        } else if (i % 6 == 3) {
            m7v_put_u8(&b, (uint32_t)LV_VALUE_LIST);
            m7v_put_u32(&b, 3u);
            m7v_put_none(&b);
            m7v_put_bool(&b, true);
            m7v_put_int(&b, 7);
        } else if (i % 6 == 4) {
            m7v_put_u8(&b, (uint32_t)LV_VALUE_MAP);
            m7v_put_u32(&b, 2u);
            m7v_put_string(&b, "a");
            m7v_put_int(&b, 1);
            m7v_put_string(&b, "b");
            m7v_put_bool(&b, false);
        } else {
            m7v_put_none(&b);
        }
        err = call_fn(ops, "echo", arg, b.len, 0u, &res, out, sizeof(out));
        if (err != LV_OK || res.out.len != b.len || memcmp(out, arg, b.len) != 0) {
            m7v_check(&ctx, "echo loop value roundtrip", false,
                      "i=%d err=%s len=%zu/%zu", i, m7v_errname(err), res.out.len, b.len);
            break;
        }
        if (i == 59) {
            m7v_check(&ctx, "60 mixed-value echo calls roundtrip", true, "len<=2048");
        }
    }
    for (int i = 0; i < 20; ++i) {
        m7v_buf_init(&b, arg, sizeof(arg));
        m7v_put_int(&b, 50);
        err = call_fn(ops, "leak_noise", arg, b.len, 0u, &res, out, sizeof(out));
        if (err != LV_OK) {
            break;
        }
    }
    m7v_check(&ctx, "20 leak_noise calls OK", err == LV_OK, "err=%s", m7v_errname(err));
    for (int i = 0; i < 20; ++i) {
        err = call_fn(ops, "raise_value", NULL, 0u, 0u, &res, out, sizeof(out));
        if (err != LV_E_UNJUDGED || !canary_ok(out, sizeof(out)) || res.out.len != 0u) {
            m7v_check(&ctx, "exception loop stays fail-closed/zero-output", false,
                      "i=%d err=%s len=%zu", i, m7v_errname(err), res.out.len);
            break;
        }
        if (i == 19) {
            m7v_check(&ctx, "20 Python exceptions stay E_UNJUDGED and zero-output", true,
                      "err=E_UNJUDGED");
        }
    }
    for (int i = 0; i < 8; ++i) {
        err = call_fn(ops, "raise_keyboard", NULL, 0u, 0u, &res, out, sizeof(out));
        if (err != LV_E_UNJUDGED || !canary_ok(out, sizeof(out))) {
            m7v_check(&ctx, "KeyboardInterrupt loop fail-closed", false, "i=%d err=%s",
                      i, m7v_errname(err));
            break;
        }
        if (i == 7) {
            m7v_check(&ctx, "8 KeyboardInterrupt calls stay E_UNJUDGED/zero-output", true,
                      "err=E_UNJUDGED");
        }
    }
    err = call_fn(ops, "ref_sentinel", NULL, 0u, 0u, &res, out, sizeof(out));
    after_refs = err == LV_OK ? (int)out_int(out, res.out.len) : -1;
    err = call_fn(ops, "gc_objects", NULL, 0u, 0u, &res, out, sizeof(out));
    gc_after = err == LV_OK ? (int)out_int(out, res.out.len) : -1;
    m7v_check(&ctx, "sentinel refcount stable across calls/exceptions",
              after_refs == before_refs, "before=%d after=%d", before_refs, after_refs);
    m7v_check(&ctx, "GC object growth bounded (<= baseline+64)",
              gc_after > 0 && gc_after <= gc_before + 64,
              "before=%d after=%d delta=%d", gc_before, gc_after, gc_after - gc_before);

    /* Exception mapping details: ValueError / KeyboardInterrupt / SystemExit */
    {
        static const char *fns[3] = {"raise_value", "raise_keyboard", "raise_system"};
        static const char *types[3] = {"ValueError", "KeyboardInterrupt", "SystemExit"};
        for (int i = 0; i < 3; ++i) {
            err = call_fn(ops, fns[i], NULL, 0u, 0u, &res, out, sizeof(out));
            m7v_check(&ctx, fns[i],
                      err == LV_E_UNJUDGED && res.status == LV_E_UNJUDGED &&
                          res.reason == LV_REASON_UNDECIDABLE &&
                          (res.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
                          (res.diag.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
                          res.out.len == 0u && canary_ok(out, sizeof(out)) &&
                          res.diag.detail != NULL &&
                          strstr(res.diag.detail, types[i]) != NULL,
                      "err=%s reason=%u flags=0x%x dflags=0x%x len=%zu detail=%s",
                      m7v_errname(err), (unsigned)res.reason, res.flags,
                      res.diag.flags, res.out.len,
                      res.diag.detail != NULL ? res.diag.detail : "(null)");
        }
    }

    /* Missing / malformed entries: not executed, not EFFECT_UNKNOWN. */
    m7v_trace_reset(g_trace);
    {
        char entry[512];

        (void)snprintf(entry, sizeof(entry), "call:m7v_py_calls:does_not_exist");
        memset(out, 0xAA, sizeof(out));
        err = m7v_invoke(ops, &res, out, sizeof(out), entry, NULL, 0u, 0u,
                         (uint32_t)LV_MODE_RESTRICTED, NULL);
        m7v_check(&ctx, "missing attribute -> E_NOT_READY/NOT_READY, not EFFECT_UNKNOWN",
                  err == LV_E_NOT_READY && res.reason == LV_REASON_NOT_READY &&
                      (res.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) == 0u &&
                      res.out.len == 0u && canary_ok(out, sizeof(out)),
                  "err=%s reason=%u flags=0x%x len=%zu", m7v_errname(err),
                  (unsigned)res.reason, res.flags, res.out.len);
        err = m7v_invoke(ops, &res, out, sizeof(out),
                         "call:no_such_m7v_module_xyz:fn", NULL, 0u, 0u,
                         (uint32_t)LV_MODE_RESTRICTED, NULL);
        m7v_check(&ctx, "missing module -> E_NOT_READY/NOT_READY, not EFFECT_UNKNOWN",
                  err == LV_E_NOT_READY && res.reason == LV_REASON_NOT_READY &&
                      (res.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) == 0u &&
                      res.out.len == 0u,
                  "err=%s reason=%u flags=0x%x", m7v_errname(err),
                  (unsigned)res.reason, res.flags);
        (void)snprintf(entry, sizeof(entry), "call:m7v_py_calls:_SENTINEL");
        err = m7v_invoke(ops, &res, out, sizeof(out), entry, NULL, 0u, 0u,
                         (uint32_t)LV_MODE_RESTRICTED, NULL);
        m7v_check(&ctx, "non-callable entry -> E_TYPE_MISMATCH",
                  err == LV_E_TYPE_MISMATCH && res.reason == LV_REASON_TYPE_MISMATCH &&
                      res.out.len == 0u && canary_ok(out, sizeof(out)),
                  "err=%s reason=%u len=%zu", m7v_errname(err),
                  (unsigned)res.reason, res.out.len);
        err = m7v_invoke(ops, &res, out, sizeof(out), "not-a-call-entry", NULL,
                         0u, 0u, (uint32_t)LV_MODE_RESTRICTED, NULL);
        m7v_check(&ctx, "entry without call: prefix -> E_TYPE_MISMATCH",
                  err == LV_E_TYPE_MISMATCH, "err=%s", m7v_errname(err));
        m7v_check(&ctx, "missing/malformed entries never entered Python (trace=0)",
                  m7v_trace_len(g_trace) == 0, "trace_len=%d",
                  m7v_trace_len(g_trace));
    }

    /* Malformed Python result: executed, but encoding fails closed with
     * EFFECT_UNKNOWN and zero output. */
    err = call_fn(ops, "malformed_result", NULL, 0u, 0u, &res, out, sizeof(out));
    m7v_check(&ctx, "non-bridge Python result -> E_TYPE_MISMATCH + EFFECT_UNKNOWN, zero output",
              err == LV_E_TYPE_MISMATCH &&
                  (res.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
                  res.out.len == 0u && canary_ok(out, sizeof(out)),
              "err=%s flags=0x%x len=%zu detail=%s", m7v_errname(err), res.flags,
              res.out.len, res.diag.detail != NULL ? res.diag.detail : "(null)");

    /* Timeout: bounded by trace deadline check; fail closed with TIME_NS and
     * EFFECT_UNKNOWN; subsequent calls work (trace restored). */
    m7v_trace_reset(g_trace);
    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, 300);
    err = call_fn(ops, "sleep_echo", arg, b.len, 60u, &res, out, sizeof(out));
    m7v_check(&ctx, "timeout -> E_UNJUDGED/BUDGET_EXHAUSTED/TIME_NS/EFFECT_UNKNOWN",
              err == LV_E_UNJUDGED && res.reason == LV_REASON_BUDGET_EXHAUSTED &&
                  res.diag.budget_kind == (uint32_t)LV_BUDGET_TIME_NS &&
                  (res.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
                  res.out.len == 0u && canary_ok(out, sizeof(out)),
              "err=%s reason=%u budget_kind=%u flags=0x%x", m7v_errname(err),
              (unsigned)res.reason, res.diag.budget_kind, res.flags);
    m7v_check(&ctx, "timeout call did enter Python (sleep_enter traced)",
              m7v_trace_count(g_trace, "sleep_enter") == 1, "sleep_enter=%d",
              m7v_trace_count(g_trace, "sleep_enter"));
    m7v_trace_reset(g_trace);
    {
        int64_t got = 0;
        err = m7v_echo_int(ops, 6, &got);
        m7v_check(&ctx, "invoke works after timeout (trace hook restored)",
                  err == LV_OK && got == 6, "err=%s got=%lld", m7v_errname(err),
                  (long long)got);
    }

    err = lvmps_bridge_session_stats(ops, &st);
    m7v_check(&ctx, "cleanup: inflight/outstanding/active_plugins zero",
              err == LV_OK && st.inflight == 0u && st.outstanding_handles == 0u &&
                  st.active_plugins == 0u,
              "inflight=%u outstanding=%u active_plugins=%u", st.inflight,
              st.outstanding_handles, st.active_plugins);
    m7v_check(&ctx, "stats: exceptions/timeouts/budget/failures recorded",
              st.exceptions >= 30u && st.timeouts >= 1u && st.budget_exceeded >= 1u &&
                  st.failures >= 30u,
              "exceptions=%llu timeouts=%llu budget=%llu failures=%llu",
              (unsigned long long)st.exceptions, (unsigned long long)st.timeouts,
              (unsigned long long)st.budget_exceeded, (unsigned long long)st.failures);

    err = ops->fini(ops->ctx);
    m7v_check(&ctx, "session fini OK", err == LV_OK, "err=%s", m7v_errname(err));
    (void)lvmps_bridge_python_session_close(ops);
    (void)unlink(g_trace);
    (void)unlink(g_knob);
    return m7v_finish(&ctx);
}

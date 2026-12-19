/* M7 unit: interpreter ownership, GIL release, multi-session sharing,
 * owner-thread finalize and detach blocking while a call/handle is in flight.
 *
 * The borrowed-interpreter case deliberately initializes CPython in the test
 * (host fixture) before the bridge: the bridge must then borrow, never
 * finalize the host interpreter, and must not call Py_Initialize a second
 * time. The only Py_Initialize/Py_FinalizeEx calls in src/v111 bridge code
 * are guarded by the single bridge runtime (checked statically by independent
 * probes and by the owned/borrowed behavior here).
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>

#include "internal/bridge/bridge_service.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_checks = 0;
static int g_fail = 0;

#define CHECK(cond, ...) \
    do { \
        g_checks += 1; \
        if (!(cond)) { \
            g_fail += 1; \
            (void)fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            (void)fprintf(stderr, __VA_ARGS__); \
            (void)fprintf(stderr, "\n"); \
        } \
    } while (0)

static const char *example_dir(void)
{
    const char *d = getenv("LVMPS_M7_EXAMPLE_DIR");
    if (d != NULL && d[0] != '\0') {
        return d;
    }
    return "examples/v111/python";
}

static lv_err echo_int(const lv_bridge_ops *ops, int64_t in, int64_t *out_v)
{
    uint8_t arg[16];
    uint8_t out[32];
    lv_bytes_out enc;
    lv_bridge_call call;
    lv_bridge_result res;
    lv_err err;

    memset(&enc, 0, sizeof(enc));
    enc.buf = arg;
    enc.cap = sizeof(arg);
    err = lvmps_bridge_value_encode_int(in, &enc);
    if (err != LV_OK) {
        return err;
    }
    memset(&call, 0, sizeof(call));
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.caller.realm = 1u;
    call.caller.instance = 2u;
    call.caller.generation = 1u;
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.codec_version = LVMPS_CODEC_VERSION;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = "call:py_calls:echo";
    call.args.ptr = arg;
    call.args.len = enc.len;
    memset(&res, 0, sizeof(res));
    res.out.buf = out;
    res.out.cap = sizeof(out);
    err = ops->invoke(ops->ctx, &call, &res);
    if (err == LV_OK) {
        err = lvmps_bridge_value_decode_int((lv_bytes_in){out, res.out.len},
                                            out_v);
    }
    return err;
}

static void test_borrowed_interpreter(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_err err;
    int64_t v = 0;

    CHECK(Py_IsInitialized() == 0, "host interpreter not yet initialized");
    Py_InitializeEx(0);
    CHECK(Py_IsInitialized() == 1, "host initialized interpreter");
    PyEval_SaveThread();
    CHECK(PyGILState_Check() == 0, "host released GIL");

    err = ops->init(ops->ctx);
    CHECK(err == LV_OK, "bridge borrows host interpreter (err=%u)", err);
    CHECK(lvmps_bridge_python_interpreter_owned() == 0u,
          "bridge does not own borrowed interpreter");
    CHECK(lvmps_bridge_python_sessions() == 1u, "one borrowed session");
    err = echo_int(ops, 41, &v);
    CHECK(err == LV_OK && v == 41, "invoke on borrowed interpreter (err=%u v=%lld)",
          err, (long long)v);
    CHECK(PyGILState_Check() == 0, "GIL released after borrowed invoke");

    err = ops->fini(ops->ctx);
    CHECK(err == LV_OK, "bridge detaches borrowed interpreter (err=%u)", err);
    CHECK(Py_IsInitialized() == 1, "host interpreter NOT finalized by bridge");
    CHECK(lvmps_bridge_python_interpreter_owned() == 0u,
          "ownership remains host-owned");
    CHECK(lvmps_bridge_python_sessions() == 0u, "borrowed session count 0");
    {
        PyGILState_STATE gs = PyGILState_Ensure();
        int rc = Py_FinalizeEx();
        (void)gs;
        CHECK(rc == 0, "host finalizes its interpreter");
    }
    CHECK(Py_IsInitialized() == 0, "host interpreter finalized");
}

static void test_multi_session_sharing(void)
{
    lv_bridge_ops *s1 = NULL;
    lv_bridge_ops *s2 = NULL;
    lv_err err;
    int64_t v = 0;

    err = lvmps_bridge_python_session_open(&s1);
    CHECK(err == LV_OK && s1 != NULL, "open session 1 (err=%u)", err);
    err = lvmps_bridge_python_session_open(&s2);
    CHECK(err == LV_OK && s2 != NULL, "open session 2 (err=%u)", err);
    if (s1 == NULL || s2 == NULL) {
        return;
    }
    err = s1->init(s1->ctx);
    CHECK(err == LV_OK && Py_IsInitialized() == 1 &&
              lvmps_bridge_python_interpreter_owned() == 1u &&
              lvmps_bridge_python_sessions() == 1u,
          "first session initializes/owns interpreter (err=%u owns=%u sessions=%u)",
          err, lvmps_bridge_python_interpreter_owned(),
          lvmps_bridge_python_sessions());
    err = s2->init(s2->ctx);
    CHECK(err == LV_OK && lvmps_bridge_python_sessions() == 2u,
          "second session shares interpreter (err=%u sessions=%u)", err,
          lvmps_bridge_python_sessions());
    err = echo_int(s1, 1, &v);
    CHECK(err == LV_OK && v == 1, "session 1 invoke");
    err = echo_int(s2, 2, &v);
    CHECK(err == LV_OK && v == 2, "session 2 invoke");
    err = s1->fini(s1->ctx);
    CHECK(err == LV_OK && Py_IsInitialized() == 1 &&
              lvmps_bridge_python_sessions() == 1u,
          "closing first session keeps shared interpreter alive (err=%u sessions=%u)",
          err, lvmps_bridge_python_sessions());
    err = echo_int(s2, 3, &v);
    CHECK(err == LV_OK && v == 3, "session 2 still works after session 1 closes");
    err = echo_int(s1, 4, &v);
    CHECK(err == LV_E_NOT_READY, "closed session rejects invoke (err=%u)", err);
    err = s2->fini(s2->ctx);
    CHECK(err == LV_OK && Py_IsInitialized() == 0 &&
              lvmps_bridge_python_sessions() == 0u,
          "last session finalizes interpreter (err=%u sessions=%u)", err,
          lvmps_bridge_python_sessions());
    (void)lvmps_bridge_python_session_close(s1);
    (void)lvmps_bridge_python_session_close(s2);
}

typedef struct owner_arg {
    lv_bridge_ops *ops;
    lv_err init_err;
    lv_err fini_err;
    int started;
} owner_arg;

static void *owner_thread_init(void *arg)
{
    owner_arg *a = (owner_arg *)arg;
    a->init_err = a->ops->init(a->ops->ctx);
    a->started = 1;
    return NULL;
}

static void *owner_thread_fini(void *arg)
{
    owner_arg *a = (owner_arg *)arg;
    a->fini_err = a->ops->fini(a->ops->ctx);
    return NULL;
}

static void test_owner_thread(void)
{
    lv_bridge_ops *s = NULL;
    owner_arg oa;
    pthread_t th;
    lv_err err;
    int64_t v = 0;

    memset(&oa, 0, sizeof(oa));
    err = lvmps_bridge_python_session_open(&s);
    CHECK(err == LV_OK && s != NULL, "open owner session (err=%u)", err);
    if (s == NULL) {
        return;
    }
    oa.ops = s;
    oa.init_err = LV_E_INTERNAL;
    oa.fini_err = LV_E_INTERNAL;
    CHECK(pthread_create(&th, NULL, owner_thread_init, &oa) == 0,
          "owner thread init started");
    (void)pthread_join(th, NULL);
    CHECK(oa.init_err == LV_OK && oa.started == 1 &&
              lvmps_bridge_python_interpreter_owned() == 1u,
          "thread initialized owned interpreter (err=%u)", oa.init_err);
    CHECK(Py_IsInitialized() == 1, "interpreter initialized");

    /* main thread cannot finalize another thread's owned interpreter */
    err = s->fini(s->ctx);
    CHECK(err == LV_E_OWNER_MISMATCH,
          "non-owner finalize rejected with E_OWNER_MISMATCH (err=%u)", err);
    CHECK(Py_IsInitialized() == 1, "interpreter still alive after rejected finalize");
    err = echo_int(s, 9, &v);
    CHECK(err == LV_OK && v == 9, "session remains usable after rejected finalize");

    oa.fini_err = LV_E_INTERNAL;
    CHECK(pthread_create(&th, NULL, owner_thread_fini, &oa) == 0,
          "owner thread fini started");
    (void)pthread_join(th, NULL);
    CHECK(oa.fini_err == LV_OK && Py_IsInitialized() == 0,
          "owner thread finalized interpreter (err=%u)", oa.fini_err);
    (void)lvmps_bridge_python_session_close(s);
}

typedef struct hold_arg {
    lv_bridge_ops *ops;
    lv_err err;
    int started;
} hold_arg;

static void *hold_worker(void *arg)
{
    hold_arg *a = (hold_arg *)arg;
    uint8_t argb[64];
    uint8_t out[64];
    size_t off = 0u;
    lv_bridge_call call;
    lv_bridge_result res;
    lv_handle h;

    memset(&h, 0, sizeof(h));
    h.issuance_domain = UINT64_C(0x2122232425262728);
    h.boot_generation = lvmps_boot_generation();
    h.pool_epoch = 3u;
    h.resource_id = 4u;
    h.generation = 1u;
    h.type = 0x3001u;
    h.mode = (uint32_t)LV_MODE_RESTRICTED;
    h.flags = 0u;
    argb[off++] = (uint8_t)LV_VALUE_HANDLE;
    {
        const uint64_t u64s[4] = {h.issuance_domain, h.boot_generation,
                                  h.pool_epoch, h.resource_id};
        const uint32_t u32s[4] = {h.generation, h.type, h.mode, h.flags};
        unsigned i;
        unsigned j;
        for (i = 0u; i < 4u; ++i) {
            for (j = 0u; j < 8u; ++j) {
                argb[off++] = (uint8_t)((u64s[i] >> (8u * j)) & 0xFFu);
            }
        }
        for (i = 0u; i < 4u; ++i) {
            for (j = 0u; j < 4u; ++j) {
                argb[off++] = (uint8_t)((u32s[i] >> (8u * j)) & 0xFFu);
            }
        }
    }
    memset(&call, 0, sizeof(call));
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.caller.realm = 1u;
    call.caller.instance = 2u;
    call.caller.generation = 1u;
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.codec_version = LVMPS_CODEC_VERSION;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = "call:py_calls:hold_handle";
    call.args.ptr = argb;
    call.args.len = off;
    memset(&res, 0, sizeof(res));
    res.out.buf = out;
    res.out.cap = sizeof(out);
    a->started = 1;
    a->err = a->ops->invoke(a->ops->ctx, &call, &res);
    return NULL;
}

static void test_detach_blocked_inflight(void)
{
    lv_bridge_ops *s = NULL;
    hold_arg ha;
    pthread_t th;
    lv_err err;
    lv_bridge_stats stats;
    struct timespec ts;

    memset(&ha, 0, sizeof(ha));
    err = lvmps_bridge_python_session_open(&s);
    CHECK(err == LV_OK && s != NULL, "open session for detach test (err=%u)", err);
    if (s == NULL) {
        return;
    }
    ha.ops = s;
    ha.err = LV_E_INTERNAL;
    err = s->init(s->ctx);
    CHECK(err == LV_OK, "init detach session (err=%u)", err);
    CHECK(pthread_create(&th, NULL, hold_worker, &ha) == 0,
          "hold worker started");
    ts.tv_sec = 0;
    ts.tv_nsec = 80000000L;
    (void)nanosleep(&ts, NULL);
    err = s->fini(s->ctx);
    CHECK(err == LV_E_DRAINING,
          "detach blocked while call in flight -> E_DRAINING (err=%u)", err);
    memset(&stats, 0, sizeof(stats));
    err = lvmps_bridge_session_stats(s, &stats);
    CHECK(err == LV_OK && stats.inflight == 1u &&
              stats.outstanding_handles >= 1u,
          "in-flight call and borrowed handle accounted (inflight=%u outstanding=%u)",
          stats.inflight, stats.outstanding_handles);
    (void)pthread_join(th, NULL);
    CHECK(ha.err == LV_OK, "in-flight hold call completed (err=%u)", ha.err);
    memset(&stats, 0, sizeof(stats));
    (void)lvmps_bridge_session_stats(s, &stats);
    CHECK(stats.inflight == 0u && stats.outstanding_handles == 0u,
          "account released after call (inflight=%u outstanding=%u)",
          stats.inflight, stats.outstanding_handles);
    err = s->fini(s->ctx);
    CHECK(err == LV_OK, "detach succeeds after drain (err=%u)", err);
    (void)lvmps_bridge_python_session_close(s);
}

int main(void)
{
    (void)setenv("PYTHONPATH", example_dir(), 1);
    test_borrowed_interpreter();
    test_multi_session_sharing();
    test_owner_thread();
    test_detach_blocked_inflight();
    (void)printf("m7 bridge interpreter/lifecycle checks: %d checks, %d failed\n",
                 g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}

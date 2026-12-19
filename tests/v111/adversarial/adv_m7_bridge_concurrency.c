/* M7 adversarial: concurrency and detach/unload races.
 *
 * Six caller threads echo concurrently while one thread holds a borrowed handle
 * for 0.3s; detach attempts during the in-flight window must be refused
 * (E_DRAINING/E_NOT_READY) and must not finalize the interpreter. After all
 * callers join, detach succeeds, the account is zero and the interpreter is
 * finalized. A plugin unload racing an in-flight plugin call is refused with
 * E_DRAINING and succeeds after the call returns.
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
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int g_checks = 0;
static char g_knobs[256];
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

static void make_call(lv_bridge_call *call, const char *entry,
                      const uint8_t *args, size_t alen, uint8_t *out,
                      size_t outcap, lv_bridge_result *res)
{
    memset(call, 0, sizeof(*call));
    call->op.issuance_domain = 11u;
    call->op.boot_generation = 22u;
    call->op.sequence = 33u;
    call->caller.realm = 1u;
    call->caller.instance = 2u;
    call->caller.generation = 1u;
    call->mode = (uint32_t)LV_MODE_RESTRICTED;
    call->codec_version = LVMPS_CODEC_VERSION;
    call->args_codec = alen == 0u ? 0u : (uint32_t)LVMPS_CODEC_VERSION;
    call->entry = entry;
    call->args.ptr = args;
    call->args.len = alen;
    memset(res, 0, sizeof(*res));
    res->out.buf = out;
    res->out.cap = outcap;
}

typedef struct echo_arg {
    lv_bridge_ops *ops;
    int index;
    int failures;
} echo_arg;

static void *echo_worker(void *p)
{
    echo_arg *a = (echo_arg *)p;
    int i;

    for (i = 0; i < 50; ++i) {
        uint8_t arg[16];
        uint8_t out[32];
        lv_bytes_out enc;
        lv_bridge_call call;
        lv_bridge_result res;
        int64_t got = -1;
        lv_err err;

        memset(&enc, 0, sizeof(enc));
        enc.buf = arg;
        enc.cap = sizeof(arg);
        (void)lvmps_bridge_value_encode_int((int64_t)(a->index * 1000 + i),
                                            &enc);
        make_call(&call, "call:py_calls:echo", arg, enc.len, out, sizeof(out),
                  &res);
        err = a->ops->invoke(a->ops->ctx, &call, &res);
        if (err != LV_OK ||
            lvmps_bridge_value_decode_int((lv_bytes_in){out, res.out.len},
                                          &got) != LV_OK ||
            got != (int64_t)(a->index * 1000 + i)) {
            a->failures += 1;
        }
    }
    return NULL;
}

static void *hold_worker(void *p)
{
    echo_arg *a = (echo_arg *)p;
    lv_handle h;
    uint8_t arg[128];
    uint8_t out[128];
    size_t off = 0u;
    uint64_t u64s[4];
    uint32_t u32s[4];
    unsigned i;
    unsigned j;
    lv_bridge_call call;
    lv_bridge_result res;

    memset(&h, 0, sizeof(h));
    h.issuance_domain = UINT64_C(0x2122232425262728);
    h.boot_generation = lvmps_boot_generation();
    h.pool_epoch = 3u;
    h.resource_id = 4u;
    h.generation = 1u;
    h.type = 0x3001u;
    h.mode = (uint32_t)LV_MODE_RESTRICTED;
    arg[off++] = (uint8_t)LV_VALUE_HANDLE;
    u64s[0] = h.issuance_domain;
    u64s[1] = h.boot_generation;
    u64s[2] = h.pool_epoch;
    u64s[3] = h.resource_id;
    u32s[0] = h.generation;
    u32s[1] = h.type;
    u32s[2] = h.mode;
    u32s[3] = h.flags;
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 8u; ++j) {
            arg[off++] = (uint8_t)((u64s[i] >> (8u * j)) & 0xFFu);
        }
    }
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 4u; ++j) {
            arg[off++] = (uint8_t)((u32s[i] >> (8u * j)) & 0xFFu);
        }
    }
    make_call(&call, "call:py_calls:hold_handle", arg, off, out, sizeof(out),
              &res);
    a->failures += (a->ops->invoke(a->ops->ctx, &call, &res) == LV_OK) ? 0 : 1;
    return NULL;
}

static void test_concurrent_calls_and_detach(void)
{
    lv_bridge_ops *s = NULL;
    pthread_t th[7];
    echo_arg args[7];
    int i;
    int failures = 0;
    lv_err err;
    lv_bridge_stats st;
    struct timespec ts;

    err = lvmps_bridge_python_session_open(&s);
    CHECK(err == LV_OK && s != NULL, "session open (err=%u)", err);
    if (s == NULL) {
        return;
    }
    CHECK(s->init(s->ctx) == LV_OK, "session init");
    for (i = 0; i < 7; ++i) {
        args[i].ops = s;
        args[i].index = i;
        args[i].failures = 0;
    }
    CHECK(pthread_create(&th[0], NULL, hold_worker, &args[0]) == 0,
          "hold worker started");
    ts.tv_sec = 0;
    ts.tv_nsec = 50000000L;
    (void)nanosleep(&ts, NULL);
    for (i = 1; i < 7; ++i) {
        CHECK(pthread_create(&th[i], NULL, echo_worker, &args[i]) == 0,
              "echo worker started");
    }
    /* detach attempts during the in-flight window must be refused */
    for (i = 0; i < 3; ++i) {
        err = s->fini(s->ctx);
        CHECK(err == LV_E_DRAINING || err == LV_E_NOT_READY,
              "detach during in-flight window refused (err=%u)", err);
        ts.tv_nsec = 10000000L;
        (void)nanosleep(&ts, NULL);
    }
    CHECK(Py_IsInitialized() == 1, "interpreter alive after refused detach");
    for (i = 0; i < 7; ++i) {
        (void)pthread_join(th[i], NULL);
        failures += args[i].failures;
    }
    CHECK(failures == 0, "all concurrent workers succeeded (%d failures)",
          failures);
    memset(&st, 0, sizeof(st));
    (void)lvmps_bridge_session_stats(s, &st);
    CHECK(st.inflight == 0u && st.outstanding_handles == 0u,
          "account balanced after concurrency (inflight=%u out=%u)",
          st.inflight, st.outstanding_handles);
    err = s->fini(s->ctx);
    CHECK(err == LV_OK && Py_IsInitialized() == 0,
          "detach after drain finalizes interpreter (err=%u)", err);
    CHECK(lvmps_bridge_python_session_close(s) == LV_OK, "session close");
}

typedef struct plugin_call_arg {
    lv_bridge_ops *ops;
    lv_bridge_python_plugin *p;
    lv_err err;
    uint32_t outcome;
} plugin_call_arg;

static void *plugin_call_worker(void *arg)
{
    plugin_call_arg *a = (plugin_call_arg *)arg;
    lv_user_call call;
    lv_user_call_result res;
    lv_diag diag;
    uint8_t argb[16];
    uint8_t out[16];
    lv_bytes_out enc;

    memset(&enc, 0, sizeof(enc));
    enc.buf = argb;
    enc.cap = sizeof(argb);
    (void)lvmps_bridge_value_encode_int(1, &enc);
    memset(&call, 0, sizeof(call));
    call.struct_size = (uint32_t)sizeof(call);
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.subject.realm = 1u;
    call.subject.instance = 2u;
    call.subject.generation = 1u;
    call.args.ptr = argb;
    call.args.len = enc.len;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.out.buf = out;
    call.out.cap = sizeof(out);
    memset(&res, 0, sizeof(res));
    memset(&diag, 0, sizeof(diag));
    a->err = lvmps_bridge_python_plugin_call(a->p, &call, &res, &diag);
    a->outcome = res.outcome;
    return NULL;
}

static void test_plugin_unload_race(lv_bridge_ops *ops)
{
    lv_bridge_python_plugin_spec spec;
    lv_bridge_python_plugin *p = NULL;
    lv_diag diag;
    pthread_t th;
    plugin_call_arg pa;
    lv_err err;
    FILE *f;
    struct timespec ts;

    f = fopen(g_knobs, "w");
    if (f != NULL) {
        (void)fprintf(f, "LVMPS_M7_PY_CALL_SLEEP=0.25\n");
        (void)fclose(f);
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
    CHECK(err == LV_OK && p != NULL, "plugin load for unload race (err=%u)", err);
    if (p == NULL) {
        (void)unlink(g_knobs);
        return;
    }
    memset(&pa, 0, sizeof(pa));
    pa.p = p;
    CHECK(pthread_create(&th, NULL, plugin_call_worker, &pa) == 0,
          "plugin call worker started");
    ts.tv_sec = 0;
    ts.tv_nsec = 60000000L;
    (void)nanosleep(&ts, NULL);
    err = lvmps_bridge_python_plugin_unload(p, &diag);
    CHECK(err == LV_E_DRAINING, "unload during call -> E_DRAINING (err=%u)", err);
    (void)pthread_join(th, NULL);
    CHECK(pa.err == LV_OK && pa.outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED,
          "in-flight plugin call completed (err=%u outcome=%u)", pa.err,
          pa.outcome);
    err = lvmps_bridge_python_plugin_unload(p, &diag);
    CHECK(err == LV_OK, "unload after call completes (err=%u)", err);
    (void)unlink(g_knobs);
}

int main(void)
{
    lv_bridge_ops *ops = NULL;
    lv_err err;

    (void)snprintf(g_knobs, sizeof(g_knobs), "/var/tmp/m7-adv-knobs-%ld.txt",
                   (long)getpid());
    (void)setenv("LVMPS_M7_KNOB_FILE", g_knobs, 1);
    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    err = lvmps_bridge_python_session_open(&ops);
    CHECK(err == LV_OK && ops != NULL, "main session open (err=%u)", err);
    if (err != LV_OK || ops == NULL || ops->init(ops->ctx) != LV_OK) {
        return 2;
    }
    test_plugin_unload_race(ops);
    err = ops->fini(ops->ctx);
    CHECK(err == LV_OK, "main session fini (err=%u)", err);
    CHECK(lvmps_bridge_python_session_close(ops) == LV_OK, "main session close");
    test_concurrent_calls_and_detach();
    (void)printf("m7 adv concurrency checks: %d checks, %d failed\n", g_checks,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}

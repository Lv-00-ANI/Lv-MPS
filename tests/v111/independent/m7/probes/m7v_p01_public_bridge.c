/* M7 independent probe P01: public bridge ABI black-box checks.
 *
 * Deliberately uses only the frozen public headers (bridge.h/abi.h/common.h/
 * fixed_point.h) plus the documented entry symbols; it does not include the
 * M7 service header or implementation internals. Value wire bytes are built
 * independently from the public codec description (INT = [2][i64 LE],
 * HANDLE = [4][48-byte identity], LIST = [5][u32 count]...).
 *
 * Checks: bridge descriptors, C identity bridge fast path (no interpreter),
 * Python single-interpreter init/fini, GIL 0/1/0, value/handle round-trip,
 * writeback failure semantics, exception/timeout named failures, missing
 * entry, and interpreter not finalized while borrowed/owned incorrectly.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern const lv_bridge_ops *lvmps_bridge_v1(void);
extern const lv_bridge_ops *lvmps_bridge_c_identity_v1(void);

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

static size_t enc_int(uint8_t *b, int64_t v)
{
    unsigned i;
    b[0] = (uint8_t)LV_VALUE_INT;
    for (i = 0u; i < 8u; ++i) {
        b[1u + i] = (uint8_t)(((uint64_t)v >> (8u * i)) & 0xFFu);
    }
    return 9u;
}

static size_t enc_handle(uint8_t *b, const lv_handle *h)
{
    uint64_t u64s[4];
    uint32_t u32s[4];
    unsigned i;
    unsigned j;
    size_t off = 0u;

    b[off++] = (uint8_t)LV_VALUE_HANDLE;
    u64s[0] = h->issuance_domain;
    u64s[1] = h->boot_generation;
    u64s[2] = h->pool_epoch;
    u64s[3] = h->resource_id;
    u32s[0] = h->generation;
    u32s[1] = h->type;
    u32s[2] = h->mode;
    u32s[3] = h->flags;
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 8u; ++j) {
            b[off++] = (uint8_t)((u64s[i] >> (8u * j)) & 0xFFu);
        }
    }
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 4u; ++j) {
            b[off++] = (uint8_t)((u32s[i] >> (8u * j)) & 0xFFu);
        }
    }
    return off;
}

static lv_err invoke(const lv_bridge_ops *ops, const char *entry,
                     const uint8_t *arg, size_t alen, uint32_t timeout_ms,
                     uint8_t *out, size_t cap, lv_bridge_result *res)
{
    lv_bridge_call call;
    memset(&call, 0, sizeof(call));
    call.op.issuance_domain = 101u;
    call.op.boot_generation = 202u;
    call.op.sequence = 303u;
    call.caller.realm = 1u;
    call.caller.instance = 2u;
    call.caller.generation = 3u;
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.codec_version = LVMPS_CODEC_VERSION;
    call.args_codec = alen == 0u ? 0u : (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = entry;
    call.args.ptr = arg;
    call.args.len = alen;
    call.timeout_ms = timeout_ms;
    memset(res, 0, sizeof(*res));
    res->out.buf = out;
    res->out.cap = cap;
    return ops->invoke(ops->ctx, &call, res);
}

static int contains(const uint8_t *b, size_t n, const char *s)
{
    size_t m = strlen(s);
    size_t i;
    for (i = 0u; i + m <= n; ++i) {
        if (memcmp(b + i, s, m) == 0) {
            return 1;
        }
    }
    return 0;
}

int main(void)
{
    const lv_bridge_ops *py = lvmps_bridge_v1();
    const lv_bridge_ops *cid = lvmps_bridge_c_identity_v1();
    lv_bridge_result res;
    lv_bridge_call call;
    uint8_t arg[128];
    uint8_t out[1024];
    size_t n;
    lv_err err;
    lv_handle h;
    uint8_t cbuf[64];
    struct timespec ts;

    (void)setenv("PYTHONPATH", "examples/v111/python", 1);
    /* descriptors */
    CHECK(py != NULL && py->language == (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON &&
              py->path_class == (uint32_t)LV_BRIDGE_SLOW &&
              py->api_version == LVMPS_BRIDGE_API_VERSION &&
              py->bridge_id != NULL &&
              py->bridge_id_hash ==
                  lvmps_fnv1a64(py->bridge_id, strlen(py->bridge_id)),
          "python bridge descriptor");
    CHECK(cid != NULL && cid->language == (uint32_t)LV_BRIDGE_LANGUAGE_C &&
              cid->path_class == (uint32_t)LV_BRIDGE_FAST &&
              strcmp(cid->bridge_id, "bridge.c.identity") == 0 &&
              cid->bridge_id_hash ==
                  lvmps_fnv1a64(cid->bridge_id, strlen(cid->bridge_id)),
          "C identity bridge descriptor");

    /* C identity fast path does not initialize CPython and echoes INT */
    CHECK(Py_IsInitialized() == 0, "no interpreter before C bridge");
    n = enc_int(arg, -77);
    memset(&res, 0, sizeof(res));
    res.out.buf = out;
    res.out.cap = sizeof(out);
    call = (lv_bridge_call){0};
    call.op.issuance_domain = 101u;
    call.op.boot_generation = 202u;
    call.op.sequence = 303u;
    call.caller.realm = 1u;
    call.caller.instance = 2u;
    call.caller.generation = 3u;
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.codec_version = LVMPS_CODEC_VERSION;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = "identity";
    call.args.ptr = arg;
    call.args.len = n;
    CHECK(cid->init(cid->ctx) == LV_OK, "C identity init");
    err = cid->invoke(cid->ctx, &call, &res);
    CHECK(err == LV_OK && res.out.len == n && memcmp(out, arg, n) == 0 &&
              Py_IsInitialized() == 0,
          "C identity echo without CPython init (err=%u)", err);
    CHECK(cid->fini(cid->ctx) == LV_OK, "C identity fini");

    /* Python bridge: init, GIL released, echo */
    CHECK(py->init(py->ctx) == LV_OK, "python bridge init");
    CHECK(Py_IsInitialized() == 1 && PyGILState_Check() == 0,
          "python interpreter initialized and GIL released to caller");
    err = invoke(py, "call:py_calls:echo", arg, n, 0u, out, sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len == n && memcmp(out, arg, n) == 0,
          "python INT echo (err=%u)", err);
    CHECK(PyGILState_Check() == 0, "GIL released after call");

    /* string + bytes + container */
    {
        static const uint8_t utf8[] = {'h', 0xC3, 0xA9, 'l', 'l', 'o'};
        size_t off = 0u;
        arg[off++] = 7u;
        arg[off++] = (uint8_t)sizeof(utf8);
        arg[off++] = 0u;
        arg[off++] = 0u;
        arg[off++] = 0u;
        memcpy(arg + off, utf8, sizeof(utf8));
        off += sizeof(utf8);
        err = invoke(py, "call:py_calls:echo", arg, off, 0u, out, sizeof(out),
                     &res);
        CHECK(err == LV_OK && res.out.len == off &&
                  memcmp(out, arg, off) == 0,
              "python UTF-8 string echo (err=%u)", err);
    }
    err = invoke(py, "call:py_calls:make_containers", NULL, 0u, 0u, out,
                 sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len > 0u &&
              contains(out, res.out.len, "unicode"),
          "python containers encoded (err=%u)", err);

    /* full handle identity round-trip: independent wire construction */
    memset(&h, 0, sizeof(h));
    h.issuance_domain = UINT64_C(0x2122232425262728);
    h.boot_generation = lvmps_boot_generation();
    h.pool_epoch = UINT64_C(0x0102030405060708);
    h.resource_id = UINT64_C(0x1112131415161718);
    h.generation = 9u;
    h.type = 0x4242u;
    h.mode = (uint32_t)LV_MODE_RESTRICTED;
    h.flags = (uint32_t)LV_HANDLE_FLAG_DERIVED;
    n = enc_handle(arg, &h);
    err = invoke(py, "call:py_calls:handle_identity", arg, n, 0u, out,
                 sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len == n && memcmp(out, arg, n) == 0,
          "handle full identity round-trip exact bytes (err=%u)", err);
    err = invoke(py, "call:py_calls:handle_fields", arg, n, 0u, out,
                 sizeof(out), &res);
    CHECK(err == LV_OK && contains(out, res.out.len, "0x1112131415161718") &&
              contains(out, res.out.len, "0x2122232425262728"),
          "Python sees full 64-bit identity fields (err=%u)", err);

    /* Python cannot fabricate a Handle (D-M7-01); internal construction still
     * works as shown by the identity round-trips above. */
    memset(out, 0x5A, sizeof(out));
    err = invoke(py, "call:py_calls:fabricate_like", NULL, 0u, 0u, out,
                 sizeof(out), &res);
    CHECK(err == LV_E_UNJUDGED && res.out.len == 0u && out[0] == 0x5Au &&
              res.diag.detail != NULL &&
              strstr(res.diag.detail, "TypeError") != NULL &&
              strstr(res.diag.detail, "cannot create") != NULL,
          "Handle() from Python rejected with TypeError/cannot create (err=%u detail=%s)",
          err, res.diag.detail != NULL ? res.diag.detail : "(null)");
    err = invoke(py, "call:py_calls:handle_ctor_args", NULL, 0u, 0u, out,
                 sizeof(out), &res);
    CHECK(err == LV_E_UNJUDGED && res.diag.detail != NULL &&
              strstr(res.diag.detail, "TypeError") != NULL,
          "Handle(args) from Python rejected (err=%u)", err);

    /* writeback capacity: exact failure, no partial bytes */
    memset(out, 0x5A, sizeof(out));
    err = invoke(py, "call:py_calls:echo", arg, n, 0u, out, n - 1u, &res);
    CHECK(err == LV_E_ARENA_FULL && res.out.len == n &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
              out[0] == 0x5Au,
          "short writeback -> ARENA_FULL required/no partial/effect-unknown (err=%u len=%zu)",
          err, res.out.len);

    /* exception: named failure, effect unknown, detail names ValueError */
    err = invoke(py, "call:py_calls:raise_value_error", NULL, 0u, 0u, out,
                 sizeof(out), &res);
    CHECK(err == LV_E_UNJUDGED && res.reason == LV_REASON_UNDECIDABLE &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
              res.diag.detail != NULL &&
              strstr(res.diag.detail, "ValueError") != NULL,
          "Python exception -> UNJUDGED/UNDECIDABLE/EFFECT_UNKNOWN (err=%u)", err);

    /* timeout: busy loop fails with budget exhausted (no hang) */
    {
        uint8_t text[16];
        struct timespec t0;
        struct timespec t1;
        long long ms;
        text[0] = 7u;
        text[1] = 3u;
        text[2] = 0u;
        text[3] = 0u;
        text[4] = 0u;
        memcpy(text + 5, "0.2", 3u);
        (void)clock_gettime(CLOCK_MONOTONIC, &t0);
        err = invoke(py, "call:py_calls:swallow_budget", text, 8u, 40u, out,
                     sizeof(out), &res);
        (void)clock_gettime(CLOCK_MONOTONIC, &t1);
        ms = (long long)(t1.tv_sec - t0.tv_sec) * 1000 +
             (long long)((t1.tv_nsec - t0.tv_nsec) / 1000000);
        CHECK(err == LV_E_UNJUDGED && res.reason == LV_REASON_BUDGET_EXHAUSTED &&
                  (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u && ms < 3000,
              "swallowed budget exception fails closed (err=%u ms=%lld)", err,
              ms);
    }
    err = invoke(py, "call:no_such_m7_module:fn", NULL, 0u, 0u, out,
                 sizeof(out), &res);
    CHECK(err == LV_E_NOT_READY && res.reason == LV_REASON_NOT_READY,
          "missing Python entry -> E_NOT_READY (err=%u)", err);

    /* GIL observation from inside Python (lv_mps helper module) */
    err = invoke(py, "call:py_calls:gil_report", NULL, 0u, 0u, out,
                 sizeof(out), &res);
    CHECK(err == LV_OK && contains(out, res.out.len, "gil_held") &&
              PyGILState_Check() == 0,
          "Python observed GIL held inside callback, caller does not (err=%u)",
          err);
    (void)cbuf;
    (void)ts;

    CHECK(PyGILState_Check() == 0, "GIL not held before bridge fini");
    CHECK(py->fini(py->ctx) == LV_OK, "python bridge fini");
    CHECK(Py_IsInitialized() == 0, "owned interpreter finalized");
    err = invoke(py, "call:py_calls:echo", NULL, 0u, 0u, out, sizeof(out),
                 &res);
    CHECK(err == LV_E_NOT_READY, "invoke after fini rejected (err=%u)", err);

    (void)printf("m7v_p01_public_bridge: %d checks, %d failed\n", g_checks,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}

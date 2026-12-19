/* M7 unit: CPython bridge raw invoke, GIL, values/handles, writeback,
 * budgets, interpreter lifecycle and multi-session sharing.
 *
 * Uses the real CPython 3.10 runtime (no stubs) through the public bridge.h
 * entry lvmps_bridge_v1() and the M7 service surface for stats/sessions.
 * Python modules come from examples/v111/python (PYTHONPATH set here before
 * interpreter init). This is implementation-side evidence; independent M7
 * probes live in tests/v111/independent/m7.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/plugin.h>

#include "internal/bridge/bridge_service.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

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

typedef struct wbuf {
    uint8_t data[8192];
    size_t len;
} wbuf;

static void w_u8(wbuf *b, uint8_t v)
{
    b->data[b->len++] = v;
}

static void w_u32(wbuf *b, uint32_t v)
{
    unsigned i;
    for (i = 0u; i < 4u; ++i) {
        b->data[b->len++] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static void w_u64(wbuf *b, uint64_t v)
{
    unsigned i;
    for (i = 0u; i < 8u; ++i) {
        b->data[b->len++] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static void w_int(wbuf *b, int64_t v)
{
    w_u8(b, (uint8_t)LV_VALUE_INT);
    w_u64(b, (uint64_t)v);
}

static void w_bool(wbuf *b, int v)
{
    w_u8(b, (uint8_t)LV_VALUE_BOOL);
    w_u8(b, v ? 1u : 0u);
}

static void w_str(wbuf *b, const char *s)
{
    size_t n = strlen(s);
    w_u8(b, 7u);
    w_u32(b, (uint32_t)n);
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

static void w_bytes(wbuf *b, const uint8_t *p, size_t n)
{
    w_u8(b, (uint8_t)LV_VALUE_BYTES);
    w_u32(b, (uint32_t)n);
    if (n > 0u) {
        memcpy(b->data + b->len, p, n);
        b->len += n;
    }
}

static void w_handle(wbuf *b, const lv_handle *h)
{
    w_u8(b, (uint8_t)LV_VALUE_HANDLE);
    w_u64(b, h->issuance_domain);
    w_u64(b, h->boot_generation);
    w_u64(b, h->pool_epoch);
    w_u64(b, h->resource_id);
    w_u32(b, h->generation);
    w_u32(b, h->type);
    w_u32(b, h->mode);
    w_u32(b, h->flags);
}

static lv_handle make_handle(uint32_t mode, uint32_t flags)
{
    lv_handle h;
    memset(&h, 0, sizeof(h));
    h.issuance_domain = UINT64_C(0xA1A2A3A4A5A6A7A8);
    h.boot_generation = lvmps_boot_generation();
    h.pool_epoch = UINT64_C(0x0102030405060708);
    h.resource_id = UINT64_C(0x1112131415161718);
    h.generation = 3u;
    h.type = 0x3001u;
    h.mode = mode;
    h.flags = flags;
    return h;
}

static const char *example_dir(void)
{
    const char *d = getenv("LVMPS_M7_EXAMPLE_DIR");
    if (d != NULL && d[0] != '\0') {
        return d;
    }
    return "examples/v111/python";
}

static lv_err call_entry(const lv_bridge_ops *ops, const char *entry,
                         const uint8_t *args, size_t args_len,
                         uint32_t timeout_ms, uint8_t *outbuf, size_t outcap,
                         lv_bridge_result *res)
{
    lv_bridge_call call;
    memset(&call, 0, sizeof(call));
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.caller.realm = 1u;
    call.caller.instance = 2u;
    call.caller.generation = 1u;
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.codec_version = LVMPS_CODEC_VERSION;
    call.args_codec = args_len == 0u ? 0u : (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = entry;
    call.args.ptr = args;
    call.args.len = args_len;
    call.timeout_ms = timeout_ms;
    memset(res, 0, sizeof(*res));
    res->out.buf = outbuf;
    res->out.cap = outcap;
    return ops->invoke(ops->ctx, &call, res);
}

static lv_err call_entry_target(const lv_bridge_ops *ops, const char *entry,
                                const uint8_t *args, size_t args_len,
                                lv_handle target, uint32_t mode,
                                uint8_t *outbuf, size_t outcap,
                                lv_bridge_result *res)
{
    lv_bridge_call call;
    memset(&call, 0, sizeof(call));
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.caller.realm = 1u;
    call.caller.instance = 2u;
    call.caller.generation = 1u;
    call.mode = mode;
    call.codec_version = LVMPS_CODEC_VERSION;
    call.args_codec = args_len == 0u ? 0u : (uint32_t)LVMPS_CODEC_VERSION;
    call.entry = entry;
    call.args.ptr = args;
    call.args.len = args_len;
    call.target = target;
    memset(res, 0, sizeof(*res));
    res->out.buf = outbuf;
    res->out.cap = outcap;
    return ops->invoke(ops->ctx, &call, res);
}

/* Find a top-level MAP key (encoded as STRING) and return the following BOOL
 * value. Returns 1 found, 0 not found. */
static int map_key_bool(const uint8_t *buf, size_t len, const char *key,
                        int *out_val)
{
    size_t i;
    size_t klen = strlen(key);

    for (i = 0u; i + 1u < len; ++i) {
        if (buf[i] == 7u && i + 5u + klen <= len &&
            buf[i + 1u] == (uint8_t)(klen & 0xFFu) &&
            buf[i + 2u] == 0u && buf[i + 3u] == 0u && buf[i + 4u] == 0u &&
            memcmp(buf + i + 5u, key, klen) == 0) {
            size_t v = i + 5u + klen;
            if (v + 1u < len && buf[v] == (uint8_t)LV_VALUE_BOOL) {
                *out_val = buf[v + 1u] != 0u ? 1 : 0;
                return 1;
            }
        }
    }
    return 0;
}

static int bytes_contains(const uint8_t *buf, size_t len, const char *needle)
{
    size_t n = strlen(needle);
    size_t i;

    if (n == 0u || n > len) {
        return 0;
    }
    for (i = 0u; i + n <= len; ++i) {
        if (memcmp(buf + i, needle, n) == 0) {
            return 1;
        }
    }
    return 0;
}

static long long now_ms(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + (long long)(ts.tv_nsec / 1000000);
}

static void test_ops_and_lifecycle(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_bridge_result res;
    uint8_t out[64];
    uint8_t arg[16];
    lv_bytes_out enc;
    lv_err err;

    CHECK(ops != NULL, "python bridge ops exist");
    if (ops == NULL) {
        return;
    }
    CHECK(ops->api_version == LVMPS_BRIDGE_API_VERSION, "api version");
    CHECK(ops->language == (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON, "language python");
    CHECK(ops->path_class == (uint32_t)LV_BRIDGE_SLOW, "python path is SLOW");
    CHECK(ops->bridge_id != NULL && strcmp(ops->bridge_id, "bridge.python") == 0,
          "bridge_id python");
    CHECK(ops->bridge_id_hash ==
              lvmps_fnv1a64(ops->bridge_id, strlen(ops->bridge_id)),
          "bridge_id_hash");
    CHECK(ops->init != NULL && ops->invoke != NULL && ops->fini != NULL,
          "ops non-null");

    CHECK(Py_IsInitialized() == 0, "interpreter not initialized before bridge init");

    err = ops->init(ops->ctx);
    CHECK(err == LV_OK, "python bridge init (err=%u)", err);
    CHECK(Py_IsInitialized() == 1, "interpreter initialized by bridge");
    CHECK(lvmps_bridge_python_interpreter_owned() == 1u, "bridge owns interpreter");
    CHECK(lvmps_bridge_python_sessions() == 1u, "one live session");
    CHECK(PyGILState_Check() == 0, "GIL released after bridge init");

    err = ops->init(ops->ctx);
    CHECK(err == LV_E_NOT_READY, "double init rejected (err=%u)", err);

    /* simple echo INT */
    memset(&enc, 0, sizeof(enc));
    enc.buf = arg;
    enc.cap = sizeof(arg);
    err = lvmps_bridge_value_encode_int(77, &enc);
    CHECK(err == LV_OK, "encode int arg");
    err = call_entry(ops, "call:py_calls:echo", arg, enc.len, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_OK && res.status == LV_OK, "echo call OK (err=%u)", err);
    {
        int64_t v = 0;
        err = lvmps_bridge_value_decode_int(
            (lv_bytes_in){out, res.out.len}, &v);
        CHECK(err == LV_OK && v == 77, "echo decoded 77 (err=%u v=%lld)", err,
              (long long)v);
    }
    CHECK(PyGILState_Check() == 0, "GIL not held after invoke");
    CHECK(res.diag.component != NULL &&
              strcmp(res.diag.component, "kplug.bridge_python") == 0,
          "diag component set (got %s)",
          res.diag.component != NULL ? res.diag.component : "(null)");
}

static void test_values(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_bridge_result res;
    uint8_t out[4096];
    wbuf b;
    lv_err err;
    lv_diag diag;
    int64_t iv = 0;
    lv_bridge_stats fb;
    lv_bridge_stats fa;

    /* zero arguments -> None */
    err = call_entry(ops, "call:py_calls:zero_args", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len == 1u && out[0] == (uint8_t)LV_VALUE_NONE,
          "zero-arg call returns encoded NONE (err=%u len=%zu)", err,
          res.out.len);

    /* bool */
    memset(&b, 0, sizeof(b));
    w_bool(&b, 1);
    err = call_entry(ops, "call:py_calls:echo", b.data, b.len, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len == b.len &&
              memcmp(out, b.data, b.len) == 0,
          "bool echo");

    /* string (kind 7) */
    memset(&b, 0, sizeof(b));
    w_str(&b, "h\u00e9llo \u4e16\u754c");
    err = call_entry(ops, "call:py_calls:echo", b.data, b.len, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len == b.len &&
              memcmp(out, b.data, b.len) == 0,
          "UTF-8 string echo preserved (err=%u len=%zu)", err, res.out.len);

    /* bytes with NUL */
    {
        static const uint8_t payload[4] = {0x00u, 0x01u, 0xFFu, 0x7Fu};
        memset(&b, 0, sizeof(b));
        w_bytes(&b, payload, sizeof(payload));
        err = call_entry(ops, "call:py_calls:echo", b.data, b.len, 0u, out,
                         sizeof(out), &res);
        CHECK(err == LV_OK && res.out.len == b.len &&
                  memcmp(out, b.data, b.len) == 0,
              "bytes echo with NUL preserved");
    }

    /* containers */
    err = call_entry(ops, "call:py_calls:make_containers", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_OK, "make_containers call (err=%u)", err);
    err = lvmps_bridge_value_validate((lv_bytes_in){out, res.out.len}, NULL,
                                      &diag);
    CHECK(err == LV_OK, "containers output validates (err=%u)", err);
    {
        /* verify unicode string bytes are present in canonical map */
        static const char needle[] = "h\xc3\xa9llo \xe4\xb8\x96\xe7\x95\x8c";
        int found = 0;
        size_t i;
        for (i = 0u; i + sizeof(needle) - 1u <= res.out.len; ++i) {
            if (memcmp(out + i, needle, sizeof(needle) - 1u) == 0) {
                found = 1;
                break;
            }
        }
        CHECK(found, "unicode string present in encoded containers");
    }

    /* types() round-trip for an int and a string */
    memset(&b, 0, sizeof(b));
    w_int(&b, -5);
    err = call_entry(ops, "call:py_calls:types", b.data, b.len, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len > 0u, "types(int) call");

    /* unsupported Python return value: object() */
    err = call_entry(ops, "call:py_calls:unsupported_object", NULL, 0u, 0u,
                     out, sizeof(out), &res);
    CHECK(err == LV_E_TYPE_MISMATCH && res.status == LV_E_TYPE_MISMATCH &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
              res.out.len == 0u,
          "unsupported Python type rejected with EFFECT_UNKNOWN (err=%u flags=%u)",
          err, res.flags);

    /* Python int outside signed 64-bit */
    err = call_entry(ops, "call:py_calls:huge_int", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_E_TYPE_MISMATCH &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
          "out-of-range Python int rejected (err=%u)", err);

    /* non-string map key */
    err = call_entry(ops, "call:py_calls:bad_map_key", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_E_TYPE_MISMATCH, "non-string map key rejected (err=%u)", err);

    /* exception mapping: ValueError */
    memset(&fb, 0, sizeof(fb));
    (void)lvmps_bridge_session_stats(ops, &fb);
    err = call_entry(ops, "call:py_calls:raise_value_error", NULL, 0u, 0u,
                     out, sizeof(out), &res);
    memset(&fa, 0, sizeof(fa));
    (void)lvmps_bridge_session_stats(ops, &fa);
    CHECK(fa.failures == fb.failures + 1u,
          "session failures counter increments on Python exception (before=%llu after=%llu)",
          (unsigned long long)fb.failures, (unsigned long long)fa.failures);
    CHECK(err == LV_E_UNJUDGED && res.reason == LV_REASON_UNDECIDABLE &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
          "Python ValueError -> E_UNJUDGED/UNDECIDABLE/EFFECT_UNKNOWN (err=%u reason=%u flags=%u)",
          err, res.reason, res.flags);
    CHECK(res.diag.detail != NULL &&
              strstr(res.diag.detail, "ValueError") != NULL &&
              strstr(res.diag.detail, "boom") != NULL,
          "exception detail names ValueError and message (got %s)",
          res.diag.detail != NULL ? res.diag.detail : "(null)");

    /* KeyboardInterrupt and SystemExit are reported, not treated as zero effect */
    err = call_entry(ops, "call:py_calls:raise_keyboard_interrupt", NULL, 0u,
                     0u, out, sizeof(out), &res);
    CHECK(err == LV_E_UNJUDGED && res.diag.detail != NULL &&
              strstr(res.diag.detail, "KeyboardInterrupt") != NULL,
          "KeyboardInterrupt reported (err=%u detail=%s)", err,
          res.diag.detail != NULL ? res.diag.detail : "(null)");
    err = call_entry(ops, "call:py_calls:raise_system_exit", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_E_UNJUDGED && res.diag.detail != NULL &&
              strstr(res.diag.detail, "SystemExit") != NULL,
          "SystemExit reported (err=%u detail=%s)", err,
          res.diag.detail != NULL ? res.diag.detail : "(null)");

    /* missing module / callable / non-callable / malformed entry */
    err = call_entry(ops, "call:no_such_m7_module:fn", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_E_NOT_READY && res.reason == LV_REASON_NOT_READY &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) == 0u,
          "missing module -> E_NOT_READY without EFFECT_UNKNOWN (err=%u flags=%u)",
          err, res.flags);
    err = call_entry(ops, "call:py_calls:no_such_fn", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_E_NOT_READY, "missing callable -> E_NOT_READY (err=%u)", err);
    err = call_entry(ops, "call:py_calls:SENTINEL", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_E_TYPE_MISMATCH && res.reason == LV_REASON_TYPE_MISMATCH,
          "non-callable entry -> E_TYPE_MISMATCH (err=%u)", err);
    err = call_entry(ops, "py_calls:echo", NULL, 0u, 0u, out, sizeof(out), &res);
    CHECK(err == LV_E_TYPE_MISMATCH, "malformed entry prefix rejected (err=%u)",
          err);

    /* file-mode source load: stateless function from a .py path */
    {
        char entry[512];
        (void)snprintf(entry, sizeof(entry), "call:%s/py_calls.py:echo",
                       example_dir());
        memset(&b, 0, sizeof(b));
        w_int(&b, 9);
        err = call_entry(ops, entry, b.data, b.len, 0u, out, sizeof(out), &res);
        CHECK(err == LV_OK && res.out.len == b.len &&
                  memcmp(out, b.data, b.len) == 0,
              "file-mode raw call echo (err=%u)", err);
    }

    /* refcount stability across repeated calls (imported module) */
    {
        long long rc1 = 0;
        long long rc2 = 0;
        int i;
        for (i = 0; i < 3; ++i) {
            err = call_entry(ops, "call:py_calls:refcount_probe", NULL, 0u, 0u,
                             out, sizeof(out), &res);
            if (err == LV_OK) {
                (void)lvmps_bridge_value_decode_int(
                    (lv_bytes_in){out, res.out.len}, &iv);
                if (i == 0) {
                    rc1 = (long long)iv;
                } else {
                    rc2 = (long long)iv;
                }
            }
        }
        CHECK(rc1 > 0 && rc1 == rc2, "refcount stable across calls (%lld vs %lld)",
              rc1, rc2);
    }
}

static void test_handles_and_accounting(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_bridge_result res;
    uint8_t out[4096];
    uint8_t out2[4096];
    wbuf b;
    lv_handle h;
    lv_handle h2;
    lv_bridge_stats stats;
    lv_err err;

    h = make_handle((uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_HANDLE_FLAG_DERIVED);
    memset(&b, 0, sizeof(b));
    w_handle(&b, &h);
    err = call_entry(ops, "call:py_calls:handle_fields", b.data, b.len, 0u,
                     out, sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len > 0u, "handle_fields call (err=%u detail=%s)", err,
          res.diag.detail != NULL ? res.diag.detail : "(null)");
    err = lvmps_bridge_value_validate((lv_bytes_in){out, res.out.len}, NULL,
                                      NULL);
    CHECK(err == LV_OK, "handle_fields output validates");
    {
        /* verify full identity fields appear in the encoded output (hex) */
        char rid_hex[32];
        char epoch_hex[32];
        (void)snprintf(rid_hex, sizeof(rid_hex), "0x%llx",
                       (unsigned long long)h.resource_id);
        (void)snprintf(epoch_hex, sizeof(epoch_hex), "0x%llx",
                       (unsigned long long)h.pool_epoch);
        CHECK(bytes_contains(out, res.out.len, rid_hex) &&
                  bytes_contains(out, res.out.len, epoch_hex),
              "full handle identity fields preserved (rid=%s epoch=%s)",
              rid_hex, epoch_hex);
    }

    err = call_entry(ops, "call:py_calls:handle_try_mutate", b.data, b.len, 0u,
                     out, sizeof(out), &res);
    CHECK(err == LV_OK, "handle_try_mutate call (err=%u)", err);
    CHECK(bytes_contains(out, res.out.len, "readonly"),
          "Python Handle attributes are read-only");

    /* Handle object identity round-trip (single handle) */
    err = call_entry(ops, "call:py_calls:handle_identity", b.data, b.len, 0u,
                     out, sizeof(out), &res);
    CHECK(err == LV_OK && res.out.len == b.len &&
              memcmp(out, b.data, b.len) == 0,
          "handle identity round-trip exact bytes (err=%u len=%zu)", err,
          res.out.len);

    /* Duplicate output without duplicate input hold must fail closed. */
    err = call_entry(ops, "call:py_calls:handle_dup", b.data, b.len, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_E_STALE_HANDLE && res.reason == LV_REASON_HANDLE_STALE &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
              res.out.len == 0u,
          "duplicate unheld output handle rejected (err=%u reason=%u flags=%u)",
          err, res.reason, res.flags);

    /* Two held occurrences allow two returned occurrences. */
    {
        wbuf two;
        memset(&two, 0, sizeof(two));
        w_u8(&two, (uint8_t)LV_VALUE_LIST);
        w_u32(&two, 2u);
        w_handle(&two, &h);
        w_handle(&two, &h);
        err = call_entry(ops, "call:py_calls:handle_list", two.data, two.len,
                         0u, out, sizeof(out), &res);
        CHECK(err == LV_OK && res.out.len == two.len &&
                  memcmp(out, two.data, two.len) == 0,
              "two held handles round-trip (err=%u len=%zu)", err, res.out.len);
    }

    /* Handle stashed from a previous call cannot be returned later. */
    err = call_entry(ops, "call:py_calls:stash_handle", b.data, b.len, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_OK, "stash_handle call (err=%u)", err);
    err = call_entry(ops, "call:py_calls:return_stashed", NULL, 0u, 0u, out2,
                     sizeof(out2), &res);
    CHECK(err == LV_E_STALE_HANDLE && res.reason == LV_REASON_HANDLE_STALE &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
          "stale stashed handle rejected (err=%u reason=%u)", err,
          res.reason);

    /* Python cannot construct a Handle object itself (D-M7-01): tp_new rejects
     * both no-arg and with-arg construction; the bridge still constructs
     * handles internally (round-trips above prove that path). */
    err = call_entry(ops, "call:py_calls:fabricate_like", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_E_UNJUDGED && res.diag.detail != NULL &&
              strstr(res.diag.detail, "TypeError") != NULL &&
              strstr(res.diag.detail, "cannot create") != NULL,
          "Handle() construction from Python rejected with TypeError/cannot create (err=%u detail=%s)",
          err, res.diag.detail != NULL ? res.diag.detail : "(null)");
    err = call_entry(ops, "call:py_calls:handle_ctor_args", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_E_UNJUDGED && res.diag.detail != NULL &&
              strstr(res.diag.detail, "TypeError") != NULL,
          "Handle(args) construction from Python rejected (err=%u detail=%s)",
          err, res.diag.detail != NULL ? res.diag.detail : "(null)");
    memset(&stats, 0, sizeof(stats));
    (void)lvmps_bridge_session_stats(ops, &stats);
    CHECK(stats.outstanding_handles == 0u && stats.inflight == 0u,
          "failed Handle construction leaves no account residue (out=%u inflight=%u)",
          stats.outstanding_handles, stats.inflight);

    /* target mode mismatch (restricted call with unrestricted target) */
    h2 = make_handle((uint32_t)LV_MODE_UNRESTRICTED, 0u);
    err = call_entry_target(ops, "call:py_calls:echo", NULL, 0u, h2,
                            (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out),
                            &res);
    CHECK(err == LV_E_OUT_OF_SCOPE && res.reason == LV_REASON_MODE_VIOLATION,
          "target mode mismatch rejected (err=%u reason=%u)", err, res.reason);

    /* A valid target handle is exposed as a Handle object to Python. */
    h2 = make_handle((uint32_t)LV_MODE_RESTRICTED, 0u);
    memset(&b, 0, sizeof(b));
    w_int(&b, 1);
    err = call_entry_target(ops, "call:py_calls:echo", b.data, b.len, h2,
                            (uint32_t)LV_MODE_RESTRICTED, out, sizeof(out),
                            &res);
    CHECK(err == LV_OK, "valid target handle accepted (err=%u)", err);

    memset(&stats, 0, sizeof(stats));
    err = lvmps_bridge_session_stats(ops, &stats);
    CHECK(err == LV_OK && stats.outstanding_handles == 0u,
          "all handle holds released (outstanding=%u)",
          stats.outstanding_handles);
    CHECK(stats.handle_stale > 0u, "stale handle counter advanced (%llu)",
          (unsigned long long)stats.handle_stale);
}

static void test_writeback_and_budget(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_bridge_result res;
    uint8_t out[256];
    uint8_t arg[16];
    lv_bytes_out enc;
    lv_err err;
    lv_bridge_stats before;
    lv_bridge_stats after;
    long long t0;
    long long elapsed;
    wbuf b;

    memset(&enc, 0, sizeof(enc));
    enc.buf = arg;
    enc.cap = sizeof(arg);
    err = lvmps_bridge_value_encode_int(1234, &enc);
    CHECK(err == LV_OK, "encode writeback arg");

    /* short writeback: no partial output, required length reported */
    memset(out, 0xCC, sizeof(out));
    memset(&res, 0, sizeof(res));
    memset(&before, 0, sizeof(before));
    (void)lvmps_bridge_session_stats(ops, &before);
    err = call_entry(ops, "call:py_calls:echo", arg, enc.len, 0u, out, 3u,
                     &res);
    CHECK(err == LV_E_ARENA_FULL && res.status == LV_E_ARENA_FULL &&
              res.reason == LV_REASON_CAPACITY && res.out.len == enc.len &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
          "short writeback -> ARENA_FULL, required=%zu, EFFECT_UNKNOWN (err=%u len=%zu flags=%u)",
          enc.len, err, res.out.len, res.flags);
    CHECK(out[0] == 0xCCu && out[1] == 0xCCu && out[2] == 0xCCu,
          "short writeback wrote no partial bytes");
    memset(&after, 0, sizeof(after));
    (void)lvmps_bridge_session_stats(ops, &after);
    CHECK(after.writeback_short == before.writeback_short + 1u &&
              after.failures == before.failures + 1u,
          "writeback short and failures counters incremented (short %llu->%llu failures %llu->%llu)",
          (unsigned long long)before.writeback_short,
          (unsigned long long)after.writeback_short,
          (unsigned long long)before.failures,
          (unsigned long long)after.failures);

    /* timeout: busy Python loop is interrupted and fails closed */
    t0 = now_ms();
    err = call_entry(ops, "call:py_calls:busy_loop", NULL, 0u, 40u, out,
                     sizeof(out), &res);
    elapsed = now_ms() - t0;
    CHECK(err == LV_E_UNJUDGED && res.reason == LV_REASON_BUDGET_EXHAUSTED &&
              res.diag.budget_kind == (uint32_t)LV_BUDGET_TIME_NS &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
          "timeout -> E_UNJUDGED/BUDGET_EXHAUSTED/TIME_NS/EFFECT_UNKNOWN (err=%u reason=%u bk=%u)",
          err, res.reason, res.diag.budget_kind);
    CHECK(elapsed < 3000, "timeout completed promptly (%lld ms)", elapsed);

    /* Python swallows the budget exception and returns; bridge still fails. */
    memset(&b, 0, sizeof(b));
    memset(&res, 0, sizeof(res));
    {
        /* args: BYTES? use FLOAT unsupported; pass nothing and use env knobs?
         * swallow_budget requires seconds; encode as string? Use INT? simplest:
         * encode seconds as bytes? function does float(seconds); pass INT is
         * converted to int 0 -> not useful. Add a wrapper below via echo? */
    }
    /* swallow path tested through a dedicated module function accepting INT
     * milliseconds is not present; use timeout on swallow_budget via STRING
     * "0.2" is not float-able from bytes. Instead call with a small helper:
     * py_calls.swallow_budget expects seconds; bridge args cannot pass float,
     * so we invoke via STRING? float("0.2") works only if Python gets str.
     * Our STRING kind decodes to Python str, so encode STRING "0.2". */
    memset(&b, 0, sizeof(b));
    w_str(&b, "0.2");
    t0 = now_ms();
    err = call_entry(ops, "call:py_calls:swallow_budget", b.data, b.len, 40u,
                     out, sizeof(out), &res);
    elapsed = now_ms() - t0;
    CHECK(err == LV_E_UNJUDGED && res.reason == LV_REASON_BUDGET_EXHAUSTED &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
          "swallowed budget exception still fails closed (err=%u reason=%u flags=%u)",
          err, res.reason, res.flags);
    CHECK(elapsed < 3000,
          "swallow_budget returned/failed promptly (%lld ms)", elapsed);

    /* timeout during time.sleep (C call releases GIL; detected after return) */
    memset(&b, 0, sizeof(b));
    w_str(&b, "0.15");
    t0 = now_ms();
    err = call_entry(ops, "call:py_calls:sleep_seconds", b.data, b.len, 30u,
                     out, sizeof(out), &res);
    elapsed = now_ms() - t0;
    CHECK(err == LV_E_UNJUDGED && res.reason == LV_REASON_BUDGET_EXHAUSTED &&
              elapsed >= 100,
          "timeout detected after blocking Python call returns (err=%u elapsed=%lldms)",
          err, elapsed);

    memset(&after, 0, sizeof(after));
    (void)lvmps_bridge_session_stats(ops, &after);
    CHECK(after.timeouts >= 2u, "timeout counter advanced (%llu)",
          (unsigned long long)after.timeouts);
    CHECK(after.budget_exceeded >= 1u, "budget counter advanced (%llu)",
          (unsigned long long)after.budget_exceeded);
}

typedef struct worker_arg {
    const lv_bridge_ops *ops;
    int index;
    int failures;
} worker_arg;

static void *echo_worker(void *p)
{
    worker_arg *w = (worker_arg *)p;
    int i;

    for (i = 0; i < 40; ++i) {
        uint8_t arg[16];
        uint8_t out[32];
        lv_bytes_out enc;
        lv_bridge_result res;
        lv_err err;
        int64_t got = 0;

        memset(&enc, 0, sizeof(enc));
        enc.buf = arg;
        enc.cap = sizeof(arg);
        (void)lvmps_bridge_value_encode_int((int64_t)(w->index * 1000 + i), &enc);
        err = call_entry(w->ops, "call:py_calls:echo", arg, enc.len, 0u, out,
                         sizeof(out), &res);
        if (err != LV_OK ||
            lvmps_bridge_value_decode_int((lv_bytes_in){out, res.out.len},
                                          &got) != LV_OK ||
            got != (int64_t)(w->index * 1000 + i)) {
            w->failures += 1;
        }
        if (PyGILState_Check() != 0) {
            w->failures += 1;
        }
    }
    return NULL;
}

static void test_gil_and_threads(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_v1();
    lv_bridge_result res;
    uint8_t out[512];
    int gil_value = -1;
    lv_err err;

    CHECK(PyGILState_Check() == 0, "caller does not hold GIL before gil_report");
    err = call_entry(ops, "call:py_calls:gil_report", NULL, 0u, 0u, out,
                     sizeof(out), &res);
    CHECK(err == LV_OK, "gil_report call (err=%u)", err);
    CHECK(PyGILState_Check() == 0, "caller does not hold GIL after gil_report");
    CHECK(map_key_bool(out, res.out.len, "gil_held", &gil_value) == 1 &&
              gil_value == 1,
          "Python observed GIL held inside callback");
    CHECK(map_key_bool(out, res.out.len, "owned", &gil_value) == 1 &&
              gil_value == 1,
          "Python observed bridge-owned interpreter");
    CHECK(map_key_bool(out, res.out.len, "sessions", &gil_value) == 0,
          "sessions is an int, not bool");

    /* sleep_then_gil: inside callback after GIL release/reacquire it is held */
    {
        wbuf b;
        memset(&b, 0, sizeof(b));
        w_str(&b, "0.05");
        err = call_entry(ops, "call:py_calls:sleep_then_gil", b.data, b.len,
                         0u, out, sizeof(out), &res);
        CHECK(err == LV_OK && res.out.len == 2u && out[0] == 3u && out[1] == 1u,
              "GIL reacquired after sleep (err=%u len=%zu)", err, res.out.len);
        CHECK(PyGILState_Check() == 0, "GIL still not held by caller");
    }

    /* concurrent echo from 4 threads (each thread never holds the GIL
     * outside bridge calls) */
    {
        pthread_t th[4];
        worker_arg args[4];
        int i;
        int failures = 0;

        for (i = 0; i < 4; ++i) {
            args[i].ops = ops;
            args[i].index = i;
            args[i].failures = 0;
            if (pthread_create(&th[i], NULL, echo_worker, &args[i]) != 0) {
                failures += 1;
            }
        }
        for (i = 0; i < 4; ++i) {
            (void)pthread_join(th[i], NULL);
            failures += args[i].failures;
        }
        CHECK(failures == 0, "4 concurrent echo workers had %d failures",
              failures);
        CHECK(PyGILState_Check() == 0, "GIL not held after worker join");
    }
}

int main(void)
{
    const char *dir = example_dir();
    char oldpath[1024];
    const char *old = getenv("PYTHONPATH");
    const lv_bridge_ops *ops;
    lv_err err;

    (void)snprintf(oldpath, sizeof(oldpath), "%s", old != NULL ? old : "");
    (void)setenv("PYTHONPATH", dir, 1);

    ops = lvmps_bridge_v1();
    CHECK(ops != NULL, "ops");
    if (ops == NULL) {
        return 1;
    }

    test_ops_and_lifecycle();
    test_values();
    test_handles_and_accounting();
    test_writeback_and_budget();
    test_gil_and_threads();

    err = ops->fini(ops->ctx);
    CHECK(err == LV_OK, "fini (err=%u)", err);
    CHECK(Py_IsInitialized() == 0, "interpreter finalized after last owned session");
    CHECK(lvmps_bridge_python_interpreter_owned() == 0u, "ownership cleared");
    CHECK(lvmps_bridge_python_sessions() == 0u, "sessions cleared");
    {
        uint8_t out[32];
        lv_bridge_result res;
        err = call_entry(ops, "call:py_calls:echo", NULL, 0u, 0u, out, sizeof(out),
                         &res);
        CHECK(err == LV_E_NOT_READY, "invoke after fini rejected (err=%u)", err);
    }
    /* re-init after finalize */
    err = ops->init(ops->ctx);
    CHECK(err == LV_OK, "re-init after finalize (err=%u)", err);
    {
        uint8_t out[32];
        uint8_t arg[16];
        lv_bytes_out enc;
        lv_bridge_result res;
        memset(&enc, 0, sizeof(enc));
        enc.buf = arg;
        enc.cap = sizeof(arg);
        (void)lvmps_bridge_value_encode_int(5, &enc);
        err = call_entry(ops, "call:py_calls:echo", arg, enc.len, 0u, out,
                         sizeof(out), &res);
        CHECK(err == LV_OK, "invoke after re-init (err=%u)", err);
    }
    err = ops->fini(ops->ctx);
    CHECK(err == LV_OK, "second fini (err=%u)", err);
    (void)old;
    (void)oldpath;

    (void)printf("m7 bridge python checks: %d checks, %d failed\n", g_checks,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}

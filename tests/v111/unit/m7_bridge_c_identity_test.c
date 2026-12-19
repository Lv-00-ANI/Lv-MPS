/* M7 unit: bridge value codec + C identity bridge (fast path, no CPython).
 *
 * Covers: canonical value wire format (kinds, full 48-byte handle identity,
 * integers, booleans, strings/bytes, lists/maps, canonical map order, limits,
 * malformed input, trailing bytes, invalid UTF-8, structurally invalid
 * handles), encode/decode helpers and writeback semantics, and the C identity
 * bridge lifecycle/call validation/handle accounting/writeback failure.
 */
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>

#include "internal/bridge/bridge_service.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXAMPLE_DIR_DEFAULT "examples/v111/python"

#ifndef LVMPS_V111_BUILD_DIR
#define LVMPS_V111_BUILD_DIR "."
#endif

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

typedef struct buf {
    uint8_t data[4096];
    size_t len;
} buf;

static void put_u8(buf *b, uint8_t v)
{
    b->data[b->len++] = v;
}

static void put_u32(buf *b, uint32_t v)
{
    unsigned i;
    for (i = 0u; i < 4u; ++i) {
        b->data[b->len++] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static void put_u64(buf *b, uint64_t v)
{
    unsigned i;
    for (i = 0u; i < 8u; ++i) {
        b->data[b->len++] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static void put_handle(buf *b, const lv_handle *h)
{
    put_u64(b, h->issuance_domain);
    put_u64(b, h->boot_generation);
    put_u64(b, h->pool_epoch);
    put_u64(b, h->resource_id);
    put_u32(b, h->generation);
    put_u32(b, h->type);
    put_u32(b, h->mode);
    put_u32(b, h->flags);
}

static void put_int(buf *b, int64_t v)
{
    put_u8(b, (uint8_t)LV_VALUE_INT);
    put_u64(b, (uint64_t)v);
}

static lv_handle make_handle(void)
{
    lv_handle h;
    memset(&h, 0, sizeof(h));
    h.issuance_domain = UINT64_C(0x1122334455667788);
    h.boot_generation = UINT64_C(0x99AABBCCDDEEFF00);
    h.pool_epoch = UINT64_C(0x123456789ABCDEF0);
    h.resource_id = UINT64_C(0x0F1E2D3C4B5A6978);
    h.generation = 7u;
    h.type = 0x3001u;
    h.mode = (uint32_t)LV_MODE_RESTRICTED;
    h.flags = (uint32_t)LV_HANDLE_FLAG_DERIVED;
    return h;
}

static lv_bridge_call make_call(const uint8_t *args, size_t args_len,
                                uint32_t args_codec)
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
    call.args_codec = args_codec;
    call.entry = "identity";
    call.args.ptr = args;
    call.args.len = args_len;
    return call;
}

static void test_helpers(void)
{
    uint8_t buf1[64];
    uint8_t out[64];
    lv_bytes_out o;
    lv_bytes_in in;
    int64_t v = 0;
    lv_err err;

    memset(&o, 0, sizeof(o));
    o.buf = buf1;
    o.cap = 4u;
    err = lvmps_bridge_value_encode_int(42, &o);
    CHECK(err == LV_E_ARENA_FULL && o.len == 9u,
          "encode_int short buffer must report required=9 (err=%u len=%zu)",
          err, o.len);
    o.buf = buf1;
    o.cap = sizeof(buf1);
    err = lvmps_bridge_value_encode_int(-42, &o);
    CHECK(err == LV_OK && o.len == 9u && buf1[0] == (uint8_t)LV_VALUE_INT,
          "encode_int success (err=%u len=%zu)", err, o.len);
    in.ptr = buf1;
    in.len = o.len;
    err = lvmps_bridge_value_decode_int(in, &v);
    CHECK(err == LV_OK && v == -42, "decode_int roundtrip (err=%u v=%lld)",
          err, (long long)v);

    o.buf = out;
    o.cap = 3u;
    err = lvmps_bridge_value_encode_bytes((lv_bytes_in){(const uint8_t *)"abc", 3u}, &o);
    CHECK(err == LV_E_ARENA_FULL && o.len == 8u,
          "encode_bytes short buffer required=8 (err=%u len=%zu)", err, o.len);
    o.buf = out;
    o.cap = sizeof(out);
    err = lvmps_bridge_value_encode_bytes((lv_bytes_in){(const uint8_t *)"abc", 3u}, &o);
    CHECK(err == LV_OK && o.len == 8u && out[0] == (uint8_t)LV_VALUE_BYTES &&
              out[1] == 3u && memcmp(out + 5, "abc", 3u) == 0,
          "encode_bytes success");
    {
        uint8_t dec[8];
        lv_bytes_out dout;
        memset(&dout, 0, sizeof(dout));
        dout.buf = dec;
        dout.cap = 2u;
        in.ptr = out;
        in.len = o.len;
        err = lvmps_bridge_value_decode_bytes(in, &dout);
        CHECK(err == LV_E_ARENA_FULL && dout.len == 3u,
              "decode_bytes short buffer required=3 (err=%u len=%zu)", err, dout.len);
        dout.buf = dec;
        dout.cap = sizeof(dec);
        err = lvmps_bridge_value_decode_bytes(in, &dout);
        CHECK(err == LV_OK && dout.len == 3u && memcmp(dec, "abc", 3u) == 0,
              "decode_bytes success");
    }
    /* wrong kind for decode helper */
    {
        lv_bytes_out iout;
        memset(&iout, 0, sizeof(iout));
        iout.buf = out;
        iout.cap = sizeof(out);
        err = lvmps_bridge_value_encode_int(1, &iout);
        in.ptr = out;
        in.len = iout.len;
        err = lvmps_bridge_value_decode_bytes(in, &o);
        CHECK(err == LV_E_TYPE_MISMATCH, "decode_bytes on INT must fail (err=%u)", err);
    }
}

static void test_value_malformed(void)
{
    uint8_t raw[128];
    lv_bytes_in in;
    lv_diag diag;
    uint32_t handles = 0u;
    lv_err err;

    /* empty */
    in.ptr = raw;
    in.len = 0u;
    err = lvmps_bridge_value_validate(in, NULL, &diag);
    CHECK(err == LV_E_TYPE_MISMATCH, "empty value rejected (err=%u)", err);

    /* trailing byte after INT */
    raw[0] = (uint8_t)LV_VALUE_INT;
    memset(raw + 1, 0, 9);
    in.ptr = raw;
    in.len = 10u;
    err = lvmps_bridge_value_validate(in, NULL, &diag);
    CHECK(err == LV_E_TYPE_MISMATCH, "trailing byte rejected (err=%u)", err);

    /* invalid bool payload */
    raw[0] = (uint8_t)LV_VALUE_BOOL;
    raw[1] = 2u;
    in.ptr = raw;
    in.len = 2u;
    err = lvmps_bridge_value_validate(in, NULL, &diag);
    CHECK(err == LV_E_TYPE_MISMATCH, "bool 2 rejected (err=%u)", err);

    /* invalid UTF-8 STRING (kind 7) */
    raw[0] = 7u;
    raw[1] = 2u;
    raw[2] = 0u;
    raw[3] = 0u;
    raw[4] = 0u;
    raw[5] = 0xFFu;
    raw[6] = 0xFEu;
    in.ptr = raw;
    in.len = 7u;
    err = lvmps_bridge_value_validate(in, NULL, &diag);
    CHECK(err == LV_E_TYPE_MISMATCH, "invalid UTF-8 string rejected (err=%u)", err);

    /* non-canonical map order: keys "b" then "a" */
    {
        buf b;
        memset(&b, 0, sizeof(b));
        put_u8(&b, (uint8_t)LV_VALUE_MAP);
        put_u32(&b, 2u);
        put_u8(&b, 7u);
        put_u32(&b, 1u);
        put_u8(&b, 'b');
        put_int(&b, 1);
        put_u8(&b, 7u);
        put_u32(&b, 1u);
        put_u8(&b, 'a');
        put_int(&b, 2);
        in.ptr = b.data;
        in.len = b.len;
        err = lvmps_bridge_value_validate(in, NULL, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH, "non-canonical map rejected (err=%u)", err);
        /* canonical order succeeds, duplicate key rejected */
    }
    {
        buf b;
        memset(&b, 0, sizeof(b));
        put_u8(&b, (uint8_t)LV_VALUE_MAP);
        put_u32(&b, 2u);
        put_u8(&b, 7u);
        put_u32(&b, 1u);
        put_u8(&b, 'a');
        put_int(&b, 2);
        put_u8(&b, 7u);
        put_u32(&b, 1u);
        put_u8(&b, 'a');
        put_int(&b, 3);
        in.ptr = b.data;
        in.len = b.len;
        err = lvmps_bridge_value_validate(in, NULL, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH, "duplicate map key rejected (err=%u)", err);
    }
    {
        buf b;
        memset(&b, 0, sizeof(b));
        put_u8(&b, (uint8_t)LV_VALUE_MAP);
        put_u32(&b, 1u);
        put_int(&b, 1); /* map key must be STRING */
        put_int(&b, 2);
        in.ptr = b.data;
        in.len = b.len;
        err = lvmps_bridge_value_validate(in, NULL, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH, "non-string map key rejected (err=%u)", err);
    }

    /* structurally invalid handle: zero resource_id */
    {
        lv_handle h = make_handle();
        buf b;
        memset(&b, 0, sizeof(b));
        h.resource_id = 0u;
        put_u8(&b, (uint8_t)LV_VALUE_HANDLE);
        put_handle(&b, &h);
        in.ptr = b.data;
        in.len = b.len;
        err = lvmps_bridge_value_validate(in, &handles, &diag);
        CHECK(err == LV_E_STALE_HANDLE && handles == 0u,
              "invalid handle rejected E_STALE_HANDLE (err=%u)", err);
    }
    /* valid handle count */
    {
        lv_handle h = make_handle();
        buf b;
        memset(&b, 0, sizeof(b));
        put_u8(&b, (uint8_t)LV_VALUE_LIST);
        put_u32(&b, 2u);
        put_u8(&b, (uint8_t)LV_VALUE_HANDLE);
        put_handle(&b, &h);
        put_u8(&b, (uint8_t)LV_VALUE_HANDLE);
        put_handle(&b, &h);
        in.ptr = b.data;
        in.len = b.len;
        err = lvmps_bridge_value_validate(in, &handles, &diag);
        CHECK(err == LV_OK && handles == 2u,
              "list of two handles validated (err=%u handles=%u)", err, handles);
    }
    /* deeply nested list beyond depth limit */
    {
        buf b;
        uint32_t i;
        memset(&b, 0, sizeof(b));
        for (i = 0u; i < 40u; ++i) {
            put_u8(&b, (uint8_t)LV_VALUE_LIST);
            put_u32(&b, 1u);
        }
        put_int(&b, 1);
        in.ptr = b.data;
        in.len = b.len;
        err = lvmps_bridge_value_validate(in, NULL, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH, "over-depth value rejected (err=%u)", err);
    }
    /* truncated bytes payload */
    {
        raw[0] = (uint8_t)LV_VALUE_BYTES;
        raw[1] = 10u;
        raw[2] = 0u;
        raw[3] = 0u;
        raw[4] = 0u;
        in.ptr = raw;
        in.len = 5u;
        err = lvmps_bridge_value_validate(in, NULL, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH, "truncated bytes rejected (err=%u)", err);
    }
}

static void test_identity_lifecycle(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_c_identity_v1();
    uint8_t argbuf[16];
    uint8_t outbuf[32];
    lv_bridge_result res;
    lv_bridge_call call;
    lv_err err;

    CHECK(ops != NULL, "C identity ops exist");
    if (ops == NULL) {
        return;
    }
    CHECK(ops->api_version == LVMPS_BRIDGE_API_VERSION, "api version");
    CHECK(ops->language == (uint32_t)LV_BRIDGE_LANGUAGE_C, "language C");
    CHECK(ops->path_class == (uint32_t)LV_BRIDGE_FAST, "C path is FAST");
    CHECK(ops->bridge_id != NULL &&
              strcmp(ops->bridge_id, "bridge.c.identity") == 0,
          "bridge_id");
    CHECK(ops->bridge_id_hash ==
              lvmps_fnv1a64(ops->bridge_id, strlen(ops->bridge_id)),
          "bridge_id_hash matches FNV");
    CHECK(ops->version == 1u && ops->init != NULL && ops->invoke != NULL &&
              ops->fini != NULL,
          "ops fields");

    /* invoke before init -> E_NOT_READY */
    memset(&res, 0, sizeof(res));
    call = make_call(NULL, 0u, 0u);
    outbuf[0] = 0xAAu;
    res.out.buf = outbuf;
    res.out.cap = sizeof(outbuf);
    err = ops->invoke(ops->ctx, &call, &res);
    CHECK(err == LV_E_NOT_READY && res.status == LV_E_NOT_READY,
          "invoke before init rejected (err=%u)", err);

    err = ops->init(ops->ctx);
    CHECK(err == LV_OK, "init OK (err=%u)", err);
    err = ops->init(ops->ctx);
    CHECK(err == LV_E_NOT_READY, "double init rejected (err=%u)", err);

    /* valid identity call: INT echo */
    {
        lv_bytes_out enc;
        memset(&enc, 0, sizeof(enc));
        enc.buf = argbuf;
        enc.cap = sizeof(argbuf);
        err = lvmps_bridge_value_encode_int(123456789, &enc);
        CHECK(err == LV_OK, "encode arg int");
        call = make_call(argbuf, enc.len, (uint32_t)LVMPS_CODEC_VERSION);
        memset(&res, 0, sizeof(res));
        memset(outbuf, 0x5A, sizeof(outbuf));
        res.out.buf = outbuf;
        res.out.cap = 4u; /* too small */
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_E_ARENA_FULL && res.status == LV_E_ARENA_FULL &&
                  res.reason == LV_REASON_CAPACITY && res.out.len == enc.len,
              "short writeback reports ARENA_FULL required (err=%u len=%zu)",
              err, res.out.len);
        CHECK(outbuf[0] == 0x5Au && outbuf[1] == 0x5Au && outbuf[2] == 0x5Au &&
                  outbuf[3] == 0x5Au,
              "short writeback must not write partial output");
        res.out.buf = outbuf;
        res.out.cap = sizeof(outbuf);
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_OK && res.status == LV_OK && res.out.len == enc.len &&
                  memcmp(outbuf, argbuf, enc.len) == 0,
              "identity echo exact (err=%u len=%zu)", err, res.out.len);
    }
    /* malformed args reject with named reason */
    {
        uint8_t bad[2] = {0x00u, 0x01u};
        call = make_call(bad, sizeof(bad), (uint32_t)LVMPS_CODEC_VERSION);
        memset(&res, 0, sizeof(res));
        res.out.buf = outbuf;
        res.out.cap = sizeof(outbuf);
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_E_TYPE_MISMATCH && res.reason == LV_REASON_TYPE_MISMATCH,
              "malformed args rejected (err=%u reason=%u)", err, res.reason);
    }
    /* codec version mismatch */
    {
        call = make_call(NULL, 0u, 0u);
        call.codec_version = LVMPS_CODEC_VERSION + 1u;
        memset(&res, 0, sizeof(res));
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_E_TYPE_MISMATCH &&
                  res.reason == LV_REASON_ABI_INCOMPATIBLE,
              "codec mismatch rejected (err=%u reason=%u)", err, res.reason);
    }
    /* empty args with non-zero args_codec */
    {
        call = make_call(NULL, 0u, (uint32_t)LVMPS_CODEC_VERSION);
        memset(&res, 0, sizeof(res));
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_E_TYPE_MISMATCH, "empty args codec mismatch (err=%u)", err);
    }
    /* invalid shape */
    {
        call = make_call(NULL, 0u, 0u);
        call.op.sequence = 0u;
        memset(&res, 0, sizeof(res));
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_E_INTERNAL, "invalid op id rejected (err=%u)", err);
    }
    /* target mode laundering rejected */
    {
        lv_handle h = make_handle();
        call = make_call(NULL, 0u, 0u);
        h.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        call.mode = (uint32_t)LV_MODE_RESTRICTED;
        call.target = h;
        memset(&res, 0, sizeof(res));
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_E_OUT_OF_SCOPE && res.reason == LV_REASON_MODE_VIOLATION,
              "target mode mismatch rejected (err=%u reason=%u)", err, res.reason);
    }
    /* unknown entry */
    {
        call = make_call(NULL, 0u, 0u);
        call.entry = "other";
        memset(&res, 0, sizeof(res));
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_E_TYPE_MISMATCH, "unknown entry rejected (err=%u)", err);
    }
    /* empty args echo: out.len 0 */
    {
        call = make_call(NULL, 0u, 0u);
        memset(&res, 0, sizeof(res));
        res.out.buf = outbuf;
        res.out.cap = 0u;
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_OK && res.out.len == 0u, "empty identity echo (err=%u)", err);
    }

    err = ops->fini(ops->ctx);
    CHECK(err == LV_OK, "fini OK (err=%u)", err);
    memset(&res, 0, sizeof(res));
    err = ops->invoke(ops->ctx, &call, &res);
    CHECK(err == LV_E_NOT_READY, "invoke after fini rejected (err=%u)", err);
    err = ops->fini(ops->ctx);
    CHECK(err == LV_OK, "fini is idempotent on detached session (err=%u)", err);
}

static void test_identity_handles(void)
{
    const lv_bridge_ops *ops = lvmps_bridge_c_identity_v1();
    lv_handle h = make_handle();
    uint8_t outbuf[256];
    lv_bridge_result res;
    lv_bridge_call call;
    lv_bridge_stats stats;
    buf b;
    lv_err err;

    CHECK(ops != NULL && ops->init(ops->ctx) == LV_OK, "init for handle test");
    memset(&b, 0, sizeof(b));
    put_u8(&b, (uint8_t)LV_VALUE_LIST);
    put_u32(&b, 3u);
    put_u8(&b, (uint8_t)LV_VALUE_HANDLE);
    put_handle(&b, &h);
    put_u8(&b, (uint8_t)LV_VALUE_HANDLE);
    put_handle(&b, &h);
    put_int(&b, 5);
    call = make_call(b.data, b.len, (uint32_t)LVMPS_CODEC_VERSION);
    memset(&res, 0, sizeof(res));
    res.out.buf = outbuf;
    res.out.cap = sizeof(outbuf);
    err = ops->invoke(ops->ctx, &call, &res);
    CHECK(err == LV_OK && res.out.len == b.len &&
              memcmp(outbuf, b.data, b.len) == 0,
          "identity with two handles (err=%u len=%zu)", err, res.out.len);
    memset(&stats, 0, sizeof(stats));
    err = lvmps_bridge_session_stats(ops, &stats);
    CHECK(err == LV_OK && stats.outstanding_handles == 0u &&
              stats.inbound_handles == 2u && stats.outbound_handles == 2u,
          "handle account balanced (outstanding=%u in=%llu out=%llu)",
          stats.outstanding_handles, (unsigned long long)stats.inbound_handles,
          (unsigned long long)stats.outbound_handles);

    /* invalid handle in args -> E_STALE_HANDLE and no account change */
    {
        lv_handle bad = make_handle();
        buf bb;
        bad.issuance_domain = 0u;
        memset(&bb, 0, sizeof(bb));
        put_u8(&bb, (uint8_t)LV_VALUE_HANDLE);
        put_handle(&bb, &bad);
        call = make_call(bb.data, bb.len, (uint32_t)LVMPS_CODEC_VERSION);
        memset(&res, 0, sizeof(res));
        res.out.buf = outbuf;
        res.out.cap = sizeof(outbuf);
        err = ops->invoke(ops->ctx, &call, &res);
        CHECK(err == LV_E_STALE_HANDLE && res.reason == LV_REASON_HANDLE_STALE,
              "invalid handle in args rejected (err=%u)", err);
    }
    memset(&stats, 0, sizeof(stats));
    (void)lvmps_bridge_session_stats(ops, &stats);
    CHECK(stats.outstanding_handles == 0u && stats.inbound_handles == 2u,
          "failed call leaves handle account unchanged");
    (void)ops->fini(ops->ctx);
}

static void test_identity_sessions(void)
{
    lv_bridge_ops *ops = NULL;
    uint8_t argbuf[16];
    uint8_t outbuf[16];
    lv_bytes_out enc;
    lv_bridge_result res;
    lv_bridge_call call;
    lv_err err;

    err = lvmps_bridge_c_session_open(&ops);
    CHECK(err == LV_OK && ops != NULL, "session open (err=%u)", err);
    if (err != LV_OK || ops == NULL) {
        return;
    }
    err = lvmps_bridge_c_session_close(ops);
    CHECK(err == LV_OK, "close unused session OK (err=%u)", err);

    err = lvmps_bridge_c_session_open(&ops);
    CHECK(err == LV_OK, "session reopen (err=%u)", err);
    err = ops->init(ops->ctx);
    CHECK(err == LV_OK, "session init (err=%u)", err);
    err = lvmps_bridge_c_session_close(ops);
    CHECK(err == LV_E_NOT_READY, "close active session rejected (err=%u)", err);

    memset(&enc, 0, sizeof(enc));
    enc.buf = argbuf;
    enc.cap = sizeof(argbuf);
    err = lvmps_bridge_value_encode_int(9, &enc);
    call = make_call(argbuf, enc.len, (uint32_t)LVMPS_CODEC_VERSION);
    memset(&res, 0, sizeof(res));
    res.out.buf = outbuf;
    res.out.cap = sizeof(outbuf);
    err = ops->invoke(ops->ctx, &call, &res);
    CHECK(err == LV_OK && res.out.len == enc.len, "session invoke echo");
    err = ops->fini(ops->ctx);
    CHECK(err == LV_OK, "session fini (err=%u)", err);
    err = lvmps_bridge_c_session_close(ops);
    CHECK(err == LV_OK, "session close after fini (err=%u)", err);
}

int main(void)
{
    test_helpers();
    test_value_malformed();
    test_identity_lifecycle();
    test_identity_handles();
    test_identity_sessions();
    (void)printf("m7 bridge C identity/value checks: %d checks, %d failed\n",
                 g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}

/* M7V P04: bridge values, complete 48-byte handle identity, handle account.
 *
 * Oracle O3. Independent wire encoder (no implementation encoder reused);
 * compares C identity bridge and Python echo byte-for-byte; malformed and
 * over-limit inputs rejected with zero output; handles distinct by all 48
 * bytes; duplicate/stashed/unheld outputs rejected; lv_mps.Handle read-only.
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
static uint8_t g_arg[32768];
static uint8_t g_out[32768];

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

static bool canary_ok(const uint8_t *out, size_t n)
{
    for (size_t i = 0u; i < n; ++i) {
        if (out[i] != 0xAAu) {
            return false;
        }
    }
    return true;
}

static lv_err py_call(lv_bridge_ops *py, const char *fn, const uint8_t *args,
                      size_t n, uint32_t mode, lv_bridge_result *res,
                      uint8_t *out, size_t cap)
{
    char entry[512];

    (void)snprintf(entry, sizeof(entry), "call:m7v_py_calls:%s", fn);
    memset(out, 0xAA, cap);
    return m7v_invoke(py, res, out, cap, entry, args, n, 0u, mode, NULL);
}

static lv_err c_call(lv_bridge_ops *cp, const uint8_t *args, size_t n,
                     uint32_t mode, lv_bridge_result *res, uint8_t *out,
                     size_t cap)
{
    memset(out, 0xAA, cap);
    /* C identity entry names are an implementation fact ("identity"/"c"); see
     * report observation on undocumented entry naming. */
    return m7v_invoke(cp, res, out, cap, "identity", args, n, 0u, mode, NULL);
}

/* Value must echo identically through both bridges. */
static void expect_echo(m7v_ctx *ctx, const char *name, lv_bridge_ops *py,
                        lv_bridge_ops *cp, const uint8_t *args, size_t n,
                        uint32_t mode)
{
    lv_bridge_result rp, rc;
    lv_err ep = py_call(py, "echo", args, n, mode, &rp, g_out, n + 16u);
    bool py_ok = ep == LV_OK && rp.out.len == n && memcmp(g_out, args, n) == 0 &&
                 canary_ok(g_out + n, 16u);
    lv_err ec = c_call(cp, args, n, mode, &rc, g_out, n + 16u);
    bool c_ok = ec == LV_OK && rc.out.len == n && memcmp(g_out, args, n) == 0 &&
                canary_ok(g_out + n, 16u);
    m7v_check(ctx, name, py_ok && c_ok,
              "py err=%s len=%zu c err=%s len=%zu", m7v_errname(ep), rp.out.len,
              m7v_errname(ec), rc.out.len);
}

/* Malformed / over-limit input must be rejected with zero output by both. */
static void expect_reject(m7v_ctx *ctx, const char *name, lv_bridge_ops *py,
                          lv_bridge_ops *cp, const uint8_t *args, size_t n,
                          lv_err want)
{
    lv_bridge_result rp, rc;
    lv_err ep;
    lv_err ec;
    size_t out_cap = 64u;

    m7v_trace_reset(g_trace);
    ep = py_call(py, "echo", args, n, (uint32_t)LV_MODE_RESTRICTED, &rp, g_out,
                 out_cap);
    {
        bool py_ok = ep == want && rp.status == want && rp.out.len == 0u &&
                     canary_ok(g_out, out_cap) &&
                     m7v_trace_len(g_trace) == 0;
        ec = c_call(cp, args, n, (uint32_t)LV_MODE_RESTRICTED, &rc, g_out,
                    out_cap);
        {
            bool c_ok = ec == want && rc.status == want && rc.out.len == 0u &&
                        canary_ok(g_out, out_cap);
            m7v_check(ctx, name, py_ok && c_ok,
                      "want %s: py err=%s len=%zu trace=%d | c err=%s len=%zu",
                      m7v_errname(want), m7v_errname(ep), rp.out.len,
                      m7v_trace_len(g_trace), m7v_errname(ec), rc.out.len);
        }
    }
}

static void build_vec_handle(m7v_buf *b, const lv_handle *h)
{
    m7v_put_handle(b, h);
}

int main(void)
{
    m7v_ctx ctx;
    lv_bridge_ops *py = NULL;
    const lv_bridge_ops *cdef;
    lv_bridge_stats st;
    lv_err err;
    lv_bridge_result res;
    m7v_buf b;
    uint8_t wire[48];
    lv_handle h[9];
    uint8_t wlist[32768];
    m7v_buf wb;

    m7v_init(&ctx, "M7-P04", "real-abi");
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7v-p04-%ld.trace", (long)getpid());
    (void)snprintf(g_knob, sizeof(g_knob), "/var/tmp/m7v-p04-%ld.knob", (long)getpid());
    m7v_trace_reset(g_trace);
    m7v_knob_clear(g_knob);
    m7v_probe_env(g_trace, g_knob);

    /* C identity bridge is FAST and must not initialize CPython. */
    cdef = lvmps_bridge_c_identity_v1();
    m7v_check(&ctx, "C identity bridge: C/FAST identity",
              cdef != NULL && cdef->api_version == LVMPS_BRIDGE_API_VERSION &&
                  cdef->language == (uint32_t)LV_BRIDGE_LANGUAGE_C &&
                  cdef->path_class == (uint32_t)LV_BRIDGE_FAST,
              "lang=%u path=%u", cdef != NULL ? cdef->language : 0u,
              cdef != NULL ? cdef->path_class : 0u);
    err = cdef != NULL ? cdef->init(cdef->ctx) : LV_E_INTERNAL;
    m7v_check(&ctx, "C identity bridge init", err == LV_OK, "err=%s", m7v_errname(err));
    m7v_buf_init(&b, g_arg, sizeof(g_arg));
    m7v_put_int(&b, -9876543210LL);
    err = c_call((lv_bridge_ops *)cdef, g_arg, b.len, (uint32_t)LV_MODE_RESTRICTED,
                 &res, g_out, sizeof(g_out));
    m7v_check(&ctx, "C identity echo INT without CPython",
              err == LV_OK && res.out.len == b.len && memcmp(g_out, g_arg, b.len) == 0 &&
                  Py_IsInitialized() == 0,
              "err=%s len=%zu PyInit=%d", m7v_errname(err), res.out.len,
              Py_IsInitialized());
    /* Python bridge session. */
    err = lvmps_bridge_python_session_open(&py);
    if (err == LV_OK) {
        err = py->init(py->ctx);
    }
    m7v_check(&ctx, "python session init", err == LV_OK && py != NULL,
              "err=%s", m7v_errname(err));
    if (py == NULL || err != LV_OK) {
        return 1;
    }
    (void)cdef;

    /* ---- well-formed values (kind 0..7) through both bridges ---- */
    {
        lv_bridge_ops *cp = (lv_bridge_ops *)cdef;

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_none(&b);
        expect_echo(&ctx, "value NONE echo (py+C, independent wire)", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_bytes(&b, (const uint8_t *)"", 0u);
        expect_echo(&ctx, "value BYTES empty", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);

        {
            static const uint8_t raw[6] = {0x00u, 0xFFu, 0x01u, 0x00u, 0x7Fu, 0x80u};
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_bytes(&b, raw, sizeof(raw));
            expect_echo(&ctx, "value BYTES binary with NUL/FF", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);
        }
        {
            static const int64_t ints[5] = {INT64_MIN, INT64_MAX, -1, 0, 1};
            for (int i = 0; i < 5; ++i) {
                char nm[64];
                m7v_buf_init(&b, g_arg, sizeof(g_arg));
                m7v_put_int(&b, ints[i]);
                (void)snprintf(nm, sizeof(nm), "value INT bound %d", i);
                expect_echo(&ctx, nm, py, cp, g_arg, b.len, LV_MODE_RESTRICTED);
            }
        }
        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_bool(&b, false);
        expect_echo(&ctx, "value BOOL false", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);
        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_bool(&b, true);
        expect_echo(&ctx, "value BOOL true", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);
        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_string(&b, "");
        expect_echo(&ctx, "value STRING empty", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);
        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_string(&b, "m7v-\xE4\xB8\xAD\xE6\x96\x87-\xF0\x9F\x99\x82");
        expect_echo(&ctx, "value STRING multi-byte UTF-8", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);
        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_string(&b, "bytes-vs-string");
        {
            /* BYTES with the same payload must keep its own kind. */
            size_t slen = b.len;
            m7v_buf_init(&wb, wlist, sizeof(wlist));
            m7v_put_bytes(&wb, g_arg + 5u, slen - 5u);
            m7v_check(&ctx, "oracle: BYTES and STRING encodings differ",
                      slen != wb.len || memcmp(g_arg, wlist, slen) != 0,
                      "string_len=%zu bytes_len=%zu", slen, wb.len);
        }
        expect_echo(&ctx, "value STRING ascii", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_u8(&b, (uint32_t)LV_VALUE_LIST);
        m7v_put_u32(&b, 0u);
        expect_echo(&ctx, "value LIST empty", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_u8(&b, (uint32_t)LV_VALUE_LIST);
        m7v_put_u32(&b, 6u);
        m7v_put_none(&b);
        m7v_put_bool(&b, true);
        m7v_put_int(&b, -42);
        m7v_put_u8(&b, (uint32_t)LV_VALUE_LIST);
        m7v_put_u32(&b, 1u);
        m7v_put_int(&b, 7);
        m7v_put_string(&b, "nested");
        m7v_put_bytes(&b, (const uint8_t *)"raw", 3u);
        expect_echo(&ctx, "value LIST nested mixed", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_u8(&b, (uint32_t)LV_VALUE_MAP);
        m7v_put_u32(&b, 0u);
        expect_echo(&ctx, "value MAP empty", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_u8(&b, (uint32_t)LV_VALUE_MAP);
        m7v_put_u32(&b, 3u);
        m7v_put_string(&b, "a");
        m7v_put_none(&b);
        m7v_put_string(&b, "b");
        m7v_put_int(&b, 2);
        m7v_put_string(&b, "zz");
        m7v_put_bool(&b, true);
        expect_echo(&ctx, "value MAP canonical ascending keys", py, cp, g_arg, b.len, LV_MODE_RESTRICTED);

        /* ---- malformed / over-limit values ---- */
        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_int(&b, 1);
        m7v_put_u8(&b, 0u);
        expect_reject(&ctx, "reject trailing byte after value", py, cp, g_arg, b.len, LV_E_TYPE_MISMATCH);

        g_arg[0] = (uint8_t)LV_VALUE_INT;
        g_arg[1] = 0x01u;
        expect_reject(&ctx, "reject truncated INT", py, cp, g_arg, 2u, LV_E_TYPE_MISMATCH);

        g_arg[0] = 8u;
        expect_reject(&ctx, "reject unknown value kind 8", py, cp, g_arg, 1u, LV_E_TYPE_MISMATCH);

        g_arg[0] = (uint8_t)LV_VALUE_BOOL;
        g_arg[1] = 2u;
        expect_reject(&ctx, "reject BOOL byte 2", py, cp, g_arg, 2u, LV_E_TYPE_MISMATCH);

        g_arg[0] = 7u;
        g_arg[1] = 2u;
        g_arg[2] = g_arg[3] = g_arg[4] = g_arg[5] = 0u;
        g_arg[6] = 0xC3u;
        g_arg[7] = 0x28u;
        expect_reject(&ctx, "reject invalid UTF-8 STRING", py, cp, g_arg, 8u, LV_E_TYPE_MISMATCH);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_u8(&b, (uint32_t)LV_VALUE_MAP);
        m7v_put_u32(&b, 2u);
        m7v_put_string(&b, "b");
        m7v_put_int(&b, 1);
        m7v_put_string(&b, "a");
        m7v_put_int(&b, 2);
        expect_reject(&ctx, "reject non-canonical MAP order", py, cp, g_arg, b.len, LV_E_TYPE_MISMATCH);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_u8(&b, (uint32_t)LV_VALUE_MAP);
        m7v_put_u32(&b, 2u);
        m7v_put_string(&b, "a");
        m7v_put_int(&b, 1);
        m7v_put_string(&b, "a");
        m7v_put_int(&b, 2);
        expect_reject(&ctx, "reject duplicate MAP key", py, cp, g_arg, b.len, LV_E_TYPE_MISMATCH);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_u8(&b, (uint32_t)LV_VALUE_MAP);
        m7v_put_u32(&b, 1u);
        m7v_put_int(&b, 1);
        expect_reject(&ctx, "reject non-STRING MAP key", py, cp, g_arg, b.len, LV_E_TYPE_MISMATCH);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_u8(&b, (uint32_t)LV_VALUE_LIST);
        m7v_put_u32(&b, 4097u);
        expect_reject(&ctx, "reject LIST count 4097 over limit", py, cp, g_arg, b.len, LV_E_ARENA_FULL);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_u8(&b, (uint32_t)LV_VALUE_MAP);
        m7v_put_u32(&b, 1025u);
        expect_reject(&ctx, "reject MAP count 1025 over limit", py, cp, g_arg, b.len, LV_E_ARENA_FULL);

        m7v_buf_init(&b, g_arg, sizeof(g_arg));
        m7v_put_u8(&b, (uint32_t)LV_VALUE_BYTES);
        m7v_put_u32(&b, 4u * 1024u * 1024u + 1u);
        expect_reject(&ctx, "reject BYTES length > 4MiB", py, cp, g_arg, b.len, LV_E_ARENA_FULL);

        /* ---- bad handle fields -> E_STALE_HANDLE ---- */
        {
            lv_handle bad;
            struct { const char *name; lv_handle h; } cases[8];
            cases[0].name = "domain=0";
            bad = m7v_handle_base(); bad.issuance_domain = 0u; cases[0].h = bad;
            cases[1].name = "boot=0";
            bad = m7v_handle_base(); bad.boot_generation = 0u; cases[1].h = bad;
            cases[2].name = "resource=0";
            bad = m7v_handle_base(); bad.resource_id = 0u; cases[2].h = bad;
            cases[3].name = "generation=0";
            bad = m7v_handle_base(); bad.generation = 0u; cases[3].h = bad;
            cases[4].name = "type=0";
            bad = m7v_handle_base(); bad.type = 0u; cases[4].h = bad;
            cases[5].name = "mode=2";
            bad = m7v_handle_base(); bad.mode = 2u; cases[5].h = bad;
            cases[6].name = "flags=reserved";
            bad = m7v_handle_base(); bad.flags = 2u; cases[6].h = bad;
            cases[7].name = "flags=0x80000000";
            bad = m7v_handle_base(); bad.flags = 0x80000000u; cases[7].h = bad;
            for (int i = 0; i < 8; ++i) {
                char nm[96];
                m7v_buf_init(&b, g_arg, sizeof(g_arg));
                build_vec_handle(&b, &cases[i].h);
                (void)snprintf(nm, sizeof(nm), "reject malformed handle %s", cases[i].name);
                expect_reject(&ctx, nm, py, cp, g_arg, b.len, LV_E_STALE_HANDLE);
            }
        }

        /* ---- too many handles in one value (257) ---- */
        {
            lv_handle hb = m7v_handle_base();
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_u8(&b, (uint32_t)LV_VALUE_LIST);
            m7v_put_u32(&b, 257u);
            for (int i = 0; i < 257; ++i) {
                m7v_put_handle(&b, &hb);
            }
            expect_reject(&ctx, "reject LIST with 257 handles (max 256)", py, cp, g_arg, b.len, LV_E_ARENA_FULL);
        }

        /* ---- full 48-byte identity: single-field differences ---- */
        h[0] = m7v_handle_base();
        h[1] = h[0]; h[1].issuance_domain += 1u;
        h[2] = h[0]; h[2].boot_generation += 1u;
        h[3] = h[0]; h[3].pool_epoch += 1u;
        h[4] = h[0]; h[4].resource_id += 1u;
        h[5] = h[0]; h[5].generation += 1u;
        h[6] = h[0]; h[6].type += 1u;
        h[7] = h[0]; h[7].mode = (uint32_t)LV_MODE_UNRESTRICTED;
        h[8] = h[0]; h[8].flags = (uint32_t)LV_HANDLE_FLAG_DERIVED;
        m7v_encode_handle(&h[0], wire);
        {
            bool distinct = true;
            for (int i = 1; i < 9; ++i) {
                uint8_t wi[48];
                m7v_encode_handle(&h[i], wi);
                if (memcmp(wi, wire, 48u) == 0) {
                    distinct = false;
                }
            }
            m7v_check(&ctx, "oracle: 8 single-field variations give distinct 48B identities",
                      distinct, "wire[0]=%02x%02x%02x%02x", wire[0], wire[1], wire[2], wire[3]);
        }
        for (int i = 0; i < 9; ++i) {
            char nm[64];
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_handle(&b, &h[i]);
            (void)snprintf(nm, sizeof(nm), "handle identity echo variant %d", i);
            expect_echo(&ctx, nm, py, cp, g_arg, b.len,
                        i == 7 ? LV_MODE_UNRESTRICTED : LV_MODE_RESTRICTED);
        }
        /* Python-side Handle object semantics. */
        {
            int64_t got = 0;
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_handle(&b, &h[0]);
            m7v_trace_reset(g_trace);
            err = py_call(py, "handle_probe", g_arg, b.len, LV_MODE_RESTRICTED,
                          &res, g_out, sizeof(g_out));
            got = out_int(g_out, res.out.len);
            m7v_check(&ctx, "lv_mps.Handle: non-constructible, readonly, eq, no dict",
                      err == LV_OK && (got & 79) == 79,
                      "err=%s bits=%lld (want ctor|type|setattr|eq|nodict=79)",
                      m7v_errname(err), (long long)got);
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_handle(&b, &h[6]);
            err = py_call(py, "handle_probe", g_arg, b.len, LV_MODE_RESTRICTED,
                          &res, g_out, sizeof(g_out));
            got = out_int(g_out, res.out.len);
            m7v_check(&ctx, "Handle equality/hash by full identity (type differs)",
                      err == LV_OK && (got & 127) == 127,
                      "err=%s bits=%lld (want 127)", m7v_errname(err), (long long)got);
        }

        /* ---- handle account: held occurrences per call ---- */
        {
            /* swap [H0,H6] -> [H6,H0] */
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_u8(&b, (uint32_t)LV_VALUE_LIST);
            m7v_put_u32(&b, 2u);
            m7v_put_handle(&b, &h[0]);
            m7v_put_handle(&b, &h[6]);
            m7v_buf_init(&wb, wlist, sizeof(wlist));
            m7v_put_u8(&wb, (uint32_t)LV_VALUE_LIST);
            m7v_put_u32(&wb, 2u);
            m7v_put_handle(&wb, &h[6]);
            m7v_put_handle(&wb, &h[0]);
            err = py_call(py, "swap_handles", g_arg, b.len, LV_MODE_RESTRICTED,
                          &res, g_out, sizeof(g_out));
            m7v_check(&ctx, "handle swap: [H0,H6] -> [H6,H0] allowed (full identity)",
                      err == LV_OK && res.out.len == wb.len &&
                          memcmp(g_out, wlist, wb.len) == 0,
                      "err=%s len=%zu want=%zu", m7v_errname(err), res.out.len, wb.len);

            /* one inbound occurrence, two outbound occurrences -> rejected */
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_handle(&b, &h[0]);
            m7v_trace_reset(g_trace);
            err = py_call(py, "duplicate_handle", g_arg, b.len,
                          LV_MODE_RESTRICTED, &res, g_out, sizeof(g_out));
            m7v_check(&ctx, "handle duplicate output (1 held -> 2 emitted) rejected E_STALE_HANDLE",
                      err == LV_E_STALE_HANDLE && res.out.len == 0u &&
                          canary_ok(g_out, sizeof(g_out)) &&
                          (res.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
                          m7v_trace_count(g_trace, "py_call") == 1,
                      "err=%s len=%zu flags=0x%x trace=%d", m7v_errname(err),
                      res.out.len, res.flags, m7v_trace_count(g_trace, "py_call"));

            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_u8(&b, (uint32_t)LV_VALUE_LIST);
            m7v_put_u32(&b, 1u);
            m7v_put_handle(&b, &h[0]);
            err = py_call(py, "duplicate_handles", g_arg, b.len,
                          LV_MODE_RESTRICTED, &res, g_out, sizeof(g_out));
            m7v_check(&ctx, "handle duplicate inside LIST (1 held -> 2 emitted) rejected",
                      err == LV_E_STALE_HANDLE && res.out.len == 0u &&
                          canary_ok(g_out, sizeof(g_out)),
                      "err=%s len=%zu", m7v_errname(err), res.out.len);

            /* two inbound occurrences, two outbound occurrences -> allowed */
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_u8(&b, (uint32_t)LV_VALUE_LIST);
            m7v_put_u32(&b, 2u);
            m7v_put_handle(&b, &h[0]);
            m7v_put_handle(&b, &h[0]);
            err = py_call(py, "duplicate_handles", g_arg, b.len,
                          LV_MODE_RESTRICTED, &res, g_out, sizeof(g_out));
            m7v_check(&ctx, "handle duplicate output allowed when held twice",
                      err == LV_OK && res.out.len == b.len &&
                          memcmp(g_out, g_arg, b.len) == 0,
                      "err=%s len=%zu", m7v_errname(err), res.out.len);

            /* unused holds are still released at call end */
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_u8(&b, (uint32_t)LV_VALUE_LIST);
            m7v_put_u32(&b, 2u);
            m7v_put_handle(&b, &h[0]);
            m7v_put_handle(&b, &h[6]);
            m7v_buf_init(&wb, wlist, sizeof(wlist));
            m7v_put_handle(&wb, &h[0]);
            err = py_call(py, "alias_handles", g_arg, b.len, LV_MODE_RESTRICTED,
                          &res, g_out, sizeof(g_out));
            m7v_check(&ctx, "handle unused inbound occurrence released (out=H0)",
                      err == LV_OK && res.out.len == wb.len &&
                          memcmp(g_out, wlist, wb.len) == 0,
                      "err=%s len=%zu want=%zu", m7v_errname(err), res.out.len, wb.len);

            /* stash H0 in a call, then emit it in a later call where only H6 is
             * held: full-identity match required (same resource_id/generation). */
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_handle(&b, &h[0]);
            err = py_call(py, "stash_handle", g_arg, b.len, LV_MODE_RESTRICTED,
                          &res, g_out, sizeof(g_out));
            m7v_check(&ctx, "stash handle in call 1",
                      err == LV_OK && res.out.len == b.len &&
                          memcmp(g_out, g_arg, b.len) == 0,
                      "err=%s len=%zu", m7v_errname(err), res.out.len);

            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_handle(&b, &h[6]);
            m7v_trace_reset(g_trace);
            err = py_call(py, "stash_return", g_arg, b.len, LV_MODE_RESTRICTED,
                          &res, g_out, sizeof(g_out));
            m7v_check(&ctx, "stashed handle from earlier call rejected in later call (E_STALE_HANDLE+EFFECT_UNKNOWN, zero output)",
                      err == LV_E_STALE_HANDLE && res.out.len == 0u &&
                          canary_ok(g_out, sizeof(g_out)) &&
                          (res.flags & (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
                          m7v_trace_count(g_trace, "py_call") == 1,
                      "err=%s len=%zu flags=0x%x trace=%d", m7v_errname(err),
                      res.out.len, res.flags, m7v_trace_count(g_trace, "py_call"));

            /* same stored handle is allowed when H0 is held again in this call */
            m7v_buf_init(&b, g_arg, sizeof(g_arg));
            m7v_put_handle(&b, &h[0]);
            err = py_call(py, "stash_return", g_arg, b.len, LV_MODE_RESTRICTED,
                          &res, g_out, sizeof(g_out));
            m7v_check(&ctx, "stash replay allowed when H0 is held again",
                      err == LV_OK && res.out.len == b.len &&
                          memcmp(g_out, g_arg, b.len) == 0,
                      "err=%s len=%zu", m7v_errname(err), res.out.len);
        }

        err = lvmps_bridge_session_stats(py, &st);
        m7v_check(&ctx, "handle account clean: outstanding=0, inflight=0",
                  err == LV_OK && st.outstanding_handles == 0u && st.inflight == 0u,
                  "outstanding=%u inflight=%u stale=%llu",
                  st.outstanding_handles, st.inflight,
                  (unsigned long long)st.handle_stale);
        m7v_check(&ctx, "handle_stale statistics recorded", st.handle_stale >= 3u,
                  "handle_stale=%llu", (unsigned long long)st.handle_stale);

        err = cp->fini(cp->ctx);
        m7v_check(&ctx, "C identity fini after echoes", err == LV_OK, "err=%s",
                  m7v_errname(err));
    }

    err = py->fini(py->ctx);
    m7v_check(&ctx, "python session fini", err == LV_OK, "err=%s", m7v_errname(err));
    (void)lvmps_bridge_python_session_close(py);
    (void)unlink(g_trace);
    (void)unlink(g_knob);
    return m7v_finish(&ctx);
}

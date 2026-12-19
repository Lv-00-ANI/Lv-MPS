/* M7V independent verification helpers. ASCII-only. */
#include "m7v_helpers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------ encoder */

void m7v_buf_init(m7v_buf *b, uint8_t *mem, size_t cap)
{
    if (b == NULL) {
        return;
    }
    b->p = mem;
    b->len = 0u;
    b->cap = cap;
    b->overflow = false;
}

void m7v_put_u8(m7v_buf *b, uint32_t v)
{
    if (b == NULL || b->overflow) {
        return;
    }
    if (b->len + 1u > b->cap) {
        b->overflow = true;
        return;
    }
    b->p[b->len++] = (uint8_t)(v & 0xFFu);
}

void m7v_put_u32(m7v_buf *b, uint32_t v)
{
    unsigned i;

    for (i = 0u; i < 4u; ++i) {
        m7v_put_u8(b, (v >> (8u * i)) & 0xFFu);
    }
}

void m7v_put_u64(m7v_buf *b, uint64_t v)
{
    unsigned i;

    for (i = 0u; i < 8u; ++i) {
        m7v_put_u8(b, (uint32_t)((v >> (8u * i)) & 0xFFu));
    }
}

void m7v_put_raw(m7v_buf *b, const uint8_t *d, size_t n)
{
    if (b == NULL || b->overflow) {
        return;
    }
    if (b->len + n > b->cap) {
        b->overflow = true;
        return;
    }
    if (n > 0u && d != NULL) {
        memcpy(b->p + b->len, d, n);
    }
    b->len += n;
}

void m7v_put_none(m7v_buf *b)
{
    m7v_put_u8(b, (uint32_t)LV_VALUE_NONE);
}

void m7v_put_bool(m7v_buf *b, bool v)
{
    m7v_put_u8(b, (uint32_t)LV_VALUE_BOOL);
    m7v_put_u8(b, v ? 1u : 0u);
}

void m7v_put_int(m7v_buf *b, int64_t v)
{
    m7v_put_u8(b, (uint32_t)LV_VALUE_INT);
    m7v_put_u64(b, (uint64_t)v);
}

void m7v_put_bytes(m7v_buf *b, const uint8_t *d, size_t n)
{
    m7v_put_u8(b, (uint32_t)LV_VALUE_BYTES);
    m7v_put_u32(b, (uint32_t)n);
    m7v_put_raw(b, d, n);
}

void m7v_put_string(m7v_buf *b, const char *s)
{
    size_t n = s != NULL ? strlen(s) : 0u;

    m7v_put_u8(b, 7u);
    m7v_put_u32(b, (uint32_t)n);
    m7v_put_raw(b, (const uint8_t *)s, n);
}

void m7v_encode_handle(const lv_handle *h, uint8_t out[48])
{
    m7v_buf b;

    if (h == NULL || out == NULL) {
        return;
    }
    m7v_buf_init(&b, out, 48u);
    m7v_put_u64(&b, h->issuance_domain);
    m7v_put_u64(&b, h->boot_generation);
    m7v_put_u64(&b, h->pool_epoch);
    m7v_put_u64(&b, h->resource_id);
    m7v_put_u32(&b, h->generation);
    m7v_put_u32(&b, h->type);
    m7v_put_u32(&b, h->mode);
    m7v_put_u32(&b, h->flags);
}

void m7v_decode_handle(const uint8_t in[48], lv_handle *h)
{
    unsigned i;
    uint64_t u[4];
    uint32_t w[4];
    int k;

    if (in == NULL || h == NULL) {
        return;
    }
    memset(h, 0, sizeof(*h));
    for (k = 0; k < 4; ++k) {
        u[k] = 0u;
        for (i = 0u; i < 8u; ++i) {
            u[k] |= ((uint64_t)in[k * 8 + (int)i]) << (8u * i);
        }
    }
    for (k = 0; k < 4; ++k) {
        w[k] = 0u;
        for (i = 0u; i < 4u; ++i) {
            w[k] |= ((uint32_t)in[32 + k * 4 + (int)i]) << (8u * i);
        }
    }
    h->issuance_domain = u[0];
    h->boot_generation = u[1];
    h->pool_epoch = u[2];
    h->resource_id = u[3];
    h->generation = w[0];
    h->type = w[1];
    h->mode = w[2];
    h->flags = w[3];
}

void m7v_put_handle(m7v_buf *b, const lv_handle *h)
{
    uint8_t wire[48];

    m7v_encode_handle(h, wire);
    m7v_put_u8(b, (uint32_t)LV_VALUE_HANDLE);
    m7v_put_raw(b, wire, sizeof(wire));
}

bool m7v_handle_valid_oracle(const lv_handle *h)
{
    if (h == NULL) {
        return false;
    }
    if (h->issuance_domain == 0u || h->boot_generation == 0u ||
        h->resource_id == 0u || h->generation == 0u || h->type == 0u) {
        return false;
    }
    if (h->mode != (uint32_t)LV_MODE_RESTRICTED &&
        h->mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        return false;
    }
    if ((h->flags & ~(uint32_t)LV_HANDLE_FLAG_DERIVED) != 0u) {
        return false;
    }
    return true;
}

lv_handle m7v_handle_make(uint64_t domain, uint64_t boot, uint64_t pool,
                          uint64_t resource, uint32_t generation,
                          uint32_t type, uint32_t mode, uint32_t flags)
{
    lv_handle h;

    memset(&h, 0, sizeof(h));
    h.issuance_domain = domain;
    h.boot_generation = boot;
    h.pool_epoch = pool;
    h.resource_id = resource;
    h.generation = generation;
    h.type = type;
    h.mode = mode;
    h.flags = flags;
    return h;
}

lv_handle m7v_handle_base(void)
{
    return m7v_handle_make(UINT64_C(0x11110001), UINT64_C(0x22220002),
                           UINT64_C(0x33330003), UINT64_C(0x44440004), 5u,
                           0x7001u, (uint32_t)LV_MODE_RESTRICTED, 0u);
}

/* ---------------------------------------------------------- knob files */

#define M7V_KNOB_MAX 8192u

void m7v_knob_clear(const char *path)
{
    char tmp[512];
    FILE *f;

    if (path == NULL) {
        return;
    }
    (void)snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    f = fopen(tmp, "w");
    if (f == NULL) {
        return;
    }
    (void)fclose(f);
    (void)rename(tmp, path);
}

void m7v_knob_set(const char *path, const char *key, const char *value)
{
    char buf[M7V_KNOB_MAX];
    char out[M7V_KNOB_MAX];
    char tmp[512];
    size_t used = 0u;
    size_t keylen;
    bool found = false;
    FILE *f;
    size_t n;

    if (path == NULL || key == NULL || value == NULL) {
        return;
    }
    buf[0] = '\0';
    f = fopen(path, "r");
    if (f != NULL) {
        n = fread(buf, 1u, sizeof(buf) - 1u, f);
        buf[n] = '\0';
        (void)fclose(f);
    }
    keylen = strlen(key);
    {
        char *line = buf;
        while (*line != '\0') {
            char *nl = strchr(line, '\n');
            size_t len = nl != NULL ? (size_t)(nl - line) : strlen(line);
            if (len > keylen + 1u && strncmp(line, key, keylen) == 0 &&
                line[keylen] == '=') {
                int w = snprintf(out + used, sizeof(out) - used, "%s=%s\n", key,
                                 value);
                if (w > 0 && used + (size_t)w < sizeof(out)) {
                    used += (size_t)w;
                }
                found = true;
            } else if (len > 0u) {
                int w = snprintf(out + used, sizeof(out) - used, "%.*s\n",
                                 (int)len, line);
                if (w > 0 && used + (size_t)w < sizeof(out)) {
                    used += (size_t)w;
                }
            }
            if (nl == NULL) {
                break;
            }
            line = nl + 1;
        }
    }
    if (!found) {
        int w = snprintf(out + used, sizeof(out) - used, "%s=%s\n", key, value);
        if (w > 0 && used + (size_t)w < sizeof(out)) {
            used += (size_t)w;
        }
    }
    (void)snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    f = fopen(tmp, "w");
    if (f == NULL) {
        return;
    }
    (void)fwrite(out, 1u, used, f);
    (void)fclose(f);
    (void)rename(tmp, path);
}

/* ---------------------------------------------------------------- trace */

int m7v_trace_count(const char *path, const char *word)
{
    FILE *f;
    char line[256];
    int count = 0;

    if (path == NULL || word == NULL) {
        return 0;
    }
    f = fopen(path, "r");
    if (f == NULL) {
        return 0;
    }
    while (fgets(line, (int)sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            line[--len] = '\0';
        }
        if (strcmp(line, word) == 0) {
            count += 1;
        }
    }
    (void)fclose(f);
    return count;
}

int m7v_trace_len(const char *path)
{
    FILE *f;
    char line[256];
    int count = 0;

    if (path == NULL) {
        return 0;
    }
    f = fopen(path, "r");
    if (f == NULL) {
        return 0;
    }
    while (fgets(line, (int)sizeof(line), f) != NULL) {
        count += 1;
    }
    (void)fclose(f);
    return count;
}

bool m7v_trace_has_seq(const char *path, const char *first, const char *second)
{
    FILE *f;
    char line[256];
    bool seen_first = false;

    if (path == NULL || first == NULL || second == NULL) {
        return false;
    }
    f = fopen(path, "r");
    if (f == NULL) {
        return false;
    }
    while (fgets(line, (int)sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            line[--len] = '\0';
        }
        if (!seen_first && strcmp(line, first) == 0) {
            seen_first = true;
        } else if (seen_first && strcmp(line, second) == 0) {
            (void)fclose(f);
            return true;
        }
    }
    (void)fclose(f);
    return false;
}

void m7v_trace_reset(const char *path)
{
    if (path != NULL) {
        (void)unlink(path);
    }
}

bool m7v_trace_wait(const char *path, const char *word, int timeout_ms)
{
    int waited = 0;

    while (waited <= timeout_ms) {
        if (m7v_trace_count(path, word) > 0) {
            return true;
        }
        {
            struct timespec ts;
            ts.tv_sec = 0;
            ts.tv_nsec = 5000000L;
            (void)nanosleep(&ts, NULL);
        }
        waited += 5;
    }
    return m7v_trace_count(path, word) > 0;
}

/* ----------------------------------------------------------- raw invoke */

lv_err m7v_invoke(const lv_bridge_ops *ops, lv_bridge_result *res,
                  uint8_t *out, size_t out_cap, const char *entry,
                  const uint8_t *args, size_t args_len, uint32_t timeout_ms,
                  uint32_t mode, const lv_handle *target)
{
    lv_bridge_call call;

    if (ops == NULL || res == NULL || ops->invoke == NULL) {
        return LV_E_INTERNAL;
    }
    memset(&call, 0, sizeof(call));
    call.op.issuance_domain = UINT64_C(0x9A01);
    call.op.boot_generation = UINT64_C(0x9B02);
    call.op.sequence = UINT64_C(0x9C03);
    call.caller.realm = UINT64_C(0x9D04);
    call.caller.instance = UINT64_C(0x9E05);
    call.caller.generation = 1u;
    call.mode = mode;
    call.codec_version = (uint32_t)LVMPS_CODEC_VERSION;
    call.args_codec = args_len > 0u ? (uint32_t)LVMPS_CODEC_VERSION : 0u;
    call.flags = 0u;
    call.entry = entry;
    call.args.ptr = args;
    call.args.len = args_len;
    call.timeout_ms = timeout_ms;
    if (target != NULL) {
        call.target = *target;
    }
    memset(res, 0, sizeof(*res));
    res->out.buf = out;
    res->out.cap = out_cap;
    return ops->invoke(ops->ctx, &call, res);
}

lv_err m7v_echo_int(const lv_bridge_ops *ops, int64_t v, int64_t *got)
{
    uint8_t arg[16];
    uint8_t out[32];
    m7v_buf b;
    lv_bridge_result res;
    lv_err err;

    m7v_buf_init(&b, arg, sizeof(arg));
    m7v_put_int(&b, v);
    if (b.overflow) {
        return LV_E_ARENA_FULL;
    }
    err = m7v_invoke(ops, &res, out, sizeof(out), "call:m7v_py_calls:echo_int",
                     arg, b.len, 0u, (uint32_t)LV_MODE_RESTRICTED, NULL);
    if (err != LV_OK) {
        return err;
    }
    if (res.out.len != 9u || out[0] != (uint8_t)LV_VALUE_INT || got == NULL) {
        return LV_E_TYPE_MISMATCH;
    }
    {
        uint64_t u = 0u;
        unsigned i;
        for (i = 0u; i < 8u; ++i) {
            u |= ((uint64_t)out[1 + i]) << (8u * i);
        }
        *got = (int64_t)u;
    }
    return LV_OK;
}

const char *m7v_errname(lv_err e)
{
    const char *n = lvmps_err_name(e);

    return n != NULL ? n : "E_UNKNOWN";
}

const char *m7v_fixture_dir(void)
{
    const char *d = getenv("M7V_FIXTURE_DIR");

    if (d != NULL && d[0] != '\0') {
        return d;
    }
    return "tests/v111/independent/m7v/fixtures";
}

void m7v_probe_env(const char *trace_path, const char *knob_path)
{
    const char *dir = m7v_fixture_dir();

    (void)setenv("PYTHONPATH", dir, 1);
    if (trace_path != NULL) {
        (void)setenv("M7V_TRACE_FILE", trace_path, 1);
    }
    if (knob_path != NULL) {
        (void)setenv("M7V_KNOB_FILE", knob_path, 1);
    }
}

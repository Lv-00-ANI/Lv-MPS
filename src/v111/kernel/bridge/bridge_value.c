/* lv-MPS v1.11 M7: canonical bridge value codec (pure C, no CPython).
 *
 * Wire format v1: one value = [kind:u8][payload]:
 *   0 NONE      no payload
 *   1 BYTES     u32 LE length, then raw bytes
 *   2 INT       int64 two's complement, 8 bytes LE
 *   3 BOOL      1 byte 0/1
 *   4 HANDLE    48 bytes: issuance_domain u64, boot_generation u64,
 *               pool_epoch u64, resource_id u64, generation u32, type u32,
 *               mode u32, flags u32 (each LE; no struct layout/padding)
 *   5 LIST      u32 LE count, then count values (in order)
 *   6 MAP       u32 LE count, then count (key, value) pairs; key is STRING;
 *               keys strictly ascending by raw UTF-8 bytes (canonical, unique)
 *   7 STRING    u32 LE byte length, then valid UTF-8 bytes
 *
 * Handles are complete identity values, never pointers. Structural handle
 * validity is checked here (issuance_domain/boot_generation/resource_id/
 * generation/type non-zero, known mode, known flags bits); semantic validity
 * (existence, generation match, ownership) remains the handle table's job at
 * the resource entry.
 *
 * Error mapping:
 *   malformed value / trailing bytes / non-canonical map / bad UTF-8 /
 *     unknown kind / count or depth beyond limits         -> E_TYPE_MISMATCH
 *     (reason TYPE_MISMATCH, DEPTH_EXCEEDED for depth)
 *   size / node / handle-count capacity exceeded          -> E_ARENA_FULL
 *   structurally invalid handle token                     -> E_STALE_HANDLE
 *   NULL pointer arguments                                -> E_INTERNAL
 *
 * ASCII-only by contract.
 */
#include "internal/bridge/bridge_internal.h"
#include "internal/bridge/bridge_service.h"

#include <string.h>

#define BV_HANDLE_BYTES LVMPS_BRIDGE_HANDLE_WIRE_BYTES

static uint32_t bv_rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t bv_rd_u64(const uint8_t *p)
{
    uint64_t v = 0u;
    unsigned i;

    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

static void bv_wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void bv_wr_u64(uint8_t *p, uint64_t v)
{
    unsigned i;

    for (i = 0u; i < 8u; ++i) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static lv_err bv_diag(lv_diag *diag, lv_err err, lv_reason reason,
                      const char *detail)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->budget_kind = (uint32_t)LV_BUDGET_NONE;
        diag->flags = 0u;
        diag->component_version = LVMPS_BRIDGE_COMPONENT_VERSION;
        diag->line = 0u;
        diag->component = LVMPS_BRIDGE_COMPONENT;
        diag->detail = detail;
        diag->location = NULL;
    }
    return err;
}

/* Strict UTF-8 (RFC 3629): no overlong forms, no surrogates, <= U+10FFFF. */
static bool bv_utf8_valid(const uint8_t *s, size_t len)
{
    size_t i = 0u;

    while (i < len) {
        uint8_t c = s[i];
        size_t need;
        uint32_t cp;
        size_t j;

        if (c < 0x80u) {
            i += 1u;
            continue;
        }
        if (c >= 0xC2u && c <= 0xDFu) {
            need = 1u;
            cp = (uint32_t)(c & 0x1Fu);
        } else if (c >= 0xE0u && c <= 0xEFu) {
            need = 2u;
            cp = (uint32_t)(c & 0x0Fu);
        } else if (c >= 0xF0u && c <= 0xF4u) {
            need = 3u;
            cp = (uint32_t)(c & 0x07u);
        } else {
            return false;
        }
        if (len - i < need + 1u) {
            return false;
        }
        for (j = 1u; j <= need; ++j) {
            uint8_t cc = s[i + j];
            if ((cc & 0xC0u) != 0x80u) {
                return false;
            }
            cp = (cp << 6) | (uint32_t)(cc & 0x3Fu);
        }
        if (need == 2u && (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu))) {
            return false;
        }
        if (need == 3u && (cp < 0x10000u || cp > 0x10FFFFu)) {
            return false;
        }
        i += need + 1u;
    }
    return true;
}

void bridge_value_reader_init(bridge_value_reader *r, lv_bytes_in in)
{
    if (r == NULL) {
        return;
    }
    r->data = in.ptr;
    r->len = in.len;
    r->off = 0u;
    r->nodes = 0u;
}

static bool bv_take(bridge_value_reader *r, size_t n, const uint8_t **out)
{
    if (r->off > r->len || n > r->len - r->off) {
        return false;
    }
    *out = r->data + r->off;
    r->off += n;
    return true;
}

static void bv_handle_decode(const uint8_t *b, lv_handle *h)
{
    h->issuance_domain = bv_rd_u64(b + 0u);
    h->boot_generation = bv_rd_u64(b + 8u);
    h->pool_epoch = bv_rd_u64(b + 16u);
    h->resource_id = bv_rd_u64(b + 24u);
    h->generation = bv_rd_u32(b + 32u);
    h->type = bv_rd_u32(b + 36u);
    h->mode = bv_rd_u32(b + 40u);
    h->flags = bv_rd_u32(b + 44u);
}

lv_err bridge_value_reader_next(bridge_value_reader *r, uint32_t depth,
                                bridge_value_head *out)
{
    const uint8_t *p = NULL;
    uint32_t kind;

    if (r == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    if (depth > LVMPS_BRIDGE_VALUE_MAX_DEPTH) {
        return LV_E_TYPE_MISMATCH;
    }
    if (r->nodes >= LVMPS_BRIDGE_VALUE_MAX_NODES) {
        return LV_E_ARENA_FULL;
    }
    r->nodes += 1u;
    if (!bv_take(r, 1u, &p)) {
        return LV_E_TYPE_MISMATCH;
    }
    kind = (uint32_t)p[0];
    out->kind = kind;
    switch (kind) {
    case LV_VALUE_NONE:
        return LV_OK;
    case LV_VALUE_BYTES:
    case LVMPS_BRIDGE_VALUE_STRING: {
        uint32_t n;
        if (!bv_take(r, 4u, &p)) {
            return LV_E_TYPE_MISMATCH;
        }
        n = bv_rd_u32(p);
        if ((size_t)n > LVMPS_BRIDGE_VALUE_MAX_BYTES) {
            return LV_E_ARENA_FULL;
        }
        if (!bv_take(r, (size_t)n, &p)) {
            return LV_E_TYPE_MISMATCH;
        }
        if (kind == LVMPS_BRIDGE_VALUE_STRING && !bv_utf8_valid(p, (size_t)n)) {
            return LV_E_TYPE_MISMATCH;
        }
        out->bytes = p;
        out->len = (size_t)n;
        return LV_OK;
    }
    case LV_VALUE_INT:
        if (!bv_take(r, 8u, &p)) {
            return LV_E_TYPE_MISMATCH;
        }
        out->i64 = (int64_t)bv_rd_u64(p);
        return LV_OK;
    case LV_VALUE_BOOL:
        if (!bv_take(r, 1u, &p)) {
            return LV_E_TYPE_MISMATCH;
        }
        if (p[0] != 0u && p[0] != 1u) {
            return LV_E_TYPE_MISMATCH;
        }
        out->b = p[0] != 0u;
        return LV_OK;
    case LV_VALUE_HANDLE:
        if (!bv_take(r, BV_HANDLE_BYTES, &p)) {
            return LV_E_TYPE_MISMATCH;
        }
        bv_handle_decode(p, &out->handle);
        if (!bridge_handle_valid(&out->handle)) {
            return LV_E_STALE_HANDLE;
        }
        return LV_OK;
    case LV_VALUE_LIST: {
        uint32_t n;
        if (!bv_take(r, 4u, &p)) {
            return LV_E_TYPE_MISMATCH;
        }
        n = bv_rd_u32(p);
        if (n > LVMPS_BRIDGE_VALUE_MAX_ITEMS) {
            return LV_E_ARENA_FULL;
        }
        out->count = n;
        return LV_OK;
    }
    case LV_VALUE_MAP: {
        uint32_t n;
        if (!bv_take(r, 4u, &p)) {
            return LV_E_TYPE_MISMATCH;
        }
        n = bv_rd_u32(p);
        if (n > LVMPS_BRIDGE_VALUE_MAX_MAP_KEYS) {
            return LV_E_ARENA_FULL;
        }
        out->count = n;
        return LV_OK;
    }
    default:
        return LV_E_TYPE_MISMATCH;
    }
}

static int bv_cmp_bytes(const uint8_t *a, size_t alen, const uint8_t *b,
                        size_t blen)
{
    size_t n = alen < blen ? alen : blen;
    int c = 0;

    if (n > 0u) {
        c = memcmp(a, b, n);
    }
    if (c != 0) {
        return c;
    }
    if (alen < blen) {
        return -1;
    }
    if (alen > blen) {
        return 1;
    }
    return 0;
}

/* Validate one value recursively; depth is the current container depth. */
static lv_err bv_validate_value(bridge_value_reader *r, uint32_t depth,
                                uint32_t *handles)
{
    bridge_value_head head;
    lv_err err;
    uint32_t i;
    const uint8_t *prev_key = NULL;
    size_t prev_len = 0u;
    bool have_prev = false;

    err = bridge_value_reader_next(r, depth, &head);
    if (err != LV_OK) {
        return err;
    }
    switch (head.kind) {
    case LV_VALUE_NONE:
    case LV_VALUE_BYTES:
    case LV_VALUE_INT:
    case LV_VALUE_BOOL:
    case LVMPS_BRIDGE_VALUE_STRING:
        return LV_OK;
    case LV_VALUE_HANDLE:
        if (handles != NULL) {
            if (*handles >= LVMPS_BRIDGE_VALUE_MAX_HANDLES) {
                return LV_E_ARENA_FULL;
            }
            *handles += 1u;
        }
        return LV_OK;
    case LV_VALUE_LIST:
        if (depth >= LVMPS_BRIDGE_VALUE_MAX_DEPTH) {
            return LV_E_TYPE_MISMATCH;
        }
        for (i = 0u; i < head.count; ++i) {
            err = bv_validate_value(r, depth + 1u, handles);
            if (err != LV_OK) {
                return err;
            }
        }
        return LV_OK;
    case LV_VALUE_MAP:
        if (depth >= LVMPS_BRIDGE_VALUE_MAX_DEPTH) {
            return LV_E_TYPE_MISMATCH;
        }
        for (i = 0u; i < head.count; ++i) {
            bridge_value_head key;
            err = bridge_value_reader_next(r, depth + 1u, &key);
            if (err != LV_OK) {
                return err;
            }
            if (key.kind != LVMPS_BRIDGE_VALUE_STRING) {
                return LV_E_TYPE_MISMATCH;
            }
            if (have_prev &&
                bv_cmp_bytes(prev_key, prev_len, key.bytes, key.len) >= 0) {
                return LV_E_TYPE_MISMATCH;
            }
            prev_key = key.bytes;
            prev_len = key.len;
            have_prev = true;
            err = bv_validate_value(r, depth + 1u, handles);
            if (err != LV_OK) {
                return err;
            }
        }
        return LV_OK;
    default:
        return LV_E_TYPE_MISMATCH;
    }
}

lv_err bridge_value_validate(lv_bytes_in encoded, uint32_t *out_handles,
                             lv_diag *diag)
{
    bridge_value_reader r;
    uint32_t handles = 0u;
    lv_err err;

    if (encoded.ptr == NULL && encoded.len > 0u) {
        return bv_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "value buffer is NULL with non-zero length");
    }
    if (encoded.len == 0u) {
        return bv_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "empty value encoding");
    }
    if (encoded.len > LVMPS_BRIDGE_VALUE_MAX_BYTES) {
        return bv_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       "encoded value exceeds bridge size limit");
    }
    bridge_value_reader_init(&r, encoded);
    err = bv_validate_value(&r, 0u, &handles);
    if (err == LV_OK && r.off != r.len) {
        err = bv_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                      "trailing bytes after value");
    } else if (err == LV_E_TYPE_MISMATCH) {
        err = bv_diag(diag, err, LV_REASON_TYPE_MISMATCH,
                      "malformed or non-canonical bridge value");
    } else if (err == LV_E_ARENA_FULL) {
        err = bv_diag(diag, err, LV_REASON_CAPACITY,
                      "bridge value exceeds count/size limit");
    } else if (err == LV_E_STALE_HANDLE) {
        err = bv_diag(diag, err, LV_REASON_HANDLE_STALE,
                      "handle value is structurally invalid");
    } else if (err != LV_OK) {
        err = bv_diag(diag, err, LV_REASON_INTERNAL,
                      "bridge value validation failed");
    }
    if (err == LV_OK && out_handles != NULL) {
        *out_handles = handles;
    }
    return err;
}

lv_err lvmps_bridge_value_validate(lv_bytes_in encoded, uint32_t *out_handles,
                                 lv_diag *diag)
{
    return bridge_value_validate(encoded, out_handles, diag);
}

/* Second pass: collect HANDLE nodes (validation already succeeded). */
static lv_err bv_collect_value(bridge_value_reader *r, uint32_t depth,
                               lv_handle *out, uint32_t cap, uint32_t *count)
{
    bridge_value_head head;
    lv_err err;
    uint32_t i;

    err = bridge_value_reader_next(r, depth, &head);
    if (err != LV_OK) {
        return err;
    }
    switch (head.kind) {
    case LV_VALUE_NONE:
    case LV_VALUE_BYTES:
    case LV_VALUE_INT:
    case LV_VALUE_BOOL:
    case LVMPS_BRIDGE_VALUE_STRING:
        return LV_OK;
    case LV_VALUE_HANDLE:
        if (*count >= cap) {
            return LV_E_ARENA_FULL;
        }
        out[*count] = head.handle;
        *count += 1u;
        return LV_OK;
    case LV_VALUE_LIST:
        for (i = 0u; i < head.count; ++i) {
            err = bv_collect_value(r, depth + 1u, out, cap, count);
            if (err != LV_OK) {
                return err;
            }
        }
        return LV_OK;
    case LV_VALUE_MAP:
        for (i = 0u; i < head.count; ++i) {
            bridge_value_head key;
            err = bridge_value_reader_next(r, depth + 1u, &key);
            if (err != LV_OK) {
                return err;
            }
            err = bv_collect_value(r, depth + 1u, out, cap, count);
            if (err != LV_OK) {
                return err;
            }
        }
        return LV_OK;
    default:
        return LV_E_TYPE_MISMATCH;
    }
}

lv_err bridge_value_collect_handles(lv_bytes_in encoded, lv_handle *out,
                                    uint32_t cap, uint32_t *count,
                                    lv_diag *diag)
{
    bridge_value_reader r;
    uint32_t total = 0u;
    lv_err err;

    if (out == NULL || count == NULL || (cap > 0u && out == NULL)) {
        return bv_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handle collection arguments are invalid");
    }
    *count = 0u;
    err = bridge_value_validate(encoded, &total, diag);
    if (err != LV_OK) {
        return err;
    }
    if (total > cap) {
        return bv_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       "too many handles in one bridge value");
    }
    bridge_value_reader_init(&r, encoded);
    err = bv_collect_value(&r, 0u, out, cap, count);
    if (err != LV_OK) {
        *count = 0u;
        return bv_diag(diag, err == LV_E_ARENA_FULL ? LV_E_ARENA_FULL
                                                    : LV_E_TYPE_MISMATCH,
                       err == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                              : LV_REASON_TYPE_MISMATCH,
                       "bridge handle collection failed");
    }
    return LV_OK;
}

/* ------------------------------------------------------------ C helpers */

static lv_err bv_out_ready(const lv_bytes_out *out, size_t required,
                           size_t *out_len)
{
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    if (out->buf == NULL && out->cap > 0u) {
        return LV_E_INTERNAL;
    }
    if (out_len != NULL) {
        *out_len = required;
    }
    return LV_OK;
}

lv_err lvmps_bridge_value_encode_int(int64_t value, lv_bytes_out *out)
{
    uint8_t tmp[9];
    lv_err err;
    size_t required = 0u;

    err = bv_out_ready(out, sizeof(tmp), &required);
    if (err != LV_OK) {
        return err;
    }
    if (out->cap < required) {
        out->len = required;
        return LV_E_ARENA_FULL;
    }
    tmp[0] = (uint8_t)LV_VALUE_INT;
    bv_wr_u64(tmp + 1u, (uint64_t)value);
    memcpy(out->buf, tmp, required);
    out->len = required;
    return LV_OK;
}

lv_err lvmps_bridge_value_encode_bytes(lv_bytes_in payload, lv_bytes_out *out)
{
    size_t required;
    lv_err err;
    size_t dummy = 0u;

    if (payload.ptr == NULL && payload.len > 0u) {
        return LV_E_INTERNAL;
    }
    err = bv_out_ready(out, 0u, &dummy);
    if (err != LV_OK) {
        return err;
    }
    if (payload.len > LVMPS_BRIDGE_VALUE_MAX_BYTES - 5u) {
        out->len = 0u;
        return LV_E_ARENA_FULL;
    }
    required = 1u + 4u + payload.len;
    if (out->cap < required) {
        out->len = required;
        return LV_E_ARENA_FULL;
    }
    out->buf[0] = (uint8_t)LV_VALUE_BYTES;
    bv_wr_u32(out->buf + 1u, (uint32_t)payload.len);
    if (payload.len > 0u) {
        memcpy(out->buf + 5u, payload.ptr, payload.len);
    }
    out->len = required;
    return LV_OK;
}

lv_err lvmps_bridge_value_decode_bytes(lv_bytes_in encoded, lv_bytes_out *out)
{
    bridge_value_reader r;
    bridge_value_head head;
    lv_err err;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    err = bridge_value_validate(encoded, NULL, NULL);
    if (err != LV_OK) {
        return err;
    }
    bridge_value_reader_init(&r, encoded);
    err = bridge_value_reader_next(&r, 0u, &head);
    if (err != LV_OK) {
        return err;
    }
    if (head.kind != LV_VALUE_BYTES) {
        return LV_E_TYPE_MISMATCH;
    }
    if (out->buf == NULL && out->cap > 0u) {
        return LV_E_INTERNAL;
    }
    if (out->cap < head.len) {
        out->len = head.len;
        return LV_E_ARENA_FULL;
    }
    if (head.len > 0u) {
        if (out->buf == NULL) {
            return LV_E_INTERNAL;
        }
        memcpy(out->buf, head.bytes, head.len);
    }
    out->len = head.len;
    return LV_OK;
}

lv_err lvmps_bridge_value_decode_int(lv_bytes_in encoded, int64_t *out)
{
    bridge_value_reader r;
    bridge_value_head head;
    lv_err err;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    err = bridge_value_validate(encoded, NULL, NULL);
    if (err != LV_OK) {
        return err;
    }
    bridge_value_reader_init(&r, encoded);
    err = bridge_value_reader_next(&r, 0u, &head);
    if (err != LV_OK) {
        return err;
    }
    if (head.kind != LV_VALUE_INT) {
        return LV_E_TYPE_MISMATCH;
    }
    *out = head.i64;
    return LV_OK;
}

#include "../../internal/store/store_hash.h"

#include <string.h>

static const uint32_t k_sha256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

typedef struct sha256_ctx {
    uint32_t h[8];
    uint64_t bits;
    uint8_t block[64];
    size_t used;
} sha256_ctx;

static uint32_t rotr32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static void sha256_init(sha256_ctx *ctx)
{
    ctx->h[0] = 0x6a09e667u;
    ctx->h[1] = 0xbb67ae85u;
    ctx->h[2] = 0x3c6ef372u;
    ctx->h[3] = 0xa54ff53au;
    ctx->h[4] = 0x510e527fu;
    ctx->h[5] = 0x9b05688cu;
    ctx->h[6] = 0x1f83d9abu;
    ctx->h[7] = 0x5be0cd19u;
    ctx->bits = 0u;
    ctx->used = 0u;
}

static void sha256_block(sha256_ctx *ctx, const uint8_t block[64])
{
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    unsigned i;

    for (i = 0u; i < 16u; ++i) {
        w[i] = ((uint32_t)block[i * 4u] << 24) |
               ((uint32_t)block[i * 4u + 1u] << 16) |
               ((uint32_t)block[i * 4u + 2u] << 8) |
               (uint32_t)block[i * 4u + 3u];
    }
    for (i = 16u; i < 64u; ++i) {
        uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
        uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    a = ctx->h[0];
    b = ctx->h[1];
    c = ctx->h[2];
    d = ctx->h[3];
    e = ctx->h[4];
    f = ctx->h[5];
    g = ctx->h[6];
    h = ctx->h[7];
    for (i = 0u; i < 64u; ++i) {
        uint32_t s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + s1 + ch + k_sha256[i] + w[i];
        uint32_t s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    ctx->h[0] += a;
    ctx->h[1] += b;
    ctx->h[2] += c;
    ctx->h[3] += d;
    ctx->h[4] += e;
    ctx->h[5] += f;
    ctx->h[6] += g;
    ctx->h[7] += h;
}

static void sha256_update(sha256_ctx *ctx, const uint8_t *data, size_t len)
{
    size_t off = 0u;

    ctx->bits += (uint64_t)len * 8u;
    if (ctx->used > 0u) {
        size_t need = 64u - ctx->used;
        size_t take = len < need ? len : need;
        memcpy(ctx->block + ctx->used, data, take);
        ctx->used += take;
        off += take;
        if (ctx->used == 64u) {
            sha256_block(ctx, ctx->block);
            ctx->used = 0u;
        }
    }
    while (off + 64u <= len) {
        sha256_block(ctx, data + off);
        off += 64u;
    }
    if (off < len) {
        ctx->used = len - off;
        memcpy(ctx->block, data + off, ctx->used);
    }
}

static void sha256_final(sha256_ctx *ctx, uint8_t out[32])
{
    uint64_t bits = ctx->bits;
    uint8_t pad[72];
    size_t pad_len;
    unsigned i;

    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80u;
    pad_len = (ctx->used < 56u) ? (56u - ctx->used) : (120u - ctx->used);
    sha256_update(ctx, pad, pad_len);
    for (i = 0u; i < 8u; ++i) {
        pad[i] = (uint8_t)(bits >> (56u - 8u * i));
    }
    sha256_update(ctx, pad, 8u);
    for (i = 0u; i < 8u; ++i) {
        out[i * 4u] = (uint8_t)(ctx->h[i] >> 24);
        out[i * 4u + 1u] = (uint8_t)(ctx->h[i] >> 16);
        out[i * 4u + 2u] = (uint8_t)(ctx->h[i] >> 8);
        out[i * 4u + 3u] = (uint8_t)ctx->h[i];
    }
}

void lvmps_sha256(const void *data, size_t len, uint8_t out[32])
{
    sha256_ctx ctx;

    sha256_init(&ctx);
    if (data != NULL && len > 0u) {
        sha256_update(&ctx, (const uint8_t *)data, len);
    }
    sha256_final(&ctx, out);
}

void lvmps_sha256_hex(const uint8_t digest[32], char out[65])
{
    lvmps_hex_encode(digest, 32u, out);
}

void lvmps_hex_encode(const uint8_t *data, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";
    size_t i;

    for (i = 0u; i < len; ++i) {
        out[i * 2u] = digits[(data[i] >> 4) & 0x0fu];
        out[i * 2u + 1u] = digits[data[i] & 0x0fu];
    }
    out[len * 2u] = '\0';
}

bool lvmps_hex_decode(const char *hex, size_t hex_len, uint8_t *out, size_t out_len)
{
    size_t i;

    if (hex == NULL || out == NULL || hex_len != out_len * 2u) {
        return false;
    }
    for (i = 0u; i < out_len; ++i) {
        unsigned hi;
        unsigned lo;
        char a = hex[i * 2u];
        char b = hex[i * 2u + 1u];
        if (a >= '0' && a <= '9') {
            hi = (unsigned)(a - '0');
        } else if (a >= 'a' && a <= 'f') {
            hi = (unsigned)(a - 'a' + 10);
        } else {
            return false;
        }
        if (b >= '0' && b <= '9') {
            lo = (unsigned)(b - '0');
        } else if (b >= 'a' && b <= 'f') {
            lo = (unsigned)(b - 'a' + 10);
        } else {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

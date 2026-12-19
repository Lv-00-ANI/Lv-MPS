/* Independent model implementation (see header). */
#include "m6cv_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint64_t m6cv_fnv1a64_cont(uint64_t h, const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t i;
    for (i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

uint64_t m6cv_fnv1a64(const void *data, size_t len)
{
    return m6cv_fnv1a64_cont(UINT64_C(0xcbf29ce484222325), data, len);
}

/* ---- SHA-256 (self-contained; FIPS 180-4) ---- */
static uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }
static const uint32_t k256[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};
static void sha256_block(uint32_t h[8], const unsigned char *p)
{
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, hh, t1, t2;
    int i;
    for (i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) |
               ((uint32_t)p[i*4+2] << 8) | (uint32_t)p[i*4+3];
    }
    for (i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i-15],7) ^ rotr32(w[i-15],18) ^ (w[i-15] >> 3);
        uint32_t s1 = rotr32(w[i-2],17) ^ rotr32(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a=h[0]; b=h[1]; c=h[2]; d=h[3]; e=h[4]; f=h[5]; g=h[6]; hh=h[7];
    for (i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e,6) ^ rotr32(e,11) ^ rotr32(e,25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t S0 = rotr32(a,2) ^ rotr32(a,13) ^ rotr32(a,22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        t1 = hh + S1 + ch + k256[i] + w[i];
        t2 = S0 + maj;
        hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
}
void m6cv_sha256(const void *data, size_t len, uint8_t out[32])
{
    uint32_t h[8] = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
                     0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    const unsigned char *p = (const unsigned char *)data;
    unsigned char block[64];
    size_t rem, total_bits_hi, total_bits_lo, i;
    uint64_t bits = (uint64_t)len * 8u;
    while (len >= 64u) { sha256_block(h, p); p += 64u; len -= 64u; }
    rem = len;
    memset(block, 0, sizeof(block));
    if (rem > 0u) memcpy(block, p, rem);
    block[rem] = 0x80u;
    if (rem >= 56u) { sha256_block(h, block); memset(block, 0, sizeof(block)); }
    total_bits_hi = (size_t)(bits >> 32);
    total_bits_lo = (size_t)(bits & 0xffffffffu);
    block[56] = (unsigned char)(total_bits_hi >> 24); block[57] = (unsigned char)(total_bits_hi >> 16);
    block[58] = (unsigned char)(total_bits_hi >> 8); block[59] = (unsigned char)total_bits_hi;
    block[60] = (unsigned char)(total_bits_lo >> 24); block[61] = (unsigned char)(total_bits_lo >> 16);
    block[62] = (unsigned char)(total_bits_lo >> 8); block[63] = (unsigned char)total_bits_lo;
    sha256_block(h, block);
    for (i = 0; i < 8; ++i) {
        out[i*4] = (uint8_t)(h[i] >> 24); out[i*4+1] = (uint8_t)(h[i] >> 16);
        out[i*4+2] = (uint8_t)(h[i] >> 8); out[i*4+3] = (uint8_t)h[i];
    }
}
void m6cv_sha256_file(const char *path, lv_digest *out)
{
    FILE *f = fopen(path, "rb");
    unsigned char *buf = NULL;
    long sz;
    size_t got;
    memset(out, 0, sizeof(*out));
    out->algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    if (f == NULL) return;
    (void)fseek(f, 0, SEEK_END); sz = ftell(f); rewind(f);
    if (sz < 0) { fclose(f); return; }
    buf = (unsigned char *)malloc((size_t)sz + 1u);
    if (buf == NULL) { fclose(f); return; }
    got = fread(buf, 1u, (size_t)sz, f);
    fclose(f);
    if (got == (size_t)sz) m6cv_sha256(buf, got, out->bytes);
    free(buf);
}
int m6cv_self_check(void)
{
    /* FNV-1a 64 published vectors. */
    if (m6cv_fnv1a64("a", 1u) != UINT64_C(0xaf63dc4c8601ec8c)) return 0;
    if (m6cv_fnv1a64("", 0u) != UINT64_C(0xcbf29ce484222325)) return 0;
    /* SHA-256("abc") = ba7816bf...f20015ad */
    {
        static const unsigned char exp[32] = {
            0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
            0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
        unsigned char got[32];
        m6cv_sha256("abc", 3u, got);
        if (memcmp(got, exp, 32u) != 0) return 0;
    }
    return 1;
}

static void put_u32(unsigned char *b, uint32_t v)
{
    b[0] = (unsigned char)(v & 0xffu); b[1] = (unsigned char)((v >> 8) & 0xffu);
    b[2] = (unsigned char)((v >> 16) & 0xffu); b[3] = (unsigned char)((v >> 24) & 0xffu);
}
static void put_u64(unsigned char *b, uint64_t v)
{
    put_u32(b, (uint32_t)(v & 0xffffffffu)); put_u32(b + 4, (uint32_t)(v >> 32));
}
static void put_i64(unsigned char *b, int64_t v) { put_u64(b, (uint64_t)v); }

/* FNV-1a 64 incremental helpers over a little-endian canonical stream. */
static uint64_t h_u32(uint64_t h, uint32_t v) { unsigned char b[4]; put_u32(b, v); return m6cv_fnv1a64_cont(h, b, 4u); }
static uint64_t h_u64(uint64_t h, uint64_t v) { unsigned char b[8]; put_u64(b, v); return m6cv_fnv1a64_cont(h, b, 8u); }
static uint64_t h_i64(uint64_t h, int64_t v) { unsigned char b[8]; put_i64(b, v); return m6cv_fnv1a64_cont(h, b, 8u); }
static uint64_t h_str(uint64_t h, const char *s)
{
    uint32_t n = s != NULL ? (uint32_t)strlen(s) : 0u;
    h = h_u32(h, n);
    return n != 0u ? m6cv_fnv1a64_cont(h, s, n) : h;
}

typedef struct c_item { uint32_t idx; const char *id; const lv_update_a2_item *it; } c_item;
static int c_item_cmp(const void *a, const void *b)
{
    const c_item *x = (const c_item *)a, *y = (const c_item *)b;
    int r = strcmp(x->id, y->id);
    return r != 0 ? r : (x->idx < y->idx ? -1 : (x->idx > y->idx ? 1 : 0));
}
uint64_t m6cv_a2_contract_hash(const lv_update_a2_contract *c)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    c_item order[LVMPS_UPDATE_MAX_A2_ITEMS];
    uint32_t i, n = c != NULL ? c->item_count : 0u;
    if (n > LVMPS_UPDATE_MAX_A2_ITEMS) n = LVMPS_UPDATE_MAX_A2_ITEMS;
    h = h_u32(h, n);
    for (i = 0; i < n; ++i) { order[i].idx = i; order[i].id = c->items[i].item_id; order[i].it = &c->items[i]; }
    qsort(order, n, sizeof(order[0]), c_item_cmp);
    for (i = 0; i < n; ++i) {
        const lv_update_a2_item *it = order[i].it;
        h = h_u32(h, it->kind);
        h = h_u32(h, it->required);
        h = h_str(h, it->item_id);
        h = h_str(h, it->expectation);
        h = h_str(h, it->expected_ref);
        h = h_u32(h, it->has_expected_digest);
        if (it->has_expected_digest != 0u) {
            unsigned char d[40];
            put_u32(d, it->expected_digest.algorithm);
            put_u32(d + 4, it->expected_digest.reserved);
            memcpy(d + 8, it->expected_digest.bytes, 32u);
            h = m6cv_fnv1a64_cont(h, d, 40u);
        }
    }
    return h;
}

typedef struct a_item { uint32_t idx; const char *name; const lv_digest *d; } a_item;
static int a_item_cmp(const void *a, const void *b)
{
    const a_item *x = (const a_item *)a, *y = (const a_item *)b;
    int r = strcmp(x->name, y->name);
    return r != 0 ? r : (x->idx < y->idx ? -1 : (x->idx > y->idx ? 1 : 0));
}
uint64_t m6cv_artifact_set_digest(const lv_program_image *img)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    a_item order[256];
    uint32_t i, n = (img != NULL && img->artifact_count <= 256u) ? img->artifact_count : 0u;
    h = h_u32(h, n);
    if (img == NULL) return h;
    for (i = 0; i < n; ++i) { order[i].idx = i; order[i].name = img->artifacts[i].name; order[i].d = &img->artifacts[i].digest; }
    qsort(order, n, sizeof(order[0]), a_item_cmp);
    for (i = 0; i < n; ++i) {
        unsigned char d[40];
        h = h_str(h, order[i].name);
        put_u32(d, order[i].d->algorithm);
        put_u32(d + 4, order[i].d->reserved);
        memcpy(d + 8, order[i].d->bytes, 32u);
        h = m6cv_fnv1a64_cont(h, d, 40u);
    }
    return h;
}

typedef struct t_item { uint32_t idx; const lv_control_instance *ci; } t_item;
static int t_item_cmp(const void *a, const void *b)
{
    const t_item *x = (const t_item *)a, *y = (const t_item *)b;
    const lv_cell_id *cx = &x->ci->cell, *cy = &y->ci->cell;
    if (cx->realm != cy->realm) return cx->realm < cy->realm ? -1 : 1;
    if (cx->instance != cy->instance) return cx->instance < cy->instance ? -1 : 1;
    if (cx->generation != cy->generation) return cx->generation < cy->generation ? -1 : 1;
    return x->idx < y->idx ? -1 : (x->idx > y->idx ? 1 : 0);
}
uint64_t m6cv_takeover_digest(const lv_control_instance *insts, uint32_t n)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    t_item order[64];
    uint32_t i;
    if (n > 64u) n = 64u;
    h = h_u32(h, n);
    for (i = 0; i < n; ++i) { order[i].idx = i; order[i].ci = &insts[i]; }
    qsort(order, n, sizeof(order[0]), t_item_cmp);
    for (i = 0; i < n; ++i) {
        const lv_control_instance *ci = order[i].ci;
        h = h_u64(h, ci->cell.realm);
        h = h_u64(h, ci->cell.instance);
        h = h_u64(h, ci->cell.generation);
        h = h_u64(h, ci->instance_generation);
        h = h_u64(h, ci->execution_generation);
        h = h_str(h, ci->image_commit);
        h = h_i64(h, ci->process.pid);
        h = h_u64(h, ci->process.start_time);
        h = h_u64(h, ci->process.boot_generation);
    }
    return h;
}

uint64_t m6cv_self_start_time(void)
{
    FILE *f = fopen("/proc/self/stat", "r");
    char buf[2048];
    size_t n;
    char *rp, *p;
    int field;
    if (f == NULL) return 0u;
    n = fread(buf, 1u, sizeof(buf) - 1u, f);
    fclose(f);
    if (n == 0u) return 0u;
    buf[n] = '\0';
    rp = strrchr(buf, ')');
    if (rp == NULL) return 0u;
    p = rp + 2;
    for (field = 3; field < 22; ++field) {
        p = strchr(p, ' ');
        if (p == NULL) return 0u;
        ++p;
    }
    return strtoull(p, NULL, 10);
}

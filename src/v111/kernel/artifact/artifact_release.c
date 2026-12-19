/* lv-MPS v1.11 release manifest, detached signature reference, reproducible
 * build comparison and release publication.
 *
 * LVMPS-RM canonical container layout per kernel/image.h: 64-byte header
 * (magic, format, schema, flags, artifact_count, payload_len, payload_hash,
 * manifest_hash over header[0..55]||payload) + deterministic payload; the
 * SHA-256 of the full bytes is the content_digest signed by the detached
 * signature reference and recorded in ProgramImage.manifest_root (lowercase
 * hex). The mechanism NEVER verifies a signature, never reads signature bytes,
 * never resolves keys or trust anchors and never treats presence as trust:
 * verify_release/publish_release always report signature_verified=0 and
 * UNVERIFIED_SIGNATURE.
 */
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/image.h>

#include "../../internal/artifact/artifact_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RM_HEADER LVMPS_RELEASE_MANIFEST_HEADER_BYTES

static uint32_t rm_rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rm_rd_u64(const uint8_t *p)
{
    return (uint64_t)rm_rd_u32(p) | ((uint64_t)rm_rd_u32(p + 4) << 32);
}

static void rm_wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void rm_wr_u64(uint8_t *p, uint64_t v)
{
    rm_wr_u32(p, (uint32_t)(v & 0xffffffffu));
    rm_wr_u32(p + 4, (uint32_t)(v >> 32));
}

static bool rm_append(uint8_t **buf, size_t *len, size_t *cap,
                      const uint8_t *data, size_t n)
{
    if (*len + n > *cap) {
        size_t ncap = *cap != 0u ? *cap : 1024u;
        uint8_t *grown;
        while (ncap < *len + n) {
            ncap *= 2u;
        }
        grown = (uint8_t *)realloc(*buf, ncap);
        if (grown == NULL) {
            return false;
        }
        *buf = grown;
        *cap = ncap;
    }
    if (n > 0u) {
        memcpy(*buf + *len, data, n);
    }
    *len += n;
    return true;
}

static bool rm_append_str(uint8_t **buf, size_t *len, size_t *cap,
                          const char *s)
{
    uint32_t slen = (uint32_t)strlen(s);
    uint8_t tmp[4];
    rm_wr_u32(tmp, slen);
    return rm_append(buf, len, cap, tmp, 4u) &&
           rm_append(buf, len, cap, (const uint8_t *)s, slen);
}

static int rm_artifact_cmp(const void *a, const void *b)
{
    const lv_release_artifact *x = (const lv_release_artifact *)a;
    const lv_release_artifact *y = (const lv_release_artifact *)b;
    return strcmp(x->name, y->name);
}

/* --------------------------------------------------- canonical manifest */

static lv_err manifest_serialize(struct lv_artifact_ctx *ctx,
                                 const lv_release_manifest *m,
                                 uint8_t **out_bytes, size_t *out_len,
                                 lv_release_manifest_info *info, lv_diag *diag)
{
    lv_release_artifact *sorted = NULL;
    uint8_t *payload = NULL;
    size_t plen = 0u;
    size_t pcap = 0u;
    uint8_t *bytes = NULL;
    size_t total;
    uint32_t i;

    (void)ctx;
    *out_bytes = NULL;
    *out_len = 0u;
    if (m == NULL || m->struct_size != sizeof(*m) ||
        m->format != LVMPS_RELEASE_MANIFEST_FORMAT_V1 ||
        m->schema != LVMPS_RELEASE_MANIFEST_SCHEMA_V1 ||
        (m->flags & ~(uint32_t)LV_RELEASE_MANIFEST_FLAG_REPRODUCIBLE) != 0u ||
        !lvmps_artifact_commit_ok(m->commit) ||
        (m->repo != NULL && strlen(m->repo) > LVMPS_RELEASE_TEXT_MAX) ||
        !lvmps_artifact_digest_ok(&m->recipe_digest, false) ||
        !lvmps_artifact_digest_ok(&m->environment_digest, false) ||
        m->artifact_count == 0u ||
        m->artifact_count > LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS ||
        m->artifacts == NULL || m->reserved != 0u) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_RECORD);
    }
    sorted = (lv_release_artifact *)malloc(m->artifact_count * sizeof(*sorted));
    if (sorted == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    for (i = 0u; i < m->artifact_count; ++i) {
        const lv_release_artifact *a = &m->artifacts[i];
        if (a->name == NULL || a->name[0] == '\0' ||
            strlen(a->name) > LVMPS_RELEASE_ARTIFACT_NAME_MAX) {
            free(sorted);
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_RELEASE_RECORD);
        }
        if (lvmps_artifact_validate_name(a->name, NULL) != LV_OK) {
            free(sorted);
            return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                       LV_REASON_OUT_OF_SCOPE,
                                       LVMPS_ARTIFACT_DETAIL_NAME);
        }
        if (!lvmps_artifact_digest_ok(&a->digest, true)) {
            free(sorted);
            return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_ARTIFACT_DETAIL_DIGEST);
        }
        sorted[i] = *a;
    }
    qsort(sorted, m->artifact_count, sizeof(*sorted), rm_artifact_cmp);
    for (i = 1u; i < m->artifact_count; ++i) {
        if (strcmp(sorted[i - 1u].name, sorted[i].name) == 0) {
            free(sorted);
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_RELEASE_RECORD);
        }
    }
    {
        const char *repo = m->repo != NULL ? m->repo : "";
        uint8_t tmp[8];
        if (!rm_append_str(&payload, &plen, &pcap, repo) ||
            !rm_append_str(&payload, &plen, &pcap, m->commit)) {
            goto oom;
        }
        rm_wr_u32(tmp, m->image_format);
        if (!rm_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        rm_wr_u32(tmp, m->abi_major);
        if (!rm_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        rm_wr_u32(tmp, m->abi_minor);
        if (!rm_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        rm_wr_u32(tmp, m->abi_patch);
        if (!rm_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        rm_wr_u32(tmp, m->codec_version);
        if (!rm_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        rm_wr_u32(tmp, m->type_schema_version);
        if (!rm_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        {
            uint8_t dg[40];
            memset(dg, 0, sizeof(dg));
            rm_wr_u32(dg, LVMPS_DIGEST_SHA256);
            memcpy(dg + 8, m->recipe_digest.bytes, 32u);
            if (!rm_append(&payload, &plen, &pcap, dg, 40u)) goto oom;
            memset(dg, 0, sizeof(dg));
            rm_wr_u32(dg, LVMPS_DIGEST_SHA256);
            memcpy(dg + 8, m->environment_digest.bytes, 32u);
            if (!rm_append(&payload, &plen, &pcap, dg, 40u)) goto oom;
        }
        rm_wr_u32(tmp, m->artifact_count);
        if (!rm_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
    }
    for (i = 0u; i < m->artifact_count; ++i) {
        uint8_t dg[40];
        uint8_t tmp[8];
        if (!rm_append_str(&payload, &plen, &pcap, sorted[i].name)) goto oom;
        memset(dg, 0, sizeof(dg));
        rm_wr_u32(dg, LVMPS_DIGEST_SHA256);
        memcpy(dg + 8, sorted[i].digest.bytes, 32u);
        if (!rm_append(&payload, &plen, &pcap, dg, 40u)) goto oom;
        rm_wr_u64(tmp, sorted[i].size);
        if (!rm_append(&payload, &plen, &pcap, tmp, 8u)) goto oom;
    }
    free(sorted);
    sorted = NULL;
    if (plen > LVMPS_RELEASE_MANIFEST_MAX_BYTES - RM_HEADER) {
        free(payload);
        return lvmps_artifact_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_SIZE);
    }
    total = RM_HEADER + plen;
    bytes = (uint8_t *)calloc(1u, total);
    if (bytes == NULL) {
        free(payload);
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    memcpy(bytes, LVMPS_RELEASE_MANIFEST_MAGIC, 8u);
    rm_wr_u32(bytes + 8, LVMPS_RELEASE_MANIFEST_FORMAT_V1);
    rm_wr_u32(bytes + 12, LVMPS_RELEASE_MANIFEST_SCHEMA_V1);
    rm_wr_u32(bytes + 16, m->flags);
    rm_wr_u32(bytes + 20, m->artifact_count);
    rm_wr_u64(bytes + 24, (uint64_t)plen);
    rm_wr_u64(bytes + 32, lvmps_fnv1a64(payload, plen));
    {
        uint64_t h = 14695981039346656037ull;
        size_t k;
        for (k = 0u; k < 56u; ++k) {
            h ^= bytes[k];
            h *= 1099511628211ull;
        }
        for (k = 0u; k < plen; ++k) {
            h ^= payload[k];
            h *= 1099511628211ull;
        }
        rm_wr_u64(bytes + 56, h);
        /* Copy the payload before hashing: content_digest is SHA-256 over the
         * FULL canonical header||payload bytes (never over a zeroed payload). */
        memcpy(bytes + RM_HEADER, payload, plen);
        if (info != NULL) {
            memset(info, 0, sizeof(*info));
            info->struct_size = sizeof(*info);
            info->format = LVMPS_RELEASE_MANIFEST_FORMAT_V1;
            info->schema = LVMPS_RELEASE_MANIFEST_SCHEMA_V1;
            info->artifact_count = m->artifact_count;
            info->flags = m->flags;
            info->payload_len = plen;
            info->payload_hash = rm_rd_u64(bytes + 32);
            info->manifest_hash = h;
            info->content_digest.algorithm = LVMPS_DIGEST_SHA256;
            info->content_digest.reserved = 0u;
            lvmps_sha256(bytes, total, info->content_digest.bytes);
        }
    }
    free(payload);
    *out_bytes = bytes;
    *out_len = total;
    return LV_OK;

oom:
    free(sorted);
    free(payload);
    return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_ARTIFACT_DETAIL_ARGS);
}

/* Length-aware checks for payload slices (strings in the canonical container
 * are not NUL-terminated; they are copied into the caller's string arena and
 * only then used as C strings). */
static bool rm_commit_ok_n(const uint8_t *p, size_t n)
{
    size_t i;
    if (n != 40u && n != 64u) {
        return false;
    }
    for (i = 0u; i < n; ++i) {
        if (!((p[i] >= '0' && p[i] <= '9') || (p[i] >= 'a' && p[i] <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool rm_name_ok_n(const uint8_t *p, size_t n)
{
    size_t i;
    size_t comp = 0u;
    if (n == 0u || n > LVMPS_ARTIFACT_PATH_MAX - 1u || p[0] == '/') {
        return false;
    }
    for (i = 0u; i < n; ++i) {
        unsigned char c = p[i];
        if (c < 0x20u || c == 0x7fu) {
            return false;
        }
        if (c == '/') {
            if (comp == 0u || (comp == 1u && p[i - 1u] == '.') ||
                (comp == 2u && p[i - 2u] == '.' && p[i - 1u] == '.')) {
                return false;
            }
            comp = 0u;
        } else {
            comp += 1u;
        }
    }
    if (comp == 0u || (comp == 1u && p[n - 1u] == '.') ||
        (comp == 2u && p[n - 2u] == '.' && p[n - 1u] == '.')) {
        return false;
    }
    return true;
}

static bool rm_take_slice(const uint8_t *payload, size_t plen, size_t *off,
                          const uint8_t **out, size_t *out_len, size_t max_len)
{
    uint32_t slen;
    if (*off + 4u > plen) {
        return false;
    }
    slen = rm_rd_u32(payload + *off);
    *off += 4u;
    if (slen > max_len || *off + slen > plen) {
        return false;
    }
    *out = payload + *off;
    *out_len = slen;
    *off += slen;
    return true;
}

/* Copy a slice into the NUL-terminated string arena; returns the new pointer. */
static const char *rm_arena_put(char **arena, size_t *used, size_t cap,
                                const uint8_t *src, size_t len)
{
    char *dst;
    if (*used + len + 1u > cap) {
        return NULL;
    }
    dst = *arena + *used;
    if (len > 0u) {
        memcpy(dst, src, len);
    }
    dst[len] = '\0';
    *used += len + 1u;
    return dst;
}

lv_err lvmps_artifact_manifest_decode(struct lv_artifact_ctx *ctx,
                                      lv_bytes_in bytes,
                                      lv_release_manifest *out,
                                      lv_release_artifact *artifacts,
                                      uint32_t artifact_cap,
                                      char *str_arena, size_t str_arena_cap,
                                      lv_release_manifest_info *info,
                                      lv_diag *diag)
{
    const uint8_t *p = bytes.ptr;
    size_t len = bytes.len;
    const uint8_t *payload;
    size_t plen;
    size_t off = 0u;
    size_t arena_used = 0u;
    uint32_t format;
    uint32_t schema;
    uint32_t flags;
    uint32_t count;
    uint64_t ph;
    uint64_t mh;
    uint32_t i;
    const uint8_t *repo_p = NULL;
    const uint8_t *commit_p = NULL;
    const uint8_t *name_p[LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS];
    size_t repo_len = 0u;
    size_t commit_len = 0u;
    size_t name_len[LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS];

    (void)ctx;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
    }
    if (p == NULL || len < RM_HEADER ||
        memcmp(p, LVMPS_RELEASE_MANIFEST_MAGIC, 8u) != 0) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_MAGIC);
    }
    format = rm_rd_u32(p + 8);
    schema = rm_rd_u32(p + 12);
    flags = rm_rd_u32(p + 16);
    count = rm_rd_u32(p + 20);
    plen = (size_t)rm_rd_u64(p + 24);
    ph = rm_rd_u64(p + 32);
    mh = rm_rd_u64(p + 56);
    if (format != LVMPS_RELEASE_MANIFEST_FORMAT_V1 ||
        schema != LVMPS_RELEASE_MANIFEST_SCHEMA_V1) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_VERSION_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_VERSION);
    }
    if ((flags & ~(uint32_t)LV_RELEASE_MANIFEST_FLAG_REPRODUCIBLE) != 0u ||
        count == 0u || count > LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS ||
        plen > LVMPS_RELEASE_MANIFEST_MAX_BYTES - RM_HEADER ||
        len != RM_HEADER + plen) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_MALFORMED);
    }
    for (i = 40u; i < 56u; ++i) {
        if (p[i] != 0u) {
            return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_ARTIFACT_DETAIL_RELEASE_MALFORMED);
        }
    }
    payload = p + RM_HEADER;
    if (lvmps_fnv1a64(payload, plen) != ph) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_HASH);
    }
    {
        uint64_t h = 14695981039346656037ull;
        size_t k;
        for (k = 0u; k < 56u; ++k) {
            h ^= p[k];
            h *= 1099511628211ull;
        }
        for (k = 0u; k < plen; ++k) {
            h ^= payload[k];
            h *= 1099511628211ull;
        }
        if (h != mh) {
            return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_ARTIFACT_DETAIL_RELEASE_HASH);
        }
    }
    if (out == NULL || artifacts == NULL || count > artifact_cap ||
        str_arena == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    if (!rm_take_slice(payload, plen, &off, &repo_p, &repo_len,
                       LVMPS_RELEASE_TEXT_MAX) ||
        !rm_take_slice(payload, plen, &off, &commit_p, &commit_len,
                       LVMPS_RELEASE_TEXT_MAX)) {
        goto malformed;
    }
    if (!rm_commit_ok_n(commit_p, commit_len)) {
        goto malformed;
    }
    if (off + 24u + 80u + 4u > plen) {
        goto malformed;
    }
    out->image_format = rm_rd_u32(payload + off);
    out->abi_major = rm_rd_u32(payload + off + 4u);
    out->abi_minor = rm_rd_u32(payload + off + 8u);
    out->abi_patch = rm_rd_u32(payload + off + 12u);
    out->codec_version = rm_rd_u32(payload + off + 16u);
    out->type_schema_version = rm_rd_u32(payload + off + 20u);
    off += 24u;
    out->recipe_digest.algorithm = rm_rd_u32(payload + off);
    out->recipe_digest.reserved = rm_rd_u32(payload + off + 4u);
    memcpy(out->recipe_digest.bytes, payload + off + 8u, 32u);
    off += 40u;
    out->environment_digest.algorithm = rm_rd_u32(payload + off);
    out->environment_digest.reserved = rm_rd_u32(payload + off + 4u);
    memcpy(out->environment_digest.bytes, payload + off + 8u, 32u);
    off += 40u;
    if (!lvmps_artifact_digest_ok(&out->recipe_digest, false) ||
        !lvmps_artifact_digest_ok(&out->environment_digest, false)) {
        goto malformed;
    }
    if (rm_rd_u32(payload + off) != count) {
        goto malformed;
    }
    off += 4u;
    for (i = 0u; i < count; ++i) {
        if (!rm_take_slice(payload, plen, &off, &name_p[i], &name_len[i],
                           LVMPS_RELEASE_ARTIFACT_NAME_MAX)) {
            goto malformed;
        }
        if (!rm_name_ok_n(name_p[i], name_len[i])) {
            goto malformed;
        }
        if (i > 0u &&
            (name_len[i - 1u] == name_len[i] &&
             memcmp(name_p[i - 1u], name_p[i], name_len[i]) == 0)) {
            goto malformed;
        }
        if (i > 0u) {
            size_t min_len = name_len[i - 1u] < name_len[i] ? name_len[i - 1u]
                                                            : name_len[i];
            if (memcmp(name_p[i - 1u], name_p[i], min_len) > 0 ||
                (memcmp(name_p[i - 1u], name_p[i], min_len) == 0 &&
                 name_len[i - 1u] > name_len[i])) {
                goto malformed;
            }
        }
        if (off + 48u > plen) {
            goto malformed;
        }
        artifacts[i].digest.algorithm = rm_rd_u32(payload + off);
        artifacts[i].digest.reserved = rm_rd_u32(payload + off + 4u);
        memcpy(artifacts[i].digest.bytes, payload + off + 8u, 32u);
        artifacts[i].size = rm_rd_u64(payload + off + 40u);
        if (!lvmps_artifact_digest_ok(&artifacts[i].digest, true)) {
            goto malformed;
        }
        off += 48u;
    }
    if (off != plen) {
        goto malformed;
    }
    /* Copy strings into the NUL-terminated arena (C-string safe for crosscheck
     * and callers; the canonical input bytes are never modified). */
    out->repo = rm_arena_put(&str_arena, &arena_used, str_arena_cap, repo_p,
                             repo_len);
    out->commit = rm_arena_put(&str_arena, &arena_used, str_arena_cap, commit_p,
                               commit_len);
    if (out->repo == NULL || out->commit == NULL) {
        goto malformed;
    }
    for (i = 0u; i < count; ++i) {
        artifacts[i].name = rm_arena_put(&str_arena, &arena_used, str_arena_cap,
                                         name_p[i], name_len[i]);
        if (artifacts[i].name == NULL) {
            goto malformed;
        }
    }
    out->struct_size = sizeof(*out);
    out->format = format;
    out->schema = schema;
    out->flags = flags;
    out->artifacts = artifacts;
    out->artifact_count = count;
    if (info != NULL) {
        info->struct_size = sizeof(*info);
        info->format = format;
        info->schema = schema;
        info->artifact_count = count;
        info->flags = flags;
        info->payload_len = plen;
        info->payload_hash = ph;
        info->manifest_hash = mh;
        info->content_digest.algorithm = LVMPS_DIGEST_SHA256;
        info->content_digest.reserved = 0u;
        lvmps_sha256(p, len, info->content_digest.bytes);
    }
    return LV_OK;

malformed:
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
    }
    return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                               LVMPS_ARTIFACT_DETAIL_RELEASE_MALFORMED);
}

/* ------------------------------------------ signature & cross-checks */

lv_err lvmps_artifact_signature_check(const lv_signature_ref *sig,
                                      const lv_digest *content_digest,
                                      bool *out_valid, lv_diag *diag)
{
    if (out_valid != NULL) {
        *out_valid = false;
    }
    if (sig == NULL || content_digest == NULL) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE);
    }
    if (sig->struct_size != sizeof(*sig) ||
        sig->format != LVMPS_SIGNATURE_REF_FORMAT_V1 ||
        (sig->flags & LV_SIGNATURE_REF_FLAG_RESERVED_MASK) != 0u ||
        (sig->flags & LV_SIGNATURE_REF_FLAG_DETACHED) == 0u ||
        sig->reserved != 0u || sig->reserved2 != 0u || sig->reserved3 != 0u ||
        sig->scheme == NULL || sig->scheme[0] == '\0' ||
        strlen(sig->scheme) > LVMPS_SIGNATURE_SCHEME_MAX ||
        sig->key_ref == NULL || sig->key_ref[0] == '\0' ||
        strlen(sig->key_ref) > LVMPS_SIGNATURE_KEY_REF_MAX ||
        sig->locator == NULL || sig->locator[0] == '\0' ||
        strlen(sig->locator) > LVMPS_SIGNATURE_LOCATOR_MAX ||
        !lvmps_artifact_digest_ok(&sig->signed_digest, true)) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE);
    }
    if (memcmp(sig->signed_digest.bytes, content_digest->bytes, 32u) != 0) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE);
    }
    if (out_valid != NULL) {
        *out_valid = true;
    }
    return LV_OK;
}

static bool image_has_artifact(const lv_program_image *image, const char *name,
                               const lv_digest *digest)
{
    uint32_t i;
    for (i = 0u; i < image->artifact_count; ++i) {
        if (strcmp(image->artifacts[i].name, name) == 0 &&
            memcmp(image->artifacts[i].digest.bytes, digest->bytes, 32u) == 0) {
            return true;
        }
    }
    return false;
}

lv_err lvmps_artifact_release_crosscheck(struct lv_artifact_ctx *ctx,
                                         const lv_release_manifest *manifest,
                                         const lv_release_manifest_info *info,
                                         const lv_program_image *image,
                                         const lv_signature_ref *signature,
                                         lv_diag *diag)
{
    char hex[65];
    uint32_t i;

    (void)ctx;
    if (manifest == NULL || info == NULL || image == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    if ((manifest->flags & LV_RELEASE_MANIFEST_FLAG_REPRODUCIBLE) == 0u) {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_NOT_REPRODUCIBLE);
    }
    if ((image->flags & LV_IMAGE_FLAG_RESERVED_MASK) != 0u ||
        (image->flags & LV_IMAGE_FLAG_DEV_UNSIGNED) != 0u ||
        (image->flags & LV_IMAGE_FLAG_RELEASE_SIGNED) == 0u) {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_DEV_IMAGE);
    }
    if (image->signature_ref == NULL || image->signature_ref[0] == '\0') {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE_MISSING);
    }
    if (image->manifest_root == NULL || image->manifest_root[0] == '\0') {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_MANIFEST_REF);
    }
    lvmps_artifact_hex(info->content_digest.bytes, hex);
    if (strcmp(image->manifest_root, hex) != 0) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_MANIFEST_REF);
    }
    if (!lvmps_artifact_commit_ok(image->commit) ||
        strcmp(image->commit, manifest->commit) != 0) {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_COMMIT);
    }
    if (image->image_format != manifest->image_format ||
        image->abi_major != manifest->abi_major ||
        image->abi_minor != manifest->abi_minor ||
        image->abi_patch != manifest->abi_patch ||
        image->codec_version != manifest->codec_version ||
        image->type_schema_version != manifest->type_schema_version) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_VERSION_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_VERSION);
    }
    if (image->artifacts == NULL || image->artifact_count != manifest->artifact_count) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
    }
    for (i = 0u; i < image->artifact_count; ++i) {
        uint32_t j;
        for (j = 0u; j < i; ++j) {
            if (strcmp(image->artifacts[j].name, image->artifacts[i].name) == 0) {
                return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                           LV_REASON_TYPE_MISMATCH,
                                           LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
            }
        }
        if (image->artifacts[i].name == NULL ||
            lvmps_artifact_validate_name(image->artifacts[i].name, NULL) != LV_OK ||
            !lvmps_artifact_digest_ok(&image->artifacts[i].digest, true)) {
            return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
        }
    }
    for (i = 0u; i < manifest->artifact_count; ++i) {
        if (!image_has_artifact(image, manifest->artifacts[i].name,
                                &manifest->artifacts[i].digest)) {
            return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
        }
    }
    if (signature == NULL) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE);
    }
    {
        bool valid = false;
        lv_err serr = lvmps_artifact_signature_check(signature,
                                                     &info->content_digest,
                                                     &valid, diag);
        if (serr != LV_OK || !valid) {
            return serr != LV_OK
                       ? serr
                       : lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                             LV_REASON_TYPE_MISMATCH,
                                             LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE);
        }
    }
    if (strcmp(image->signature_ref, signature->locator) != 0) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE_REF);
    }
    return LV_OK;
}

/* Read and verify one release artifact object + name index. */
static lv_err release_artifact_check(struct lv_artifact_ctx *ctx,
                                     const lv_release_artifact *art,
                                     lv_diag *diag)
{
    char rel[1024];
    char hex[65];
    char *abs = NULL;
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_digest actual;
    lv_err err;

    err = lvmps_artifact_validate_name(art->name, diag);
    if (err != LV_OK) {
        return err;
    }
    /* name index must map the manifest name to the manifest digest */
    {
        char irel[1024];
        uint8_t *idx = NULL;
        size_t ilen = 0u;
        if (snprintf(irel, sizeof(irel), LVMPS_ARTIFACT_REL_NAMES "/%s",
                     art->name) >= (int)sizeof(irel)) {
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
        abs = lvmps_artifact_abs(ctx, irel);
        if (abs == NULL) {
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
        err = lvmps_artifact_read_alloc(abs, &idx, &ilen, 256u);
        free(abs);
        abs = NULL;
        if (err == LV_E_STALE_HANDLE) {
            return lvmps_artifact_diag(diag, LV_E_STALE_HANDLE,
                                       LV_REASON_HANDLE_STALE,
                                       LVMPS_ARTIFACT_DETAIL_MISSING);
        }
        if (err != LV_OK) {
            return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_ARTIFACT_DETAIL_IO);
        }
        if (ilen != 65u || idx[64] != (uint8_t)'\n' ||
            !lvmps_hex_decode((const char *)idx, 64u, actual.bytes, 32u)) {
            free(idx);
            return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_ARTIFACT_DETAIL_DIGEST);
        }
        free(idx);
        if (memcmp(actual.bytes, art->digest.bytes, 32u) != 0) {
            return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_ARTIFACT_DETAIL_DIGEST);
        }
    }
    lvmps_artifact_hex(art->digest.bytes, hex);
    (void)snprintf(rel, sizeof(rel), LVMPS_ARTIFACT_REL_OBJECTS "/%s", hex);
    abs = lvmps_artifact_abs(ctx, rel);
    if (abs == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    err = lvmps_artifact_read_alloc(abs, &buf, &len,
                                    (size_t)LVMPS_ARTIFACT_MAX_BYTES);
    free(abs);
    if (err == LV_E_STALE_HANDLE) {
        return lvmps_artifact_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                   LVMPS_ARTIFACT_DETAIL_MISSING);
    }
    if (err != LV_OK) {
        return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_ARTIFACT_DETAIL_IO);
    }
    if ((uint64_t)len != art->size) {
        free(buf);
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_SIZE);
    }
    actual.algorithm = LVMPS_DIGEST_SHA256;
    actual.reserved = 0u;
    lvmps_sha256(buf, len, actual.bytes);
    free(buf);
    if (memcmp(actual.bytes, art->digest.bytes, 32u) != 0) {
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_DIGEST);
    }
    return LV_OK;
}

lv_err lvmps_artifact_release_verify_artifacts(struct lv_artifact_ctx *ctx,
                                               const lv_release_manifest *manifest,
                                               uint32_t *out_verified,
                                               lv_diag *diag)
{
    uint32_t i;
    if (out_verified != NULL) {
        *out_verified = 0u;
    }
    for (i = 0u; i < manifest->artifact_count; ++i) {
        lv_err err = release_artifact_check(ctx, &manifest->artifacts[i], diag);
        if (err != LV_OK) {
            return err;
        }
        if (out_verified != NULL) {
            *out_verified = i + 1u;
        }
    }
    return LV_OK;
}

/* ------------------------------------------------- encode op */

lv_err lvmps_artifact_encode_release_manifest(void *ctxp,
                                              const lv_release_manifest *manifest,
                                              lv_bytes_out *out,
                                              lv_release_manifest_info *info,
                                              lv_diag *diag)
{
    struct lv_artifact_ctx *ctx = (struct lv_artifact_ctx *)ctxp;
    uint8_t *bytes = NULL;
    size_t len = 0u;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL) {
        out->len = 0u;
        if (out->buf == NULL && out->cap != 0u) {
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
    }
    if (ctx == NULL || out == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    err = manifest_serialize(ctx, manifest, &bytes, &len, info, diag);
    if (err != LV_OK) {
        return err;
    }
    if (out->cap < len) {
        out->len = len;
        free(bytes);
        return lvmps_artifact_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_SIZE);
    }
    memcpy(out->buf, bytes, len);
    out->len = len;
    free(bytes);
    lvmps_diag_clear(diag);
    return LV_OK;
}

/* ------------------------------------------------- verify_release op */

lv_err lvmps_artifact_verify_release(void *ctxp, lv_bytes_in manifest_bytes,
                                     const lv_program_image *image,
                                     const lv_signature_ref *signature,
                                     lv_release_verify_result *out,
                                     lv_diag *diag)
{
    struct lv_artifact_ctx *ctx = (struct lv_artifact_ctx *)ctxp;
    lv_release_manifest manifest;
    lv_release_manifest_info info;
    lv_release_artifact artifacts[LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS];
    char *str_arena = NULL;
    lv_err err;
    uint32_t verified = 0u;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
        out->signature_verified = 0u;
    }
    if (ctx == NULL || image == NULL || out == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    err = lvmps_artifact_lock(ctx, diag);
    if (err != LV_OK) {
        return err;
    }
    memset(&manifest, 0, sizeof(manifest));
    memset(&info, 0, sizeof(info));
    if (manifest_bytes.len > LVMPS_RELEASE_MANIFEST_MAX_BYTES ||
        manifest_bytes.ptr == NULL) {
        lvmps_artifact_unlock(ctx);
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_MALFORMED);
    }
    str_arena = (char *)malloc(manifest_bytes.len + 512u);
    if (str_arena == NULL) {
        lvmps_artifact_unlock(ctx);
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    err = lvmps_artifact_manifest_decode(ctx, manifest_bytes, &manifest,
                                         artifacts,
                                         LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS,
                                         str_arena, manifest_bytes.len + 512u,
                                         &info, diag);
    if (err != LV_OK) {
        free(str_arena);
        lvmps_artifact_unlock(ctx);
        return err;
    }
    err = lvmps_artifact_release_crosscheck(ctx, &manifest, &info, image,
                                            signature, diag);
    if (err != LV_OK) {
        free(str_arena);
        lvmps_artifact_unlock(ctx);
        return err;
    }
    err = lvmps_artifact_release_verify_artifacts(ctx, &manifest, &verified, diag);
    free(str_arena);
    lvmps_artifact_unlock(ctx);
    out->manifest = info;
    out->artifact_count = manifest.artifact_count;
    out->artifacts_verified = verified;
    out->signature_ref_consistent = err == LV_OK ? 1u : 0u;
    out->signature_verified = 0u;
    out->flags = LV_RELEASE_VERIFY_FLAG_UNVERIFIED_SIGNATURE |
                 LV_RELEASE_VERIFY_FLAG_REPRODUCIBLE_CLAIMED;
    if (err != LV_OK) {
        return err;
    }
    lvmps_diag_clear(diag);
    return LV_OK;
}

/* --------------------------------------------- reproducibility compare */

static lv_err check_repro_internal(const lv_build_attestation *runs,
                                   uint32_t run_count,
                                   lv_reproducibility_result *out,
                                   lv_diag *diag)
{
    uint32_t i;
    uint32_t j;

    if (out == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->first_diff_index = 0xFFFFFFFFu;
    out->first_diff_kind = LV_REPRO_DIFF_NONE;
    out->reason = LV_REASON_NONE;
    if (runs == NULL || run_count < LVMPS_BUILD_MIN_RUNS ||
        run_count > LVMPS_BUILD_MAX_RUNS) {
        out->flags = LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE |
                     LV_REPRO_RESULT_FLAG_INSUFFICIENT_RUNS;
        out->runs_compared = run_count;
        return lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                   LV_REASON_MISSING_COVERAGE,
                                   LVMPS_ARTIFACT_DETAIL_BUILD_RUNS);
    }
    for (i = 0u; i < run_count; ++i) {
        const lv_build_attestation *r = &runs[i];
        if (r->struct_size != sizeof(*r) || r->reserved != 0u ||
            r->reserved2 != 0u ||
            (r->flags & LV_BUILD_ATTESTATION_FLAG_RESERVED_MASK) != 0u ||
            !lvmps_artifact_commit_ok(r->commit) ||
            !lvmps_artifact_digest_ok(&r->recipe_digest, false) ||
            !lvmps_artifact_digest_ok(&r->environment_digest, false) ||
            r->artifacts == NULL || r->artifact_count == 0u ||
            r->artifact_count > LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS ||
            r->run_id == 0u) {
            out->flags = LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE |
                         LV_REPRO_RESULT_FLAG_RUNS_NOT_INDEPENDENT;
            out->runs_compared = run_count;
            return lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                       LV_REASON_MISSING_COVERAGE,
                                       LVMPS_ARTIFACT_DETAIL_BUILD_RUNS);
        }
        for (j = 0u; j < i; ++j) {
            if (runs[j].run_id == r->run_id) {
                out->flags = LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE |
                             LV_REPRO_RESULT_FLAG_RUNS_NOT_INDEPENDENT;
                out->runs_compared = run_count;
                return lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                           LV_REASON_MISSING_COVERAGE,
                                           LVMPS_ARTIFACT_DETAIL_BUILD_RUNS);
            }
        }
        for (j = 0u; j < r->artifact_count; ++j) {
            uint32_t k;
            if (r->artifacts[j].name == NULL ||
                lvmps_artifact_validate_name(r->artifacts[j].name, NULL) != LV_OK ||
                !lvmps_artifact_digest_ok(&r->artifacts[j].digest, true)) {
                out->flags = LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE;
                out->runs_compared = run_count;
                return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                           LV_REASON_TYPE_MISMATCH,
                                           LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
            }
            for (k = 0u; k < j; ++k) {
                if (strcmp(r->artifacts[k].name, r->artifacts[j].name) == 0) {
                    out->flags = LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE;
                    out->runs_compared = run_count;
                    return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                               LV_REASON_TYPE_MISMATCH,
                                               LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
                }
            }
        }
    }
    out->runs_compared = run_count;
    out->artifact_count = runs[0].artifact_count;
    /* Inputs: mode, clean/pinned flags, commit, recipe, environment. */
    for (i = 0u; i < run_count; ++i) {
        const lv_build_attestation *r = &runs[i];
        uint32_t need = LV_BUILD_ATTESTATION_FLAG_CLEAN_TREE |
                        LV_BUILD_ATTESTATION_FLAG_PINNED_ENV |
                        LV_BUILD_ATTESTATION_FLAG_PINNED_TIME;
        if (r->mode != LV_BUILD_MODE_RELEASE || (r->flags & need) != need ||
            strcmp(r->commit, runs[0].commit) != 0 ||
            memcmp(r->recipe_digest.bytes, runs[0].recipe_digest.bytes, 32u) != 0 ||
            memcmp(r->environment_digest.bytes,
                   runs[0].environment_digest.bytes, 32u) != 0) {
            out->reproducible = 0u;
            out->flags = LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE |
                         LV_REPRO_RESULT_FLAG_INPUT_MISMATCH;
            out->first_diff_kind = LV_REPRO_DIFF_INPUT;
            out->first_diff_index = 0xFFFFFFFFu;
            out->reason = LV_REASON_OUT_OF_SCOPE;
            return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                       LV_REASON_OUT_OF_SCOPE,
                                       LVMPS_ARTIFACT_DETAIL_BUILD_NOT_REPRODUCIBLE);
        }
    }
    /* Artifacts: every run must agree on the complete (name, digest, size) set. */
    for (i = 0u; i < runs[0].artifact_count; ++i) {
        const lv_release_artifact *a = &runs[0].artifacts[i];
        for (j = 1u; j < run_count; ++j) {
            uint32_t k;
            bool found = false;
            for (k = 0u; k < runs[j].artifact_count; ++k) {
                if (strcmp(runs[j].artifacts[k].name, a->name) == 0) {
                    found = true;
                    if (memcmp(runs[j].artifacts[k].digest.bytes,
                               a->digest.bytes, 32u) != 0) {
                        out->flags = LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE |
                                     LV_REPRO_RESULT_FLAG_DIGEST_MISMATCH;
                        out->first_diff_kind = LV_REPRO_DIFF_DIGEST;
                        out->first_diff_index = i;
                        out->first_diff_artifact = a->name;
                        out->reason = LV_REASON_OUT_OF_SCOPE;
                        return lvmps_artifact_diag(
                            diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_ARTIFACT_DETAIL_BUILD_NOT_REPRODUCIBLE);
                    }
                    if (runs[j].artifacts[k].size != a->size) {
                        out->flags = LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE |
                                     LV_REPRO_RESULT_FLAG_DIGEST_MISMATCH;
                        out->first_diff_kind = LV_REPRO_DIFF_SIZE;
                        out->first_diff_index = i;
                        out->first_diff_artifact = a->name;
                        out->reason = LV_REASON_OUT_OF_SCOPE;
                        return lvmps_artifact_diag(
                            diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_ARTIFACT_DETAIL_BUILD_NOT_REPRODUCIBLE);
                    }
                    break;
                }
            }
            if (!found) {
                out->flags = LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE |
                             LV_REPRO_RESULT_FLAG_ARTIFACT_SET_MISMATCH;
                out->first_diff_kind = LV_REPRO_DIFF_ARTIFACT_MISSING;
                out->first_diff_index = i;
                out->first_diff_artifact = a->name;
                out->reason = LV_REASON_OUT_OF_SCOPE;
                return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                           LV_REASON_OUT_OF_SCOPE,
                                           LVMPS_ARTIFACT_DETAIL_BUILD_NOT_REPRODUCIBLE);
            }
        }
    }
    for (j = 1u; j < run_count; ++j) {
        uint32_t k;
        for (k = 0u; k < runs[j].artifact_count; ++k) {
            const lv_release_artifact *b = &runs[j].artifacts[k];
            uint32_t m;
            bool found = false;
            for (m = 0u; m < runs[0].artifact_count; ++m) {
                if (strcmp(runs[0].artifacts[m].name, b->name) == 0) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                out->flags = LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE |
                             LV_REPRO_RESULT_FLAG_ARTIFACT_SET_MISMATCH;
                out->first_diff_kind = LV_REPRO_DIFF_ARTIFACT_EXTRA;
                out->first_diff_index = 0xFFFFFFFFu;
                out->first_diff_artifact = b->name;
                out->reason = LV_REASON_OUT_OF_SCOPE;
                return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                           LV_REASON_OUT_OF_SCOPE,
                                           LVMPS_ARTIFACT_DETAIL_BUILD_NOT_REPRODUCIBLE);
            }
        }
    }
    out->reproducible = 1u;
    out->flags = LV_REPRO_RESULT_FLAG_NONE;
    out->first_diff_kind = LV_REPRO_DIFF_NONE;
    out->first_diff_index = 0xFFFFFFFFu;
    out->first_diff_artifact = NULL;
    out->reason = LV_REASON_NONE;
    lvmps_diag_clear(diag);
    return LV_OK;
}

lv_err lvmps_artifact_check_reproducible(void *ctxp,
                                         const lv_build_attestation *runs,
                                         uint32_t run_count,
                                         lv_reproducibility_result *out,
                                         lv_diag *diag)
{
    (void)ctxp;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return check_repro_internal(runs, run_count, out, diag);
}

/* ------------------------------------------------- publish_release op */

lv_err lvmps_artifact_publish_release(void *ctxp,
                                      const lv_release_publish *spec,
                                      lv_release_publish_result *out,
                                      lv_diag *diag)
{
    struct lv_artifact_ctx *ctx = (struct lv_artifact_ctx *)ctxp;
    lv_release_manifest manifest;
    lv_release_manifest_info info;
    lv_release_artifact artifacts[LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS];
    lv_reproducibility_result repro;
    uint8_t *mbuf = NULL;
    size_t mlen = 0u;
    char *manifest_arena = NULL;
    lv_err err;
    uint32_t i;
    uint32_t written = 0u;
    uint32_t reused = 0u;
    uint8_t **src_bufs = NULL;
    size_t *src_lens = NULL;
    bool *src_done = NULL;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
    }
    if (ctx == NULL || spec == NULL || out == NULL ||
        spec->struct_size != sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->manifest == NULL || spec->image == NULL ||
        spec->builds == NULL || spec->sources == NULL ||
        spec->signature == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_RELEASE_ARGS);
    }
    if (spec->required_durability < LV_AT2_MULTI_FILE) {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                   LV_REASON_MISSING_COVERAGE,
                                   LVMPS_ARTIFACT_DETAIL_STORE_DURABILITY);
    }
    if (spec->required_durability > ctx->effective_durability ||
        spec->required_durability > LV_AT2_MULTI_FILE) {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                   LV_REASON_MISSING_COVERAGE,
                                   LVMPS_ARTIFACT_DETAIL_STORE_DURABILITY);
    }
    if (spec->build_count < LVMPS_BUILD_MIN_RUNS ||
        spec->build_count > LVMPS_BUILD_MAX_RUNS) {
        out->flags = LV_RELEASE_PUBLISH_FLAG_UNVERIFIED_SIGNATURE;
        return lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                   LV_REASON_MISSING_COVERAGE,
                                   LVMPS_ARTIFACT_DETAIL_BUILD_RUNS);
    }
    err = lvmps_artifact_lock(ctx, diag);
    if (err != LV_OK) {
        return err;
    }
    memset(&manifest, 0, sizeof(manifest));
    memset(&info, 0, sizeof(info));
    /* Build the canonical manifest from the in-memory manifest and validate. */
    err = manifest_serialize(ctx, spec->manifest, &mbuf, &mlen, &info, diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    if (spec->manifest->artifact_count > LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS ||
        spec->source_count != spec->manifest->artifact_count) {
        err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                  LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
        goto cleanup;
    }
    manifest_arena = (char *)malloc(mlen + 512u);
    if (manifest_arena == NULL) {
        err = lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                  LVMPS_ARTIFACT_DETAIL_ARGS);
        goto cleanup;
    }
    err = lvmps_artifact_manifest_decode(ctx, (lv_bytes_in){mbuf, mlen},
                                         &manifest, artifacts,
                                         LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS,
                                         manifest_arena, mlen + 512u, &info, diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    err = lvmps_artifact_release_crosscheck(ctx, &manifest, &info, spec->image,
                                            spec->signature, diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    err = check_repro_internal(spec->builds, spec->build_count, &repro, diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    /* Build outputs must equal the manifest artifact set exactly. */
    {
        uint32_t j;
        const lv_build_attestation *first = &spec->builds[0];
        if (first->artifact_count != manifest.artifact_count) {
            err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                      LV_REASON_TYPE_MISMATCH,
                                      LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
            goto cleanup;
        }
        for (i = 0u; i < manifest.artifact_count; ++i) {
            bool found = false;
            for (j = 0u; j < first->artifact_count; ++j) {
                if (strcmp(first->artifacts[j].name, manifest.artifacts[i].name) == 0) {
                    found = (memcmp(first->artifacts[j].digest.bytes,
                                    manifest.artifacts[i].digest.bytes, 32u) == 0 &&
                             first->artifacts[j].size == manifest.artifacts[i].size);
                    break;
                }
            }
            if (!found) {
                err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                          LV_REASON_TYPE_MISMATCH,
                                          LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
                goto cleanup;
            }
        }
    }
    /* Sources: exactly one local file per manifest artifact, content verified. */
    src_bufs = (uint8_t **)calloc(manifest.artifact_count, sizeof(uint8_t *));
    src_lens = (size_t *)calloc(manifest.artifact_count, sizeof(size_t));
    src_done = (bool *)calloc(manifest.artifact_count, sizeof(bool));
    if (src_bufs == NULL || src_lens == NULL || src_done == NULL) {
        err = lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                  LVMPS_ARTIFACT_DETAIL_ARGS);
        goto cleanup;
    }
    for (i = 0u; i < spec->source_count; ++i) {
        const lv_release_source *s = &spec->sources[i];
        uint32_t j;
        uint32_t idx = manifest.artifact_count;
        if (s->struct_size != sizeof(*s) || s->flags != 0u ||
            s->name == NULL || s->name[0] == '\0' || s->path == NULL ||
            s->path[0] == '\0') {
            err = lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                      LVMPS_ARTIFACT_DETAIL_RELEASE_ARGS);
            goto cleanup;
        }
        for (j = 0u; j < manifest.artifact_count; ++j) {
            if (strcmp(manifest.artifacts[j].name, s->name) == 0) {
                idx = j;
                break;
            }
        }
        if (idx == manifest.artifact_count || src_done[idx]) {
            err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                      LV_REASON_TYPE_MISMATCH,
                                      LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
            goto cleanup;
        }
        err = lvmps_artifact_read_alloc(s->path, &src_bufs[idx], &src_lens[idx],
                                        (size_t)LVMPS_ARTIFACT_MAX_BYTES);
        if (err != LV_OK) {
            err = lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                      LVMPS_ARTIFACT_DETAIL_IO);
            goto cleanup;
        }
        {
            lv_digest dg;
            dg.algorithm = LVMPS_DIGEST_SHA256;
            dg.reserved = 0u;
            lvmps_sha256(src_bufs[idx], src_lens[idx], dg.bytes);
            if (memcmp(dg.bytes, manifest.artifacts[idx].digest.bytes, 32u) != 0) {
                err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                          LV_REASON_TYPE_MISMATCH,
                                          LVMPS_ARTIFACT_DETAIL_DIGEST);
                goto cleanup;
            }
            if ((uint64_t)src_lens[idx] != manifest.artifacts[idx].size) {
                err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                          LV_REASON_TYPE_MISMATCH,
                                          LVMPS_ARTIFACT_DETAIL_SIZE);
                goto cleanup;
            }
        }
        src_done[idx] = true;
    }
    for (i = 0u; i < manifest.artifact_count; ++i) {
        if (!src_done[i]) {
            err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                      LV_REASON_TYPE_MISMATCH,
                                      LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS);
            goto cleanup;
        }
    }
    /* Ingest objects and name indexes (immutable; reusable on idempotent retry). */
    for (i = 0u; i < manifest.artifact_count; ++i) {
        char hex[65];
        char rel[1024];
        char *abs;
        uint8_t *old = NULL;
        size_t old_len = 0u;
        lv_store_write_result wres;
        bool existed = false;
        bool unsynced = false;
        bool already = false;
        lv_err rerr;
        lvmps_artifact_hex(manifest.artifacts[i].digest.bytes, hex);
        (void)snprintf(rel, sizeof(rel), LVMPS_ARTIFACT_REL_OBJECTS "/%s", hex);
        abs = lvmps_artifact_abs(ctx, rel);
        if (abs == NULL) {
            err = lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                      LVMPS_ARTIFACT_DETAIL_ARGS);
            goto cleanup;
        }
        rerr = lvmps_artifact_read_alloc(abs, &old, &old_len,
                                         (size_t)LVMPS_ARTIFACT_MAX_BYTES);
        free(abs);
        if (rerr == LV_OK) {
            lv_digest dg2;
            dg2.algorithm = LVMPS_DIGEST_SHA256;
            dg2.reserved = 0u;
            lvmps_sha256(old, old_len, dg2.bytes);
            already = (old_len == src_lens[i] &&
                       memcmp(dg2.bytes, manifest.artifacts[i].digest.bytes, 32u) == 0);
            free(old);
            if (!already) {
                err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                          LV_REASON_TYPE_MISMATCH,
                                          LVMPS_ARTIFACT_DETAIL_DIGEST);
                goto cleanup;
            }
            reused += 1u;
        } else if (rerr == LV_E_STALE_HANDLE) {
            memset(&wres, 0, sizeof(wres));
            err = lvmps_artifact_publish(ctx, rel, src_bufs[i], src_lens[i],
                                         LV_AT2_MULTI_FILE, &wres, &existed,
                                         &unsynced, diag);
            if (err != LV_OK) {
                if (unsynced) {
                    err = lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                              LV_REASON_UNKNOWN_OUTCOME,
                                              LVMPS_ARTIFACT_DETAIL_STORE_SYNC_UNKNOWN);
                }
                goto cleanup;
            }
            if (existed) {
                reused += 1u;
            } else {
                written += 1u;
            }
        } else {
            err = lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                      LVMPS_ARTIFACT_DETAIL_IO);
            goto cleanup;
        }
        /* name index */
        {
            char irel[1024];
            uint8_t idxb[66];
            char *iabs;
            uint8_t *oldi = NULL;
            size_t oldi_len = 0u;
            lv_err ierr;
            (void)snprintf(irel, sizeof(irel), LVMPS_ARTIFACT_REL_NAMES "/%s",
                           manifest.artifacts[i].name);
            memcpy(idxb, hex, 64u);
            idxb[64] = (uint8_t)'\n';
            idxb[65] = 0u;
            iabs = lvmps_artifact_abs(ctx, irel);
            if (iabs == NULL) {
                err = lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                          LVMPS_ARTIFACT_DETAIL_ARGS);
                goto cleanup;
            }
            ierr = lvmps_artifact_read_alloc(iabs, &oldi, &oldi_len, 256u);
            free(iabs);
            if (ierr == LV_OK) {
                bool same = (oldi_len == 65u && memcmp(oldi, idxb, 65u) == 0);
                free(oldi);
                if (!same) {
                    err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                              LV_REASON_TYPE_MISMATCH,
                                              LVMPS_ARTIFACT_DETAIL_CONFLICT);
                    goto cleanup;
                }
            } else if (ierr == LV_E_STALE_HANDLE) {
                memset(&wres, 0, sizeof(wres));
                err = lvmps_artifact_publish(ctx, irel, idxb, 65u,
                                             LV_AT2_MULTI_FILE, &wres, &existed,
                                             &unsynced, diag);
                if (err != LV_OK) {
                    if (unsynced) {
                        err = lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                                  LV_REASON_UNKNOWN_OUTCOME,
                                                  LVMPS_ARTIFACT_DETAIL_STORE_SYNC_UNKNOWN);
                    }
                    goto cleanup;
                }
                if (existed) {
                    char *iabs2 = lvmps_artifact_abs(ctx, irel);
                    uint8_t *oldi2 = NULL;
                    size_t oldi2_len = 0u;
                    lv_err r2 = iabs2 != NULL
                                    ? lvmps_artifact_read_alloc(iabs2, &oldi2,
                                                                &oldi2_len, 256u)
                                    : LV_E_NOT_READY;
                    free(iabs2);
                    if (r2 != LV_OK || oldi2_len != 65u ||
                        memcmp(oldi2, idxb, 65u) != 0) {
                        free(oldi2);
                        err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                                  LV_REASON_TYPE_MISMATCH,
                                                  LVMPS_ARTIFACT_DETAIL_CONFLICT);
                        goto cleanup;
                    }
                    free(oldi2);
                }
            } else {
                err = lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                          LVMPS_ARTIFACT_DETAIL_IO);
                goto cleanup;
            }
        }
    }
    /* Manifest last: logical commit point of the release. */
    {
        char hex[65];
        char rel[1024];
        char *abs;
        lv_store_write_result wres;
        bool existed = false;
        bool unsynced = false;
        lvmps_artifact_hex(info.content_digest.bytes, hex);
        (void)snprintf(rel, sizeof(rel), LVMPS_ARTIFACT_REL_MANIFESTS "/%s.rm", hex);
        memset(&wres, 0, sizeof(wres));
        err = lvmps_artifact_publish(ctx, rel, mbuf, mlen, LV_AT2_MULTI_FILE,
                                     &wres, &existed, &unsynced, diag);
        if (err != LV_OK || unsynced) {
            out->flags = LV_RELEASE_PUBLISH_FLAG_UNVERIFIED_SIGNATURE |
                         LV_RELEASE_PUBLISH_FLAG_REPRODUCIBLE |
                         (unsynced ? LV_RELEASE_PUBLISH_FLAG_MANIFEST_UNKNOWN : 0u);
            out->artifact_count = manifest.artifact_count;
            out->artifacts_written = written;
            out->artifacts_reused = reused;
            out->manifest = info;
            if (err == LV_OK) {
                err = lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                          LV_REASON_UNKNOWN_OUTCOME,
                                          LVMPS_ARTIFACT_DETAIL_STORE_SYNC_UNKNOWN);
            }
            goto cleanup;
        }
        if (existed) {
            uint8_t *oldm = NULL;
            size_t oldm_len = 0u;
            abs = lvmps_artifact_abs(ctx, rel);
            if (abs == NULL) {
                err = lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                          LVMPS_ARTIFACT_DETAIL_ARGS);
                goto cleanup;
            }
            err = lvmps_artifact_read_alloc(abs, &oldm, &oldm_len,
                                            LVMPS_RELEASE_MANIFEST_MAX_BYTES);
            free(abs);
            if (err != LV_OK || oldm_len != mlen ||
                memcmp(oldm, mbuf, mlen) != 0) {
                free(oldm);
                err = lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                          LV_REASON_TYPE_MISMATCH,
                                          LVMPS_ARTIFACT_DETAIL_RELEASE_HASH);
                goto cleanup;
            }
            free(oldm);
        }
        /* AT2 write-set verification: read the manifest back and re-hash. */
        abs = lvmps_artifact_abs(ctx, rel);
        if (abs == NULL) {
            err = lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                      LVMPS_ARTIFACT_DETAIL_ARGS);
            goto cleanup;
        }
        {
            uint8_t *chk = NULL;
            size_t chk_len = 0u;
            lv_digest dg;
            lv_err rerr = lvmps_artifact_read_alloc(abs, &chk, &chk_len,
                                                    LVMPS_RELEASE_MANIFEST_MAX_BYTES);
            free(abs);
            if (rerr != LV_OK || chk_len != mlen) {
                free(chk);
                out->flags = LV_RELEASE_PUBLISH_FLAG_UNVERIFIED_SIGNATURE |
                             LV_RELEASE_PUBLISH_FLAG_REPRODUCIBLE |
                             LV_RELEASE_PUBLISH_FLAG_MANIFEST_UNKNOWN;
                out->artifact_count = manifest.artifact_count;
                out->artifacts_written = written;
                out->artifacts_reused = reused;
                out->manifest = info;
                err = lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                          LV_REASON_UNKNOWN_OUTCOME,
                                          LVMPS_ARTIFACT_DETAIL_STORE_SYNC_UNKNOWN);
                goto cleanup;
            }
            dg.algorithm = LVMPS_DIGEST_SHA256;
            dg.reserved = 0u;
            lvmps_sha256(chk, chk_len, dg.bytes);
            free(chk);
            if (memcmp(dg.bytes, info.content_digest.bytes, 32u) != 0) {
                out->flags = LV_RELEASE_PUBLISH_FLAG_UNVERIFIED_SIGNATURE |
                             LV_RELEASE_PUBLISH_FLAG_REPRODUCIBLE |
                             LV_RELEASE_PUBLISH_FLAG_MANIFEST_UNKNOWN;
                out->artifact_count = manifest.artifact_count;
                out->artifacts_written = written;
                out->artifacts_reused = reused;
                out->manifest = info;
                err = lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                          LV_REASON_UNKNOWN_OUTCOME,
                                          LVMPS_ARTIFACT_DETAIL_STORE_SYNC_UNKNOWN);
                goto cleanup;
            }
        }
    }
    out->struct_size = sizeof(*out);
    out->flags = LV_RELEASE_PUBLISH_FLAG_UNVERIFIED_SIGNATURE |
                 LV_RELEASE_PUBLISH_FLAG_REPRODUCIBLE;
    out->artifact_count = manifest.artifact_count;
    out->artifacts_written = written;
    out->artifacts_reused = reused;
    out->manifest = info;
    err = LV_OK;

cleanup:
    if (src_bufs != NULL) {
        for (i = 0u; i < (spec != NULL && spec->manifest != NULL
                              ? spec->manifest->artifact_count
                              : 0u);
             ++i) {
            free(src_bufs[i]);
        }
    }
    free(src_bufs);
    free(src_lens);
    free(src_done);
    free(manifest_arena);
    free(mbuf);
    lvmps_artifact_unlock(ctx);
    return err;
}

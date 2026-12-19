/* lv-MPS v1.11 instance registration codec (D-3, store-owned versioned format).
 *
 * Canonical bytes are written as a STRUCTURE object under namespace "instances"
 * (instances/<name>); lv_recovery_instance.registration_digest is the SHA-256
 * of these bytes. Layout is documented in internal/store/store_internal.h:
 * 64-byte header (magic "LVMPS-IR", format=1, payload_len, payload_hash FNV,
 * header_hash FNV over header[0..31]||payload) + payload. Strings are
 * length-prefixed and NUL-terminated inside the payload so decode can borrow
 * NUL-terminated views directly from the caller's buffer (zero-copy).
 */
#include <lvmps/kernel/store.h>

#include "../../internal/store/store_internal.h"

#include <stdlib.h>
#include <string.h>

#define IR_HEADER 64u

static uint32_t ir_rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t ir_rd_u64(const uint8_t *p)
{
    return (uint64_t)ir_rd_u32(p) | ((uint64_t)ir_rd_u32(p + 4) << 32);
}

static void ir_wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void ir_wr_u64(uint8_t *p, uint64_t v)
{
    ir_wr_u32(p, (uint32_t)(v & 0xffffffffu));
    ir_wr_u32(p + 4, (uint32_t)(v >> 32));
}

static bool ir_str_ok(const char *s, size_t max_len)
{
    return s != NULL && strlen(s) <= max_len;
}

static bool ir_commit_ok(const char *s)
{
    size_t len;
    size_t i;
    if (s == NULL) {
        return false;
    }
    len = strlen(s);
    if (len != 40u && len != 64u) {
        return false;
    }
    for (i = 0u; i < len; ++i) {
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool ir_digest_ok(const lv_digest *d)
{
    size_t i;
    if (d->algorithm != LVMPS_DIGEST_SHA256 || d->reserved != 0u) {
        return false;
    }
    for (i = 0u; i < 32u; ++i) {
        if (d->bytes[i] != 0u) {
            return true;
        }
    }
    return false;
}

static bool ir_name_ok(const char *name)
{
    lv_diag tmp;
    return name != NULL && lvmps_store_validate_name(name, true, &tmp) == LV_OK;
}

static int ir_artifact_cmp(const void *a, const void *b)
{
    const lv_store_registration_artifact *x = (const lv_store_registration_artifact *)a;
    const lv_store_registration_artifact *y = (const lv_store_registration_artifact *)b;
    return strcmp(x->name, y->name);
}

static bool ir_append(uint8_t **buf, size_t *len, size_t *cap,
                      const uint8_t *data, size_t n)
{
    if (*len + n > *cap) {
        size_t ncap = *cap != 0u ? *cap : 512u;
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

static bool ir_append_str(uint8_t **buf, size_t *len, size_t *cap,
                          const char *s)
{
    uint32_t slen = (uint32_t)strlen(s);
    uint8_t tmp[4];
    ir_wr_u32(tmp, slen);
    return ir_append(buf, len, cap, tmp, 4u) &&
           ir_append(buf, len, cap, (const uint8_t *)s, slen) &&
           ir_append(buf, len, cap, (const uint8_t *)"", 1u);
}

static lv_err ir_fail(lv_diag *diag, lv_err err, lv_reason reason,
                      const char *detail)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->component_version = LVMPS_STORE_COMPONENT_VERSION;
        diag->component = LVMPS_STORE_COMPONENT;
        diag->detail = detail;
    }
    return err;
}

lv_err lvmps_store_registration_encode(const lv_store_instance_registration *rec,
                                       lv_bytes_out *out, lv_diag *diag)
{
    lv_store_registration_artifact *sorted = NULL;
    uint8_t *payload = NULL;
    size_t plen = 0u;
    size_t pcap = 0u;
    uint8_t *bytes = NULL;
    size_t total;
    uint32_t i;

    if (out != NULL) {
        out->len = 0u;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (rec == NULL || out == NULL || rec->struct_size != sizeof(*rec) ||
        rec->flags != 0u || rec->reserved != 0u || rec->reserved2 != 0u ||
        rec->format != LVMPS_STORE_REGISTRATION_FORMAT_V1 ||
        !lvmps_cell_id_valid(rec->cell) || rec->instance_generation == 0u ||
        rec->registration_generation == 0u ||
        !ir_str_ok(rec->instance_name, LVMPS_STORE_REGISTRATION_TEXT_MAX) ||
        rec->instance_name[0] == '\0' ||
        !ir_str_ok(rec->image_repo, LVMPS_STORE_REGISTRATION_TEXT_MAX) ||
        !ir_commit_ok(rec->image_commit) ||
        !ir_str_ok(rec->manifest_root, LVMPS_STORE_REGISTRATION_TEXT_MAX) ||
        !ir_str_ok(rec->compat_manifest, LVMPS_STORE_REGISTRATION_TEXT_MAX) ||
        !ir_str_ok(rec->signature_ref, LVMPS_STORE_REGISTRATION_TEXT_MAX) ||
        !ir_str_ok(rec->registered_by, LVMPS_STORE_REGISTRATION_TEXT_MAX) ||
        rec->registered_by[0] == '\0' ||
        rec->artifact_count > LVMPS_STORE_REGISTRATION_MAX_ARTIFACTS ||
        (rec->artifacts == NULL && rec->artifact_count != 0u)) {
        return ir_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_STORE_DETAIL_ARGS);
    }
    if ((rec->image_flags & LV_IMAGE_FLAG_RESERVED_MASK) != 0u) {
        return ir_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_STORE_DETAIL_ARGS);
    }
    {
        bool dev = (rec->image_flags & LV_IMAGE_FLAG_DEV_UNSIGNED) != 0u;
        bool rel = (rec->image_flags & LV_IMAGE_FLAG_RELEASE_SIGNED) != 0u;
        if (dev == rel ||
            (dev && rec->signature_ref[0] != '\0') ||
            (rel && rec->signature_ref[0] == '\0')) {
            return ir_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_STORE_DETAIL_ARGS);
        }
    }
    if (rec->image_format != LVMPS_IMAGE_FORMAT_VERSION) {
        return ir_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_STORE_DETAIL_ARGS);
    }
    if (rec->artifact_count > 0u) {
        sorted = (lv_store_registration_artifact *)malloc(
            rec->artifact_count * sizeof(*sorted));
        if (sorted == NULL) {
            return ir_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_STORE_DETAIL_ARGS);
        }
        for (i = 0u; i < rec->artifact_count; ++i) {
            if (rec->artifacts[i].name == NULL ||
                !ir_name_ok(rec->artifacts[i].name) ||
                !ir_digest_ok(&rec->artifacts[i].digest)) {
                free(sorted);
                return ir_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_STORE_DETAIL_ARGS);
            }
            sorted[i] = rec->artifacts[i];
        }
        qsort(sorted, rec->artifact_count, sizeof(*sorted), ir_artifact_cmp);
        for (i = 1u; i < rec->artifact_count; ++i) {
            if (strcmp(sorted[i - 1u].name, sorted[i].name) == 0) {
                free(sorted);
                return ir_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_STORE_DETAIL_ARGS);
            }
        }
    }
    {
        uint8_t tmp[8];
        ir_wr_u64(tmp, rec->cell.realm);
        if (!ir_append(&payload, &plen, &pcap, tmp, 8u)) goto oom;
        ir_wr_u64(tmp, rec->cell.instance);
        if (!ir_append(&payload, &plen, &pcap, tmp, 8u)) goto oom;
        ir_wr_u64(tmp, rec->cell.generation);
        if (!ir_append(&payload, &plen, &pcap, tmp, 8u)) goto oom;
        ir_wr_u64(tmp, rec->instance_generation);
        if (!ir_append(&payload, &plen, &pcap, tmp, 8u)) goto oom;
        ir_wr_u64(tmp, rec->registration_generation);
        if (!ir_append(&payload, &plen, &pcap, tmp, 8u)) goto oom;
        ir_wr_u64(tmp, rec->registered_at_ns);
        if (!ir_append(&payload, &plen, &pcap, tmp, 8u)) goto oom;
        ir_wr_u32(tmp, rec->image_flags);
        if (!ir_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        ir_wr_u32(tmp, rec->image_format);
        if (!ir_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        ir_wr_u32(tmp, rec->abi_major);
        if (!ir_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        ir_wr_u32(tmp, rec->abi_minor);
        if (!ir_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        ir_wr_u32(tmp, rec->abi_patch);
        if (!ir_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        ir_wr_u32(tmp, rec->codec_version);
        if (!ir_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        ir_wr_u32(tmp, rec->type_schema_version);
        if (!ir_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
        ir_wr_u32(tmp, rec->artifact_count);
        if (!ir_append(&payload, &plen, &pcap, tmp, 4u)) goto oom;
    }
    if (!ir_append_str(&payload, &plen, &pcap, rec->instance_name) ||
        !ir_append_str(&payload, &plen, &pcap, rec->image_repo) ||
        !ir_append_str(&payload, &plen, &pcap, rec->image_commit) ||
        !ir_append_str(&payload, &plen, &pcap, rec->manifest_root) ||
        !ir_append_str(&payload, &plen, &pcap, rec->compat_manifest) ||
        !ir_append_str(&payload, &plen, &pcap, rec->signature_ref) ||
        !ir_append_str(&payload, &plen, &pcap, rec->registered_by)) {
        goto oom;
    }
    for (i = 0u; i < rec->artifact_count; ++i) {
        uint8_t dg[40];
        uint8_t tmp[8];
        if (!ir_append_str(&payload, &plen, &pcap, sorted[i].name)) {
            goto oom;
        }
        memset(dg, 0, sizeof(dg));
        ir_wr_u32(dg, LVMPS_DIGEST_SHA256);
        memcpy(dg + 8, sorted[i].digest.bytes, 32u);
        if (!ir_append(&payload, &plen, &pcap, dg, 40u)) {
            goto oom;
        }
        ir_wr_u64(tmp, sorted[i].size);
        if (!ir_append(&payload, &plen, &pcap, tmp, 8u)) {
            goto oom;
        }
    }
    free(sorted);
    sorted = NULL;
    if (plen > LVMPS_STORE_REGISTRATION_MAX_BYTES - IR_HEADER) {
        free(payload);
        return ir_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_STORE_DETAIL_CAPACITY);
    }
    total = IR_HEADER + plen;
    if (out->buf == NULL && out->cap != 0u) {
        free(payload);
        return ir_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_STORE_DETAIL_ARGS);
    }
    if (out->cap < total) {
        out->len = total;
        free(payload);
        return ir_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_STORE_DETAIL_SIZE);
    }
    bytes = (uint8_t *)calloc(1u, total);
    if (bytes == NULL) {
        free(payload);
        return ir_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_STORE_DETAIL_ARGS);
    }
    memcpy(bytes, LVMPS_STORE_REGISTRATION_MAGIC, 8u);
    ir_wr_u32(bytes + 8, LVMPS_STORE_REGISTRATION_FORMAT_V1);
    ir_wr_u64(bytes + 16, (uint64_t)plen);
    ir_wr_u64(bytes + 24, lvmps_fnv1a64(payload, plen));
    {
        uint64_t h = 14695981039346656037ull;
        size_t k;
        for (k = 0u; k < 32u; ++k) {
            h ^= bytes[k];
            h *= 1099511628211ull;
        }
        for (k = 0u; k < plen; ++k) {
            h ^= payload[k];
            h *= 1099511628211ull;
        }
        ir_wr_u64(bytes + 32, h);
    }
    memcpy(bytes + IR_HEADER, payload, plen);
    free(payload);
    memcpy(out->buf, bytes, total);
    out->len = total;
    free(bytes);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;

oom:
    free(sorted);
    free(payload);
    return ir_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                   LVMPS_STORE_DETAIL_ARGS);
}

/* Read one NUL-terminated length-prefixed string at payload[off..plen). */
static bool ir_take_str(const uint8_t *payload, size_t plen, size_t *off,
                        const char **out, size_t max_len)
{
    uint32_t slen;
    if (*off + 4u > plen) {
        return false;
    }
    slen = ir_rd_u32(payload + *off);
    *off += 4u;
    if (slen > max_len || *off + slen + 1u > plen ||
        payload[*off + slen] != 0u) {
        return false;
    }
    *out = (const char *)(payload + *off);
    *off += slen + 1u;
    return true;
}

lv_err lvmps_store_registration_decode(lv_bytes_in bytes,
                                       lv_store_instance_registration *out,
                                       lv_store_registration_artifact *artifact_out,
                                       uint32_t artifact_cap,
                                       uint32_t *out_artifact_count,
                                       lv_diag *diag)
{
    const uint8_t *p;
    const uint8_t *payload;
    size_t len;
    size_t plen;
    size_t off = 0u;
    uint64_t ph;
    uint64_t hh;
    uint32_t count;
    uint32_t i;
    const char *names[7];

    if (out_artifact_count != NULL) {
        *out_artifact_count = 0u;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out == NULL || (bytes.ptr == NULL && bytes.len != 0u)) {
        return ir_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_STORE_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    p = bytes.ptr;
    len = bytes.len;
    if (p == NULL || len < IR_HEADER ||
        memcmp(p, LVMPS_STORE_REGISTRATION_MAGIC, 8u) != 0 ||
        ir_rd_u32(p + 8) != LVMPS_STORE_REGISTRATION_FORMAT_V1 ||
        ir_rd_u32(p + 12) != 0u) {
        goto corrupt;
    }
    plen = (size_t)ir_rd_u64(p + 16);
    ph = ir_rd_u64(p + 24);
    hh = ir_rd_u64(p + 32);
    if (plen > LVMPS_STORE_REGISTRATION_MAX_BYTES - IR_HEADER ||
        len != IR_HEADER + plen) {
        goto corrupt;
    }
    for (i = 40u; i < IR_HEADER; ++i) {
        if (p[i] != 0u) {
            goto corrupt;
        }
    }
    payload = p + IR_HEADER;
    if (lvmps_fnv1a64(payload, plen) != ph) {
        goto corrupt;
    }
    {
        uint64_t h = 14695981039346656037ull;
        size_t k;
        for (k = 0u; k < 32u; ++k) {
            h ^= p[k];
            h *= 1099511628211ull;
        }
        for (k = 0u; k < plen; ++k) {
            h ^= payload[k];
            h *= 1099511628211ull;
        }
        if (h != hh) {
            goto corrupt;
        }
    }
    if (plen < 80u) {
        goto corrupt;
    }
    out->struct_size = sizeof(*out);
    out->format = LVMPS_STORE_REGISTRATION_FORMAT_V1;
    out->cell.realm = ir_rd_u64(payload + 0u);
    out->cell.instance = ir_rd_u64(payload + 8u);
    out->cell.generation = ir_rd_u64(payload + 16u);
    out->instance_generation = ir_rd_u64(payload + 24u);
    out->registration_generation = ir_rd_u64(payload + 32u);
    out->registered_at_ns = ir_rd_u64(payload + 40u);
    out->image_flags = ir_rd_u32(payload + 48u);
    out->image_format = ir_rd_u32(payload + 52u);
    out->abi_major = ir_rd_u32(payload + 56u);
    out->abi_minor = ir_rd_u32(payload + 60u);
    out->abi_patch = ir_rd_u32(payload + 64u);
    out->codec_version = ir_rd_u32(payload + 68u);
    out->type_schema_version = ir_rd_u32(payload + 72u);
    count = ir_rd_u32(payload + 76u);
    off = 80u;
    if (count > LVMPS_STORE_REGISTRATION_MAX_ARTIFACTS ||
        !lvmps_cell_id_valid(out->cell) || out->instance_generation == 0u ||
        out->registration_generation == 0u ||
        out->image_format != LVMPS_IMAGE_FORMAT_VERSION ||
        (out->image_flags & LV_IMAGE_FLAG_RESERVED_MASK) != 0u) {
        goto corrupt;
    }
    {
        bool dev = (out->image_flags & LV_IMAGE_FLAG_DEV_UNSIGNED) != 0u;
        bool rel = (out->image_flags & LV_IMAGE_FLAG_RELEASE_SIGNED) != 0u;
        if (dev == rel) {
            goto corrupt;
        }
    }
    for (i = 0u; i < 7u; ++i) {
        if (!ir_take_str(payload, plen, &off, &names[i],
                         LVMPS_STORE_REGISTRATION_TEXT_MAX)) {
            goto corrupt;
        }
    }
    if (names[0][0] == '\0' || names[6][0] == '\0' || !ir_commit_ok(names[2])) {
        goto corrupt;
    }
    {
        bool dev = (out->image_flags & LV_IMAGE_FLAG_DEV_UNSIGNED) != 0u;
        if (dev && names[5][0] != '\0') {
            goto corrupt;
        }
        if (!dev && names[5][0] == '\0') {
            goto corrupt;
        }
    }
    if (off + (size_t)count * 52u > plen) {
        goto corrupt;
    }
    if (out_artifact_count != NULL) {
        *out_artifact_count = count;
    }
    if (artifact_out == NULL && count > 0u) {
        return ir_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_STORE_DETAIL_SIZE);
    }
    if (count > artifact_cap) {
        return ir_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_STORE_DETAIL_SIZE);
    }
    for (i = 0u; i < count; ++i) {
        const char *aname = NULL;
        if (!ir_take_str(payload, plen, &off, &aname,
                         LVMPS_RELEASE_ARTIFACT_NAME_MAX)) {
            goto corrupt;
        }
        if (!ir_name_ok(aname) || off + 48u > plen) {
            goto corrupt;
        }
        if (i > 0u && strcmp(artifact_out[i - 1u].name, aname) >= 0) {
            goto corrupt;
        }
        artifact_out[i].name = aname;
        memset(&artifact_out[i].digest, 0, sizeof(artifact_out[i].digest));
        artifact_out[i].digest.algorithm = ir_rd_u32(payload + off);
        artifact_out[i].digest.reserved = ir_rd_u32(payload + off + 4u);
        memcpy(artifact_out[i].digest.bytes, payload + off + 8u, 32u);
        artifact_out[i].size = ir_rd_u64(payload + off + 40u);
        if (!ir_digest_ok(&artifact_out[i].digest)) {
            goto corrupt;
        }
        off += 48u;
    }
    if (off != plen) {
        goto corrupt;
    }
    out->instance_name = names[0];
    out->image_repo = names[1];
    out->image_commit = names[2];
    out->manifest_root = names[3];
    out->compat_manifest = names[4];
    out->signature_ref = names[5];
    out->registered_by = names[6];
    out->artifacts = count > 0u ? artifact_out : NULL;
    out->artifact_count = count;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;

corrupt:
    if (artifact_out != NULL) {
        for (i = 0u; i < artifact_cap; ++i) {
            memset(&artifact_out[i], 0, sizeof(artifact_out[i]));
        }
    }
    memset(out, 0, sizeof(*out));
    return ir_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                   LVMPS_STORE_DETAIL_CORRUPT);
}

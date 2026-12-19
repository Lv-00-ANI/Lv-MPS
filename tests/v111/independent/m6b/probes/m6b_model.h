/* M6b independent oracle model (V lane, task-50).
 *
 * Independent reimplementation of the public canonical formats and hashes
 * defined in include/lvmps/{common.h, type.h, kernel/binding.h,
 * kernel/image.h, kernel/store.h}: FNV-1a 64, SHA-256, binding canonical
 * bytes, LVMPS-BR envelope, LVMPS-RM release manifest, LVMPS-TS snapshot
 * header/hashes, first-difference offset. No implementation helper and no
 * implementation expected table is used.
 */
#ifndef M6B_MODEL_H
#define M6B_MODEL_H

#include <lvmps/common.h>
#include <lvmps/type.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/store.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint64_t m6bv_fnv1a64(const void *data, size_t len);
void m6bv_sha256(const void *data, size_t len, uint8_t out[32]);
int m6bv_sha256_file(const char *path, uint8_t out[32]);
void m6bv_digest_sha256(const void *data, size_t len, lv_digest *out);
int m6bv_digest_eq(const lv_digest *a, const lv_digest *b);
int m6bv_digest_is_zero(const lv_digest *d);
void m6bv_hex(const uint8_t *in, size_t n, char *out);
size_t m6bv_first_diff(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen);

/* Binding canonical bytes (binding.h layout). content_hash is recomputed and
 * appended; a non-zero rec->content_hash is not copied. */
size_t m6bv_binding_size(const lv_binding_record *rec);
size_t m6bv_binding_write(const lv_binding_record *rec, uint8_t *out, size_t cap);
int m6bv_binding_verify_bytes(const uint8_t *buf, size_t len);

/* LVMPS-BR persistent binding envelope (store.h): 64-byte header + payload. */
size_t m6bv_br_build(const uint8_t *payload, size_t plen, uint8_t *out, size_t cap);
int m6bv_br_parse(const uint8_t *env, size_t len, const uint8_t **payload, size_t *plen);

/* LVMPS-TS snapshot container header (type.h). Validates magic, hashes and
 * bounds; does not interpret the payload. */
typedef struct m6bv_ts_view {
    uint32_t format;
    uint32_t schema;
    uint32_t type_contract;
    uint32_t flags;
    uint64_t generation;
    uint32_t checker_count;
    uint32_t type_count;
    uint64_t payload_len;
    uint64_t payload_hash;
    uint64_t snapshot_hash;
    lv_digest content_digest;
} m6bv_ts_view;
int m6bv_ts_parse(const uint8_t *bytes, size_t len, m6bv_ts_view *out);

/* LVMPS-RM release manifest (image.h). Independent canonical encoder/parser. */
#define M6BV_RM_MAX_ARTS 16u
typedef struct m6bv_rm_art {
    char name[LVMPS_RELEASE_ARTIFACT_NAME_MAX + 1u];
    uint8_t digest[32];
    uint64_t size;
} m6bv_rm_art;

typedef struct m6bv_rm_view {
    uint32_t format;
    uint32_t schema;
    uint32_t flags;
    uint32_t artifact_count;
    uint64_t payload_len;
    uint64_t payload_hash;
    uint64_t manifest_hash;
    lv_digest content_digest;
    char repo[LVMPS_RELEASE_TEXT_MAX + 1u];
    char commit[65];
    uint32_t image_format;
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t abi_patch;
    uint32_t codec_version;
    uint32_t type_schema_version;
    uint8_t recipe_digest[32];
    uint8_t environment_digest[32];
    m6bv_rm_art arts[M6BV_RM_MAX_ARTS];
} m6bv_rm_view;

/* Encode canonical bytes; fills payload_len/payload_hash/manifest_hash/
 * content_digest/artifact_count in *view. Returns total length or 0 on error
 * (bad fields / capacity). If out == NULL, returns required length after
 * filling view. */
size_t m6bv_rm_encode(m6bv_rm_view *view, uint8_t *out, size_t cap);

/* Parse and validate canonical bytes. Returns 0 on success, non-zero on any
 * malformed/tampered input (the caller records the specific reason). */
int m6bv_rm_parse(const uint8_t *bytes, size_t len, m6bv_rm_view *out);

#ifdef __cplusplus
}
#endif

#endif /* M6B_MODEL_H */
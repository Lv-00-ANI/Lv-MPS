/* lv-MPS v1.11 internal SHA-256 + hex helpers for store/artifact (NOT public ABI).
 *
 * SHA-256 is used for content addressing (objects, snapshots, artifacts,
 * release manifests) and is the digest type of lv_digest. FNV-1a 64 remains the
 * traceability/integrity hash defined by common.h. */
#ifndef LVMPS_INTERNAL_STORE_HASH_H
#define LVMPS_INTERNAL_STORE_HASH_H

#include <lvmps/common.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void lvmps_sha256(const void *data, size_t len, uint8_t out[32]);
void lvmps_sha256_hex(const uint8_t digest[32], char out[65]);
/* Lowercase hex of arbitrary bytes (out must hold len*2+1). */
void lvmps_hex_encode(const uint8_t *data, size_t len, char *out);
/* Parse exact-length lowercase hex into bytes; returns false on bad input. */
bool lvmps_hex_decode(const char *hex, size_t hex_len, uint8_t *out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_STORE_HASH_H */

/* M8 independent oracle helpers: self-contained SHA-256 and file digest.
 * Derived from FIPS 180-4; independent of implementation internals. */
#ifndef M8V_MODEL_H
#define M8V_MODEL_H
#include <stdint.h>
#include <stddef.h>
#include <lvmps/common.h>
#include <lvmps/abi.h>
#include <lvmps/kernel/image.h>
void m8v_sha256(const void *data, size_t len, uint8_t out[32]);
int m8v_sha256_file(const char *path, lv_digest *out);
int m8v_sha256_self_check(void);
#endif /* M8V_MODEL_H */

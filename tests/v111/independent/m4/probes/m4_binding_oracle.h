/* M4 independent binding canonical-byte oracle (V lane, task-45).
 *
 * Reimplements the canonical little-endian layout and FNV-1a 64 from
 * include/lvmps/kernel/binding.h without calling implementation helpers. Used
 * to cross-check lvmps_binding_encode/content_hash and to build tamper cases.
 */
#ifndef M4_BINDING_ORACLE_H
#define M4_BINDING_ORACLE_H

#include <lvmps/common.h>
#include <lvmps/kernel/binding.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint64_t m4v_fnv1a64(const void *data, size_t len);

/* Canonical length for the record kind (including trailing content_hash); 0 on
 * unknown kind. */
size_t m4v_binding_canonical_size(const lv_binding_record *rec);

/* Write canonical bytes (with trailing FNV computed over the preceding bytes)
 * into out[0..cap-1]. Returns total canonical length; writes nothing and
 * returns 0 if cap is too small or record fields are out of range. Never reads
 * rec->content_hash into the output. */
size_t m4v_binding_canonical_write(const lv_binding_record *rec, uint8_t *out,
                                   size_t cap);

/* Independent validation of self-contained invariants; returns 0 if the record
 * looks canonical to the oracle, else non-zero. Used only to guard test vectors
 * before comparing with the implementation. */
int m4v_binding_oracle_check(const lv_binding_record *rec);

/* FNV-1a 64 of input with last 8 bytes treated as the trailing hash: returns 1
 * if input len == canonical size and the trailing hash matches. */
int m4v_binding_verify_bytes(const uint8_t *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* M4_BINDING_ORACLE_H */

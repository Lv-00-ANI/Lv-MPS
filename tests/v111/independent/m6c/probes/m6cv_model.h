/* M6c independent oracle helpers: hashes and canonical encodings derived from
 * the frozen public header comments (update.h L124-L141) and D13/P-013,
 * NOT from implementation internals. */
#ifndef M6CV_MODEL_H
#define M6CV_MODEL_H

#include <stdint.h>
#include <stddef.h>
#include <lvmps/common.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/update.h>
#include <lvmps/kernel/process.h>

uint64_t m6cv_fnv1a64(const void *data, size_t len);
uint64_t m6cv_fnv1a64_cont(uint64_t h, const void *data, size_t len);
void m6cv_sha256(const void *data, size_t len, uint8_t out[32]);
void m6cv_sha256_file(const char *path, lv_digest *out);
int m6cv_self_check(void);

/* Canonical A2 contract hash from update.h L127-L131. */
uint64_t m6cv_a2_contract_hash(const lv_update_a2_contract *c);

/* Canonical artifact_set_digest from update.h L132-L134. */
uint64_t m6cv_artifact_set_digest(const lv_program_image *img);

/* Canonical takeover_list_digest per host contract report 4.3 / D-9:
 * FNV1a64(u32 count || sorted by cell id: u64 realm, instance, generation,
 * instance_generation, execution_generation || str image_commit ||
 * i64 pid || u64 start_time || u64 boot_generation). */
uint64_t m6cv_takeover_digest(const lv_control_instance *insts, uint32_t n);

uint64_t m6cv_self_start_time(void);

#endif /* M6CV_MODEL_H */
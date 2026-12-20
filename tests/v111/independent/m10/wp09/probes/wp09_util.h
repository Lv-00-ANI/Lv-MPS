/* WP-09 independent verification helpers (task-91).
 *
 * Probe-local helpers derived from the frozen public headers and the published
 * LVMPS-TS container layout in include/lvmps/type.h.  No implementation header
 * is included here.  The first-difference oracle and FNV-1a implementation are
 * independent re-derivations; they are not copied from src/v111.
 */
#ifndef WP09_UTIL_H
#define WP09_UTIL_H

#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/type.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct wp09_derived_parts {
    lv_type_ref member;
    lv_type_composition comp;
    lv_model_scope scope;
    lv_type_ownership own;
} wp09_derived_parts;

typedef struct wp09_derived_spec {
    uint64_t parent_id;
    uint64_t parent_ver;
    uint64_t type_id;
    uint64_t type_ver;
    uint32_t tag;
    uint32_t inherit;
    const char *name;
    const char *summary;
    const char *checker_id;
    uint64_t checker_hash;
    uint32_t checker_ver;
    uint64_t member_id;
    uint64_t member_ver;
    const uint8_t *evidence_data;
    uint32_t evidence_len;
} wp09_derived_spec;

typedef struct wp09_header {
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
} wp09_header;

enum { WP09_DIFF_EQUAL = 0, WP09_DIFF_CONTENT = 1, WP09_DIFF_LENGTH = 2 };

/* Independent FNV-1a 64 (not the library implementation). */
uint64_t wp09_fnv1a(const uint8_t *data, size_t len);

/* Independent byte-difference oracle: 0-based first differing byte; when one
 * string is a strict prefix, offset = min(alen, blen) and kind LENGTH. */
int wp09_oracle_diff(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen,
                     uint64_t *first_off, int *kind, uint64_t *common_prefix);

/* Little-endian readers/writers. */
uint32_t wp09_rd_u32(const uint8_t *p);
uint64_t wp09_rd_u64(const uint8_t *p);
void wp09_wr_u32(uint8_t *p, uint32_t v);
void wp09_wr_u64(uint8_t *p, uint64_t v);

/* Parse the fixed 64-byte container header (magic + fields).  Returns 1 on
 * header shape success (length >= 64 and magic match), 0 otherwise. */
int wp09_parse_header(const uint8_t *buf, size_t len, wp09_header *out);

/* Container snapshot_hash = FNV-1a over header bytes 0..55 || payload (the
 * snapshot_hash field itself at 56..63 is excluded). */
uint64_t wp09_container_hash(const uint8_t *buf, size_t len);

/* Recompute payload_hash (off 48) and snapshot_hash (off 56) after a crafted
 * change to a structurally valid container.  length must be >= 64. */
void wp09_recompute_container_hashes(uint8_t *buf, size_t len);

/* Offset in the full container of the type_section's u32 count (payload walk
 * using only the published checker_record layout).  Returns 0 if malformed. */
size_t wp09_type_section_offset(const uint8_t *buf, size_t len);

int wp09_err_is(lv_err err, const lv_diag *diag, lv_err want_err,
                lv_reason want_reason, const char *want_detail);
void wp09_fmt_diag(const lv_diag *diag, lv_err err, char *buf, size_t cap);

void wp09_derived_fill(lv_type_derived_registration *reg, wp09_derived_parts *parts,
                       const wp09_derived_spec *s);

/* Public-ABI convenience wrappers used by several probes. */
lv_err wp09_root_dep(const lv_type_system_ops *ts, lv_checker_dep *dep,
                     uint64_t *base_type_id, lv_diag *diag);
lv_err wp09_register_checker(const lv_type_system_ops *ts, const char *id,
                             uint64_t type_id, uint64_t type_version,
                             uint64_t content_hash,
                             lv_err (*check)(void *, const lv_checker_query *, lv_verdict *),
                             void *check_ctx, lv_checker_record *out, lv_diag *diag);
lv_err wp09_export_to(const lv_type_system_ops *ts, uint8_t *buf, size_t cap,
                      size_t *out_len, lv_type_snapshot_info *info,
                      lv_diag *diag);
lv_err wp09_export_alloc(const lv_type_system_ops *ts, uint8_t **out,
                         size_t *out_len, lv_type_snapshot_info *info,
                         lv_diag *diag);
lv_err wp09_import_buf(const lv_type_system_ops *ts, const uint8_t *buf, size_t len,
                       uint32_t flags, uint64_t expected_generation,
                       uint64_t expected_snapshot_hash,
                       lv_type_snapshot_import_result *res, lv_diag *diag);
lv_err wp09_compare(const lv_type_system_ops *ts, const uint8_t *buf, size_t len,
                    lv_type_snapshot_diff *out, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* WP09_UTIL_H */

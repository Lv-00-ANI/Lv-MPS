/* M6b independent verification scenario helpers (V lane, task-50).
 * Only public headers; no implementation-internal state.
 */
#ifndef M6B_HELPERS_H
#define M6B_HELPERS_H

#include "m6b_fixture.h"
#include "m6b_model.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Error triple checks. detail comparison is exact (NULL detail never matches
 * a non-NULL expected detail). */
int m6b_expect_err(lv_err err, const lv_diag *diag, lv_err want_err,
                   lv_reason want_reason, const char *want_detail);
/* Same but accepts either of two (err,reason) pairs permitted by a header
 * ambiguity; detail still exact. */
int m6b_expect_err_alt(lv_err err, const lv_diag *diag,
                       lv_err e1, lv_reason r1,
                       lv_err e2, lv_reason r2, const char *want_detail);
int m6b_expect_err_detail(lv_err err, const lv_diag *diag, const char *want_detail);
void m6b_fmt_diag(const lv_diag *diag, lv_err err, char *buf, size_t cap);

/* Directory/file utilities for external observation. */
int m6b_dir_exists(const char *path);
int m6b_file_exists(const char *path);
int m6b_mkdir_p(const char *path);
/* Run a shell command (PATH inherited) and capture combined output; returns
 * exit status or -1 on spawn failure. */
int m6b_run_capture(const char *cmd, char *out, size_t cap);
/* git -C <repo> <args...> capture; returns git exit code or -1. */
int m6b_git_capture(const char *repo, const char *args, char *out, size_t cap);
/* Copy a file (e.g. plugin .so) into a directory. */
int m6b_copy_file(const char *src, const char *dst);

/* Store helpers (all call public ops through the opened store handle). */
lv_err m6b_store_publish(lv_store *s, uint32_t area, const char *ns,
                         const char *name, const void *data, size_t len,
                         const char *source_path, uint32_t required,
                         lv_store_write_result *out, lv_diag *diag);
lv_err m6b_store_read(lv_store *s, uint32_t area, const char *ns,
                      const char *name, const char *revision,
                      const lv_digest *expected_digest,
                      uint8_t *buf, size_t cap, size_t *out_len,
                      lv_store_object_info *info, lv_diag *diag);
lv_err m6b_store_append_log(lv_store *s, uint64_t writer_id, uint32_t kind,
                            lv_op_id op, lv_cell_id subject,
                            const void *payload, size_t len,
                            uint32_t required,
                            lv_store_log_append_result *out, lv_diag *diag);
lv_err m6b_store_scan_log(lv_store *s, uint64_t writer_id,
                          uint64_t from_sequence,
                          lv_log_record *records, uint32_t record_cap,
                          uint8_t *payload_buf, size_t payload_cap,
                          lv_store_log_scan_result *out, lv_diag *diag);
lv_err m6b_store_cache_put(lv_store *s, uint64_t type_id, uint64_t type_version,
                           uint64_t content_hash, uint64_t created_by,
                           const void *payload, size_t len, uint32_t required,
                           lv_store_write_result *out, lv_diag *diag);
lv_err m6b_store_cache_get(lv_store *s, uint64_t type_id, uint64_t type_version,
                           uint64_t content_hash, uint64_t cache_digest,
                           uint64_t created_by, uint8_t *buf, size_t cap,
                           size_t *out_len, lv_cache_info *info, lv_diag *diag);
void m6b_cache_key_init(lv_cache_key *k, uint64_t type_id, uint64_t type_version,
                        uint64_t content_hash, uint64_t created_by,
                        const void *payload, size_t len);

/* Binding record builders (fields validated by the independent oracle; the
 * server still validates). domain/realm identify the logical key; gen >= 1. */
void m6b_bind_auth_default(lv_binding_record *r, uint64_t realm, uint64_t domain,
                           uint64_t gen);
void m6b_bind_auth_user(lv_binding_record *r, uint64_t realm, uint64_t domain,
                        uint64_t gen, uint64_t provider_id_hash, uint64_t issuer_id_hash);
void m6b_bind_disposal_default(lv_binding_record *r, uint64_t realm, uint64_t domain,
                               uint64_t gen, uint64_t issuer_id_hash);
void m6b_bind_mode_grant(lv_binding_record *r, uint64_t realm, uint64_t domain,
                         uint64_t gen, uint64_t grantor_id_hash,
                         uint32_t subject_relation);
/* Build a TYPE_BINDING matching the given type record (cell scope). */
void m6b_bind_type_match(lv_binding_record *r, const lv_type_record *type,
                         const lv_cell_id *cell, uint64_t gen);
/* Build a TYPE_BINDING that cannot match any registered type. */
void m6b_bind_type_foreign(lv_binding_record *r, const lv_cell_id *cell,
                           uint64_t gen);

/* Construct a valid originating cell id in the fixture realm. */
lv_cell_id m6b_cell_id(uint64_t instance, uint64_t generation);
lv_op_id m6b_op_id(uint64_t seq);

#ifdef __cplusplus
}
#endif

#endif /* M6B_HELPERS_H */

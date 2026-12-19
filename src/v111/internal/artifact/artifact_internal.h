/* lv-MPS v1.11 internal artifact/release helpers (NOT public ABI).
 *
 * Provider layout under root_path (independent artifact area; no store handle):
 *   dev/<name>                          dev local cache (unsigned, no guarantee)
 *   release/objects/<sha256hex>         content-addressed immutable release object
 *   release/names/<name>                name -> "<sha256hex>\\n" index
 *   release/manifests/<sha256hex>.rm    canonical LVMPS-RM manifest (commit point)
 * Provider open: lvmps_artifact_provider_open(root_path, flags=0, &ops, &diag);
 * close: lvmps_artifact_provider_close(ops) (call once; NULL is a no-op).
 * Test-only fault injection: LVMPS_ARTIFACT_FAULT at provider open
 * (comma-separated: fsync_file_fail, fsync_dir_fail, rename_fail, write_fail,
 * enospc) injected at the real fsync/rename/write boundary.
 */
#ifndef LVMPS_INTERNAL_ARTIFACT_H
#define LVMPS_INTERNAL_ARTIFACT_H

#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/store.h>

#include "../store/store_hash.h"

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_ARTIFACT_COMPONENT "kplug.artifact"
#define LVMPS_ARTIFACT_COMPONENT_VERSION 1u
#define LVMPS_ARTIFACT_REL_DEV "dev"
#define LVMPS_ARTIFACT_REL_RELEASE "release"
#define LVMPS_ARTIFACT_REL_OBJECTS "release/objects"
#define LVMPS_ARTIFACT_REL_NAMES "release/names"
#define LVMPS_ARTIFACT_REL_MANIFESTS "release/manifests"
#define LVMPS_ARTIFACT_MAX_BYTES (1ull << 30)

enum {
    LVMPS_ARTIFACT_FAULT_NONE = 0,
    LVMPS_ARTIFACT_FAULT_FSYNC_FILE = 1u << 0,
    LVMPS_ARTIFACT_FAULT_FSYNC_DIR = 1u << 1,
    LVMPS_ARTIFACT_FAULT_RENAME = 1u << 2,
    LVMPS_ARTIFACT_FAULT_WRITE = 1u << 3,
    LVMPS_ARTIFACT_FAULT_ENOSPC = 1u << 4
};

struct lv_artifact_ctx {
    char *root_path;
    uint32_t effective_durability; /* AT2 on a working POSIX area */
    uint32_t fault_mask;
    uint64_t staging_counter;
    pthread_mutex_t lock;
};

lv_err lvmps_artifact_diag(lv_diag *diag, lv_err err, lv_reason reason,
                           const char *detail);
lv_err lvmps_artifact_lock(struct lv_artifact_ctx *ctx, lv_diag *diag);
void lvmps_artifact_unlock(struct lv_artifact_ctx *ctx);

lv_err lvmps_artifact_validate_name(const char *name, lv_diag *diag);
bool lvmps_artifact_digest_ok(const lv_digest *d, bool require_nonzero);
bool lvmps_artifact_commit_ok(const char *commit);
void lvmps_artifact_hex(const uint8_t d[32], char out[65]);

/* Filesystem helpers relative to ctx->root_path. */
char *lvmps_artifact_abs(struct lv_artifact_ctx *ctx, const char *rel);
lv_err lvmps_artifact_read_alloc(const char *abs, uint8_t **out, size_t *len,
                                 size_t max_bytes);
/* Atomic create-only publish (staging + fsync file + link + fsync dir). */
lv_err lvmps_artifact_publish(struct lv_artifact_ctx *ctx, const char *rel,
                              const uint8_t *data, size_t len,
                              uint32_t sync_level, lv_store_write_result *out,
                              bool *out_existed, bool *out_unsynced,
                              lv_diag *diag);

/* Manifest/signature helpers shared by verify_release and publish_release. */
lv_err lvmps_artifact_signature_check(const lv_signature_ref *sig,
                                      const lv_digest *content_digest,
                                      bool *out_valid, lv_diag *diag);
lv_err lvmps_artifact_manifest_encode(struct lv_artifact_ctx *ctx,
                                      const lv_release_manifest *manifest,
                                      lv_bytes_out *out,
                                      lv_release_manifest_info *info,
                                      lv_diag *diag);
/* Decode a canonical LVMPS-RM manifest. Strings (repo, commit, artifact names)
 * are copied into the caller-provided NUL-terminated string arena
 * (str_arena, capacity >= manifest bytes + 512 is sufficient); the canonical
 * input bytes are never modified and are not required to be NUL-terminated
 * after any field. */
lv_err lvmps_artifact_manifest_decode(struct lv_artifact_ctx *ctx,
                                      lv_bytes_in bytes,
                                      lv_release_manifest *out,
                                      lv_release_artifact *artifacts,
                                      uint32_t artifact_cap,
                                      char *str_arena, size_t str_arena_cap,
                                      lv_release_manifest_info *info,
                                      lv_diag *diag);
lv_err lvmps_artifact_release_crosscheck(struct lv_artifact_ctx *ctx,
                                         const lv_release_manifest *manifest,
                                         const lv_release_manifest_info *info,
                                         const lv_program_image *image,
                                         const lv_signature_ref *signature,
                                         lv_diag *diag);
lv_err lvmps_artifact_release_verify_artifacts(struct lv_artifact_ctx *ctx,
                                               const lv_release_manifest *manifest,
                                               uint32_t *out_verified,
                                               lv_diag *diag);

/* Operation entry points (artifact ops table). */
lv_err lvmps_artifact_put(void *ctx, const lv_artifact_put *spec,
                          lv_artifact_record *out, lv_diag *diag);
lv_err lvmps_artifact_verify(void *ctx, const lv_artifact_verify_request *spec,
                             lv_artifact_verify_result *out, lv_diag *diag);
lv_err lvmps_artifact_locate(void *ctx, const lv_artifact_locate_request *spec,
                             lv_bytes_out *out_path, lv_artifact_record *out,
                             lv_diag *diag);
lv_err lvmps_artifact_verify_image_artifacts(void *ctx,
                                             const lv_program_image *image,
                                             lv_image_artifact_result *out,
                                             lv_diag *diag);
lv_err lvmps_artifact_encode_release_manifest(void *ctx,
                                              const lv_release_manifest *manifest,
                                              lv_bytes_out *out,
                                              lv_release_manifest_info *info,
                                              lv_diag *diag);
lv_err lvmps_artifact_verify_release(void *ctx, lv_bytes_in manifest_bytes,
                                     const lv_program_image *image,
                                     const lv_signature_ref *signature,
                                     lv_release_verify_result *out,
                                     lv_diag *diag);
lv_err lvmps_artifact_check_reproducible(void *ctx,
                                         const lv_build_attestation *runs,
                                         uint32_t run_count,
                                         lv_reproducibility_result *out,
                                         lv_diag *diag);
lv_err lvmps_artifact_publish_release(void *ctx,
                                      const lv_release_publish *spec,
                                      lv_release_publish_result *out,
                                      lv_diag *diag);

/* Provider entry points (documented in the M6b report; no public header). */
const lv_artifact_ops *lvmps_artifact_ops_v1(void);
lv_err lvmps_artifact_provider_open(const char *root_path, uint32_t flags,
                                    lv_artifact_ops **out_ops, lv_diag *diag);
void lvmps_artifact_provider_close(lv_artifact_ops *ops);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_ARTIFACT_H */

/* lv-MPS v1.11 internal store helpers (NOT public ABI).
 *
 * Shared by the store implementation (src/v111/kernel/store/ files), the artifact
 * implementation (release/dev areas use the same atomic-publish and SHA-256
 * primitives), the recovery lane (instance registration codec + structure repo
 * path) and the M6b implementation tests. Never included from a public header
 * or user plugin ABI.
 */
#ifndef LVMPS_INTERNAL_STORE_H
#define LVMPS_INTERNAL_STORE_H

#include <lvmps/common.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/type.h>

#include "store_hash.h"
#include "git_extra_internal.h"

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_STORE_COMPONENT "kplug.store"
#define LVMPS_STORE_COMPONENT_VERSION 1u
#define LVMPS_STORE_BACKEND_POSIX "posix"
#define LVMPS_STORE_BACKEND_VOLATILE "volatile"
#define LVMPS_STORE_STRUCTURE_BRANCH "refs/heads/main"

/* Internal on-disk layout under the store root:
 *   structure/                 standard git repository (structure plane)
 *     .lvmps/snapshots/<gen:016x>.ts       M2 canonical snapshot bytes
 *     .lvmps/bindings/<keyhex>/<gen:016x>.br   LVMPS-BR envelope
 *     <namespace>/<name>       structure objects (repo paths)
 *   artifacts/dev/<ns>/<name>  dev object area
 *   artifacts/release/<ns>/<name>  release object area
 *   journal/w<writer:016x>/seg-<segment:016x>.log   segmented append log
 *   cache/<keyhex>.entry       derived cache entry
 *   archive/<archive_name>/    sealed archive units (manifest.bin + payload)
 * Reserved object prefix: ".lvmps/" (rejected for user objects). */
#define LVMPS_STORE_REL_STRUCTURE "structure"
#define LVMPS_STORE_REL_ARTIFACT_DEV "artifacts/dev"
#define LVMPS_STORE_REL_ARTIFACT_RELEASE "artifacts/release"
#define LVMPS_STORE_REL_JOURNAL "journal"
#define LVMPS_STORE_REL_CACHE "cache"
#define LVMPS_STORE_REL_ARCHIVE "archive"
#define LVMPS_STORE_RESERVED_PREFIX ".lvmps"

/* Log record frame: fixed 144-byte header + payload, little-endian.
 *   0   4   magic "LVR1" (bytes 4c 56 52 31)
 *   4   4   header_len = 144
 *   8   4   frame_len = 144 + payload_len
 *   12  4   kind (lv_log_kind; 1..8)
 *   16  8   payload_len
 *   24  8   writer_id
 *   32  8   sequence
 *   40  8   occurred_at.seconds (i64)
 *   48  4   occurred_at.nanos
 *   52  4   reserved (0)
 *   56  8   op.issuance_domain
 *   64  8   op.boot_generation
 *   72  8   op.sequence
 *   80  8   cell.realm
 *   88  8   cell.instance
 *   96  8   cell.generation
 *   104 8   checksum = FNV-1a 64(header[0..103] || payload)
 *   112 32  reserved (0)
 *   144 ... payload bytes
 * The checksum is an integrity/traceability check (FNV-1a 64), not a security
 * primitive. Segments roll at LVMPS_STORE_LOCAL_SEGMENT_ROLL_BYTES so tests can
 * exercise multiple segments; a single record is never split across segments. */
#define LVMPS_STORE_LOG_MAGIC0 0x4cu
#define LVMPS_STORE_LOG_MAGIC1 0x56u
#define LVMPS_STORE_LOG_MAGIC2 0x52u
#define LVMPS_STORE_LOG_MAGIC3 0x31u
#define LVMPS_STORE_LOG_HEADER_BYTES 144u
#define LVMPS_STORE_LOCAL_SEGMENT_ROLL_BYTES (64u * 1024u)

/* Cache entry container (little-endian, 128-byte header + payload):
 *   0   8   magic "LVMPS-CE"
 *   8   4   format = 1
 *   12  4   reserved
 *   16  8   type_id
 *   24  8   type_version
 *   32  8   content_hash
 *   40  8   cache_digest (== FNV-1a 64(payload))
 *   48  8   created_by
 *   56  8   payload_len
 *   64  4   representation_version
 *   68  4   flags (0)
 *   72  32  payload_sha256 = SHA-256(payload)
 *   104 24  reserved (0)
 *   128 ... payload */
#define LVMPS_STORE_CACHE_HEADER_BYTES 128u
#define LVMPS_STORE_CACHE_MAGIC "LVMPS-CE"

/* Fault injection (test-only, read once at open from the environment variable
 * LVMPS_STORE_FAULT as a comma-separated list; unknown tokens are rejected
 * with store.args). Injected at the real syscall/git boundary: the normal
 * operation is performed and the configured failure is returned. */
enum {
    LVMPS_STORE_FAULT_NONE = 0,
    LVMPS_STORE_FAULT_FSYNC_FILE = 1u << 0,      /* fsync(file fd) fails EIO */
    LVMPS_STORE_FAULT_FSYNC_DIR = 1u << 1,       /* fsync(dir fd) fails EIO */
    LVMPS_STORE_FAULT_RENAME = 1u << 2,          /* publish rename/link fails EIO */
    LVMPS_STORE_FAULT_WRITE = 1u << 3,           /* write() fails EIO */
    LVMPS_STORE_FAULT_ENOSPC = 1u << 4,          /* write() fails ENOSPC */
    LVMPS_STORE_FAULT_SHORT_WRITE = 1u << 5,     /* first write is short */
    LVMPS_STORE_FAULT_COMMIT = 1u << 6,          /* structure commit fails before ref CAS */
    LVMPS_STORE_FAULT_COMMIT_UNKNOWN = 1u << 7   /* commit succeeds, repo sync fails -> UNKNOWN */
};

struct lv_store {
    pthread_mutex_t lock;
    char *root_path;        /* effective root (volatile: ephemeral temp dir) */
    char *requested_root;   /* caller-supplied root (may be NULL for volatile) */
    const char *backend_id;
    uint32_t open_flags;
    uint32_t effective_durability;
    uint32_t backend_max_durability;
    uint32_t backend_flags;
    uint64_t capability_mask;
    uint32_t fault_mask;
    bool volatile_mode;
    bool read_only;
    bool recover_mode;
    bool backend_volatile_only;
    bool structure_ready;
    uint64_t staging_counter;
    /* append-only record storage for get_binding/list_bindings. Payload buffers
     * are retained until close (never freed by a later binding call), so record
     * pointers returned to one caller stay valid while other threads call
     * get/list/put on the same handle. All binding operations hold lock. */
    uint8_t **binding_bufs;
    uint32_t binding_buf_count;
};

/* ------------------------------------------------------------ diagnostics */
lv_err lvmps_store_diag(lv_diag *diag, lv_err err, lv_reason reason,
                        const char *detail);

/* ------------------------------------------------------------ filesystem */
char *lvmps_store_join_root(const char *root, const char *rel);
char *lvmps_store_join(const lv_store *store, const char *rel);
lv_err lvmps_store_mkdir_p(const char *path);
bool lvmps_store_path_exists(const char *path);
lv_err lvmps_store_validate_name(const char *name, bool allow_slash,
                                 lv_diag *diag);
lv_err lvmps_store_validate_namespace(const char *ns, lv_diag *diag);
char *lvmps_store_structure_rel(const char *ns, const char *name);
char *lvmps_store_object_abs(const lv_store *store, uint32_t area,
                             const char *ns, const char *name);
/* Read a whole file. Returns LV_OK, LV_E_STALE_HANDLE (ENOENT), LV_E_NOT_READY
 * (I/O), LV_E_ARENA_FULL (larger than max_bytes) or LV_E_INTERNAL (ENOMEM). */
lv_err lvmps_store_read_file(const char *path, uint8_t **out, size_t *out_len,
                             size_t max_bytes);
int lvmps_store_write_all(const lv_store *store, int fd, const uint8_t *data,
                          size_t len, size_t *out_written);
int lvmps_store_fsync_file_fd(const lv_store *store, int fd);
int lvmps_store_fsync_dir_path(const lv_store *store, const char *dir);
int lvmps_store_fsync_file_path(const lv_store *store, const char *path);
void lvmps_store_rm_rf(const char *path);
bool lvmps_store_digest_is_zero(const lv_digest *digest);
void lvmps_store_fill_result(lv_store_write_result *out, uint32_t outcome,
                             uint32_t achieved, uint64_t size,
                             const lv_digest *digest,
                             const lv_git_oid *commit, uint64_t revision);
void lvmps_store_fill_unsynced(lv_store_write_result *out, uint32_t outcome,
                               uint64_t size, const lv_digest *digest);

/* Atomic publish of one immutable file under <root>/<rel_path>:
 *   - durability level 0: staging write + link without fsync (AT0; volatile
 *     stores);
 *   - level 1: + fsync file, fsync directory (AT1);
 *   - level 2: same as level 1 (single-file artifact; AT2 capability check is
 *     performed by the caller).
 * Create-only unless replace is true. On EEXIST with create-only the function
 * returns LV_OK with *out_existed = true and out untouched (caller verifies
 * existing content). On failure out is filled with NOT_PUBLISHED /
 * PUBLISHED_UNSYNCED as appropriate and the error is returned. */
lv_err lvmps_store_publish_file(lv_store *store, const char *rel_path,
                                const uint8_t *data, size_t len,
                                uint32_t sync_level, bool replace,
                                lv_store_write_result *out, bool *out_existed,
                                lv_diag *diag);

/* Durability helpers. ach_level_for_required computes the achieved level for
 * non-structure writes: AT0 on an explicit AT0/volatile store, otherwise at
 * least AT1 when the store can sync; requests above effective fail. Returns
 * LV_OK or fails with store.durability_insufficient. */
lv_err lvmps_store_require_durability(const lv_store *store, uint32_t required,
                                      uint32_t *out_achieved, lv_diag *diag);
/* Like require_durability for areas where AT0 is not allowed (release, archive,
 * cache when required>=AT1 handled by caller). */

/* ------------------------------------------------------ structure (git) */
lv_err lvmps_store_structure_repo_path(const lv_store *store, char *buf,
                                       size_t cap);
lv_err lvmps_store_structure_resolve(lv_store *store, const char *commit,
                                     lv_git_oid *out_oid, bool *out_present,
                                     lv_diag *diag);
lv_err lvmps_store_structure_read(lv_store *store, const char *commit,
                                  const char *path, uint8_t **out,
                                  size_t *out_len, lv_diag *diag);
lv_err lvmps_store_structure_list(lv_store *store, const char *commit,
                                  const char *prefix, char ***out_paths,
                                  size_t *out_count, lv_diag *diag);
lv_err lvmps_store_structure_sync(lv_store *store, lv_diag *diag);
lv_err lvmps_store_structure_commit(lv_store *store, const char *path,
                                    const uint8_t *data, size_t len,
                                    const char *message, lv_git_oid *out_commit,
                                    lv_store_outcome *out_outcome, lv_diag *diag);

/* Recovery-lane helper: absolute path of the opened store's structure git
 * repository (NUL-terminated). cap too small -> LV_E_ARENA_FULL. */
lv_err lvmps_store_internal_structure_repo(const lv_store_ops *ops,
                                           lv_store *store, char *buf,
                                           size_t cap, lv_diag *diag);

/* Journal recovery (open with RECOVER): reclaim stale staging files and
 * discard incomplete torn tail bytes as a whole; valid records are never
 * modified. */
lv_err lvmps_store_journal_recover(lv_store *store, lv_diag *diag);

/* Distinct segment ids holding records of writer_id in [first_seq, through_seq]
 * (ascending). Used by journal archive coverage/segment accounting. */
lv_err lvmps_store_journal_segment_ids(lv_store *store, uint64_t writer_id,
                                       uint64_t first_seq, uint64_t through_seq,
                                       uint64_t *out_ids, uint32_t cap,
                                       uint32_t *out_count, lv_diag *diag);

/* ------------------------------------------------- instance registration */
#define LVMPS_STORE_REGISTRATION_MAGIC "LVMPS-IR"
#define LVMPS_STORE_REGISTRATION_FORMAT_V1 1u
#define LVMPS_STORE_REGISTRATION_MAX_BYTES (1024u * 1024u)
#define LVMPS_STORE_REGISTRATION_MAX_ARTIFACTS 256u
#define LVMPS_STORE_REGISTRATION_TEXT_MAX 512u
#define LVMPS_STORE_INSTANCE_NAMESPACE "instances"

typedef struct lv_store_registration_artifact {
    const char *name;        /* borrowed; relative, <=256 */
    lv_digest digest;        /* SHA-256 */
    uint64_t size;
} lv_store_registration_artifact;

/* Canonical instance registration record (D-3, versioned). Encoding: magic
 * "LVMPS-IR" (8) + format u32 + reserved u32 + payload_len u64 + payload_hash
 * u64 (FNV-1a 64 over payload) + header_hash u64 (FNV-1a 64 over header[0..31]
 * || payload) + reserved (16 bytes) = 64-byte header, then payload:
 *   cell (3*u64), instance_generation u64, registration_generation u64,
 *   registered_at_ns u64, image flags u32, image_format u32, abi_major/minor/
 *   patch u32, codec_version u32, type_schema_version u32, artifact_count u32,
 *   then 7 strings in order: instance_name, image_repo, image_commit,
 *   manifest_root, compat_manifest, signature_ref, registered_by,
 *   then artifacts sorted ascending by name: str name, digest(40), size u64.
 * str = u32 len + bytes + NUL (the NUL is included in the payload but not in
 * len), so decoded pointers borrow from the input bytes and are NUL-terminated.
 * The object bytes written to
 * <root>/structure/instances/<name> are SHA-256 addressed by
 * lv_recovery_instance.registration_digest. */
typedef struct lv_store_instance_registration {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t format; /* LVMPS_STORE_REGISTRATION_FORMAT_V1 */
    uint32_t reserved;
    lv_cell_id cell;
    uint64_t instance_generation;
    const char *instance_name;
    const char *image_repo;
    const char *image_commit;
    uint32_t image_flags;
    uint32_t image_format;
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t abi_patch;
    uint32_t codec_version;
    uint32_t type_schema_version;
    const char *manifest_root;
    const char *compat_manifest;
    const char *signature_ref;
    const lv_store_registration_artifact *artifacts;
    uint32_t artifact_count;
    uint32_t reserved2;
    uint64_t registered_at_ns;
    uint64_t registration_generation;
    const char *registered_by;
} lv_store_instance_registration;

lv_err lvmps_store_registration_encode(const lv_store_instance_registration *rec,
                                       lv_bytes_out *out, lv_diag *diag);
/* Zero-copy decode: output strings and artifact names borrow from bytes, which
 * the caller must keep alive while using the result. artifact_out is supplied
 * by the caller (artifact_cap entries); if it is too small, *out_artifact_count
 * is set to the required count and LV_E_ARENA_FULL is returned with out not
 * partially filled. A malformed/bad-magic/bad-hash container returns
 * LV_E_TYPE_MISMATCH/TYPE_MISMATCH with detail store.corrupt. */
lv_err lvmps_store_registration_decode(lv_bytes_in bytes,
                                       lv_store_instance_registration *out,
                                       lv_store_registration_artifact *artifact_out,
                                       uint32_t artifact_cap,
                                       uint32_t *out_artifact_count,
                                       lv_diag *diag);

/* ------------------------------------------------ archive manifest layout */
#define LVMPS_STORE_ARCHIVE_MAGIC "LVMPS-AM"
#define LVMPS_STORE_ARCHIVE_FORMAT_V1 1u
#define LVMPS_STORE_ARCHIVE_HEADER_BYTES 64u
#define LVMPS_STORE_ARCHIVE_UNIT_MANIFEST "manifest.bin"
#define LVMPS_STORE_ARCHIVE_FLAG_SOURCES_RETAINED (1u << 0)

/* ------------------------------------------------- operation entry points */
lv_err lvmps_store_open(const lv_store_open_config *cfg, lv_store **out,
                        lv_diag *diag);
lv_err lvmps_store_close(lv_store *store, lv_diag *diag);
lv_err lvmps_store_caps(lv_store *store, const char *backend_id,
                        const char *root_path, lv_store_caps *out, lv_diag *diag);
lv_err lvmps_store_info(lv_store *store, lv_store_info *out, lv_diag *diag);
lv_err lvmps_store_publish_object(lv_store *store,
                                  const lv_store_object_spec *spec,
                                  lv_store_write_result *out, lv_diag *diag);
lv_err lvmps_store_read_object(lv_store *store,
                               const lv_store_object_read *spec,
                               lv_bytes_out *out, lv_store_object_info *info,
                               lv_diag *diag);
lv_err lvmps_store_sync(lv_store *store, uint32_t area, const char *ns,
                        const char *name, uint32_t target,
                        uint32_t required_durability,
                        lv_store_write_result *out, lv_diag *diag);
lv_err lvmps_store_append_log(lv_store *store, const lv_store_log_append *spec,
                              lv_store_log_append_result *out, lv_diag *diag);
lv_err lvmps_store_scan_log(lv_store *store, const lv_store_log_scan *spec,
                            lv_store_log_scan_result *out, lv_diag *diag);
lv_err lvmps_store_cache_put(lv_store *store, const lv_store_cache_put *spec,
                             lv_store_write_result *out, lv_diag *diag);
lv_err lvmps_store_cache_get(lv_store *store, const lv_cache_key *key,
                             lv_bytes_out *out, lv_cache_info *info, lv_diag *diag);
lv_err lvmps_store_cache_verify(lv_store *store, const lv_cache_key *key,
                                lv_cache_info *info, lv_diag *diag);
lv_err lvmps_store_cache_list(lv_store *store, lv_cache_info *out, uint32_t cap,
                              uint32_t *out_count, lv_diag *diag);
lv_err lvmps_store_cache_evict(lv_store *store,
                               const lv_store_cache_evict *spec,
                               lv_store_write_result *out, lv_diag *diag);
lv_err lvmps_store_archive(lv_store *store,
                           const lv_store_archive_request *spec,
                           lv_store_archive_result *out, lv_diag *diag);
lv_err lvmps_store_put_type_snapshot(lv_store *store,
                                     const lv_store_type_snapshot_put *spec,
                                     lv_store_write_result *out, lv_diag *diag);
lv_err lvmps_store_get_type_snapshot(lv_store *store,
                                     const lv_store_type_snapshot_get *spec,
                                     lv_bytes_out *out,
                                     lv_store_type_snapshot_record *record,
                                     lv_diag *diag);
lv_err lvmps_store_list_type_snapshots(lv_store *store,
                                       lv_store_type_snapshot_record *out,
                                       uint32_t cap, uint32_t *out_count,
                                       lv_diag *diag);
lv_err lvmps_store_put_binding(lv_store *store, const lv_binding_record *record,
                               uint32_t required_durability,
                               lv_store_write_result *out, lv_diag *diag);
lv_err lvmps_store_get_binding(lv_store *store, uint32_t kind,
                               const lv_binding_key *key,
                               const char *structure_commit,
                               const lv_mono_time *now,
                               lv_binding_state *out_state,
                               lv_binding_record *out, lv_diag *diag);
lv_err lvmps_store_list_bindings(lv_store *store, uint32_t kind,
                                 const char *structure_commit,
                                 lv_binding_record *out, uint32_t cap,
                                 uint32_t *out_count, lv_diag *diag);

/* ---------------------------------------------------------------- ops */
const lv_store_ops *lvmps_store_ops_v1(void);

/* Serialize access to one store handle (per-process mutex; cross-process
 * safety comes from atomic publish / git CAS). */
lv_err lvmps_store_lock(lv_store *store, lv_diag *diag);
void lvmps_store_unlock(lv_store *store);

/* fault helper */
static inline bool lvmps_store_has_fault(const lv_store *store, uint32_t flag)
{
    return store != NULL && (store->fault_mask & flag) != 0u;
}

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_STORE_H */

/* lv-MPS v1.11 internal contract: recovery orchestration, pending ledger,
 * reconciliation and D-4 retirement records (M6b.B, kplug.recovery service).
 *
 * NOT a public include/lvmps ABI. Shared only between the recovery service
 * sources under src/v111/kernel/recovery/, the M6b implementation-side tests and
 * the optional kplug.recovery wrapper wired by M3/M6c (D-11: the recovery
 * service is a library module, no new initial material). The public contract
 * is include/lvmps/kernel/recovery.h.
 *
 * Owner boundaries:
 *   - storage/journal/cache/snapshot/binding persistence: kernel/store.h
 *     (lv_store_ops; M6b.A). Recovery only calls the public ops.
 *   - instance registration codec: owned by M6b.A in
 *     internal/store/store_internal.h (lv_store_instance_registration /
 *     lvmps_store_registration_encode/decode); recovery reads the registered
 *     bytes from the STRUCTURE plane at the anchor commit and verifies the
 *     digest, then decodes the pinned ProgramImage for LOST instances.
 *   - retirement record codec/path: owned here (D-4, lead ruling 2026-12-19):
 *     structure-layer versioned record (magic "LVMPS-RT", format 1) stored in
 *     the STRUCTURE plane at namespace "retirement",
 *     "type/<type_id:016x>/<type_version:016x>" or
 *     "checker/<checker_id_hash:016x>/<checker_version:08x>". Recovery applies
 *     the records AFTER snapshot import/re-export so a snapshot cannot
 *     resurrect a retired (type/checker id, version).
 *   - pending ledger / findings / backfill / transfer records: owned here
 *     (magic "LVMPS-RL", format 1) in the JOURNAL writer stream identified by
 *     the recovery writer id (FNV-1a 64 of recovery_id, or the fixed default
 *     below when recovery_id is omitted). Records are append-only; backfill and
 *     transfer batches are each a single journal append (atomic visibility).
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_RECOVERY_H
#define LVMPS_INTERNAL_RECOVERY_H

#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/type.h>
#include <lvmps/type.h>

#if defined(__has_include)
#  if __has_include("internal/store/store_internal.h")
#    if defined(__GNUC__)
#      pragma GCC diagnostic push
#      pragma GCC diagnostic ignored "-Wcomment"
#    endif
#    include "internal/store/store_internal.h"
#    if defined(__GNUC__)
#      pragma GCC diagnostic pop
#    endif
#    define LVMPS_RECOVERY_HAVE_STORE_INTERNAL 1
#  endif
#endif

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --------------------------------------------------------------- identity */

#define LVMPS_RECOVERY_COMPONENT "lvmps.kernel.recovery"
#define LVMPS_RECOVERY_PLUGIN_ID "kplug.recovery"
#define LVMPS_RECOVERY_PLUGIN_VERSION 1u
#define LVMPS_RECOVERY_DEFAULT_WRITER_ID UINT64_C(0x5245434f56455259) /* "RECOVERY" */
#define LVMPS_RECOVERY_RECOVERY_ID_MAX 128u

/* Service module entry points (library symbols; kplug.recovery wrapper and
 * M3/M6c wiring resolve these, see D-11). The public ops accessor returns the
 * ops table whose ctx is ignored: the service handle is created per config by
 * lvmps_recovery_service_create(); open is exposed through the returned ops
 * table for uniformity and can be used through the accessor. */
const lv_recovery_ops *lvmps_recovery_ops_v1(void);
lv_err lvmps_recovery_service_create(const lv_recovery_config *cfg,
                                     lv_recovery **out, lv_diag *diag);

/* ---------------------------------------------------- registration fallback */
/* Agreed M6b.A codec (internal/store/store_internal.h). When that header is
 * not present yet (store lane in progress) the identical declarations below
 * keep the recovery lane buildable; once the header lands the real definitions
 * win. Do not diverge from the store header. */
#ifndef LVMPS_RECOVERY_HAVE_STORE_INTERNAL
#define LVMPS_STORE_REGISTRATION_FORMAT_V1 1u
typedef struct lv_store_registration_artifact {
    const char *name;
    lv_digest digest;
    uint64_t size;
} lv_store_registration_artifact;
typedef struct lv_store_instance_registration {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t format;
    uint32_t reserved;
    lv_cell_id cell;
    uint64_t instance_generation;
    const char *instance_name;
    const char *image_repo;
    const char *image_commit;
    uint32_t image_flags;
    uint32_t image_format;
    uint32_t abi_major, abi_minor, abi_patch, codec_version, type_schema_version;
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
lv_err lvmps_store_registration_decode(lv_bytes_in bytes,
                                       lv_store_instance_registration *out,
                                       lv_store_registration_artifact *artifact_out,
                                       uint32_t artifact_cap,
                                       uint32_t *out_artifact_count,
                                       lv_diag *diag);
#endif

/* Optional M6b.A internal helpers (weak: absent until the store lane lands).
 * lvmps_store_internal_structure_repo returns the opened store's structure git
 * repository path for history/segment-chain verification. */
extern lv_err lvmps_store_internal_structure_repo(const lv_store_ops *ops,
                                                  lv_store *store,
                                                  char *buf, size_t cap,
                                                  lv_diag *diag)
    __attribute__((weak));

/* ---------------------------------------------------------- owned storage */

#define LVMPS_RECOVERY_ITEM_TEXT_MAX 512u
#define LVMPS_RECOVERY_ITEM_REF_MAX 256u
#define LVMPS_RECOVERY_ITEM_RESP_MAX 256u
#define LVMPS_RECOVERY_EVIDENCE_MAX 256u
#define LVMPS_RECOVERY_FINDING_REF_MAX 256u
#define LVMPS_RECOVERY_FINDING_TEXT_MAX 512u
#define LVMPS_RECOVERY_LABEL_MAX 128u
#define LVMPS_RECOVERY_NAMES_MAX 256u

/* ----------------------------------------------------------- ledger format */

#define LVMPS_RECOVERY_LEDGER_MAGIC "LVMPS-RL"
#define LVMPS_RECOVERY_LEDGER_MAGIC_LEN 8u
#define LVMPS_RECOVERY_LEDGER_FORMAT_V1 1u
#define LVMPS_RECOVERY_LEDGER_HEADER_BYTES 64u
#define LVMPS_RECOVERY_LEDGER_MAX_BYTES (900u * 1024u)
#define LVMPS_RECOVERY_LEDGER_ITEM_MAX 1024u
#define LVMPS_RECOVERY_LEDGER_FINDINGS_MAX 1024u
#define LVMPS_RECOVERY_LEDGER_RECORD_MAX 768u

enum {
    LVMPS_RECOVERY_LEDGER_TYPE_ITEM = 1u,
    LVMPS_RECOVERY_LEDGER_TYPE_BACKFILL = 2u,
    LVMPS_RECOVERY_LEDGER_TYPE_FINDING = 3u,
    LVMPS_RECOVERY_LEDGER_TYPE_TRANSFER = 4u,
    LVMPS_RECOVERY_LEDGER_TYPE_REPORT = 5u,
    LVMPS_RECOVERY_LEDGER_TYPE_RUN = 6u
};

/* ------------------------------------------------------ retirement record */

#define LVMPS_RECOVERY_RETIREMENT_MAGIC "LVMPS-RT"
#define LVMPS_RECOVERY_RETIREMENT_MAGIC_LEN 8u
#define LVMPS_RECOVERY_RETIREMENT_FORMAT_V1 1u
#define LVMPS_RECOVERY_RETIREMENT_HEADER_BYTES 64u
#define LVMPS_RECOVERY_RETIREMENT_MAX_BYTES 4096u
#define LVMPS_RECOVERY_RETIREMENT_PATH_NS "retirement"
#define LVMPS_RECOVERY_RETIREMENT_KIND_TYPE 1u
#define LVMPS_RECOVERY_RETIREMENT_KIND_CHECKER 2u
#define LVMPS_RECOVERY_RETIREMENT_STR_MAX 256u

/* Structure-layer versioned retirement record (D-4). One record retires one
 * exact target: (type_id, type_version) or (checker_id, checker_version).
 * Retired targets are never resurrected: a snapshot imported during recovery
 * that still marks a retired version current, or omits a retired target, is a
 * conflict and recovery fails closed instead of choosing one side. */
typedef struct lvmps_recovery_retirement {
    uint32_t kind; /* LVMPS_RECOVERY_RETIREMENT_KIND_* */
    uint32_t reserved;
    uint64_t generation; /* >= 1 */
    uint64_t type_id;
    uint64_t type_version;
    uint64_t type_content_hash;
    char checker_id[LVMPS_BINDING_CHECKER_ID_MAX + 1u];
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t checker_path_class;
    uint64_t checker_content_hash;
    lv_mono_time retired_at;
    char retired_by[LVMPS_RECOVERY_RETIREMENT_STR_MAX];
    char reason[LVMPS_RECOVERY_RETIREMENT_STR_MAX];
    char anchor_commit[LVMPS_GIT_OID_HEX_MAX + 1u];
    lv_evidence evidence; /* data copied into evidence_buf */
    uint8_t evidence_buf[LVMPS_RECOVERY_EVIDENCE_MAX];
} lvmps_recovery_retirement;

/* Canonical encode/decode/validate. encode follows lv_bytes_out (size query
 * with buf=NULL/cap=0; LV_E_ARENA_FULL and required len when too small). */
lv_err lvmps_recovery_retirement_encode(const lvmps_recovery_retirement *rec,
                                        lv_bytes_out *out, lv_diag *diag);
lv_err lvmps_recovery_retirement_decode(lv_bytes_in bytes,
                                        lvmps_recovery_retirement *out,
                                        lv_diag *diag);
/* Deterministic structure path (no namespace prefix), e.g.
 * "type/0000000000004201/0000000000000002". */
void lvmps_recovery_retirement_path(const lvmps_recovery_retirement *rec,
                                    char *name, size_t cap);
/* Publish the record into the structure plane at the deterministic path
 * (AT3). Immutable: identical bytes are idempotent, different bytes conflict
 * (store.object_conflict). Intended for the retirement/type-system owner and
 * for recovery tests; recovery itself only reads/applies records. */
lv_err lvmps_recovery_retirement_publish(const lv_store_ops *ops,
                                         lv_store *store,
                                         const lvmps_recovery_retirement *rec,
                                         lv_store_write_result *out,
                                         lv_diag *diag);

/* -------------------------------------------------------- in-memory state */

#define LVMPS_RECOVERY_ORIGIN_LEDGER 1u
#define LVMPS_RECOVERY_ORIGIN_INPUT 2u
#define LVMPS_RECOVERY_ORIGIN_OUTPUT 3u

typedef struct lvmps_recovery_item {
    uint32_t used;
    uint32_t closed;  /* resolution != UNKNOWN or action in {CONFIRMED, NOT_PERFORMED} */
    uint32_t dirty;   /* needs ledger persistence */
    uint32_t origin;
    lv_op_id op;
    lv_cell_id task;
    uint64_t execution_generation;
    uint32_t block_reason;
    uint32_t resolution;
    uint32_t action;
    uint64_t expected_version;
    uint64_t handover_ref;
    char scope[LVMPS_RECOVERY_ITEM_TEXT_MAX];
    char resources[LVMPS_RECOVERY_ITEM_TEXT_MAX];
    char target_ref[LVMPS_RECOVERY_ITEM_REF_MAX];
    char disposition_ref[LVMPS_RECOVERY_ITEM_REF_MAX];
    char responsible[LVMPS_RECOVERY_ITEM_RESP_MAX];
    char next_responsible[LVMPS_RECOVERY_ITEM_RESP_MAX];
    char deadline[LVMPS_RECOVERY_ITEM_TEXT_MAX];
    uint32_t evidence_kind;
    uint32_t evidence_version;
    uint64_t evidence_digest;
    uint32_t evidence_len;
    uint8_t evidence_data[LVMPS_RECOVERY_EVIDENCE_MAX];
} lvmps_recovery_item;

typedef struct lvmps_recovery_finding {
    uint32_t case_kind;
    uint32_t disposition;
    uint32_t flags;
    lv_op_id op;
    char transaction_id[LVMPS_RECOVERY_FINDING_REF_MAX];
    char intent_ref[LVMPS_RECOVERY_FINDING_REF_MAX];
    char commit_ref[LVMPS_RECOVERY_FINDING_REF_MAX];
    char result_ref[LVMPS_RECOVERY_FINDING_REF_MAX];
    char write_set_digest[LVMPS_RECOVERY_FINDING_REF_MAX];
    char actual_digest[LVMPS_RECOVERY_FINDING_REF_MAX];
    char affected_scope[LVMPS_RECOVERY_FINDING_TEXT_MAX];
    char next_responsible[LVMPS_RECOVERY_FINDING_TEXT_MAX];
    uint32_t evidence_kind;
    uint32_t evidence_version;
    uint64_t evidence_digest;
    uint32_t evidence_len;
    uint8_t evidence_data[LVMPS_RECOVERY_EVIDENCE_MAX];
} lvmps_recovery_finding;

typedef struct lvmps_recovery_handle {
    lv_recovery_ops ops; /* first member: ops.ctx == this */
    pthread_mutex_t lock;
    lv_recovery_config cfg;
    uint64_t writer_id;
    char recovery_id[LVMPS_RECOVERY_RECOVERY_ID_MAX];
    lvmps_recovery_item *items; /* array of LVMPS_RECOVERY_PENDING_MAX */
    uint32_t item_count;
    lvmps_recovery_finding *findings; /* array of LVMPS_RECOVERY_LEDGER_FINDINGS_MAX */
    uint32_t finding_count;
    uint64_t last_run_id;
    uint32_t ledger_torn;
    uint64_t ledger_sequence;
    uint32_t run_counter;
    uint64_t handover_counter;
    char report_ref[LVMPS_RECOVERY_NAMES_MAX];
    uint8_t handover_evidence[LVMPS_RECOVERY_EVIDENCE_MAX];
    uint32_t handover_evidence_len;
} lvmps_recovery_handle;

/* ------------------------------------------------------------- codec API */

/* Initialize a lvmps_recovery_retirement to zero defaults (generation 1). */
void lvmps_recovery_retirement_init(lvmps_recovery_retirement *rec,
                                    uint32_t kind);

/* First differing byte offset / lengths helper. Returns 1 if equal. */
int lvmps_recovery_bytes_equal(const uint8_t *a, size_t alen,
                               const uint8_t *b, size_t blen,
                               uint64_t *first_diff);

/* Ledger container encode: wraps payload (<= LEDGER_MAX_BYTES) into a
 * LVMPS-RL record with magic/format/type/len/hashes. */
lv_err lvmps_recovery_ledger_encode(uint32_t rec_type, const uint8_t *payload,
                                    size_t payload_len, uint8_t *out,
                                    size_t cap, size_t *out_len, lv_diag *diag);
/* Parse a journal payload into type/payload view; validates magic/format/
 * hashes/length. */
lv_err lvmps_recovery_ledger_decode(lv_bytes_in raw, uint32_t *out_type,
                                    lv_bytes_in *out_payload, lv_diag *diag);

/* Item payload encode/decode (used for ITEM records and inside batches). */
lv_err lvmps_recovery_item_encode(const lvmps_recovery_item *it, uint8_t *out,
                                  size_t cap, size_t *out_len, lv_diag *diag);
lv_err lvmps_recovery_item_decode(const uint8_t *buf, size_t len,
                                  size_t *consumed, lvmps_recovery_item *out,
                                  lv_diag *diag);

/* Findings/run/report payload helpers. */
lv_err lvmps_recovery_finding_encode(const lvmps_recovery_finding *f,
                                     uint64_t run_id, uint8_t *out,
                                     size_t cap, size_t *out_len, lv_diag *diag);
lv_err lvmps_recovery_finding_decode(const uint8_t *buf, size_t len,
                                     size_t *consumed, uint64_t *out_run_id,
                                     lvmps_recovery_finding *out, lv_diag *diag);
lv_err lvmps_recovery_run_payload(uint64_t run_id, uint8_t *out, size_t cap,
                                  size_t *out_len, lv_diag *diag);
lv_err lvmps_recovery_report_encode(const lv_recovery_report *report,
                                    uint64_t run_id, uint8_t *out, size_t cap,
                                    size_t *out_len, lv_diag *diag);

/* Internal helpers shared by the service and retirement application. */
lv_err lvmps_recovery_fail(lv_diag *diag, lv_err err, lv_reason reason,
                           const char *detail, const char *location);

/* Snapshot pair walker (M2 canonical container): enumerate the
 * (type_id, type_version) and (checker_id, checker_version) pairs so recovery
 * can probe the anchor's retirement records. Does not mutate anything. */
typedef struct lvmps_recovery_pair {
    uint32_t kind; /* LVMPS_RECOVERY_RETIREMENT_KIND_* */
    uint64_t type_id;
    uint64_t type_version;
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t registered; /* 1 if record is current (REGISTERED), 0 SUPERSEDED */
} lvmps_recovery_pair;

typedef struct lvmps_recovery_pair_list {
    lvmps_recovery_pair *pairs;
    uint32_t count;
    uint32_t cap;
} lvmps_recovery_pair_list;

lv_err lvmps_recovery_snapshot_pairs(lv_bytes_in snapshot,
                                     lvmps_recovery_pair_list *out,
                                     lv_diag *diag);
void lvmps_recovery_pairs_free(lvmps_recovery_pair_list *list);

/* Apply the anchor's persisted retirement records after snapshot import /
 * re-export: probe the deterministic retirement paths for every pair present
 * in the snapshot, validate, and tombstone the retired targets in the real
 * type system (retire extension). Fails closed (recovery.type_binding) when a
 * record conflicts with the snapshot (retired target still current or absent
 * from the snapshot) or the retire extension / tombstone application is
 * unavailable. *out_applied counts applied/found records. */
lv_err lvmps_recovery_apply_retirements(lvmps_recovery_handle *h,
                                        const lv_recovery_anchor *anchor,
                                        const lvmps_recovery_pair_list *pairs,
                                        lv_cell_id actor,
                                        uint32_t *out_applied,
                                        lv_diag *diag);

/* Report canonical digest (FNV-1a 64) used for report.evidence.digest. */
uint64_t lvmps_recovery_report_digest(const lv_recovery_report *report);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_RECOVERY_H */
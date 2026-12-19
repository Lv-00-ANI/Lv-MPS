/* lv-MPS v1.11 public contract: three-plane storage, durability and archives.
 *
 * Layer: kernel (kernel plugin kplug.store; provider exports
 * LVMPS_STORE_OPS_SYMBOL; consumed by kplug.recovery, kplug.outbox, artifact
 * supply and the boot/Stage-0 host). Maturity: M6b contract (pending lead
 * freeze). Not part of the user plugin ABI.
 *
 * D13 v1.11 12.1/12.2/12.4/18.3 and P-013 D7 define three logical planes:
 *
 *   1. STRUCTURE  (structure version repository). Authoritative and
 *      append-only: type snapshots, key bindings, instance registration,
 *      protocols/manifests/configurations. It is backed by a standard git
 *      repository (kernel/git.h) and authoritative writes require AT3 (a
 *      version-repo commit). Earlier records are never overwritten: rollback
 *      is a new commit, history only grows. Structure writes here are
 *      committed by the store through the git supply primitive; the returned
 *      commit id is the anchor for recovery/reconciliation.
 *   2. JOURNAL    (runtime log). Append-only, segmented, per-writer streams
 *      carrying operation intents, observations, durable fault facts, pending
 *      responsibilities, closeouts and reconciliation evidence. The log is a
 *      locating index and responsibility record, NOT proof that an external
 *      effect happened or did not happen; recovery must query actual
 *      resources/idempotency. Records are never truncated or rewritten;
 *      torn tails are detected and reported (discardable as a whole, never
 *      silently), mid-segment corruption is an error (never skipped).
 *   3. CACHE      (derived cache). Rebuildable, deletable, NEVER authoritative
 *      and never self-certifying: instance long-term compiled constraints,
 *      check views, type/CIC caches. Each cache entry carries type_id,
 *      type_version, content_hash, cache_digest, created_by and
 *      representation_version. Recovery rebuilds long-term material from the
 *      authoritative type snapshot + instance registration; a cache (or log)
 *      is never used as the authority and missing cache is never recomputed
 *      to impersonate the original version. Unissued task authorizations are
 *      never resurrected.
 *
 * Auxiliary areas (not authority planes): ARTIFACT_DEV (dev local cache;
 * forced unsigned), ARTIFACT_RELEASE (independent release artifact area) and
 * ARCHIVE (sealed archive units; retained, never authority, never auto-deleted).
 *
 * Durability levels (D13 12.2): AT0 context-only effect; AT1 single-file
 * atomic replace (exclusive staging file in the target directory -> complete
 * write with short-write/error checks -> fsync file -> atomic publish ->
 * fsync directory); AT2 multi-file logical transaction (not simultaneously
 * visible; protected read-set recheck + write-set/subset verification);
 * AT3 version-repo commit; AT4 cross-repo/cross-region, not atomic and
 * reconciled/compensated through recovery. A backend DECLARES its capability
 * mask; the effective durability is the highest level its declared
 * capabilities actually support and its declared max_durability (a backend
 * must not overclaim: declared max > capability-derived max is rejected).
 * Capability claims cover process-crash + declared sync semantics; power-loss
 * durability is only claimed when evidence exists. Backends on WSL/9p or any
 * environment without such evidence set LV_STORE_CAPS_FLAG_POWERLOSS_UNVERIFIED
 * and the store reports it; WSL/9p results are never extrapolated to arbitrary
 * Linux block devices.
 *
 * Failure / honesty rules:
 *   - An operation that requires durability D is rejected unless the opened
 *     store can achieve D. Missing capability -> LV_E_OUT_OF_SCOPE /
 *     MISSING_COVERAGE (store.durability_insufficient); no silent downgrade.
 *   - Explicit non-persistent mode: open with LV_STORE_OPEN_FLAG_VOLATILE gives
 *     effective AT0 and must be requested explicitly (a volatile-only backend
 *     without that flag is refused: store.volatile_not_explicit). Durable
 *     operations then fail closed; results and counters never claim
 *     completion, durability or recoverability for AT0.
 *   - Immutable objects never overwrite: an existing name must be verified;
 *     equal content is idempotent, different content is a conflict
 *     (store.object_conflict / artifact.conflict, no partial overwrite). Only
 *     cache entries are replaceable/evictable, and even they never overwrite
 *     another key's entry.
 *   - A write result carries an explicit outcome. LV_OK is returned ONLY when
 *     the outcome is COMPLETED at the requested durability. If data was
 *     published/visible but file-sync, directory-sync, commit or read-set
 *     verification failed or its result is unknown, the call fails with
 *     LV_E_NOT_READY / UNKNOWN_OUTCOME (detail store.sync_unknown /
 *     store.sync_failed; outcome PUBLISHED_UNSYNCED or UNKNOWN, persisted=0)
 *     and the caller must recheck; it is never reported as completed. Failure
 *     before publish leaves the old state intact (outcome NOT_PUBLISHED).
 *   - No automatic deletion: runtime log records, structure history, key
 *     bindings and type snapshots are append-only and are never deleted by
 *     this interface. Archive never deletes sources; active tasks, unfinished
 *     transactions and pending-responsibility evidence must not be archived
 *     (declared SETTLED required, ACTIVE refused). Manual deletion outside the
 *     runtime API requires a verifiable archive and leaves a trace; this
 *     interface exposes no delete/truncate for any authority plane.
 *   - Log torn tail: the last record of a stream may be torn (partial write);
 *     scan reports LV_STORE_LOG_SCAN_FLAG_TORN_TAIL and discards it as a whole.
 *     Torn/absent log evidence must NEVER be used to infer that an external
 *     action did not occur. A corrupt record in the middle of a stream is a
 *     hard error (log.corrupt), never a silent skip.
 *   - Archive coverage: only completely settled items with verified writer set,
 *     sequence coverage and record checksums are archived; output is an
 *     immutable archive unit + manifest digest; sources remain untouched.
 *
 * Integration points:
 *   - Type snapshots are the canonical M2 bytes (type.h LVMPS-TS container).
 *     put_type_snapshot validates container magic/format/schema/hashes and
 *     SHA-256 content digest, then commits the bytes append-only; it never
 *     interprets or certifies type content (type_system.import_snapshot does
 *     that). get_type_snapshot requires an explicit generation or snapshot
 *     hash; LATEST is an explicit opt-in. Recovery compares authoritative
 *     anchor bytes with rebuilt bytes and reports the first differing offset
 *     (recovery.h) - never silently chooses one.
 *   - Key bindings are persisted as versioned structure records built from
 *     kernel/binding.h (AuthBinding, DisposalBinding, ModeGrant, TypePin,
 *     checker/type bindings). binding.h owns the logical fields, canonical
 *     encoding, explicit-default/missing/corrupt semantics and the
 *     restore-same-binding/no-auto-upgrade rules; store.h owns the persistent
 *     envelope, keying, append-only history and integrity checking. Missing
 *     and corrupt records are distinguishable; missing AUTH fails closed,
 *     missing DISPOSAL uses default disposition with a recorded default,
 *     missing/foreign MODE is never auto-upgraded, missing/mismatched TYPE_PIN
 *     blocks. That semantic table is enforced by recovery/consumers via
 *     binding.h; the store never turns a missing record into a default.
 *   - Git segment archival / Continues-From / rollback and structure-history
 *     prefix checks are in kernel/git.h. Artifact/release manifests are in
 *     kernel/image.h and kernel/artifact.h. Recovery orchestration, pending
 *     responsibilities, reconciliation and responsibility handover are in
 *     kernel/recovery.h.
 *
 * Error mapping (status/reason, stable diag.detail tokens):
 *   bad arguments/struct_size/flags/reserved, invalid names/keys,
 *     payload/record shape errors, duplicate/conflicting paths
 *                                             -> LV_E_INTERNAL
 *                                                (store.args, store.name,
 *                                                 store.object_conflict? see below)
 *   name absolute/escaping ('..'/'.'/empty component/control char)
 *                                             -> LV_E_OUT_OF_SCOPE (store.name)
 *   unsupported area for the operation       -> LV_E_OUT_OF_SCOPE (store.area)
 *   requested durability above effective
 *     durability / unsupported level          -> LV_E_OUT_OF_SCOPE /
 *                                                MISSING_COVERAGE
 *                                                (store.durability_insufficient)
 *   volatile mode not explicitly requested   -> LV_E_OUT_OF_SCOPE /
 *                                                MISSING_COVERAGE
 *                                                (store.volatile_not_explicit)
 *   backend capability overclaim             -> LV_E_TYPE_MISMATCH /
 *                                                MISSING_COVERAGE
 *                                                (store.capability)
 *   read-only store / backend unavailable    -> LV_E_NOT_READY
 *                                                (store.read_only,
 *                                                 store.unavailable, store.io)
 *   missing object/segment/cache/snapshot    -> LV_E_STALE_HANDLE
 *                                                (store.object_missing,
 *                                                 store.snapshot_missing,
 *                                                 cache.missing)
 *   immutable object exists with different content
 *                                             -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH
 *                                                (store.object_conflict,
 *                                                 cache.conflict)
 *   corrupt object/cache/snapshot/record or
 *     digest/hash mismatch                    -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH
 *                                                (store.corrupt, cache.corrupt,
 *                                                 snapshot.magic,
 *                                                 snapshot.version,
 *                                                 snapshot.malformed,
 *                                                 snapshot.hash,
 *                                                 binding.corrupt)
 *   type snapshot generation conflict /
 *     append older generation than latest    -> LV_E_TYPE_MISMATCH /
 *                                                VERSION_MISMATCH
 *                                                (snapshot.conflict,
 *                                                 snapshot.regression)
 *   log payload too large / capacity limits  -> LV_E_ARENA_FULL / CAPACITY
 *                                                (store.capacity)
 *   log mid-stream corruption                -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (log.corrupt)
 *   output buffer/payload buffer too small   -> LV_E_ARENA_FULL
 *                                                (out.len = required; store.size)
 *   archive item unsettled/active or sequence
 *     gap/overlap/active segment violation    -> LV_E_NOT_READY (store.archive_unsettled,
 *                                                store.archive_active)
 *                                                or LV_E_OUT_OF_SCOPE
 *                                                (store.archive_gap,
 *                                                 store.archive_overlap,
 *                                                 store.archive_area)
 *   write/sync/commit failure                -> LV_E_NOT_READY (store.io,
 *                                                store.no_space for
 *                                                E_ARENA_FULL/CAPACITY on ENOSPC,
 *                                                store.sync_failed)
 *   published but sync/commit result unknown -> LV_E_NOT_READY /
 *                                                UNKNOWN_OUTCOME
 *                                                (store.sync_unknown)
 *   binding lookup states (kernel/binding.h): missing -> LV_E_NOT_READY /
 *     NOT_READY (binding.absent); corrupt -> LV_E_TYPE_MISMATCH / TYPE_MISMATCH
 *     (binding.corrupt); expired -> LV_E_LEASE_EXPIRED / LEASE_EXPIRED
 *     (binding.expired); revoked -> LV_E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *     (binding.revoked). The store never turns missing into a default; see
 *     binding.h for the per-kind consumer rules. put_binding generation
 *     conflicts use LV_E_CONSTRAINT_CHANGED / BINDING_STALE (binding.generation;
 *     value 22, declared by binding.h and declared here for the store ops that
 *     forward it).
 *   LV_OK means COMPLETED at the requested durability (or a completed read/
 *   scan/archive/evict as documented). Unknown is never success.
 */
#ifndef LVMPS_KERNEL_STORE_H
#define LVMPS_KERNEL_STORE_H

#include <lvmps/common.h>
#include <lvmps/type.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/image.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_STORE_API_VERSION 1u
#define LVMPS_STORE_OPS_SYMBOL "lvmps_store_ops_v1"
#define LVMPS_STORE_NAME_MAX 256u
#define LVMPS_STORE_NAMESPACE_MAX 64u
#define LVMPS_STORE_MAX_OBJECT_BYTES (1ull << 30)    /* 1 GiB per object */
#define LVMPS_STORE_MAX_SEGMENT_BYTES (64ull << 20)  /* 64 MiB per log segment */
#define LVMPS_STORE_LOG_RECORD_MAX (1u << 20)        /* 1 MiB per log payload */
#define LVMPS_STORE_CACHE_PAYLOAD_MAX (16ull << 20)  /* 16 MiB per cache entry */
#define LVMPS_STORE_ARCHIVE_ITEMS_MAX 256u
#define LVMPS_STORE_SNAPSHOT_MAX_BYTES LVMPS_TYPE_SNAPSHOT_MAX_BYTES
#define LVMPS_STORE_OPAQUE_REF_MAX 128u

/* Stable diag.detail tokens (status/reason are primary). */
#define LVMPS_STORE_DETAIL_ARGS "store.args"
#define LVMPS_STORE_DETAIL_NAME "store.name"
#define LVMPS_STORE_DETAIL_AREA "store.area"
#define LVMPS_STORE_DETAIL_CAPABILITY "store.capability"
#define LVMPS_STORE_DETAIL_DURABILITY "store.durability_insufficient"
#define LVMPS_STORE_DETAIL_VOLATILE_NOT_EXPLICIT "store.volatile_not_explicit"
#define LVMPS_STORE_DETAIL_READ_ONLY "store.read_only"
#define LVMPS_STORE_DETAIL_UNAVAILABLE "store.unavailable"
#define LVMPS_STORE_DETAIL_IO "store.io"
#define LVMPS_STORE_DETAIL_NO_SPACE "store.no_space"
#define LVMPS_STORE_DETAIL_CAPACITY "store.capacity"
#define LVMPS_STORE_DETAIL_SIZE "store.size"
#define LVMPS_STORE_DETAIL_CORRUPT "store.corrupt"
#define LVMPS_STORE_DETAIL_OBJECT_MISSING "store.object_missing"
#define LVMPS_STORE_DETAIL_OBJECT_CONFLICT "store.object_conflict"
#define LVMPS_STORE_DETAIL_SYNC_FAILED "store.sync_failed"
#define LVMPS_STORE_DETAIL_SYNC_UNKNOWN "store.sync_unknown"
#define LVMPS_STORE_DETAIL_LOG_CORRUPT "log.corrupt"
#define LVMPS_STORE_DETAIL_CACHE_MISSING "cache.missing"
#define LVMPS_STORE_DETAIL_CACHE_CONFLICT "cache.conflict"
#define LVMPS_STORE_DETAIL_CACHE_CORRUPT "cache.corrupt"
#define LVMPS_STORE_DETAIL_SNAPSHOT_MISSING "store.snapshot_missing"
#define LVMPS_STORE_DETAIL_SNAPSHOT_CONFLICT "snapshot.conflict"
#define LVMPS_STORE_DETAIL_SNAPSHOT_REGRESSION "snapshot.regression"
#define LVMPS_STORE_DETAIL_ARCHIVE_UNSETTLED "store.archive_unsettled"
#define LVMPS_STORE_DETAIL_ARCHIVE_ACTIVE "store.archive_active"
#define LVMPS_STORE_DETAIL_ARCHIVE_AREA "store.archive_area"
#define LVMPS_STORE_DETAIL_ARCHIVE_GAP "store.archive_gap"
#define LVMPS_STORE_DETAIL_ARCHIVE_OVERLAP "store.archive_overlap"
#define LVMPS_STORE_DETAIL_ARCHIVE_EMPTY "store.archive_empty"
/* M2 snapshot tokens reused verbatim by the store container checks. */
#define LVMPS_STORE_DETAIL_SNAPSHOT_MAGIC "snapshot.magic"
#define LVMPS_STORE_DETAIL_SNAPSHOT_VERSION "snapshot.version"
#define LVMPS_STORE_DETAIL_SNAPSHOT_MALFORMED "snapshot.malformed"
#define LVMPS_STORE_DETAIL_SNAPSHOT_HASH "snapshot.hash"
/* binding.h tokens referenced by store lookups/puts. */
#define LVMPS_STORE_DETAIL_BINDING_ABSENT "binding.absent"
#define LVMPS_STORE_DETAIL_BINDING_CORRUPT "binding.corrupt"
#define LVMPS_STORE_DETAIL_BINDING_EXPIRED "binding.expired"
#define LVMPS_STORE_DETAIL_BINDING_REVOKED "binding.revoked"
#define LVMPS_STORE_DETAIL_BINDING_GENERATION "binding.generation"

/* ----------------------------------------------------- durability levels */

typedef enum lv_at_level {
    LV_AT0_CONTEXT = 0,        /* in-context effect only; no persistence claim */
    LV_AT1_ATOMIC_REPLACE = 1, /* single-file atomic replace + file/dir sync */
    LV_AT2_MULTI_FILE = 2,     /* multi-file logical transaction; not simultaneously visible */
    LV_AT3_REPO_COMMIT = 3,    /* version-repo commit */
    LV_AT4_CROSS_REPO = 4      /* cross-repo; not atomic; reconcile + compensate */
} lv_at_level;

#define LVMPS_AT_LEVEL_MAX LV_AT4_CROSS_REPO

/* Declared storage capabilities. The effective maximum durability is the
 * highest level whose required capability bits are all present, capped by the
 * backend's declared max_durability; a declaration above that is rejected. */
enum {
    LV_STORE_CAP_NONE = 0,
    LV_STORE_CAP_ATOMIC_REPLACE = 1u << 0, /* exclusive staging + atomic publish */
    LV_STORE_CAP_SYNC_FILE = 1u << 1,      /* fsync/fdatasync of a file works */
    LV_STORE_CAP_SYNC_DIR = 1u << 2,       /* fsync of a directory works */
    LV_STORE_CAP_MULTI_FILE_TXN = 1u << 3, /* AT2 read-set recheck + write-set verify */
    LV_STORE_CAP_REPO_COMMIT = 1u << 4,    /* AT3 structure commits via git supply */
    LV_STORE_CAP_MULTI_REGION = 1u << 5,   /* AT4 multiple repos/regions + reconciliation */
    LV_STORE_CAP_APPEND_ONLY = 1u << 6,    /* segmented append log */
    LV_STORE_CAP_RECOVER_SCAN = 1u << 7,   /* torn-tail/corruption scan + staging recovery */
    LV_STORE_CAP_RESERVED_MASK = ~0xFFu
};

#define LVMPS_STORE_CAPS_AT1 \
    (LV_STORE_CAP_ATOMIC_REPLACE | LV_STORE_CAP_SYNC_FILE | LV_STORE_CAP_SYNC_DIR)
#define LVMPS_STORE_CAPS_AT2 (LVMPS_STORE_CAPS_AT1 | LV_STORE_CAP_MULTI_FILE_TXN)
#define LVMPS_STORE_CAPS_AT3 \
    (LV_STORE_CAP_ATOMIC_REPLACE | LV_STORE_CAP_SYNC_FILE | LV_STORE_CAP_SYNC_DIR | \
     LV_STORE_CAP_REPO_COMMIT | LV_STORE_CAP_RECOVER_SCAN)
#define LVMPS_STORE_CAPS_AT4 (LVMPS_STORE_CAPS_AT3 | LV_STORE_CAP_MULTI_REGION)

enum {
    LV_STORE_CAPS_FLAG_NONE = 0,
    LV_STORE_CAPS_FLAG_VOLATILE_ONLY = 1u << 0,        /* memory/volatile backend */
    LV_STORE_CAPS_FLAG_READ_ONLY = 1u << 1,            /* read-only open possible */
    LV_STORE_CAPS_FLAG_POWERLOSS_UNVERIFIED = 1u << 2, /* no power-loss evidence (e.g. WSL/9p) */
    LV_STORE_CAPS_FLAG_RESERVED_MASK = ~7u
};

typedef struct lv_store_caps {
    uint32_t struct_size;
    uint32_t flags;          /* LV_STORE_CAPS_FLAG_* */
    uint64_t capability_mask; /* LV_STORE_CAP_* */
    uint32_t max_durability; /* lv_at_level declared by backend */
    uint32_t reserved;
    const char *backend_id;      /* static/borrowed, non-empty */
    uint64_t max_object_bytes;   /* >= 1 */
    uint64_t max_segment_bytes;  /* >= 1 */
} lv_store_caps;

enum {
    LV_STORE_OPEN_FLAG_NONE = 0,
    LV_STORE_OPEN_FLAG_VOLATILE = 1u << 0,   /* explicit non-persistent mode; effective durability AT0 */
    LV_STORE_OPEN_FLAG_READ_ONLY = 1u << 1,  /* no writes; rejects mutating operations */
    LV_STORE_OPEN_FLAG_RECOVER = 1u << 2,    /* recover stale staging files / report torn tails on open */
    LV_STORE_OPEN_FLAG_RESERVED_MASK = ~7u
};

typedef struct lv_store_open_config {
    uint32_t struct_size;
    uint32_t flags;              /* LV_STORE_OPEN_FLAG_* */
    const char *root_path;       /* backing directory; required for persistent backends */
    const char *backend_id;      /* optional; NULL = default backend */
    uint32_t required_durability;/* lv_at_level floor; AT0 minimum */
    uint32_t reserved;
} lv_store_open_config;

enum {
    LV_STORE_INFO_FLAG_NONE = 0,
    LV_STORE_INFO_FLAG_VOLATILE = 1u << 0,           /* explicit non-persistent mode */
    LV_STORE_INFO_FLAG_READ_ONLY = 1u << 1,
    LV_STORE_INFO_FLAG_POWERLOSS_UNVERIFIED = 1u << 2,
    LV_STORE_INFO_FLAG_RECOVERY_SCAN = 1u << 3,      /* open with RECOVER performed/reports pending */
    LV_STORE_INFO_FLAG_RESERVED_MASK = ~0x0Fu
};

typedef struct lv_store_info {
    uint32_t struct_size;
    uint32_t flags;                 /* LV_STORE_INFO_FLAG_* */
    uint32_t effective_durability;  /* lv_at_level actually guaranteed by this open */
    uint32_t backend_max_durability;
    uint64_t capability_mask;
    const char *backend_id;         /* borrowed */
    const char *root_path;          /* borrowed */
} lv_store_info;

/* --------------------------------------------------------- write outcomes */

/* Explicit write outcome. Only COMPLETED may be paired with LV_OK, and only
 * when achieved_durability >= required_durability and persisted == 1. */
typedef enum lv_store_outcome {
    LV_STORE_OUTCOME_NONE = 0,
    LV_STORE_OUTCOME_NOT_PUBLISHED = 1,      /* known: no visible change; old state intact */
    LV_STORE_OUTCOME_PUBLISHED_UNSYNCED = 2, /* visible, durability below required */
    LV_STORE_OUTCOME_COMPLETED = 3,          /* completed at requested durability */
    LV_STORE_OUTCOME_UNKNOWN = 4             /* published, sync/commit result unknown; recheck */
} lv_store_outcome;

/* Common write result. size/digest describe the written bytes (SHA-256);
 * commit is the new structure commit for structure-plane writes (zeroed oid
 * otherwise); revision is a per-record revision/generation where applicable
 * (0 otherwise). persisted is 1 ONLY iff outcome == COMPLETED, achieved >=
 * required and achieved >= AT1 (durably completed); an explicit AT0 completion
 * has outcome COMPLETED but persisted == 0 and never counts as durable or
 * recoverable. */
typedef struct lv_store_write_result {
    uint32_t struct_size;
    uint32_t outcome;            /* lv_store_outcome */
    uint32_t achieved_durability;/* lv_at_level */
    uint32_t persisted;          /* 1 = durable at achieved level */
    uint64_t size;
    lv_digest digest;
    lv_git_oid commit;
    uint64_t revision;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
} lv_store_write_result;

/* Tables of areas. The first three are the three planes; the remaining three
 * are auxiliary areas (dev cache, release area, sealed archive). */
typedef enum lv_store_area {
    LV_STORE_AREA_STRUCTURE = 1,       /* structure version repo (git; AT3) */
    LV_STORE_AREA_JOURNAL = 2,         /* runtime log (segmented append) */
    LV_STORE_AREA_CACHE = 3,           /* derived cache (disposable) */
    LV_STORE_AREA_ARTIFACT_DEV = 4,    /* dev local artifact cache (unsigned) */
    LV_STORE_AREA_ARTIFACT_RELEASE = 5,/* independent release artifact area */
    LV_STORE_AREA_ARCHIVE = 6          /* sealed archive units (immutable, retained) */
} lv_store_area;

/* Explicit sync target for lv_store_ops.sync: sync one file, its directory, or
 * both (ALL). Sync creates no data; a failed/unknown sync never yields
 * COMPLETED (outcome UNKNOWN or PUBLISHED_UNSYNCED, persisted 0). */
typedef enum lv_store_sync_target {
    LV_STORE_SYNC_FILE = 1,
    LV_STORE_SYNC_DIR = 2,
    LV_STORE_SYNC_ALL = 3
} lv_store_sync_target;

/* -------------------------------------------------------- object storage */

/* Object request. area must be STRUCTURE, ARTIFACT_DEV or ARTIFACT_RELEASE:
 *   STRUCTURE:        immutable named object committed to the structure repo;
 *                     required_durability must be AT3; name is the repo path.
 *   ARTIFACT_DEV:     immutable object in the dev cache; AT0 accepted
 *                     (explicit dev/volatile result); never release.
 *   ARTIFACT_RELEASE: immutable object in the release area; required_durability
 *                     >= AT1.
 * Content source: exactly one of source_path (non-empty; ingest that file) or
 * inline data (data.ptr may be NULL only when data.len == 0, a zero-byte
 * object); when source_path is set data must be empty. namespace is an optional
 * single relative component prepended to name. Names are relative: no leading
 * '/', no '..'/'.'/empty component, no control characters, bounded.
 * Existing names are verified: equal content is idempotent (no rewrite),
 * different content is a conflict. A structure object equal to the current
 * tree content is idempotent (no empty commit). */
typedef struct lv_store_object_spec {
    uint32_t struct_size;
    uint32_t area;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
    const char *namespace;
    const char *name;
    lv_bytes_in data;
    const char *source_path;
    uint32_t required_durability; /* lv_at_level */
    uint32_t reserved2;
    uint64_t expected_size; /* optional; 0 = unchecked */
} lv_store_object_spec;

typedef struct lv_store_object_read {
    uint32_t struct_size;
    uint32_t area;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
    const char *namespace;
    const char *name;
    const char *revision;    /* STRUCTURE only: commit hex; NULL/empty = current head */
    lv_digest expected_digest; /* optional; non-zero must equal stored SHA-256 */
    uint32_t reserved2;
    uint32_t reserved3;
} lv_store_object_read;

typedef struct lv_store_object_info {
    uint32_t struct_size;
    uint32_t area;
    uint32_t flags;          /* must be 0 */
    uint32_t durability;
    uint64_t size;
    lv_digest digest;        /* SHA-256 of object bytes */
    lv_git_oid commit;       /* structure commit for STRUCTURE; zeroed otherwise */
    uint32_t persisted;
    uint32_t reserved;
} lv_store_object_info;

/* Read an object; out follows lv_bytes_out (insufficient capacity writes
 * nothing and returns LV_E_ARENA_FULL with out->len = required). Missing
 * object -> LV_E_STALE_HANDLE (store.object_missing); corrupt/digest mismatch
 * -> LV_E_TYPE_MISMATCH (store.corrupt). Never mutates. */
typedef struct lv_store_ops lv_store_ops;
typedef struct lv_store lv_store;

/* ------------------------------------------------------------- journal log */

typedef enum lv_log_kind {
    LV_LOG_KIND_NONE = 0,
    LV_LOG_KIND_INTENT = 1,      /* operation intent, recorded before effect */
    LV_LOG_KIND_OBSERVATION = 2, /* execution observation */
    LV_LOG_KIND_FAULT = 3,       /* durable fault-fact report (M6a) */
    LV_LOG_KIND_PENDING = 4,     /* pending responsibility / unknown outcome */
    LV_LOG_KIND_CLOSEOUT = 5,    /* settlement / closeout */
    LV_LOG_KIND_RECONCILE = 6,   /* reconciliation evidence */
    LV_LOG_KIND_ARCHIVE = 7,     /* archive trace */
    LV_LOG_KIND_CUSTOM = 8
} lv_log_kind;

/* Log record. On append the caller supplies writer_id (non-zero), kind, op,
 * subject and payload; the store assigns sequence, occurred_at and checksum.
 * On scan the store fills all fields and payload points into the caller's
 * payload buffer. Sequence starts at 1 per writer and is monotonic; writer_id
 * identifies the writer stream (identity is determined by the stream/record).
 * A record's canonical content is length, writer_id, sequence, occurred_at,
 * op, subject, kind and payload; checksum = FNV-1a 64 over that content and is
 * an integrity/traceability check, not a security primitive. The record never
 * contains a Cell/authorization handle that could be replayed as authority. */
typedef struct lv_log_record {
    uint32_t struct_size;
    uint32_t kind;  /* lv_log_kind */
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
    uint64_t writer_id;
    uint64_t sequence;
    lv_op_id op;
    lv_cell_id subject;
    lv_wall_time occurred_at;
    uint64_t checksum;
    lv_bytes_in payload;
} lv_log_record;

enum {
    LV_STORE_LOG_APPEND_FLAG_NONE = 0,
    LV_STORE_LOG_APPEND_FLAG_RESERVED_MASK = 0
};

typedef struct lv_store_log_append {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t writer_id; /* non-zero */
    uint32_t kind;      /* lv_log_kind */
    uint32_t reserved;
    lv_op_id op;        /* may be zero */
    lv_cell_id subject; /* may be zero */
    lv_bytes_in payload;/* <= LVMPS_STORE_LOG_RECORD_MAX */
    uint32_t required_durability; /* AT0, AT1 or AT2; AT3/AT4 rejected */
    uint32_t reserved2;
} lv_store_log_append;

typedef struct lv_store_log_append_result {
    uint32_t struct_size;
    uint32_t outcome;            /* lv_store_outcome */
    uint32_t achieved_durability;
    uint32_t persisted;
    uint64_t writer_id;
    uint64_t sequence;           /* assigned sequence; 0 if NOT_PUBLISHED */
    uint64_t checksum;
    uint64_t segment_id;         /* segment that received/contains the record */
    uint64_t segment_offset;
    uint64_t reserved;
} lv_store_log_append_result;

enum {
    LV_STORE_LOG_SCAN_FLAG_NONE = 0,
    LV_STORE_LOG_SCAN_FLAG_TORN_TAIL = 1u << 0,  /* torn tail at end of stream discarded as a whole */
    LV_STORE_LOG_SCAN_FLAG_HAS_MORE = 1u << 1,   /* page limit reached; continue from next_* */
    LV_STORE_LOG_SCAN_FLAG_RESERVED_MASK = ~3u
};

/* Scan request. writer_id == 0 scans all writers in ascending writer_id order
 * (each writer's stream is scanned independently; pagination uses
 * next_writer_id/next_sequence). from_sequence is inclusive (0 = start).
 * record_cap must be >= 1 when out_records is non-NULL; payloads are copied
 * contiguously into payload_buf (payload_cap bytes). If the next record does
 * not fit in either buffer, scanning stops successfully with HAS_MORE and the
 * next position, without truncating any returned record. Torn tail at the end
 * of a stream is reported via TORN_TAIL and is not returned as a record. A
 * corrupt record in the middle of a stream returns LV_E_TYPE_MISMATCH
 * (log.corrupt); any records already copied are diagnostic only and must not
 * be treated as complete history. */
typedef struct lv_store_log_scan {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t writer_id;    /* 0 = all writers */
    uint64_t from_sequence;
    lv_log_record *out_records;
    uint32_t record_cap;
    uint32_t reserved;
    uint8_t *payload_buf;
    size_t payload_cap;
    uint64_t reserved2;
} lv_store_log_scan;

typedef struct lv_store_log_scan_result {
    uint32_t struct_size;
    uint32_t flags;         /* LV_STORE_LOG_SCAN_FLAG_* */
    uint32_t records_read;
    uint32_t reserved0;
    uint64_t next_writer_id; /* continuation position; 0 when done */
    uint64_t next_sequence;
    uint64_t payload_bytes;
    uint64_t torn_tail_bytes;
    uint64_t torn_tail_segment;
    uint64_t corrupt_offset;
} lv_store_log_scan_result;

/* ------------------------------------------------------------ derived cache */

#define LVMPS_CACHE_REPRESENTATION_V1 1u

/* Cache key (D13 12.1): type_id, type_version, content_hash (type content
 * hash), cache_digest (FNV-1a 64 of the cached representation bytes),
 * created_by (creator/instance id) and representation_version. content_hash
 * and cache_digest are validated: cache_digest must equal lvmps_fnv1a64 over
 * the payload. A cache entry is rebuildable derived data and never authority. */
typedef struct lv_cache_key {
    uint32_t struct_size;
    uint32_t representation_version; /* LVMPS_CACHE_REPRESENTATION_V1 */
    uint64_t type_id;
    uint64_t type_version;
    uint64_t content_hash;
    uint64_t cache_digest;
    uint64_t created_by;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
} lv_cache_key;

typedef struct lv_store_cache_put {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t required_durability; /* AT0, AT1 or AT2; cache may be volatile */
    uint32_t reserved;
    lv_cache_key key;
    lv_bytes_in payload; /* <= LVMPS_STORE_CACHE_PAYLOAD_MAX */
} lv_store_cache_put;

typedef struct lv_cache_info {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cache_key key;
    uint64_t payload_len;
    lv_digest payload_sha256;
    uint32_t durability; /* durability achieved at write time */
    uint32_t reserved;
} lv_cache_info;

/* Cache operations:
 *   cache_put:    immutable per key; equal content is idempotent, different
 *                 content for the same key is a conflict (cache.conflict);
 *                 atomic replace/publish according to required durability.
 *   cache_get:    missing -> LV_E_NOT_READY (cache.missing; callers must not
 *                 impersonate the original by recomputing); corrupt ->
 *                 LV_E_TYPE_MISMATCH (cache.corrupt). out follows lv_bytes_out.
 *   cache_verify: recompute payload SHA-256 and FNV cache_digest and compare;
 *                 never trusts stored metadata alone.
 *   cache_list:   list entry metadata (not payloads) for orphan-cache
 *                 reconciliation; cap semantics of lv_store_cell_children:
 *                 *out_count = total, insufficient cap fills cap entries and
 *                 returns LV_E_ARENA_FULL.
 *   cache_evict:  removes cache entries only; idempotent; removed count in
 *                 out->revision (0 if absent). Callers must confirm shared
 *                 references before reclaiming shared derived data; eviction
 *                 never touches snapshots, bindings, instance registrations or
 *                 logs. Removing an entry from any authority plane is not
 *                 possible through this API. */
typedef struct lv_store_cache_evict {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cache_key key;
    uint32_t reserved;
    uint32_t reserved2;
} lv_store_cache_evict;

/* --------------------------------------------------- key binding storage */

/* Persistent binding envelope (store-owned). The payload is exactly the
 * canonical binding bytes produced by lvmps_binding_encode() in
 * kernel/binding.h; binding.h owns the logical record fields
 * (lv_binding_record, lv_binding_kind, lv_binding_key), the canonical
 * encoding/decoding/content hash, validation, state machine and the
 * explicit-default/missing/corrupt consumer rules. Store adds integrity and
 * append-only history only:
 *   Header, 64 bytes (little-endian, no padding):
 *     0..7    magic "LVMPS-BR"
 *     8..11   format u32 (LVMPS_BINDING_STORE_FORMAT_V1)
 *     12..15  reserved (0)
 *     16..23  payload_len u64 (== encoded length; bounded)
 *     24..31  payload_hash u64 = FNV-1a 64(payload)
 *     32..39  record_hash u64 = FNV-1a 64(header[0..31] || payload)
 *     40..63  reserved (0)
 *   Payload = lvmps_binding_encode(record) canonical bytes (which include the
 *   binding content_hash); no padding, no trailing bytes.
 * Logical key = (kind, key). History is append-only: one logical key holds
 * records ordered by monotonically increasing record_generation; old
 * generations are retained (in structure history) and never overwritten or
 * removed; the current record is the one with the highest generation. A put
 * with an equal generation and identical canonical bytes/content_hash is
 * idempotent; equal generation with different content or a lower generation is
 * rejected with LV_E_CONSTRAINT_CHANGED / BINDING_STALE detail binding.generation
 * (no overwrite, no rollback/re-activation); a higher generation appends.
 * Missing (ABSENT) and corrupt records are distinct; the store never
 * synthesises a default record. Explicit "use kernel default" is an ordinary
 * AUTH_BINDING record with the explicit default kind (binding.h); absence of a
 * record is ABSENT and consumers fail closed, never default. Missing DISPOSAL
 * is handled by consumers as default disposition with a recorded default;
 * missing/foreign MODE is never auto-upgraded; missing/mismatched TYPE_BINDING
 * blocks. See kernel/binding.h for the per-kind table. */
#define LVMPS_BINDING_STORE_FORMAT_V1 1u
#define LVMPS_BINDING_STORE_MAGIC "LVMPS-BR"
#define LVMPS_BINDING_STORE_MAGIC_LEN 8u
#define LVMPS_BINDING_STORE_HEADER_BYTES 64u
#define LVMPS_BINDING_STORE_MAX_BYTES (1024u * 1024u)

/* --------------------------------------------------- type snapshot storage */

/* Stored type snapshot record. Mirrors the M2 canonical container header
 * (type.h) and adds the SHA-256 content digest (over the full canonical bytes)
 * and the structure commit that stores the immutable snapshot. */
typedef struct lv_store_type_snapshot_record {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t format;        /* LVMPS_TYPE_SNAPSHOT_FORMAT_V1 */
    uint32_t schema;        /* LVMPS_TYPE_SNAPSHOT_SCHEMA_V1 */
    uint32_t type_contract; /* LVMPS_TYPE_CONTRACT_VERSION */
    uint32_t reserved;
    uint64_t generation;
    uint64_t payload_len;
    uint64_t payload_hash;
    uint64_t snapshot_hash;
    lv_digest content_digest; /* SHA-256 of full canonical snapshot bytes */
    lv_git_oid commit;        /* structure commit storing the snapshot */
    uint64_t reserved2;
} lv_store_type_snapshot_record;

typedef struct lv_store_type_snapshot_put {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_bytes_in bytes; /* canonical M2 snapshot container */
    uint32_t required_durability; /* must be AT3 */
    uint32_t reserved;
} lv_store_type_snapshot_put;

enum {
    LV_STORE_SNAPSHOT_SELECT_GENERATION = 1u << 0,
    LV_STORE_SNAPSHOT_SELECT_HASH = 1u << 1,
    LV_STORE_SNAPSHOT_SELECT_LATEST = 1u << 2,
    LV_STORE_SNAPSHOT_SELECT_RESERVED_MASK = ~7u
};

typedef struct lv_store_type_snapshot_get {
    uint32_t struct_size;
    uint32_t selector; /* exactly one of GENERATION / HASH / LATEST */
    uint64_t generation;    /* SELECT_GENERATION */
    uint64_t snapshot_hash; /* SELECT_HASH (FNV-1a 64 from the M2 header) */
    uint32_t reserved;
    uint32_t reserved2;
} lv_store_type_snapshot_get;

/* put_type_snapshot: append-only, types-snapshot history.
 *   - validates the M2 container byte-level shape (magic, format, schema,
 *     type_contract, header/payload bounds, payload_hash, snapshot_hash) and
 *     computes content_digest; it does NOT certify type semantics (that is
 *     type_system.import_snapshot);
 *   - same (generation, snapshot_hash, bytes) is idempotent (returns the
 *     existing commit); same generation with different snapshot_hash/bytes is
 *     snapshot.conflict; a generation older than the latest stored one that is
 *     not already present is snapshot.regression (old snapshots are never
 *     overwritten or back-filled); a newer generation appends;
 *   - required_durability must be AT3 (structure commit); AT4 may be requested
 *     only by a caller that performs its own cross-repo reconciliation and is
 *     not claimed atomic.
 * get_type_snapshot: explicit generation or hash selector, or explicit LATEST
 * opt-in; returns canonical bytes (lv_bytes_out; incomplete capacity zero-write
 * with len=required) and the record. Missing -> LV_E_STALE_HANDLE
 * (store.snapshot_missing); corrupt/tampered -> LV_E_TYPE_MISMATCH /
 * TYPE_MISMATCH (snapshot.hash / snapshot.malformed). Recovery MUST use an
 * explicit anchor (generation/snapshot_hash) and compare rebuilt bytes; it
 * must not silently pick LATEST when an anchor exists. */
/* --------------------------------------------- archive request/result types */

/* Archive item. area is JOURNAL (writer range), ARTIFACT_DEV or
 * ARTIFACT_RELEASE (single object). STRUCTURE history is archived as git
 * segment repositories by kernel/git.h, not here.
 *   - SETTLED must be set and ACTIVE/PENDING must be clear: the caller
 *     declares the item's responsibility settled with evidence_ref;
 *     active/unfinished or pending-evidence items are refused
 *     (store.archive_unsettled / store.archive_active). The store still
 *     verifies what it can: journal coverage (writer set, sequence range,
 *     checksums, no active records beyond through_sequence) and
 *     existence/immutability of objects.
 *   - JOURNAL: writer_id non-zero; through_sequence must be an existing
 *     sequence of that writer; the archive covers all not-yet-archived sealed
 *     records up to through_sequence (the segment holding through_sequence is
 *     sealed at that point); gaps/overlaps/zero-covered are rejected
 *     (store.archive_gap / store.archive_overlap / store.archive_empty).
 *   - ARTIFACT_*: namespace+name identify the object; its digest is recorded
 *     in the archive manifest; the source object remains. */
enum {
    LV_STORE_ARCHIVE_ITEM_FLAG_NONE = 0,
    LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED = 1u << 0, /* required: responsibility settled */
    LV_STORE_ARCHIVE_ITEM_FLAG_ACTIVE = 1u << 1,  /* refused: active/unfinished item */
    LV_STORE_ARCHIVE_ITEM_FLAG_PENDING = 1u << 2, /* refused: pending evidence */
    LV_STORE_ARCHIVE_ITEM_FLAG_RESERVED_MASK = ~7u
};

typedef struct lv_store_archive_item {
    uint32_t struct_size;
    uint32_t flags; /* LV_STORE_ARCHIVE_ITEM_FLAG_* */
    uint32_t area;  /* JOURNAL / ARTIFACT_DEV / ARTIFACT_RELEASE */
    uint32_t reserved;
    const char *namespace;
    const char *name; /* object item; NULL/empty for JOURNAL */
    uint64_t writer_id;        /* JOURNAL */
    uint64_t through_sequence; /* JOURNAL */
    uint64_t evidence_ref;     /* opaque settled evidence/responsibility ref */
    uint64_t reserved2;
} lv_store_archive_item;

typedef struct lv_store_archive_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *archive_name; /* new unique archive unit name (relative, unsafe chars rejected) */
    uint32_t item_count;      /* 1..LVMPS_STORE_ARCHIVE_ITEMS_MAX */
    uint32_t reserved;
    const lv_store_archive_item *items;
    uint32_t required_durability; /* AT1 or AT2 */
    uint32_t reserved2;
} lv_store_archive_request;

enum {
    LV_STORE_ARCHIVE_RESULT_FLAG_NONE = 0,
    LV_STORE_ARCHIVE_RESULT_FLAG_SOURCES_RETAINED = 1u << 0, /* always set */
    LV_STORE_ARCHIVE_RESULT_FLAG_COVERAGE_VERIFIED = 1u << 1,
    LV_STORE_ARCHIVE_RESULT_FLAG_RESERVED_MASK = ~3u
};

typedef struct lv_store_archive_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_STORE_ARCHIVE_RESULT_FLAG_* */
    uint32_t outcome; /* lv_store_outcome */
    uint32_t achieved_durability;
    uint32_t persisted;
    uint32_t items_archived;
    uint32_t segments_archived;
    uint32_t reserved;
    uint64_t records_archived;
    uint64_t bytes_archived;
    lv_digest archive_digest; /* SHA-256 of the canonical archive manifest */
    uint64_t reserved2;
} lv_store_archive_result;

typedef struct lv_store_ops {
    uint32_t api_version; /* LVMPS_STORE_API_VERSION */
    uint32_t struct_size;
    void *ctx;

    /* open/close: open validates backend capabilities and required durability
     * (fail closed; see header rules), returns an opaque handle. close drains
     * nothing implicitly: pending writes that were not completed are not
     * reported as complete; close returns LV_OK after releasing resources, or
     * LV_E_NOT_READY if a writer is still active (caller must finish first). */
    lv_err (*open)(const lv_store_open_config *cfg, lv_store **out,
                   lv_diag *diag);
    lv_err (*close)(lv_store *store, lv_diag *diag);

    /* caps reports the backend's declaration (also usable without open via a
     * NULL store when backend_id is given; root_path may be NULL for caps).
     * info reports the effective state of an opened store. */
    lv_err (*caps)(lv_store *store, const char *backend_id,
                   const char *root_path, lv_store_caps *out, lv_diag *diag);
    lv_err (*info)(lv_store *store, lv_store_info *out, lv_diag *diag);

    /* Objects (STRUCTURE / ARTIFACT_DEV / ARTIFACT_RELEASE). */
    lv_err (*publish_object)(lv_store *store,
                             const lv_store_object_spec *spec,
                             lv_store_write_result *out, lv_diag *diag);
    lv_err (*read_object)(lv_store *store,
                          const lv_store_object_read *spec,
                          lv_bytes_out *out, lv_store_object_info *info,
                          lv_diag *diag);

    /* Explicit sync of file/dir/all under an area/object. No new data is
     * written; on an unknown/failed sync the result is UNKNOWN or
     * PUBLISHED_UNSYNCED and persisted is 0. Missing object ->
     * store.object_missing. */
    lv_err (*sync)(lv_store *store, uint32_t area, const char *namespace,
                   const char *name, uint32_t target, uint32_t required_durability,
                   lv_store_write_result *out, lv_diag *diag);

    /* Journal. */
    lv_err (*append_log)(lv_store *store, const lv_store_log_append *spec,
                         lv_store_log_append_result *out, lv_diag *diag);
    lv_err (*scan_log)(lv_store *store, const lv_store_log_scan *spec,
                       lv_store_log_scan_result *out, lv_diag *diag);

    /* Cache. */
    lv_err (*cache_put)(lv_store *store, const lv_store_cache_put *spec,
                        lv_store_write_result *out, lv_diag *diag);
    lv_err (*cache_get)(lv_store *store, const lv_cache_key *key,
                        lv_bytes_out *out, lv_cache_info *info, lv_diag *diag);
    lv_err (*cache_verify)(lv_store *store, const lv_cache_key *key,
                           lv_cache_info *info, lv_diag *diag);
    lv_err (*cache_list)(lv_store *store, lv_cache_info *out, uint32_t cap,
                         uint32_t *out_count, lv_diag *diag);
    lv_err (*cache_evict)(lv_store *store, const lv_store_cache_evict *spec,
                          lv_store_write_result *out, lv_diag *diag);

    /* Archive: seal settled journal ranges and/or settled objects into an
     * immutable archive unit (ARCHIVE area) with verified coverage. Sources
     * are never deleted. See lv_store_archive_request. */
    lv_err (*archive)(lv_store *store,
                      const lv_store_archive_request *spec,
                      lv_store_archive_result *out, lv_diag *diag);

    /* Type snapshots (M2 canonical container). */
    lv_err (*put_type_snapshot)(lv_store *store,
                                const lv_store_type_snapshot_put *spec,
                                lv_store_write_result *out, lv_diag *diag);
    lv_err (*get_type_snapshot)(lv_store *store,
                                const lv_store_type_snapshot_get *spec,
                                lv_bytes_out *out,
                                lv_store_type_snapshot_record *record,
                                lv_diag *diag);
    lv_err (*list_type_snapshots)(lv_store *store,
                                  lv_store_type_snapshot_record *out,
                                  uint32_t cap, uint32_t *out_count,
                                  lv_diag *diag);

    /* Key bindings (kernel/binding.h logical records; persistent envelope
     * format in this header). put_binding requires AT3: it encodes the record
     * with lvmps_binding_encode(), verifies the content hash, enforces
     * monotonic record_generation per logical key and appends a structure
     * commit. It never validates expiry/revocation (a record is a structure
     * fact); it validates record shape/invariants via lvmps_binding_encode()
     * and the content hash. Equal generation + identical canonical bytes is
     * idempotent; equal generation with different content or a lower generation
     * than the current one -> LV_E_CONSTRAINT_CHANGED / BINDING_STALE detail
     * binding.generation (no overwrite, no rollback, no re-activation). Higher
     * generation appends; the previous generation stays in history.
     *
     * get_binding decodes and validates the latest generation for
     * (kind, key) as of structure_commit: NULL/empty selects the current
     * structure head; a non-empty commit selects the binding history as of that
     * anchored commit (recovery passes anchor.structure_commit so bindings are
     * restored as of the same structure anchor, never silently from a newer
     * head). An unknown anchored revision is rejected (LV_E_STALE_HANDLE,
     * git.unknown_commit) rather than falling back to head. When now is
     * non-NULL, full lvmps_binding_validate(record,
     * now, ...) is run (expiry evaluated); when now is NULL, structural shape
     * and LV_BINDING_FLAG_REVOKED are evaluated and a time-bound record is
     * reported ACTIVE without evaluating expiry (the consumer MUST revalidate
     * expiry with its own clock via binding.h before using it; recovery passes
     * a real monotonic clock). It returns:
     *   ACTIVE    -> LV_OK, out_state=ACTIVE, out filled;
     *   EXPIRED   -> LV_E_LEASE_EXPIRED/LEASE_EXPIRED, out_state=EXPIRED,
     *                detail binding.expired, out filled (revalidate; never use);
     *   REVOKED   -> LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE, out_state=REVOKED,
     *                detail binding.revoked, out filled (never use);
     *   ABSENT    -> LV_E_NOT_READY/NOT_READY, out_state=ABSENT,
     *                detail binding.absent, out zeroed - missing is NOT a
     *                default and must never be interpreted as one;
     *   CORRUPT   -> LV_E_TYPE_MISMATCH/TYPE_MISMATCH, out_state=CORRUPT,
     *                detail binding.corrupt - fail closed, never default;
     *   storage unavailable -> LV_E_NOT_READY (store.unavailable/store.io).
     * Pointer fields in out are borrowed from store-owned decoded storage and
     * are valid until the next call on the same store handle or close.
     * Callers must branch on out_state; the per-kind consequence (AUTH missing
     * fail closed, DISPOSAL missing default+record, MODE missing never
     * upgrade, TYPE_BINDING missing/foreign block) is in kernel/binding.h.
     *
     * list_bindings returns the current (highest-generation) record for every
     * logical key of the kind, ordered by (kind, key), as of structure_commit
     * (NULL/empty = current head). It decodes and validates
     * structurally (no expiry evaluation); a corrupt current record is
     * reported as LV_E_TYPE_MISMATCH/TYPE_MISMATCH (binding.corrupt) with
     * *out_count = total logical keys, never silently skipped. Capacity
     * semantics: *out_count = total; insufficient cap fills cap entries and
     * returns LV_E_ARENA_FULL. */
    lv_err (*put_binding)(lv_store *store, const lv_binding_record *record,
                          uint32_t required_durability,
                          lv_store_write_result *out, lv_diag *diag);
    lv_err (*get_binding)(lv_store *store, uint32_t kind,
                          const lv_binding_key *key,
                          const char *structure_commit,
                          const lv_mono_time *now, lv_binding_state *out_state,
                          lv_binding_record *out, lv_diag *diag);
    lv_err (*list_bindings)(lv_store *store, uint32_t kind,
                            const char *structure_commit,
                            lv_binding_record *out, uint32_t cap,
                            uint32_t *out_count, lv_diag *diag);
} lv_store_ops;


#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_STORE_H */
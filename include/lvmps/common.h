/* lv-MPS v1.11 public contract: common definitions.
 *
 * Layer: common (shared by user plugin ABI, kernel plugin ABI, bridge, control).
 * Maturity: M0 target (freeze pending lead review) (ABI major 1, minor 0). Any incompatible change requires
 * an explicit contract change and ABI major bump; see P-013 and the M0 report.
 *
 * This header declares shared value types, closed error set, tri-state verdict,
 * diagnostic envelope, evidence envelope, identifiers and time values. It does
 * not contain policy, type catalogues, business logic or internal state.
 *
 * ASCII-only by contract: build scripts reject non-ASCII public headers.
 */
#ifndef LVMPS_COMMON_H
#define LVMPS_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- versions */

#define LVMPS_ABI_MAJOR 1u
#define LVMPS_ABI_MINOR 0u
#define LVMPS_ABI_PATCH 0u

/* Packed ABI version: (major << 16) | minor. Major mismatch is incompatible.
 * A provider with an equal major and a higher-or-equal minor is compatible
 * with a consumer requiring the lower minor (minor versions are additive).
 * Version magnitudes never imply compatibility by themselves; see
 * lvmps_abi_compatible(). */
#define LVMPS_ABI_MAKE(major, minor) \
    ((((uint32_t)(major)) << 16) | ((uint32_t)(minor) & 0xFFFFu))
#define LVMPS_ABI_CURRENT LVMPS_ABI_MAKE(LVMPS_ABI_MAJOR, LVMPS_ABI_MINOR)

#define LVMPS_IMAGE_FORMAT_VERSION 1u
#define LVMPS_CODEC_VERSION 1u
#define LVMPS_TYPE_SCHEMA_VERSION 1u

/* Opaque bounded arena (fixed-point object; definition is private to the
 * mechanism implementation). Forward-declared here so shared/user-facing
 * records can borrow an instance arena without including kernel headers. */
typedef struct lv_arena lv_arena;

/* -------------------------------------------------------------- error codes */

/* Closed mechanism return-code set (D13 v1.11 Appendix B.1). Values are stable
 * and must not be renumbered; 22 and 50 are reserved and are emitted only by
 * interfaces that declare them (the gate declares both; see kernel/gate.h).
 * A value outside this set is never a success. Failure propagation preserves
 * the original value plus issuer component/version (lv_diag).
 *
 * Precondition violations (NULL required pointers, invalid enum values, bad
 * capacities) are reported as LV_E_INTERNAL and must produce no side effect. */
typedef uint32_t lv_err;

enum {
    LV_OK = 0,
    LV_E_STALE_HANDLE = 10,
    LV_E_TYPE_MISMATCH = 11,
    LV_E_OWNER_MISMATCH = 12,
    LV_E_OUT_OF_SCOPE = 20,
    LV_E_UNJUDGED = 21,
    LV_E_CONSTRAINT_CHANGED = 22,
    LV_E_LEASE_EXPIRED = 23,
    LV_E_NOT_READY = 30,
    LV_E_DRAINING = 31,
    LV_E_DESTROYED = 32,
    LV_E_POOL_GONE = 40,
    LV_E_POOL_EPOCH = 41,
    LV_E_POOL_FULL = 42,
    LV_E_NOT_POOLABLE = 43,
    LV_E_DEPTH_EXCEEDED = 50,
    LV_E_ARENA_FULL = 51,
    LV_E_INTERNAL = 255
};

/* ------------------------------------------------------------- tri-state */

/* Three-state lattice: LEGAL < UNDECIDABLE < PROBLEM under conjunction, with
 * PROBLEM absorbing and UNDECIDABLE absorbing LEGAL. The three values are
 * never collapsed: "unknown" is not success. Invalid enumerators fail closed
 * to UNDECIDABLE in lvmps_tri_and(). */
typedef enum lv_tri {
    LV_TRI_LEGAL = 0,
    LV_TRI_PROBLEM = 1,
    LV_TRI_UNDECIDABLE = 2
} lv_tri;

/* ------------------------------------------------------------ constraint mode */

/* Constraint-coverage mode (D13 v1.11 6.7/8.4). This is NOT trust and NOT
 * isolation: an unrestricted capability is neither trusted nor isolated, and
 * a restricted domain is not a process-isolation boundary.
 * Restricted is the default; unrestricted requires an explicit grant. */
typedef enum lv_mode {
    LV_MODE_RESTRICTED = 0,
    LV_MODE_UNRESTRICTED = 1
} lv_mode;

/* Sentinel for "do not check the mode" in helper APIs. Not a valid mode. */
#define LVMPS_MODE_ANY 0xFFFFFFFFu

/* --------------------------------------------------------------- diagnostics */

/* Diagnostic reasons are separate from the closed return-code set so that
 * version mismatch, budget exhaustion, missing coverage, checker failure and
 * authorization failure stay distinguishable even when the return code is
 * generic. Reasons are not error codes and do not alter code semantics. */
typedef enum lv_reason {
    LV_REASON_NONE = 0,
    LV_REASON_OUT_OF_SCOPE = 1,
    LV_REASON_MISSING_COVERAGE = 2,
    LV_REASON_UNDECIDABLE = 3,
    LV_REASON_BUDGET_EXHAUSTED = 4,
    LV_REASON_VERSION_MISMATCH = 5,
    LV_REASON_ABI_INCOMPATIBLE = 6,
    LV_REASON_CHECKER_UNAVAILABLE = 7,
    LV_REASON_CHECKER_FAILED = 8,
    LV_REASON_AUTH_MISSING = 9,
    LV_REASON_AUTH_DENIED = 10,
    LV_REASON_AUTH_UNAVAILABLE = 11,
    LV_REASON_DISPOSAL_UNAVAILABLE = 12,
    LV_REASON_DISPOSAL_FAILED = 13,
    LV_REASON_CONSTRAINT_CHANGED = 14,
    LV_REASON_DEPTH_EXCEEDED = 15,
    LV_REASON_MODE_VIOLATION = 16,
    LV_REASON_HANDLE_STALE = 17,
    LV_REASON_BINDING_STALE = 18,
    LV_REASON_LEASE_EXPIRED = 19,
    LV_REASON_FAULT_LOG_FULL = 20,
    LV_REASON_FINISH_CONFLICT = 21,
    LV_REASON_UNKNOWN_OUTCOME = 22,
    LV_REASON_NOT_READY = 23,
    LV_REASON_INTERNAL = 24,
    LV_REASON_OWNER_MISMATCH = 25,
    LV_REASON_TYPE_MISMATCH = 26,
    LV_REASON_CAPACITY = 27,
    LV_REASON_SLOW_PATH_DISALLOWED = 28
} lv_reason;

/* Budget categories distinguish "steps exhausted" from "depth exceeded" etc. */
typedef enum lv_budget_kind {
    LV_BUDGET_NONE = 0,
    LV_BUDGET_STEPS = 1,
    LV_BUDGET_BYTES = 2,
    LV_BUDGET_DEPTH = 3,
    LV_BUDGET_TIME_NS = 4
} lv_budget_kind;

/* Diagnostic flags. They qualify the outcome; they never turn failure into
 * success. */
enum {
    LV_DIAG_FLAG_FAULT_UNRECORDED = 1u << 0, /* rejection occurred but fault log was full */
    LV_DIAG_FLAG_EFFECT_UNKNOWN = 1u << 1,   /* target may have produced an effect */
    LV_DIAG_FLAG_FALLBACK_USED = 1u << 2,    /* default disposition used after plugin failure */
    LV_DIAG_FLAG_RESERVED_MASK = ~7u
};

/* Diagnostic envelope: issuer component/version, reason, optional source
 * location and borrowed human-readable detail. Strings are borrowed for the
 * duration of the call and must not be retained. This is a same-domain record;
 * cross-process records use the versioned codec, never struct layout. */
typedef struct lv_diag {
    lv_err status;
    lv_reason reason;
    uint32_t budget_kind;       /* lv_budget_kind */
    uint32_t flags;             /* LV_DIAG_FLAG_* */
    uint32_t component_version; /* issuer component version */
    uint32_t line;              /* optional source line, 0 if unknown */
    const char *component;      /* static/borrowed component id, may be NULL */
    const char *detail;         /* borrowed detail, may be NULL */
    const char *location;       /* borrowed file/function, may be NULL */
} lv_diag;

/* --------------------------------------------------------------- evidence */

typedef enum lv_evidence_kind {
    LV_EVIDENCE_NONE = 0,
    LV_EVIDENCE_VERDICT = 1,
    LV_EVIDENCE_POLICY = 2,
    LV_EVIDENCE_CIC = 3,
    LV_EVIDENCE_DISPOSAL = 4
} lv_evidence_kind;

/* Evidence envelope produced by a judge/checker/auth hook. data is borrowed
 * for the call that receives the verdict; evidence is never authority by
 * itself and never replaces the gate's version revalidation. digest is
 * FNV-1a 64 of the evidence bytes for traceability, not a security primitive. */
typedef struct lv_evidence {
    uint32_t kind;      /* lv_evidence_kind */
    uint32_t version;   /* evidence/decider version */
    const uint8_t *data;
    size_t len;
    uint64_t digest;
    uint32_t flags;
    uint32_t reserved;
} lv_evidence;

/* A verdict is always explicit: tri-state + reason + evidence + diagnostic.
 * verdict is valid even when status is non-OK; if status != LV_OK the verdict
 * must never be treated as LEGAL by the caller. */
typedef struct lv_verdict {
    lv_tri verdict;
    uint32_t flags;
    lv_err status;
    lv_reason reason;
    lv_evidence evidence;
    lv_diag diag;
} lv_verdict;

/* ------------------------------------------------------------------- IDs */

/* Cell identity (D13 v1.11 17.1): (realm, instance, generation). Zero fields
 * are invalid; use lvmps_cell_id_valid(). realm and instance are allocated by
 * the owning domain; generation advances when a slot/instance is reused and
 * never moves backwards. An ID is not a capability. */
typedef struct lv_cell_id {
    uint64_t realm;
    uint64_t instance;
    uint64_t generation;
} lv_cell_id;

/* Operation identity: unique within an issuance domain and boot generation.
 * All fields are non-zero for a valid ID; local sequence numbers alone are not
 * globally unique. */
typedef struct lv_op_id {
    uint64_t issuance_domain;
    uint64_t boot_generation;
    uint64_t sequence;
} lv_op_id;

/* ------------------------------------------------------------------- values */

/* Borrowed input slice: valid for the duration of the call only. */
typedef struct lv_bytes_in {
    const uint8_t *ptr;
    size_t len;
} lv_bytes_in;

/* Caller-provided output buffer. On success len <= cap. If cap is too small,
 * the callee writes nothing, sets len to the required size and returns
 * LV_E_ARENA_FULL; partial writes are not reported as success. */
typedef struct lv_bytes_out {
    uint8_t *buf;
    size_t cap;
    size_t len;
} lv_bytes_out;

/* ------------------------------------------------------------------ time */

/* Monotonic time scoped by boot generation. Values from different boot
 * generations are never comparable; doing so fails with LV_E_LEASE_EXPIRED.
 * Expiry boundary is now >= deadline. */
typedef struct lv_mono_time {
    uint64_t ns;
    uint64_t boot_generation;
} lv_mono_time;

/* Wall-clock time for display/audit only; never used for lease decisions. */
typedef struct lv_wall_time {
    int64_t seconds;
    uint32_t nanos;
    uint32_t reserved;
} lv_wall_time;

/* ------------------------------------------------------- contract helpers */

/* Static string names; unknown values return "E_UNKNOWN" / "TRI_UNKNOWN" /
 * "REASON_UNKNOWN" respectively. Never NULL. */
const char *lvmps_err_name(lv_err err);
const char *lvmps_tri_name(lv_tri tri);
const char *lvmps_reason_name(lv_reason reason);

/* Conjunction on the three-state lattice. Invalid inputs yield UNDECIDABLE
 * (fail closed). */
lv_tri lvmps_tri_and(lv_tri a, lv_tri b);

bool lvmps_cell_id_valid(lv_cell_id id);
bool lvmps_op_id_valid(lv_op_id id);

/* Compare monotonic times. Returns LV_OK and sets *out_order to -1, 0 or 1.
 * Different boot generations return LV_E_LEASE_EXPIRED and leave *out_order
 * at 0. NULL out_order is LV_E_INTERNAL. */
lv_err lvmps_time_compare(lv_mono_time a, lv_mono_time b, int *out_order);

/* Deadline predicate: expired iff now >= deadline and both share the same
 * boot generation. Different boot generations return LV_E_LEASE_EXPIRED
 * (clock basis no longer valid). */
lv_err lvmps_deadline_expired(lv_mono_time now, lv_mono_time deadline, bool *out_expired);

/* 64-bit FNV-1a, used for interface/plugin identity hashes and evidence
 * digests. Not a security primitive; security decisions require structural
 * and provenance checks as well. data == NULL with len > 0 returns 0. */
uint64_t lvmps_fnv1a64(const void *data, size_t len);

/* Reset a diagnostic to the empty state (status LV_OK, reason NONE, flags 0). */
void lvmps_diag_clear(lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_COMMON_H */

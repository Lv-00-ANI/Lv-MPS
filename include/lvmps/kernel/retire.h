/* lv-MPS v1.11 public contract: role retirement and type/checker reference
 * protection (MPS-45; kplug.lifecycle guard, kplug.type_system extension,
 * kplug.meta_loader extension).
 *
 * Layer: kernel. Maturity: M3 new contract (M3.1, pending lead freeze).
 *
 * M2 deliberately shipped no checker/type unregister/retire. M3 adds the
 * reference-protected retirement surface WITHOUT changing the frozen M1/M2
 * headers:
 *
 *   1. lv_retire_guard_ops (optional symbol lvmps_retire_guard_ops_v1,
 *      exported by kplug.lifecycle): a live-reference registry. Instances,
 *      tasks and bindings register holds on the type version, checker version,
 *      authorization provider, disposal provider, protocol implementation or
 *      plugin they depend on. A hold is released when its binding is removed
 *      (after drain). Holds are never silently dropped; a stale hold blocks
 *      retirement/unload (fail closed).
 *   2. lv_type_retire_ops (optional symbol
 *      lvmps_type_system_retire_ops_v1, exported by kplug.type_system):
 *      tombstones an unreferenced type version or checker version. It is an
 *      additive extension; the frozen M1/M2 type system ops are unchanged.
 *      Every retire request carries the guard so live references are checked
 *      by the type system itself (a NULL guard fails closed). Retired
 *      (id, version) pairs are tombstones: they are never resurrected by
 *      re-registration, new pins or snapshot import; the historical record is
 *      retained for audit.
 *   3. lv_meta_loader_ext_ops (optional symbol lvmps_meta_loader_ext_ops_v1,
 *      exported by kplug.meta_loader): get_hook_ops() exposes the loaded
 *      user-plugin hook ops (authorization/disposal/checker) to M4/M6a, and
 *      unload_checked() refuses to unload a plugin with live guard holds.
 *
 * Rules (MPS-45):
 *   - All roles (kernel C plugin, kernel/user authorization provider, checker,
 *     business Cell/task) share the single CellCore lifecycle; this header
 *     adds reference protection, not a second lifecycle.
 *   - A checker version bound by a non-retired type registration, or held by
 *     a live reference, cannot be silently unloaded/replaced: retire_checker
 *     rejects with E_DRAINING (retire.type_binding / retire.refs). Several
 *     versions of one checker may coexist; retiring one version never affects
 *     another version, another type version, old pins or old views.
 *   - A type version with live references cannot be retired (E_DRAINING /
 *     retire.refs); a current (REGISTERED) type version must be superseded
 *     before retirement (E_NOT_READY / retire.current). Old pins/instances
 *     keep old versions; retiring a version never rewrites them.
 *   - Base types, base checkers, kernel default authorization and other kernel
 *     materials are never user-retirable: retire rejects with E_OUT_OF_SCOPE /
 *     retire.kernel_material. Kernel update/bootstrap (M6c) replaces them via
 *     the old/current-rules A0-A3 path.
 *   - Unreferenced user plugin unload: retire_checker (if a checker is
 *     registered) -> unload_checked (guard query, then meta_loader unload).
 *     If fini fails, the load record remains retryable and no half-unloaded
 *     successful status is reported.
 *   - Authorization/disposal provider bindings registered by M4/M6a hold
 *     LV_RETIRE_TARGET_AUTH_PROVIDER / LV_RETIRE_TARGET_DISPOSAL_PROVIDER
 *     (with provider id/hash/version and load_id/cell); unload_checked then
 *     rejects E_DRAINING / retire.refs while the binding is live. Removing a
 *     binding releases its hold; missing/corrupt bindings still fail closed in
 *     their own domains.
 *
 * Snapshot/recovery note (lead ruling D-4, 2026-12-19): the M2 type snapshot
 * format is unchanged and does not carry a tombstone field. Tombstones are
 * persisted by M6b as a structure-layer versioned retirement record and are
 * applied AFTER snapshot/import recovery; a snapshot therefore cannot
 * resurrect a retired (type/checker id, version) because the retirement record
 * is applied after the import (attempted re-registration/new pin/new view is
 * rejected with retire.retired). M3 defines the in-memory tombstone semantics
 * and the optional extension ops; the persistent retirement record format is
 * owned by M6b (see audit/implementation/v111-m6b-contract-report.md).
 *
 * ABI: each ops struct has api_version=1 and struct_size; reserved fields must
 * be 0. Error mapping:
 *   bad args/struct_size/flags/reserved          -> E_INTERNAL (retire.args)
 *   unknown type/checker/load id                 -> E_OUT_OF_SCOPE /
 *                                                   MISSING_COVERAGE (retire.unknown)
 *                                                   or E_STALE_HANDLE (retire.load)
 *   unknown/released hold id                     -> E_STALE_HANDLE (retire.hold)
 *   base type/checker/kernel material            -> E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *                                                   (retire.kernel_material)
 *   live references / type bindings              -> E_DRAINING / NOT_READY
 *                                                   (retire.refs /
 *                                                   retire.type_binding)
 *   current type version                         -> E_NOT_READY / NOT_READY
 *                                                   (retire.current)
 *   missing guard / extension unsupported        -> E_NOT_READY / NOT_READY
 *                                                   (retire.guard /
 *                                                   retire.unsupported)
 *   re-register/resurrect retired (id,version)   -> E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *                                                   (retire.retired)
 *   load not ACTIVE / hook not exported          -> E_NOT_READY (retire.load)
 *   capacity exhausted                           -> E_POOL_FULL / CAPACITY
 *                                                   (retire.capacity)
 *   retire of an already retired version is an idempotent LV_OK with
 *     tombstone=1 and outcome=ALREADY_RETIRED (no state change).
 */
#ifndef LVMPS_KERNEL_RETIRE_H
#define LVMPS_KERNEL_RETIRE_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/type.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/type.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_RETIRE_API_VERSION 1u
#define LVMPS_RETIRE_GUARD_OPS_SYMBOL "lvmps_retire_guard_ops_v1"
#define LVMPS_TYPE_SYSTEM_RETIRE_OPS_SYMBOL "lvmps_type_system_retire_ops_v1"
#define LVMPS_META_LOADER_EXT_OPS_SYMBOL "lvmps_meta_loader_ext_ops_v1"
#define LVMPS_RETIRE_MAX_HOLDS 512u
#define LVMPS_RETIRE_MAX_HOLDERS 512u

#define LVMPS_DETAIL_RETIRE_ARGS "retire.args"
#define LVMPS_DETAIL_RETIRE_UNKNOWN "retire.unknown"
#define LVMPS_DETAIL_RETIRE_HOLD "retire.hold"
#define LVMPS_DETAIL_RETIRE_REFS "retire.refs"
#define LVMPS_DETAIL_RETIRE_TYPE_BINDING "retire.type_binding"
#define LVMPS_DETAIL_RETIRE_CURRENT "retire.current"
#define LVMPS_DETAIL_RETIRE_RETIRED "retire.retired"
#define LVMPS_DETAIL_RETIRE_KERNEL_MATERIAL "retire.kernel_material"
#define LVMPS_DETAIL_RETIRE_UNSUPPORTED "retire.unsupported"
#define LVMPS_DETAIL_RETIRE_GUARD "retire.guard"
#define LVMPS_DETAIL_RETIRE_LOAD "retire.load"
#define LVMPS_DETAIL_RETIRE_CAPACITY "retire.capacity"

/* Retention target: what a live reference or retirement request names. */
typedef enum lv_retire_target_kind {
    LV_RETIRE_TARGET_NONE = 0,
    LV_RETIRE_TARGET_TYPE = 1,              /* type_id/type_version/content_hash */
    LV_RETIRE_TARGET_CHECKER = 2,           /* checker_id/version/content_hash */
    LV_RETIRE_TARGET_AUTH_PROVIDER = 3,     /* provider id/hash/version + load_id/cell */
    LV_RETIRE_TARGET_DISPOSAL_PROVIDER = 4, /* provider id/hash/version + load_id/cell */
    LV_RETIRE_TARGET_PROTOCOL_IMPL = 5,     /* protocol content hash + cell/load_id */
    LV_RETIRE_TARGET_PLUGIN = 6             /* load_id and/or cell */
} lv_retire_target_kind;

typedef struct lv_retire_target {
    uint32_t struct_size;
    uint32_t kind; /* lv_retire_target_kind */
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
    lv_type_pin type_pin; /* TYPE: exact (id, version, content_hash) */
    const char *checker_id;
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t reserved2;
    const char *provider_id;
    uint64_t provider_id_hash;
    uint32_t provider_version;
    uint32_t reserved3;
    uint64_t load_id;
    lv_cell_id cell;
    uint64_t protocol_version;
    uint64_t protocol_content_hash;
    uint64_t reserved4;
} lv_retire_target;

/* ------------------------------------------------ live reference guard */

/* A hold registers count >= 1 references from a holder Cell (instance/task/
 * binding) to one target. The holder must be a valid Cell id; the target must
 * carry the fields required by its kind. Holds block retirement/unload until
 * released; a destroyed holder must have released its holds (a lingering hold
 * fails closed and blocks retirement, never silently disappears). */
typedef struct lv_retire_hold {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t hold_id; /* out on hold; in/out on release/query */
    lv_cell_id holder;
    lv_op_id op;
    lv_retire_target target;
    uint64_t count; /* >= 1 */
    lv_evidence evidence;
} lv_retire_hold;

typedef struct lv_retire_query {
    uint32_t struct_size;
    uint32_t flags;
    lv_retire_target target;
    uint64_t live_holds; /* number of hold records matching the target */
    uint64_t live_refs;  /* sum of their counts */
    uint64_t holders;    /* distinct holder Cells */
    uint64_t by_kind[8]; /* live_refs summed per lv_retire_target_kind */
} lv_retire_query;

typedef struct lv_retire_guard_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t live_holds;
    uint32_t live_holders;
    uint64_t holds;
    uint64_t releases;
    uint64_t rejects;
    uint64_t stale_rejects;
    uint64_t capacity_rejects;
} lv_retire_guard_stats;

typedef struct lv_retire_guard_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;
    lv_cell_core *cells;
    uint32_t max_holds;
    uint32_t max_holders;
} lv_retire_guard_config;

/* Guard ops. configure() first. query() matches target fields present for the
 * kind: for PLUGIN it matches holds whose load_id equals the query load_id
 * (non-zero) or whose target cell equals the query cell; a query with both
 * zero matches nothing. release() is one-time; a repeated release is
 * E_STALE_HANDLE (retire.hold). */
typedef struct lv_retire_guard_ops {
    uint32_t api_version; /* LVMPS_RETIRE_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*configure)(void *ctx, const lv_retire_guard_config *cfg,
                        lv_diag *diag);
    lv_err (*hold)(void *ctx, const lv_retire_hold *spec,
                   lv_retire_hold *out, lv_diag *diag);
    lv_err (*release)(void *ctx, uint64_t hold_id, lv_diag *diag);
    lv_err (*query)(void *ctx, const lv_retire_target *target,
                    lv_retire_query *out, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_retire_guard_stats *out, lv_diag *diag);
} lv_retire_guard_ops;

/* ------------------------------------- type/checker retirement (tombstones) */

typedef enum lv_retire_outcome {
    LV_RETIRE_OUTCOME_NONE = 0,
    LV_RETIRE_OUTCOME_RETIRED = 1,
    LV_RETIRE_OUTCOME_ALREADY_RETIRED = 2,
    LV_RETIRE_OUTCOME_REJECTED = 3
} lv_retire_outcome;

typedef struct lv_type_retire_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t kind;  /* LV_RETIRE_TARGET_TYPE or LV_RETIRE_TARGET_CHECKER */
    uint32_t reserved;
    lv_type_pin type_pin; /* TYPE target */
    const char *checker_id;
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t reserved2;
    lv_op_id op;
    lv_cell_id actor;
    const lv_retire_guard_ops *guard; /* required; NULL -> E_NOT_READY (retire.guard) */
    lv_evidence evidence;
} lv_type_retire_request;

typedef struct lv_type_retire_report {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t outcome; /* lv_retire_outcome */
    uint32_t reserved;
    uint64_t live_refs;
    uint64_t type_bindings;    /* non-retired type registrations binding a checker */
    uint64_t checker_bindings; /* checkers referenced by the retired type (informational) */
    uint64_t tombstone;        /* 1 if the (id,version) is retired after the call */
    lv_err last_error;
    uint32_t reason; /* lv_reason */
    uint32_t reserved2;
    lv_diag diag;
} lv_type_retire_report;

typedef struct lv_retire_state {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t kind;     /* LV_RETIRE_TARGET_TYPE / CHECKER */
    uint32_t retired;  /* 1 = tombstoned */
    uint32_t registered; /* 1 = record still exists for audit/history */
    uint32_t current;  /* TYPE: 1 if REGISTERED current */
    uint64_t live_refs;
    lv_mono_time retired_at;
} lv_retire_state;

typedef struct lv_type_retire_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t retire_calls;
    uint64_t types_retired;
    uint64_t checkers_retired;
    uint64_t already_retired;
    uint64_t rejected_refs;
    uint64_t rejected_type_bindings;
    uint64_t rejected_current;
    uint64_t rejected_kernel_material;
    uint64_t unknown_targets;
    uint64_t resurrect_rejects;
} lv_type_retire_stats;

/* Optional kplug.type_system extension. The frozen M2 ops remain authoritative
 * for registration/query/snapshots except that retired (id,version) cannot be
 * re-registered or re-pinned/compiled; attempts fail with retire.retired.
 * retire_type/retire_checker are idempotent for an already retired target. */
typedef struct lv_type_retire_ops {
    uint32_t api_version; /* LVMPS_RETIRE_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*retire_type)(void *ctx, const lv_type_retire_request *request,
                          lv_type_retire_report *out, lv_diag *diag);
    lv_err (*retire_checker)(void *ctx, const lv_type_retire_request *request,
                             lv_type_retire_report *out, lv_diag *diag);
    lv_err (*get_retire_state)(void *ctx, const lv_retire_target *target,
                               lv_retire_state *out, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_type_retire_stats *out, lv_diag *diag);
} lv_type_retire_ops;

/* --------------------------------------- meta loader extension (M4/M6a) */

/* Optional kplug.meta_loader extension (additive; the frozen M1
 * lv_meta_loader_ops is unchanged).
 *   get_hook_ops: returns the ops pointer for a loaded plugin's declared hook
 *     family. hook_kind is LV_PLUGIN_HOOK_AUTH -> const lv_auth_ops *,
 *     LV_PLUGIN_HOOK_DISPOSAL -> const lv_disposal_ops *,
 *     LV_PLUGIN_HOOK_CHECKER -> const lv_checker_ops * (same as
 *     get_checker_ops). out_ops receives a const void * to be cast according
 *     to hook_kind; the pointer is valid while the plugin is loaded and
 *     ACTIVE. BUSINESS/META have no hook ops (use get_target); asking for
 *     them returns E_OUT_OF_SCOPE. Unknown load id -> E_STALE_HANDLE; not
 *     ACTIVE -> E_NOT_READY; hook not declared -> E_NOT_READY.
 *   unload_checked: queries the guard for LV_RETIRE_TARGET_PLUGIN with the
 *     plugin's load_id/cell; any live hold -> E_DRAINING (retire.refs) and the
 *     plugin remains ACTIVE. Otherwise it invokes the normal unload path;
 *     fini failure remains retryable (UNLOAD_FAILED) and is never reported as
 *     unloaded. For a checker plugin, retire_checker must have succeeded
 *     first (a checker still bound by type registrations is rejected there);
 *     for authorization/disposal providers, the binding owner holds the
 *     reference and releases it after unbinding/draining.
 *   resolve_symbol: supply-primitive-style lookup of an optional exported
 *     symbol from a loaded user plugin (mirrors the kernel loader's
 *     lvmps_plugin_loader_resolve for user plugins). It does not interpret the
 *     symbol: the caller validates its version/ABI and fails closed on
 *     absence. M4 uses it to resolve its optional lvmps_auth_m4_v1 extension
 *     from a plugin whose v1 hook ops came from get_hook_ops; M6a may resolve
 *     optional disposal extensions similarly. Only ACTIVE plugins: unknown
 *     load id -> E_STALE_HANDLE; not ACTIVE -> E_NOT_READY; NULL args ->
 *     E_INTERNAL; symbol absent -> E_OUT_OF_SCOPE/MISSING_COVERAGE. The
 *     returned pointer is valid while the plugin stays loaded; the caller must
 *     not cache it beyond unload.
 */
typedef struct lv_meta_loader_ext_ops {
    uint32_t api_version; /* LVMPS_RETIRE_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*get_hook_ops)(void *ctx, uint64_t load_id, uint32_t hook_kind,
                           const void **out_ops, lv_diag *diag);
    lv_err (*unload_checked)(void *ctx, uint64_t load_id,
                             const lv_retire_guard_ops *guard,
                             lv_diag *diag);
    lv_err (*resolve_symbol)(void *ctx, uint64_t load_id,
                             const char *symbol, void **out,
                             lv_diag *diag);
} lv_meta_loader_ext_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_RETIRE_H */
/* lv-MPS v1.11 public contract: constraint service and compiled allow view.
 *
 * Layer: kernel (kernel plugin kplug.constraint; consumed by the invocation
 * gate and task bindings). Maturity: M1 minimal compiled allow view (compile /
 * install / version / gate hook); M2/M4 may extend the entry format.
 *
 * The constraint service compiles task constraints into a bounded local allow
 * view, installs it for a restricted task Cell and registers a fast CHECK gate
 * hook that evaluates the view. Constraint execution is independent of type
 * judgement: the type system answers "does the target satisfy the type"; the
 * constraint view answers "is this operation inside the compiled allow set and
 * its per-operation limit"; the gate reserves quota/in-flight and revalidates
 * versions at the same commit boundary. This contract does NOT fix a grant,
 * ACL, capability or P/T/B/L structure: the view is a compiled allow set, and
 * the authorization structure remains plugin-defined (kernel default minimal
 * in M1; full model in M4).
 *
 * M1 allow entry key: (effect_kind, target_type). The M0 gate request carries
 * target_type, effect_kind and reserved_units rather than a protocol op-kind;
 * read calls use LV_EFFECT_NONE and state writes use LV_EFFECT_STATE. A
 * future format may add an operation-kind key through a new view/entry format
 * (below), never by reinterpreting existing fields. Targets are matched on
 * the handle type tag (lv_handle.type / lv_gate_request.target_type).
 *
 * View format and versioning:
 *   - view_format/entry_format identify the compiled representation;
 *     M1 accepts LVMPS_ALLOW_VIEW_FORMAT_M1 / LVMPS_ALLOW_ENTRY_FORMAT_M1 and
 *     entry_size == sizeof(lv_allow_entry). Unknown format/size is rejected as
 *     LV_E_TYPE_MISMATCH.
 *   - compile assigns a non-zero view_id and monotonic view_version and a
 *     content_hash over format + canonical entries; identical entries produce
 *     identical content_hash. Compiled views are immutable and versioned.
 *   - install binds a compiled view to a task Cell and assigns a non-zero
 *     view_epoch (incremented per install) and constraint_version (equal to the
 *     installed view_version). Gate versions must carry the same view_epoch and
 *     constraint_version; gate pre-check/commit returns LV_E_CONSTRAINT_CHANGED
 *     when the installed binding changes after evaluation.
 *   - install replaces an existing binding for the task; old epochs are no
 *     longer valid for new admissions. uninstall removes the binding; missing
 *     binding is reported as LV_E_NOT_READY by get_binding and as UNDECIDABLE/
 *     MISSING_COVERAGE by the hook.
 *   - M2 note: the allow-view format/entry/epoch semantics above are frozen
 *     and unchanged in M2. lv_allow_binding.view_epoch remains the Cell's
 *     task-binding epoch carried in lv_gate_versions.view_epoch; the type
 *     system's compiled check views (kernel/type.h) are a separate versioned
 *     domain and are never compared against this epoch numerically. A change
 *     of the installed allow binding/epoch is rejected by the gate commit and
 *     this hook's version check with LV_E_CONSTRAINT_CHANGED; a stale compiled
 *     check view is rejected with the same status by the type hook.
 *
 * Hook decisions (fast CHECK hook registered in kplug.constraint init):
 *   - view missing for actor -> LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE
 *   - request versions do not match the installed binding -> fail closed
 *     (LV_TRI_UNDECIDABLE, LV_REASON_VERSION_MISMATCH)
 *   - a matching DENY entry wins -> LV_TRI_PROBLEM, LV_REASON_OUT_OF_SCOPE
 *   - no matching entry and entry_count == 0 (explicit empty allow set)
 *     -> LV_TRI_PROBLEM, LV_REASON_OUT_OF_SCOPE
 *   - no matching entry and entry_count > 0 (missing key)
 *     -> LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE
 *   - matching allow entry: reserved_units <= max_units (or max_units == 0)
 *     -> LV_TRI_LEGAL; otherwise LV_TRI_PROBLEM, LV_REASON_OUT_OF_SCOPE
 *   - quota/in-flight totals are reserved atomically by the gate commit against
 *     the Cell quota_units/max_inflight; the hook never reserves or mutates
 *     state. Entries with target_type == 0 match any target type; effect_kind
 *     == LVMPS_ALLOW_ANY matches any effect kind.
 *   Gate maps PROBLEM to LV_E_OUT_OF_SCOPE and UNDECIDABLE to LV_E_UNJUDGED,
 *   preserving diag.reason. A rejected admission invokes no target and reserves
 *   nothing (M0 gate guarantee).
 *
 * Error mapping for ops:
 *   invalid arguments / bad flags / entry count > max   -> LV_E_INTERNAL
 *   unsupported view/entry format or entry_size        -> LV_E_TYPE_MISMATCH
 *   unknown view (id/version)                          -> LV_E_OUT_OF_SCOPE
 *   unknown task Cell                                  -> LV_E_STALE_HANDLE
 *   task Cell not restricted (mode != RESTRICTED)      -> LV_E_OUT_OF_SCOPE
 *   get_binding / uninstall without a binding          -> LV_E_NOT_READY
 */
#ifndef LVMPS_KERNEL_CONSTRAINT_H
#define LVMPS_KERNEL_CONSTRAINT_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/gate.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_CONSTRAINT_API_VERSION 1u
#define LVMPS_CONSTRAINT_OPS_SYMBOL "lvmps_constraint_ops_v1"
#define LVMPS_ALLOW_VIEW_FORMAT_M1 1u
#define LVMPS_ALLOW_ENTRY_FORMAT_M1 1u
#define LVMPS_ALLOW_VIEW_MAX_ENTRIES 64u
#define LVMPS_ALLOW_ANY 0xFFFFFFFFu

enum {
    LV_ALLOW_ENTRY_ALLOW = 0,
    LV_ALLOW_ENTRY_DENY = 1u << 0,
    LV_ALLOW_ENTRY_RESERVED_MASK = ~1u
};

/* One compiled allow entry. M1 key: (effect_kind, target_type).
 * target_type == 0 matches any handle type tag; effect_kind ==
 * LVMPS_ALLOW_ANY matches any lv_effect_kind. max_units == 0 means no
 * per-operation unit limit; otherwise reserved_units must be <= max_units. */
typedef struct lv_allow_entry {
    uint32_t effect_kind; /* lv_effect_kind or LVMPS_ALLOW_ANY */
    uint32_t target_type; /* handle type tag, or 0 = any */
    uint32_t flags;       /* LV_ALLOW_ENTRY_* */
    uint32_t reserved;    /* must be 0 */
    uint64_t max_units;
} lv_allow_entry;

typedef struct lv_allow_view_spec {
    uint32_t struct_size;
    uint32_t view_format;  /* LVMPS_ALLOW_VIEW_FORMAT_M1 */
    uint32_t entry_format; /* LVMPS_ALLOW_ENTRY_FORMAT_M1 */
    uint32_t flags;        /* must be 0 */
    uint32_t entry_count;  /* <= LVMPS_ALLOW_VIEW_MAX_ENTRIES */
    uint32_t entry_size;   /* sizeof(lv_allow_entry) for M1 */
    const lv_allow_entry *entries; /* borrowed for compile; may be NULL if 0 */
    uint32_t reserved;
    uint32_t reserved2;
} lv_allow_view_spec;

typedef struct lv_allow_view_info {
    uint32_t struct_size;
    uint32_t view_format;
    uint32_t entry_format;
    uint32_t entry_count;
    uint32_t flags;
    uint32_t reserved;
    uint64_t view_id;
    uint64_t view_version;
    uint64_t content_hash;
} lv_allow_view_info;

typedef struct lv_allow_binding {
    uint32_t struct_size;
    uint32_t view_format;
    uint32_t entry_format;
    uint32_t flags;
    lv_cell_id task;
    uint64_t view_id;
    uint64_t view_version;
    uint64_t view_epoch;        /* non-zero; must match gate versions.view_epoch */
    uint64_t constraint_version;/* == view_version; gate versions.constraint_version */
    uint64_t content_hash;
} lv_allow_binding;

typedef struct lv_constraint_stats {
    uint32_t struct_size;
    uint32_t installed_views;
    uint64_t views_compiled;
    uint64_t checks;
    uint64_t allowed;
    uint64_t denied;
    uint64_t undecidable;
} lv_constraint_stats;

typedef struct lv_constraint_ops {
    uint32_t api_version; /* LVMPS_CONSTRAINT_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*compile)(void *ctx, const lv_allow_view_spec *spec,
                      lv_allow_view_info *out, lv_diag *diag);
    lv_err (*install)(void *ctx, const lv_cell_id *task, uint64_t view_id,
                      uint64_t view_version, lv_allow_binding *out,
                      lv_diag *diag);
    lv_err (*get_binding)(void *ctx, const lv_cell_id *task,
                          lv_allow_binding *out, lv_diag *diag);
    lv_err (*uninstall)(void *ctx, const lv_cell_id *task, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_constraint_stats *out, lv_diag *diag);
} lv_constraint_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_CONSTRAINT_H */

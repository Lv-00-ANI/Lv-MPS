/* lv-MPS v1.11 public contract: CellCore (MK execution-domain invariants).
 *
 * Layer: kernel ABI / minimal execution core. Maturity: M0 target (freeze pending lead review).
 *
 * CellCore holds only the invariants that cannot be delegated to a plugin:
 * Cell identity (realm, instance, generation), parent/child relation, the
 * eight-state lifecycle guard, mode tag, admission/in-flight and quota
 * counters, image reference and control generation. Task/protocol/lifecycle
 * orchestration, roles' semantics, authorization and effects live in kernel
 * plugins or user plugins; CellCore does not interpret the opaque 'roles' bits
 * and grants no permission from them.
 *
 * Lifecycle state machine (D13 v1.11 16):
 *   CREATED -> LOADING -> READY -> RUNNING -> DRAINING -> DRAINED -> DESTROYED
 *   any non-terminal state -> FAILED -> DESTROYED
 *   DESTROYED is absorbing. DESTROYED requires DRAINED or FAILED, zero
 *   in-flight/reserved admissions and no non-terminal children.
 *
 * Mode: M0 CellCore creates restricted domains only. Unrestricted domains
 * require an explicit mode grant (M4); requesting LV_MODE_UNRESTRICTED here
 * fails closed with LV_E_OUT_OF_SCOPE / LV_REASON_MODE_VIOLATION.
 *
 * Parent stop: an admission in a descendant is rejected while any ancestor is
 * DRAINING/DRAINED (LV_E_DRAINING) or DESTROYED/FAILED (LV_E_DESTROYED); the
 * gate enforces this via CellCore. CellCore itself does not auto-transition
 * children.
 *
 * All operations are linearizable and safe for concurrent use; critical
 * sections are short and invoke no callbacks.
 */
#ifndef LVMPS_KERNEL_CELL_H
#define LVMPS_KERNEL_CELL_H

#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum lv_cell_state {
    LV_CELL_CREATED = 0,
    LV_CELL_LOADING = 1,
    LV_CELL_READY = 2,
    LV_CELL_RUNNING = 3,
    LV_CELL_DRAINING = 4,
    LV_CELL_DRAINED = 5,
    LV_CELL_DESTROYED = 6,
    LV_CELL_FAILED = 7
} lv_cell_state;

typedef struct lv_cell_core lv_cell_core;

typedef struct lv_cell_core_config {
    lv_arena *arena;
    uint64_t realm;     /* non-zero */
    uint32_t max_cells; /* >= 1 */
    uint32_t flags;     /* must be 0 */
} lv_cell_core_config;

/* Create the CellCore registry. arena must outlive the registry. */
lv_err lvmps_cell_core_create(const lv_cell_core_config *cfg,
                              lv_cell_core **out);

/* Create a Cell. parent == {0,0,0} creates a root Cell; otherwise parent must
 * exist and be READY or RUNNING. A restricted parent can only create a
 * restricted child (mode escalation -> LV_E_OUT_OF_SCOPE). The new Cell starts
 * in CREATED with in_flight == 0 and reserved_units == 0.
 *   parent DRAINING/DRAINED -> LV_E_DRAINING
 *   parent DESTROYED/FAILED -> LV_E_DESTROYED
 *   parent CREATED/LOADING  -> LV_E_NOT_READY
 *   registry full           -> LV_E_ARENA_FULL */
typedef struct lv_cell_spec {
    lv_cell_id parent;
    uint32_t mode;         /* M0: LV_MODE_RESTRICTED only */
    uint32_t roles;        /* opaque observational bits; no permission */
    uint64_t image_ref;    /* opaque ProgramImage reference */
    uint32_t max_inflight; /* >= 1 */
    uint32_t reserved;
    uint64_t quota_units;  /* 0 = no quota units available */
} lv_cell_spec;

lv_err lvmps_cell_core_add(lv_cell_core *core, const lv_cell_spec *spec,
                           lv_cell_id *out_id);

/* Guarded state transition. Allowed edges:
 *   CREATED->LOADING; LOADING->READY|FAILED; READY->RUNNING|DRAINING|FAILED;
 *   RUNNING->DRAINING|FAILED; DRAINING->DRAINED|FAILED; DRAINED->DESTROYED;
 *   FAILED->DESTROYED; any non-DESTROYED state->FAILED.
 * A transition to DESTROYED additionally requires zero in-flight/reserved
 * admissions and no non-terminal children (else LV_E_DRAINING).
 * From DESTROYED: LV_E_DESTROYED. Other illegal edges: LV_E_NOT_READY.
 * Unknown cell: LV_E_STALE_HANDLE. */
lv_err lvmps_cell_core_transition(lv_cell_core *core, const lv_cell_id *id,
                                  uint32_t to_state);

/* Read-only snapshot of a Cell. Unknown cell -> LV_E_STALE_HANDLE. */
typedef struct lv_cell_info {
    lv_cell_id id;
    lv_cell_id parent;
    uint32_t state;        /* lv_cell_state */
    uint32_t mode;         /* lv_mode */
    uint32_t roles;
    uint32_t children;
    uint32_t in_flight;
    uint32_t max_inflight;
    uint64_t quota_units;
    uint64_t reserved_units;
    uint64_t image_ref;
    uint64_t control_gen;
    lv_mono_time created_at;
    uint32_t reserved0;
    uint32_t reserved1;
} lv_cell_info;

lv_err lvmps_cell_core_get(lv_cell_core *core, const lv_cell_id *id,
                           lv_cell_info *out);

/* List direct children of a Cell (or roots when parent is all-zero). *out_count
 * always receives the total number of matching children. If cap is too small,
 * fills cap entries and returns LV_E_ARENA_FULL; out may be NULL when cap==0.
 * Unknown parent -> LV_E_STALE_HANDLE. */
lv_err lvmps_cell_core_children(lv_cell_core *core, const lv_cell_id *parent,
                                lv_cell_id *out, size_t cap, size_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_CELL_H */

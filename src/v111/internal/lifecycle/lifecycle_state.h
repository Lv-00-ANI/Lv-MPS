/* lv-MPS v1.11 internal header: shared lifecycle service state (M3).
 *
 * NOT a public include/lvmps ABI. Shared by the lifecycle service source files
 * (src/v111/kernel/lifecycle/lifecycle_*.c). It never includes M4/M6b headers
 * and never defines a second lifecycle: every state transition of a Cell is
 * delegated to the mechanism kernel CellCore.
 *
 * Synchronization: one service mutex protects all service tables. CellCore
 * operations (get/add/children/transition) are called while holding that lock;
 * CellCore takes its own short lock and never calls back into lifecycle.
 * External callbacks (probe, observe, the retire guard used by type retire) are
 * never invoked while the service lock is held: probe callbacks are invoked
 * between unlocked validation and re-validation, observe callbacks after the
 * lock is dropped and the operation is complete.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_LIFECYCLE_STATE_H
#define LVMPS_INTERNAL_LIFECYCLE_STATE_H

#include "internal/lifecycle/lifecycle_internal.h"

#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define LC_COMPONENT "lvmps.lifecycle"
#define LC_COMPONENT_VERSION 1u

#define LC_STOP_INIT_CAP 32u
#define LC_STOP_MAX_CAP 4096u
#define LC_POOL_KEY_BUF 128u
#define LC_SERVICE_KEY_BUF (LVMPS_TASK_SERVICE_KEY_MAX + 1u)
#define LC_TEXT_BUF (LVMPS_TASK_TEXT_MAX + 1u)

/* Per-task plan state. cell is the child Cell identity; parent is the Cell it
 * was created under; lifecycle ownership is tracked separately (defaults to the
 * parent and is changed only by transfer). */
typedef struct lc_task_slot {
    uint8_t used;
    uint8_t pad[7];
    lv_cell_id cell;
    lv_cell_id parent;
    uint64_t plan_version;
    uint64_t plan_revisions;
    uint64_t task_set_id;
    uint64_t view_id;
    uint64_t view_version;
    uint64_t quota_source;
    uint64_t quota_units;
    uint32_t max_inflight;
    uint32_t mode;
    uint32_t allowed_effects;
    uint32_t on_expiry;
    uint32_t flags;
    uint32_t required_count;
    uint32_t optional_count;
    uint32_t disposal_count;
    uint32_t planned_child_count;
    lv_cell_id planned_children[LVMPS_TASK_MAX_CHILDREN];
    char required[LVMPS_TASK_MAX_SERVICES][LC_SERVICE_KEY_BUF];
    char optional[LVMPS_TASK_MAX_SERVICES][LC_SERVICE_KEY_BUF];
    char disposal[LVMPS_TASK_MAX_DISPOSALS][LC_TEXT_BUF];
    const char *required_ptrs[LVMPS_TASK_MAX_SERVICES];
    const char *optional_ptrs[LVMPS_TASK_MAX_SERVICES];
    const char *disposal_ptrs[LVMPS_TASK_MAX_DISPOSALS];
    char subject[LC_TEXT_BUF];
    char output_contract[LC_TEXT_BUF];
    char goal[LC_TEXT_BUF];
    char completion_criteria[LC_TEXT_BUF];
    lv_evidence completion_evidence;
    lv_mono_time deadline;
    lv_mono_time response_deadline;
    lv_mono_time created_at;
    lv_mono_time updated_at;
} lc_task_slot;

/* Lifecycle ownership override (only cells that have been transferred need a
 * record; every other cell's owner is its parent, or itself for a root Cell). */
typedef struct lc_owner_slot {
    uint8_t used;
    uint8_t pad[7];
    lv_cell_id cell;
    lv_cell_id owner;
    lv_cell_id previous_owner;
    uint64_t owner_gen;
    lv_op_id last_op;
    lv_mono_time since;
} lc_owner_slot;

/* Independent stop facts per Cell (stop dispatch is not work stopped). */
typedef struct lc_stop_slot {
    uint8_t used;
    uint8_t pad[7];
    lv_cell_id cell;
    uint32_t cancel_requested;
    uint32_t completion_withdrawn;
    lv_op_id last_op;
    lv_reason last_reason;
    lv_mono_time requested_at;
} lc_stop_slot;

/* One END record. items is the public item array; receiver_evidence holds the
 * receiver confirmation evidence captured at declaration (not part of the
 * public record) so terminal TRANSFERRED results can be checked against it. */
typedef struct lc_end_slot {
    uint8_t used;
    uint8_t pad[7];
    uint64_t end_id;
    lv_cell_id cell;
    uint32_t state;
    uint32_t item_count;
    uint32_t terminal_items;
    uint32_t pending_items;
    uint32_t refused_items;
    uint32_t residual_items;
    uint64_t cleanup_ref;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    lv_mono_time declared_at;
    lv_mono_time updated_at;
    lv_mono_time terminal_at;
    lv_end_item_record items[LVMPS_END_MAX_ITEMS];
    lv_evidence receiver_evidence[LVMPS_END_MAX_ITEMS];
    char pool_keys[LVMPS_END_MAX_ITEMS][LC_POOL_KEY_BUF];
} lc_end_slot;

typedef struct lv_lifecycle_service {
    lv_lifecycle_ops ops; /* first member: ops.ctx == state */
    pthread_mutex_t lock;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_fault_log *faults;
    lv_lifecycle_probe_fn probe;
    void *probe_ctx;
    lv_lifecycle_observe_fn observe;
    void *observe_ctx;
    uint32_t configured;
    uint32_t max_tasks;
    uint32_t max_transfers;
    uint32_t max_ends;
    lc_task_slot *tasks;
    lc_owner_slot *owners;
    lc_end_slot *ends;
    lc_stop_slot *stop_slots;
    uint32_t stop_count;
    uint32_t stop_cap;
    uint64_t next_end_id;
    uint64_t task_creates;
    uint64_t plan_revisions;
    uint64_t stop_requests;
    uint64_t drains_completed;
    uint64_t drain_incomplete;
    uint64_t destroys;
    uint64_t fails;
    uint64_t transfers_done;
    uint64_t transfer_rejects;
    uint64_t end_declares;
    uint64_t end_finishes;
    uint64_t end_terminals;
    uint64_t end_conflicts;
    uint64_t phase_rejects;
    uint64_t owner_rejects;
    uint64_t capacity_rejects;
} lv_lifecycle_service;

/* ------------------------------------------------------------- diagnostics */

lv_err lc_diag_fail(lv_diag *diag, lv_err err, lv_reason reason,
                    const char *detail, uint32_t line);
void lc_diag_ok(lv_diag *diag);

/* --------------------------------------------------------------- validation */

int lc_evidence_valid(const lv_evidence *e);
int lc_evidence_present(const lv_evidence *e);
int lc_reason_valid(lv_reason reason);
int lc_mono_valid(lv_mono_time t);
int lc_strobj_ok(const char *s, size_t cap);

/* ------------------------------------------------------- shared primitives */

lv_err lc_now(lv_mono_time *out);

/* Fetch a Cell from CellCore. Unknown cell -> E_STALE_HANDLE /
 * HANDLE_STALE / lifecycle.unknown; other CellCore errors -> E_INTERNAL /
 * INTERNAL / lifecycle.args. Called with the service lock held. */
lv_err lc_cell_lookup_locked(lv_lifecycle_service *st, const lv_cell_id *cell,
                             lv_cell_info *out, lv_diag *diag, uint32_t line);

/* Resolve lifecycle ownership for a Cell. rec is NULL when no override record
 * exists (owner = parent, or the cell itself for a root). Called with lock. */
lc_owner_slot *lc_owner_find_locked(lv_lifecycle_service *st,
                                    const lv_cell_id *cell);
void lc_owner_resolve_locked(lv_lifecycle_service *st, const lv_cell_id *cell,
                             const lv_cell_info *ci, lv_cell_id *out_owner,
                             lc_owner_slot **out_rec);

/* Count direct children of parent (all / non-DESTROYED). Called with lock. */
lv_err lc_children_active_locked(lv_lifecycle_service *st,
                                 const lv_cell_id *parent,
                                 uint32_t *out_active, uint32_t *out_total);

/* Collect direct child ids into a malloc'd array owned by the caller. Called
 * with the lock held; returns LV_E_ARENA_FULL on allocation failure. */
lv_err lc_children_collect_locked(lv_lifecycle_service *st,
                                  const lv_cell_id *parent,
                                  lv_cell_id **out_ids, uint32_t *out_count);

/* Sum of END items without terminal evidence for a Cell across all of its END
 * records (PENDING + REFUSED + RESIDUAL). Called with lock. */
uint64_t lc_pending_end_items_locked(lv_lifecycle_service *st,
                                     const lv_cell_id *cell);

/* Find a non-used / matching record helpers. Called with lock. */
lc_task_slot *lc_task_find_locked(lv_lifecycle_service *st,
                                  const lv_cell_id *cell);
lc_owner_slot *lc_owner_alloc_locked(lv_lifecycle_service *st);
lc_stop_slot *lc_stop_find_locked(lv_lifecycle_service *st,
                                  const lv_cell_id *cell);
lv_err lc_stop_get_or_add_locked(lv_lifecycle_service *st,
                                 const lv_cell_id *cell,
                                 lc_stop_slot **out);
lc_end_slot *lc_end_find_locked(lv_lifecycle_service *st, uint64_t end_id);

/* Fill an event. Called with lock held; fetches CellCore info + owner. */
void lc_fill_event_locked(lv_lifecycle_service *st, lv_lifecycle_event *ev,
                          const lv_cell_id *cell, uint32_t kind,
                          uint32_t flags, lv_reason reason, lv_op_id op,
                          const lv_evidence *evidence, uint64_t in_flight,
                          uint64_t pending_writes, uint64_t background);

/* Invoke the observer for a batch of events. Must be called WITHOUT the lock
 * and after the operation has completed. */
void lc_dispatch_events(lv_lifecycle_service *st,
                        const lv_lifecycle_event *evs, uint32_t count);

/* Call the optional probe callback. Must be called WITHOUT the service lock.
 * Missing probe -> E_NOT_READY / NOT_READY / lifecycle.probe; a probe error is
 * returned with detail lifecycle.probe (status preserved). */
lv_err lc_probe_call(lv_lifecycle_service *st, const lv_cell_id *cell,
                     lv_lifecycle_pending *out, lv_diag *diag, uint32_t line);

/* Invoke the optional probe for a best-effort informational snapshot (stop
 * report / get_info). Returns 0 and a zeroed pending struct when no probe is
 * configured or it fails; never turns the enclosing operation into an error. */
int lc_probe_best_effort(lv_lifecycle_service *st, const lv_cell_id *cell,
                         lv_lifecycle_pending *out);

/* ------------------------------------------------------------- op functions */

lv_err lc_op_configure(void *ctx, const lv_lifecycle_config *cfg,
                       lv_diag *diag);
lv_err lc_op_get_info(void *ctx, lv_cell_id cell, lv_lifecycle_info *out,
                      lv_diag *diag);
lv_err lc_op_get_owner(void *ctx, lv_cell_id cell, lv_owner_record *out,
                       lv_diag *diag);
lv_err lc_op_stats(void *ctx, lv_lifecycle_stats *out, lv_diag *diag);

lv_err lc_op_create_task(void *ctx, const lv_task_spec *spec,
                         lv_cell_id *out_task, lv_task_info *out,
                         lv_diag *diag);
lv_err lc_op_get_task(void *ctx, lv_cell_id task, lv_task_info *out,
                      lv_diag *diag);
lv_err lc_op_revise_plan(void *ctx, lv_cell_id task,
                         const lv_task_revision *revision, lv_task_info *out,
                         lv_diag *diag);
lv_err lc_op_activate(void *ctx, const lv_lifecycle_activate *request,
                      lv_lifecycle_info *out, lv_diag *diag);

lv_err lc_op_request_stop(void *ctx, const lv_stop_request *request,
                          lv_stop_report *out, lv_diag *diag);
lv_err lc_op_drain(void *ctx, const lv_drain_request *request,
                   lv_drain_state *out, lv_diag *diag);
lv_err lc_op_destroy(void *ctx, const lv_destroy_request *request,
                     lv_lifecycle_info *out, lv_diag *diag);
lv_err lc_op_fail(void *ctx, const lv_fail_request *request,
                  lv_lifecycle_info *out, lv_diag *diag);
lv_err lc_op_transfer(void *ctx, const lv_transfer_request *request,
                      lv_owner_record *out, lv_diag *diag);

lv_err lc_op_end_begin(void *ctx, const lv_end_spec *spec,
                       lv_end_record *out, lv_diag *diag);
lv_err lc_op_end_finish(void *ctx, const lv_end_finish_request *request,
                        lv_end_record *out, lv_diag *diag);
lv_err lc_op_get_end(void *ctx, uint64_t end_id, lv_end_record *out,
                     lv_diag *diag);

#endif /* LVMPS_INTERNAL_LIFECYCLE_STATE_H */

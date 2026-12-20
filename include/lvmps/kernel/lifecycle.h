/* lv-MPS v1.11 public contract: lifecycle orchestration, task sub-Cells,
 * stop/drain/transfer/END and failure handling (kplug.lifecycle).
 *
 * Layer: kernel (kernel plugin kplug.lifecycle; kernel lifecycle material).
 * Maturity: M3 new contract (M3.1, pending lead freeze).
 *
 * State guards live in the mechanism kernel CellCore (kernel/cell.h); this
 * service orchestrates the legal transitions of the single eight-state
 * lifecycle shared by every role (business, task, protocol instance/system,
 * meta-protocol, kernel plugin, authorization/checker/disposal role). It never
 * invents a second state machine and never bypasses CellCore guards.
 *
 * Lifecycle ownership: the creator/parent Cell owns the child's lifecycle
 * until an explicit transfer confirmed by both current owner and receiver.
 * Ownership is separate from service rights, authorization, and control/domain
 * governance. Five ownership dimensions are separable (resource, effect,
 * lifecycle, definition, domain); lifecycle ownership does not imply the
 * others. A transfer keeps identity/generation/image; new generations or new
 * images are new Cells and old authorization does not automatically continue
 * (issuers re-authorize; M4). Delegated parent authorization does not carry
 * across a transfer. Service-right handover never transfers lifecycle
 * ownership, and a lifecycle transfer never transfers slot service rights.
 *
 * Task sub-Cells (D13 6.3, MPS-01/28): a task is a dynamic child Cell with
 * independent identity/generation, independent authorization ceiling,
 * independent effect domain, independent stop/retire and responsibility
 * boundary. Inlining storage/scheduling is allowed; removing those boundaries
 * is not. TaskPlan fields cover input/output domain, capabilities (compiled
 * allow view ref), quotas/limits, required/optional services, allowed effects,
 * disposal descriptors, deadlines, output contract, goal/completion criteria,
 * children and plan version. Plan expansion creates a new plan version and is
 * itself a governed effect; it never removes existing safety fields.
 *
 * Stop / drain / destroy (D13 9.3/9.4):
 *   request_stop closes new admission for the Cell (READY/RUNNING->DRAINING),
 *   requests cancellation, may withdraw completion publication, and optionally
 *   propagates stop to owned children. "Stop dispatch", "cancel requested",
 *   "work actually stopped" and "completion withdrawn" are four independent
 *   facts: request_stop never reports work stopped.
 *   drain reports authoritative counts and transitions DRAINING->DRAINED only
 *   when in-flight, delayed writes and background work are all zero at one
 *   synchronous boundary. Counts are: CellCore in-flight (gate tickets;
 *   engine uses max(probe.in_flight, CellCore in_flight)), probe pending
 *   writes/background, Child counts, END pending items and external refs.
 *   No timeout, quiet period or cancelled caller proves drain.
 *   destroy transitions DRAINED->DESTROYED (or FAILED->DESTROYED with takeover
 *   or settled-responsibility evidence) only when CellCore permits it (zero
 *   in-flight, no non-terminal children) and probe reports zero pending
 *   writes/background/end items/refs; DESTROYED is absorbing, never revived.
 *   fail moves a non-terminal Cell to FAILED: ordinary entries freeze, pending
 *   responsibility is preserved until settled or taken over.
 *
 * Lifecycle transfer (D13 6.6/9.5): same-generation only; requires current
 * owner == from_owner, live receiver, both confirmation ops/evidence, and
 * either settled pending obligations or explicit transfer of pending
 * obligations/children/effects/end items with evidence. Each dimension has
 * one owner at a time (never dual owner). Independent authorization continues
 * under its original issuer for the same generation (M4 checks); delegated
 * parent authorization does not continue. New generation/image is NOT a
 * same-generation transfer: a new Cell is created and the issuer re-authorizes;
 * lifecycle emits TASK_CREATED/REAUTH_REQUIRED for new Cells.
 *
 * END (D13 8.2): for every holding relation choose exactly one of release,
 * transfer to a confirmed receiver, or return to a pool. Conflicting or
 * duplicate declarations are rejected before any effect. end_begin closes new
 * admission, freezes the list and records the END intent (assigning each item
 * its unique operation id); it is NOT termination and executes no resource
 * action. end_finish requires the Cell DRAINED, accepts per-item terminal
 * evidence, and publishes TERMINAL only when every item has terminal evidence.
 * REFUSED/RESIDUAL/PENDING items keep responsibility; a transfer without
 * receiver confirmation stays pending (responsibility is never dropped first).
 * Repeated return of the same item is idempotent; a different op/result for an
 * already terminal item is a conflict. Pool return records pool_key/pool_gen;
 * a pooled resource with the same number is not treated as the old resource.
 * END terminal is not memory release: destroy remains a separate event. The
 * Cell cannot be destroyed while END items are pending.
 *
 * Observer: observe (optional, outside locks) receives lifecycle events for
 * authorization/mode integration (M4), recovery (M6b) and independent
 * observation. Observation never changes a verdict or state; a slow observer
 * is a deployment responsibility.
 *
 * ABI: LVMPS_LIFECYCLE_API_VERSION=1; struct_size must equal the current size
 * (except lv_task_spec, which also accepts LVMPS_TASK_SPEC_V1_SIZE for callers
 * built before the trailing roles field was appended); reserved fields must be
 * 0. configure() must succeed first. Error mapping:
 *   bad args/struct_size/flags/reserved/zero ids/
 *     unknown role bits                            -> E_INTERNAL (lifecycle.args)
 *   unknown Cell                                   -> E_STALE_HANDLE (lifecycle.unknown)
 *   parent/state/phase violation (parent not
 *     READY/RUNNING, task not a task Cell, stop on
 *     DESTROYED, END finish not DRAINED, etc.)     -> E_NOT_READY / E_DRAINING
 *                                                      (lifecycle.phase)
 *   parent/child scope mismatch or mode escalation -> E_OUT_OF_SCOPE
 *                                                      (lifecycle.scope)
 *   probe absent or probe failure                  -> E_NOT_READY (lifecycle.probe)
 *                                                      or probe status
 *   drain not complete                             -> LV_OK with state DRAINING,
 *                                                      reasons and counts
 *   owner mismatch / receiver not live / missing
 *     confirmation / pending not settled or
 *     explicitly transferred                       -> E_OUT_OF_SCOPE,
 *                                                      E_STALE_HANDLE or
 *                                                      E_DRAINING (lifecycle.owner /
 *                                                      lifecycle.transfer)
 *   END declaration conflict (duplicate item/op,
 *     multiple actions, transfer without confirmed
 *     receiver, pool without key, result mismatch) -> E_TYPE_MISMATCH or
 *                                                      E_OUT_OF_SCOPE (lifecycle.end)
 *   plan revision invalid (version not greater,
 *     removal attempt, unknown service/effect)     -> E_TYPE_MISMATCH
 *                                                      (lifecycle.plan)
 *   failed Cell missing takeover/settled evidence
 *     or pending responsibility                    -> E_DRAINING (lifecycle.drain /
 *                                                      lifecycle.end)
 *   capacity exhausted                             -> E_POOL_FULL (lifecycle.capacity)
 *   CellCore transition errors are propagated unchanged (E_NOT_READY,
 *     E_DRAINING, E_DESTROYED, E_STALE_HANDLE).
 */
#ifndef LVMPS_KERNEL_LIFECYCLE_H
#define LVMPS_KERNEL_LIFECYCLE_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_LIFECYCLE_API_VERSION 1u
#define LVMPS_LIFECYCLE_OPS_SYMBOL "lvmps_lifecycle_ops_v1"

#define LVMPS_LIFECYCLE_MAX_TASKS 128u
#define LVMPS_LIFECYCLE_MAX_TRANSFERS 64u
#define LVMPS_LIFECYCLE_MAX_ENDS 64u
#define LVMPS_TASK_SERVICE_KEY_MAX 96u
#define LVMPS_TASK_TEXT_MAX 512u
#define LVMPS_TASK_MAX_SERVICES 16u
#define LVMPS_TASK_MAX_DISPOSALS 8u
#define LVMPS_TASK_MAX_CHILDREN 16u
#define LVMPS_END_MAX_ITEMS 32u

#define LVMPS_DETAIL_LIFECYCLE_ARGS "lifecycle.args"
#define LVMPS_DETAIL_LIFECYCLE_UNKNOWN "lifecycle.unknown"
#define LVMPS_DETAIL_LIFECYCLE_PHASE "lifecycle.phase"
#define LVMPS_DETAIL_LIFECYCLE_SCOPE "lifecycle.scope"
#define LVMPS_DETAIL_LIFECYCLE_PROBE "lifecycle.probe"
#define LVMPS_DETAIL_LIFECYCLE_DRAIN "lifecycle.drain"
#define LVMPS_DETAIL_LIFECYCLE_OWNER "lifecycle.owner"
#define LVMPS_DETAIL_LIFECYCLE_TRANSFER "lifecycle.transfer"
#define LVMPS_DETAIL_LIFECYCLE_END "lifecycle.end"
#define LVMPS_DETAIL_LIFECYCLE_PLAN "lifecycle.plan"
#define LVMPS_DETAIL_LIFECYCLE_STOP "lifecycle.stop"
#define LVMPS_DETAIL_LIFECYCLE_CAPACITY "lifecycle.capacity"

/* ---------------------------------------------------------------- events */

typedef enum lv_lifecycle_event_kind {
    LV_LIFECYCLE_EVENT_NONE = 0,
    LV_LIFECYCLE_EVENT_TASK_CREATED = 1,
    LV_LIFECYCLE_EVENT_PLAN_REVISED = 2,
    LV_LIFECYCLE_EVENT_STOP_REQUESTED = 3,
    LV_LIFECYCLE_EVENT_ADMISSION_CLOSED = 4,
    LV_LIFECYCLE_EVENT_DRAINED = 5,
    LV_LIFECYCLE_EVENT_OWNER_TRANSFER_PENDING = 6,
    LV_LIFECYCLE_EVENT_OWNER_TRANSFERRED = 7,
    LV_LIFECYCLE_EVENT_REAUTH_REQUIRED = 8,
    LV_LIFECYCLE_EVENT_END_ISSUED = 9,
    LV_LIFECYCLE_EVENT_END_TERMINAL = 10,
    LV_LIFECYCLE_EVENT_FAILED = 11,
    LV_LIFECYCLE_EVENT_DESTROYED = 12,
    LV_LIFECYCLE_EVENT_ACTIVATED = 13
} lv_lifecycle_event_kind;

enum {
    LV_LIFECYCLE_EVENT_FLAG_NONE = 0,
    LV_LIFECYCLE_EVENT_FLAG_SAME_GENERATION = 1u << 0,
    LV_LIFECYCLE_EVENT_FLAG_NEW_GENERATION = 1u << 1,
    LV_LIFECYCLE_EVENT_FLAG_NEW_IMAGE = 1u << 2,
    LV_LIFECYCLE_EVENT_FLAG_PARENT_STOP = 1u << 3,
    LV_LIFECYCLE_EVENT_FLAG_CHILD = 1u << 4,
    LV_LIFECYCLE_EVENT_FLAG_TERMINAL = 1u << 5,
    LV_LIFECYCLE_EVENT_FLAG_RESERVED_MASK = ~0x3Fu
};

/* Event delivered to the optional observer. All fields are copied/borrowed
 * for the call only. old_owner/new_owner are meaningful for transfer events;
 * new_owner is the lifecycle owner after the event. */
typedef struct lv_lifecycle_event {
    uint32_t struct_size;
    uint32_t kind;   /* lv_lifecycle_event_kind */
    uint32_t flags;  /* LV_LIFECYCLE_EVENT_FLAG_* */
    uint32_t reason; /* lv_reason */
    lv_cell_id cell;
    lv_cell_id parent;
    lv_cell_id old_owner;
    lv_cell_id new_owner;
    lv_cell_id lifecycle_owner;
    lv_op_id op;
    uint64_t generation;
    uint64_t new_generation;
    uint64_t image_ref;
    uint64_t control_gen;
    uint64_t in_flight;
    uint64_t pending_writes;
    uint64_t background;
    lv_evidence evidence;
    lv_mono_time occurred_at;
} lv_lifecycle_event;

typedef void (*lv_lifecycle_observe_fn)(void *ctx,
                                        const lv_lifecycle_event *event);

/* Pending-work/ref probe. in_flight is the total in-flight observed for the
 * Cell (may be 0 when only CellCore tickets exist; the engine uses
 * max(probe.in_flight, CellCore in_flight) and never under-reports CellCore).
 * pending_writes = delayed writes not yet settled; background = background
 * work not yet finished; pending_end_items = END items without terminal
 * evidence; refs = external references pinning the Cell/context. */
typedef struct lv_lifecycle_pending {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t in_flight;
    uint64_t pending_writes;
    uint64_t background;
    uint64_t pending_end_items;
    uint64_t refs;
    lv_evidence evidence;
} lv_lifecycle_pending;

typedef lv_err (*lv_lifecycle_probe_fn)(void *ctx, const lv_cell_id *cell,
                                        lv_lifecycle_pending *out);

/* ---------------------------------------------------------------- task */

typedef enum lv_task_expiry_action {
    LV_TASK_EXPIRY_NONE = 0,
    LV_TASK_EXPIRY_CANCEL = 1,
    LV_TASK_EXPIRY_FAIL = 2,
    LV_TASK_EXPIRY_ISOLATE = 3
} lv_task_expiry_action;

/* Allowed-effect bitmask: bit (1u << effect_kind) set for allowed effects. */
enum {
    LV_TASK_EFFECT_NONE = 0,
    LV_TASK_EFFECT_STATE = 1u << 1,
    LV_TASK_EFFECT_EXTERNAL = 1u << 2,
    LV_TASK_EFFECT_ALL = LV_TASK_EFFECT_STATE | LV_TASK_EFFECT_EXTERNAL,
    LV_TASK_EFFECT_RESERVED_MASK = ~0x06u
};

enum {
    LV_TASK_FLAG_NONE = 0,
    LV_TASK_FLAG_DYNAMIC_EXPANSION = 1u << 0, /* plan may be revised */
    LV_TASK_FLAG_SOLIDIFIED_TEMPLATE = 1u << 1, /* instantiated from a fixed template */
    LV_TASK_FLAG_RESERVED_MASK = ~0x03u
};

/* Task creation request. parent must be READY/RUNNING (CellCore); the child is
 * a restricted Cell inheriting the parent's image reference, with its own
 * quota source and effect domain. subject/goal/output_contract are non-empty.
 * view_id/view_version identify the compiled allow view (M1 constraint); 0
 * means the caller installs it before work. task_set_id is the authorization/
 * task-set reference (non-zero); creating a task never inherits the parent's
 * authorization.
 *
 * roles (appended, M10 WP-11): role bits requested for the task Cell, drawn
 * from the valid LVMPS_ROLE_* subset (bits outside LVMPS_ROLE_MASK are
 * rejected before any Cell or task slot is created). Zero means the default:
 * the task Cell carries LVMPS_ROLE_TASK only. Non-zero roles are additive and
 * the result always includes LVMPS_ROLE_TASK (an explicit request cannot drop
 * it), so a task may also be a protocol instance, protocol system, etc. and
 * satisfy those roles' structural preconditions (for example
 * protocol_system.create_instance requires the PROTOCOL_INSTANCE bit).
 *
 * Roles are structural/observational bits only: they never grant permission,
 * authorization, quota or lifecycle authority, and they do not replace the
 * gate, mode checks, parent ownership, independent task authorization or the
 * independent effect/stop boundaries (D13 17.1/17.4, MPS-28). Every governed
 * operation still passes the gate with its own binding. Roles are fixed at
 * Cell creation; a role change is a new Cell identity, never an in-place
 * mutation of this Cell. Callers built against the pre-roles header set
 * struct_size = LVMPS_TASK_SPEC_V1_SIZE; the implementation accepts it and
 * treats roles as 0 (default LVMPS_ROLE_TASK) without reading the field. */
typedef struct lv_task_spec {
    uint32_t struct_size;
    uint32_t flags; /* LV_TASK_FLAG_* */
    lv_cell_id parent;
    uint64_t plan_version; /* non-zero initial plan version */
    uint64_t task_set_id;  /* non-zero */
    uint64_t view_id;
    uint64_t view_version;
    uint64_t quota_source; /* non-zero */
    uint64_t quota_units;
    uint32_t max_inflight; /* >= 1 */
    uint32_t mode;         /* must not exceed parent mode; restricted default */
    uint32_t allowed_effects; /* LV_TASK_EFFECT_* mask */
    uint32_t required_service_count;
    const char *const *required_services;
    uint32_t optional_service_count;
    const char *const *optional_services;
    uint32_t disposal_spec_count;
    const char *const *disposal_specs;
    uint32_t on_expiry; /* lv_task_expiry_action */
    uint32_t reserved;
    lv_mono_time deadline;
    lv_mono_time response_deadline;
    const char *subject;
    const char *output_contract;
    const char *goal;
    const char *completion_criteria;
    lv_evidence completion_evidence;
    uint32_t roles; /* LVMPS_ROLE_* subset; 0 = default LVMPS_ROLE_TASK */
} lv_task_spec;

/* Pre-roles lv_task_spec size (the layout before the trailing roles field was
 * appended). It equals offsetof(lv_task_spec, roles) on this ABI; the
 * implementation accepts this legacy size and the exact current
 * sizeof(lv_task_spec). */
#define LVMPS_TASK_SPEC_V1_SIZE ((uint32_t)offsetof(lv_task_spec, roles))

typedef struct lv_task_info {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id cell;
    lv_cell_id parent;
    lv_cell_id lifecycle_owner;
    uint32_t state; /* lv_cell_state */
    uint32_t roles;
    uint64_t plan_version;
    uint64_t plan_revisions;
    uint64_t task_set_id;
    uint64_t view_id;
    uint64_t view_version;
    uint64_t quota_source;
    uint64_t quota_units;
    uint64_t max_inflight;
    uint64_t in_flight;
    uint64_t reserved_units;
    uint32_t mode;
    uint32_t allowed_effects;
    uint32_t on_expiry;
    uint32_t required_service_count;
    uint32_t optional_service_count;
    uint32_t disposal_spec_count;
    const char *const *required_services;
    const char *const *optional_services;
    const char *const *disposal_specs;
    const char *subject;
    const char *output_contract;
    const char *goal;
    const char *completion_criteria;
    lv_evidence completion_evidence;
    lv_mono_time deadline;
    lv_mono_time response_deadline;
    lv_mono_time created_at;
    lv_mono_time updated_at;
    uint64_t child_count;
    uint64_t reserved;
} lv_task_info;

/* Plan revision: additive only (new plan version greater than current). The
 * revision is a governed effect; adding services/effects/quota/children is
 * recorded and still checked by authorization/constraints at run time. It
 * cannot remove safety fields or lower limits. */
typedef struct lv_task_revision {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t new_plan_version;
    uint32_t add_service_count;
    const char *const *add_required_services;
    uint32_t add_effect_mask; /* LV_TASK_EFFECT_* bits to add */
    uint32_t add_child_count;
    const lv_cell_id *add_children;
    uint64_t add_quota_units;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
} lv_task_revision;

/* ----------------------------------------------------------- stop / drain */

enum {
    LV_STOP_FLAG_NONE = 0,
    LV_STOP_FLAG_CANCEL = 1u << 0,              /* request cooperative cancel */
    LV_STOP_FLAG_WITHDRAW_COMPLETION = 1u << 1, /* close result-publication right */
    LV_STOP_FLAG_PROPAGATE_CHILDREN = 1u << 2,  /* request stop for owned children */
    LV_STOP_FLAG_RESERVED_MASK = ~0x07u
};

typedef struct lv_stop_request {
    uint32_t struct_size;
    uint32_t flags; /* LV_STOP_FLAG_* */
    lv_cell_id cell;
    lv_op_id op;
    lv_cell_id actor;
    lv_reason reason;
    uint32_t reserved;
    lv_evidence evidence;
} lv_stop_request;

typedef struct lv_stop_report {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id cell;
    uint32_t state; /* lv_cell_state after the request */
    uint32_t reserved;
    uint32_t admission_closed;
    uint32_t cancel_requested;
    uint32_t completion_withdrawn;
    uint32_t work_stopped; /* always 0 here; drain reports it */
    uint64_t in_flight;
    uint64_t pending_writes;
    uint64_t background;
    uint64_t children_stopping;
    lv_op_id op;
    lv_mono_time requested_at;
} lv_stop_report;

enum {
    LV_DRAIN_REASON_NONE = 0,
    LV_DRAIN_REASON_IN_FLIGHT = 1u << 0,
    LV_DRAIN_REASON_PENDING_WRITES = 1u << 1,
    LV_DRAIN_REASON_BACKGROUND = 1u << 2,
    LV_DRAIN_REASON_CHILDREN = 1u << 3,
    LV_DRAIN_REASON_END_ITEMS = 1u << 4,
    LV_DRAIN_REASON_REFS = 1u << 5,
    LV_DRAIN_REASON_PROBE = 1u << 6,
    LV_DRAIN_REASON_STATE = 1u << 7
};

typedef struct lv_drain_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id cell;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
} lv_drain_request;

typedef struct lv_drain_state {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id cell;
    uint32_t state;   /* lv_cell_state: DRAINING or DRAINED */
    uint32_t reasons; /* LV_DRAIN_REASON_* */
    uint64_t in_flight;
    uint64_t pending_writes;
    uint64_t background;
    uint64_t active_children;
    uint64_t pending_end_items;
    uint64_t refs;
    uint32_t ready_to_destroy;
    uint32_t reserved;
    lv_mono_time sampled_at;
    lv_evidence evidence;
} lv_drain_state;

typedef struct lv_destroy_request {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id cell;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence; /* settled/takeover evidence required from FAILED */
} lv_destroy_request;

typedef struct lv_fail_request {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id cell;
    lv_op_id op;
    lv_cell_id actor;
    lv_reason reason;
    uint32_t reserved;
    lv_evidence evidence;
} lv_fail_request;

/* -------------------------------------------------------------- transfer */

enum {
    LV_TRANSFER_FLAG_NONE = 0,
    LV_TRANSFER_PENDING_OBLIGATIONS = 1u << 0, /* transfer unsettled obligations */
    LV_TRANSFER_CHILDREN = 1u << 1,            /* transfer owned child tasks */
    LV_TRANSFER_EFFECTS = 1u << 2,             /* transfer effect responsibilities */
    LV_TRANSFER_END_ITEMS = 1u << 3,           /* transfer pending END responsibilities */
    LV_TRANSFER_RESERVED_MASK = ~0x0Fu
};

/* Same-generation lifecycle-ownership transfer. Both confirmations are
 * required; from_owner must equal the current lifecycle owner; to_owner must
 * be a live Cell different from from_owner. If pending work/children/END
 * items exist, the corresponding transfer flags and evidence must be present,
 * else the transfer is refused (nothing is dropped). Identity, generation and
 * image are preserved. Independent authorization continues under the original
 * issuer (M4); delegated parent authorization does not continue. */
typedef struct lv_transfer_request {
    uint32_t struct_size;
    uint32_t flags; /* LV_TRANSFER_* */
    lv_cell_id cell;
    lv_cell_id from_owner;
    lv_cell_id to_owner;
    lv_op_id from_confirm_op;
    lv_op_id to_confirm_op;
    lv_evidence from_confirm_evidence;
    lv_evidence to_confirm_evidence;
    lv_op_id op;
    lv_cell_id actor;
    lv_reason reason;
    uint32_t reserved;
    lv_evidence evidence;
} lv_transfer_request;

typedef struct lv_owner_record {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id cell;
    lv_cell_id lifecycle_owner;
    lv_cell_id previous_owner;
    uint64_t owner_gen; /* increments on each transfer */
    uint64_t control_gen;
    lv_op_id last_op;
    lv_mono_time since;
} lv_owner_record;

/* ------------------------------------------------------------------- END */

enum {
    LV_END_ACTION_NONE = 0,
    LV_END_ACTION_RELEASE = 1,
    LV_END_ACTION_TRANSFER = 2,
    LV_END_ACTION_POOL = 3
};

enum {
    LV_END_ITEM_PENDING = 1,
    LV_END_ITEM_RELEASED = 2,
    LV_END_ITEM_TRANSFERRED = 3,
    LV_END_ITEM_POOLED = 4,
    LV_END_ITEM_REFUSED = 5,
    LV_END_ITEM_RESIDUAL = 6
};

typedef enum lv_end_state {
    LV_END_STATE_NONE = 0,
    LV_END_STATE_DECLARED = 1,  /* intent frozen; no item terminal yet */
    LV_END_STATE_FINALIZING = 2,/* some items terminal; others pending */
    LV_END_STATE_TERMINAL = 3,  /* every item has terminal evidence */
    LV_END_STATE_FAILED = 4     /* refused/residual item keeps responsibility */
} lv_end_state;

enum {
    LV_END_ITEM_FLAG_NONE = 0,
    LV_END_ITEM_FLAG_POOLABLE = 1u << 0, /* resource may be returned to a pool */
    LV_END_ITEM_FLAG_RESERVED_MASK = ~1u
};

/* One END declaration. Exactly one action is chosen per holding relation.
 * RELEASE needs no receiver; TRANSFER requires a live receiver, a valid
 * receiver_confirm_op and confirmation evidence; POOL requires pool_key and
 * records pool_gen (same-number pooled resources are not the old resource).
 * item_id and op are unique within the END; duplicates/conflicts are rejected
 * before any effect. */
typedef struct lv_end_item_decl {
    uint32_t struct_size;
    uint32_t flags; /* LV_END_ITEM_FLAG_* */
    uint64_t item_id; /* non-zero, unique within this END */
    uint32_t action;  /* lv_end_action */
    uint32_t reserved;
    lv_cell_id receiver;
    lv_op_id receiver_confirm_op;
    lv_evidence receiver_evidence;
    const char *pool_key;
    uint64_t pool_gen;
    lv_op_id op; /* unique item operation id, non-zero */
    uint32_t reserved2;
    uint32_t reserved3;
} lv_end_item_decl;

typedef struct lv_end_spec {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id cell;
    lv_op_id op;
    lv_cell_id actor;
    uint32_t item_count;
    uint32_t reserved;
    const lv_end_item_decl *items;
    lv_evidence evidence;
} lv_end_spec;

/* Terminal evidence for one item. state must be terminal (RELEASED,
 * TRANSFERRED, POOLED) or a residual outcome (REFUSED/RESIDUAL/PENDING);
 * action and op must match the declaration. A terminal transfer requires the
 * receiver confirmation recorded at declaration. */
typedef struct lv_end_item_result {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t item_id;
    uint32_t state;  /* LV_END_ITEM_* */
    uint32_t action; /* lv_end_action */
    lv_op_id op;
    lv_evidence evidence;
    lv_diag diag;
} lv_end_item_result;

typedef struct lv_end_finish_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t end_id;
    lv_op_id op;
    lv_cell_id actor;
    uint32_t result_count;
    uint32_t reserved;
    const lv_end_item_result *results;
    lv_evidence evidence;
} lv_end_finish_request;

typedef struct lv_end_item_record {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t item_id;
    uint32_t action;
    uint32_t state; /* LV_END_ITEM_* */
    lv_cell_id receiver;
    lv_op_id receiver_confirm_op;
    lv_op_id op;
    const char *pool_key;
    uint64_t pool_gen;
    lv_evidence terminal_evidence;
    lv_diag diag;
} lv_end_item_record;

typedef struct lv_end_record {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t end_id;
    lv_cell_id cell;
    uint32_t state; /* lv_end_state */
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
    const lv_end_item_record *items;
} lv_end_record;

typedef struct lv_lifecycle_info {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id cell;
    lv_cell_id parent;
    lv_cell_id lifecycle_owner;
    uint32_t state; /* lv_cell_state */
    uint32_t roles;
    uint32_t mode;
    uint32_t reserved;
    uint64_t generation;
    uint64_t control_gen;
    uint64_t image_ref;
    uint64_t in_flight;
    uint64_t max_inflight;
    uint64_t quota_units;
    uint64_t reserved_units;
    uint64_t child_count;
    uint64_t pending_writes;
    uint64_t background;
    uint64_t pending_end_items;
    uint64_t refs;
    uint32_t drain_reasons;
    uint32_t reserved2;
    uint64_t owner_gen;
    lv_mono_time sampled_at;
} lv_lifecycle_info;

typedef struct lv_lifecycle_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_fault_log *faults;
    lv_lifecycle_probe_fn probe; /* required for drain/destroy/end_finish */
    void *probe_ctx;
    lv_lifecycle_observe_fn observe; /* optional; never changes verdict */
    void *observe_ctx;
    uint32_t max_tasks;
    uint32_t max_transfers;
    uint32_t max_ends;
    uint32_t reserved;
} lv_lifecycle_config;

typedef struct lv_lifecycle_activate {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id cell;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
} lv_lifecycle_activate;

typedef struct lv_lifecycle_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t tasks;
    uint32_t active_tasks;
    uint32_t transfers;
    uint32_t active_ends;
    uint32_t terminal_ends;
    uint64_t task_creates;
    uint64_t plan_revisions;
    uint64_t stops;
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
} lv_lifecycle_stats;

/* Lifecycle ops. configure() must succeed first. get_task() is valid only for
 * task Cells (else E_OUT_OF_SCOPE); get_info()/get_owner() work for any Cell.
 * end_begin -> end_finish; end_finish may be called repeatedly with more item
 * verdicts and is idempotent for identical terminal item results. */
typedef struct lv_lifecycle_ops {
    uint32_t api_version; /* LVMPS_LIFECYCLE_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*configure)(void *ctx, const lv_lifecycle_config *cfg,
                        lv_diag *diag);
    lv_err (*create_task)(void *ctx, const lv_task_spec *spec,
                          lv_cell_id *out_task, lv_task_info *out,
                          lv_diag *diag);
    lv_err (*get_task)(void *ctx, lv_cell_id task, lv_task_info *out,
                       lv_diag *diag);
    lv_err (*revise_plan)(void *ctx, lv_cell_id task,
                          const lv_task_revision *revision,
                          lv_task_info *out, lv_diag *diag);
    lv_err (*activate)(void *ctx, const lv_lifecycle_activate *request,
                       lv_lifecycle_info *out, lv_diag *diag);
    lv_err (*get_info)(void *ctx, lv_cell_id cell, lv_lifecycle_info *out,
                       lv_diag *diag);
    lv_err (*get_owner)(void *ctx, lv_cell_id cell, lv_owner_record *out,
                        lv_diag *diag);
    lv_err (*request_stop)(void *ctx, const lv_stop_request *request,
                           lv_stop_report *out, lv_diag *diag);
    lv_err (*drain)(void *ctx, const lv_drain_request *request,
                    lv_drain_state *out, lv_diag *diag);
    lv_err (*destroy)(void *ctx, const lv_destroy_request *request,
                      lv_lifecycle_info *out, lv_diag *diag);
    lv_err (*fail)(void *ctx, const lv_fail_request *request,
                   lv_lifecycle_info *out, lv_diag *diag);
    lv_err (*transfer)(void *ctx, const lv_transfer_request *request,
                       lv_owner_record *out, lv_diag *diag);
    lv_err (*end_begin)(void *ctx, const lv_end_spec *spec,
                        lv_end_record *out, lv_diag *diag);
    lv_err (*end_finish)(void *ctx, const lv_end_finish_request *request,
                         lv_end_record *out, lv_diag *diag);
    lv_err (*get_end)(void *ctx, uint64_t end_id, lv_end_record *out,
                      lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_lifecycle_stats *out, lv_diag *diag);
} lv_lifecycle_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_LIFECYCLE_H */

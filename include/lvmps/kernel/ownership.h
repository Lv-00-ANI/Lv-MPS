/* lv-MPS v1.11 public contract: five-dimension ownership records, two-party
 * transfer, obligations and END (kernel plugin kplug.resource).
 *
 * Layer: kernel (kernel plugin kplug.resource; provider exports
 * LVMPS_OWNERSHIP_OPS_SYMBOL; consumed by kplug.lifecycle/retire guard, M5
 * contributions/revocation, M6a pending/unknown effects, M6b persistence and
 * the gate/assembly path). Maturity: M10 C5 new contract (pending lead
 * freeze). Not part of the user plugin ABI.
 *
 * D13 v1.11 8.1/8.2/9.5/19.2 and P-013 D2; MPS-34/35/46.
 *
 * Ownership is derived from the type declaration (lvmps/type.h
 * LV_OWNERSHIP_DIM_*): the type layer only judges admissibility; this service
 * executes the ownership relation. Five dimensions are separable and may have
 * different owners:
 *   LV_OWNERSHIP_DIM_RESOURCE   resource ownership (resource owner/pool)
 *   LV_OWNERSHIP_DIM_EFFECT     effect ownership (contributing execution
 *                               domain/task; unknown effects keep responsibility)
 *   LV_OWNERSHIP_DIM_LIFECYCLE  lifecycle ownership (creator/parent Cell)
 *   LV_OWNERSHIP_DIM_DEFINITION definition ownership (type/protocol authority)
 *   LV_OWNERSHIP_DIM_DOMAIN     domain/governance ownership (domain owner,
 *                               control generation)
 * The same object may have five independent records with different owners; a
 * right in one dimension never implies a right in another.
 *
 * Core invariants:
 *   - For every (object_id, object_generation, dimension) at most ONE owner
 *     exists among live records (state HELD or TRANSFER_PENDING); acquire on
 *     an owned key fails closed (no dual owner). Ownership records are
 *     linearized by the service; concurrent transfers from the same
 *     ownership_generation succeed for at most one (CAS), the rest fail named.
 *   - Every record carries an ownership_generation (>= 1) that advances on
 *     every effective owner change (confirm, END release/pool, derived child
 *     starts at 1) and a record_generation for observation. A write/authorize
 *     check requires the caller to be the CURRENT owner and to present the
 *     current ownership_generation; after a transfer is confirmed the old
 *     owner immediately fails with LV_E_OWNER_MISMATCH (stale generation or
 *     old owner identity) and cannot write again. Nothing about a pending
 *     transfer changes the owner: the current owner stays owner until the
 *     receiver confirms and all obligations are settled or explicitly handed
 *     over.
 *   - Transfer is two-party: transfer_begin (current owner) creates a PENDING
 *     transfer with expected_ownership_generation; transfer_confirm must be
 *     called by the designated receiver (actor identity equals to). One-sided
 *     confirmation never takes effect; a decline cancels the pending transfer
 *     and leaves the current owner unchanged. It never restores a revoked
 *     authorization or extends a lease; authorization is still checked by the
 *     gate/kernel authorization before these calls.
 *   - Obligations: open obligations of the holding relation are recorded
 *     (pending/unknown effects, outbox, in-flight ops, child tasks, other).
 *     A transfer confirm succeeds only if EVERY obligation on the key is
 *     either SETTLED (with evidence; unknown effects require resolution
 *     evidence, never a bare claim) or explicitly HANDED_OVER to the
 *     receiver. An UNKNOWN_EFFECT can never be dropped: it may be handed over
 *     (responsibility moves to the receiver and remains UNKNOWN) or settled
 *     with external evidence; it is never silently deleted or counted as
 *     zero effect. After confirm, handed-over obligations name the receiver
 *     as responsible and unknown_effects stays counted on the record.
 *   - END action (the holding relation ends) has exactly three choices:
 *     RELEASE (no recipient; ownership ends; requires all obligations settled),
 *     TRANSFER (designated receiver; becomes a two-party pending transfer and
 *     follows the confirm rules) or POOL (a registered pool owner takes over
 *     immediately; open/unknown obligations move to the pool and remain
 *     responsible, never dropped). Conflicting/unknown actions fail before
 *     any effect. END is not memory release and not external-effect retraction:
 *     ENDED means write right permanently revoked; pending/unknown external
 *     responsibility is retained (obligations stay listed under the object/
 *     final responsible owner).
 *   - Non-transferable dimensions (type declaration NON_TRANSFERABLE) reject
 *     transfer_begin/confirm and END TRANSFER/POOL (END RELEASE remains
 *     possible after obligations settle). COATTACHED dimensions cannot be
 *     acquired/derived away from the type default owner. Where a type
 *     declaration is consulted and the type system/matching declaration is
 *     unavailable, the service fails closed (E_NOT_READY).
 *   - Failures never partially mutate: a rejected call leaves records,
 *     transfers and obligations unchanged. Persistence (when configured): the
 *     intended record/transfer/obligation mutation is made durable at the
 *     required durability BEFORE success is reported; an unknown/failed
 *     durable write returns LV_E_NOT_READY (ownership.store) and the
 *     in-memory view is not reported as committed. Without a durable store
 *     only context-local ownership is supported and must be declared
 *     (required_durability == AT0); it is never presented as recoverable.
 *
 * Operations:
 *   open/close: create/destroy the service; configure once. open validates
 *     config (arena/cells/gate/faults/types required; clock required if
 *     deadlines/records are time-stamped; max_* >= 1).
 *   acquire: establish the initial owner of an unowned (object,generation,
 *     dimension). actor must be the owner being established (or an authorized
 *     kernel creator acting for it). Unknown type pin or type declaration
 *     that does not declare the dimension -> fail closed (E_OUT_OF_SCOPE /
 *     MISSING_COVERAGE, ownership.type). Already owned -> E_OWNER_MISMATCH
 *     (ownership.dual_owner).
 *   derive: create a child ownership from a held parent dimension
 *     (parent -> child object; child starts with ownership_generation 1 and
 *     the given child_owner). Requires parent owner/actor match and the
 *     type declaration to allow derivation/separation; COATTACHED forces the
 *     child owner to the parent default owner. Child already owned ->
 *     E_OWNER_MISMATCH (ownership.dual_owner).
 *   transfer_begin: current owner starts a transfer of the key to receiver;
 *     expected_ownership_generation must equal the current generation.
 *     Records the open obligation set at begin. Returns the pending transfer
 *     (state PENDING_RECEIVER).
 *   transfer_confirm: receiver (actor == transfer.to) accepts (accept=1) or
 *     declines (accept=0). For accept, every obligation open at begin (and
 *     any still open now) must have a resolution in resolutions[]: SETTLE
 *     with non-empty evidence, or HANDOVER (to this transfer's receiver).
 *     Missing/unresolved obligations -> E_DRAINING / NOT_READY
 *     (ownership.obligations) with the transfer left pending and the old
 *     owner still owner. On success: owner := receiver, ownership_generation
 *     := old + 1, handled obligations move to the receiver (SETTLED or
 *     HANDED_OVER), unknown_effects remain counted, transfer CONFIRMED, old
 *     owner's old generation is immediately invalid. accept=0 -> CANCELED,
 *     old owner unchanged. A confirm by anyone other than the receiver ->
 *     E_OWNER_MISMATCH (ownership.not_owner). A stale
 *     expected_ownership_generation -> E_CONSTRAINT_CHANGED /
 *     BINDING_STALE (ownership.stale).
 *   end: END action as above (RELEASE/TRANSFER/POOL; other values ->
 *     E_INTERNAL ownership.args). END RELEASE requires zero open obligations
 *     (otherwise E_DRAINING, ownership.obligations); END TRANSFER returns a
 *     pending transfer exactly as transfer_begin (and also requires the type
 *     to allow transfer); END POOL requires pool_owner to be an active
 *     logical owner of kind POOL and atomically becomes the sole owner
 *     (ownership_generation + 1) with open obligations handed to the pool.
 *   check_write: authorize a write/use against the key by actor identity and
 *     presented ownership_generation. Success only for the current owner with
 *     state HELD (TRANSFER_PENDING keeps the current owner as owner; ENDED
 *     never passes). Not owner -> E_OWNER_MISMATCH (ownership.not_owner);
 *     generation differs -> E_CONSTRAINT_CHANGED / BINDING_STALE
 *     (ownership.stale); unknown key -> E_STALE_HANDLE (ownership.unknown).
 *     This check is a mechanism guard only; the gate/type/authorization still
 *     apply and this API is not a grant or capability.
 *   obligation_add: register an obligation against the key's current owner.
 *     actor must be the current owner or a kernel effect/outbox integration
 *     acting for it (actor identity and op are recorded). id out is assigned
 *     by the service (non-zero, monotonic, never reused); kind must be a
 *     known obligation kind. Unknown effect obligations must be added before
 *     any transfer/END that would otherwise drop them. Capacity ->
 *     E_POOL_FULL (ownership.capacity).
 *   obligation_resolve: SETTLE requires non-empty evidence (a bare claim is
 *     rejected: E_INTERNAL/ownership.args for missing evidence; for
 *     UNKNOWN_EFFECT missing resolution evidence -> E_NOT_READY /
 *     ownership.unknown_effect, state stays OPEN); HANDOVER requires a new
 *     responsible owner (a valid cell or logical owner; zero -> E_INTERNAL)
 *     and acceptance/ownership evidence; it moves the responsible owner but
 *     keeps the state HANDED_OVER and (for UNKNOWN_EFFECT) keeps the effect
 *     unknown and counted. An already SETTLED obligation is immutable
 *     (E_NOT_READY ownership.obligations); a HANDED_OVER one can be handed
 *     over again only to a newer owner with CAS on obligation generation.
 *   get/list/get_transfer/list_transfers/list_obligations: read-only
 *     observations. list_* fill cap entries and return LV_E_ARENA_FULL with
 *     *out_count = total when cap is too small (no partial success). Unknown
 *     key/transfer/obligation -> E_STALE_HANDLE (ownership.unknown).
 *   stats: counters.
 *
 * Closed lv_err/lv_reason sets are not extended. Detail tokens below are
 * stable strings in diag.detail of this header only; no existing detail token
 * is changed.
 *
 * Error mapping summary:
 *   bad args/struct_size/flags/reserved/enum/zero ids -> E_INTERNAL (ownership.args)
 *   type/declaration unavailable or mismatch           -> E_NOT_READY or
 *                                                         E_OUT_OF_SCOPE/
 *                                                         MISSING_COVERAGE
 *                                                         (ownership.type)
 *   unknown object/key/transfer/obligation             -> E_STALE_HANDLE (ownership.unknown)
 *   actor not the current owner / receiver / pool      -> E_OWNER_MISMATCH /
 *                                                         OWNER_MISMATCH
 *                                                         (ownership.not_owner)
 *   key already owned (dual owner)                     -> E_OWNER_MISMATCH /
 *                                                         OWNER_MISMATCH
 *                                                         (ownership.dual_owner)
 *   stale ownership_generation/record/obligation CAS   -> E_CONSTRAINT_CHANGED /
 *                                                         BINDING_STALE
 *                                                         (ownership.stale)
 *   NON_TRANSFERABLE / not allowed by type             -> E_OUT_OF_SCOPE /
 *                                                         OUT_OF_SCOPE
 *                                                         (ownership.non_transferable)
 *   open/unresolved obligations                         -> E_DRAINING /
 *                                                         NOT_READY
 *                                                         (ownership.obligations)
 *   unknown effect dropped/unsupported resolution      -> E_OUT_OF_SCOPE /
 *                                                         MISSING_COVERAGE or
 *                                                         E_NOT_READY
 *                                                         (ownership.unknown_effect)
 *   transfer not pending / wrong state                 -> E_NOT_READY
 *                                                         (ownership.transfer_state)
 *   durable store missing/failed/unknown               -> E_NOT_READY or
 *                                                         E_ARENA_FULL
 *                                                         (ownership.store)
 *   capacity exhausted                                 -> E_POOL_FULL / CAPACITY
 *                                                         (ownership.capacity)
 *   unknown/unimplemented dimension                    -> E_OUT_OF_SCOPE
 *                                                         (ownership.args)
 *
 * The service may record fault facts (subject/actor, op, commit ref, reason)
 * through lv_fault_log on failures; it never deletes/suppresses facts and
 * never turns a failure into success. No allow/exempt/override operation
 * exists. No ownership record can be deleted or reassigned by a write path
 * other than the governed operations above.
 */
#ifndef LVMPS_KERNEL_OWNERSHIP_H
#define LVMPS_KERNEL_OWNERSHIP_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/type.h>
#include <lvmps/type.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_OWNERSHIP_API_VERSION 1u
#define LVMPS_OWNERSHIP_OPS_SYMBOL "lvmps_ownership_ops_v1"

#define LVMPS_OWNERSHIP_DETAIL_ARGS "ownership.args"
#define LVMPS_OWNERSHIP_DETAIL_UNKNOWN "ownership.unknown"
#define LVMPS_OWNERSHIP_DETAIL_NOT_OWNER "ownership.not_owner"
#define LVMPS_OWNERSHIP_DETAIL_DUAL_OWNER "ownership.dual_owner"
#define LVMPS_OWNERSHIP_DETAIL_STALE "ownership.stale"
#define LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE "ownership.non_transferable"
#define LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS "ownership.obligations"
#define LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT "ownership.unknown_effect"
#define LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE "ownership.transfer_state"
#define LVMPS_OWNERSHIP_DETAIL_TYPE "ownership.type"
#define LVMPS_OWNERSHIP_DETAIL_STORE "ownership.store"
#define LVMPS_OWNERSHIP_DETAIL_CAPACITY "ownership.capacity"

/* Owner identity. KIND_CELL: cell is a valid Cell id and owner_id_hash is
 * non-zero (FNV-1a 64 of the owner identity or of the cell binding);
 * KIND_LOGICAL: cell is zero and owner_id_hash identifies a logical owner
 * (domain authority, definition authority, pool). KIND_POOL marks an active
 * pool owner usable by END POOL (owner_id_hash non-zero, cell may be zero).
 * Two owners are equal iff kind, owner_id_hash and cell are equal. */
typedef enum lv_ownership_owner_kind {
    LV_OWNERSHIP_OWNER_NONE = 0,
    LV_OWNERSHIP_OWNER_CELL = 1,
    LV_OWNERSHIP_OWNER_LOGICAL = 2,
    LV_OWNERSHIP_OWNER_POOL = 3
} lv_ownership_owner_kind;

typedef struct lv_ownership_owner {
    lv_cell_id cell;        /* required for KIND_CELL; zero otherwise */
    uint64_t owner_id_hash; /* non-zero */
    uint32_t kind;          /* lv_ownership_owner_kind */
    uint32_t reserved;      /* must be 0 */
} lv_ownership_owner;

/* Ownership record state. HELD: one owner holds the dimension. TRANSFER_PENDING:
 * a two-party transfer is pending; the current owner is still the owner. ENDING:
 * an END intent is recorded (not yet effective; not a write permission). ENDED:
 * the holding relation ended (write right permanently revoked; obligations may
 * remain). ISOLATED: conflict/uncertainty isolated for recovery; no writes, no
 * silent resolution. */
typedef enum lv_ownership_state {
    LV_OWNERSHIP_STATE_NONE = 0,
    LV_OWNERSHIP_STATE_HELD = 1,
    LV_OWNERSHIP_STATE_TRANSFER_PENDING = 2,
    LV_OWNERSHIP_STATE_ENDING = 3,
    LV_OWNERSHIP_STATE_ENDED = 4,
    LV_OWNERSHIP_STATE_ISOLATED = 5
} lv_ownership_state;

enum {
    LV_OWNERSHIP_FLAG_NONE = 0,
    LV_OWNERSHIP_FLAG_COATTACHED = 1u << 0,      /* must stay with default owner */
    LV_OWNERSHIP_FLAG_NON_TRANSFERABLE = 1u << 1,/* transfer/END transfer/pool forbidden */
    LV_OWNERSHIP_FLAG_UNKNOWN_OBLIGATIONS = 1u << 2,
    LV_OWNERSHIP_FLAG_RESPONSIBILITY_RETAINED = 1u << 3,
    LV_OWNERSHIP_FLAG_ENDED = 1u << 4,
    LV_OWNERSHIP_FLAG_ISOLATED = 1u << 5,
    LV_OWNERSHIP_FLAG_RESERVED_MASK = ~0x3Fu
};

typedef enum lv_ownership_obligation_kind {
    LV_OWNERSHIP_OBLIGATION_PENDING_EFFECT = 1,
    LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT = 2, /* may have happened; never dropped */
    LV_OWNERSHIP_OBLIGATION_OUTBOX = 3,
    LV_OWNERSHIP_OBLIGATION_INFLIGHT_OP = 4,
    LV_OWNERSHIP_OBLIGATION_CHILD_TASK = 5,
    LV_OWNERSHIP_OBLIGATION_OTHER = 6
} lv_ownership_obligation_kind;

typedef enum lv_ownership_obligation_state {
    LV_OWNERSHIP_OBLIGATION_OPEN = 1,
    LV_OWNERSHIP_OBLIGATION_SETTLED = 2,   /* resolved with evidence; not necessarily zero-effect */
    LV_OWNERSHIP_OBLIGATION_HANDED_OVER = 3, /* responsibility moved; unknown stays unknown */
    LV_OWNERSHIP_OBLIGATION_ISOLATED = 4
} lv_ownership_obligation_state;

typedef enum lv_ownership_transfer_state {
    LV_OWNERSHIP_TRANSFER_NONE = 0,
    LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER = 1,
    LV_OWNERSHIP_TRANSFER_CONFIRMED = 2,
    LV_OWNERSHIP_TRANSFER_CANCELED = 3,
    LV_OWNERSHIP_TRANSFER_EXPIRED = 4,
    LV_OWNERSHIP_TRANSFER_ISOLATED = 5
} lv_ownership_transfer_state;

typedef enum lv_ownership_end_action {
    LV_OWNERSHIP_END_NONE = 0,
    LV_OWNERSHIP_END_RELEASE = 1,  /* no recipient; ownership ends */
    LV_OWNERSHIP_END_TRANSFER = 2, /* designated receiver; two-party pending transfer */
    LV_OWNERSHIP_END_POOL = 3      /* active pool owner takes over immediately */
} lv_ownership_end_action;

typedef enum lv_ownership_resolution_kind {
    LV_OWNERSHIP_RESOLUTION_NONE = 0,
    LV_OWNERSHIP_RESOLUTION_SETTLE = 1,   /* obligations settled with evidence */
    LV_OWNERSHIP_RESOLUTION_HANDOVER = 2  /* responsibility handed to new_responsible */
} lv_ownership_resolution_kind;

/* One ownership record (one dimension of one object generation). record_id and
 * record_generation are service-assigned (non-zero, monotonic; record_id never
 * reused). ownership_generation starts at 1 and increments on each effective
 * owner change (confirm, END release/pool). pending_transfer_id is the open
 * transfer (0 if none). obligation counts are live counts over the key;
 * unknown_effects counts obligations of kind UNKNOWN_EFFECT that are OPEN or
 * HANDED_OVER/ISOLATED (still unknown) and is never cleared merely by a
 * transfer. write right belongs only to owner at ownership_generation while
 * state==HELD or TRANSFER_PENDING (the current owner remains owner until
 * confirm). type_pin is the type pin whose declaration governs this record
 * (zero type_id = no type declaration; then only explicit mechanism rules
 * apply and dimension-specific type checks are not bypassed). */
typedef struct lv_ownership_record {
    uint32_t struct_size;
    uint32_t flags; /* LV_OWNERSHIP_FLAG_* */
    uint64_t record_id;
    uint64_t object_id;
    uint64_t object_generation;
    uint32_t dimension;      /* exactly one LV_OWNERSHIP_DIM_* bit */
    uint32_t state;          /* lv_ownership_state */
    lv_ownership_owner owner;
    uint64_t ownership_generation;
    uint64_t record_generation;
    uint64_t pending_transfer_id;
    uint64_t obligations_open;
    uint64_t obligations_handed_over;
    uint64_t obligations_settled;
    uint64_t unknown_effects;
    lv_type_pin type_pin;
    lv_op_id created_op;
    lv_op_id updated_op;
    lv_evidence evidence;
    lv_mono_time created_at;
    lv_mono_time updated_at;
    uint64_t reserved;
} lv_ownership_record;

/* Obligation tied to an ownership key. obligation_id is service-assigned
 * (non-zero, monotonic, never reused); obligation_generation starts at 1 and
 * increments on each state/responsible change. ref is the effect/outbox/
 * pending/op reference (0 if none). OPEN means unresolved; SETTLED and
 * HANDED_OVER are non-open; a SETTLED obligation is immutable. Unknown effects
 * remain counted as unknown unless settled with external evidence (SETTLE with
 * resolution evidence) - handover never means zero effect. */
typedef struct lv_ownership_obligation {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t obligation_id;
    uint64_t object_id;
    uint64_t object_generation;
    uint32_t dimension;
    uint32_t kind;       /* lv_ownership_obligation_kind */
    uint32_t state;      /* lv_ownership_obligation_state */
    uint32_t reserved;
    lv_ownership_owner responsible;
    uint64_t obligation_generation;
    uint64_t ref;
    lv_op_id op;
    lv_evidence evidence;
    lv_mono_time created_at;
    lv_mono_time updated_at;
    uint64_t reserved2;
} lv_ownership_obligation;

/* Pending/decided transfer. confirmations bit 0 = initiator (set at begin),
 * bit 1 = receiver (set at confirm); required_confirmations is 2. The owner
 * changes only when state becomes CONFIRMED. obligation counters are the
 * begin snapshot and actual outcomes. new_ownership_generation is assigned on
 * confirm. */
typedef struct lv_ownership_transfer {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t transfer_id;
    uint64_t object_id;
    uint64_t object_generation;
    uint32_t dimension;
    uint32_t state; /* lv_ownership_transfer_state */
    lv_ownership_owner from;
    lv_ownership_owner to;
    uint64_t expected_ownership_generation;
    uint64_t new_ownership_generation;
    uint64_t open_obligations_at_begin;
    uint64_t obligations_settled;
    uint64_t obligations_handed_over;
    uint64_t unknown_effects_handed_over;
    uint32_t confirmations;
    uint32_t required_confirmations;
    lv_op_id begin_op;
    lv_op_id confirm_op;
    lv_mono_time created_at;
    lv_mono_time decided_at;
    lv_evidence evidence;
    uint64_t reserved;
} lv_ownership_transfer;

/* Key/filter for queries. */
typedef struct lv_ownership_key {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t object_id;
    uint64_t object_generation;
    uint32_t dimension; /* exactly one LV_OWNERSHIP_DIM_* bit */
    uint32_t reserved;
} lv_ownership_key;

typedef struct lv_ownership_filter {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t object_id;         /* 0 = any */
    uint64_t object_generation; /* 0 = any */
    uint32_t dimension;         /* 0 = any, else one dimension bit */
    uint32_t state;             /* 0 = any */
    lv_ownership_owner owner;   /* owner_id_hash==0 = any */
    uint64_t reserved;
} lv_ownership_filter;

typedef struct lv_ownership_transfer_filter {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t object_id; /* 0 = any */
    uint32_t dimension; /* 0 = any */
    uint32_t state;     /* 0 = any */
    uint64_t reserved;
} lv_ownership_transfer_filter;

typedef struct lv_ownership_acquire_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id actor;
    uint64_t actor_id_hash; /* non-zero; actor identity */
    uint64_t object_id;
    uint64_t object_generation;
    uint32_t dimension;
    uint32_t reserved;
    lv_ownership_owner owner;
    lv_type_pin type_pin; /* optional; zero type_id = no type declaration */
    lv_evidence evidence;
} lv_ownership_acquire_request;

typedef struct lv_ownership_derive_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id actor;
    uint64_t actor_id_hash;
    uint64_t parent_object_id;
    uint64_t parent_object_generation;
    uint64_t expected_parent_ownership_generation;
    uint64_t child_object_id;
    uint64_t child_object_generation;
    uint32_t dimension;
    uint32_t reserved;
    lv_ownership_owner child_owner;
    lv_type_pin type_pin;
    lv_evidence evidence;
} lv_ownership_derive_request;

typedef struct lv_ownership_transfer_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id actor;          /* must be the current owner (cell) or match its owner identity */
    uint64_t actor_id_hash;
    uint64_t object_id;
    uint64_t object_generation;
    uint32_t dimension;
    uint32_t reserved;
    uint64_t expected_ownership_generation;
    lv_ownership_owner receiver;
    lv_evidence evidence;
} lv_ownership_transfer_request;

/* One resolution for an obligation during transfer confirm (or direct
 * obligation_resolve). SETTLE requires non-empty evidence; HANDOVER requires a
 * non-zero new responsible owner (for transfer confirm it must be the
 * transfer's receiver). */
typedef struct lv_ownership_resolution {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t obligation_id;
    uint64_t expected_obligation_generation; /* 0 = current */
    uint32_t resolution; /* lv_ownership_resolution_kind */
    uint32_t reserved;
    lv_ownership_owner new_responsible; /* HANDOVER */
    lv_evidence evidence; /* SETTLE requires non-empty evidence */
    uint64_t reserved2;
} lv_ownership_resolution;

typedef struct lv_ownership_transfer_confirm_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id actor;          /* must equal transfer.to cell/identity */
    uint64_t actor_id_hash;
    uint64_t transfer_id;
    uint64_t expected_ownership_generation;
    uint32_t accept;           /* 1 = accept, 0 = decline */
    uint32_t resolution_count;
    const lv_ownership_resolution *resolutions;
    lv_evidence evidence;
    uint64_t reserved;
} lv_ownership_transfer_confirm_request;

typedef struct lv_ownership_end_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id actor;          /* must be current owner */
    uint64_t actor_id_hash;
    uint64_t object_id;
    uint64_t object_generation;
    uint32_t dimension;
    uint32_t action;           /* lv_ownership_end_action */
    uint64_t expected_ownership_generation;
    lv_ownership_owner target; /* END TRANSFER receiver or END POOL pool owner */
    uint32_t resolution_count;
    uint32_t reserved;
    const lv_ownership_resolution *resolutions;
    lv_evidence evidence;
} lv_ownership_end_request;

typedef struct lv_ownership_write_check {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id actor;
    uint64_t actor_id_hash;
    uint64_t object_id;
    uint64_t object_generation;
    uint32_t dimension;
    uint32_t reserved;
    uint64_t ownership_generation; /* presented generation */
} lv_ownership_write_check;

typedef struct lv_ownership_obligation_add_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id actor;
    uint64_t actor_id_hash;
    uint64_t object_id;
    uint64_t object_generation;
    uint32_t dimension;
    uint32_t kind;     /* lv_ownership_obligation_kind */
    uint64_t ref;      /* effect/outbox/pending/op reference; 0 if none */
    lv_evidence evidence;
    uint64_t reserved;
} lv_ownership_obligation_add_request;

typedef struct lv_ownership_obligation_resolve_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id actor;
    uint64_t actor_id_hash;
    uint64_t obligation_id;
    lv_ownership_resolution resolution;
    uint64_t reserved;
} lv_ownership_obligation_resolve_request;

typedef struct lv_ownership_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t objects;
    uint64_t held;
    uint64_t transfer_pending;
    uint64_t ended;
    uint64_t isolated;
    uint64_t obligations_open;
    uint64_t obligations_handed_over;
    uint64_t obligations_settled;
    uint64_t unknown_effects;
    uint64_t transfers_started;
    uint64_t transfers_confirmed;
    uint64_t transfers_declined;
    uint64_t end_actions;
    uint64_t rejects;
    uint64_t stale_rejects;
    uint64_t owner_rejects;
    uint64_t capacity_rejects;
} lv_ownership_stats;

typedef struct lv_ownership lv_ownership;

typedef struct lv_ownership_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;      /* required */
    lv_cell_core *cells;  /* required; actor cells must exist when checked */
    lv_gate *gate;        /* required; op ids / admission context */
    lv_fault_log *faults; /* required; failures recorded as kernel facts */
    const lv_type_system_ops *types; /* required: type declarations/ownership rules */
    const lv_store_ops *store;       /* optional durable record/obligation/transfer backend */
    lv_store *store_handle;          /* required with store */
    uint32_t required_durability;    /* AT0 only without store; AT1+ with store */
    uint32_t max_objects;            /* >= 1 */
    uint32_t max_obligations;        /* >= 1 */
    uint32_t max_transfers;          /* >= 1 */
    uint64_t writer_id;              /* non-zero journal writer id when store is configured */
    lv_err (*clock)(void *ctx, lv_mono_time *out); /* required: monotonic time */
    void *clock_ctx;
    uint64_t reserved;
} lv_ownership_config;

/* Ownership service ops (kplug.resource; symbol LVMPS_OWNERSHIP_OPS_SYMBOL).
 * No operation deletes/suppresses a record, obligation or unknown effect,
 * creates two owners, lets a non-owner/receiver act as owner, or turns a
 * failure into success. */
typedef struct lv_ownership_ops {
    uint32_t api_version; /* LVMPS_OWNERSHIP_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*open)(void *ctx, const lv_ownership_config *cfg,
                   lv_ownership **out, lv_diag *diag);
    lv_err (*close)(lv_ownership *ownership, lv_diag *diag);
    lv_err (*acquire)(lv_ownership *ownership,
                      const lv_ownership_acquire_request *request,
                      lv_ownership_record *out, lv_diag *diag);
    lv_err (*derive)(lv_ownership *ownership,
                     const lv_ownership_derive_request *request,
                     lv_ownership_record *out, lv_diag *diag);
    lv_err (*transfer_begin)(lv_ownership *ownership,
                             const lv_ownership_transfer_request *request,
                             lv_ownership_transfer *out, lv_diag *diag);
    lv_err (*transfer_confirm)(lv_ownership *ownership,
                               const lv_ownership_transfer_confirm_request *request,
                               lv_ownership_transfer *out,
                               lv_ownership_record *out_record, lv_diag *diag);
    lv_err (*end)(lv_ownership *ownership,
                  const lv_ownership_end_request *request,
                  lv_ownership_record *out, lv_ownership_transfer *out_transfer,
                  lv_diag *diag);
    lv_err (*check_write)(const lv_ownership *ownership,
                          const lv_ownership_write_check *check,
                          lv_ownership_record *out, lv_diag *diag);
    lv_err (*obligation_add)(lv_ownership *ownership,
                             const lv_ownership_obligation_add_request *request,
                             lv_ownership_obligation *out, lv_diag *diag);
    lv_err (*obligation_resolve)(lv_ownership *ownership,
                                 const lv_ownership_obligation_resolve_request *request,
                                 lv_ownership_obligation *out, lv_diag *diag);
    lv_err (*get)(const lv_ownership *ownership,
                  const lv_ownership_key *key, lv_ownership_record *out,
                  lv_diag *diag);
    lv_err (*list)(const lv_ownership *ownership,
                   const lv_ownership_filter *filter, lv_ownership_record *out,
                   uint32_t cap, uint32_t *out_count, lv_diag *diag);
    lv_err (*get_transfer)(const lv_ownership *ownership, uint64_t transfer_id,
                           lv_ownership_transfer *out, lv_diag *diag);
    lv_err (*list_transfers)(const lv_ownership *ownership,
                             const lv_ownership_transfer_filter *filter,
                             lv_ownership_transfer *out, uint32_t cap,
                             uint32_t *out_count, lv_diag *diag);
    lv_err (*list_obligations)(const lv_ownership *ownership,
                               const lv_ownership_key *key,
                               lv_ownership_obligation *out, uint32_t cap,
                               uint32_t *out_count, lv_diag *diag);
    lv_err (*stats)(const lv_ownership *ownership, lv_ownership_stats *out,
                   lv_diag *diag);
} lv_ownership_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_OWNERSHIP_H */

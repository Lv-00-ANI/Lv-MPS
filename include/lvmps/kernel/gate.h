/* lv-MPS v1.11 public contract: invocation gate (MK admission/ticket/settlement).
 *
 * Layer: kernel ABI / minimal execution core. Maturity: M0 target (freeze pending lead review).
 *
 * The gate is the single governed entry for operations. Pipeline (D13 v1.11
 * 6.5/8.1/14.2):
 *   1. structural validation + actor liveness (CellCore, including ancestors)
 *   2. version binding (current versions must be installed and match)
 *   3. deadline check (boot generation + now >= deadline)
 *   4. target handle resolve + mode check (no mode laundering)
 *   5. effect/disposal presence + required hook availability
 *   6. policy hooks evaluated OUTSIDE the commit critical section
 *   7. commit (short per-Cell critical section): revalidate 1-5 and versions,
 *      reserve quota/in-flight, issue one-time ticket
 *   8. target callback OUTSIDE any gate lock (lvmps_gate_invoke)
 *   9. finish: settle reservation, mark ticket consumed, record outcome
 *
 * Guarantees enforced here:
 *   - A rejected admission invokes no target callback and reserves nothing.
 *   - Check results are bound to the version tuple in the request; if any
 *     version/gen changes before the commit point, admission fails
 *     (E_CONSTRAINT_CHANGED / E_STALE_HANDLE) and no ticket is issued. This is
 *     how "check and occupancy share one commit boundary" holds without
 *     holding a lock across plugin callbacks.
 *   - Hooks and the target callback are never invoked while a gate lock is
 *     held; reentrant gate calls are allowed (new ticket, new linearization
 *     point) and are bounded by cell limits.
 *   - A rejected admission appends a fault fact (phase BLOCKED, disposition
 *     BLOCK). If the fault log is full the rejection still fails closed and
 *     out_diag carries LV_DIAG_FLAG_FAULT_UNRECORDED; stats.fault_emit_failures
 *     increments.
 *   - Tickets are one-time and not transferable; a ticket is not a new
 *     permission. Repeated finish with the same ticket and same report is
 *     idempotent; a different report is a reconciliation conflict.
 *   - An UNKNOWN outcome is never treated as zero effect: finish records a
 *     fault fact with phase UNKNOWN. The admission reservation is released
 *     (in-flight ends) so the Cell can drain, while responsibility for the
 *     unknown effect is retained by the caller/higher layers.
 *
 * M10 C1 gate-origin full-field faults and explicit minimal fallback
 * (additive; the M0 admission/ticket/finish semantics above are unchanged):
 *   - Two gate-origin events produce fault facts: a rejected admission
 *     (phase BLOCKED, category derived from the cause) and an UNKNOWN
 *     settlement (phase UNKNOWN, category EFFECT_UNKNOWN). Kernel containment
 *     is applied before any fact is emitted.
 *   - When lv_gate_config.fault_observer is non-NULL, the gate delivers the
 *     complete full-field lv_fault_fact to observer->observe() outside all gate
 *     locks on these failure paths only (zero extra cost on a successful
 *     admission/settlement hot path). See kernel/fault.h for the exact
 *     gate-filled fields and the observer bridge rules.
 *   - The observer is immutable for the gate lifetime and cannot be removed,
 *     replaced or suppressed by any user plugin or hook; there is no setter or
 *     removal API. A NULL observer is legal and means "use the explicit
 *     minimal fallback".
 *   - Full-field success: the fact is accepted by the observer; no minimal
 *     record is written (one event -> one authoritative full-field fact).
 *   - Observer failure/unavailability: the gate writes an M0 minimal record to
 *     lv_gate_config.faults with LV_FAULT_FLAG_MINIMAL_PROJECTION and sets
 *     LV_DIAG_FLAG_FALLBACK_USED on out_diag; stats.fault_minimal_fallbacks++
 *     and stats.fault_observer_failures++. The original rejection/UNKNOWN
 *     status and reason are never changed and containment still holds.
 *   - If the minimal emit also fails (log full) the fact is unrecorded:
 *     LV_DIAG_FLAG_FAULT_UNRECORDED is set, stats.fault_emit_failures++
 *     (and stats.fault_minimal_emit_failures++). A missing observer/fault log
 *     never turns a rejection into success.
 *   - The gate builds the full fact as a bounded stack value on the failure
 *     path (no heap allocation, no gate lock across the observer call, no
 *     unbounded retry); the host/fault service must reserve capacity for
 *     gate-origin facts. The observer must not re-enter the same gate.
 *   - No new error code, lv_reason or gate hook kind is introduced. Bad
 *     observer api_version/struct_size/observe callback fails lvmps_gate_create
 *     with LV_E_INTERNAL (gate.args).
 *
 * Error mapping for admission (precise reason in out_diag):
 *   invalid arguments / bad enum / non-zero reserved fields  -> LV_E_INTERNAL
 *   unknown Cell                                              -> LV_E_STALE_HANDLE
 *   actor/ancestor DRAINING or DRAINED                        -> LV_E_DRAINING
 *   actor/ancestor DESTROYED or FAILED                        -> LV_E_DESTROYED
 *   actor/ancestor CREATED/LOADING/READY                      -> LV_E_NOT_READY
 *   versions not installed / incomplete bound                  -> LV_E_NOT_READY
 *   service/binding/task generation mismatch                  -> LV_E_STALE_HANDLE (BINDING_STALE)
 *   view/type/auth/constraint/disposal version mismatch       -> LV_E_CONSTRAINT_CHANGED (VERSION_MISMATCH)
 *   expired or boot-generation mismatch                       -> LV_E_LEASE_EXPIRED
 *   stale/mutated target handle                               -> LV_E_STALE_HANDLE
 *   target type mismatch                                      -> LV_E_TYPE_MISMATCH
 *   mode mismatch / unrestricted capability in restricted domain -> LV_E_OUT_OF_SCOPE (MODE_VIOLATION)
 *   effect without disposal_ref/version/hook                  -> LV_E_NOT_READY (DISPOSAL_UNAVAILABLE)
 *   required hook kind missing                                -> LV_E_UNJUDGED (CHECKER_UNAVAILABLE/AUTH_MISSING/DISPOSAL_UNAVAILABLE)
 *   hook PROBLEM (status LV_OK)                               -> LV_E_OUT_OF_SCOPE
 *   hook UNDECIDABLE (status LV_OK) or invalid verdict        -> LV_E_UNJUDGED
 *   hook non-OK status                                        -> that status
 *   strict-hot mode with a slow hook                          -> LV_E_NOT_READY (SLOW_PATH_DISALLOWED)
 *   quota/in-flight/ticket capacity exhausted                 -> LV_E_POOL_FULL
 *
 * Hook and target callbacks are user/kernel plugin code; the gate treats their
 * verdicts as fail-closed input, never as permission to bypass type/ownership
 * or to delete fault facts.
 */
#ifndef LVMPS_KERNEL_GATE_H
#define LVMPS_KERNEL_GATE_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_GATE_HOOK_API_VERSION 1u

/* Required-hook bitmask for lv_gate_config.required_hook_kinds. */
enum {
    LV_GATE_REQUIRE_CHECK = 1u << 0,
    LV_GATE_REQUIRE_AUTH = 1u << 1,
    LV_GATE_REQUIRE_DISPOSAL = 1u << 2,
    LV_GATE_REQUIRE_MASK = 7u
};

/* Gate config flags. STRICT_HOT: a deployment claiming a strict hot path must
 * not evaluate slow hooks; admission fails closed before hooks are called. */
enum {
    LV_GATE_FLAG_NONE = 0,
    LV_GATE_FLAG_STRICT_HOT = 1u << 0,
    LV_GATE_FLAG_RESERVED_MASK = ~1u
};

typedef enum lv_gate_hook_kind {
    LV_GATE_HOOK_CHECK = 1,    /* type/constraint check; tri-state verdict */
    LV_GATE_HOOK_AUTH = 2,     /* authorization decision; tri-state verdict */
    LV_GATE_HOOK_DISPOSAL = 3  /* disposal registration/record verification */
} lv_gate_hook_kind;

/* fast: bounded, no heap allocation, no blocking, no syscall, bounded steps.
 * slow: may allocate/block/cross process; evaluated outside the commit lock
 * and counted in stats.slow_hook_calls; not permitted under STRICT_HOT. */
typedef enum lv_hook_path_class {
    LV_HOOK_PATH_FAST = 1,
    LV_HOOK_PATH_SLOW = 2
} lv_hook_path_class;

/* Effect kind. STATE covers mutable local effects; EXTERNAL covers outbound or
 * externally visible effects. Both require a disposal reference, a disposal
 * version and a registered disposal hook before admission. */
typedef enum lv_effect_kind {
    LV_EFFECT_NONE = 0,
    LV_EFFECT_STATE = 1,
    LV_EFFECT_EXTERNAL = 2
} lv_effect_kind;

/* Version tuple bound to an admission. view_epoch/service_gen/binding_gen/
 * task_gen must be non-zero in production; type/auth/constraint/disposal
 * versions are compared exactly against the Cell's installed tuple. */
typedef struct lv_gate_versions {
    uint64_t view_epoch;
    uint64_t service_gen;
    uint64_t binding_gen;
    uint64_t task_gen;
    uint64_t type_version;
    uint64_t auth_version;
    uint64_t constraint_version;
    uint64_t disposal_version;
} lv_gate_versions;

typedef struct lv_gate_request {
    lv_op_id op;             /* valid op id; use lvmps_gate_op_id() */
    lv_cell_id actor;        /* valid, live execution domain */
    lv_handle target;        /* target capability token */
    uint32_t target_type;    /* 0 = any; else must equal target.type */
    uint32_t mode;           /* must equal target.mode (lv_mode) */
    uint32_t effect_kind;    /* lv_effect_kind */
    uint32_t reserved_units; /* quota units to reserve (0 allowed) */
    lv_gate_versions versions;
    lv_mono_time deadline;   /* must share boot generation and be in the future */
    uint64_t disposal_ref;   /* required for STATE/EXTERNAL effects */
    uint32_t flags;          /* must be 0 */
    uint32_t reserved;       /* must be 0 */
} lv_gate_request;

typedef enum lv_finish_outcome {
    LV_FINISH_NOT_PERFORMED = 0, /* known: target produced no effect */
    LV_FINISH_PERFORMED = 1,     /* known: target effect happened */
    LV_FINISH_PARTIAL = 2,       /* known partial effect */
    LV_FINISH_UNKNOWN = 3        /* effect may have happened; retain responsibility */
} lv_finish_outcome;

/* Target observation. target_status is the callback's return code; outcome is
 * the effect fact, which cannot be inferred from the return code alone. */
typedef struct lv_finish_report {
    uint32_t outcome;        /* lv_finish_outcome */
    uint32_t flags;          /* must be 0 */
    lv_err target_status;
    uint32_t reserved;
    uint64_t disposition_ref;
    lv_evidence evidence;
} lv_finish_report;

/* One-time admission ticket. Contains no internal pointer; every field
 * participates in validation. The gate's ticket table is authoritative. */
typedef struct lv_ticket {
    uint64_t ticket_id;
    uint64_t nonce;
    lv_cell_id cell;
    lv_op_id op;
    lv_gate_versions versions;
    lv_mono_time issued_at;
    lv_mono_time deadline;
    uint64_t reserved_units;
    uint32_t mode;
    uint32_t effect_kind;
    uint32_t flags;
    uint32_t reserved;
} lv_ticket;

enum {
    LV_TICKET_FLAG_NONE = 0,
    LV_TICKET_FLAG_SLOW_HOOK_USED = 1u << 0,
    LV_TICKET_FLAG_RESERVED_MASK = ~1u
};

/* Hook decision. A hook must set verdict and status. verdict is interpreted
 * only when status == LV_OK: LEGAL = allow, PROBLEM = deny, UNDECIDABLE = no
 * pass. Any non-OK status fails closed regardless of verdict. An invalid
 * verdict value fails closed as UNDECIDABLE. */
typedef struct lv_hook_decision {
    lv_tri verdict;
    uint32_t flags;
    lv_err status;
    lv_reason reason;
    lv_evidence evidence;
    lv_diag diag;
} lv_hook_decision;

/* Mechanism hook (auth/check/disposal). The gate calls evaluate outside any
 * gate lock. id must be a static/borrowed non-empty string; id_hash must equal
 * lvmps_fnv1a64(id); duplicate id_hash on one gate is rejected. Hooks may be
 * added only before the first admission attempt on the gate. */
typedef struct lv_gate_hook {
    uint32_t api_version; /* LVMPS_GATE_HOOK_API_VERSION */
    uint32_t kind;        /* lv_gate_hook_kind */
    uint32_t path_class;  /* lv_hook_path_class */
    uint32_t flags;       /* must be 0 */
    const char *id;
    uint64_t id_hash;
    uint32_t version;
    uint32_t reserved;
    void *ctx;
    lv_err (*evaluate)(void *ctx, const lv_gate_request *request,
                       lv_hook_decision *out);
} lv_gate_hook;

typedef struct lv_gate lv_gate;

typedef struct lv_gate_config {
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;      /* required; fault facts are recorded on rejection */
    uint64_t issuance_domain;  /* non-zero */
    uint32_t max_hooks;
    uint32_t max_tickets;      /* >= 1; outstanding + finished tombstones */
    uint32_t required_hook_kinds; /* LV_GATE_REQUIRE_* bitmask */
    uint32_t flags;            /* LV_GATE_FLAG_* */
    /* M10 C1 (appended; NULL = explicit minimal fallback on every gate-origin
     * fault). Kernel-level full-field observer; immutable for the gate
     * lifetime, not replaceable/removable/suppressible by any hook/plugin. */
    const lv_fault_observer *fault_observer;
} lv_gate_config;

typedef struct lv_gate_stats {
    uint64_t admitted;
    uint64_t rejected;
    uint64_t finished;
    uint64_t callbacks_invoked;
    uint64_t slow_hook_calls;
    uint64_t fault_emit_failures;
    uint64_t in_flight;
    uint64_t reserved_units;
    /* M10 C1 (appended) gate-origin fault delivery counters. */
    uint64_t fault_full_emits;          /* observer accepted the full-field fact */
    uint64_t fault_minimal_fallbacks;   /* minimal records written with MINIMAL_PROJECTION */
    uint64_t fault_observer_failures;   /* observer returned non-LV_OK */
    uint64_t fault_minimal_emit_failures; /* minimal fallback write failed (log full) */
} lv_gate_stats;

/* Target callback. Invoked outside any gate lock only after admission. The
 * report is pre-initialized to outcome=UNKNOWN, target_status=LV_OK; the
 * callback must set outcome explicitly (NOT_PERFORMED only if it knows no
 * effect occurred). Returning an error never implies zero effect. */
typedef lv_err (*lv_gate_target_fn)(void *ctx, const lv_ticket *ticket,
                                    const lv_gate_request *request,
                                    lv_finish_report *report);

/* Create the gate. All referenced objects must outlive the gate. A non-NULL
 * fault_observer must have api_version == LVMPS_FAULT_OBSERVER_API_VERSION and
 * struct_size == sizeof(lv_fault_observer) and a non-NULL observe callback;
 * otherwise LV_E_INTERNAL (gate.args). The observer pointer may be borrowed
 * (the observer object must outlive the gate). */
lv_err lvmps_gate_create(const lv_gate_config *cfg, lv_gate **out);

/* Register a hook. Returns LV_E_NOT_READY if admission has already started;
 * LV_E_ARENA_FULL if max_hooks is exhausted; LV_E_TYPE_MISMATCH for ABI/id
 * mismatch or duplicate id; LV_E_INTERNAL for invalid fields. */
lv_err lvmps_gate_add_hook(lv_gate *gate, const lv_gate_hook *hook,
                           lv_diag *out_diag);

/* Install/replace the version tuple for a Cell. view_epoch, service_gen,
 * binding_gen and task_gen must all be non-zero (missing version binding fails
 * closed); type/auth/constraint/disposal versions may be zero only when that
 * binding is absent, and the request must match exactly. Unknown Cell ->
 * LV_E_STALE_HANDLE; invalid tuple -> LV_E_INTERNAL. */
lv_err lvmps_gate_set_versions(lv_gate *gate, const lv_cell_id *cell,
                               const lv_gate_versions *versions,
                               lv_diag *out_diag);

/* Read the installed version tuple. Unset -> LV_E_NOT_READY. */
lv_err lvmps_gate_get_versions(const lv_gate *gate, const lv_cell_id *cell,
                               lv_gate_versions *out, lv_diag *out_diag);

/* Allocate a fresh local operation id from the gate's issuance domain. */
lv_err lvmps_gate_op_id(lv_gate *gate, lv_op_id *out);

/* Admit an operation. On success *out_ticket is filled, quota/in-flight are
 * reserved and the ticket is outstanding. On failure no reservation remains,
 * no ticket is valid and (for a request with a valid subject cell) a fault
 * fact has been appended unless the log was full. out_ticket may be NULL? No:
 * out_ticket is required; out_diag is optional. */
lv_err lvmps_gate_admit(lv_gate *gate, const lv_gate_request *request,
                        lv_ticket *out_ticket, lv_diag *out_diag);

/* Settle a ticket. Unknown ticket -> LV_E_STALE_HANDLE. Same ticket + same
 * report -> LV_OK (idempotent, no double release). Same ticket + different
 * report -> LV_E_TYPE_MISMATCH / LV_REASON_FINISH_CONFLICT. Expired tickets
 * may still settle (settlement never extends rights). An UNKNOWN outcome
 * appends a fault fact (phase UNKNOWN); failure to record sets
 * LV_DIAG_FLAG_FAULT_UNRECORDED while settlement still completes. */
lv_err lvmps_gate_finish(lv_gate *gate, const lv_ticket *ticket,
                         const lv_finish_report *report, lv_diag *out_diag);

/* Convenience two-phase wrapper: admit -> target callback -> finish.
 * If admission fails the target is NOT invoked and out_report is zeroed
 * (outcome NOT_PERFORMED). If the target fails or finish reports an error, the
 * return value is the target error unless finish itself failed, in which case
 * the finish error is returned; *out_report (if non-NULL) always holds the
 * observed report. Reentrant gate calls from the target are allowed. */
lv_err lvmps_gate_invoke(lv_gate *gate, const lv_gate_request *request,
                         lv_gate_target_fn target, void *ctx,
                         lv_finish_report *out_report, lv_diag *out_diag);

/* Snapshot gate counters. */
lv_err lvmps_gate_stats(const lv_gate *gate, lv_gate_stats *out);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_GATE_H */

/* lv-MPS v1.11 invocation gate: admission, one-time ticket, settlement.
 *
 * Pipeline (see kernel/gate.h):
 *   structural validation -> actor/ancestor liveness -> version binding ->
 *   deadline -> target handle + mode -> effect/disposal + hook presence ->
 *   hooks -> commit (revalidate, reserve quota/in-flight, issue one-time
 *   ticket) -> target callback -> finish (settle, idempotent).
 *
 * M10.3 hot-path restructuring (semantics unchanged):
 *   - The steady-state admit/invoke/finish path is lock-free: ticket slots,
 *     version bindings and counters use C17 atomics and per-object seqlocks;
 *     CellCore and handle-table fast reads are lock-free as well.
 *   - gate->lock is retained only for control-plane writers (add_hook,
 *     set_versions, get_versions) and for the rare admission-vs-add_hook
 *     handshake. No hook, target callback or plugin code is invoked with a
 *     lock held.
 *   - Ticket state: 0 unallocated, 1 outstanding, 2 settled tombstone,
 *     3 settling (owner is publishing the settlement report). ticket_id
 *     maps directly to slot ticket_id-1 (ids are issued contiguously), so
 *     admit and finish are O(1). Tombstones are retained: reusing them would
 *     break the frozen idempotent-finish/conflict semantics.
 *   - Clock: exactly one real lvmps_clock_mono() read at commit; before hooks
 *     an atomic monotonic lower bound (last commit observation) rejects
 *     requests already expired at that bound. The commit read still rejects
 *     a lease that expires while hooks run, and issued_at is the commit time.
 *
 * Fault facts: every rejected admission with a valid subject cell appends a
 * BLOCKED/BLOCK fact; an UNKNOWN settlement appends an UNKNOWN-phase fact.
 * M10 C1: when the immutable gate fault_observer is configured, these failure
 * paths build a bounded stack full-field lv_fault_fact after containment and
 * call observer->observe outside all gate locks; only the failure path takes
 * the clock for it. An observer LV_OK writes no minimal record. NULL/failed
 * observer writes the M0 minimal record with LV_FAULT_FLAG_MINIMAL_PROJECTION
 * and sets LV_DIAG_FLAG_FALLBACK_USED; if that write also fails the fact is
 * unrecorded (LV_DIAG_FLAG_FAULT_UNRECORDED, stats.fault_emit_failures). The
 * original error/reason and containment are never changed by the observer.
 * The successful admit/invoke/finish path reads no observer and adds no
 * allocation, lock or clock read.
 */
#include <lvmps/kernel/gate.h>

#include <stdatomic.h>
#include <string.h>

#include "internal/cell/gate_internal.h"
#include "../../internal/cell/cell_internal.h"
#include "../../internal/cell/gate_internal.h"

#define LVMPS_GATE_COMPONENT LVMPS_GATE_COMPONENT_ID
#define GATE_READ_RETRIES 256u

#define GATE_TICKET_FREE 0u
#define GATE_TICKET_OUTSTANDING 1u
#define GATE_TICKET_SETTLED 2u
#define GATE_TICKET_SETTLING 3u

#define GATE_ADMISSION_OPEN 0u
#define GATE_ADMISSION_STARTED 1u
#define GATE_ADMISSION_WRITER 2u

typedef struct lv_gate_hook_slot {
    uint8_t used;
    lv_gate_hook hook;
} lv_gate_hook_slot;

typedef struct lv_gate_version_node {
    lv_cell_id cell;
    _Atomic uint32_t seq; /* seqlock: odd while a writer updates versions */
    _Atomic uint64_t view_epoch;
    _Atomic uint64_t service_gen;
    _Atomic uint64_t binding_gen;
    _Atomic uint64_t task_gen;
    _Atomic uint64_t type_version;
    _Atomic uint64_t auth_version;
    _Atomic uint64_t constraint_version;
    _Atomic uint64_t disposal_version;
    _Atomic(struct lv_gate_version_node *) next;
} lv_gate_version_node;

typedef struct lv_gate_ticket_slot {
    _Atomic uint32_t state; /* 0 free, 1 outstanding, 2 settled, 3 settling */
    lv_ticket ticket;       /* immutable once state >= 1 */
    /* Settlement report: written by the single settling thread before the
     * release store of state=2; read only after an acquire load of state=2. */
    uint32_t report_outcome;
    uint32_t report_flags;
    lv_err report_target_status;
    uint32_t report_evidence_kind;
    uint32_t report_evidence_version;
    uint32_t report_evidence_flags;
    uint32_t report_evidence_reserved;
    uint64_t report_disposition_ref;
    uint64_t report_evidence_digest;
    uint64_t report_evidence_len;
} lv_gate_ticket_slot;

struct lv_gate {
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    uint64_t issuance_domain;
    uint64_t boot_generation;
    uint32_t max_hooks;
    uint32_t max_tickets;
    uint32_t required_hook_kinds;
    uint32_t flags;
    uint32_t hook_count;
    lv_fault_observer fault_observer; /* M10 C1: copied once at create */
    uint32_t has_fault_observer;      /* 0 when configured observer is NULL */
    _Atomic uint32_t admission_started; /* GATE_ADMISSION_* */
    atomic_flag lock; /* control-plane writer spinlock only */
    lv_gate_hook_slot *hooks;
    lv_gate_ticket_slot *tickets;
    _Atomic(struct lv_gate_version_node *) versions;
    _Atomic uint64_t ticket_seq; /* number of issued ticket ids */
    _Atomic uint64_t op_seq;
    _Atomic uint64_t clock_floor_ns; /* monotonic lower bound from commit read */
    _Atomic uint64_t admitted;
    _Atomic uint64_t rejected;
    _Atomic uint64_t finished;
    _Atomic uint64_t callbacks_invoked;
    _Atomic uint64_t slow_hook_calls;
    _Atomic uint64_t fault_emit_failures;
    _Atomic uint64_t in_flight;
    _Atomic uint64_t reserved_units;
    _Atomic uint64_t fault_full_emits;
    _Atomic uint64_t fault_minimal_fallbacks;
    _Atomic uint64_t fault_observer_failures;
    _Atomic uint64_t fault_minimal_emit_failures;
};

/* ------------------------------------------------------------ small helpers */

static inline void gate_cpu_relax(void) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause" ::: "memory");
#else
    atomic_signal_fence(memory_order_seq_cst);
#endif
}

static int gate_spin_lock(atomic_flag *l) {
    while (atomic_flag_test_and_set_explicit(l, memory_order_acquire)) {
        gate_cpu_relax();
    }
    return 0;
}

static void gate_spin_unlock(atomic_flag *l) {
    atomic_flag_clear_explicit(l, memory_order_release);
}

static bool gate_mode_valid(uint32_t mode) {
    return mode == (uint32_t)LV_MODE_RESTRICTED ||
           mode == (uint32_t)LV_MODE_UNRESTRICTED;
}

static bool gate_effect_valid(uint32_t effect) {
    return effect == (uint32_t)LV_EFFECT_NONE ||
           effect == (uint32_t)LV_EFFECT_STATE ||
           effect == (uint32_t)LV_EFFECT_EXTERNAL;
}

static bool gate_hook_kind_valid(uint32_t kind) {
    return kind == (uint32_t)LV_GATE_HOOK_CHECK ||
           kind == (uint32_t)LV_GATE_HOOK_AUTH ||
           kind == (uint32_t)LV_GATE_HOOK_DISPOSAL;
}

static bool gate_path_class_valid(uint32_t path) {
    return path == (uint32_t)LV_HOOK_PATH_FAST ||
           path == (uint32_t)LV_HOOK_PATH_SLOW;
}

static bool gate_tri_valid(uint32_t tri) {
    return tri == (uint32_t)LV_TRI_LEGAL || tri == (uint32_t)LV_TRI_PROBLEM ||
           tri == (uint32_t)LV_TRI_UNDECIDABLE;
}

static bool gate_reason_valid(lv_reason reason) {
    return (uint32_t)reason <= (uint32_t)LV_REASON_SLOW_PATH_DISALLOWED;
}

static bool gate_versions_bound(const lv_gate_versions *v) {
    return v->view_epoch != 0u && v->service_gen != 0u &&
           v->binding_gen != 0u && v->task_gen != 0u;
}

static lv_reason gate_state_reason(lv_err err) {
    if (err == LV_E_STALE_HANDLE) {
        return LV_REASON_HANDLE_STALE;
    }
    if (err == LV_E_POOL_FULL) {
        return LV_REASON_CAPACITY;
    }
    if (err == LV_E_DRAINING || err == LV_E_DESTROYED ||
        err == LV_E_NOT_READY) {
        return LV_REASON_NOT_READY;
    }
    return LV_REASON_INTERNAL;
}

static lv_reason gate_handle_reason(lv_err err, const lv_diag *hdiag) {
    if (hdiag != NULL && gate_reason_valid(hdiag->reason) &&
        hdiag->reason != LV_REASON_NONE) {
        return hdiag->reason;
    }
    if (err == LV_E_STALE_HANDLE) {
        return LV_REASON_HANDLE_STALE;
    }
    if (err == LV_E_TYPE_MISMATCH) {
        return LV_REASON_TYPE_MISMATCH;
    }
    if (err == LV_E_OUT_OF_SCOPE) {
        return LV_REASON_MODE_VIOLATION;
    }
    if (err == LV_E_OWNER_MISMATCH) {
        return LV_REASON_OWNER_MISMATCH;
    }
    return LV_REASON_INTERNAL;
}

static lv_reason gate_hook_reason(const lv_hook_decision *dec,
                                  lv_reason fallback) {
    if (dec != NULL) {
        if (gate_reason_valid(dec->reason) && dec->reason != LV_REASON_NONE) {
            return dec->reason;
        }
        if (gate_reason_valid(dec->diag.reason) &&
            dec->diag.reason != LV_REASON_NONE) {
            return dec->diag.reason;
        }
    }
    return fallback;
}

/* ------------------------------------------------------- admission seal */

/* Mark the gate as having started admissions. Steady state observes
 * GATE_ADMISSION_STARTED with one acquire load; the CAS is taken once. */
static void gate_begin_admission(lv_gate *gate) {
    for (;;) {
        uint32_t st = atomic_load_explicit(&gate->admission_started,
                                           memory_order_acquire);
        if (st == GATE_ADMISSION_STARTED) {
            return;
        }
        if (st == GATE_ADMISSION_OPEN) {
            uint32_t expected = GATE_ADMISSION_OPEN;
            if (atomic_compare_exchange_strong_explicit(
                    &gate->admission_started, &expected,
                    GATE_ADMISSION_STARTED, memory_order_acq_rel,
                    memory_order_acquire)) {
                return;
            }
            continue;
        }
        /* An add_hook writer is inserting a hook; wait until it restores the
         * open state (never on the steady path, no lock / no syscall). */
        gate_cpu_relax();
        continue;
    }
}

/* -------------------------------------------------------- version tables */

static lv_gate_version_node *gate_find_version_locked(
    lv_gate *gate, const lv_cell_id *cell) {
    lv_gate_version_node *n =
        atomic_load_explicit(&gate->versions, memory_order_relaxed);
    while (n != NULL) {
        if (n->cell.realm == cell->realm &&
            n->cell.instance == cell->instance &&
            n->cell.generation == cell->generation) {
            return n;
        }
        n = atomic_load_explicit(&n->next, memory_order_relaxed);
    }
    return NULL;
}

/* Read a stable snapshot of a version node (seqlock). Returns 1 on success,
 * 0 after bounded retries (writer active). */
static int gate_read_version_node(const lv_gate_version_node *n,
                                  lv_gate_versions *out) {
    uint32_t attempt;
    for (attempt = 0u; attempt < GATE_READ_RETRIES; ++attempt) {
        uint32_t s1 = atomic_load_explicit(&n->seq, memory_order_acquire);
        uint32_t s2;
        if ((s1 & 1u) != 0u) {
            gate_cpu_relax();
            continue;
        }
        out->view_epoch =
            atomic_load_explicit(&n->view_epoch, memory_order_relaxed);
        out->service_gen =
            atomic_load_explicit(&n->service_gen, memory_order_relaxed);
        out->binding_gen =
            atomic_load_explicit(&n->binding_gen, memory_order_relaxed);
        out->task_gen =
            atomic_load_explicit(&n->task_gen, memory_order_relaxed);
        out->type_version =
            atomic_load_explicit(&n->type_version, memory_order_relaxed);
        out->auth_version =
            atomic_load_explicit(&n->auth_version, memory_order_relaxed);
        out->constraint_version = atomic_load_explicit(
            &n->constraint_version, memory_order_relaxed);
        out->disposal_version = atomic_load_explicit(
            &n->disposal_version, memory_order_relaxed);
        atomic_thread_fence(memory_order_acquire);
        s2 = atomic_load_explicit(&n->seq, memory_order_acquire);
        if (s1 == s2) {
            return 1;
        }
    }
    return 0;
}

/* Look up the installed tuple for a Cell without taking gate->lock.
 * Returns 1 found, 0 not found, -1 transient/inconsistent (fail closed). */
static int gate_lookup_versions(lv_gate *gate, const lv_cell_id *cell,
                                lv_gate_versions *out) {
    uint32_t outer;
    for (outer = 0u; outer < GATE_READ_RETRIES; ++outer) {
        lv_gate_version_node *n =
            atomic_load_explicit(&gate->versions, memory_order_acquire);
        while (n != NULL) {
            if (n->cell.realm == cell->realm &&
                n->cell.instance == cell->instance &&
                n->cell.generation == cell->generation) {
                return gate_read_version_node(n, out) ? 1 : -1;
            }
            n = atomic_load_explicit(&n->next, memory_order_acquire);
        }
        return 0;
    }
    return -1;
}

static bool gate_has_hook_kind(const lv_gate *gate, uint32_t kind) {
    uint32_t i;
    for (i = 0u; i < gate->max_hooks; ++i) {
        if (gate->hooks[i].used != 0u &&
            gate->hooks[i].hook.kind == kind) {
            return true;
        }
    }
    return false;
}

static void gate_note_slow_hook(lv_gate *gate) {
    (void)atomic_fetch_add_explicit(&gate->slow_hook_calls, 1u,
                                    memory_order_relaxed);
}

/* Version binding check against a lock-free snapshot. */
static lv_err gate_check_versions(lv_gate *gate, const lv_gate_request *req,
                                  lv_reason *out_reason) {
    lv_gate_versions cur;
    int found = gate_lookup_versions(gate, &req->actor, &cur);
    const lv_gate_versions *a = &req->versions;
    const lv_gate_versions *b = &cur;

    if (found < 0) {
        *out_reason = LV_REASON_NOT_READY;
        return LV_E_NOT_READY;
    }
    if (found == 0) {
        *out_reason = LV_REASON_NOT_READY;
        return LV_E_NOT_READY;
    }
    if (a->service_gen != b->service_gen ||
        a->binding_gen != b->binding_gen || a->task_gen != b->task_gen) {
        *out_reason = LV_REASON_BINDING_STALE;
        return LV_E_STALE_HANDLE;
    }
    if (a->view_epoch != b->view_epoch || a->type_version != b->type_version ||
        a->auth_version != b->auth_version ||
        a->constraint_version != b->constraint_version ||
        a->disposal_version != b->disposal_version) {
        *out_reason = LV_REASON_VERSION_MISMATCH;
        return LV_E_CONSTRAINT_CHANGED;
    }
    return LV_OK;
}

/* Deadline predicate: boot generation must match and now < deadline. */
static lv_err gate_check_deadline(const lv_mono_time *now,
                                  const lv_mono_time *deadline) {
    bool expired = false;
    lv_err err = lvmps_deadline_expired(*now, *deadline, &expired);
    if (err != LV_OK || expired) {
        return LV_E_LEASE_EXPIRED;
    }
    return LV_OK;
}

/* Effect/disposal requirements and required-hook availability. Pure static
 * reads of the immutable hook table. */
static lv_err gate_check_effect_hooks(const lv_gate *gate,
                                      const lv_gate_request *req,
                                      lv_reason *out_reason) {
    bool disposal_effect = req->effect_kind == (uint32_t)LV_EFFECT_STATE ||
                           req->effect_kind == (uint32_t)LV_EFFECT_EXTERNAL;
    if (disposal_effect) {
        if (req->disposal_ref == 0u || req->versions.disposal_version == 0u ||
            !gate_has_hook_kind(gate, (uint32_t)LV_GATE_HOOK_DISPOSAL)) {
            *out_reason = LV_REASON_DISPOSAL_UNAVAILABLE;
            return LV_E_NOT_READY;
        }
    }
    if ((gate->required_hook_kinds & LV_GATE_REQUIRE_CHECK) != 0u &&
        !gate_has_hook_kind(gate, (uint32_t)LV_GATE_HOOK_CHECK)) {
        *out_reason = LV_REASON_CHECKER_UNAVAILABLE;
        return LV_E_UNJUDGED;
    }
    if ((gate->required_hook_kinds & LV_GATE_REQUIRE_AUTH) != 0u &&
        !gate_has_hook_kind(gate, (uint32_t)LV_GATE_HOOK_AUTH)) {
        *out_reason = LV_REASON_AUTH_MISSING;
        return LV_E_UNJUDGED;
    }
    if ((gate->required_hook_kinds & LV_GATE_REQUIRE_DISPOSAL) != 0u &&
        !gate_has_hook_kind(gate, (uint32_t)LV_GATE_HOOK_DISPOSAL)) {
        *out_reason = LV_REASON_DISPOSAL_UNAVAILABLE;
        return LV_E_UNJUDGED;
    }
    return LV_OK;
}

/* Resolve target handle, check type and mode (no mode laundering). */
static lv_err gate_check_target(lv_gate *gate, const lv_gate_request *req,
                                uint32_t actor_mode, lv_reason *out_reason) {
    lv_obj_info info;
    lv_diag hdiag;
    lv_err err;

    lvmps_diag_clear(&hdiag);
    err = lvmps_handle_require(gate->handles, &req->target, req->target_type,
                               LVMPS_MODE_ANY, NULL, &info, &hdiag);
    if (err != LV_OK) {
        *out_reason = gate_handle_reason(err, &hdiag);
        return err;
    }
    if (info.mode != req->mode) {
        *out_reason = LV_REASON_MODE_VIOLATION;
        return LV_E_OUT_OF_SCOPE;
    }
    if (actor_mode == (uint32_t)LV_MODE_RESTRICTED &&
        (info.mode == (uint32_t)LV_MODE_UNRESTRICTED ||
         req->mode == (uint32_t)LV_MODE_UNRESTRICTED)) {
        *out_reason = LV_REASON_MODE_VIOLATION;
        return LV_E_OUT_OF_SCOPE;
    }
    return LV_OK;
}

/* Evaluate registered hooks. Fails closed on the first non-LEGAL / non-OK
 * hook. Under STRICT_HOT any registered slow hook rejects admission before
 * any hook is called. */

/* M10 C1 gate-origin fault helpers. The deciding hook identity/evidence is
 * captured at the rejection point; the full-field fact is built on the stack
 * only on a failure path (no heap allocation, no gate lock held). */
typedef struct gate_fault_context {
    const lv_gate_hook *hook; /* deciding hook, NULL when no hook caused it */
    uint8_t evidence_buf[LVMPS_FAULT_EVIDENCE_MAX];
    lv_evidence evidence;
} gate_fault_context;

static void gate_fault_context_reset(gate_fault_context *ctx) {
    memset(ctx, 0, sizeof(*ctx));
}

/* Copy hook evidence into the caller's bounded buffer, sanitizing fields so
 * the fact is valid for the full-field service (kind in closed set, len <= 256,
 * data non-NULL when len > 0, reserved == 0, digest traceability only). */
static void gate_copy_evidence(lv_evidence *dst, const lv_evidence *src,
                               uint8_t *buf) {
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return;
    }
    dst->version = src->version;
    dst->flags = src->flags;
    dst->kind = src->kind <= (uint32_t)LV_EVIDENCE_DISPOSAL ? src->kind : 0u;
    if (src->data != NULL && src->len > 0u) {
        size_t len = src->len > (size_t)LVMPS_FAULT_EVIDENCE_MAX
                         ? (size_t)LVMPS_FAULT_EVIDENCE_MAX
                         : src->len;
        memcpy(buf, src->data, len);
        dst->data = buf;
        dst->len = len;
        dst->digest = lvmps_fnv1a64(buf, len);
    }
    dst->reserved = 0u;
}

static void gate_capture_hook(gate_fault_context *ctx,
                              const lv_gate_hook *hook,
                              const lv_hook_decision *dec) {
    if (ctx == NULL || hook == NULL) {
        return;
    }
    ctx->hook = hook;
    gate_copy_evidence(&ctx->evidence, dec != NULL ? &dec->evidence : NULL,
                       ctx->evidence_buf);
}

static void gate_note_full_emit(lv_gate *gate) {
    (void)atomic_fetch_add_explicit(&gate->fault_full_emits, 1u,
                                    memory_order_relaxed);
}

static void gate_note_minimal_fallback(lv_gate *gate) {
    (void)atomic_fetch_add_explicit(&gate->fault_minimal_fallbacks, 1u,
                                    memory_order_relaxed);
}

static void gate_note_observer_failure(lv_gate *gate) {
    (void)atomic_fetch_add_explicit(&gate->fault_observer_failures, 1u,
                                    memory_order_relaxed);
}

static void gate_note_minimal_emit_failure(lv_gate *gate) {
    (void)atomic_fetch_add_explicit(&gate->fault_minimal_emit_failures, 1u,
                                    memory_order_relaxed);
}

/* Failure-path clock read: the only gate clock read added by M10 C1 and only
 * executed on rejected admission / UNKNOWN settlement when an observer is
 * configured. Falls back to the gate boot generation if the clock fails. */
static lv_mono_time gate_failure_now(const lv_gate *gate) {
    lv_mono_time now;
    memset(&now, 0, sizeof(now));
    if (lvmps_clock_mono(&now) != LV_OK) {
        memset(&now, 0, sizeof(now));
        now.boot_generation = gate->boot_generation;
    } else if (now.boot_generation == 0u) {
        now.boot_generation = gate->boot_generation;
    }
    return now;
}

/* Best kernel category for a rejected admission. The frozen C1 contract fixes
 * default_action = BLOCK for phase BLOCKED and the full-field service validates
 * default_action against the kernel table, so a blocked gate rejection is
 * classified into a category whose table default is BLOCK: CHECK_REJECT /
 * AUTH_DENY / DISPOSAL_PLUGIN_FAILED / MODE_VIOLATION / CONSTRAINT. Causes whose
 * table entry is FAIL_CLOSED (CHECKER_UNAVAILABLE / AUTH_UNAVAILABLE) are
 * represented by the pre-effect CHECK_REJECT / AUTH_DENY classes; the lossless
 * cause remains in reason/detail. */
static uint32_t gate_fault_category(const gate_fault_context *ctx,
                                    lv_reason reason) {
    if (ctx != NULL && ctx->hook != NULL) {
        if (ctx->hook->kind == (uint32_t)LV_GATE_HOOK_AUTH) {
            return (uint32_t)LV_FAULT_CAT_AUTH_DENY;
        }
        if (ctx->hook->kind == (uint32_t)LV_GATE_HOOK_DISPOSAL) {
            return (uint32_t)LV_FAULT_CAT_DISPOSAL_PLUGIN_FAILED;
        }
        return (uint32_t)LV_FAULT_CAT_CHECK_REJECT;
    }
    if (reason == LV_REASON_MODE_VIOLATION) {
        return (uint32_t)LV_FAULT_CAT_MODE_VIOLATION;
    }
    if (reason == LV_REASON_AUTH_DENIED ||
        reason == LV_REASON_AUTH_MISSING ||
        reason == LV_REASON_AUTH_UNAVAILABLE) {
        return (uint32_t)LV_FAULT_CAT_AUTH_DENY;
    }
    if (reason == LV_REASON_CHECKER_FAILED ||
        reason == LV_REASON_CHECKER_UNAVAILABLE ||
        reason == LV_REASON_UNDECIDABLE ||
        reason == LV_REASON_TYPE_MISMATCH) {
        return (uint32_t)LV_FAULT_CAT_CHECK_REJECT;
    }
    if (reason == LV_REASON_DISPOSAL_UNAVAILABLE ||
        reason == LV_REASON_DISPOSAL_FAILED) {
        return (uint32_t)LV_FAULT_CAT_DISPOSAL_PLUGIN_FAILED;
    }
    return (uint32_t)LV_FAULT_CAT_CONSTRAINT;
}

static void gate_fill_component(lv_fault_fact *fact) {
    fact->component_id_hash =
        lvmps_fnv1a64(LVMPS_GATE_COMPONENT_ID,
                      strlen(LVMPS_GATE_COMPONENT_ID));
    fact->component_version = LVMPS_GATE_COMPONENT_VERSION;
}

static void gate_fill_detail(lv_fault_fact *fact, const char *detail) {
    if (detail != NULL && detail[0] != '\0') {
        fact->detail = detail;
        fact->detail_hash = lvmps_fnv1a64(detail, strlen(detail));
    }
}

/* Build the full-field BLOCKED fact passed to the observer on a rejected
 * admission. Caller must have validated subject and cleared the fact. */
static void gate_build_reject_fact(const lv_gate *gate,
                                   const lv_gate_request *req,
                                   lv_reason safe_reason,
                                   const gate_fault_context *ctx,
                                   const char *where, lv_mono_time now,
                                   lv_fault_fact *fact) {
    memset(fact, 0, sizeof(*fact));
    fact->struct_size = (uint32_t)sizeof(*fact);
    fact->record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
    fact->flags = 0u;
    fact->mode = gate_mode_valid(req->mode)
                     ? req->mode
                     : (uint32_t)LV_MODE_RESTRICTED;
    fact->phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
    fact->reason = (uint32_t)safe_reason;
    fact->category = gate_fault_category(ctx, safe_reason);
    fact->effect_state = (uint32_t)LV_FAULT_EFFECT_NO;
    fact->default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    fact->actual_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    fact->fallback_used = 0u;
    fact->boot_generation = now.boot_generation;
    fact->occurred_at = now;
    fact->subject = req->actor;
    fact->domain = req->actor;
    /* task stays zero: the gate request does not name a task. */
    fact->execution_generation = req->actor.generation;
    if (lvmps_op_id_valid(req->op)) {
        fact->op = req->op;
    }
    fact->commit_ref = 0u; /* rejection is always pre-ticket */
    fact->affected_inflight = atomic_load_explicit(&gate->in_flight,
                                                   memory_order_relaxed);
    fact->affected_outbox = 0u;
    fact->affected_pending = 0u;
    if (ctx != NULL && ctx->hook != NULL) {
        const lv_gate_hook *hook = ctx->hook;
        if (hook->id_hash != 0u) {
            fact->disposition_plugin_id_hash = hook->id_hash;
            fact->disposition_plugin_version = hook->version;
            fact->disposition_plugin_path = hook->path_class;
            fact->disposition_plugin_api = LVMPS_GATE_HOOK_API_VERSION;
        }
        fact->evidence = ctx->evidence;
    }
    gate_fill_component(fact);
    gate_fill_detail(fact, where);
}

/* Build the full-field UNKNOWN fact for an UNKNOWN settlement from the M0
 * minimal record data already captured by finish. */
static void gate_build_unknown_fact(const lv_gate *gate,
                                    const lv_fault_record *src,
                                    lv_mono_time now, uint8_t *evbuf,
                                    lv_fault_fact *fact) {
    memset(fact, 0, sizeof(*fact));
    fact->struct_size = (uint32_t)sizeof(*fact);
    fact->record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
    fact->flags = 0u;
    fact->mode = src->mode;
    fact->phase = (uint32_t)LV_FAULT_PHASE_UNKNOWN;
    fact->reason = src->reason;
    fact->category = (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN;
    fact->effect_state = (uint32_t)LV_FAULT_EFFECT_UNKNOWN;
    fact->default_action = (uint32_t)LV_FAULT_ACTION_PENDING;
    fact->actual_action = (uint32_t)LV_FAULT_ACTION_PENDING;
    fact->fallback_used = 0u;
    fact->boot_generation = now.boot_generation;
    fact->occurred_at = now;
    fact->subject = src->subject;
    fact->domain = src->subject;
    fact->execution_generation = src->subject.generation;
    fact->op = src->op;
    fact->commit_ref = src->commit_ref;
    fact->affected_inflight = atomic_load_explicit(&gate->in_flight,
                                                   memory_order_relaxed);
    fact->affected_outbox = 0u;
    fact->affected_pending = 0u;
    gate_copy_evidence(&fact->evidence, &src->evidence, evbuf);
    gate_fill_component(fact);
    gate_fill_detail(fact, "lvmps_gate_finish");
}


static lv_err gate_run_hooks(lv_gate *gate, const lv_gate_request *req,
                             bool *out_slow_used, lv_reason *out_reason,
                             const char **out_where,
                             gate_fault_context *fault_ctx) {
    uint32_t i;
    bool slow_used = false;

    *out_slow_used = false;
    if ((gate->flags & LV_GATE_FLAG_STRICT_HOT) != 0u) {
        for (i = 0u; i < gate->max_hooks; ++i) {
            if (gate->hooks[i].used != 0u &&
                gate->hooks[i].hook.path_class ==
                    (uint32_t)LV_HOOK_PATH_SLOW) {
                *out_reason = LV_REASON_SLOW_PATH_DISALLOWED;
                *out_where = "lvmps_gate_admit.strict_hot";
                return LV_E_NOT_READY;
            }
        }
    }
    for (i = 0u; i < gate->max_hooks; ++i) {
        const lv_gate_hook *hook;
        lv_hook_decision dec;
        lv_err ret;

        if (gate->hooks[i].used == 0u) {
            continue;
        }
        hook = &gate->hooks[i].hook;
        if (hook->path_class == (uint32_t)LV_HOOK_PATH_SLOW) {
            slow_used = true;
            gate_note_slow_hook(gate);
        }
        memset(&dec, 0, sizeof(dec));
        dec.verdict = LV_TRI_UNDECIDABLE;
        dec.status = LV_OK;
        dec.reason = LV_REASON_NONE;
        ret = hook->evaluate(hook->ctx, req, &dec);
        if (ret != LV_OK) {
            *out_reason = gate_hook_reason(&dec, LV_REASON_INTERNAL);
            *out_where = "lvmps_gate_admit.hook";
            *out_slow_used = slow_used;
            gate_capture_hook(fault_ctx, hook, &dec);
            return ret;
        }
        if (dec.status != LV_OK) {
            *out_reason = gate_hook_reason(&dec, LV_REASON_INTERNAL);
            *out_where = "lvmps_gate_admit.hook";
            *out_slow_used = slow_used;
            gate_capture_hook(fault_ctx, hook, &dec);
            return dec.status;
        }
        if (!gate_tri_valid((uint32_t)dec.verdict)) {
            *out_reason = gate_hook_reason(&dec, LV_REASON_UNDECIDABLE);
            *out_where = "lvmps_gate_admit.hook_invalid";
            *out_slow_used = slow_used;
            gate_capture_hook(fault_ctx, hook, &dec);
            return LV_E_UNJUDGED;
        }
        if (dec.verdict == LV_TRI_PROBLEM) {
            *out_reason = gate_hook_reason(&dec, LV_REASON_OUT_OF_SCOPE);
            *out_where = "lvmps_gate_admit.hook_problem";
            *out_slow_used = slow_used;
            gate_capture_hook(fault_ctx, hook, &dec);
            return LV_E_OUT_OF_SCOPE;
        }
        if (dec.verdict == LV_TRI_UNDECIDABLE) {
            *out_reason = gate_hook_reason(&dec, LV_REASON_UNDECIDABLE);
            *out_where = "lvmps_gate_admit.hook_undecidable";
            *out_slow_used = slow_used;
            gate_capture_hook(fault_ctx, hook, &dec);
            return LV_E_UNJUDGED;
        }
    }
    *out_slow_used = slow_used;
    return LV_OK;
}

static void gate_note_fault_emit_failure(lv_gate *gate) {
    (void)atomic_fetch_add_explicit(&gate->fault_emit_failures, 1u,
                                    memory_order_relaxed);
}

/* Record a rejected admission: count it, hand the full-field BLOCKED fact to
 * the immutable observer outside all gate locks (containment is already fixed:
 * no ticket, no reservation), or append the explicit M0 minimal fallback with
 * MINIMAL_PROJECTION when the observer is absent/fails. Never turns the
 * rejection into success, never masks the original return code/reason, and
 * never lets an observer delete/suppress the fact. */
static lv_err gate_reject(lv_gate *gate, const lv_gate_request *req,
                          bool subject_valid, lv_err err, lv_reason reason,
                          const gate_fault_context *fault_ctx,
                          lv_diag *out_diag, const char *where) {
    uint32_t flags = 0u;
    lv_reason safe_reason = gate_reason_valid(reason) ? reason
                                                      : LV_REASON_INTERNAL;

    (void)atomic_fetch_add_explicit(&gate->rejected, 1u,
                                    memory_order_relaxed);
    if (subject_valid) {
        bool full_delivered = false;
        if (gate->has_fault_observer != 0u) {
            const lv_fault_observer *observer = &gate->fault_observer;
            lv_fault_fact full;
            lv_diag odiag;
            lv_mono_time now = gate_failure_now(gate);
            gate_build_reject_fact(gate, req, safe_reason, fault_ctx, where,
                                   now, &full);
            lvmps_diag_clear(&odiag);
            if (observer->observe(observer->ctx, &full, &odiag) == LV_OK) {
                gate_note_full_emit(gate);
                full_delivered = true;
            } else {
                gate_note_observer_failure(gate);
            }
        }
        if (!full_delivered) {
            lv_fault_record fact;
            lv_diag fdiag;
            lv_err ferr;
            memset(&fact, 0, sizeof(fact));
            fact.subject = req->actor;
            if (lvmps_op_id_valid(req->op)) {
                fact.op = req->op;
            }
            fact.mode = gate_mode_valid(req->mode)
                            ? req->mode
                            : (uint32_t)LV_MODE_RESTRICTED;
            fact.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
            fact.reason = (uint32_t)safe_reason;
            fact.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
            fact.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
            fact.flags = (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION;
            if (fault_ctx != NULL && fault_ctx->hook != NULL) {
                fact.evidence = fault_ctx->evidence;
            }
            lvmps_diag_clear(&fdiag);
            ferr = lvmps_fault_emit(gate->faults, &fact, &fdiag);
            flags |= LV_DIAG_FLAG_FALLBACK_USED;
            if (ferr != LV_OK) {
                flags |= LV_DIAG_FLAG_FAULT_UNRECORDED;
                gate_note_fault_emit_failure(gate);
                gate_note_minimal_emit_failure(gate);
            } else {
                gate_note_minimal_fallback(gate);
            }
        }
    }
    lvmps_mk_diag_set(out_diag, err, safe_reason, flags, LVMPS_GATE_COMPONENT,
                      where);
    return err;
}

/* ---------------------------------------------------------- ticket helpers */

static bool ticket_equal(const lv_ticket *a, const lv_ticket *b) {
    if (a->ticket_id != b->ticket_id || a->nonce != b->nonce) {
        return false;
    }
    if (a->cell.realm != b->cell.realm ||
        a->cell.instance != b->cell.instance ||
        a->cell.generation != b->cell.generation) {
        return false;
    }
    if (a->op.issuance_domain != b->op.issuance_domain ||
        a->op.boot_generation != b->op.boot_generation ||
        a->op.sequence != b->op.sequence) {
        return false;
    }
    if (a->versions.view_epoch != b->versions.view_epoch ||
        a->versions.service_gen != b->versions.service_gen ||
        a->versions.binding_gen != b->versions.binding_gen ||
        a->versions.task_gen != b->versions.task_gen ||
        a->versions.type_version != b->versions.type_version ||
        a->versions.auth_version != b->versions.auth_version ||
        a->versions.constraint_version != b->versions.constraint_version ||
        a->versions.disposal_version != b->versions.disposal_version) {
        return false;
    }
    if (a->issued_at.ns != b->issued_at.ns ||
        a->issued_at.boot_generation != b->issued_at.boot_generation ||
        a->deadline.ns != b->deadline.ns ||
        a->deadline.boot_generation != b->deadline.boot_generation) {
        return false;
    }
    return a->reserved_units == b->reserved_units && a->mode == b->mode &&
           a->effect_kind == b->effect_kind && a->flags == b->flags &&
           a->reserved == b->reserved;
}

static bool finish_report_valid(const lv_finish_report *r) {
    if (r->outcome > (uint32_t)LV_FINISH_UNKNOWN || r->flags != 0u ||
        r->reserved != 0u) {
        return false;
    }
    if (r->evidence.kind > (uint32_t)LV_EVIDENCE_DISPOSAL) {
        return false;
    }
    if (r->evidence.len > 0u && r->evidence.data == NULL) {
        return false;
    }
    return true;
}

static uint64_t finish_report_digest(const lv_finish_report *r) {
    if (r->evidence.data == NULL && r->evidence.len == 0u) {
        return lvmps_fnv1a64(NULL, 0u);
    }
    return lvmps_fnv1a64(r->evidence.data, r->evidence.len);
}

static bool finish_report_equals(const lv_gate_ticket_slot *slot,
                                 const lv_finish_report *r, uint64_t digest) {
    return slot->report_outcome == r->outcome &&
           slot->report_flags == r->flags &&
           slot->report_target_status == r->target_status &&
           slot->report_disposition_ref == r->disposition_ref &&
           slot->report_evidence_kind == r->evidence.kind &&
           slot->report_evidence_version == r->evidence.version &&
           slot->report_evidence_flags == r->evidence.flags &&
           slot->report_evidence_reserved == r->evidence.reserved &&
           slot->report_evidence_len == (uint64_t)r->evidence.len &&
           slot->report_evidence_digest == digest;
}

static void gate_stats_dec_clamped(_Atomic uint64_t *counter, uint64_t sub) {
    for (;;) {
        uint64_t cur = atomic_load_explicit(counter, memory_order_relaxed);
        uint64_t next = cur >= sub ? cur - sub : 0u;
        if (atomic_compare_exchange_weak_explicit(counter, &cur, next,
                                                  memory_order_relaxed,
                                                  memory_order_relaxed)) {
            return;
        }
    }
}

/* ------------------------------------------------------------------ create */

lv_err lvmps_gate_create(const lv_gate_config *cfg, lv_gate **out) {
    lv_gate *gate = NULL;
    void *mem = NULL;
    lv_err err;
    uint64_t boot_gen;
    size_t hooks_bytes;
    size_t tickets_bytes;
    uint32_t i;

    if (out != NULL) {
        *out = NULL;
    }
    if (cfg == NULL || out == NULL || cfg->arena == NULL ||
        cfg->handles == NULL || cfg->cells == NULL || cfg->faults == NULL ||
        cfg->issuance_domain == 0u || cfg->max_tickets < 1u ||
        (cfg->required_hook_kinds & ~(uint32_t)LV_GATE_REQUIRE_MASK) != 0u ||
        (cfg->flags & (uint32_t)LV_GATE_FLAG_RESERVED_MASK) != 0u) {
        return LV_E_INTERNAL;
    }
    /* M10 C1: a non-NULL observer is validated once at create. NULL is legal
     * and selects the explicit minimal fallback. There is no setter/remove
     * API; the pointer is immutable for the gate lifetime. */
    if (cfg->fault_observer != NULL &&
        (cfg->fault_observer->api_version !=
             (uint32_t)LVMPS_FAULT_OBSERVER_API_VERSION ||
         cfg->fault_observer->struct_size !=
             (uint32_t)sizeof(lv_fault_observer) ||
         cfg->fault_observer->observe == NULL)) {
        return LV_E_INTERNAL;
    }
    boot_gen = lvmps_boot_generation();
    if (boot_gen == 0u) {
        return LV_E_INTERNAL;
    }
    hooks_bytes = (size_t)cfg->max_hooks * sizeof(lv_gate_hook_slot);
    if (cfg->max_hooks > 0u &&
        hooks_bytes / sizeof(lv_gate_hook_slot) != (size_t)cfg->max_hooks) {
        return LV_E_ARENA_FULL;
    }
    tickets_bytes = (size_t)cfg->max_tickets * sizeof(lv_gate_ticket_slot);
    if (tickets_bytes / sizeof(lv_gate_ticket_slot) !=
        (size_t)cfg->max_tickets) {
        return LV_E_ARENA_FULL;
    }

    err = lvmps_arena_alloc(cfg->arena, sizeof(*gate), 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    gate = (lv_gate *)mem;
    memset(gate, 0, sizeof(*gate));

    if (cfg->max_hooks > 0u) {
        mem = NULL;
        err = lvmps_arena_alloc(cfg->arena, hooks_bytes, 8u, &mem);
        if (err != LV_OK) {
            return err;
        }
        gate->hooks = (lv_gate_hook_slot *)mem;
        memset(gate->hooks, 0, hooks_bytes);
    }
    mem = NULL;
    err = lvmps_arena_alloc(cfg->arena, tickets_bytes, 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    gate->tickets = (lv_gate_ticket_slot *)mem;
    memset(gate->tickets, 0, tickets_bytes);
    for (i = 0u; i < cfg->max_tickets; ++i) {
        atomic_init(&gate->tickets[i].state, GATE_TICKET_FREE);
    }

    atomic_flag_clear(&gate->lock);
    gate->arena = cfg->arena;
    gate->handles = cfg->handles;
    gate->cells = cfg->cells;
    gate->faults = cfg->faults;
    gate->issuance_domain = cfg->issuance_domain;
    gate->boot_generation = boot_gen;
    gate->max_hooks = cfg->max_hooks;
    gate->max_tickets = cfg->max_tickets;
    gate->required_hook_kinds = cfg->required_hook_kinds;
    gate->flags = cfg->flags;
    gate->hook_count = 0u;
    if (cfg->fault_observer != NULL) {
        gate->fault_observer = *cfg->fault_observer;
        gate->has_fault_observer = 1u;
    } else {
        gate->has_fault_observer = 0u;
    }
    atomic_init(&gate->admission_started, GATE_ADMISSION_OPEN);
    atomic_init(&gate->versions, NULL);
    atomic_init(&gate->ticket_seq, 0u);
    atomic_init(&gate->op_seq, 0u);
    atomic_init(&gate->clock_floor_ns, 0u);
    atomic_init(&gate->admitted, 0u);
    atomic_init(&gate->rejected, 0u);
    atomic_init(&gate->finished, 0u);
    atomic_init(&gate->callbacks_invoked, 0u);
    atomic_init(&gate->slow_hook_calls, 0u);
    atomic_init(&gate->fault_emit_failures, 0u);
    atomic_init(&gate->in_flight, 0u);
    atomic_init(&gate->reserved_units, 0u);
    atomic_init(&gate->fault_full_emits, 0u);
    atomic_init(&gate->fault_minimal_fallbacks, 0u);
    atomic_init(&gate->fault_observer_failures, 0u);
    atomic_init(&gate->fault_minimal_emit_failures, 0u);
    *out = gate;
    return LV_OK;
}

/* ------------------------------------------------------------------- hooks */

lv_err lvmps_gate_add_hook(lv_gate *gate, const lv_gate_hook *hook,
                           lv_diag *out_diag) {
    uint32_t i;
    uint64_t expected_hash;
    size_t id_len;
    lv_err err = LV_OK;
    uint32_t expected;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (gate == NULL || hook == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        return LV_E_INTERNAL;
    }
    gate_spin_lock(&gate->lock);
    if (atomic_load_explicit(&gate->admission_started,
                             memory_order_relaxed) != GATE_ADMISSION_OPEN) {
        gate_spin_unlock(&gate->lock);
        lvmps_mk_diag_set(out_diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        return LV_E_NOT_READY;
    }
    if (hook->api_version != LVMPS_GATE_HOOK_API_VERSION) {
        err = LV_E_TYPE_MISMATCH;
        lvmps_mk_diag_set(out_diag, err, LV_REASON_ABI_INCOMPATIBLE, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        gate_spin_unlock(&gate->lock);
        return err;
    }
    if (hook->kind == 0u || !gate_hook_kind_valid(hook->kind) ||
        !gate_path_class_valid(hook->path_class) || hook->flags != 0u ||
        hook->id == NULL || hook->id[0] == '\0' || hook->evaluate == NULL) {
        err = LV_E_INTERNAL;
        lvmps_mk_diag_set(out_diag, err, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        gate_spin_unlock(&gate->lock);
        return err;
    }
    id_len = strlen(hook->id);
    expected_hash = lvmps_fnv1a64(hook->id, id_len);
    if (hook->id_hash != expected_hash) {
        err = LV_E_TYPE_MISMATCH;
        lvmps_mk_diag_set(out_diag, err, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        gate_spin_unlock(&gate->lock);
        return err;
    }
    for (i = 0u; i < gate->max_hooks; ++i) {
        if (gate->hooks[i].used != 0u &&
            gate->hooks[i].hook.id_hash == hook->id_hash) {
            err = LV_E_TYPE_MISMATCH;
            lvmps_mk_diag_set(out_diag, err, LV_REASON_INTERNAL, 0u,
                              LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
            gate_spin_unlock(&gate->lock);
            return err;
        }
    }
    if (gate->hook_count >= gate->max_hooks) {
        err = LV_E_ARENA_FULL;
        lvmps_mk_diag_set(out_diag, err, LV_REASON_CAPACITY, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        gate_spin_unlock(&gate->lock);
        return err;
    }
    /* Claim the open->writer transition; an admission racing us has either
     * already sealed the table (CAS fails -> NOT_READY) or will observe our
     * writer state and wait on gate->lock in gate_begin_admission. */
    expected = GATE_ADMISSION_OPEN;
    if (!atomic_compare_exchange_strong_explicit(
            &gate->admission_started, &expected, GATE_ADMISSION_WRITER,
            memory_order_acq_rel, memory_order_acquire)) {
        gate_spin_unlock(&gate->lock);
        lvmps_mk_diag_set(out_diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        return LV_E_NOT_READY;
    }
    for (i = 0u; i < gate->max_hooks; ++i) {
        if (gate->hooks[i].used == 0u) {
            gate->hooks[i].hook = *hook;
            gate->hooks[i].used = 1u;
            gate->hook_count += 1u;
            break;
        }
    }
    atomic_store_explicit(&gate->admission_started, GATE_ADMISSION_OPEN,
                          memory_order_release);
    gate_spin_unlock(&gate->lock);
    lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u,
                      LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
    return LV_OK;
}

/* ---------------------------------------------------------------- versions */

lv_err lvmps_gate_set_versions(lv_gate *gate, const lv_cell_id *cell,
                               const lv_gate_versions *versions,
                               lv_diag *out_diag) {
    lv_gate_version_node *node;
    lv_cell_info info;
    void *mem = NULL;
    lv_err err;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (gate == NULL || cell == NULL || versions == NULL ||
        !lvmps_cell_id_valid(*cell) || !gate_versions_bound(versions)) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_set_versions");
        return LV_E_INTERNAL;
    }
    err = lvmps_cell_core_get(gate->cells, cell, &info);
    if (err != LV_OK) {
        lvmps_mk_diag_set(out_diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          0u, LVMPS_GATE_COMPONENT,
                          "lvmps_gate_set_versions");
        return err;
    }
    gate_spin_lock(&gate->lock);
    node = gate_find_version_locked(gate, cell);
    if (node != NULL) {
        uint32_t seq = atomic_load_explicit(&node->seq, memory_order_relaxed);
        atomic_store_explicit(&node->seq, seq + 1u, memory_order_relaxed);
        atomic_thread_fence(memory_order_release);
        atomic_store_explicit(&node->view_epoch, versions->view_epoch,
                              memory_order_relaxed);
        atomic_store_explicit(&node->service_gen, versions->service_gen,
                              memory_order_relaxed);
        atomic_store_explicit(&node->binding_gen, versions->binding_gen,
                              memory_order_relaxed);
        atomic_store_explicit(&node->task_gen, versions->task_gen,
                              memory_order_relaxed);
        atomic_store_explicit(&node->type_version, versions->type_version,
                              memory_order_relaxed);
        atomic_store_explicit(&node->auth_version, versions->auth_version,
                              memory_order_relaxed);
        atomic_store_explicit(&node->constraint_version,
                              versions->constraint_version,
                              memory_order_relaxed);
        atomic_store_explicit(&node->disposal_version,
                              versions->disposal_version,
                              memory_order_relaxed);
        atomic_store_explicit(&node->seq, seq + 2u, memory_order_release);
    } else {
        lv_gate_version_node *head;
        err = lvmps_arena_alloc(gate->arena, sizeof(*node), 8u, &mem);
        if (err != LV_OK) {
            gate_spin_unlock(&gate->lock);
            lvmps_mk_diag_set(out_diag, err, LV_REASON_CAPACITY, 0u,
                              LVMPS_GATE_COMPONENT,
                              "lvmps_gate_set_versions");
            return err;
        }
        node = (lv_gate_version_node *)mem;
        memset(node, 0, sizeof(*node));
        node->cell = *cell;
        atomic_init(&node->seq, 0u);
        atomic_init(&node->view_epoch, versions->view_epoch);
        atomic_init(&node->service_gen, versions->service_gen);
        atomic_init(&node->binding_gen, versions->binding_gen);
        atomic_init(&node->task_gen, versions->task_gen);
        atomic_init(&node->type_version, versions->type_version);
        atomic_init(&node->auth_version, versions->auth_version);
        atomic_init(&node->constraint_version, versions->constraint_version);
        atomic_init(&node->disposal_version, versions->disposal_version);
        head = atomic_load_explicit(&gate->versions, memory_order_relaxed);
        atomic_init(&node->next, head);
        atomic_store_explicit(&gate->versions, node, memory_order_release);
    }
    gate_spin_unlock(&gate->lock);
    lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u,
                      LVMPS_GATE_COMPONENT, "lvmps_gate_set_versions");
    return LV_OK;
}


/* M10 WP-08: unlink one Cell's version tuple (internal, control plane only).
 * Used when a failed assembly attempt must not leave any published tuple and
 * there was no previous version to restore. Idempotent when absent. */
lv_err lvmps_gate_clear_versions(lv_gate *gate, const lv_cell_id *cell,
                                 lv_diag *out_diag) {
    lv_gate_version_node *prev = NULL;
    lv_gate_version_node *cur;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (gate == NULL || cell == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_clear_versions");
        return LV_E_INTERNAL;
    }
    gate_spin_lock(&gate->lock);
    cur = atomic_load_explicit(&gate->versions, memory_order_acquire);
    while (cur != NULL) {
        lv_gate_version_node *next =
            atomic_load_explicit(&cur->next, memory_order_relaxed);
        if (cur->cell.realm == cell->realm &&
            cur->cell.instance == cell->instance &&
            cur->cell.generation == cell->generation) {
            if (prev == NULL) {
                atomic_store_explicit(&gate->versions, next,
                                      memory_order_release);
            } else {
                atomic_store_explicit(&prev->next, next, memory_order_release);
            }
            break;
        }
        prev = cur;
        cur = next;
    }
    gate_spin_unlock(&gate->lock);
    lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u,
                      LVMPS_GATE_COMPONENT, "lvmps_gate_clear_versions");
    return LV_OK;
}

lv_err lvmps_gate_get_versions(const lv_gate *gate, const lv_cell_id *cell,
                               lv_gate_versions *out, lv_diag *out_diag) {
    lv_gate *mutable_gate = (lv_gate *)gate;
    const lv_gate_version_node *node;
    lv_gate_versions snapshot;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (gate == NULL || cell == NULL || out == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_get_versions");
        return LV_E_INTERNAL;
    }
    if (gate_spin_lock(&mutable_gate->lock) != 0) {
        return LV_E_INTERNAL;
    }
    node = gate_find_version_locked(mutable_gate, cell);
    if (node == NULL) {
        (void)gate_spin_unlock(&mutable_gate->lock);
        lvmps_mk_diag_set(out_diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_get_versions");
        return LV_E_NOT_READY;
    }
    if (!gate_read_version_node(node, &snapshot)) {
        (void)gate_spin_unlock(&mutable_gate->lock);
        lvmps_mk_diag_set(out_diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_get_versions");
        return LV_E_NOT_READY;
    }
    *out = snapshot;
    (void)gate_spin_unlock(&mutable_gate->lock);
    lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u,
                      LVMPS_GATE_COMPONENT, "lvmps_gate_get_versions");
    return LV_OK;
}

/* ------------------------------------------------------------------ op id */

lv_err lvmps_gate_op_id(lv_gate *gate, lv_op_id *out) {
    lv_op_id id;
    uint64_t seq;
    uint64_t cur;

    if (gate == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    for (;;) {
        cur = atomic_load_explicit(&gate->op_seq, memory_order_relaxed);
        seq = cur + 1u;
        if (seq == 0u) {
            seq = 1u;
        }
        if (atomic_compare_exchange_weak_explicit(
                &gate->op_seq, &cur, seq, memory_order_acq_rel,
                memory_order_relaxed)) {
            break;
        }
    }
    id.issuance_domain = gate->issuance_domain;
    id.boot_generation = gate->boot_generation;
    id.sequence = seq;
    *out = id;
    return LV_OK;
}

/* ------------------------------------------------------------------- admit */

lv_err lvmps_gate_admit(lv_gate *gate, const lv_gate_request *request,
                        lv_ticket *out_ticket, lv_diag *out_diag) {
    lv_gate_request req;
    lv_err err = LV_E_INTERNAL;
    lv_reason reason = LV_REASON_NONE;
    const char *where = "lvmps_gate_admit";
    bool subject_valid = false;
    bool slow_used = false;
    uint32_t actor_mode = 0u;
    lv_mono_time now;
    lv_gate_ticket_slot *slot = NULL;
    lv_ticket ticket;
    uint64_t ticket_id = 0u;
    gate_fault_context fault_ctx;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (out_ticket != NULL) {
        memset(out_ticket, 0, sizeof(*out_ticket));
    }
    if (gate == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, where);
        return LV_E_INTERNAL;
    }
    gate_begin_admission(gate);
    if (request == NULL || out_ticket == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, where);
        return LV_E_INTERNAL;
    }

    req = *request;
    subject_valid = lvmps_cell_id_valid(req.actor);
    gate_fault_context_reset(&fault_ctx);

    /* 1. structural validation */
    if (req.flags != 0u || req.reserved != 0u ||
        !lvmps_op_id_valid(req.op) || !subject_valid ||
        !gate_mode_valid(req.mode) || !gate_effect_valid(req.effect_kind)) {
        err = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        where = "lvmps_gate_admit.struct";
        goto reject;
    }
    if (!gate_versions_bound(&req.versions)) {
        err = LV_E_NOT_READY;
        reason = LV_REASON_VERSION_MISMATCH;
        where = "lvmps_gate_admit.versions_incomplete";
        goto reject;
    }

    /* 2. actor and ancestor liveness (lock-free snapshots) */
    err = lvmps_cell_internal_check_admit(gate->cells, &req.actor,
                                          &actor_mode);
    if (err != LV_OK) {
        reason = gate_state_reason(err);
        where = "lvmps_gate_admit.cell";
        goto reject;
    }

    /* 3. version binding (installed and exactly matching, seqlock read) */
    err = gate_check_versions(gate, &req, &reason);
    if (err != LV_OK) {
        where = "lvmps_gate_admit.versions";
        goto reject;
    }

    /* 4. deadline pre-check using the monotonic lower bound. Every request
     * already expired at the last observed commit time is rejected before
     * any hook runs; the exact check happens at commit with a fresh clock
     * read, so a lease that expires while hooks run is still rejected. */
    if (req.deadline.boot_generation != gate->boot_generation ||
        req.deadline.ns == 0u) {
        err = LV_E_LEASE_EXPIRED;
        reason = LV_REASON_LEASE_EXPIRED;
        where = "lvmps_gate_admit.deadline";
        goto reject;
    }
    {
        uint64_t floor = atomic_load_explicit(&gate->clock_floor_ns,
                                              memory_order_acquire);
        if (floor != 0u && req.deadline.ns <= floor) {
            err = LV_E_LEASE_EXPIRED;
            reason = LV_REASON_LEASE_EXPIRED;
            where = "lvmps_gate_admit.deadline";
            goto reject;
        }
    }

    /* 5. target handle resolve + mode check (no mode laundering) */
    err = gate_check_target(gate, &req, actor_mode, &reason);
    if (err != LV_OK) {
        where = "lvmps_gate_admit.target";
        goto reject;
    }

    /* 6. effect/disposal presence + required hook availability */
    err = gate_check_effect_hooks(gate, &req, &reason);
    if (err != LV_OK) {
        where = "lvmps_gate_admit.effect";
        goto reject;
    }

    /* 7. hooks, outside every gate lock */
    err = gate_run_hooks(gate, &req, &slow_used, &reason, &where,
                         &fault_ctx);
    if (err != LV_OK) {
        goto reject;
    }

    /* 8. commit: lock-free revalidation, reservation and ticket issue */
    err = gate_check_versions(gate, &req, &reason);
    if (err != LV_OK) {
        where = "lvmps_gate_admit.commit_versions";
        goto reject;
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        err = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        where = "lvmps_gate_admit.commit_clock";
        goto reject;
    }
    {
        uint64_t old = atomic_load_explicit(&gate->clock_floor_ns,
                                            memory_order_relaxed);
        while (now.ns > old &&
               !atomic_compare_exchange_weak_explicit(
                   &gate->clock_floor_ns, &old, now.ns, memory_order_release,
                   memory_order_relaxed)) {
        }
    }
    err = gate_check_deadline(&now, &req.deadline);
    if (err != LV_OK) {
        reason = LV_REASON_LEASE_EXPIRED;
        where = "lvmps_gate_admit.commit_deadline";
        goto reject;
    }
    err = gate_check_target(gate, &req, actor_mode, &reason);
    if (err != LV_OK) {
        where = "lvmps_gate_admit.commit_target";
        goto reject;
    }
    err = gate_check_effect_hooks(gate, &req, &reason);
    if (err != LV_OK) {
        where = "lvmps_gate_admit.commit_effect";
        goto reject;
    }
    if (atomic_load_explicit(&gate->ticket_seq, memory_order_relaxed) >=
        (uint64_t)gate->max_tickets) {
        err = LV_E_POOL_FULL;
        reason = LV_REASON_CAPACITY;
        where = "lvmps_gate_admit.commit_tickets";
        goto reject;
    }
    err = lvmps_cell_internal_reserve(gate->cells, &req.actor,
                                      req.reserved_units, &actor_mode);
    if (err != LV_OK) {
        reason = gate_state_reason(err);
        where = "lvmps_gate_admit.commit_reserve";
        goto reject;
    }
    {
        bool allocated = false;
        for (;;) {
            uint64_t cur = atomic_load_explicit(&gate->ticket_seq,
                                                memory_order_relaxed);
            if (cur >= (uint64_t)gate->max_tickets) {
                break;
            }
            if (atomic_compare_exchange_weak_explicit(
                    &gate->ticket_seq, &cur, cur + 1u, memory_order_acq_rel,
                    memory_order_relaxed)) {
                ticket_id = cur + 1u;
                allocated = true;
                break;
            }
        }
        if (!allocated) {
            (void)lvmps_cell_internal_release(gate->cells, &req.actor,
                                              req.reserved_units);
            err = LV_E_POOL_FULL;
            reason = LV_REASON_CAPACITY;
            where = "lvmps_gate_admit.commit_tickets";
            goto reject;
        }
    }
    slot = &gate->tickets[ticket_id - 1u];
    if (atomic_load_explicit(&slot->state, memory_order_relaxed) !=
        GATE_TICKET_FREE) {
        (void)lvmps_cell_internal_release(gate->cells, &req.actor,
                                          req.reserved_units);
        err = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        where = "lvmps_gate_admit.commit_slot";
        goto reject;
    }

    memset(&ticket, 0, sizeof(ticket));
    {
        uint64_t nonce = lvmps_fnv1a64(&ticket_id, sizeof(ticket_id)) ^
                         (gate->issuance_domain * 0x9E3779B97F4A7C15ULL) ^
                         gate->boot_generation;
        if (nonce == 0u) {
            nonce = 1u;
        }
        ticket.ticket_id = ticket_id;
        ticket.nonce = nonce;
    }
    ticket.cell = req.actor;
    ticket.op = req.op;
    ticket.versions = req.versions;
    ticket.issued_at = now;
    ticket.deadline = req.deadline;
    ticket.reserved_units = req.reserved_units;
    ticket.mode = req.mode;
    ticket.effect_kind = req.effect_kind;
    ticket.flags = slow_used ? (uint32_t)LV_TICKET_FLAG_SLOW_HOOK_USED : 0u;
    ticket.reserved = 0u;

    slot->ticket = ticket;
    atomic_store_explicit(&slot->state, GATE_TICKET_OUTSTANDING,
                          memory_order_release);
    (void)atomic_fetch_add_explicit(&gate->admitted, 1u,
                                    memory_order_relaxed);
    (void)atomic_fetch_add_explicit(&gate->in_flight, 1u,
                                    memory_order_relaxed);
    (void)atomic_fetch_add_explicit(&gate->reserved_units,
                                    req.reserved_units, memory_order_relaxed);

    *out_ticket = ticket;
    lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u, LVMPS_GATE_COMPONENT,
                      where);
    return LV_OK;

reject:
    return gate_reject(gate, &req, subject_valid, err, reason, &fault_ctx,
                        out_diag, where);
}

/* ------------------------------------------------------------------ finish */

lv_err lvmps_gate_finish(lv_gate *gate, const lv_ticket *ticket,
                         const lv_finish_report *report, lv_diag *out_diag) {
    lv_gate_ticket_slot *slot = NULL;
    lv_fault_record unknown_fact;
    bool unknown_fact_pending = false;
    uint32_t flags = 0u;
    uint64_t digest;
    uint64_t ticket_id;
    lv_err err;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (gate == NULL || ticket == NULL || report == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_finish");
        return LV_E_INTERNAL;
    }
    if (!finish_report_valid(report)) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_finish.report");
        return LV_E_INTERNAL;
    }
    digest = finish_report_digest(report);
    ticket_id = ticket->ticket_id;
    if (ticket_id == 0u || ticket_id > (uint64_t)gate->max_tickets) {
        lvmps_mk_diag_set(out_diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          0u, LVMPS_GATE_COMPONENT, "lvmps_gate_finish");
        return LV_E_STALE_HANDLE;
    }
    slot = &gate->tickets[ticket_id - 1u];

    for (;;) {
        uint32_t st = atomic_load_explicit(&slot->state,
                                           memory_order_acquire);
        if (st == GATE_TICKET_OUTSTANDING) {
            uint32_t expected = GATE_TICKET_OUTSTANDING;
            if (!ticket_equal(&slot->ticket, ticket)) {
                lvmps_mk_diag_set(out_diag, LV_E_STALE_HANDLE,
                                  LV_REASON_HANDLE_STALE, 0u,
                                  LVMPS_GATE_COMPONENT, "lvmps_gate_finish");
                return LV_E_STALE_HANDLE;
            }
            if (atomic_compare_exchange_strong_explicit(
                    &slot->state, &expected, GATE_TICKET_SETTLING,
                    memory_order_acq_rel, memory_order_acquire)) {
                /* Winner: settle exactly once. */
                if (report->outcome == (uint32_t)LV_FINISH_UNKNOWN) {
                    memset(&unknown_fact, 0, sizeof(unknown_fact));
                    unknown_fact.subject = slot->ticket.cell;
                    unknown_fact.op = slot->ticket.op;
                    unknown_fact.commit_ref = slot->ticket.ticket_id;
                    unknown_fact.mode = slot->ticket.mode;
                    unknown_fact.phase = (uint32_t)LV_FAULT_PHASE_UNKNOWN;
                    unknown_fact.reason = (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
                    unknown_fact.default_disposition =
                        (uint32_t)LV_FAULT_DISPOSITION_REPORT;
                    unknown_fact.actual_disposition =
                        (uint32_t)LV_FAULT_DISPOSITION_REPORT;
                    unknown_fact.evidence.kind = report->evidence.kind;
                    unknown_fact.evidence.version = report->evidence.version;
                    unknown_fact.evidence.flags = report->evidence.flags;
                    unknown_fact.evidence.data = report->evidence.data;
                    unknown_fact.evidence.len = report->evidence.len;
                    if (unknown_fact.evidence.len >
                        (size_t)LVMPS_FAULT_EVIDENCE_MAX) {
                        unknown_fact.evidence.len =
                            (size_t)LVMPS_FAULT_EVIDENCE_MAX;
                    }
                    unknown_fact_pending = true;
                }
                (void)lvmps_cell_internal_release(
                    gate->cells, &slot->ticket.cell,
                    slot->ticket.reserved_units);
                slot->report_outcome = report->outcome;
                slot->report_flags = report->flags;
                slot->report_target_status = report->target_status;
                slot->report_disposition_ref = report->disposition_ref;
                slot->report_evidence_kind = report->evidence.kind;
                slot->report_evidence_version = report->evidence.version;
                slot->report_evidence_flags = report->evidence.flags;
                slot->report_evidence_reserved = report->evidence.reserved;
                slot->report_evidence_len = (uint64_t)report->evidence.len;
                slot->report_evidence_digest = digest;
                (void)atomic_fetch_add_explicit(&gate->finished, 1u,
                                                memory_order_relaxed);
                gate_stats_dec_clamped(&gate->in_flight, 1u);
                gate_stats_dec_clamped(&gate->reserved_units,
                                       slot->ticket.reserved_units);
                atomic_store_explicit(&slot->state, GATE_TICKET_SETTLED,
                                      memory_order_release);
                break;
            }
            continue; /* state changed under us: re-read */
        }
        if (st == GATE_TICKET_SETTLED) {
            bool same;
            if (!ticket_equal(&slot->ticket, ticket)) {
                lvmps_mk_diag_set(out_diag, LV_E_STALE_HANDLE,
                                  LV_REASON_HANDLE_STALE, 0u,
                                  LVMPS_GATE_COMPONENT, "lvmps_gate_finish");
                return LV_E_STALE_HANDLE;
            }
            same = finish_report_equals(slot, report, digest);
            if (same) {
                lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u,
                                  LVMPS_GATE_COMPONENT, "lvmps_gate_finish");
                return LV_OK;
            }
            lvmps_mk_diag_set(out_diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_FINISH_CONFLICT, 0u,
                              LVMPS_GATE_COMPONENT,
                              "lvmps_gate_finish.conflict");
            return LV_E_TYPE_MISMATCH;
        }
        if (st == GATE_TICKET_SETTLING) {
            gate_cpu_relax();
            continue;
        }
        /* FREE or corrupt state: no such ticket was issued here. */
        lvmps_mk_diag_set(out_diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          0u, LVMPS_GATE_COMPONENT, "lvmps_gate_finish");
        return LV_E_STALE_HANDLE;
    }

    if (unknown_fact_pending) {
        bool full_delivered = false;
        if (gate->has_fault_observer != 0u) {
            lv_fault_fact full;
            uint8_t evbuf[LVMPS_FAULT_EVIDENCE_MAX];
            lv_diag odiag;
            lv_mono_time now = gate_failure_now(gate);
            gate_build_unknown_fact(gate, &unknown_fact, now, evbuf, &full);
            lvmps_diag_clear(&odiag);
            if (gate->fault_observer.observe(gate->fault_observer.ctx,
                                             &full, &odiag) == LV_OK) {
                gate_note_full_emit(gate);
                full_delivered = true;
            } else {
                gate_note_observer_failure(gate);
            }
        }
        if (!full_delivered) {
            lv_diag fdiag;
            unknown_fact.flags =
                (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION;
            lvmps_diag_clear(&fdiag);
            err = lvmps_fault_emit(gate->faults, &unknown_fact, &fdiag);
            flags |= LV_DIAG_FLAG_FALLBACK_USED;
            if (err != LV_OK) {
                flags |= LV_DIAG_FLAG_FAULT_UNRECORDED;
                gate_note_fault_emit_failure(gate);
                gate_note_minimal_emit_failure(gate);
            } else {
                gate_note_minimal_fallback(gate);
            }
        }
    }
    lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, flags,
                      LVMPS_GATE_COMPONENT, "lvmps_gate_finish");
    return LV_OK;
}

/* ------------------------------------------------------------------ invoke */

lv_err lvmps_gate_invoke(lv_gate *gate, const lv_gate_request *request,
                         lv_gate_target_fn target, void *ctx,
                         lv_finish_report *out_report, lv_diag *out_diag) {
    lv_ticket ticket;
    lv_finish_report report;
    lv_err aerr;
    lv_err terr;
    lv_err ferr;

    if (out_report != NULL) {
        memset(out_report, 0, sizeof(*out_report));
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (gate == NULL || request == NULL || target == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_invoke");
        return LV_E_INTERNAL;
    }
    aerr = lvmps_gate_admit(gate, request, &ticket, out_diag);
    if (aerr != LV_OK) {
        /* Rejected admission: target is never invoked and out_report stays
         * zeroed (outcome NOT_PERFORMED). */
        return aerr;
    }

    (void)atomic_fetch_add_explicit(&gate->callbacks_invoked, 1u,
                                    memory_order_relaxed);
    memset(&report, 0, sizeof(report));
    report.outcome = (uint32_t)LV_FINISH_UNKNOWN;
    report.target_status = LV_OK;
    terr = target(ctx, &ticket, request, &report);
    if (out_report != NULL) {
        *out_report = report;
    }
    ferr = lvmps_gate_finish(gate, &ticket, &report, out_diag);
    if (ferr != LV_OK) {
        return ferr;
    }
    if (terr != LV_OK) {
        if (out_diag != NULL && out_diag->status == LV_OK) {
            out_diag->status = terr;
        }
        return terr;
    }
    return LV_OK;
}

/* ------------------------------------------------------------------- stats */

lv_err lvmps_gate_stats(const lv_gate *gate, lv_gate_stats *out) {
    if (gate == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    out->admitted = atomic_load_explicit(&gate->admitted,
                                         memory_order_relaxed);
    out->rejected = atomic_load_explicit(&gate->rejected,
                                         memory_order_relaxed);
    out->finished = atomic_load_explicit(&gate->finished,
                                         memory_order_relaxed);
    out->callbacks_invoked = atomic_load_explicit(&gate->callbacks_invoked,
                                                  memory_order_relaxed);
    out->slow_hook_calls = atomic_load_explicit(&gate->slow_hook_calls,
                                                memory_order_relaxed);
    out->fault_emit_failures = atomic_load_explicit(
        &gate->fault_emit_failures, memory_order_relaxed);
    out->in_flight = atomic_load_explicit(&gate->in_flight,
                                          memory_order_relaxed);
    out->reserved_units = atomic_load_explicit(&gate->reserved_units,
                                               memory_order_relaxed);
    out->fault_full_emits = atomic_load_explicit(&gate->fault_full_emits,
                                                 memory_order_relaxed);
    out->fault_minimal_fallbacks = atomic_load_explicit(
        &gate->fault_minimal_fallbacks, memory_order_relaxed);
    out->fault_observer_failures = atomic_load_explicit(
        &gate->fault_observer_failures, memory_order_relaxed);
    out->fault_minimal_emit_failures = atomic_load_explicit(
        &gate->fault_minimal_emit_failures, memory_order_relaxed);
    return LV_OK;
}

/* -------------------------------------------------- internal read-only flags
 * M4 addendum (task-43): the authorization host reads the immutable deployment
 * flags to reject slow provider bindings under strict-hot. Configuration is
 * fixed at gate creation, so this read needs no lock and changes no gate
 * behaviour. */

uint32_t lvmps_gate_internal_flags(const lv_gate *gate) {
    return gate == NULL ? 0u : gate->flags;
}

/* lv-MPS v1.11 invocation gate: admission, one-time ticket, settlement.
 *
 * Pipeline (see kernel/gate.h):
 *   structural validation -> actor/ancestor liveness -> version binding ->
 *   deadline -> target handle + mode -> effect/disposal + hook presence ->
 *   hooks (outside any gate lock) -> commit (short critical section:
 *   revalidate, reserve quota/in-flight, issue one-time ticket) ->
 *   target callback (invoke, outside locks) -> finish (settle, idempotent).
 *
 * Locks: gate->lock protects the ticket table, version bindings, hook
 * registration phase and counters. CellCore locking happens under gate->lock
 * in commit/settle (fixed order gate -> cell; CellCore never calls the gate).
 * No hook, target callback or plugin code is invoked with gate->lock held.
 * Hook/target reentrancy therefore creates a fresh linearization point.
 *
 * Fault facts: every rejected admission with a valid subject cell appends a
 * BLOCKED/BLOCK fact; if the fault log is full the rejection still fails
 * closed, out_diag carries LV_DIAG_FLAG_FAULT_UNRECORDED and
 * stats.fault_emit_failures increments. An UNKNOWN settlement appends an
 * UNKNOWN-phase fact; failure to record is flagged the same way while the
 * settlement still completes.
 */
#include <lvmps/kernel/gate.h>

#include <pthread.h>
#include <string.h>

#include "../../internal/cell/cell_internal.h"
#include "../../internal/cell/gate_internal.h"

#define LVMPS_GATE_COMPONENT "lvmps.kernel.gate"

typedef struct lv_gate_hook_slot {
    uint8_t used;
    lv_gate_hook hook;
} lv_gate_hook_slot;

typedef struct lv_gate_version_node {
    lv_cell_id cell;
    lv_gate_versions versions;
    struct lv_gate_version_node *next;
} lv_gate_version_node;

typedef struct lv_gate_ticket_slot {
    uint8_t state; /* 0 free, 1 outstanding, 2 settled (tombstone) */
    lv_ticket ticket;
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
    uint32_t ticket_count; /* outstanding + tombstones */
    uint8_t admission_started;
    uint8_t reserved_pad[7];
    pthread_mutex_t lock;
    lv_gate_hook_slot *hooks;
    lv_gate_ticket_slot *tickets;
    lv_gate_version_node *versions;
    uint64_t ticket_seq;
    uint64_t op_seq;
    lv_gate_stats stats;
};

/* ------------------------------------------------------------ small helpers */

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

static lv_gate_version_node *gate_find_version_locked(
    const lv_gate *gate, const lv_cell_id *cell) {
    lv_gate_version_node *n = gate->versions;
    while (n != NULL) {
        if (n->cell.realm == cell->realm &&
            n->cell.instance == cell->instance &&
            n->cell.generation == cell->generation) {
            return n;
        }
        n = n->next;
    }
    return NULL;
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
    if (pthread_mutex_lock(&gate->lock) == 0) {
        gate->stats.slow_hook_calls += 1u;
        pthread_mutex_unlock(&gate->lock);
    }
}

/* Version binding check under gate->lock. */
static lv_err gate_check_versions_locked(lv_gate *gate,
                                         const lv_gate_request *req,
                                         lv_reason *out_reason) {
    const lv_gate_version_node *node =
        gate_find_version_locked(gate, &req->actor);
    const lv_gate_versions *a;
    const lv_gate_versions *b;

    if (node == NULL) {
        *out_reason = LV_REASON_NOT_READY;
        return LV_E_NOT_READY;
    }
    a = &req->versions;
    b = &node->versions;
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

/* Evaluate registered hooks outside any gate lock. Fails closed on the first
 * non-LEGAL / non-OK hook. Under STRICT_HOT any registered slow hook rejects
 * admission before any hook is called. */
static lv_err gate_run_hooks(lv_gate *gate, const lv_gate_request *req,
                             bool *out_slow_used, lv_reason *out_reason,
                             const char **out_where) {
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
            return ret;
        }
        if (dec.status != LV_OK) {
            *out_reason = gate_hook_reason(&dec, LV_REASON_INTERNAL);
            *out_where = "lvmps_gate_admit.hook";
            *out_slow_used = slow_used;
            return dec.status;
        }
        if (!gate_tri_valid((uint32_t)dec.verdict)) {
            *out_reason = gate_hook_reason(&dec, LV_REASON_UNDECIDABLE);
            *out_where = "lvmps_gate_admit.hook_invalid";
            *out_slow_used = slow_used;
            return LV_E_UNJUDGED;
        }
        if (dec.verdict == LV_TRI_PROBLEM) {
            *out_reason = gate_hook_reason(&dec, LV_REASON_OUT_OF_SCOPE);
            *out_where = "lvmps_gate_admit.hook_problem";
            *out_slow_used = slow_used;
            return LV_E_OUT_OF_SCOPE;
        }
        if (dec.verdict == LV_TRI_UNDECIDABLE) {
            *out_reason = gate_hook_reason(&dec, LV_REASON_UNDECIDABLE);
            *out_where = "lvmps_gate_admit.hook_undecidable";
            *out_slow_used = slow_used;
            return LV_E_UNJUDGED;
        }
    }
    *out_slow_used = slow_used;
    return LV_OK;
}

static void gate_note_fault_emit_failure(lv_gate *gate) {
    if (pthread_mutex_lock(&gate->lock) == 0) {
        gate->stats.fault_emit_failures += 1u;
        pthread_mutex_unlock(&gate->lock);
    }
}

/* Record a rejected admission: count it, append a BLOCKED/BLOCK fact when the
 * request has a valid subject cell, and build the diagnostic. Never turns the
 * rejection into success and never masks the original return code. */
static lv_err gate_reject(lv_gate *gate, const lv_gate_request *req,
                          bool subject_valid, lv_err err, lv_reason reason,
                          lv_diag *out_diag, const char *where) {
    uint32_t flags = 0u;
    lv_reason safe_reason = gate_reason_valid(reason) ? reason
                                                      : LV_REASON_INTERNAL;

    if (pthread_mutex_lock(&gate->lock) == 0) {
        gate->stats.rejected += 1u;
        pthread_mutex_unlock(&gate->lock);
    }
    if (subject_valid && gate->faults != NULL) {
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
        lvmps_diag_clear(&fdiag);
        ferr = lvmps_fault_emit(gate->faults, &fact, &fdiag);
        if (ferr != LV_OK) {
            flags |= LV_DIAG_FLAG_FAULT_UNRECORDED;
            gate_note_fault_emit_failure(gate);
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

static lv_gate_ticket_slot *gate_find_ticket_locked(lv_gate *gate,
                                                    uint64_t ticket_id) {
    uint32_t i;
    if (ticket_id == 0u) {
        return NULL;
    }
    for (i = 0u; i < gate->max_tickets; ++i) {
        if (gate->tickets[i].state != 0u &&
            gate->tickets[i].ticket.ticket_id == ticket_id) {
            return &gate->tickets[i];
        }
    }
    return NULL;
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

/* ------------------------------------------------------------------ create */

lv_err lvmps_gate_create(const lv_gate_config *cfg, lv_gate **out) {
    lv_gate *gate = NULL;
    void *mem = NULL;
    lv_err err;
    uint64_t boot_gen;
    size_t hooks_bytes;
    size_t tickets_bytes;

    if (cfg == NULL || out == NULL || cfg->arena == NULL ||
        cfg->handles == NULL || cfg->cells == NULL || cfg->faults == NULL ||
        cfg->issuance_domain == 0u || cfg->max_tickets < 1u ||
        (cfg->required_hook_kinds & ~(uint32_t)LV_GATE_REQUIRE_MASK) != 0u ||
        (cfg->flags & (uint32_t)LV_GATE_FLAG_RESERVED_MASK) != 0u) {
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

    if (pthread_mutex_init(&gate->lock, NULL) != 0) {
        return LV_E_INTERNAL;
    }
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
    gate->ticket_count = 0u;
    gate->admission_started = 0u;
    gate->versions = NULL;
    gate->ticket_seq = 0u;
    gate->op_seq = 0u;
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

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (gate == NULL || hook == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&gate->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (gate->admission_started != 0u) {
        pthread_mutex_unlock(&gate->lock);
        lvmps_mk_diag_set(out_diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        return LV_E_NOT_READY;
    }
    if (hook->api_version != LVMPS_GATE_HOOK_API_VERSION) {
        err = LV_E_TYPE_MISMATCH;
        lvmps_mk_diag_set(out_diag, err, LV_REASON_ABI_INCOMPATIBLE, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        pthread_mutex_unlock(&gate->lock);
        return err;
    }
    if (hook->kind == 0u || !gate_hook_kind_valid(hook->kind) ||
        !gate_path_class_valid(hook->path_class) || hook->flags != 0u ||
        hook->id == NULL || hook->id[0] == '\0' || hook->evaluate == NULL) {
        err = LV_E_INTERNAL;
        lvmps_mk_diag_set(out_diag, err, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        pthread_mutex_unlock(&gate->lock);
        return err;
    }
    id_len = strlen(hook->id);
    expected_hash = lvmps_fnv1a64(hook->id, id_len);
    if (hook->id_hash != expected_hash) {
        err = LV_E_TYPE_MISMATCH;
        lvmps_mk_diag_set(out_diag, err, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        pthread_mutex_unlock(&gate->lock);
        return err;
    }
    for (i = 0u; i < gate->max_hooks; ++i) {
        if (gate->hooks[i].used != 0u &&
            gate->hooks[i].hook.id_hash == hook->id_hash) {
            err = LV_E_TYPE_MISMATCH;
            lvmps_mk_diag_set(out_diag, err, LV_REASON_INTERNAL, 0u,
                              LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
            pthread_mutex_unlock(&gate->lock);
            return err;
        }
    }
    if (gate->hook_count >= gate->max_hooks) {
        err = LV_E_ARENA_FULL;
        lvmps_mk_diag_set(out_diag, err, LV_REASON_CAPACITY, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_add_hook");
        pthread_mutex_unlock(&gate->lock);
        return err;
    }
    for (i = 0u; i < gate->max_hooks; ++i) {
        if (gate->hooks[i].used == 0u) {
            gate->hooks[i].used = 1u;
            gate->hooks[i].hook = *hook;
            gate->hook_count += 1u;
            break;
        }
    }
    pthread_mutex_unlock(&gate->lock);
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
    if (pthread_mutex_lock(&gate->lock) != 0) {
        return LV_E_INTERNAL;
    }
    node = gate_find_version_locked(gate, cell);
    if (node != NULL) {
        node->versions = *versions;
    } else {
        err = lvmps_arena_alloc(gate->arena, sizeof(*node), 8u, &mem);
        if (err != LV_OK) {
            pthread_mutex_unlock(&gate->lock);
            lvmps_mk_diag_set(out_diag, err, LV_REASON_CAPACITY, 0u,
                              LVMPS_GATE_COMPONENT,
                              "lvmps_gate_set_versions");
            return err;
        }
        node = (lv_gate_version_node *)mem;
        memset(node, 0, sizeof(*node));
        node->cell = *cell;
        node->versions = *versions;
        node->next = gate->versions;
        gate->versions = node;
    }
    pthread_mutex_unlock(&gate->lock);
    lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u,
                      LVMPS_GATE_COMPONENT, "lvmps_gate_set_versions");
    return LV_OK;
}

lv_err lvmps_gate_get_versions(const lv_gate *gate, const lv_cell_id *cell,
                               lv_gate_versions *out, lv_diag *out_diag) {
    lv_gate *mutable_gate = (lv_gate *)gate;
    const lv_gate_version_node *node;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (gate == NULL || cell == NULL || out == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_get_versions");
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&mutable_gate->lock) != 0) {
        return LV_E_INTERNAL;
    }
    node = gate_find_version_locked(gate, cell);
    if (node == NULL) {
        pthread_mutex_unlock(&mutable_gate->lock);
        lvmps_mk_diag_set(out_diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                          LVMPS_GATE_COMPONENT, "lvmps_gate_get_versions");
        return LV_E_NOT_READY;
    }
    *out = node->versions;
    pthread_mutex_unlock(&mutable_gate->lock);
    lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u,
                      LVMPS_GATE_COMPONENT, "lvmps_gate_get_versions");
    return LV_OK;
}

/* ------------------------------------------------------------------ op id */

lv_err lvmps_gate_op_id(lv_gate *gate, lv_op_id *out) {
    lv_op_id id;
    uint64_t seq;

    if (gate == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&gate->lock) != 0) {
        return LV_E_INTERNAL;
    }
    seq = gate->op_seq + 1u;
    if (seq == 0u) {
        seq = 1u;
    }
    gate->op_seq = seq;
    id.issuance_domain = gate->issuance_domain;
    id.boot_generation = gate->boot_generation;
    id.sequence = seq;
    pthread_mutex_unlock(&gate->lock);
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
    uint32_t i;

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
    if (pthread_mutex_lock(&gate->lock) == 0) {
        gate->admission_started = 1u;
        pthread_mutex_unlock(&gate->lock);
    }
    if (request == NULL || out_ticket == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_GATE_COMPONENT, where);
        return LV_E_INTERNAL;
    }

    req = *request;
    subject_valid = lvmps_cell_id_valid(req.actor);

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

    /* 2. actor and ancestor liveness */
    err = lvmps_cell_internal_check_admit(gate->cells, &req.actor,
                                          &actor_mode);
    if (err != LV_OK) {
        reason = gate_state_reason(err);
        where = "lvmps_gate_admit.cell";
        goto reject;
    }

    /* 3. version binding (installed and exactly matching) */
    if (pthread_mutex_lock(&gate->lock) != 0) {
        err = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        where = "lvmps_gate_admit.lock";
        goto reject;
    }
    err = gate_check_versions_locked(gate, &req, &reason);
    pthread_mutex_unlock(&gate->lock);
    if (err != LV_OK) {
        where = "lvmps_gate_admit.versions";
        goto reject;
    }

    /* 4. deadline */
    if (lvmps_clock_mono(&now) != LV_OK) {
        err = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        where = "lvmps_gate_admit.clock";
        goto reject;
    }
    err = gate_check_deadline(&now, &req.deadline);
    if (err != LV_OK) {
        reason = LV_REASON_LEASE_EXPIRED;
        where = "lvmps_gate_admit.deadline";
        goto reject;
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
    err = gate_run_hooks(gate, &req, &slow_used, &reason, &where);
    if (err != LV_OK) {
        goto reject;
    }

    /* 8. commit: short critical section */
    if (pthread_mutex_lock(&gate->lock) != 0) {
        err = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        where = "lvmps_gate_admit.commit_lock";
        goto reject;
    }
    err = gate_check_versions_locked(gate, &req, &reason);
    if (err != LV_OK) {
        pthread_mutex_unlock(&gate->lock);
        where = "lvmps_gate_admit.commit_versions";
        goto reject;
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        pthread_mutex_unlock(&gate->lock);
        err = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        where = "lvmps_gate_admit.commit_clock";
        goto reject;
    }
    err = gate_check_deadline(&now, &req.deadline);
    if (err != LV_OK) {
        pthread_mutex_unlock(&gate->lock);
        reason = LV_REASON_LEASE_EXPIRED;
        where = "lvmps_gate_admit.commit_deadline";
        goto reject;
    }
    err = gate_check_target(gate, &req, actor_mode, &reason);
    if (err != LV_OK) {
        pthread_mutex_unlock(&gate->lock);
        where = "lvmps_gate_admit.commit_target";
        goto reject;
    }
    err = gate_check_effect_hooks(gate, &req, &reason);
    if (err != LV_OK) {
        pthread_mutex_unlock(&gate->lock);
        where = "lvmps_gate_admit.commit_effect";
        goto reject;
    }
    if (gate->ticket_count >= gate->max_tickets) {
        pthread_mutex_unlock(&gate->lock);
        err = LV_E_POOL_FULL;
        reason = LV_REASON_CAPACITY;
        where = "lvmps_gate_admit.commit_tickets";
        goto reject;
    }
    err = lvmps_cell_internal_reserve(gate->cells, &req.actor,
                                      req.reserved_units, &actor_mode);
    if (err != LV_OK) {
        pthread_mutex_unlock(&gate->lock);
        reason = gate_state_reason(err);
        where = "lvmps_gate_admit.commit_reserve";
        goto reject;
    }
    for (i = 0u; i < gate->max_tickets; ++i) {
        if (gate->tickets[i].state == 0u) {
            slot = &gate->tickets[i];
            break;
        }
    }
    if (slot == NULL) {
        /* Cannot happen: ticket_count < max_tickets guarantees a free slot.
         * Roll the reservation back and fail closed rather than leak it. */
        (void)lvmps_cell_internal_release(gate->cells, &req.actor,
                                          req.reserved_units);
        pthread_mutex_unlock(&gate->lock);
        err = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        where = "lvmps_gate_admit.commit_slot";
        goto reject;
    }

    memset(&ticket, 0, sizeof(ticket));
    {
        uint64_t seq = gate->ticket_seq + 1u;
        uint64_t nonce;
        if (seq == 0u) {
            seq = 1u;
        }
        gate->ticket_seq = seq;
        nonce = lvmps_fnv1a64(&seq, sizeof(seq)) ^
                (gate->issuance_domain * 0x9E3779B97F4A7C15ULL) ^
                gate->boot_generation;
        if (nonce == 0u) {
            nonce = 1u;
        }
        ticket.ticket_id = seq;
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

    memset(slot, 0, sizeof(*slot));
    slot->state = 1u;
    slot->ticket = ticket;
    gate->ticket_count += 1u;
    gate->stats.admitted += 1u;
    gate->stats.in_flight += 1u;
    gate->stats.reserved_units += req.reserved_units;
    pthread_mutex_unlock(&gate->lock);

    *out_ticket = ticket;
    lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u, LVMPS_GATE_COMPONENT,
                      where);
    return LV_OK;

reject:
    return gate_reject(gate, &req, subject_valid, err, reason, out_diag, where);
}

/* ------------------------------------------------------------------ finish */

lv_err lvmps_gate_finish(lv_gate *gate, const lv_ticket *ticket,
                         const lv_finish_report *report, lv_diag *out_diag) {
    lv_gate_ticket_slot *slot = NULL;
    lv_fault_record unknown_fact;
    bool unknown_fact_pending = false;
    uint32_t flags = 0u;
    uint64_t digest;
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

    if (pthread_mutex_lock(&gate->lock) != 0) {
        return LV_E_INTERNAL;
    }
    slot = gate_find_ticket_locked(gate, ticket->ticket_id);
    if (slot == NULL || slot->state == 0u ||
        !ticket_equal(&slot->ticket, ticket)) {
        pthread_mutex_unlock(&gate->lock);
        lvmps_mk_diag_set(out_diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          0u, LVMPS_GATE_COMPONENT, "lvmps_gate_finish");
        return LV_E_STALE_HANDLE;
    }
    if (slot->state == 2u) {
        bool same = finish_report_equals(slot, report, digest);
        pthread_mutex_unlock(&gate->lock);
        if (same) {
            lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u,
                              LVMPS_GATE_COMPONENT, "lvmps_gate_finish");
            return LV_OK;
        }
        lvmps_mk_diag_set(out_diag, LV_E_TYPE_MISMATCH,
                          LV_REASON_FINISH_CONFLICT, 0u, LVMPS_GATE_COMPONENT,
                          "lvmps_gate_finish.conflict");
        return LV_E_TYPE_MISMATCH;
    }

    /* First settlement of an outstanding ticket. */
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
        unknown_fact.evidence.data = report->evidence.data;
        unknown_fact.evidence.len = report->evidence.len;
        if (unknown_fact.evidence.len > (size_t)LVMPS_FAULT_EVIDENCE_MAX) {
            unknown_fact.evidence.len = (size_t)LVMPS_FAULT_EVIDENCE_MAX;
        }
        unknown_fact_pending = true;
    }

    /* Release the reservation and end in-flight; the ticket becomes a
     * tombstone carrying the observed report for idempotency/conflict. */
    (void)lvmps_cell_internal_release(gate->cells, &slot->ticket.cell,
                                      slot->ticket.reserved_units);
    slot->state = 2u;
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
    gate->stats.finished += 1u;
    if (gate->stats.in_flight > 0u) {
        gate->stats.in_flight -= 1u;
    }
    if (gate->stats.reserved_units >= slot->ticket.reserved_units) {
        gate->stats.reserved_units -= slot->ticket.reserved_units;
    } else {
        gate->stats.reserved_units = 0u;
    }
    pthread_mutex_unlock(&gate->lock);

    if (unknown_fact_pending) {
        lv_diag fdiag;
        lvmps_diag_clear(&fdiag);
        err = lvmps_fault_emit(gate->faults, &unknown_fact, &fdiag);
        if (err != LV_OK) {
            flags |= LV_DIAG_FLAG_FAULT_UNRECORDED;
            gate_note_fault_emit_failure(gate);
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

    if (pthread_mutex_lock(&gate->lock) == 0) {
        gate->stats.callbacks_invoked += 1u;
        pthread_mutex_unlock(&gate->lock);
    }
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
    lv_gate *mutable_gate = (lv_gate *)gate;

    if (gate == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&mutable_gate->lock) != 0) {
        return LV_E_INTERNAL;
    }
    *out = gate->stats;
    pthread_mutex_unlock(&mutable_gate->lock);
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

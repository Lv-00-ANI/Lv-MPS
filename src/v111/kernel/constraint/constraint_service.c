/* lv-MPS v1.11 constraint service and compiled allow view (M1 minimal).
 *
 * Implements kernel/constraint.h: compile bounded local allow views, install
 * them for restricted task Cells with a monotonic view_epoch, expose
 * get_binding/uninstall/stats and register a fast CHECK gate hook. The view is
 * a compiled allow set over the M1 key (effect_kind, target_type); it is NOT a
 * grant/ACL/capability/P/T/B/L structure and fixes none of those. Constraint
 * execution is independent of type judgement: the type system answers whether
 * the target satisfies the type; this service answers whether the operation is
 * inside the compiled allow set and its per-operation limit. Quota/in-flight
 * totals and commit-point version revalidation remain in the gate.
 *
 * Per-instance state: create() allocates an independent state (view table,
 * entry pool, bindings, counters, lock); ops->ctx == state and the CHECK hook
 * ctx is a per-instance token pointing at the state. Instances never share
 * views/bindings. destroy() clears the token and state; a stale gate hook
 * observes "inactive" and fails closed (the tiny token is retained because the
 * M1 gate has no remove-hook operation). Callers must not use ops after
 * destroy().
 *
 * Hot path: the CHECK hook scans an immutable compiled view in a bounded,
 * lock-free way. Views and entries are written once by compile() and published
 * with release ordering; task bindings use per-slot sequence counters and
 * atomic fields for consistent lock-free snapshots. The hook never allocates,
 * never takes a lock and never performs a syscall; if a consistent binding
 * snapshot cannot be read within a bounded number of retries it fails closed
 * (UNDECIDABLE/MISSING_COVERAGE). Control operations serialize on the
 * instance mutex.
 *
 * Capacity is explicit and bounded per instance: LVMPS_CONSTRAINT_MAX_VIEWS
 * compiled views, LVMPS_CONSTRAINT_ENTRY_POOL compiled entries and
 * LVMPS_CONSTRAINT_MAX_BINDINGS task bindings; exhaustion returns
 * LV_E_POOL_FULL with reason CAPACITY (never silent eviction or truncation).
 */
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/plugin.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "../../internal/constraint/constraint_internal.h"
#include "../../internal/cell/cell_internal.h"
#include "../../internal/protocol/service_registry.h"

#define LVMPS_CONSTRAINT_COMPONENT "lvmps.kernel.constraint"
#define LVMPS_CONSTRAINT_MAX_VIEWS 256u
#define LVMPS_CONSTRAINT_ENTRY_POOL 4096u
#define LVMPS_CONSTRAINT_MAX_BINDINGS 256u
#define LVMPS_CONSTRAINT_HOOK_ID "kplug.constraint.check"
#define LVMPS_CONSTRAINT_HOOK_VERSION 1u
#define LVMPS_CONSTRAINT_SNAPSHOT_RETRIES 64u
#define LVMPS_CONSTRAINT_HASH_BYTES \
    (16u + LVMPS_ALLOW_VIEW_MAX_ENTRIES * 20u)

/* Immutable compiled view record. published is release-stored after all other
 * fields and the referenced entry pool slice are written; readers acquire-load
 * published before reading the immutable fields. */
typedef struct constraint_view_slot {
    _Atomic uint32_t published;
    uint32_t view_format;
    uint32_t entry_format;
    uint32_t entry_count;
    uint32_t flags;
    uint32_t entry_offset;
    uint32_t reserved;
    uint64_t view_id;
    uint64_t view_version;
    uint64_t content_hash;
} constraint_view_slot;

/* One task binding slot; seq (even = stable, odd = write in progress) makes
 * multi-field lock-free snapshots consistent. */
typedef struct constraint_binding_slot {
    _Atomic uint32_t seq;
    _Atomic uint32_t used;
    _Atomic uint64_t realm;
    _Atomic uint64_t instance;
    _Atomic uint64_t generation;
    _Atomic uint32_t view_format;
    _Atomic uint32_t entry_format;
    _Atomic uint32_t flags;
    _Atomic uint32_t view_index;
    _Atomic uint64_t view_id;
    _Atomic uint64_t view_version;
    _Atomic uint64_t view_epoch;
    _Atomic uint64_t constraint_version;
    _Atomic uint64_t content_hash;
} constraint_binding_slot;

typedef struct constraint_snapshot {
    bool found;
    uint32_t view_format;
    uint32_t entry_format;
    uint32_t flags;
    uint32_t view_index;
    uint64_t view_id;
    uint64_t view_version;
    uint64_t view_epoch;
    uint64_t constraint_version;
    uint64_t content_hash;
} constraint_snapshot;

typedef struct constraint_service_state constraint_service_state;

/* Hook context indirection: ctx stays valid (inactive) after destroy(). */
typedef struct constraint_hook_token {
    _Atomic(constraint_service_state *) state;
} constraint_hook_token;

struct constraint_service_state {
    lv_constraint_ops ops; /* first member: ops.ctx == state */
    pthread_mutex_t lock;
    _Atomic uint32_t active;
    _Atomic uint32_t installed_views;
    _Atomic uint64_t views_compiled;
    _Atomic uint64_t checks;
    _Atomic uint64_t allowed;
    _Atomic uint64_t denied;
    _Atomic uint64_t undecidable;
    lv_cell_core *cells;
    lv_gate *gate;
    const lv_arena *arena;
    constraint_hook_token *hook_token;
    uint64_t next_view_id;
    uint64_t next_view_version;
    uint64_t next_view_epoch;
    uint32_t entry_pool_used;
    uint32_t reserved;
    constraint_view_slot views[LVMPS_CONSTRAINT_MAX_VIEWS];
    constraint_binding_slot bindings[LVMPS_CONSTRAINT_MAX_BINDINGS];
    lv_allow_entry entry_pool[LVMPS_CONSTRAINT_ENTRY_POOL];
};

/* ------------------------------------------------------------- diagnostics */

static lv_err constraint_fail(lv_diag *diag, lv_err err, lv_reason reason,
                              const char *location, const char *detail) {
    lvmps_mk_diag_set(diag, err, reason, 0u, LVMPS_CONSTRAINT_COMPONENT,
                      location);
    if (diag != NULL) {
        diag->detail = detail;
    }
    return err;
}

/* --------------------------------------------------------- canonical view */

static bool constraint_entry_valid(const lv_allow_entry *entry) {
    if ((entry->flags & ~(uint32_t)LV_ALLOW_ENTRY_DENY) != 0u) {
        return false;
    }
    if (entry->reserved != 0u) {
        return false;
    }
    if (entry->effect_kind != (uint32_t)LV_EFFECT_NONE &&
        entry->effect_kind != (uint32_t)LV_EFFECT_STATE &&
        entry->effect_kind != (uint32_t)LV_EFFECT_EXTERNAL &&
        entry->effect_kind != LVMPS_ALLOW_ANY) {
        return false;
    }
    return true;
}

static bool constraint_entry_less(const lv_allow_entry *a,
                                  const lv_allow_entry *b) {
    if (a->effect_kind != b->effect_kind) {
        return a->effect_kind < b->effect_kind;
    }
    if (a->target_type != b->target_type) {
        return a->target_type < b->target_type;
    }
    if (a->flags != b->flags) {
        return a->flags < b->flags;
    }
    return a->max_units < b->max_units;
}

/* Canonical order: sorted by (effect_kind, target_type, flags, max_units).
 * This makes the compiled representation and content hash independent of the
 * caller's entry order while preserving duplicate entries. */
static void constraint_sort_entries(lv_allow_entry *entries, uint32_t count) {
    uint32_t i;
    for (i = 1u; i < count; ++i) {
        lv_allow_entry key = entries[i];
        uint32_t j = i;
        while (j > 0u && constraint_entry_less(&key, &entries[j - 1u])) {
            entries[j] = entries[j - 1u];
            --j;
        }
        entries[j] = key;
    }
}

static void constraint_put_u32(uint8_t *dst, uint32_t value) {
    dst[0] = (uint8_t)(value & 0xFFu);
    dst[1] = (uint8_t)((value >> 8) & 0xFFu);
    dst[2] = (uint8_t)((value >> 16) & 0xFFu);
    dst[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static void constraint_put_u64(uint8_t *dst, uint64_t value) {
    uint32_t b;
    for (b = 0u; b < 8u; ++b) {
        dst[b] = (uint8_t)((value >> (8u * b)) & 0xFFu);
    }
}

/* FNV-1a 64 over the canonical view bytes: format/entry_size/entry_count
 * header plus canonical entries (effect_kind, target_type, flags, max_units).
 * Identical canonical entries yield identical hashes; 0 is mapped to 1 so the
 * hash is always non-zero. */
static uint64_t constraint_content_hash(uint32_t view_format,
                                        uint32_t entry_format,
                                        uint32_t entry_size,
                                        uint32_t entry_count,
                                        const lv_allow_entry *entries) {
    uint8_t bytes[LVMPS_CONSTRAINT_HASH_BYTES];
    size_t off = 0u;
    uint32_t i;
    uint64_t hash;

    constraint_put_u32(bytes + off, view_format);
    off += 4u;
    constraint_put_u32(bytes + off, entry_format);
    off += 4u;
    constraint_put_u32(bytes + off, entry_size);
    off += 4u;
    constraint_put_u32(bytes + off, entry_count);
    off += 4u;
    for (i = 0u; i < entry_count; ++i) {
        constraint_put_u32(bytes + off, entries[i].effect_kind);
        off += 4u;
        constraint_put_u32(bytes + off, entries[i].target_type);
        off += 4u;
        constraint_put_u32(bytes + off, entries[i].flags);
        off += 4u;
        constraint_put_u64(bytes + off, entries[i].max_units);
        off += 8u;
    }
    hash = lvmps_fnv1a64(bytes, off);
    return hash != 0u ? hash : 1u;
}

/* --------------------------------------------------------- lock-free reads */

static bool constraint_lookup(const constraint_service_state *st,
                              const lv_cell_id *task,
                              constraint_snapshot *out) {
    uint32_t attempt;
    memset(out, 0, sizeof(*out));
    for (attempt = 0u; attempt < LVMPS_CONSTRAINT_SNAPSHOT_RETRIES; ++attempt) {
        uint32_t i;
        bool retry = false;
        for (i = 0u; i < LVMPS_CONSTRAINT_MAX_BINDINGS; ++i) {
            const constraint_binding_slot *slot = &st->bindings[i];
            uint32_t seq1 =
                atomic_load_explicit(&slot->seq, memory_order_acquire);
            uint32_t used;
            uint64_t realm;
            uint64_t instance;
            uint64_t generation;
            uint32_t seq2;
            if ((seq1 & 1u) != 0u) {
                retry = true;
                break;
            }
            used = atomic_load_explicit(&slot->used, memory_order_relaxed);
            realm = atomic_load_explicit(&slot->realm, memory_order_relaxed);
            instance =
                atomic_load_explicit(&slot->instance, memory_order_relaxed);
            generation =
                atomic_load_explicit(&slot->generation, memory_order_relaxed);
            if (used == 0u || realm != task->realm ||
                instance != task->instance || generation != task->generation) {
                continue; /* a torn read can only hide a match (fail closed) */
            }
            out->view_format =
                atomic_load_explicit(&slot->view_format, memory_order_relaxed);
            out->entry_format =
                atomic_load_explicit(&slot->entry_format, memory_order_relaxed);
            out->flags =
                atomic_load_explicit(&slot->flags, memory_order_relaxed);
            out->view_index =
                atomic_load_explicit(&slot->view_index, memory_order_relaxed);
            out->view_id =
                atomic_load_explicit(&slot->view_id, memory_order_relaxed);
            out->view_version =
                atomic_load_explicit(&slot->view_version, memory_order_relaxed);
            out->view_epoch =
                atomic_load_explicit(&slot->view_epoch, memory_order_relaxed);
            out->constraint_version = atomic_load_explicit(
                &slot->constraint_version, memory_order_relaxed);
            out->content_hash =
                atomic_load_explicit(&slot->content_hash, memory_order_relaxed);
            atomic_thread_fence(memory_order_acquire);
            seq2 = atomic_load_explicit(&slot->seq, memory_order_acquire);
            if (seq1 != seq2 || (seq2 & 1u) != 0u) {
                retry = true;
                break;
            }
            out->found = true;
            return true;
        }
        if (!retry) {
            return true;
        }
    }
    memset(out, 0, sizeof(*out));
    return false;
}

/* ------------------------------------------------------- writer helpers */

static void constraint_binding_write(constraint_binding_slot *slot, bool used,
                                     const lv_cell_id *task,
                                     uint32_t view_format,
                                     uint32_t entry_format, uint32_t flags,
                                     uint32_t view_index, uint64_t view_id,
                                     uint64_t view_version, uint64_t view_epoch,
                                     uint64_t constraint_version,
                                     uint64_t content_hash) {
    uint32_t seq = atomic_load_explicit(&slot->seq, memory_order_relaxed);
    atomic_store_explicit(&slot->seq, seq + 1u, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    if (used) {
        atomic_store_explicit(&slot->used, 1u, memory_order_relaxed);
        atomic_store_explicit(&slot->realm, task->realm, memory_order_relaxed);
        atomic_store_explicit(&slot->instance, task->instance,
                              memory_order_relaxed);
        atomic_store_explicit(&slot->generation, task->generation,
                              memory_order_relaxed);
    } else {
        atomic_store_explicit(&slot->used, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->realm, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->instance, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->generation, 0u, memory_order_relaxed);
    }
    atomic_store_explicit(&slot->view_format, view_format,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->entry_format, entry_format,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->flags, flags, memory_order_relaxed);
    atomic_store_explicit(&slot->view_index, view_index, memory_order_relaxed);
    atomic_store_explicit(&slot->view_id, view_id, memory_order_relaxed);
    atomic_store_explicit(&slot->view_version, view_version,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->view_epoch, view_epoch, memory_order_relaxed);
    atomic_store_explicit(&slot->constraint_version, constraint_version,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->content_hash, content_hash,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->seq, seq + 2u, memory_order_release);
}

static void constraint_reset_state_locked(constraint_service_state *st) {
    uint32_t i;
    atomic_store_explicit(&st->active, 0u, memory_order_release);
    for (i = 0u; i < LVMPS_CONSTRAINT_MAX_VIEWS; ++i) {
        constraint_view_slot *view = &st->views[i];
        atomic_store_explicit(&view->published, 0u, memory_order_release);
        view->view_format = 0u;
        view->entry_format = 0u;
        view->entry_count = 0u;
        view->flags = 0u;
        view->entry_offset = 0u;
        view->reserved = 0u;
        view->view_id = 0u;
        view->view_version = 0u;
        view->content_hash = 0u;
    }
    for (i = 0u; i < LVMPS_CONSTRAINT_MAX_BINDINGS; ++i) {
        constraint_binding_slot *slot = &st->bindings[i];
        atomic_store_explicit(&slot->seq, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->used, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->realm, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->instance, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->generation, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->view_format, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->entry_format, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->flags, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->view_index, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->view_id, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->view_version, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->view_epoch, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->constraint_version, 0u,
                              memory_order_relaxed);
        atomic_store_explicit(&slot->content_hash, 0u, memory_order_relaxed);
    }
    atomic_store_explicit(&st->installed_views, 0u, memory_order_relaxed);
    atomic_store_explicit(&st->views_compiled, 0u, memory_order_relaxed);
    atomic_store_explicit(&st->checks, 0u, memory_order_relaxed);
    atomic_store_explicit(&st->allowed, 0u, memory_order_relaxed);
    atomic_store_explicit(&st->denied, 0u, memory_order_relaxed);
    atomic_store_explicit(&st->undecidable, 0u, memory_order_relaxed);
    st->next_view_id = 0u;
    st->next_view_version = 0u;
    st->next_view_epoch = 0u;
    st->entry_pool_used = 0u;
    st->cells = NULL;
}

static constraint_binding_slot *constraint_find_slot_locked(
    constraint_service_state *st, const lv_cell_id *task) {
    uint32_t i;
    for (i = 0u; i < LVMPS_CONSTRAINT_MAX_BINDINGS; ++i) {
        constraint_binding_slot *slot = &st->bindings[i];
        if (atomic_load_explicit(&slot->used, memory_order_relaxed) != 0u &&
            atomic_load_explicit(&slot->realm, memory_order_relaxed) ==
                task->realm &&
            atomic_load_explicit(&slot->instance, memory_order_relaxed) ==
                task->instance &&
            atomic_load_explicit(&slot->generation, memory_order_relaxed) ==
                task->generation) {
            return slot;
        }
    }
    return NULL;
}

static constraint_binding_slot *constraint_free_slot_locked(
    constraint_service_state *st) {
    uint32_t i;
    for (i = 0u; i < LVMPS_CONSTRAINT_MAX_BINDINGS; ++i) {
        constraint_binding_slot *slot = &st->bindings[i];
        if (atomic_load_explicit(&slot->used, memory_order_relaxed) == 0u) {
            return slot;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------ CHECK hook */

static lv_err constraint_hook_evaluate(void *ctx,
                                       const lv_gate_request *request,
                                       lv_hook_decision *out) {
    constraint_hook_token *token = (constraint_hook_token *)ctx;
    constraint_service_state *st;
    constraint_snapshot snap;
    const constraint_view_slot *view;
    const char *where = "constraint_hook.evaluate";
    lv_tri verdict;
    lv_reason reason;
    uint32_t i;
    uint32_t target_type;
    uint32_t effect;
    uint64_t units;
    uint64_t limit;
    bool deny_found;
    bool allow_found;
    bool ok;
    lv_cell_info actor_info;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_OK;
    out->reason = LV_REASON_MISSING_COVERAGE;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 1u;
    if (request == NULL || token == NULL) {
        return LV_OK; /* fail closed */
    }
    st = atomic_load_explicit(&token->state, memory_order_acquire);
    if (st == NULL) {
        return LV_OK; /* service destroyed: fail closed */
    }
    atomic_fetch_add_explicit(&st->checks, 1u, memory_order_relaxed);
    if (atomic_load_explicit(&st->active, memory_order_acquire) == 0u ||
        !lvmps_cell_id_valid(request->actor)) {
        atomic_fetch_add_explicit(&st->undecidable, 1u,
                                  memory_order_relaxed);
        lvmps_mk_diag_set(&out->diag, LV_OK, LV_REASON_MISSING_COVERAGE, 0u,
                          LVMPS_CONSTRAINT_COMPONENT, where);
        return LV_OK;
    }
    /* M4 (kernel/modes.h; lead ruling): an unrestricted actor is exempt from
     * the per-operation compiled allow-set coverage requirement only. Type,
     * ownership, authorization, disposal and gate/mode-tag checks all still
     * apply; a restricted actor keeps the M1 allow-view requirement unchanged.
     * The actor's mode tag is read from CellCore, never from the request. */
    if (lvmps_cell_core_get(st->cells, &request->actor, &actor_info) == LV_OK &&
        actor_info.mode == (uint32_t)LV_MODE_UNRESTRICTED) {
        out->verdict = LV_TRI_LEGAL;
        out->status = LV_OK;
        out->reason = LV_REASON_NONE;
        lvmps_mk_diag_set(&out->diag, LV_OK, LV_REASON_NONE, 0u,
                          LVMPS_CONSTRAINT_COMPONENT, where);
        return LV_OK;
    }
    ok = constraint_lookup(st, &request->actor, &snap);
    if (!ok || !snap.found) {
        atomic_fetch_add_explicit(&st->undecidable, 1u,
                                  memory_order_relaxed);
        lvmps_mk_diag_set(&out->diag, LV_OK, LV_REASON_MISSING_COVERAGE, 0u,
                          LVMPS_CONSTRAINT_COMPONENT, where);
        return LV_OK;
    }
    out->evidence.digest = snap.content_hash;
    if (snap.view_epoch != request->versions.view_epoch ||
        snap.constraint_version != request->versions.constraint_version) {
        atomic_fetch_add_explicit(&st->undecidable, 1u,
                                  memory_order_relaxed);
        out->verdict = LV_TRI_UNDECIDABLE;
        out->reason = LV_REASON_VERSION_MISMATCH;
        lvmps_mk_diag_set(&out->diag, LV_OK, LV_REASON_VERSION_MISMATCH, 0u,
                          LVMPS_CONSTRAINT_COMPONENT, where);
        return LV_OK;
    }
    if (snap.view_index >= LVMPS_CONSTRAINT_MAX_VIEWS) {
        atomic_fetch_add_explicit(&st->undecidable, 1u,
                                  memory_order_relaxed);
        lvmps_mk_diag_set(&out->diag, LV_OK, LV_REASON_MISSING_COVERAGE, 0u,
                          LVMPS_CONSTRAINT_COMPONENT, where);
        return LV_OK;
    }
    view = &st->views[snap.view_index];
    if (atomic_load_explicit(&view->published, memory_order_acquire) == 0u ||
        view->view_id != snap.view_id ||
        view->view_version != snap.view_version) {
        atomic_fetch_add_explicit(&st->undecidable, 1u,
                                  memory_order_relaxed);
        lvmps_mk_diag_set(&out->diag, LV_OK, LV_REASON_MISSING_COVERAGE, 0u,
                          LVMPS_CONSTRAINT_COMPONENT, where);
        return LV_OK;
    }

    target_type = request->target_type != 0u ? request->target_type
                                             : request->target.type;
    effect = request->effect_kind;
    units = request->reserved_units;
    deny_found = false;
    allow_found = false;
    limit = 0u;
    for (i = 0u; i < view->entry_count; ++i) {
        const lv_allow_entry *entry =
            &st->entry_pool[view->entry_offset + i];
        if (entry->effect_kind != LVMPS_ALLOW_ANY &&
            entry->effect_kind != effect) {
            continue;
        }
        if (entry->target_type != 0u && entry->target_type != target_type) {
            continue;
        }
        if ((entry->flags & (uint32_t)LV_ALLOW_ENTRY_DENY) != 0u) {
            deny_found = true;
            continue;
        }
        allow_found = true;
        if (entry->max_units != 0u &&
            (limit == 0u || entry->max_units < limit)) {
            limit = entry->max_units;
        }
    }

    if (deny_found ||
        (!allow_found && view->entry_count == 0u) ||
        (allow_found && limit != 0u && units > limit)) {
        verdict = LV_TRI_PROBLEM;
        reason = LV_REASON_OUT_OF_SCOPE;
        atomic_fetch_add_explicit(&st->denied, 1u, memory_order_relaxed);
    } else if (!allow_found) {
        /* Non-empty allow set without a matching key: coverage is unknown, not
         * a proven violation and never an implicit allow. */
        verdict = LV_TRI_UNDECIDABLE;
        reason = LV_REASON_MISSING_COVERAGE;
        atomic_fetch_add_explicit(&st->undecidable, 1u,
                                  memory_order_relaxed);
    } else {
        verdict = LV_TRI_LEGAL;
        reason = LV_REASON_NONE;
        atomic_fetch_add_explicit(&st->allowed, 1u, memory_order_relaxed);
    }
    out->verdict = verdict;
    out->status = LV_OK;
    out->reason = reason;
    lvmps_mk_diag_set(&out->diag, LV_OK, reason, 0u,
                      LVMPS_CONSTRAINT_COMPONENT, where);
    return LV_OK;
}

/* ------------------------------------------------------------------ ops */

static lv_err constraint_op_compile(void *ctx,
                                    const lv_allow_view_spec *spec,
                                    lv_allow_view_info *out, lv_diag *diag) {
    constraint_service_state *st = (constraint_service_state *)ctx;
    lv_allow_entry canonical[LVMPS_ALLOW_VIEW_MAX_ENTRIES];
    constraint_view_slot *slot = NULL;
    uint32_t i;
    uint32_t count;
    uint64_t hash;
    uint64_t view_id;
    uint64_t view_version;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL || out == NULL) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.compile.args",
                               "service/spec/out is NULL");
    }
    memset(out, 0, sizeof(*out));
    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.compile.struct",
                               "bad struct_size or reserved fields");
    }
    count = spec->entry_count;
    if (count > LVMPS_ALLOW_VIEW_MAX_ENTRIES) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.compile.count",
                               "entry_count exceeds LVMPS_ALLOW_VIEW_MAX_ENTRIES");
    }
    if (spec->entry_size != (uint32_t)sizeof(lv_allow_entry) ||
        spec->view_format != LVMPS_ALLOW_VIEW_FORMAT_M1 ||
        spec->entry_format != LVMPS_ALLOW_ENTRY_FORMAT_M1) {
        return constraint_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_VERSION_MISMATCH,
                               "constraint.compile.format",
                               "unsupported view/entry format or entry_size");
    }
    if (count > 0u && spec->entries == NULL) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.compile.entries",
                               "entries is NULL with non-zero entry_count");
    }
    for (i = 0u; i < count; ++i) {
        if (!constraint_entry_valid(&spec->entries[i])) {
            return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   "constraint.compile.entry",
                                   "invalid allow entry flags/reserved/effect");
        }
        canonical[i] = spec->entries[i];
        canonical[i].reserved = 0u;
    }
    constraint_sort_entries(canonical, count);
    hash = constraint_content_hash(spec->view_format, spec->entry_format,
                                   spec->entry_size, count, canonical);

    if (pthread_mutex_lock(&st->lock) != 0) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.compile.lock", "service lock failed");
    }
    if (atomic_load_explicit(&st->active, memory_order_acquire) == 0u) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               "constraint.compile.inactive",
                               "constraint service is not active");
    }
    for (i = 0u; i < LVMPS_CONSTRAINT_MAX_VIEWS; ++i) {
        if (atomic_load_explicit(&st->views[i].published,
                                 memory_order_relaxed) == 0u) {
            slot = &st->views[i];
            break;
        }
    }
    if (slot == NULL) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                               "constraint.compile.capacity",
                               "compiled view table is full");
    }
    if (count > LVMPS_CONSTRAINT_ENTRY_POOL - st->entry_pool_used) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                               "constraint.compile.pool",
                               "compiled entry pool is full");
    }
    view_id = st->next_view_id + 1u;
    if (view_id == 0u) {
        view_id = 1u;
    }
    view_version = st->next_view_version + 1u;
    if (view_version == 0u) {
        view_version = 1u;
    }
    st->next_view_id = view_id;
    st->next_view_version = view_version;
    for (i = 0u; i < count; ++i) {
        st->entry_pool[st->entry_pool_used + i] = canonical[i];
    }
    slot->view_format = spec->view_format;
    slot->entry_format = spec->entry_format;
    slot->entry_count = count;
    slot->flags = 0u;
    slot->entry_offset = st->entry_pool_used;
    slot->reserved = 0u;
    slot->view_id = view_id;
    slot->view_version = view_version;
    slot->content_hash = hash;
    st->entry_pool_used += count;
    atomic_store_explicit(&slot->published, 1u, memory_order_release);
    atomic_fetch_add_explicit(&st->views_compiled, 1u, memory_order_relaxed);
    pthread_mutex_unlock(&st->lock);

    out->struct_size = (uint32_t)sizeof(*out);
    out->view_format = spec->view_format;
    out->entry_format = spec->entry_format;
    out->entry_count = count;
    out->flags = 0u;
    out->reserved = 0u;
    out->view_id = view_id;
    out->view_version = view_version;
    out->content_hash = hash;
    return LV_OK;
}


/* M10 WP-08: pure pre-check of an allow-view spec. Mirrors compile's
 * validation, canonical hash and capacity checks without publishing a view or
 * mutating counters/pool state. */
lv_err lvmps_constraint_peek_compile(const lv_constraint_ops *ops,
                                     const lv_allow_view_spec *spec,
                                     lv_allow_view_info *out,
                                     lv_diag *diag) {
    constraint_service_state *st;
    lv_allow_entry canonical[LVMPS_ALLOW_VIEW_MAX_ENTRIES];
    uint32_t i;
    uint32_t count;
    uint64_t hash;
    bool free_view = false;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (ops == NULL || ops->ctx == NULL || spec == NULL || out == NULL) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.peek.args",
                               "ops/spec/out is NULL");
    }
    st = (constraint_service_state *)ops->ctx;
    memset(out, 0, sizeof(*out));
    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.peek.struct",
                               "bad struct_size or reserved fields");
    }
    count = spec->entry_count;
    if (count > LVMPS_ALLOW_VIEW_MAX_ENTRIES) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.peek.count",
                               "entry_count exceeds LVMPS_ALLOW_VIEW_MAX_ENTRIES");
    }
    if (spec->entry_size != (uint32_t)sizeof(lv_allow_entry) ||
        spec->view_format != LVMPS_ALLOW_VIEW_FORMAT_M1 ||
        spec->entry_format != LVMPS_ALLOW_ENTRY_FORMAT_M1) {
        return constraint_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_VERSION_MISMATCH,
                               "constraint.peek.format",
                               "unsupported view/entry format or entry_size");
    }
    if (count > 0u && spec->entries == NULL) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.peek.entries",
                               "entries is NULL with non-zero entry_count");
    }
    for (i = 0u; i < count; ++i) {
        if (!constraint_entry_valid(&spec->entries[i])) {
            return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   "constraint.peek.entry",
                                   "invalid allow entry flags/reserved/effect");
        }
        canonical[i] = spec->entries[i];
        canonical[i].reserved = 0u;
    }
    constraint_sort_entries(canonical, count);
    hash = constraint_content_hash(spec->view_format, spec->entry_format,
                                   spec->entry_size, count, canonical);
    if (pthread_mutex_lock(&st->lock) != 0) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.peek.lock", "service lock failed");
    }
    if (atomic_load_explicit(&st->active, memory_order_acquire) == 0u) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               "constraint.peek.inactive",
                               "constraint service is not active");
    }
    for (i = 0u; i < LVMPS_CONSTRAINT_MAX_VIEWS; ++i) {
        if (atomic_load_explicit(&st->views[i].published,
                                 memory_order_relaxed) == 0u) {
            free_view = true;
            break;
        }
    }
    if (!free_view) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                               "constraint.peek.capacity",
                               "compiled view table is full");
    }
    if (count > LVMPS_CONSTRAINT_ENTRY_POOL - st->entry_pool_used) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                               "constraint.peek.pool",
                               "compiled entry pool is full");
    }
    out->struct_size = (uint32_t)sizeof(*out);
    out->view_format = spec->view_format;
    out->entry_format = spec->entry_format;
    out->entry_count = count;
    out->flags = 0u;
    out->reserved = 0u;
    out->view_id = st->next_view_id + 1u;
    if (out->view_id == 0u) {
        out->view_id = 1u;
    }
    out->view_version = st->next_view_version + 1u;
    if (out->view_version == 0u) {
        out->view_version = 1u;
    }
    out->content_hash = hash;
    pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err constraint_op_install(void *ctx, const lv_cell_id *task,
                                    uint64_t view_id, uint64_t view_version,
                                    lv_allow_binding *out, lv_diag *diag) {
    constraint_service_state *st = (constraint_service_state *)ctx;
    lv_cell_id id;
    lv_cell_info info;
    lv_err err;
    constraint_view_slot *view = NULL;
    constraint_binding_slot *slot;
    uint32_t view_index = 0u;
    uint32_t i;
    uint64_t epoch;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || task == NULL || out == NULL) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.install.args",
                               "service/task/out is NULL");
    }
    id = *task;
    memset(out, 0, sizeof(*out));
    if (!lvmps_cell_id_valid(id) || view_id == 0u || view_version == 0u) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.install.args",
                               "invalid task id or view identity");
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.install.lock", "service lock failed");
    }
    if (atomic_load_explicit(&st->active, memory_order_acquire) == 0u) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               "constraint.install.inactive",
                               "constraint service is not active");
    }
    err = lvmps_cell_core_get(st->cells, &id, &info);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, err,
                               err == LV_E_STALE_HANDLE
                                   ? LV_REASON_HANDLE_STALE
                                   : LV_REASON_INTERNAL,
                               "constraint.install.cell",
                               "task Cell lookup failed");
    }
    if (info.mode != (uint32_t)LV_MODE_RESTRICTED) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_OUT_OF_SCOPE,
                               LV_REASON_MODE_VIOLATION,
                               "constraint.install.mode",
                               "only restricted task Cells can install views in M1");
    }
    for (i = 0u; i < LVMPS_CONSTRAINT_MAX_VIEWS; ++i) {
        constraint_view_slot *candidate = &st->views[i];
        if (atomic_load_explicit(&candidate->published,
                                 memory_order_relaxed) != 0u &&
            candidate->view_id == view_id &&
            candidate->view_version == view_version) {
            view = candidate;
            view_index = i;
            break;
        }
    }
    if (view == NULL) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                               "constraint.install.view",
                               "unknown compiled view id/version");
    }
    epoch = st->next_view_epoch + 1u;
    if (epoch == 0u) {
        epoch = 1u;
    }
    st->next_view_epoch = epoch;
    slot = constraint_find_slot_locked(st, &id);
    if (slot == NULL) {
        slot = constraint_free_slot_locked(st);
        if (slot == NULL) {
            pthread_mutex_unlock(&st->lock);
            return constraint_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                   "constraint.install.capacity",
                                   "task binding table is full");
        }
        atomic_fetch_add_explicit(&st->installed_views, 1u,
                                  memory_order_relaxed);
    }
    constraint_binding_write(slot, true, &id, view->view_format,
                             view->entry_format, 0u, view_index, view->view_id,
                             view->view_version, epoch, view->view_version,
                             view->content_hash);
    out->struct_size = (uint32_t)sizeof(*out);
    out->view_format = view->view_format;
    out->entry_format = view->entry_format;
    out->flags = 0u;
    out->task = id;
    out->view_id = view->view_id;
    out->view_version = view->view_version;
    out->view_epoch = epoch;
    out->constraint_version = view->view_version;
    out->content_hash = view->content_hash;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err constraint_op_get_binding(void *ctx, const lv_cell_id *task,
                                        lv_allow_binding *out,
                                        lv_diag *diag) {
    constraint_service_state *st = (constraint_service_state *)ctx;
    constraint_snapshot snap;
    lv_cell_id id;
    bool ok;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || task == NULL || out == NULL) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.get_binding.args",
                               "service/task/out is NULL");
    }
    id = *task;
    memset(out, 0, sizeof(*out));
    if (!lvmps_cell_id_valid(id)) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.get_binding.task",
                               "task Cell id is invalid");
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.get_binding.lock",
                               "service lock failed");
    }
    if (atomic_load_explicit(&st->active, memory_order_acquire) == 0u) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               "constraint.get_binding.inactive",
                               "constraint service is not active");
    }
    ok = constraint_lookup(st, &id, &snap);
    pthread_mutex_unlock(&st->lock);
    if (!ok) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.get_binding.snapshot",
                               "binding snapshot could not be read consistently");
    }
    if (!snap.found) {
        return constraint_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               "constraint.get_binding.missing",
                               "no allow view binding for task");
    }
    out->struct_size = (uint32_t)sizeof(*out);
    out->view_format = snap.view_format;
    out->entry_format = snap.entry_format;
    out->flags = snap.flags;
    out->task = id;
    out->view_id = snap.view_id;
    out->view_version = snap.view_version;
    out->view_epoch = snap.view_epoch;
    out->constraint_version = snap.constraint_version;
    out->content_hash = snap.content_hash;
    return LV_OK;
}

static lv_err constraint_op_uninstall(void *ctx, const lv_cell_id *task,
                                      lv_diag *diag) {
    constraint_service_state *st = (constraint_service_state *)ctx;
    lv_cell_id id;
    lv_cell_id zero;
    constraint_binding_slot *slot;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || task == NULL) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.uninstall.args", "service or task is NULL");
    }
    id = *task;
    if (!lvmps_cell_id_valid(id)) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.uninstall.task",
                               "task Cell id is invalid");
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.uninstall.lock",
                               "service lock failed");
    }
    if (atomic_load_explicit(&st->active, memory_order_acquire) == 0u) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               "constraint.uninstall.inactive",
                               "constraint service is not active");
    }
    slot = constraint_find_slot_locked(st, &id);
    if (slot == NULL) {
        pthread_mutex_unlock(&st->lock);
        return constraint_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               "constraint.uninstall.missing",
                               "no allow view binding for task");
    }
    memset(&zero, 0, sizeof(zero));
    constraint_binding_write(slot, false, &zero, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
                             0u, 0u);
    atomic_fetch_sub_explicit(&st->installed_views, 1u, memory_order_relaxed);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err constraint_op_stats(void *ctx, lv_constraint_stats *out,
                                  lv_diag *diag) {
    constraint_service_state *st = (constraint_service_state *)ctx;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.stats.args", "service or out is NULL");
    }
    if (out->struct_size != (uint32_t)sizeof(*out)) {
        return constraint_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "constraint.stats.struct", "bad struct_size");
    }
    out->installed_views = atomic_load_explicit(&st->installed_views,
                                                memory_order_relaxed);
    out->views_compiled = atomic_load_explicit(&st->views_compiled,
                                               memory_order_relaxed);
    out->checks = atomic_load_explicit(&st->checks, memory_order_relaxed);
    out->allowed = atomic_load_explicit(&st->allowed, memory_order_relaxed);
    out->denied = atomic_load_explicit(&st->denied, memory_order_relaxed);
    out->undecidable = atomic_load_explicit(&st->undecidable,
                                            memory_order_relaxed);
    return LV_OK;
}

/* -------------------------------------------------------------- lifetime */

lv_err lvmps_constraint_service_create(const lv_kernel_plugin_env *env,
                                       void **out_state,
                                       lv_constraint_ops **out_ops) {
    constraint_service_state *st;
    constraint_hook_token *token;
    lv_gate_hook hook;
    lv_diag diag;
    lv_err err;

    if (out_state != NULL) {
        *out_state = NULL;
    }
    if (out_ops != NULL) {
        *out_ops = NULL;
    }
    if (env == NULL || out_state == NULL || out_ops == NULL ||
        env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION ||
        env->struct_size < (uint32_t)sizeof(*env)) {
        return LV_E_INTERNAL;
    }
    if (env->gate == NULL || env->cells == NULL) {
        return LV_E_NOT_READY; /* fail closed: no gate/cells, no hook */
    }
    st = (constraint_service_state *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    token = (constraint_hook_token *)calloc(1u, sizeof(*token));
    if (token == NULL) {
        free(st);
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(token);
        free(st);
        return LV_E_INTERNAL;
    }
    st->ops.api_version = LVMPS_CONSTRAINT_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_constraint_ops);
    st->ops.ctx = st;
    st->ops.compile = constraint_op_compile;
    st->ops.install = constraint_op_install;
    st->ops.get_binding = constraint_op_get_binding;
    st->ops.uninstall = constraint_op_uninstall;
    st->ops.stats = constraint_op_stats;
    st->cells = env->cells;
    st->gate = env->gate;
    st->arena = env->arena;
    st->hook_token = token;
    constraint_reset_state_locked(st);
    st->cells = env->cells;
    st->gate = env->gate;
    st->arena = env->arena;

    memset(&hook, 0, sizeof(hook));
    hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
    hook.kind = (uint32_t)LV_GATE_HOOK_CHECK;
    hook.path_class = (uint32_t)LV_HOOK_PATH_FAST;
    hook.flags = 0u;
    hook.id = LVMPS_CONSTRAINT_HOOK_ID;
    hook.id_hash = lvmps_fnv1a64(LVMPS_CONSTRAINT_HOOK_ID,
                                 strlen(LVMPS_CONSTRAINT_HOOK_ID));
    hook.version = LVMPS_CONSTRAINT_HOOK_VERSION;
    hook.ctx = token;
    hook.evaluate = constraint_hook_evaluate;
    lvmps_diag_clear(&diag);
    err = lvmps_gate_add_hook(env->gate, &hook, &diag);
    if (err != LV_OK) {
        (void)pthread_mutex_destroy(&st->lock);
        free(token);
        free(st);
        return err;
    }
    atomic_store_explicit(&token->state, st, memory_order_release);
    atomic_store_explicit(&st->active, 1u, memory_order_release);
    /* Instance-scoped host binding for assembly stage 8 (unique match on
     * boot_generation/cells/gate, optional arena tie-breaker). A full registry
     * does not fail the service itself; assembly then fails closed. */
    (void)lvmps_host_service_register((uint32_t)LV_HOST_SVC_CONSTRAINT,
                                      &st->ops, st->arena, st->cells,
                                      st->gate);
    *out_state = st;
    *out_ops = &st->ops;
    return LV_OK;
}

lv_err lvmps_constraint_service_destroy(void *state) {
    constraint_service_state *st = (constraint_service_state *)state;
    constraint_hook_token *token;

    if (st == NULL) {
        return LV_E_INTERNAL;
    }
    lvmps_host_service_unregister((uint32_t)LV_HOST_SVC_CONSTRAINT, &st->ops);
    if (pthread_mutex_lock(&st->lock) != 0) {
        return LV_E_INTERNAL;
    }
    token = st->hook_token;
    st->hook_token = NULL;
    constraint_reset_state_locked(st);
    pthread_mutex_unlock(&st->lock);
    if (token != NULL) {
        /* Keep the token allocated: an M1 gate hook cannot be removed, so a
         * stale hook must observe inactive instead of freed state. */
        atomic_store_explicit(&token->state, NULL, memory_order_release);
    }
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
    return LV_OK;
}
/* Instance-scoped lookup used by assembly stage 8: returns the constraint ops
 * of the unique active instance configured with the same kernel context, or
 * NULL when none/ambiguous (caller fails closed). */
const lv_constraint_ops *lvmps_constraint_ops_for(const lv_arena *arena,
                                                  lv_cell_core *cells,
                                                  lv_gate *gate) {
    return (const lv_constraint_ops *)lvmps_host_service_lookup(
        (uint32_t)LV_HOST_SVC_CONSTRAINT, arena, cells, gate);
}

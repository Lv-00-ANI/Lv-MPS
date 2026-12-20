/* lv-MPS v1.11 CellCore: identity, parent/child relation, eight-state guard,
 * mode tag, quota/in-flight counters and read-only snapshots.
 *
 * Implementation notes:
 *   - Control-plane writers (add/transition/children) serialize on core->lock.
 *   - Fast readers (gate check_admit/reserve/release, get) are lock-free: each
 *     slot carries a seqlock over atomically accessed fields, and reserve/
 *     release take a per-slot refcount so a DESTROYED slot is never reused
 *     while a reader is mutating its counters. A DESTROYED transition claims
 *     the slot retiring flag (seq_cst) before checking counters, while reserve
 *     increments counters (seq_cst RMW) before re-reading state/retiring; the
 *     seq_cst total order makes any concurrent destroy/reserve pair fail one
 *     side closed.
 *   - The registry is a fixed slot array allocated from the caller arena at
 *     create time; add never allocates. A DESTROYED slot may be reused with a
 *     strictly higher generation; old IDs then become unknown (LV_E_STALE_HANDLE)
 *     and can never alias the new cell (ABA guard).
 *   - "children" counts every direct child recorded in the registry, including
 *     DESTROYED children (the registry is historical); the DESTROYED guard
 *     separately requires that no child is non-terminal.
 *   - M4 adds the internal lvmps_cell_internal_add_ex() entry used only by the
 *     mode service after it validated an explicit ModeGrant; the public entry
 *     is unchanged.
 */
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdatomic.h>
#include <string.h>

#include "../../internal/cell/cell_internal.h"

#define CELL_SLOT_NONE UINT32_MAX
#define CELL_READ_RETRIES 256u
#define CELL_REF_RETRIES 1024u

typedef struct lv_cell_slot {
    _Atomic uint32_t seq; /* seqlock: odd while a writer updates the slot */
    _Atomic uint32_t used;
    _Atomic uint32_t state;
    _Atomic uint32_t mode;
    _Atomic uint32_t roles;
    _Atomic uint32_t max_inflight;
    _Atomic uint32_t in_flight;
    _Atomic uint32_t retiring; /* DESTROYED transition claimed the slot */
    _Atomic uint32_t refs;     /* live lock-free reserve/release readers */
    _Atomic uint64_t quota_units;
    _Atomic uint64_t reserved_units;
    _Atomic uint64_t image_ref;
    _Atomic uint64_t control_gen;
    _Atomic uint64_t created_ns;
    _Atomic uint64_t created_boot_generation;
    _Atomic uint64_t id_realm;
    _Atomic uint64_t id_instance;
    _Atomic uint64_t id_generation;
    _Atomic uint64_t parent_realm;
    _Atomic uint64_t parent_instance;
    _Atomic uint64_t parent_generation;
    _Atomic uint32_t parent_index;
    _Atomic uint32_t child_count; /* direct children, incl. DESTROYED */
    uint32_t reserved0;
} lv_cell_slot;

typedef struct cell_snapshot {
    bool used;
    lv_cell_id id;
    lv_cell_id parent;
    uint32_t state;
    uint32_t mode;
    uint32_t roles;
    uint32_t max_inflight;
    uint32_t in_flight;
    uint32_t parent_index;
    uint64_t quota_units;
    uint64_t reserved_units;
    uint64_t image_ref;
    uint64_t control_gen;
    lv_mono_time created_at;
} cell_snapshot;

struct lv_cell_core {
    lv_arena *arena;
    uint64_t realm;
    uint32_t max_cells;
    uint32_t reserved0;
    uint64_t next_instance;
    atomic_flag lock; /* control-plane writer spinlock only */
    lv_cell_slot *slots;
};

static inline void cell_cpu_relax(void) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause" ::: "memory");
#else
    atomic_signal_fence(memory_order_seq_cst);
#endif
}

static int cell_spin_lock(atomic_flag *l) {
    while (atomic_flag_test_and_set_explicit(l, memory_order_acquire)) {
        cell_cpu_relax();
    }
    return 0;
}

static void cell_spin_unlock(atomic_flag *l) {
    atomic_flag_clear_explicit(l, memory_order_release);
}

static bool cell_id_is_zero(const lv_cell_id *id) {
    return id->realm == 0u && id->instance == 0u && id->generation == 0u;
}

static bool cell_id_equal(const lv_cell_id *a, const lv_cell_id *b) {
    return a->realm == b->realm && a->instance == b->instance &&
           a->generation == b->generation;
}

static bool cell_state_valid(uint32_t state) {
    return state <= (uint32_t)LV_CELL_FAILED;
}

/* ------------------------------------------------------ slot seqlock reads */

static bool cell_slot_snapshot(const lv_cell_slot *s, cell_snapshot *out) {
    uint32_t attempt;
    for (attempt = 0u; attempt < CELL_READ_RETRIES; ++attempt) {
        uint32_t s1 = atomic_load_explicit(&s->seq, memory_order_acquire);
        uint32_t s2;
        if ((s1 & 1u) != 0u) {
            cell_cpu_relax();
            continue;
        }
        out->used = atomic_load_explicit(&s->used, memory_order_relaxed) != 0u;
        out->id.realm = atomic_load_explicit(&s->id_realm, memory_order_relaxed);
        out->id.instance =
            atomic_load_explicit(&s->id_instance, memory_order_relaxed);
        out->id.generation =
            atomic_load_explicit(&s->id_generation, memory_order_relaxed);
        out->parent.realm =
            atomic_load_explicit(&s->parent_realm, memory_order_relaxed);
        out->parent.instance =
            atomic_load_explicit(&s->parent_instance, memory_order_relaxed);
        out->parent.generation = atomic_load_explicit(&s->parent_generation,
                                                      memory_order_relaxed);
        out->state = atomic_load_explicit(&s->state, memory_order_relaxed);
        out->mode = atomic_load_explicit(&s->mode, memory_order_relaxed);
        out->roles = atomic_load_explicit(&s->roles, memory_order_relaxed);
        out->max_inflight =
            atomic_load_explicit(&s->max_inflight, memory_order_relaxed);
        out->in_flight =
            atomic_load_explicit(&s->in_flight, memory_order_relaxed);
        out->parent_index =
            atomic_load_explicit(&s->parent_index, memory_order_relaxed);
        out->quota_units =
            atomic_load_explicit(&s->quota_units, memory_order_relaxed);
        out->reserved_units =
            atomic_load_explicit(&s->reserved_units, memory_order_relaxed);
        out->image_ref =
            atomic_load_explicit(&s->image_ref, memory_order_relaxed);
        out->control_gen =
            atomic_load_explicit(&s->control_gen, memory_order_relaxed);
        out->created_at.ns =
            atomic_load_explicit(&s->created_ns, memory_order_relaxed);
        out->created_at.boot_generation = atomic_load_explicit(
            &s->created_boot_generation, memory_order_relaxed);
        atomic_thread_fence(memory_order_acquire);
        s2 = atomic_load_explicit(&s->seq, memory_order_acquire);
        if (s1 == s2) {
            return true;
        }
    }
    return false;
}

/* Single writer (core->lock) seqlock helpers. */
static void cell_slot_write_begin(lv_cell_slot *s) {
    (void)atomic_fetch_add_explicit(&s->seq, 1u, memory_order_acq_rel);
}

static void cell_slot_write_end(lv_cell_slot *s) {
    (void)atomic_fetch_add_explicit(&s->seq, 1u, memory_order_release);
}

static void cell_slot_zero_init(lv_cell_slot *s) {
    atomic_init(&s->child_count, 0u);
    atomic_init(&s->seq, 0u);
    atomic_init(&s->used, 0u);
    atomic_init(&s->state, 0u);
    atomic_init(&s->mode, 0u);
    atomic_init(&s->roles, 0u);
    atomic_init(&s->max_inflight, 0u);
    atomic_init(&s->in_flight, 0u);
    atomic_init(&s->retiring, 0u);
    atomic_init(&s->refs, 0u);
    atomic_init(&s->quota_units, 0u);
    atomic_init(&s->reserved_units, 0u);
    atomic_init(&s->image_ref, 0u);
    atomic_init(&s->control_gen, 0u);
    atomic_init(&s->created_ns, 0u);
    atomic_init(&s->created_boot_generation, 0u);
    atomic_init(&s->id_realm, 0u);
    atomic_init(&s->id_instance, 0u);
    atomic_init(&s->id_generation, 0u);
    atomic_init(&s->parent_realm, 0u);
    atomic_init(&s->parent_instance, 0u);
    atomic_init(&s->parent_generation, 0u);
    atomic_init(&s->parent_index, CELL_SLOT_NONE);
    s->reserved0 = 0u;
}

/* Find a live (used) slot snapshot by id. Scans the fixed registry. */
static bool cell_find_snapshot(lv_cell_core *core, const lv_cell_id *id,
                               cell_snapshot *out, uint32_t *out_index) {
    uint32_t outer;
    if (core == NULL || id == NULL || !lvmps_cell_id_valid(*id)) {
        return false;
    }
    for (outer = 0u; outer < CELL_REF_RETRIES; ++outer) {
        bool unstable = false;
        uint32_t i;
        for (i = 0u; i < core->max_cells; ++i) {
            lv_cell_slot *s = &core->slots[i];
            cell_snapshot sn;
            if (atomic_load_explicit(&s->used, memory_order_relaxed) == 0u ||
                atomic_load_explicit(&s->id_instance, memory_order_relaxed) !=
                    id->instance) {
                continue;
            }
            if (!cell_slot_snapshot(s, &sn)) {
                unstable = true;
                break;
            }
            if (sn.used && cell_id_equal(&sn.id, id)) {
                *out = sn;
                if (out_index != NULL) {
                    *out_index = i;
                }
                return true;
            }
        }
        if (!unstable) {
            return false;
        }
    }
    return false;
}

/* Acquire a per-slot refcount on the slot that currently carries id. The
 * post-increment snapshot verification pairs with cell_add_impl, which begins
 * its seqlock write (seq_cst) and then checks refs==0 before reusing a slot. */
static bool cell_slot_acquire_ref(lv_cell_core *core, const lv_cell_id *id,
                                  uint32_t *out_index, cell_snapshot *out) {
    uint32_t outer;
    for (outer = 0u; outer < CELL_REF_RETRIES; ++outer) {
        uint32_t i;
        bool unstable = false;
        for (i = 0u; i < core->max_cells; ++i) {
            lv_cell_slot *s = &core->slots[i];
            cell_snapshot sn;
            cell_snapshot sn2;
            if (atomic_load_explicit(&s->used, memory_order_relaxed) == 0u ||
                atomic_load_explicit(&s->id_instance, memory_order_relaxed) !=
                    id->instance) {
                continue;
            }
            if (!cell_slot_snapshot(s, &sn)) {
                unstable = true;
                continue;
            }
            if (!sn.used || !cell_id_equal(&sn.id, id)) {
                continue;
            }
            (void)atomic_fetch_add_explicit(&s->refs, 1u,
                                            memory_order_seq_cst);
            if (cell_slot_snapshot(s, &sn2) && sn2.used &&
                cell_id_equal(&sn2.id, id)) {
                *out_index = i;
                *out = sn2;
                return true;
            }
            (void)atomic_fetch_sub_explicit(&s->refs, 1u,
                                            memory_order_relaxed);
            unstable = true;
        }
        if (!unstable) {
            return false;
        }
        cell_cpu_relax();
    }
    return false;
}

static void cell_slot_release_ref(lv_cell_core *core, uint32_t index) {
    (void)atomic_fetch_sub_explicit(&core->slots[index].refs, 1u,
                                    memory_order_release);
}

static lv_cell_slot *find_slot_locked(lv_cell_core *core,
                                      const lv_cell_id *id) {
    cell_snapshot sn;
    uint32_t index;
    if (!cell_find_snapshot(core, id, &sn, &index)) {
        return NULL;
    }
    return &core->slots[index];
}

static lv_err add_parent_state_error(uint32_t state) {
    switch (state) {
    case LV_CELL_READY:
    case LV_CELL_RUNNING:
        return LV_OK;
    case LV_CELL_DRAINING:
    case LV_CELL_DRAINED:
        return LV_E_DRAINING;
    case LV_CELL_DESTROYED:
    case LV_CELL_FAILED:
        return LV_E_DESTROYED;
    default:
        return LV_E_NOT_READY;
    }
}

static lv_err admit_state_error(uint32_t state) {
    switch (state) {
    case LV_CELL_RUNNING:
        return LV_OK;
    case LV_CELL_DRAINING:
    case LV_CELL_DRAINED:
        return LV_E_DRAINING;
    case LV_CELL_DESTROYED:
    case LV_CELL_FAILED:
        return LV_E_DESTROYED;
    default:
        return LV_E_NOT_READY;
    }
}

static bool edge_allowed(uint32_t from, uint32_t to) {
    switch (from) {
    case LV_CELL_CREATED:
        return to == (uint32_t)LV_CELL_LOADING || to == (uint32_t)LV_CELL_FAILED;
    case LV_CELL_LOADING:
        return to == (uint32_t)LV_CELL_READY || to == (uint32_t)LV_CELL_FAILED;
    case LV_CELL_READY:
        return to == (uint32_t)LV_CELL_RUNNING ||
               to == (uint32_t)LV_CELL_DRAINING ||
               to == (uint32_t)LV_CELL_FAILED;
    case LV_CELL_RUNNING:
        return to == (uint32_t)LV_CELL_DRAINING || to == (uint32_t)LV_CELL_FAILED;
    case LV_CELL_DRAINING:
        return to == (uint32_t)LV_CELL_DRAINED || to == (uint32_t)LV_CELL_FAILED;
    case LV_CELL_DRAINED:
        return to == (uint32_t)LV_CELL_DESTROYED || to == (uint32_t)LV_CELL_FAILED;
    case LV_CELL_FAILED:
        return to == (uint32_t)LV_CELL_DESTROYED;
    default:
        return false;
    }
}

/* Walk the actor and all ancestors using lock-free snapshots. */
static lv_err check_chain_snapshot(lv_cell_core *core, const lv_cell_id *actor,
                                   uint32_t *out_mode) {
    cell_snapshot cur;
    uint32_t depth = 0u;
    uint32_t index;

    if (!cell_find_snapshot(core, actor, &cur, &index)) {
        return LV_E_STALE_HANDLE;
    }
    if (out_mode != NULL) {
        *out_mode = cur.mode;
    }
    for (;;) {
        lv_err err = admit_state_error(cur.state);
        cell_snapshot next;
        if (err != LV_OK) {
            return err;
        }
        if (cell_id_is_zero(&cur.parent)) {
            return LV_OK;
        }
        if (cur.parent_index < core->max_cells) {
            if (!cell_slot_snapshot(&core->slots[cur.parent_index], &next)) {
                return LV_E_STALE_HANDLE;
            }
            if (next.used && cell_id_equal(&next.id, &cur.parent)) {
                cur = next;
                depth += 1u;
                if (depth > core->max_cells) {
                    return LV_E_INTERNAL;
                }
                continue;
            }
        }
        if (!cell_find_snapshot(core, &cur.parent, &next, &index)) {
            return LV_E_STALE_HANDLE;
        }
        cur = next;
        depth += 1u;
        if (depth > core->max_cells) {
            return LV_E_INTERNAL;
        }
    }
}

/* Re-check the whole chain after the reservation increments, using seq_cst
 * state/retiring loads and verifying the slot identity after the loads. */
static lv_err reserve_recheck_chain(lv_cell_core *core,
                                    uint32_t start_index,
                                    const lv_cell_id *actor,
                                    uint32_t *out_mode) {
    lv_cell_id current = *actor;
    uint32_t index = start_index;
    uint32_t depth = 0u;
    bool first = true;
    for (;;) {
        cell_snapshot sn2;
        lv_cell_slot *s;
        uint32_t st;
        uint32_t retiring;
        lv_err err;
        if (index >= core->max_cells) {
            return LV_E_STALE_HANDLE;
        }
        s = &core->slots[index];
        st = atomic_load_explicit(&s->state, memory_order_seq_cst);
        retiring = atomic_load_explicit(&s->retiring, memory_order_seq_cst);
        if (!cell_slot_snapshot(s, &sn2) || !sn2.used ||
            !cell_id_equal(&sn2.id, &current)) {
            return LV_E_STALE_HANDLE;
        }
        if (first) {
            if (out_mode != NULL) {
                *out_mode = sn2.mode;
            }
            first = false;
        }
        err = admit_state_error(st);
        if (err != LV_OK) {
            return err;
        }
        if (retiring != 0u) {
            return LV_E_DESTROYED;
        }
        if (cell_id_is_zero(&sn2.parent)) {
            return LV_OK;
        }
        if (sn2.parent_index < core->max_cells) {
            index = sn2.parent_index;
        } else {
            cell_snapshot parent_sn;
            if (!cell_find_snapshot(core, &sn2.parent, &parent_sn, &index)) {
                return LV_E_STALE_HANDLE;
            }
        }
        current = sn2.parent;
        depth += 1u;
        if (depth > core->max_cells) {
            return LV_E_INTERNAL;
        }
    }
}

/* ---------------------------------------------------------------- create */

lv_err lvmps_cell_core_create(const lv_cell_core_config *cfg,
                              lv_cell_core **out) {
    lv_cell_core *core = NULL;
    lv_cell_slot *slots = NULL;
    size_t slots_bytes;
    void *mem = NULL;
    lv_err err;
    uint32_t i;

    if (cfg == NULL || out == NULL || cfg->arena == NULL || cfg->realm == 0u ||
        cfg->max_cells < 1u || cfg->flags != 0u) {
        return LV_E_INTERNAL;
    }
    err = lvmps_arena_alloc(cfg->arena, sizeof(*core), 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    core = (lv_cell_core *)mem;
    memset(core, 0, sizeof(*core));

    slots_bytes = (size_t)cfg->max_cells * sizeof(*slots);
    if (slots_bytes / sizeof(*slots) != (size_t)cfg->max_cells) {
        return LV_E_ARENA_FULL;
    }
    mem = NULL;
    err = lvmps_arena_alloc(cfg->arena, slots_bytes, 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    slots = (lv_cell_slot *)mem;
    memset(slots, 0, slots_bytes);
    for (i = 0u; i < cfg->max_cells; ++i) {
        cell_slot_zero_init(&slots[i]);
    }

    atomic_flag_clear(&core->lock);
    core->arena = cfg->arena;
    core->realm = cfg->realm;
    core->max_cells = cfg->max_cells;
    core->next_instance = 0u;
    core->slots = slots;
    *out = core;
    return LV_OK;
}

/* Shared add path. enforce_restricted_parent is true for the public M0 entry
 * and false for the M4 internal extension (explicit grant already validated). */
static lv_err cell_add_impl(lv_cell_core *core, const lv_cell_spec *spec,
                            uint32_t mode, bool enforce_restricted_parent,
                            lv_cell_id *out_id) {
    cell_snapshot parent_snap;
    uint32_t parent_index = CELL_SLOT_NONE;
    lv_cell_slot *slot = NULL;
    lv_cell_id parent_id;
    lv_mono_time now;
    uint32_t i;
    uint32_t slot_index = 0u;
    lv_err err;
    bool is_root;
    bool old_used;
    uint64_t old_gen;
    uint64_t gen;
    uint64_t inst;
    uint32_t old_parent_index = CELL_SLOT_NONE;
    lv_cell_id old_parent_id = {0u, 0u, 0u};

    parent_id = spec->parent;
    is_root = cell_id_is_zero(&parent_id);
    if (!is_root && !lvmps_cell_id_valid(parent_id)) {
        return LV_E_INTERNAL;
    }

    err = lvmps_clock_mono(&now);
    if (err != LV_OK) {
        return LV_E_INTERNAL;
    }

    (void)cell_spin_lock(&core->lock);
    if (!is_root) {
        if (!cell_find_snapshot(core, &parent_id, &parent_snap, &parent_index)) {
            (void)cell_spin_unlock(&core->lock);
            return LV_E_STALE_HANDLE;
        }
        err = add_parent_state_error(parent_snap.state);
        if (err != LV_OK) {
            (void)cell_spin_unlock(&core->lock);
            return err;
        }
        if (enforce_restricted_parent &&
            parent_snap.mode != (uint32_t)LV_MODE_RESTRICTED) {
            (void)cell_spin_unlock(&core->lock);
            return LV_E_OUT_OF_SCOPE;
        }
    }
    for (;;) {
        slot = NULL;
        for (i = 0u; i < core->max_cells; ++i) {
            lv_cell_slot *cand = &core->slots[i];
            uint32_t used = atomic_load_explicit(&cand->used,
                                                 memory_order_relaxed);
            uint32_t state = atomic_load_explicit(&cand->state,
                                                  memory_order_relaxed);
            if (used == 0u || state == (uint32_t)LV_CELL_DESTROYED) {
                slot = cand;
                slot_index = i;
                break;
            }
        }
        if (slot == NULL) {
            (void)cell_spin_unlock(&core->lock);
            return LV_E_ARENA_FULL;
        }
        old_used = atomic_load_explicit(&slot->used, memory_order_relaxed) != 0u;
        old_gen = atomic_load_explicit(&slot->id_generation,
                                       memory_order_relaxed);
        old_parent_index = CELL_SLOT_NONE;
        if (old_used) {
            old_parent_index = atomic_load_explicit(&slot->parent_index,
                                                    memory_order_relaxed);
            old_parent_id.realm = atomic_load_explicit(&slot->parent_realm,
                                                       memory_order_relaxed);
            old_parent_id.instance =
                atomic_load_explicit(&slot->parent_instance,
                                     memory_order_relaxed);
            old_parent_id.generation =
                atomic_load_explicit(&slot->parent_generation,
                                     memory_order_relaxed);
        }
        if (old_used && old_gen == UINT64_MAX) {
            (void)cell_spin_unlock(&core->lock);
            return LV_E_ARENA_FULL;
        }
        /* Claim the slot write and make sure no reserve/release reader still
         * holds a reference to the previous occupant before overwriting. */
        cell_slot_write_begin(slot);
        if (atomic_load_explicit(&slot->refs, memory_order_seq_cst) != 0u) {
            cell_slot_write_end(slot);
            cell_cpu_relax();
            continue;
        }
        /* Re-validate the candidate (nothing else mutates under core->lock). */
        if ((old_used ? (atomic_load_explicit(&slot->used,
                                             memory_order_relaxed) != 0u &&
                         atomic_load_explicit(&slot->state,
                                              memory_order_relaxed) ==
                             (uint32_t)LV_CELL_DESTROYED)
                  : (atomic_load_explicit(&slot->used,
                                          memory_order_relaxed) == 0u))) {
            break;
        }
        cell_slot_write_end(slot);
    }
    inst = core->next_instance + 1u;
    if (inst == 0u) {
        cell_slot_write_end(slot);
        (void)cell_spin_unlock(&core->lock);
        return LV_E_INTERNAL;
    }
    core->next_instance = inst;
    gen = old_used ? old_gen + 1u : 1u;
    if (old_used && old_parent_index < core->max_cells) {
        lv_cell_slot *ps = &core->slots[old_parent_index];
        if (atomic_load_explicit(&ps->used, memory_order_relaxed) != 0u &&
            atomic_load_explicit(&ps->id_realm, memory_order_relaxed) ==
                old_parent_id.realm &&
            atomic_load_explicit(&ps->id_instance, memory_order_relaxed) ==
                old_parent_id.instance &&
            atomic_load_explicit(&ps->id_generation, memory_order_relaxed) ==
                old_parent_id.generation) {
            for (;;) {
                uint32_t cc = atomic_load_explicit(&ps->child_count,
                                                   memory_order_relaxed);
                uint32_t nc = cc > 0u ? cc - 1u : 0u;
                if (atomic_compare_exchange_weak_explicit(
                        &ps->child_count, &cc, nc, memory_order_relaxed,
                        memory_order_relaxed)) {
                    break;
                }
            }
        }
    }
    atomic_store_explicit(&slot->child_count, 0u, memory_order_relaxed);
    atomic_store_explicit(&slot->used, 1u, memory_order_relaxed);
    atomic_store_explicit(&slot->id_realm, core->realm, memory_order_relaxed);
    atomic_store_explicit(&slot->id_instance, inst, memory_order_relaxed);
    atomic_store_explicit(&slot->id_generation, gen, memory_order_relaxed);
    atomic_store_explicit(&slot->parent_realm, is_root ? 0u : parent_id.realm,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->parent_instance,
                          is_root ? 0u : parent_id.instance,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->parent_generation,
                          is_root ? 0u : parent_id.generation,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->parent_index,
                          is_root ? CELL_SLOT_NONE : parent_index,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->state, (uint32_t)LV_CELL_CREATED,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->mode, mode, memory_order_relaxed);
    atomic_store_explicit(&slot->roles, spec->roles, memory_order_relaxed);
    atomic_store_explicit(&slot->max_inflight, spec->max_inflight,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->in_flight, 0u, memory_order_relaxed);
    atomic_store_explicit(&slot->quota_units, spec->quota_units,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->reserved_units, 0u, memory_order_relaxed);
    atomic_store_explicit(&slot->image_ref, spec->image_ref,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->control_gen, 1u, memory_order_relaxed);
    atomic_store_explicit(&slot->created_ns, now.ns, memory_order_relaxed);
    atomic_store_explicit(&slot->created_boot_generation,
                          now.boot_generation, memory_order_relaxed);
    atomic_store_explicit(&slot->retiring, 0u, memory_order_relaxed);
    cell_slot_write_end(slot);
    if (!is_root) {
        (void)atomic_fetch_add_explicit(&core->slots[parent_index].child_count,
                                        1u, memory_order_relaxed);
    }
    *out_id = (lv_cell_id){core->realm, inst, gen};
    (void)slot_index;
    (void)cell_spin_unlock(&core->lock);
    return LV_OK;
}

lv_err lvmps_cell_core_add(lv_cell_core *core, const lv_cell_spec *spec,
                           lv_cell_id *out_id) {
    if (core == NULL || spec == NULL || out_id == NULL ||
        spec->max_inflight < 1u || spec->reserved != 0u) {
        return LV_E_INTERNAL;
    }
    if (spec->mode == (uint32_t)LV_MODE_UNRESTRICTED) {
        return LV_E_OUT_OF_SCOPE;
    }
    if (spec->mode != (uint32_t)LV_MODE_RESTRICTED) {
        return LV_E_INTERNAL;
    }
    return cell_add_impl(core, spec, spec->mode, true, out_id);
}

lv_err lvmps_cell_internal_add_ex(lv_cell_core *core, const lv_cell_spec *spec,
                                  uint32_t mode, lv_cell_id *out_id) {
    if (core == NULL || spec == NULL || out_id == NULL ||
        spec->max_inflight < 1u || spec->reserved != 0u) {
        return LV_E_INTERNAL;
    }
    if (mode != (uint32_t)LV_MODE_RESTRICTED &&
        mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        return LV_E_INTERNAL;
    }
    if (spec->mode != mode) {
        return LV_E_INTERNAL;
    }
    return cell_add_impl(core, spec, mode, false, out_id);
}

static lv_err cell_transition_blocked(lv_cell_core *core, lv_cell_slot *slot,
                                      const lv_cell_id *id) {
    uint32_t i;
    uint32_t in_flight;
    uint64_t reserved;
    for (i = 0u; i < core->max_cells; ++i) {
        cell_snapshot sn;
        if (!cell_slot_snapshot(&core->slots[i], &sn)) {
            continue;
        }
        if (sn.used && sn.state != (uint32_t)LV_CELL_DESTROYED &&
            sn.parent.realm == id->realm && sn.parent.instance == id->instance &&
            sn.parent.generation == id->generation) {
            return LV_E_DRAINING;
        }
    }
    in_flight = atomic_load_explicit(&slot->in_flight, memory_order_seq_cst);
    reserved = atomic_load_explicit(&slot->reserved_units,
                                    memory_order_seq_cst);
    if (in_flight != 0u || reserved != 0u) {
        return LV_E_DRAINING;
    }
    return LV_OK;
}

lv_err lvmps_cell_core_transition(lv_cell_core *core, const lv_cell_id *id,
                                  uint32_t to_state) {
    cell_snapshot sn;
    lv_cell_slot *slot;
    uint32_t index;
    lv_err err = LV_OK;

    if (core == NULL || id == NULL || !cell_state_valid(to_state)) {
        return LV_E_INTERNAL;
    }
    (void)cell_spin_lock(&core->lock);
    if (!cell_find_snapshot(core, id, &sn, &index)) {
        (void)cell_spin_unlock(&core->lock);
        return LV_E_STALE_HANDLE;
    }
    slot = &core->slots[index];
    if (sn.state == (uint32_t)LV_CELL_DESTROYED) {
        (void)cell_spin_unlock(&core->lock);
        return LV_E_DESTROYED;
    }
    if (!edge_allowed(sn.state, to_state)) {
        (void)cell_spin_unlock(&core->lock);
        return LV_E_NOT_READY;
    }
    if (to_state == (uint32_t)LV_CELL_DESTROYED) {
        uint32_t expected = 0u;
        if (!atomic_compare_exchange_strong_explicit(
                &slot->retiring, &expected, 1u, memory_order_seq_cst,
                memory_order_relaxed)) {
            (void)cell_spin_unlock(&core->lock);
            return LV_E_DRAINING;
        }
        if (cell_transition_blocked(core, slot, id) != LV_OK) {
            atomic_store_explicit(&slot->retiring, 0u, memory_order_release);
            (void)cell_spin_unlock(&core->lock);
            return LV_E_DRAINING;
        }
    }
    cell_slot_write_begin(slot);
    atomic_store_explicit(&slot->state, to_state, memory_order_seq_cst);
    cell_slot_write_end(slot);
    (void)cell_spin_unlock(&core->lock);
    return err;
}

lv_err lvmps_cell_core_get(lv_cell_core *core, const lv_cell_id *id,
                           lv_cell_info *out) {
    cell_snapshot sn;
    uint32_t index;

    if (core == NULL || id == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (!cell_find_snapshot(core, id, &sn, &index)) {
        return LV_E_STALE_HANDLE;
    }
    memset(out, 0, sizeof(*out));
    out->id = sn.id;
    out->parent = sn.parent;
    out->state = sn.state;
    out->mode = sn.mode;
    out->roles = sn.roles;
    out->children = atomic_load_explicit(&core->slots[index].child_count,
                                           memory_order_relaxed);
    out->in_flight = sn.in_flight;
    out->max_inflight = sn.max_inflight;
    out->quota_units = sn.quota_units;
    out->reserved_units = sn.reserved_units;
    out->image_ref = sn.image_ref;
    out->control_gen = sn.control_gen;
    out->created_at = sn.created_at;
    out->reserved0 = 0u;
    out->reserved1 = 0u;
    return LV_OK;
}

lv_err lvmps_cell_core_children(lv_cell_core *core, const lv_cell_id *parent,
                                lv_cell_id *out, size_t cap, size_t *out_count) {
    bool roots;
    size_t total = 0u;
    size_t written = 0u;
    uint32_t i;

    if (core == NULL || parent == NULL || out_count == NULL ||
        (cap > 0u && out == NULL)) {
        return LV_E_INTERNAL;
    }
    roots = cell_id_is_zero(parent);
    if (!roots && !lvmps_cell_id_valid(*parent)) {
        return LV_E_INTERNAL;
    }
    (void)cell_spin_lock(&core->lock);
    if (!roots && find_slot_locked(core, parent) == NULL) {
        (void)cell_spin_unlock(&core->lock);
        return LV_E_STALE_HANDLE;
    }
    for (i = 0u; i < core->max_cells; ++i) {
        cell_snapshot sn;
        if (!cell_slot_snapshot(&core->slots[i], &sn)) {
            continue;
        }
        if (!sn.used || sn.parent.realm != parent->realm ||
            sn.parent.instance != parent->instance ||
            sn.parent.generation != parent->generation) {
            continue;
        }
        if (written < cap) {
            out[written] = sn.id;
            written += 1u;
        }
        total += 1u;
    }
    (void)cell_spin_unlock(&core->lock);
    *out_count = total;
    return total > cap ? LV_E_ARENA_FULL : LV_OK;
}

/* ----------------------------------------------------- internal gate hooks */

lv_err lvmps_cell_internal_check_admit(lv_cell_core *core,
                                       const lv_cell_id *actor,
                                       uint32_t *out_mode) {
    if (core == NULL || actor == NULL) {
        return LV_E_INTERNAL;
    }
    return check_chain_snapshot(core, actor, out_mode);
}

lv_err lvmps_cell_internal_reserve(lv_cell_core *core, const lv_cell_id *actor,
                                   uint64_t units, uint32_t *out_mode) {
    cell_snapshot sn;
    uint32_t index;
    lv_cell_slot *slot;
    uint64_t quota;
    uint32_t max_inf;
    lv_err err;

    if (core == NULL || actor == NULL) {
        return LV_E_INTERNAL;
    }
    if (!cell_slot_acquire_ref(core, actor, &index, &sn)) {
        return LV_E_STALE_HANDLE;
    }
    slot = &core->slots[index];
    quota = sn.quota_units;
    max_inf = sn.max_inflight;
    for (;;) {
        uint64_t cur = atomic_load_explicit(&slot->reserved_units,
                                            memory_order_relaxed);
        if (units > quota || cur > quota - units) {
            cell_slot_release_ref(core, index);
            return LV_E_POOL_FULL;
        }
        if (atomic_compare_exchange_weak_explicit(
                &slot->reserved_units, &cur, cur + units,
                memory_order_seq_cst, memory_order_relaxed)) {
            break;
        }
    }
    for (;;) {
        uint32_t cur = atomic_load_explicit(&slot->in_flight,
                                            memory_order_relaxed);
        if (cur >= max_inf) {
            (void)atomic_fetch_sub_explicit(&slot->reserved_units, units,
                                            memory_order_seq_cst);
            cell_slot_release_ref(core, index);
            return LV_E_POOL_FULL;
        }
        if (atomic_compare_exchange_weak_explicit(
                &slot->in_flight, &cur, cur + 1u, memory_order_seq_cst,
                memory_order_relaxed)) {
            break;
        }
    }
    err = reserve_recheck_chain(core, index, actor, out_mode);
    if (err != LV_OK) {
        (void)atomic_fetch_sub_explicit(&slot->in_flight, 1u,
                                        memory_order_seq_cst);
        (void)atomic_fetch_sub_explicit(&slot->reserved_units, units,
                                        memory_order_seq_cst);
        cell_slot_release_ref(core, index);
        return err;
    }
    cell_slot_release_ref(core, index);
    return LV_OK;
}

lv_err lvmps_cell_internal_release(lv_cell_core *core, const lv_cell_id *actor,
                                   uint64_t units) {
    cell_snapshot sn;
    uint32_t index;
    lv_cell_slot *slot;

    if (core == NULL || actor == NULL) {
        return LV_E_INTERNAL;
    }
    if (!cell_slot_acquire_ref(core, actor, &index, &sn)) {
        return LV_E_STALE_HANDLE;
    }
    slot = &core->slots[index];
    for (;;) {
        uint32_t cur = atomic_load_explicit(&slot->in_flight,
                                            memory_order_relaxed);
        if (cur == 0u) {
            cell_slot_release_ref(core, index);
            return LV_E_INTERNAL;
        }
        if (atomic_compare_exchange_weak_explicit(
                &slot->in_flight, &cur, cur - 1u, memory_order_seq_cst,
                memory_order_relaxed)) {
            break;
        }
    }
    for (;;) {
        uint64_t cur = atomic_load_explicit(&slot->reserved_units,
                                            memory_order_relaxed);
        if (cur < units) {
            (void)atomic_fetch_add_explicit(&slot->in_flight, 1u,
                                            memory_order_seq_cst);
            cell_slot_release_ref(core, index);
            return LV_E_INTERNAL;
        }
        if (atomic_compare_exchange_weak_explicit(
                &slot->reserved_units, &cur, cur - units,
                memory_order_seq_cst, memory_order_relaxed)) {
            break;
        }
    }
    cell_slot_release_ref(core, index);
    return LV_OK;
}
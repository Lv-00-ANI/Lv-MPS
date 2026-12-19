/* lv-MPS v1.11 CellCore: identity, parent/child relation, eight-state guard,
 * mode tag, quota/in-flight counters and read-only snapshots.
 *
 * Implementation notes:
 *   - All public operations are linearizable under one core mutex. Critical
 *     sections are short and invoke no callbacks/plugins.
 *   - The registry is a fixed slot array allocated from the caller arena at
 *     create time; add never allocates. A DESTROYED slot may be reused with a
 *     strictly higher generation; old IDs then become unknown (LV_E_STALE_HANDLE)
 *     and can never alias the new cell (ABA guard).
 *   - "children" counts every direct child recorded in the registry, including
 *     DESTROYED children (the registry is historical); the DESTROYED guard
 *     separately requires that no child is non-terminal.
 *   - M0 accepts LV_MODE_RESTRICTED only; unrestricted creation fails closed
 *     with LV_E_OUT_OF_SCOPE / LV_REASON_MODE_VIOLATION (explicit grant is M4).
 *     M4 adds the internal lvmps_cell_internal_add_ex() entry used only by the
 *     mode service after it validated an explicit ModeGrant; the public entry
 *     above is unchanged.
 */
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>

#include <pthread.h>
#include <string.h>

#include "../../internal/cell/cell_internal.h"

typedef struct lv_cell_slot {
    uint8_t used;
    uint8_t reserved_pad[7];
    lv_cell_id id;
    lv_cell_id parent;
    uint32_t state;
    uint32_t mode;
    uint32_t roles;
    uint32_t max_inflight;
    uint32_t in_flight;
    uint32_t reserved0;
    uint64_t quota_units;
    uint64_t reserved_units;
    uint64_t image_ref;
    uint64_t control_gen;
    lv_mono_time created_at;
} lv_cell_slot;

struct lv_cell_core {
    lv_arena *arena;
    uint64_t realm;
    uint32_t max_cells;
    uint32_t reserved0;
    uint64_t next_instance;
    pthread_mutex_t lock;
    lv_cell_slot *slots;
};

static bool cell_id_is_zero(const lv_cell_id *id) {
    return id->realm == 0u && id->instance == 0u && id->generation == 0u;
}

static bool cell_state_valid(uint32_t state) {
    return state <= (uint32_t)LV_CELL_FAILED;
}

static lv_cell_slot *find_slot_locked(lv_cell_core *core, const lv_cell_id *id) {
    uint32_t i;
    if (!lvmps_cell_id_valid(*id)) {
        return NULL;
    }
    for (i = 0u; i < core->max_cells; ++i) {
        lv_cell_slot *s = &core->slots[i];
        if (s->used != 0u && s->id.realm == id->realm &&
            s->id.instance == id->instance &&
            s->id.generation == id->generation) {
            return s;
        }
    }
    return NULL;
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

static uint32_t count_children_locked(const lv_cell_core *core,
                                      const lv_cell_id *parent) {
    uint32_t i;
    uint32_t n = 0u;
    for (i = 0u; i < core->max_cells; ++i) {
        const lv_cell_slot *s = &core->slots[i];
        if (s->used != 0u && s->parent.realm == parent->realm &&
            s->parent.instance == parent->instance &&
            s->parent.generation == parent->generation) {
            n += 1u;
        }
    }
    return n;
}

/* Walk the actor and all ancestors. Caller holds core->lock. */
static lv_err check_chain_locked(lv_cell_core *core, const lv_cell_id *actor,
                                 uint32_t *out_mode) {
    lv_cell_slot *cur;
    uint32_t depth = 0u;

    cur = find_slot_locked(core, actor);
    if (cur == NULL) {
        return LV_E_STALE_HANDLE;
    }
    if (out_mode != NULL) {
        *out_mode = cur->mode;
    }
    for (;;) {
        lv_err err = admit_state_error(cur->state);
        if (err != LV_OK) {
            return err;
        }
        if (cell_id_is_zero(&cur->parent)) {
            return LV_OK;
        }
        cur = find_slot_locked(core, &cur->parent);
        if (cur == NULL) {
            /* A live cell's parent chain must resolve; a dangling link is a
             * stale identity, never a pass. */
            return LV_E_STALE_HANDLE;
        }
        depth += 1u;
        if (depth > core->max_cells) {
            return LV_E_INTERNAL;
        }
    }
}

lv_err lvmps_cell_core_create(const lv_cell_core_config *cfg,
                              lv_cell_core **out) {
    lv_cell_core *core = NULL;
    lv_cell_slot *slots = NULL;
    size_t slots_bytes;
    void *mem = NULL;
    lv_err err;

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

    if (pthread_mutex_init(&core->lock, NULL) != 0) {
        return LV_E_INTERNAL;
    }
    core->arena = cfg->arena;
    core->realm = cfg->realm;
    core->max_cells = cfg->max_cells;
    core->next_instance = 0u;
    core->slots = slots;
    *out = core;
    return LV_OK;
}

/* Shared add path. enforce_restricted_parent is true for the public M0 entry
 * (a restricted parent can only create a restricted child; there are no
 * unrestricted parents on that path) and false for the M4 internal extension,
 * where the mode service has already validated an explicit grant and the
 * restricted-parent authority rule. */
static lv_err cell_add_impl(lv_cell_core *core, const lv_cell_spec *spec,
                            uint32_t mode, bool enforce_restricted_parent,
                            lv_cell_id *out_id) {
    lv_cell_slot *parent_slot = NULL;
    lv_cell_slot *slot = NULL;
    lv_cell_id parent_id;
    lv_mono_time now;
    uint32_t i;
    lv_err err;
    bool is_root;

    parent_id = spec->parent;
    is_root = cell_id_is_zero(&parent_id);
    if (!is_root && !lvmps_cell_id_valid(parent_id)) {
        return LV_E_INTERNAL;
    }

    err = lvmps_clock_mono(&now);
    if (err != LV_OK) {
        return LV_E_INTERNAL;
    }

    if (pthread_mutex_lock(&core->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (!is_root) {
        parent_slot = find_slot_locked(core, &parent_id);
        if (parent_slot == NULL) {
            pthread_mutex_unlock(&core->lock);
            return LV_E_STALE_HANDLE;
        }
        err = add_parent_state_error(parent_slot->state);
        if (err != LV_OK) {
            pthread_mutex_unlock(&core->lock);
            return err;
        }
        if (enforce_restricted_parent &&
            parent_slot->mode != (uint32_t)LV_MODE_RESTRICTED) {
            /* M0: a restricted parent can only create restricted children;
             * unrestricted parents cannot exist here, and any other parent
             * mode cannot silently launder into a restricted child. */
            pthread_mutex_unlock(&core->lock);
            return LV_E_OUT_OF_SCOPE;
        }
    }
    for (i = 0u; i < core->max_cells; ++i) {
        lv_cell_slot *cand = &core->slots[i];
        if (cand->used == 0u ||
            cand->state == (uint32_t)LV_CELL_DESTROYED) {
            slot = cand;
            break;
        }
    }
    if (slot == NULL) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_ARENA_FULL;
    }

    /* Reuse of a DESTROYED slot advances generation; a fresh slot starts at 1.
     * generation never moves backwards for a slot. */
    if (slot->used != 0u && slot->id.generation == UINT64_MAX) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_ARENA_FULL;
    }
    {
        uint64_t gen = slot->used != 0u ? slot->id.generation + 1u : 1u;
        uint64_t inst = core->next_instance + 1u;
        if (inst == 0u) {
            pthread_mutex_unlock(&core->lock);
            return LV_E_INTERNAL;
        }
        core->next_instance = inst;
        memset(slot, 0, sizeof(*slot));
        slot->used = 1u;
        slot->id.realm = core->realm;
        slot->id.instance = inst;
        slot->id.generation = gen;
        slot->parent = is_root ? (lv_cell_id){0u, 0u, 0u} : parent_id;
        slot->state = (uint32_t)LV_CELL_CREATED;
        slot->mode = mode;
        slot->roles = spec->roles;
        slot->max_inflight = spec->max_inflight;
        slot->in_flight = 0u;
        slot->quota_units = spec->quota_units;
        slot->reserved_units = 0u;
        slot->image_ref = spec->image_ref;
        slot->control_gen = 1u;
        slot->created_at = now;
        *out_id = slot->id;
    }
    pthread_mutex_unlock(&core->lock);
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

lv_err lvmps_cell_core_transition(lv_cell_core *core, const lv_cell_id *id,
                                  uint32_t to_state) {
    lv_cell_slot *slot;
    lv_err err = LV_OK;

    if (core == NULL || id == NULL || !cell_state_valid(to_state)) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&core->lock) != 0) {
        return LV_E_INTERNAL;
    }
    slot = find_slot_locked(core, id);
    if (slot == NULL) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_STALE_HANDLE;
    }
    if (slot->state == (uint32_t)LV_CELL_DESTROYED) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_DESTROYED;
    }
    if (!edge_allowed(slot->state, to_state)) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_NOT_READY;
    }
    if (to_state == (uint32_t)LV_CELL_DESTROYED) {
        uint32_t i;
        bool blocked = false;
        if (slot->in_flight != 0u || slot->reserved_units != 0u) {
            blocked = true;
        }
        for (i = 0u; i < core->max_cells && !blocked; ++i) {
            const lv_cell_slot *c = &core->slots[i];
            if (c->used != 0u &&
                c->parent.realm == slot->id.realm &&
                c->parent.instance == slot->id.instance &&
                c->parent.generation == slot->id.generation &&
                c->state != (uint32_t)LV_CELL_DESTROYED) {
                blocked = true;
            }
        }
        if (blocked) {
            pthread_mutex_unlock(&core->lock);
            return LV_E_DRAINING;
        }
    }
    slot->state = to_state;
    pthread_mutex_unlock(&core->lock);
    return err;
}

lv_err lvmps_cell_core_get(lv_cell_core *core, const lv_cell_id *id,
                           lv_cell_info *out) {
    lv_cell_slot *slot;

    if (core == NULL || id == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&core->lock) != 0) {
        return LV_E_INTERNAL;
    }
    slot = find_slot_locked(core, id);
    if (slot == NULL) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_STALE_HANDLE;
    }
    memset(out, 0, sizeof(*out));
    out->id = slot->id;
    out->parent = slot->parent;
    out->state = slot->state;
    out->mode = slot->mode;
    out->roles = slot->roles;
    out->children = count_children_locked(core, &slot->id);
    out->in_flight = slot->in_flight;
    out->max_inflight = slot->max_inflight;
    out->quota_units = slot->quota_units;
    out->reserved_units = slot->reserved_units;
    out->image_ref = slot->image_ref;
    out->control_gen = slot->control_gen;
    out->created_at = slot->created_at;
    out->reserved0 = 0u;
    out->reserved1 = 0u;
    pthread_mutex_unlock(&core->lock);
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
    if (pthread_mutex_lock(&core->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (!roots && find_slot_locked(core, parent) == NULL) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_STALE_HANDLE;
    }
    for (i = 0u; i < core->max_cells; ++i) {
        const lv_cell_slot *s = &core->slots[i];
        if (s->used == 0u || s->parent.realm != parent->realm ||
            s->parent.instance != parent->instance ||
            s->parent.generation != parent->generation) {
            continue;
        }
        if (written < cap) {
            out[written] = s->id;
            written += 1u;
        }
        total += 1u;
    }
    pthread_mutex_unlock(&core->lock);
    *out_count = total;
    return total > cap ? LV_E_ARENA_FULL : LV_OK;
}

/* ----------------------------------------------------- internal gate hooks */

lv_err lvmps_cell_internal_check_admit(lv_cell_core *core,
                                       const lv_cell_id *actor,
                                       uint32_t *out_mode) {
    lv_err err;
    if (core == NULL || actor == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&core->lock) != 0) {
        return LV_E_INTERNAL;
    }
    err = check_chain_locked(core, actor, out_mode);
    pthread_mutex_unlock(&core->lock);
    return err;
}

lv_err lvmps_cell_internal_reserve(lv_cell_core *core, const lv_cell_id *actor,
                                   uint64_t units, uint32_t *out_mode) {
    lv_cell_slot *slot;
    lv_err err;

    if (core == NULL || actor == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&core->lock) != 0) {
        return LV_E_INTERNAL;
    }
    err = check_chain_locked(core, actor, out_mode);
    if (err != LV_OK) {
        pthread_mutex_unlock(&core->lock);
        return err;
    }
    slot = find_slot_locked(core, actor);
    if (slot == NULL) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_STALE_HANDLE;
    }
    if (slot->in_flight >= slot->max_inflight) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_POOL_FULL;
    }
    if (units > slot->quota_units ||
        slot->reserved_units > slot->quota_units - units) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_POOL_FULL;
    }
    slot->in_flight += 1u;
    slot->reserved_units += units;
    pthread_mutex_unlock(&core->lock);
    return LV_OK;
}

lv_err lvmps_cell_internal_release(lv_cell_core *core, const lv_cell_id *actor,
                                   uint64_t units) {
    lv_cell_slot *slot;

    if (core == NULL || actor == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&core->lock) != 0) {
        return LV_E_INTERNAL;
    }
    slot = find_slot_locked(core, actor);
    if (slot == NULL) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_STALE_HANDLE;
    }
    if (slot->in_flight == 0u || slot->reserved_units < units) {
        pthread_mutex_unlock(&core->lock);
        return LV_E_INTERNAL;
    }
    slot->in_flight -= 1u;
    slot->reserved_units -= units;
    pthread_mutex_unlock(&core->lock);
    return LV_OK;
}

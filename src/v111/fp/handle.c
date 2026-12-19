/* lv-MPS v1.11 fixed point: handle table (M0.A1).
 *
 * Implements kernel/fixed_point.h handle contract:
 *   - the table, slots and lookup index live in the caller arena; no heap;
 *   - every issued token is 48 bytes and every token field participates in
 *     validation; any mutated field, foreign table, released token or
 *     cascaded descendant is rejected as LV_E_STALE_HANDLE with *out (and
 *     *out_info) untouched;
 *   - each slot reissue gets a strictly higher generation and a fresh
 *     resource_id; a slot whose 32-bit generation would wrap is permanently
 *     quarantined instead of wrapping (ABA guard);
 *   - the high 32 bits of resource_id carry a process-unique table serial so
 *     tokens of two tables created with identical configuration never
 *     collide; the low 32 bits carry the per-table issue ordinal;
 *   - derive records the parent slot and depth, forces LV_HANDLE_FLAG_DERIVED,
 *     lets a restricted parent derive only restricted children, and retire
 *     invalidates the whole descendant subtree transitively;
 *   - all public operations are linearizable through one internal mutex; no
 *     plugin/callback is ever invoked while the lock is held;
 *   - capacity exhaustion is a named LV_E_ARENA_FULL failure (never a silent
 *     reallocation or overwrite of live slots).
 *
 * Error mapping (fixed_point.h):
 *   invalid arguments / bad enum / non-zero reserved / invalid owner/type
 *       -> LV_E_INTERNAL
 *   released / mutated / foreign / cascaded token, double retire
 *       -> LV_E_STALE_HANDLE
 *   require: wrong type            -> LV_E_TYPE_MISMATCH
 *   require: wrong mode            -> LV_E_OUT_OF_SCOPE
 *   require: actor is not owner    -> LV_E_OWNER_MISMATCH
 *   derive: restricted parent -> unrestricted child -> LV_E_OUT_OF_SCOPE
 *   capacity exhausted / 32-bit issue ordinal exhausted -> LV_E_ARENA_FULL
 *
 * The table is standalone: it structurally validates lv_cell_id owner values
 * but cannot and does not check that the owner exists in a CellCore registry.
 * Existence/liveness of the owner is enforced by the integrating gate/CellCore
 * layer before issuing; the table never guesses.
 */
#include "internal/fp/fp_internal.h"

#include <lvmps/kernel/fixed_point.h>

#include <stdatomic.h>
#include <stdint.h>

#define FP_HANDLE_TABLE_MAGIC UINT64_C(0x4c56484e444c5431) /* "LVHNDLT1" */
#define FP_HANDLE_SLOT_NONE UINT32_MAX
#define FP_HANDLE_MAX_CAPACITY (UINT32_C(1) << 30)
#define FP_HANDLE_MAX_LOCAL_ID UINT64_C(0xffffffff)
#define FP_HANDLE_GENERATION_MAX UINT32_MAX

typedef struct fp_handle_slot {
    lv_handle token;          /* exact issued token; all fields validated */
    lv_cell_id owner;
    uint32_t parent_slot;     /* parent slot index or FP_HANDLE_SLOT_NONE */
    uint32_t depth;           /* 0 for root, parent.depth + 1 for derived */
    uint32_t live;            /* 1 live, 0 free/quarantined */
    uint32_t last_generation; /* last generation issued for this slot */
    uint32_t next_free;       /* intrusive free-list link */
    uint32_t index_next;      /* intrusive hash-bucket link */
    uint32_t reserved;
} fp_handle_slot;

struct lv_handle_table {
    uint64_t magic;
    pthread_mutex_t lock;
    lv_handle_config cfg;
    uint64_t serial;       /* process-unique table serial (high 32 bits of resource_id) */
    uint64_t next_local_id;/* next per-table issue ordinal, starts at 1 */
    uint32_t capacity;
    uint32_t index_cap;    /* power of two, >= 2 * capacity */
    uint32_t free_head;
    uint32_t reserved;
    uint32_t *buckets;
    fp_handle_slot *slots;
};

static _Atomic uint64_t fp_table_serial_counter = 0;

static bool fp_table_valid(const lv_handle_table *table)
{
    return table != NULL && table->magic == FP_HANDLE_TABLE_MAGIC &&
           table->slots != NULL && table->buckets != NULL;
}

static bool fp_token_equal(const lv_handle *a, const lv_handle *b)
{
    return a->issuance_domain == b->issuance_domain &&
           a->boot_generation == b->boot_generation &&
           a->pool_epoch == b->pool_epoch &&
           a->resource_id == b->resource_id &&
           a->generation == b->generation && a->type == b->type &&
           a->mode == b->mode && a->flags == b->flags;
}

static uint32_t fp_index_bucket(const lv_handle_table *table, uint64_t resource_id)
{
    uint64_t local_id = resource_id & UINT64_C(0xffffffff);
    return (uint32_t)(local_id & (uint64_t)(table->index_cap - 1u));
}

static void fp_index_insert(lv_handle_table *table, uint32_t slot_index,
                            uint64_t resource_id)
{
    uint32_t bucket = fp_index_bucket(table, resource_id);

    table->slots[slot_index].index_next = table->buckets[bucket];
    table->buckets[bucket] = slot_index;
}

static void fp_index_remove(lv_handle_table *table, uint32_t slot_index,
                            uint64_t resource_id)
{
    uint32_t bucket = fp_index_bucket(table, resource_id);
    uint32_t *link = &table->buckets[bucket];

    while (*link != FP_HANDLE_SLOT_NONE) {
        uint32_t current = *link;
        if (current == slot_index) {
            *link = table->slots[current].index_next;
            table->slots[current].index_next = FP_HANDLE_SLOT_NONE;
            return;
        }
        link = &table->slots[current].index_next;
    }
}

static uint32_t fp_index_find(const lv_handle_table *table, uint64_t resource_id)
{
    uint32_t bucket = fp_index_bucket(table, resource_id);
    uint32_t current = table->buckets[bucket];

    while (current != FP_HANDLE_SLOT_NONE) {
        if (table->slots[current].live != 0 &&
            table->slots[current].token.resource_id == resource_id) {
            return current;
        }
        current = table->slots[current].index_next;
    }
    return FP_HANDLE_SLOT_NONE;
}

/* Full-field token validation against the table and a live slot. Caller holds
 * the table lock. Returns the slot index or FP_HANDLE_SLOT_NONE. */
static uint32_t fp_resolve_locked(const lv_handle_table *table,
                                  const lv_handle *handle)
{
    uint64_t local_id;
    uint32_t slot_index;

    if (handle->issuance_domain != table->cfg.issuance_domain ||
        handle->boot_generation != table->cfg.boot_generation ||
        handle->pool_epoch != table->cfg.pool_epoch) {
        return FP_HANDLE_SLOT_NONE;
    }
    if ((handle->resource_id >> 32) != table->serial) {
        return FP_HANDLE_SLOT_NONE;
    }
    local_id = handle->resource_id & UINT64_C(0xffffffff);
    if (local_id == 0) {
        return FP_HANDLE_SLOT_NONE;
    }
    slot_index = fp_index_find(table, handle->resource_id);
    if (slot_index == FP_HANDLE_SLOT_NONE) {
        return FP_HANDLE_SLOT_NONE;
    }
    if (table->slots[slot_index].live == 0 ||
        !fp_token_equal(&table->slots[slot_index].token, handle)) {
        return FP_HANDLE_SLOT_NONE;
    }
    return slot_index;
}

static void fp_fill_info(const lv_handle_table *table, uint32_t slot_index,
                         lv_obj_info *out)
{
    const fp_handle_slot *slot = &table->slots[slot_index];

    memset(out, 0, sizeof(*out));
    out->owner = slot->owner;
    out->resource_id = slot->token.resource_id;
    out->generation = slot->token.generation;
    out->type = slot->token.type;
    out->mode = slot->token.mode;
    out->flags = slot->token.flags;
    if (slot->parent_slot != FP_HANDLE_SLOT_NONE) {
        out->has_parent = 1;
        out->depth = slot->depth;
        out->parent = table->slots[slot->parent_slot].token;
    } else {
        out->has_parent = 0;
        out->depth = 0;
        memset(&out->parent, 0, sizeof(out->parent));
    }
}

static bool fp_spec_valid(const lv_handle_spec *spec)
{
    if (!lvmps_cell_id_valid(spec->owner)) {
        return false;
    }
    if (spec->type == 0) {
        return false;
    }
    if (spec->mode != LV_MODE_RESTRICTED && spec->mode != LV_MODE_UNRESTRICTED) {
        return false;
    }
    if (spec->flags != 0 || spec->reserved != 0) {
        return false;
    }
    return true;
}

/* Release a dead slot: push it on the free list unless its generation counter
 * is exhausted, in which case the slot is quarantined forever. The parent link
 * is deliberately preserved so a cascade scan can still walk chains through
 * already-released nodes; it is overwritten on the next allocation. */
static void fp_release_slot_locked(lv_handle_table *table, uint32_t slot_index)
{
    fp_handle_slot *slot = &table->slots[slot_index];

    slot->live = 0;
    slot->index_next = FP_HANDLE_SLOT_NONE;
    if (slot->last_generation == FP_HANDLE_GENERATION_MAX) {
        slot->next_free = FP_HANDLE_SLOT_NONE;
        return;
    }
    slot->next_free = table->free_head;
    table->free_head = slot_index;
}

/* Caller holds the lock. Performs all fallible checks before mutating state. */
static lv_err fp_alloc_slot_locked(lv_handle_table *table,
                                   const lv_handle_spec *spec,
                                   uint32_t flags, uint32_t parent_slot,
                                   uint32_t depth, uint32_t *out_index)
{
    uint32_t slot_index;
    uint64_t local_id;
    uint64_t generation;
    fp_handle_slot *slot;

    if (table->free_head == FP_HANDLE_SLOT_NONE) {
        return LV_E_ARENA_FULL;
    }
    if (table->next_local_id > FP_HANDLE_MAX_LOCAL_ID) {
        return LV_E_ARENA_FULL;
    }
    slot_index = table->free_head;
    slot = &table->slots[slot_index];
    local_id = table->next_local_id;
    generation = (uint64_t)slot->last_generation + 1u;
    if (generation == 0 || generation > (uint64_t)FP_HANDLE_GENERATION_MAX) {
        /* Quarantined slots are never on the free list; fail closed anyway. */
        return LV_E_ARENA_FULL;
    }

    table->free_head = slot->next_free;
    slot->next_free = FP_HANDLE_SLOT_NONE;
    slot->live = 1;
    slot->owner = spec->owner;
    slot->parent_slot = parent_slot;
    slot->depth = depth;
    slot->last_generation = (uint32_t)generation;

    memset(&slot->token, 0, sizeof(slot->token));
    slot->token.issuance_domain = table->cfg.issuance_domain;
    slot->token.boot_generation = table->cfg.boot_generation;
    slot->token.pool_epoch = table->cfg.pool_epoch;
    slot->token.resource_id = (table->serial << 32) | (local_id & UINT64_C(0xffffffff));
    slot->token.generation = (uint32_t)generation;
    slot->token.type = spec->type;
    slot->token.mode = spec->mode;
    slot->token.flags = flags;

    table->next_local_id++;
    fp_index_insert(table, slot_index, slot->token.resource_id);
    *out_index = slot_index;
    return LV_OK;
}

lv_err lvmps_handle_table_create(lv_arena *arena, const lv_handle_config *cfg,
                                 lv_handle_table **out)
{
    lv_handle_table *table = NULL;
    fp_handle_slot *slots = NULL;
    uint32_t *buckets = NULL;
    uint64_t serial;
    uint64_t index_cap;
    uint64_t index_need;
    uint32_t i;
    size_t mark;
    size_t slots_bytes;
    size_t buckets_bytes;
    lv_err rc;

    if (arena == NULL || cfg == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (cfg->issuance_domain == 0 || cfg->boot_generation == 0 ||
        cfg->boot_generation != lvmps_boot_generation()) {
        return LV_E_INTERNAL;
    }
    if (cfg->capacity < 1 || cfg->reserved != 0) {
        return LV_E_INTERNAL;
    }
    if (cfg->capacity > FP_HANDLE_MAX_CAPACITY) {
        return LV_E_ARENA_FULL;
    }

    index_need = (uint64_t)cfg->capacity * 2u;
    index_cap = 1;
    while (index_cap < index_need) {
        index_cap <<= 1;
    }
    if (index_cap > UINT32_MAX || index_cap > SIZE_MAX / sizeof(uint32_t)) {
        return LV_E_ARENA_FULL;
    }
    slots_bytes = (size_t)cfg->capacity * sizeof(fp_handle_slot);
    buckets_bytes = (size_t)index_cap * sizeof(uint32_t);

    serial = atomic_fetch_add_explicit(&fp_table_serial_counter, 1u,
                                       memory_order_relaxed) + 1u;
    if (serial > UINT64_C(0xffffffff)) {
        return LV_E_ARENA_FULL;
    }

    mark = lvmps_arena_mark(arena);
    if (mark == SIZE_MAX) {
        return LV_E_INTERNAL;
    }

    rc = lvmps_arena_alloc(arena, sizeof(*table), _Alignof(lv_handle_table),
                           (void **)&table);
    if (rc != LV_OK) {
        goto fail;
    }
    rc = lvmps_arena_alloc(arena, slots_bytes, _Alignof(fp_handle_slot),
                           (void **)&slots);
    if (rc != LV_OK) {
        goto fail;
    }
    rc = lvmps_arena_alloc(arena, buckets_bytes, _Alignof(uint32_t),
                           (void **)&buckets);
    if (rc != LV_OK) {
        goto fail;
    }

    memset(table, 0, sizeof(*table));
    if (pthread_mutex_init(&table->lock, NULL) != 0) {
        rc = LV_E_INTERNAL;
        goto fail;
    }
    table->cfg = *cfg;
    table->cfg.reserved = 0;
    table->serial = serial;
    table->next_local_id = 1;
    table->capacity = cfg->capacity;
    table->index_cap = (uint32_t)index_cap;
    table->free_head = 0;
    table->buckets = buckets;
    table->slots = slots;

    for (i = 0; i < table->index_cap; ++i) {
        buckets[i] = FP_HANDLE_SLOT_NONE;
    }
    memset(slots, 0, slots_bytes);
    for (i = 0; i < table->capacity; ++i) {
        slots[i].parent_slot = FP_HANDLE_SLOT_NONE;
        slots[i].last_generation = 0;
        slots[i].live = 0;
        slots[i].index_next = FP_HANDLE_SLOT_NONE;
        slots[i].next_free = (i + 1u < table->capacity) ? (i + 1u)
                                                         : FP_HANDLE_SLOT_NONE;
    }
    table->magic = FP_HANDLE_TABLE_MAGIC;

    *out = table;
    return LV_OK;

fail:
    (void)lvmps_arena_rewind(arena, mark);
    return rc;
}

lv_err lvmps_handle_issue(lv_handle_table *table, const lv_handle_spec *spec,
                          lv_handle *out)
{
    uint32_t slot_index;
    lv_err rc;

    if (table == NULL || spec == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (!fp_table_valid(table) || !fp_spec_valid(spec)) {
        return LV_E_INTERNAL;
    }

    (void)pthread_mutex_lock(&table->lock);
    if (!fp_table_valid(table)) {
        (void)pthread_mutex_unlock(&table->lock);
        return LV_E_INTERNAL;
    }
    rc = fp_alloc_slot_locked(table, spec, LV_HANDLE_FLAG_NONE,
                              FP_HANDLE_SLOT_NONE, 0, &slot_index);
    if (rc == LV_OK) {
        *out = table->slots[slot_index].token;
    }
    (void)pthread_mutex_unlock(&table->lock);
    return rc;
}

lv_err lvmps_handle_derive(lv_handle_table *table, const lv_handle *parent,
                           const lv_handle_spec *spec, lv_handle *out)
{
    uint32_t parent_index;
    uint32_t slot_index;
    uint32_t depth;
    lv_err rc;

    if (table == NULL || parent == NULL || spec == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (!fp_table_valid(table) || !fp_spec_valid(spec)) {
        return LV_E_INTERNAL;
    }

    (void)pthread_mutex_lock(&table->lock);
    if (!fp_table_valid(table)) {
        (void)pthread_mutex_unlock(&table->lock);
        return LV_E_INTERNAL;
    }
    parent_index = fp_resolve_locked(table, parent);
    if (parent_index == FP_HANDLE_SLOT_NONE) {
        (void)pthread_mutex_unlock(&table->lock);
        return LV_E_STALE_HANDLE;
    }
    if (table->slots[parent_index].token.mode == LV_MODE_RESTRICTED &&
        spec->mode == LV_MODE_UNRESTRICTED) {
        (void)pthread_mutex_unlock(&table->lock);
        return LV_E_OUT_OF_SCOPE;
    }
    if (table->slots[parent_index].depth == UINT32_MAX) {
        (void)pthread_mutex_unlock(&table->lock);
        return LV_E_ARENA_FULL;
    }
    depth = table->slots[parent_index].depth + 1u;
    rc = fp_alloc_slot_locked(table, spec, LV_HANDLE_FLAG_DERIVED,
                              parent_index, depth, &slot_index);
    if (rc == LV_OK) {
        *out = table->slots[slot_index].token;
    }
    (void)pthread_mutex_unlock(&table->lock);
    return rc;
}

lv_err lvmps_handle_resolve(lv_handle_table *table, const lv_handle *handle,
                            lv_obj_info *out)
{
    uint32_t slot_index;
    lv_obj_info info;

    if (table == NULL || handle == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (!fp_table_valid(table)) {
        return LV_E_INTERNAL;
    }

    (void)pthread_mutex_lock(&table->lock);
    if (!fp_table_valid(table)) {
        (void)pthread_mutex_unlock(&table->lock);
        return LV_E_INTERNAL;
    }
    slot_index = fp_resolve_locked(table, handle);
    if (slot_index == FP_HANDLE_SLOT_NONE) {
        (void)pthread_mutex_unlock(&table->lock);
        return LV_E_STALE_HANDLE;
    }
    fp_fill_info(table, slot_index, &info);
    (void)pthread_mutex_unlock(&table->lock);

    *out = info;
    return LV_OK;
}

lv_err lvmps_handle_require(lv_handle_table *table, const lv_handle *handle,
                            uint32_t expected_type, uint32_t expected_mode,
                            const lv_cell_id *actor, lv_obj_info *out_info,
                            lv_diag *out_diag)
{
    uint32_t slot_index;
    lv_obj_info info;
    lv_err rc = LV_OK;
    lv_reason reason = LV_REASON_NONE;
    const char *detail = NULL;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (table == NULL || handle == NULL || out_info == NULL) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_HANDLE, "invalid argument");
        return LV_E_INTERNAL;
    }
    if (expected_mode != LVMPS_MODE_ANY &&
        expected_mode != LV_MODE_RESTRICTED &&
        expected_mode != LV_MODE_UNRESTRICTED) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_HANDLE, "invalid expected mode");
        return LV_E_INTERNAL;
    }
    if (!fp_table_valid(table)) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_HANDLE, "corrupt or uninitialized handle table");
        return LV_E_INTERNAL;
    }

    memset(&info, 0, sizeof(info));
    (void)pthread_mutex_lock(&table->lock);
    if (!fp_table_valid(table)) {
        (void)pthread_mutex_unlock(&table->lock);
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_HANDLE, "corrupt or uninitialized handle table");
        return LV_E_INTERNAL;
    }
    slot_index = fp_resolve_locked(table, handle);
    if (slot_index == FP_HANDLE_SLOT_NONE) {
        rc = LV_E_STALE_HANDLE;
        reason = LV_REASON_HANDLE_STALE;
        detail = "handle token is stale or invalid";
    } else if (expected_type != 0 &&
               table->slots[slot_index].token.type != expected_type) {
        rc = LV_E_TYPE_MISMATCH;
        reason = LV_REASON_TYPE_MISMATCH;
        detail = "handle type tag does not match expected type";
    } else if (expected_mode != LVMPS_MODE_ANY &&
               table->slots[slot_index].token.mode != expected_mode) {
        rc = LV_E_OUT_OF_SCOPE;
        reason = LV_REASON_MODE_VIOLATION;
        detail = "handle mode does not match expected mode";
    } else if (actor != NULL &&
               !fp_cell_id_equal(*actor, table->slots[slot_index].owner)) {
        rc = LV_E_OWNER_MISMATCH;
        reason = LV_REASON_OWNER_MISMATCH;
        detail = "actor is not the handle owner";
    } else {
        fp_fill_info(table, slot_index, &info);
    }
    (void)pthread_mutex_unlock(&table->lock);

    if (rc != LV_OK) {
        fp_diag_fail(out_diag, rc, reason, FP_COMPONENT_HANDLE, detail);
        return rc;
    }
    *out_info = info;
    return LV_OK;
}

lv_err lvmps_handle_retire(lv_handle_table *table, const lv_handle *handle)
{
    uint32_t target_index;
    uint32_t target_depth;
    uint32_t i;

    if (table == NULL || handle == NULL) {
        return LV_E_INTERNAL;
    }
    if (!fp_table_valid(table)) {
        return LV_E_INTERNAL;
    }

    (void)pthread_mutex_lock(&table->lock);
    if (!fp_table_valid(table)) {
        (void)pthread_mutex_unlock(&table->lock);
        return LV_E_INTERNAL;
    }
    target_index = fp_resolve_locked(table, handle);
    if (target_index == FP_HANDLE_SLOT_NONE) {
        (void)pthread_mutex_unlock(&table->lock);
        return LV_E_STALE_HANDLE;
    }
    target_depth = table->slots[target_index].depth;

    /* Invalidate the target first, then every live descendant transitively.
     * Chains are walked through parent_slot links, which are preserved across
     * release, so grandchildren are still reachable after their parent is
     * marked dead. */
    fp_index_remove(table, target_index, table->slots[target_index].token.resource_id);
    table->slots[target_index].live = 0;

    for (i = 0; i < table->capacity; ++i) {
        uint32_t parent;
        if (i == target_index || table->slots[i].live == 0) {
            continue;
        }
        if (table->slots[i].depth <= target_depth) {
            continue;
        }
        parent = table->slots[i].parent_slot;
        while (parent != FP_HANDLE_SLOT_NONE) {
            if (parent == target_index) {
                fp_index_remove(table, i, table->slots[i].token.resource_id);
                table->slots[i].live = 0;
                fp_release_slot_locked(table, i);
                break;
            }
            parent = table->slots[parent].parent_slot;
        }
    }
    fp_release_slot_locked(table, target_index);

    (void)pthread_mutex_unlock(&table->lock);
    return LV_OK;
}

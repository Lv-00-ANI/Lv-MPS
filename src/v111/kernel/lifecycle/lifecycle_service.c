/* lv-MPS v1.11 lifecycle service: configuration, shared primitives, event
 * delivery, read-only queries and statistics (kplug.lifecycle; M3.C).
 *
 * One service instance owns bounded task/owner/END/stop tables. All state
 * transitions of Cells are delegated to CellCore; this file never invents a
 * second state machine. probe and observe callbacks are invoked strictly
 * outside the service lock. Lifecycle is not a hot path: tables are allocated
 * at configure() and freed at destroy().
 *
 * ASCII-only by contract.
 */
#include "internal/lifecycle/lifecycle_state.h"

#include <lvmps/kernel/fixed_point.h>

#include <stdint.h>
#include <stdlib.h>

#define LC_MAX_TASKS_CAP 1024u
#define LC_MAX_TRANSFERS_CAP 512u
#define LC_MAX_ENDS_CAP 512u
#define LC_TASK_CLOCK_GUARD 1u

/* --------------------------------------------------------------- diagnostics */

lv_err lc_diag_fail(lv_diag *diag, lv_err err, lv_reason reason,
                    const char *detail, uint32_t line)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = err;
        diag->reason = reason;
        diag->budget_kind = (uint32_t)LV_BUDGET_NONE;
        diag->flags = 0u;
        diag->component_version = LC_COMPONENT_VERSION;
        diag->line = line;
        diag->component = LC_COMPONENT;
        diag->detail = detail;
        diag->location = NULL;
    }
    return err;
}

void lc_diag_ok(lv_diag *diag)
{
    if (diag == NULL) {
        return;
    }
    memset(diag, 0, sizeof(*diag));
    diag->status = LV_OK;
    diag->reason = (uint32_t)LV_REASON_NONE;
    diag->component_version = LC_COMPONENT_VERSION;
    diag->component = LC_COMPONENT;
}

/* ---------------------------------------------------------------- validation */

int lc_evidence_valid(const lv_evidence *e)
{
    if (e == NULL) {
        return 0;
    }
    if (e->kind > (uint32_t)LV_EVIDENCE_DISPOSAL) {
        return 0;
    }
    if (e->len > 0u && e->data == NULL) {
        return 0;
    }
    if (e->reserved != 0u) {
        return 0;
    }
    return 1;
}

int lc_evidence_present(const lv_evidence *e)
{
    if (e == NULL) {
        return 0;
    }
    return e->kind != (uint32_t)LV_EVIDENCE_NONE || e->len > 0u ||
           e->digest != 0u;
}

int lc_reason_valid(lv_reason reason)
{
    return (uint32_t)reason <= (uint32_t)LV_REASON_SLOW_PATH_DISALLOWED;
}

int lc_mono_valid(lv_mono_time t)
{
    return t.ns == 0u || t.boot_generation != 0u;
}

int lc_strobj_ok(const char *s, size_t cap)
{
    if (s == NULL || s[0] == '\0' || cap == 0u) {
        return 0;
    }
    return strlen(s) < cap;
}

lv_err lc_now(lv_mono_time *out)
{
    lv_err err;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    err = lvmps_clock_mono(out);
    return err == LV_OK ? LV_OK : LV_E_INTERNAL;
}

/* ------------------------------------------------------- shared primitives */

lv_err lc_cell_lookup_locked(lv_lifecycle_service *st, const lv_cell_id *cell,
                             lv_cell_info *out, lv_diag *diag, uint32_t line)
{
    lv_err err;
    if (st == NULL || cell == NULL || out == NULL) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, line);
    }
    memset(out, 0, sizeof(*out));
    err = lvmps_cell_core_get(st->cells, cell, out);
    if (err == LV_E_STALE_HANDLE) {
        return lc_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                            LVMPS_DETAIL_LIFECYCLE_UNKNOWN, line);
    }
    if (err != LV_OK) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, line);
    }
    return LV_OK;
}

lc_owner_slot *lc_owner_find_locked(lv_lifecycle_service *st,
                                    const lv_cell_id *cell)
{
    uint32_t i;
    if (st == NULL || cell == NULL) {
        return NULL;
    }
    for (i = 0u; i < st->max_transfers; ++i) {
        lc_owner_slot *o = &st->owners[i];
        if (o->used != 0u && memcmp(&o->cell, cell, sizeof(*cell)) == 0) {
            return o;
        }
    }
    return NULL;
}

void lc_owner_resolve_locked(lv_lifecycle_service *st, const lv_cell_id *cell,
                             const lv_cell_info *ci, lv_cell_id *out_owner,
                             lc_owner_slot **out_rec)
{
    lc_owner_slot *rec = lc_owner_find_locked(st, cell);
    if (out_rec != NULL) {
        *out_rec = rec;
    }
    if (out_owner == NULL) {
        return;
    }
    if (rec != NULL) {
        *out_owner = rec->owner;
    } else if (ci != NULL && lvmps_cell_id_valid(ci->parent)) {
        *out_owner = ci->parent;
    } else {
        *out_owner = *cell;
    }
}

/* Collect all direct children of parent (including DESTROYED ones, which
 * CellCore keeps in its historical registry). Called with the service lock
 * held. On success *out_ids is a malloc'd array (possibly NULL when count is
 * zero) owned by the caller. */
lv_err lc_children_collect_locked(lv_lifecycle_service *st,
                                  const lv_cell_id *parent,
                                  lv_cell_id **out_ids, uint32_t *out_count)
{
    size_t total = 0u;
    size_t cap = 0u;
    lv_cell_id *ids = NULL;
    uint32_t attempt;
    lv_err err;

    if (out_ids != NULL) {
        *out_ids = NULL;
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (st == NULL || parent == NULL || out_ids == NULL ||
        out_count == NULL) {
        return LV_E_INTERNAL;
    }
    err = lvmps_cell_core_children(st->cells, parent, NULL, 0u, &total);
    /* CellCore returns LV_E_ARENA_FULL when total > cap; cap==0 is the count
     * query, so that status is expected whenever children exist. */
    if (err != LV_OK && !(err == LV_E_ARENA_FULL && total > 0u)) {
        return err;
    }
    if (total == 0u) {
        return LV_OK;
    }
    cap = total;
    ids = (lv_cell_id *)malloc(cap * sizeof(*ids));
    if (ids == NULL) {
        return LV_E_ARENA_FULL;
    }
    for (attempt = 0u; attempt < 8u; ++attempt) {
        size_t got = 0u;
        err = lvmps_cell_core_children(st->cells, parent, ids, cap, &got);
        if (err == LV_OK) {
            *out_ids = ids;
            *out_count = (uint32_t)got;
            return LV_OK;
        }
        if (err != LV_E_ARENA_FULL || got <= cap) {
            free(ids);
            return err;
        }
        {
            lv_cell_id *grown =
                (lv_cell_id *)realloc(ids, got * sizeof(*ids));
            if (grown == NULL) {
                free(ids);
                return LV_E_ARENA_FULL;
            }
            ids = grown;
            cap = got;
        }
    }
    free(ids);
    return LV_E_ARENA_FULL;
}

lv_err lc_children_active_locked(lv_lifecycle_service *st,
                                 const lv_cell_id *parent,
                                 uint32_t *out_active, uint32_t *out_total)
{
    lv_cell_id *ids = NULL;
    uint32_t n = 0u;
    uint32_t i;
    uint32_t active = 0u;
    lv_err err;

    if (out_active != NULL) {
        *out_active = 0u;
    }
    if (out_total != NULL) {
        *out_total = 0u;
    }
    err = lc_children_collect_locked(st, parent, &ids, &n);
    if (err != LV_OK) {
        return err;
    }
    for (i = 0u; i < n; ++i) {
        lv_cell_info ci;
        memset(&ci, 0, sizeof(ci));
        if (lvmps_cell_core_get(st->cells, &ids[i], &ci) == LV_OK &&
            ci.state != (uint32_t)LV_CELL_DESTROYED) {
            active += 1u;
        }
    }
    free(ids);
    if (out_active != NULL) {
        *out_active = active;
    }
    if (out_total != NULL) {
        *out_total = n;
    }
    return LV_OK;
}

static int lc_end_item_is_terminal(uint32_t state)
{
    return state == (uint32_t)LV_END_ITEM_RELEASED ||
           state == (uint32_t)LV_END_ITEM_TRANSFERRED ||
           state == (uint32_t)LV_END_ITEM_POOLED;
}

uint64_t lc_pending_end_items_locked(lv_lifecycle_service *st,
                                     const lv_cell_id *cell)
{
    uint64_t total = 0u;
    uint32_t e;
    if (st == NULL || cell == NULL) {
        return 0u;
    }
    for (e = 0u; e < st->max_ends; ++e) {
        const lc_end_slot *end = &st->ends[e];
        uint32_t i;
        if (end->used == 0u ||
            memcmp(&end->cell, cell, sizeof(*cell)) != 0) {
            continue;
        }
        for (i = 0u; i < end->item_count; ++i) {
            if (!lc_end_item_is_terminal(end->items[i].state)) {
                total += 1u;
            }
        }
    }
    return total;
}

lc_task_slot *lc_task_find_locked(lv_lifecycle_service *st,
                                  const lv_cell_id *cell)
{
    uint32_t i;
    if (st == NULL || cell == NULL) {
        return NULL;
    }
    for (i = 0u; i < st->max_tasks; ++i) {
        lc_task_slot *t = &st->tasks[i];
        if (t->used != 0u && memcmp(&t->cell, cell, sizeof(*cell)) == 0) {
            return t;
        }
    }
    return NULL;
}

lc_owner_slot *lc_owner_alloc_locked(lv_lifecycle_service *st)
{
    uint32_t i;
    if (st == NULL) {
        return NULL;
    }
    for (i = 0u; i < st->max_transfers; ++i) {
        if (st->owners[i].used == 0u) {
            return &st->owners[i];
        }
    }
    return NULL;
}

lc_stop_slot *lc_stop_find_locked(lv_lifecycle_service *st,
                                  const lv_cell_id *cell)
{
    uint32_t i;
    if (st == NULL || cell == NULL) {
        return NULL;
    }
    for (i = 0u; i < st->stop_count; ++i) {
        lc_stop_slot *s = &st->stop_slots[i];
        if (s->used != 0u && memcmp(&s->cell, cell, sizeof(*cell)) == 0) {
            return s;
        }
    }
    return NULL;
}

lv_err lc_stop_get_or_add_locked(lv_lifecycle_service *st,
                                 const lv_cell_id *cell,
                                 lc_stop_slot **out)
{
    lc_stop_slot *s;
    uint32_t i;
    if (out == NULL || st == NULL || cell == NULL) {
        return LV_E_INTERNAL;
    }
    *out = NULL;
    s = lc_stop_find_locked(st, cell);
    if (s != NULL) {
        *out = s;
        return LV_OK;
    }
    for (i = 0u; i < st->stop_count; ++i) {
        if (st->stop_slots[i].used == 0u) {
            s = &st->stop_slots[i];
            break;
        }
    }
    if (s == NULL) {
        if (st->stop_count >= st->stop_cap) {
            uint32_t new_cap;
            lc_stop_slot *grown;
            if (st->stop_cap >= LC_STOP_MAX_CAP) {
                return LV_E_POOL_FULL;
            }
            new_cap = st->stop_cap * 2u;
            if (new_cap > LC_STOP_MAX_CAP) {
                new_cap = LC_STOP_MAX_CAP;
            }
            grown = (lc_stop_slot *)realloc(
                st->stop_slots, (size_t)new_cap * sizeof(*grown));
            if (grown == NULL) {
                return LV_E_ARENA_FULL;
            }
            memset(&grown[st->stop_cap], 0,
                   (size_t)(new_cap - st->stop_cap) * sizeof(*grown));
            st->stop_slots = grown;
            st->stop_cap = new_cap;
        }
        s = &st->stop_slots[st->stop_count];
        st->stop_count += 1u;
    }
    memset(s, 0, sizeof(*s));
    s->used = 1u;
    s->cell = *cell;
    *out = s;
    return LV_OK;
}

lc_end_slot *lc_end_find_locked(lv_lifecycle_service *st, uint64_t end_id)
{
    uint32_t i;
    if (st == NULL || end_id == 0u) {
        return NULL;
    }
    for (i = 0u; i < st->max_ends; ++i) {
        if (st->ends[i].used != 0u && st->ends[i].end_id == end_id) {
            return &st->ends[i];
        }
    }
    return NULL;
}

/* ------------------------------------------------------------- events etc. */

void lc_fill_event_locked(lv_lifecycle_service *st, lv_lifecycle_event *ev,
                          const lv_cell_id *cell, uint32_t kind,
                          uint32_t flags, lv_reason reason, lv_op_id op,
                          const lv_evidence *evidence, uint64_t in_flight,
                          uint64_t pending_writes, uint64_t background)
{
    lv_cell_info ci;
    lv_cell_id owner;
    lc_owner_slot *rec = NULL;

    memset(ev, 0, sizeof(*ev));
    ev->struct_size = (uint32_t)sizeof(*ev);
    ev->kind = kind;
    ev->flags = flags;
    ev->reason = (uint32_t)reason;
    if (cell != NULL) {
        ev->cell = *cell;
    }
    ev->op = op;
    ev->in_flight = in_flight;
    ev->pending_writes = pending_writes;
    ev->background = background;
    if (evidence != NULL) {
        ev->evidence = *evidence;
    }
    memset(&ci, 0, sizeof(ci));
    if (cell != NULL && st != NULL && st->cells != NULL &&
        lvmps_cell_core_get(st->cells, cell, &ci) == LV_OK) {
        ev->parent = ci.parent;
        ev->generation = cell->generation;
        ev->new_generation = cell->generation;
        ev->image_ref = ci.image_ref;
        ev->control_gen = ci.control_gen;
        lc_owner_resolve_locked(st, cell, &ci, &owner, &rec);
    } else if (cell != NULL) {
        ev->generation = cell->generation;
        ev->new_generation = cell->generation;
        owner = *cell;
    } else {
        owner = (lv_cell_id){0u, 0u, 0u};
    }
    ev->lifecycle_owner = owner;
    ev->new_owner = owner;
    if (lc_now(&ev->occurred_at) != LV_OK) {
        memset(&ev->occurred_at, 0, sizeof(ev->occurred_at));
    }
}

void lc_dispatch_events(lv_lifecycle_service *st,
                        const lv_lifecycle_event *evs, uint32_t count)
{
    uint32_t i;
    if (st == NULL || st->observe == NULL || evs == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        st->observe(st->observe_ctx, &evs[i]);
    }
}

/* ------------------------------------------------------------------- probe */

static lv_reason lc_probe_reason(lv_err err)
{
    switch (err) {
    case LV_E_OUT_OF_SCOPE:
        return LV_REASON_OUT_OF_SCOPE;
    case LV_E_TYPE_MISMATCH:
        return LV_REASON_TYPE_MISMATCH;
    case LV_E_UNJUDGED:
        return LV_REASON_UNDECIDABLE;
    case LV_E_NOT_READY:
    case LV_E_DRAINING:
    case LV_E_DESTROYED:
        return LV_REASON_NOT_READY;
    default:
        return LV_REASON_INTERNAL;
    }
}

lv_err lc_probe_call(lv_lifecycle_service *st, const lv_cell_id *cell,
                     lv_lifecycle_pending *out, lv_diag *diag, uint32_t line)
{
    lv_err err;

    if (st == NULL || cell == NULL || out == NULL) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, line);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (st->probe == NULL) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_PROBE, line);
    }
    err = st->probe(st->probe_ctx, cell, out);
    if (err != LV_OK) {
        return lc_diag_fail(diag, err, lc_probe_reason(err),
                            LVMPS_DETAIL_LIFECYCLE_PROBE, line);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_ABI_INCOMPATIBLE,
                            LVMPS_DETAIL_LIFECYCLE_PROBE, line);
    }
    out->struct_size = (uint32_t)sizeof(*out);
    return LV_OK;
}

int lc_probe_best_effort(lv_lifecycle_service *st, const lv_cell_id *cell,
                         lv_lifecycle_pending *out)
{
    lv_lifecycle_pending p;
    if (out == NULL) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (st == NULL || st->probe == NULL || cell == NULL) {
        return 0;
    }
    memset(&p, 0, sizeof(p));
    p.struct_size = (uint32_t)sizeof(p);
    if (st->probe(st->probe_ctx, cell, &p) != LV_OK) {
        return 0;
    }
    if (p.struct_size != 0u && p.struct_size != (uint32_t)sizeof(p)) {
        return 0;
    }
    *out = p;
    out->struct_size = (uint32_t)sizeof(*out);
    return 1;
}

/* ---------------------------------------------------------------- configure */

lv_err lc_op_configure(void *ctx, const lv_lifecycle_config *cfg,
                       lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    uint32_t max_tasks;
    uint32_t max_transfers;
    uint32_t max_ends;
    lc_task_slot *tasks;
    lc_owner_slot *owners;
    lc_end_slot *ends;
    lc_stop_slot *stops;

    if (st == NULL) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (st->configured != 0u) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->reserved != 0u || cfg->arena == NULL ||
        cfg->cells == NULL || cfg->gate == NULL) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    max_tasks = cfg->max_tasks != 0u ? cfg->max_tasks
                                     : LVMPS_LIFECYCLE_MAX_TASKS;
    max_transfers = cfg->max_transfers != 0u ? cfg->max_transfers
                                             : LVMPS_LIFECYCLE_MAX_TRANSFERS;
    max_ends = cfg->max_ends != 0u ? cfg->max_ends : LVMPS_LIFECYCLE_MAX_ENDS;
    if (max_tasks > LC_MAX_TASKS_CAP || max_transfers > LC_MAX_TRANSFERS_CAP ||
        max_ends > LC_MAX_ENDS_CAP) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                            LVMPS_DETAIL_LIFECYCLE_CAPACITY, __LINE__);
    }
    tasks = (lc_task_slot *)calloc(max_tasks, sizeof(*tasks));
    owners = (lc_owner_slot *)calloc(max_transfers, sizeof(*owners));
    ends = (lc_end_slot *)calloc(max_ends, sizeof(*ends));
    stops = (lc_stop_slot *)calloc(LC_STOP_INIT_CAP, sizeof(*stops));
    if (tasks == NULL || owners == NULL || ends == NULL || stops == NULL) {
        free(tasks);
        free(owners);
        free(ends);
        free(stops);
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                            LVMPS_DETAIL_LIFECYCLE_CAPACITY, __LINE__);
    }
    st->arena = cfg->arena;
    st->cells = cfg->cells;
    st->gate = cfg->gate;
    st->faults = cfg->faults;
    st->probe = cfg->probe;
    st->probe_ctx = cfg->probe_ctx;
    st->observe = cfg->observe;
    st->observe_ctx = cfg->observe_ctx;
    st->max_tasks = max_tasks;
    st->max_transfers = max_transfers;
    st->max_ends = max_ends;
    st->tasks = tasks;
    st->owners = owners;
    st->ends = ends;
    st->stop_slots = stops;
    st->stop_count = 0u;
    st->stop_cap = LC_STOP_INIT_CAP;
    st->next_end_id = 1u;
    st->configured = 1u;
    pthread_mutex_unlock(&st->lock);
    lc_diag_ok(diag);
    return LV_OK;
}

static int lc_state_ready(lv_lifecycle_service *st, lv_diag *diag,
                          uint32_t line)
{
    if (st == NULL || st->configured == 0u) {
        (void)lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_DETAIL_LIFECYCLE_ARGS, line);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------- read-only queries */

static uint32_t lc_reasons_from_counts(uint64_t in_flight,
                                       uint64_t pending_writes,
                                       uint64_t background, uint64_t children,
                                       uint64_t end_items, uint64_t refs)
{
    uint32_t reasons = 0u;
    if (in_flight > 0u) {
        reasons |= (uint32_t)LV_DRAIN_REASON_IN_FLIGHT;
    }
    if (pending_writes > 0u) {
        reasons |= (uint32_t)LV_DRAIN_REASON_PENDING_WRITES;
    }
    if (background > 0u) {
        reasons |= (uint32_t)LV_DRAIN_REASON_BACKGROUND;
    }
    if (children > 0u) {
        reasons |= (uint32_t)LV_DRAIN_REASON_CHILDREN;
    }
    if (end_items > 0u) {
        reasons |= (uint32_t)LV_DRAIN_REASON_END_ITEMS;
    }
    if (refs > 0u) {
        reasons |= (uint32_t)LV_DRAIN_REASON_REFS;
    }
    return reasons;
}

lv_err lc_op_get_info(void *ctx, lv_cell_id cell, lv_lifecycle_info *out,
                      lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lv_cell_id owner;
    lc_owner_slot *rec = NULL;
    uint32_t active = 0u;
    uint64_t end_pending;
    lv_lifecycle_pending p;
    lv_mono_time now;
    lv_err err;

    if (!lc_state_ready(st, diag, __LINE__)) {
        return LV_E_NOT_READY;
    }
    if (out == NULL || !lvmps_cell_id_valid(cell) ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    lc_owner_resolve_locked(st, &cell, &ci, &owner, &rec);
    end_pending = lc_pending_end_items_locked(st, &cell);
    (void)lc_children_active_locked(st, &cell, &active, NULL);
    pthread_mutex_unlock(&st->lock);

    memset(&p, 0, sizeof(p));
    (void)lc_probe_best_effort(st, &cell, &p);
    memset(&now, 0, sizeof(now));
    (void)lc_now(&now);

    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->cell = cell;
    out->parent = ci.parent;
    out->lifecycle_owner = owner;
    out->state = ci.state;
    out->roles = ci.roles;
    out->mode = ci.mode;
    out->generation = cell.generation;
    out->control_gen = ci.control_gen;
    out->image_ref = ci.image_ref;
    out->in_flight = p.in_flight > ci.in_flight ? p.in_flight : ci.in_flight;
    out->max_inflight = ci.max_inflight;
    out->quota_units = ci.quota_units;
    out->reserved_units = ci.reserved_units;
    out->child_count = active;
    out->pending_writes = p.pending_writes;
    out->background = p.background;
    out->pending_end_items =
        p.pending_end_items > end_pending ? p.pending_end_items : end_pending;
    out->refs = p.refs;
    out->owner_gen = rec != NULL ? rec->owner_gen : 0u;
    out->sampled_at = now;
    if (ci.state == (uint32_t)LV_CELL_DRAINING ||
        ci.state == (uint32_t)LV_CELL_DRAINED) {
        out->drain_reasons = lc_reasons_from_counts(
            out->in_flight, out->pending_writes, out->background,
            out->child_count, out->pending_end_items, out->refs);
    }
    lc_diag_ok(diag);
    return LV_OK;
}

lv_err lc_op_get_owner(void *ctx, lv_cell_id cell, lv_owner_record *out,
                       lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lv_cell_id owner;
    lc_owner_slot *rec = NULL;
    lv_err err;

    if (!lc_state_ready(st, diag, __LINE__)) {
        return LV_E_NOT_READY;
    }
    if (out == NULL || !lvmps_cell_id_valid(cell) ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    lc_owner_resolve_locked(st, &cell, &ci, &owner, &rec);
    pthread_mutex_unlock(&st->lock);

    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->cell = cell;
    out->lifecycle_owner = owner;
    out->control_gen = ci.control_gen;
    if (rec != NULL) {
        out->previous_owner = rec->previous_owner;
        out->owner_gen = rec->owner_gen;
        out->last_op = rec->last_op;
        out->since = rec->since;
    } else {
        out->since = ci.created_at;
    }
    lc_diag_ok(diag);
    return LV_OK;
}

lv_err lc_op_stats(void *ctx, lv_lifecycle_stats *out, lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    uint32_t i;
    uint32_t tasks = 0u;
    uint32_t active_tasks = 0u;
    uint32_t transfers = 0u;
    uint32_t active_ends = 0u;
    uint32_t terminal_ends = 0u;

    if (!lc_state_ready(st, diag, __LINE__)) {
        return LV_E_NOT_READY;
    }
    if (out == NULL ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    for (i = 0u; i < st->max_tasks; ++i) {
        if (st->tasks[i].used == 0u) {
            continue;
        }
        tasks += 1u;
        {
            lv_cell_info ci;
            memset(&ci, 0, sizeof(ci));
            if (lvmps_cell_core_get(st->cells, &st->tasks[i].cell, &ci) ==
                    LV_OK &&
                ci.state != (uint32_t)LV_CELL_DESTROYED &&
                ci.state != (uint32_t)LV_CELL_FAILED) {
                active_tasks += 1u;
            }
        }
    }
    for (i = 0u; i < st->max_transfers; ++i) {
        if (st->owners[i].used != 0u) {
            transfers += 1u;
        }
    }
    for (i = 0u; i < st->max_ends; ++i) {
        if (st->ends[i].used == 0u) {
            continue;
        }
        if (st->ends[i].state == (uint32_t)LV_END_STATE_TERMINAL) {
            terminal_ends += 1u;
        } else {
            active_ends += 1u;
        }
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->tasks = tasks;
    out->active_tasks = active_tasks;
    out->transfers = transfers;
    out->active_ends = active_ends;
    out->terminal_ends = terminal_ends;
    out->task_creates = st->task_creates;
    out->plan_revisions = st->plan_revisions;
    out->stops = st->stop_requests;
    out->drains_completed = st->drains_completed;
    out->drain_incomplete = st->drain_incomplete;
    out->destroys = st->destroys;
    out->fails = st->fails;
    out->transfers_done = st->transfers_done;
    out->transfer_rejects = st->transfer_rejects;
    out->end_declares = st->end_declares;
    out->end_finishes = st->end_finishes;
    out->end_terminals = st->end_terminals;
    out->end_conflicts = st->end_conflicts;
    out->phase_rejects = st->phase_rejects;
    out->owner_rejects = st->owner_rejects;
    out->capacity_rejects = st->capacity_rejects;
    pthread_mutex_unlock(&st->lock);
    lc_diag_ok(diag);
    return LV_OK;
}

/* ------------------------------------------------------- service lifetime */

lv_err lvmps_lifecycle_service_create(const lv_kernel_plugin_env *env,
                                      void **out_state,
                                      const lv_lifecycle_ops **out_ops)
{
    lv_lifecycle_service *st;

    if (out_state == NULL || out_ops == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    if (env == NULL || env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION ||
        env->struct_size != (uint32_t)sizeof(*env)) {
        return LV_E_INTERNAL;
    }
    if (env->cells == NULL || env->gate == NULL) {
        return LV_E_NOT_READY;
    }
    st = (lv_lifecycle_service *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    st->arena = env->arena;
    st->cells = env->cells;
    st->gate = env->gate;
    st->faults = env->faults;
    st->ops.api_version = LVMPS_LIFECYCLE_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_lifecycle_ops);
    st->ops.ctx = st;
    st->ops.configure = lc_op_configure;
    st->ops.create_task = lc_op_create_task;
    st->ops.get_task = lc_op_get_task;
    st->ops.revise_plan = lc_op_revise_plan;
    st->ops.activate = lc_op_activate;
    st->ops.get_info = lc_op_get_info;
    st->ops.get_owner = lc_op_get_owner;
    st->ops.request_stop = lc_op_request_stop;
    st->ops.drain = lc_op_drain;
    st->ops.destroy = lc_op_destroy;
    st->ops.fail = lc_op_fail;
    st->ops.transfer = lc_op_transfer;
    st->ops.end_begin = lc_op_end_begin;
    st->ops.end_finish = lc_op_end_finish;
    st->ops.get_end = lc_op_get_end;
    st->ops.stats = lc_op_stats;
    *out_state = st;
    *out_ops = &st->ops;
    return LV_OK;
}

lv_err lvmps_lifecycle_service_destroy(void *state)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)state;

    if (st == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) == 0) {
        st->configured = 0u;
        free(st->tasks);
        free(st->owners);
        free(st->ends);
        free(st->stop_slots);
        st->tasks = NULL;
        st->owners = NULL;
        st->ends = NULL;
        st->stop_slots = NULL;
        pthread_mutex_unlock(&st->lock);
    }
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
    return LV_OK;
}

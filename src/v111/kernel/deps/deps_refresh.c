/* lv-MPS v1.11 dependencies: change-key incremental refresh and wait cycles.
 *
 * Implements refresh() from lvmps_deps_ops_v1 (include/lvmps/kernel/deps.h).
 * Change keys are validated and deduplicated by canonical identity. The
 * affected closure starts from the candidate dependency index (all active
 * declared edges matching a changed key), the actual-reference index
 * (committed and retiring resolutions bound to a changed provider/generation)
 * and provider/backend publication relations; it is then propagated along
 * provider -> consumer relations to a fixpoint and deduplicated. Unaffected
 * cells keep their desired entries, desired_round and desired_at.
 *
 * refresh() updates desired only; committed changes solely on publish_view().
 * Identities are preserved (same resolution_id/binding_gen) when the resolved
 * identity is unchanged; a stable non-sensitive broker keeps the same binding
 * across an internal revalidated backend switch. Required waiting edges whose
 * wait graph forms a cycle become CYCLE with a concrete chain. Every cell on
 * a wait cycle is part of the refreshed affected closure, so every edge in
 * the cycle is reported CYCLE.
 *
 * Allocation is prepared for the whole closure before any desired view is
 * modified: a failed refresh leaves every desired view unchanged.
 *
 * ASCII-only by contract.
 */
#include "internal/deps/deps_internal.h"

#include <stdlib.h>
#include <string.h>

#define REFRESH_MAX_CHANGES 4096u

typedef struct norm_change {
    uint32_t kind;
    uint64_t realm;
    const char *service_key;
    const char *protocol_id;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    lv_cell_id provider;
    uint64_t provider_gen;
    lv_cell_id consumer;
} norm_change;

typedef struct wait_arc {
    lv_cell_id from;
    lv_cell_id to;
    uint64_t edge_id;
} wait_arc;

typedef struct cell_list {
    lv_cell_id *items;
    uint32_t count;
    uint32_t cap;
} cell_list;

typedef struct cell_work {
    lv_cell_id cell;
    deps_entry *base;
    uint32_t base_count;
    deps_entry *new_entries;
    uint32_t new_count;
    uint32_t chain_len;
    lv_cell_id chain_cells[LVMPS_VIEW_MAX_CYCLE];
    uint64_t chain_edge_ids[LVMPS_VIEW_MAX_CYCLE];
    int new_view;
} cell_work;

typedef struct refresh_ctx {
    lv_deps_service *st;
    cell_list affected;
    cell_work *work;
    uint32_t work_count;
} refresh_ctx;

/* ------------------------------------------------------------- utilities */

static int cell_eq(lv_cell_id a, lv_cell_id b)
{
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static int cell_less(lv_cell_id a, lv_cell_id b)
{
    if (a.realm != b.realm) {
        return a.realm < b.realm;
    }
    if (a.instance != b.instance) {
        return a.instance < b.instance;
    }
    return a.generation < b.generation;
}

static int cell_cmp_qsort(const void *a, const void *b)
{
    const lv_cell_id *x = (const lv_cell_id *)a;
    const lv_cell_id *y = (const lv_cell_id *)b;
    if (cell_less(*x, *y) != 0) {
        return -1;
    }
    if (cell_less(*y, *x) != 0) {
        return 1;
    }
    return 0;
}

static int cell_list_find(const cell_list *l, lv_cell_id cell)
{
    uint32_t i;
    for (i = 0u; i < l->count; ++i) {
        if (cell_eq(l->items[i], cell) != 0) {
            return (int)i;
        }
    }
    return -1;
}

static lv_err cell_list_add(refresh_ctx *rc, lv_cell_id cell)
{
    if (cell_list_find(&rc->affected, cell) >= 0) {
        return LV_OK;
    }
    if (rc->affected.count >= rc->affected.cap) {
        return deps_fail(rc->st, NULL, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                         LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
    }
    rc->affected.items[rc->affected.count] = cell;
    rc->affected.count += 1u;
    return LV_OK;
}

/* --------------------------------------------------- change key validation */

static lv_err change_fail(lv_deps_service *st, lv_diag *diag, lv_err err,
                          lv_reason reason, const char *detail)
{
    return deps_fail(st, diag, err, reason, detail, DEPS_CNT_ARGS);
}

static lv_err change_validate(lv_deps_service *st, const lv_dep_change *c,
                              lv_diag *diag)
{
    int provider_nonzero = c->provider.realm != 0u ||
                           c->provider.instance != 0u ||
                           c->provider.generation != 0u;
    int consumer_nonzero = c->consumer.realm != 0u ||
                           c->consumer.instance != 0u ||
                           c->consumer.generation != 0u;
    int key_given = c->service_key != NULL && c->service_key[0] != '\0';
    int proto_given = c->protocol_id != NULL && c->protocol_id[0] != '\0';
    if (c->struct_size != (uint32_t)sizeof(*c) || c->flags != 0u ||
        c->reserved != 0u ||
        (c->service_key != NULL && c->service_key[0] != '\0' &&
         !deps_name_valid(c->service_key, LVMPS_DEP_SERVICE_KEY_MAX)) ||
        (c->protocol_id != NULL && c->protocol_id[0] != '\0' &&
         !deps_name_valid(c->protocol_id, LVMPS_DEP_PROTOCOL_ID_MAX)) ||
        !deps_evidence_input_ok(&c->evidence) ||
        (provider_nonzero != 0 && !lvmps_cell_id_valid(c->provider)) ||
        (provider_nonzero == 0 && c->provider_gen != 0u) ||
        (consumer_nonzero != 0 && !lvmps_cell_id_valid(c->consumer))) {
        return change_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DEP_DETAIL_ARGS);
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_PROTOCOL_DEFINITION) {
        if (!deps_name_valid(c->protocol_id, LVMPS_DEP_PROTOCOL_ID_MAX)) {
            return change_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_DEP_DETAIL_ARGS);
        }
        return LV_OK;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_PROTOCOL_INSTANCE) {
        if (c->realm == 0u || (key_given == 0 && proto_given == 0)) {
            return change_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_DEP_DETAIL_ARGS);
        }
        return LV_OK;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_PROVIDER) {
        if (c->realm == 0u || (key_given == 0 && provider_nonzero == 0)) {
            return change_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_DEP_DETAIL_ARGS);
        }
        return LV_OK;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_REALM_MAPPING) {
        if (c->realm == 0u) {
            return change_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_DEP_DETAIL_ARGS);
        }
        return LV_OK;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_TASK_PLAN) {
        if (consumer_nonzero == 0) {
            return change_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_DEP_DETAIL_ARGS);
        }
        if (!deps_cell_known(st, c->consumer)) {
            return deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                             LVMPS_DEP_DETAIL_CELL_UNKNOWN, DEPS_CNT_NONE);
        }
        return LV_OK;
    }
    return change_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS);
}

static void change_normalize(const lv_dep_change *in, norm_change *out)
{
    memset(out, 0, sizeof(*out));
    out->kind = in->kind;
    out->realm = in->realm;
    out->service_key = in->service_key;
    out->protocol_id = in->protocol_id;
    out->protocol_version = in->protocol_version;
    out->content_hash = in->content_hash;
    out->interface_hash = in->interface_hash;
    out->provider = in->provider;
    out->provider_gen = in->provider_gen;
    out->consumer = in->consumer;
}

static int str_eq_null(const char *a, const char *b)
{
    const char *x = a != NULL ? a : "";
    const char *y = b != NULL ? b : "";
    return strcmp(x, y) == 0;
}

static int change_same(const norm_change *a, const norm_change *b)
{
    return a->kind == b->kind && a->realm == b->realm &&
           str_eq_null(a->service_key, b->service_key) &&
           str_eq_null(a->protocol_id, b->protocol_id) &&
           a->protocol_version == b->protocol_version &&
           a->content_hash == b->content_hash &&
           a->interface_hash == b->interface_hash &&
           cell_eq(a->provider, b->provider) &&
           a->provider_gen == b->provider_gen &&
           cell_eq(a->consumer, b->consumer);
}

/* ----------------------------------------------------- change match tests */

static int edge_matches_change(const deps_edge *e, const norm_change *c)
{
    const lv_dep_edge *rec = &e->rec;
    int key_given = c->service_key != NULL && c->service_key[0] != '\0';
    int proto_given = c->protocol_id != NULL && c->protocol_id[0] != '\0';
    if (e->used == 0 || rec->active == 0u) {
        return 0;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_PROTOCOL_DEFINITION) {
        if (strcmp(e->protocol_id, c->protocol_id) != 0) {
            return 0;
        }
        if (c->protocol_version != 0u &&
            rec->protocol.protocol_version != c->protocol_version) {
            return 0;
        }
        if (c->realm != 0u && rec->realm != c->realm) {
            return 0;
        }
        return 1;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_PROTOCOL_INSTANCE) {
        if (rec->realm != c->realm) {
            return 0;
        }
        if (key_given != 0 && strcmp(e->service_key, c->service_key) != 0) {
            return 0;
        }
        if (proto_given != 0 && strcmp(e->protocol_id, c->protocol_id) != 0) {
            return 0;
        }
        return 1;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_PROVIDER) {
        if (rec->realm != c->realm) {
            return 0;
        }
        if (key_given == 0) {
            return 0; /* provider-only change: handled via publications/refs */
        }
        return strcmp(e->service_key, c->service_key) == 0;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_REALM_MAPPING) {
        if (rec->realm != c->realm) {
            return 0;
        }
        if (key_given != 0 && strcmp(e->service_key, c->service_key) != 0) {
            return 0;
        }
        return 1;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_TASK_PLAN) {
        if (!cell_eq(rec->consumer, c->consumer)) {
            return 0;
        }
        if (c->realm != 0u && rec->realm != c->realm) {
            return 0;
        }
        if (key_given != 0 && strcmp(e->service_key, c->service_key) != 0) {
            return 0;
        }
        return 1;
    }
    return 0;
}

static int res_matches_change(const lv_resolution_binding *r,
                              const norm_change *c)
{
    int key_given = c->service_key != NULL && c->service_key[0] != '\0';
    int proto_given = c->protocol_id != NULL && c->protocol_id[0] != '\0';
    if (c->kind == (uint32_t)LV_DEP_CHANGE_PROTOCOL_DEFINITION) {
        if (r->protocol.protocol_id == NULL ||
            strcmp(r->protocol.protocol_id, c->protocol_id) != 0) {
            return 0;
        }
        if (c->protocol_version != 0u &&
            r->protocol.protocol_version != c->protocol_version) {
            return 0;
        }
        if (c->realm != 0u && r->realm != c->realm) {
            return 0;
        }
        return 1;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_PROTOCOL_INSTANCE) {
        if (r->realm != c->realm) {
            return 0;
        }
        if (key_given != 0 &&
            (r->service_key == NULL ||
             strcmp(r->service_key, c->service_key) != 0)) {
            return 0;
        }
        if (proto_given != 0 &&
            (r->protocol.protocol_id == NULL ||
             strcmp(r->protocol.protocol_id, c->protocol_id) != 0)) {
            return 0;
        }
        return 1;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_PROVIDER) {
        int prov_match = 0;
        int back_match = 0;
        int have_provider = lvmps_cell_id_valid(c->provider) != 0;
        if (key_given != 0 &&
            (r->realm != c->realm || r->service_key == NULL ||
             strcmp(r->service_key, c->service_key) != 0)) {
            return 0;
        }
        if (have_provider != 0) {
            if (cell_eq(r->provider, c->provider) != 0 &&
                (c->provider_gen == 0u ||
                 r->provider_gen == c->provider_gen)) {
                prov_match = 1;
            }
            if (lvmps_cell_id_valid(r->backend) != 0 &&
                cell_eq(r->backend, c->provider) != 0 &&
                (c->provider_gen == 0u ||
                 r->backend_gen == c->provider_gen)) {
                back_match = 1;
            }
        }
        if (have_provider != 0) {
            return prov_match != 0 || back_match != 0;
        }
        return key_given;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_REALM_MAPPING) {
        if (r->realm != c->realm) {
            return 0;
        }
        if (key_given != 0 &&
            (r->service_key == NULL ||
             strcmp(r->service_key, c->service_key) != 0)) {
            return 0;
        }
        return 1;
    }
    if (c->kind == (uint32_t)LV_DEP_CHANGE_TASK_PLAN) {
        if (!cell_eq(r->consumer, c->consumer)) {
            return 0;
        }
        if (c->realm != 0u && r->realm != c->realm) {
            return 0;
        }
        if (key_given != 0 &&
            (r->service_key == NULL ||
             strcmp(r->service_key, c->service_key) != 0)) {
            return 0;
        }
        return 1;
    }
    return 0;
}

static lv_err add_actual_ref_consumers(refresh_ctx *rc,
                                       const norm_change *c)
{
    lv_deps_service *st = rc->st;
    uint32_t i;
    uint32_t j;
    for (i = 0u; i < st->max_cells; ++i) {
        const deps_view *v = &st->views[i];
        if (v->used == 0) {
            continue;
        }
        for (j = 0u; j < v->committed_count; ++j) {
            if (res_matches_change(&v->committed[j].res, c) != 0) {
                lv_err err = cell_list_add(rc, v->cell);
                if (err != LV_OK) {
                    return err;
                }
            }
        }
        for (j = 0u; j < v->retiring_count; ++j) {
            if (res_matches_change(&v->retiring[j].res, c) != 0) {
                lv_err err = cell_list_add(rc, v->cell);
                if (err != LV_OK) {
                    return err;
                }
            }
        }
    }
    return LV_OK;
}

static lv_err add_publication_consumers(refresh_ctx *rc, uint64_t realm,
                                        const char *service_key)
{
    lv_deps_service *st = rc->st;
    uint32_t i;
    uint32_t j;
    uint32_t k;
    for (i = 0u; i < st->max_edges; ++i) {
        const deps_edge *e = &st->edges[i];
        if (e->used != 0 && e->rec.active != 0u &&
            e->rec.realm == realm &&
            strcmp(e->service_key, service_key) == 0) {
            lv_err err = cell_list_add(rc, e->rec.consumer);
            if (err != LV_OK) {
                return err;
            }
        }
    }
    for (i = 0u; i < st->max_providers; ++i) {
        const deps_provider_slot *p = &st->providers[i];
        lv_cell_id backend;
        int has_backend;
        if (p->used == 0 || p->has_current == 0 || p->realm != realm ||
            strcmp(p->service_key, service_key) != 0) {
            continue;
        }
        backend = p->backend;
        has_backend = lvmps_cell_id_valid(backend) != 0;
        for (j = 0u; j < st->max_cells; ++j) {
            const deps_view *v = &st->views[j];
            if (v->used == 0) {
                continue;
            }
            for (k = 0u; k < v->committed_count; ++k) {
                const lv_resolution_binding *r = &v->committed[k].res;
                int m = (cell_eq(r->provider, p->provider) != 0 &&
                         r->provider_gen == p->provider_gen) ||
                        (has_backend != 0 &&
                         cell_eq(r->backend, backend) != 0 &&
                         r->backend_gen == p->backend_gen);
                if (m != 0) {
                    lv_err err = cell_list_add(rc, v->cell);
                    if (err != LV_OK) {
                        return err;
                    }
                }
            }
            for (k = 0u; k < v->retiring_count; ++k) {
                const lv_resolution_binding *r = &v->retiring[k].res;
                int m = (cell_eq(r->provider, p->provider) != 0 &&
                         r->provider_gen == p->provider_gen) ||
                        (has_backend != 0 &&
                         cell_eq(r->backend, backend) != 0 &&
                         r->backend_gen == p->backend_gen);
                if (m != 0) {
                    lv_err err = cell_list_add(rc, v->cell);
                    if (err != LV_OK) {
                        return err;
                    }
                }
            }
        }
    }
    return LV_OK;
}

static lv_err propagate_from_cell(refresh_ctx *rc, lv_cell_id cell)
{
    lv_deps_service *st = rc->st;
    uint32_t i;
    uint32_t j;
    for (i = 0u; i < st->max_providers; ++i) {
        const deps_provider_slot *p = &st->providers[i];
        if (p->used == 0 || p->has_current == 0) {
            continue;
        }
        if (cell_eq(p->provider, cell) != 0 ||
            (lvmps_cell_id_valid(p->backend) != 0 &&
             cell_eq(p->backend, cell) != 0)) {
            lv_err err = add_publication_consumers(rc, p->realm, p->service_key);
            if (err != LV_OK) {
                return err;
            }
        }
    }
    for (i = 0u; i < st->max_cells; ++i) {
        const deps_view *v = &st->views[i];
        if (v->used == 0) {
            continue;
        }
        for (j = 0u; j < v->committed_count; ++j) {
            const lv_resolution_binding *r = &v->committed[j].res;
            if (cell_eq(r->provider, cell) != 0 ||
                (lvmps_cell_id_valid(r->backend) != 0 &&
                 cell_eq(r->backend, cell) != 0)) {
                lv_err err = cell_list_add(rc, v->cell);
                if (err != LV_OK) {
                    return err;
                }
            }
        }
        for (j = 0u; j < v->retiring_count; ++j) {
            const lv_resolution_binding *r = &v->retiring[j].res;
            if (cell_eq(r->provider, cell) != 0 ||
                (lvmps_cell_id_valid(r->backend) != 0 &&
                 cell_eq(r->backend, cell) != 0)) {
                lv_err err = cell_list_add(rc, v->cell);
                if (err != LV_OK) {
                    return err;
                }
            }
        }
    }
    return LV_OK;
}

static lv_err close_affected(refresh_ctx *rc)
{
    uint32_t next = 0u;
    while (next < rc->affected.count) {
        lv_cell_id cell = rc->affected.items[next];
        lv_err err;
        next += 1u;
        err = propagate_from_cell(rc, cell);
        if (err != LV_OK) {
            return err;
        }
    }
    return LV_OK;
}

/* ------------------------------------------------------ base resolutions */

static lv_err work_alloc(refresh_ctx *rc, uint32_t idx)
{
    lv_deps_service *st = rc->st;
    cell_work *w = &rc->work[idx];
    lv_mono_time now;
    uint32_t i;
    uint32_t n = 0u;
    uint32_t pos = 0u;
    uint32_t old_count = 0u;

    memset(w, 0, sizeof(*w));
    w->cell = rc->affected.items[idx];
    if (deps_view_find(st, w->cell) != NULL) {
        old_count = 1u;
    }
    (void)old_count;
    for (i = 0u; i < st->max_edges; ++i) {
        const deps_edge *e = &st->edges[i];
        if (e->used != 0 && e->rec.active != 0u &&
            cell_eq(e->rec.consumer, w->cell) != 0) {
            n += 1u;
        }
    }
    w->base_count = n;
    if (n > 0u) {
        w->base = (deps_entry *)calloc((size_t)n, sizeof(*w->base));
        if (w->base == NULL) {
            return deps_fail(st, NULL, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        }
    }
    (void)lvmps_clock_mono(&now);
    for (i = 0u; i < st->max_edges; ++i) {
        const deps_edge *e = &st->edges[i];
        if (e->used == 0 || e->rec.active == 0u ||
            cell_eq(e->rec.consumer, w->cell) == 0) {
            continue;
        }
        w->base[pos].kind = (uint32_t)LV_VIEW_KIND_DESIRED;
        deps_resolve_one(st, e, &w->base[pos].res, now);
        w->base[pos].state = w->base[pos].res.state;
        w->base[pos].view_epoch = 0u;
        w->base[pos].res.resolution_id = 0u;
        w->base[pos].res.binding_gen = 0u;
        w->base[pos].res.round = 0u;
        pos += 1u;
    }
    return LV_OK;
}

/* --------------------------------------------------------- wait graph */

static int arc_is_waiting(const deps_entry *e)
{
    return e->res.state == (uint32_t)LV_DEP_STATE_UNSATISFIED &&
           e->res.state_detail != NULL &&
           strcmp(e->res.state_detail, LVMPS_DEP_DETAIL_PROVIDER_NOT_READY) ==
               0 &&
           lvmps_cell_id_valid(e->res.provider) != 0 &&
           e->res.provider_gen != 0u;
}

static int arc_is_cycle_or_waiting(const deps_entry *e)
{
    if (e->res.state == (uint32_t)LV_DEP_STATE_CYCLE) {
        return lvmps_cell_id_valid(e->res.provider) != 0 &&
               e->res.provider_gen != 0u;
    }
    return arc_is_waiting(e);
}

static int arc_cmp(const void *a, const void *b)
{
    const wait_arc *x = (const wait_arc *)a;
    const wait_arc *y = (const wait_arc *)b;
    if (x->edge_id != y->edge_id) {
        return x->edge_id < y->edge_id ? -1 : 1;
    }
    if (cell_less(x->from, y->from) != 0) {
        return cell_less(x->from, y->from) ? -1 : 1;
    }
    if (cell_less(x->to, y->to) != 0) {
        return cell_less(x->to, y->to) ? -1 : 1;
    }
    return 0;
}

static int cell_in_affected(const refresh_ctx *rc, lv_cell_id cell)
{
    return cell_list_find(&rc->affected, cell) >= 0;
}

static lv_err arc_push(wait_arc **arcs, uint32_t *count, uint32_t *cap,
                       lv_cell_id from, lv_cell_id to, uint64_t edge_id)
{
    if (*count == *cap) {
        uint32_t ncap = *cap == 0u ? 16u : *cap * 2u;
        wait_arc *na = (wait_arc *)realloc(*arcs,
                                           (size_t)ncap * sizeof(*na));
        if (na == NULL) {
            return LV_E_ARENA_FULL;
        }
        *arcs = na;
        *cap = ncap;
    }
    (*arcs)[*count].from = from;
    (*arcs)[*count].to = to;
    (*arcs)[*count].edge_id = edge_id;
    *count += 1u;
    return LV_OK;
}

static lv_err build_arcs(refresh_ctx *rc, wait_arc **out_arcs,
                         uint32_t *out_count)
{
    lv_deps_service *st = rc->st;
    wait_arc *arcs = NULL;
    uint32_t count = 0u;
    uint32_t cap = 0u;
    uint32_t i;
    uint32_t j;
    lv_err err;

    *out_arcs = NULL;
    *out_count = 0u;
    for (i = 0u; i < rc->work_count; ++i) {
        const cell_work *w = &rc->work[i];
        if (deps_cell_live(st, w->cell) == 0) {
            continue;
        }
        for (j = 0u; j < w->base_count; ++j) {
            const deps_entry *e = &w->base[j];
            if (arc_is_waiting(e) == 0) {
                continue;
            }
            err = arc_push(&arcs, &count, &cap, w->cell, e->res.provider,
                           e->res.edge_id);
            if (err != LV_OK) {
                free(arcs);
                return deps_fail(st, NULL, LV_E_ARENA_FULL,
                                 LV_REASON_CAPACITY,
                                 LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
            }
        }
    }
    for (i = 0u; i < st->max_cells; ++i) {
        const deps_view *v = &st->views[i];
        if (v->used == 0 || cell_in_affected(rc, v->cell) != 0) {
            continue;
        }
        if (deps_cell_live(st, v->cell) == 0) {
            continue;
        }
        for (j = 0u; j < v->desired_count; ++j) {
            const deps_entry *e = &v->desired[j];
            if (arc_is_cycle_or_waiting(e) == 0) {
                continue;
            }
            err = arc_push(&arcs, &count, &cap, v->cell, e->res.provider,
                           e->res.edge_id);
            if (err != LV_OK) {
                free(arcs);
                return deps_fail(st, NULL, LV_E_ARENA_FULL,
                                 LV_REASON_CAPACITY,
                                 LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
            }
        }
    }
    if (count > 1u) {
        qsort(arcs, (size_t)count, sizeof(*arcs), arc_cmp);
    }
    *out_arcs = arcs;
    *out_count = count;
    return LV_OK;
}

typedef struct node_map {
    lv_cell_id *cells;
    uint32_t count;
    uint32_t cap;
} node_map;

static int node_find(const node_map *m, lv_cell_id cell)
{
    uint32_t i;
    for (i = 0u; i < m->count; ++i) {
        if (cell_eq(m->cells[i], cell) != 0) {
            return (int)i;
        }
    }
    return -1;
}

static int node_add(node_map *m, lv_cell_id cell)
{
    int found = node_find(m, cell);
    if (found >= 0) {
        return found;
    }
    if (m->count >= m->cap) {
        return -1;
    }
    m->cells[m->count] = cell;
    m->count += 1u;
    return (int)(m->count - 1u);
}

typedef struct scc_graph {
    const wait_arc *arcs;
    const node_map *nodes;
    int *head;
    int *next;
    int *idx;
    int *low;
    int *onstack;
    uint32_t *stack;
    uint32_t sp;
    int *comp;
    uint32_t *comp_size;
    int comp_count;
    int next_idx;
} scc_graph;

static void scc_visit(scc_graph *g, int v)
{
    int e;
    g->idx[v] = g->next_idx;
    g->low[v] = g->next_idx;
    g->next_idx += 1;
    g->stack[g->sp] = (uint32_t)v;
    g->sp += 1u;
    g->onstack[v] = 1;
    for (e = g->head[v]; e >= 0; e = g->next[e]) {
        int w = node_find(g->nodes, g->arcs[(uint32_t)e].to);
        if (w < 0) {
            continue;
        }
        if (g->idx[w] < 0) {
            scc_visit(g, w);
            if (g->low[w] < g->low[v]) {
                g->low[v] = g->low[w];
            }
        } else if (g->onstack[w] != 0 && g->idx[w] < g->low[v]) {
            g->low[v] = g->idx[w];
        }
    }
    if (g->low[v] == g->idx[v]) {
        int cid = g->comp_count;
        uint32_t size = 0u;
        g->comp_count += 1;
        for (;;) {
            uint32_t w = g->stack[g->sp - 1u];
            g->sp -= 1u;
            g->onstack[w] = 0;
            g->comp[w] = cid;
            size += 1u;
            if (w == (uint32_t)v) {
                break;
            }
        }
        g->comp_size[cid] = size;
    }
}

typedef struct cycle_result {
    int *comp;
    uint32_t *comp_size;
    int comp_count;
    node_map nodes;
} cycle_result;

static void cycle_result_free(cycle_result *cr)
{
    free(cr->comp);
    free(cr->comp_size);
    free(cr->nodes.cells);
    memset(cr, 0, sizeof(*cr));
}

static int has_self_loop(const wait_arc *arcs, uint32_t arc_count,
                         lv_cell_id cell)
{
    uint32_t i;
    for (i = 0u; i < arc_count; ++i) {
        if (cell_eq(arcs[i].from, cell) != 0 &&
            cell_eq(arcs[i].to, cell) != 0) {
            return 1;
        }
    }
    return 0;
}

static lv_err compute_cycles(refresh_ctx *rc, const wait_arc *arcs,
                             uint32_t arc_count, cycle_result *cr)
{
    lv_deps_service *st = rc->st;
    uint32_t i;
    scc_graph g;
    (void)memset(cr, 0, sizeof(*cr));
    (void)memset(&g, 0, sizeof(g));
    cr->nodes.cap = arc_count * 2u + 1u;
    cr->nodes.cells = (lv_cell_id *)calloc((size_t)cr->nodes.cap,
                                          sizeof(*cr->nodes.cells));
    if (cr->nodes.cells == NULL) {
        return deps_fail(st, NULL, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                         LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
    }
    for (i = 0u; i < arc_count; ++i) {
        if (node_add(&cr->nodes, arcs[i].from) < 0 ||
            node_add(&cr->nodes, arcs[i].to) < 0) {
            cycle_result_free(cr);
            return deps_fail(st, NULL, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        }
    }
    if (cr->nodes.count == 0u) {
        return LV_OK;
    }
    g.arcs = arcs;
    g.nodes = &cr->nodes;
    g.head = (int *)malloc((size_t)cr->nodes.count * sizeof(int));
    g.next = (int *)malloc((size_t)(arc_count > 0u ? arc_count : 1u) *
                           sizeof(int));
    g.idx = (int *)malloc((size_t)cr->nodes.count * sizeof(int));
    g.low = (int *)malloc((size_t)cr->nodes.count * sizeof(int));
    g.onstack = (int *)calloc((size_t)cr->nodes.count, sizeof(int));
    g.stack = (uint32_t *)malloc((size_t)cr->nodes.count * sizeof(uint32_t));
    g.comp = (int *)malloc((size_t)cr->nodes.count * sizeof(int));
    g.comp_size = (uint32_t *)calloc((size_t)cr->nodes.count, sizeof(uint32_t));
    if (g.head == NULL || g.next == NULL || g.idx == NULL || g.low == NULL ||
        g.onstack == NULL || g.stack == NULL || g.comp == NULL ||
        g.comp_size == NULL) {
        free(g.head);
        free(g.next);
        free(g.idx);
        free(g.low);
        free(g.onstack);
        free(g.stack);
        free(g.comp);
        free(g.comp_size);
        cycle_result_free(cr);
        return deps_fail(st, NULL, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                         LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
    }
    for (i = 0u; i < cr->nodes.count; ++i) {
        g.head[i] = -1;
        g.idx[i] = -1;
        g.low[i] = -1;
    }
    for (i = 0u; i < arc_count; ++i) {
        int from = node_find(&cr->nodes, arcs[i].from);
        if (from < 0) {
            continue;
        }
        g.next[i] = g.head[from];
        g.head[from] = (int)i;
    }
    g.comp_count = 0;
    g.next_idx = 0;
    g.sp = 0u;
    for (i = 0u; i < cr->nodes.count; ++i) {
        if (g.idx[i] < 0) {
            scc_visit(&g, (int)i);
        }
    }
    cr->comp_count = g.comp_count;
    cr->comp = g.comp;
    cr->comp_size = g.comp_size;
    free(g.head);
    free(g.next);
    free(g.idx);
    free(g.low);
    free(g.onstack);
    free(g.stack);
    return LV_OK;
}

static int node_is_cyclic(const cycle_result *cr, const wait_arc *arcs,
                          uint32_t arc_count, uint32_t node_idx)
{
    int cid = cr->comp[node_idx];
    if (cr->comp_size[cid] > 1u) {
        return 1;
    }
    return has_self_loop(arcs, arc_count, cr->nodes.cells[node_idx]);
}

/* ----------------------------------------------------- cycle chain search */

typedef struct chain_ctx {
    const wait_arc *arcs;
    uint32_t arc_count;
    const node_map *nodes;
    uint8_t *visited;
    uint32_t *path_nodes;
    uint64_t *path_edges;
} chain_ctx;

static int chain_dfs(chain_ctx *cx, int start_node, int cur_node,
                     uint32_t depth)
{
    uint32_t i;
    for (i = 0u; i < cx->arc_count; ++i) {
        const wait_arc *a = &cx->arcs[i];
        int next;
        if (cell_eq(a->from, cx->nodes->cells[cur_node]) == 0) {
            continue;
        }
        next = node_find(cx->nodes, a->to);
        if (next < 0) {
            continue;
        }
        if (next == start_node) {
            cx->path_edges[depth] = a->edge_id;
            return (int)(depth + 1u);
        }
        if (depth + 1u >= LVMPS_VIEW_MAX_CYCLE) {
            continue;
        }
        if (cx->visited[next] != 0) {
            continue;
        }
        cx->visited[next] = 1;
        cx->path_nodes[depth + 1u] = (uint32_t)next;
        cx->path_edges[depth] = a->edge_id;
        {
            int got = chain_dfs(cx, start_node, next, depth + 1u);
            if (got > 0) {
                return got;
            }
        }
        cx->visited[next] = 0;
    }
    return 0;
}

static lv_err apply_cycles(refresh_ctx *rc, const wait_arc *arcs,
                           uint32_t arc_count, const cycle_result *cr)
{
    lv_deps_service *st = rc->st;
    uint32_t i;
    uint32_t j;
    uint32_t k;
    for (i = 0u; i < rc->work_count; ++i) {
        cell_work *w = &rc->work[i];
        int has_cycle = 0;
        for (j = 0u; j < w->base_count; ++j) {
            deps_entry *e = &w->base[j];
            for (k = 0u; k < arc_count; ++k) {
                int from_node;
                if (arcs[k].edge_id != e->res.edge_id ||
                    cell_eq(arcs[k].from, w->cell) == 0) {
                    continue;
                }
                from_node = node_find(&cr->nodes, arcs[k].from);
                if (from_node >= 0 &&
                    node_is_cyclic(cr, arcs, arc_count,
                                   (uint32_t)from_node) != 0) {
                    e->state = (uint32_t)LV_DEP_STATE_CYCLE;
                    e->res.state = (uint32_t)LV_DEP_STATE_CYCLE;
                    e->res.state_detail = LVMPS_DEP_DETAIL_CYCLE;
                    e->res.last_error = LV_E_NOT_READY;
                    e->res.last_reason = (uint32_t)LV_REASON_NOT_READY;
                    has_cycle = 1;
                }
                break;
            }
        }
        w->chain_len = 0u;
        if (has_cycle == 0) {
            continue;
        }
        {
            int start_node = node_find(&cr->nodes, w->cell);
            if (start_node >= 0) {
                uint8_t *visited = (uint8_t *)calloc(
                    (size_t)cr->nodes.count, 1u);
                uint32_t *path_nodes = (uint32_t *)calloc(
                    (size_t)LVMPS_VIEW_MAX_CYCLE, sizeof(uint32_t));
                uint64_t *path_edges = (uint64_t *)calloc(
                    (size_t)LVMPS_VIEW_MAX_CYCLE, sizeof(uint64_t));
                if (visited != NULL && path_nodes != NULL &&
                    path_edges != NULL) {
                    chain_ctx cx;
                    int len;
                    visited[start_node] = 1u;
                    cx.arcs = arcs;
                    cx.arc_count = arc_count;
                    cx.nodes = &cr->nodes;
                    cx.visited = visited;
                    cx.path_nodes = path_nodes;
                    cx.path_edges = path_edges;
                    len = chain_dfs(&cx, start_node, start_node, 0u);
                    if (len > 0 && len <= (int)LVMPS_VIEW_MAX_CYCLE) {
                        w->chain_len = (uint32_t)len;
                        for (j = 0u; j < (uint32_t)len; ++j) {
                            w->chain_edge_ids[j] = path_edges[j];
                            w->chain_cells[j] =
                                j == 0u ? w->cell
                                        : cr->nodes.cells[path_nodes[j]];
                        }
                    }
                }
                free(visited);
                free(path_nodes);
                free(path_edges);
                if (visited == NULL || path_nodes == NULL ||
                    path_edges == NULL) {
                    return deps_fail(st, NULL, LV_E_ARENA_FULL,
                                     LV_REASON_CAPACITY,
                                     LVMPS_DEP_DETAIL_CAPACITY,
                                     DEPS_CNT_CAPACITY);
                }
            }
        }
    }
    return LV_OK;
}

/* ----------------------------------------------------- identity compare */

static int detail_eq(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return a == b;
    }
    return strcmp(a, b) == 0;
}

/* Two base resolutions bind the same identity iff the state, provider
 * identity/generation, source and protocol identity are equal and (for
 * identity-sensitive or pinned-backend edges only) the backend identity/
 * generation is equal. Flags are metadata (REVALIDATED/BACKEND_VISIBLE may
 * change on a stable proxy) and are not identity. */
static int res_identity_same(const lv_resolution_binding *old,
                             const lv_resolution_binding *nw)
{
    int identity_sensitive =
        (nw->flags & (uint32_t)LV_RESOLUTION_FLAG_IDENTITY_SENSITIVE) != 0u;
    int pin_backend =
        (nw->flags & (uint32_t)LV_RESOLUTION_FLAG_PIN_BACKEND) != 0u;
    if (old->state != nw->state ||
        !detail_eq(old->state_detail, nw->state_detail) ||
        old->last_error != nw->last_error ||
        old->last_reason != nw->last_reason ||
        old->source != nw->source ||
        old->provider_kind != nw->provider_kind ||
        !cell_eq(old->provider, nw->provider) ||
        old->provider_gen != nw->provider_gen ||
        old->slot_id != nw->slot_id || old->slot_epoch != nw->slot_epoch ||
        old->constraint_ref != nw->constraint_ref ||
        old->protocol.protocol_version != nw->protocol.protocol_version ||
        old->protocol.content_hash != nw->protocol.content_hash ||
        old->protocol.interface_hash != nw->protocol.interface_hash ||
        !str_eq_null(old->protocol.protocol_id, nw->protocol.protocol_id) ||
        old->required_capability_count != nw->required_capability_count) {
        return 0;
    }
    if ((identity_sensitive != 0 || pin_backend != 0) &&
        (!cell_eq(old->backend, nw->backend) ||
         old->backend_gen != nw->backend_gen ||
         old->backend_visible != nw->backend_visible)) {
        return 0;
    }
    return 1;
}

static int entry_semantic_same(const deps_entry *a, const deps_entry *b)
{
    const lv_resolution_binding *x = &a->res;
    const lv_resolution_binding *y = &b->res;
    if (a->kind != b->kind || a->state != b->state ||
        a->view_epoch != b->view_epoch || x->flags != y->flags ||
        x->resolution_id != y->resolution_id || x->edge_id != y->edge_id ||
        x->edge_gen != y->edge_gen || x->binding_gen != y->binding_gen ||
        !cell_eq(x->consumer, y->consumer) || x->realm != y->realm ||
        x->state != y->state || x->last_error != y->last_error ||
        x->last_reason != y->last_reason || x->source != y->source ||
        x->provider_kind != y->provider_kind ||
        !cell_eq(x->provider, y->provider) ||
        x->provider_gen != y->provider_gen || x->slot_id != y->slot_id ||
        x->slot_epoch != y->slot_epoch || !cell_eq(x->backend, y->backend) ||
        x->backend_gen != y->backend_gen ||
        x->backend_visible != y->backend_visible ||
        x->constraint_ref != y->constraint_ref ||
        x->protocol.protocol_version != y->protocol.protocol_version ||
        x->protocol.content_hash != y->protocol.content_hash ||
        x->protocol.interface_hash != y->protocol.interface_hash ||
        !str_eq_null(x->protocol.protocol_id, y->protocol.protocol_id) ||
        !str_eq_null(x->state_detail, y->state_detail)) {
        return 0;
    }
    return 1;
}

static int entries_semantic_same(const deps_entry *a, uint32_t na,
                                 const deps_entry *b, uint32_t nb)
{
    uint32_t i;
    if (na != nb) {
        return 0;
    }
    for (i = 0u; i < na; ++i) {
        if (entry_semantic_same(&a[i], &b[i]) == 0) {
            return 0;
        }
    }
    return 1;
}

static const deps_entry *find_entry_by_edge(const deps_entry *entries,
                                            uint32_t count, uint64_t edge_id)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        if (entries[i].res.edge_id == edge_id) {
            return &entries[i];
        }
    }
    return NULL;
}

/* Build final desired entries, minting/keeping resolution identities. */
static lv_err prepare_final(refresh_ctx *rc, uint64_t round,
                            uint64_t *inout_next_res_id,
                            uint32_t *out_changed,
                            uint32_t *out_conflicts, uint32_t *out_unres,
                            uint32_t *out_unsat)
{
    lv_deps_service *st = rc->st;
    uint32_t i;
    uint32_t j;
    lv_mono_time now;
    uint32_t conflicts = 0u;
    uint32_t unres = 0u;
    uint32_t unsat = 0u;
    uint32_t changed = 0u;

    (void)lvmps_clock_mono(&now);
    for (i = 0u; i < rc->work_count; ++i) {
        cell_work *w = &rc->work[i];
        deps_view *v = deps_view_find(st, w->cell);
        const deps_entry *old = v != NULL ? v->desired : NULL;
        uint32_t old_count = v != NULL ? v->desired_count : 0u;
        w->new_count = w->base_count;
        w->new_entries = NULL;
        if (w->new_count > 0u) {
            w->new_entries = (deps_entry *)calloc((size_t)w->new_count,
                                                  sizeof(*w->new_entries));
            if (w->new_entries == NULL) {
                return deps_fail(st, NULL, LV_E_ARENA_FULL,
                                 LV_REASON_CAPACITY,
                                 LVMPS_DEP_DETAIL_CAPACITY,
                                 DEPS_CNT_CAPACITY);
            }
        }
        for (j = 0u; j < w->base_count; ++j) {
            deps_entry nw = w->base[j];
            const deps_entry *prev = find_entry_by_edge(old, old_count,
                                                        nw.res.edge_id);
            int keep = 0;
            deps_edge *edge_slot;
            if (prev != NULL && prev->res.round != 0u &&
                res_identity_same(&prev->res, &nw.res) != 0) {
                keep = 1;
            }
            nw.kind = (uint32_t)LV_VIEW_KIND_DESIRED;
            nw.view_epoch = 0u;
            nw.state = nw.res.state;
            nw.res.round = round;
            if (keep != 0) {
                nw.res.resolution_id = prev->res.resolution_id;
                nw.res.binding_gen = prev->res.binding_gen;
                nw.res.resolved_at = prev->res.resolved_at;
            } else {
                edge_slot = deps_edge_find(st, nw.res.edge_id);
                if (edge_slot == NULL) {
                    return deps_fail(st, NULL, LV_E_INTERNAL,
                                     LV_REASON_INTERNAL,
                                     LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
                }
                (*inout_next_res_id) += 1u;
                if (*inout_next_res_id == 0u) {
                    *inout_next_res_id = 1u;
                }
                nw.res.resolution_id = *inout_next_res_id;
                nw.res.binding_gen = edge_slot->last_binding_gen + 1u;
                if (nw.res.binding_gen == 0u) {
                    nw.res.binding_gen = 1u;
                }
                nw.res.resolved_at = now;
            }
            nw.res.struct_size = (uint32_t)sizeof(lv_resolution_binding);
            w->new_entries[j] = nw;
            if (nw.state == (uint32_t)LV_DEP_STATE_CONFLICT) {
                conflicts += 1u;
            } else if (nw.state == (uint32_t)LV_DEP_STATE_UNRESOLVABLE) {
                unres += 1u;
            } else if (nw.state == (uint32_t)LV_DEP_STATE_UNSATISFIED) {
                unsat += 1u;
            }
        }
        if (entries_semantic_same(old, old_count, w->new_entries,
                                  w->new_count) == 0) {
            changed += 1u;
        }
    }
    *out_changed = changed;
    *out_conflicts = conflicts;
    *out_unres = unres;
    *out_unsat = unsat;
    return LV_OK;
}

/* ------------------------------------------------------------ refresh op */

lv_err deps_op_refresh(void *ctx, const lv_dep_refresh_request *request,
                       lv_dep_refresh_result *out, lv_cell_id *affected,
                       size_t affected_cap, lv_diag *diag)
{
    lv_deps_service *st = (lv_deps_service *)ctx;
    lv_err rc = LV_OK;
    norm_change *uniq = NULL;
    uint32_t uniq_count = 0u;
    uint32_t received = 0u;
    uint32_t collapsed = 0u;
    refresh_ctx rcx;
    uint32_t i;
    uint32_t j;
    uint32_t new_views = 0u;
    uint64_t new_round = 0u;
    uint64_t next_res_id;
    uint32_t changed = 0u;
    uint32_t conflicts = 0u;
    uint32_t unres = 0u;
    uint32_t unsat = 0u;
    uint32_t cycle_sccs = 0u;
    wait_arc *arcs = NULL;
    uint32_t arc_count = 0u;
    cycle_result cr;
    lv_mono_time now;
    lv_dep_refresh_result res;
    int all;
    int committed = 0;

    (void)memset(&rcx, 0, sizeof(rcx));
    (void)memset(&cr, 0, sizeof(cr));
    (void)memset(&res, 0, sizeof(res));
    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        (request->flags & ~(uint32_t)LV_DEP_REFRESH_ALL) != 0u ||
        out == NULL ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out)) ||
        (affected_cap > 0u && affected == NULL)) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    all = (request->flags & (uint32_t)LV_DEP_REFRESH_ALL) != 0u;
    if (all == 0) {
        if (request->change_count == 0u || request->changes == NULL) {
            rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
            goto out;
        }
    } else if (request->change_count > 0u && request->changes == NULL) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    if (request->change_count > REFRESH_MAX_CHANGES) {
        rc = deps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        goto out;
    }
    if (all == 0) {
        uniq = (norm_change *)calloc((size_t)request->change_count,
                                     sizeof(*uniq));
        if (uniq == NULL) {
            rc = deps_fail(st, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
            goto out;
        }
        for (i = 0u; i < request->change_count; ++i) {
            norm_change nc;
            int dup = 0;
            rc = change_validate(st, &request->changes[i], diag);
            if (rc != LV_OK) {
                goto out;
            }
            received += 1u;
            change_normalize(&request->changes[i], &nc);
            for (j = 0u; j < uniq_count; ++j) {
                if (change_same(&uniq[j], &nc) != 0) {
                    dup = 1;
                    break;
                }
            }
            if (dup != 0) {
                collapsed += 1u;
            } else {
                uniq[uniq_count] = nc;
                uniq_count += 1u;
            }
        }
    } else {
        received = request->change_count;
    }

    rcx.st = st;
    rcx.affected.cap = st->max_cells > 0u ? st->max_cells : 1u;
    rcx.affected.items = (lv_cell_id *)calloc((size_t)rcx.affected.cap,
                                              sizeof(*rcx.affected.items));
    if (rcx.affected.items == NULL) {
        rc = deps_fail(st, NULL, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        goto out;
    }
    if (all != 0) {
        for (i = 0u; i < st->max_edges; ++i) {
            const deps_edge *e = &st->edges[i];
            if (e->used != 0 && e->rec.active != 0u) {
                rc = cell_list_add(&rcx, e->rec.consumer);
                if (rc != LV_OK) {
                    goto out;
                }
            }
        }
        for (i = 0u; i < st->max_cells; ++i) {
            const deps_view *v = &st->views[i];
            if (v->used != 0 &&
                (v->desired_count > 0u || v->committed_count > 0u ||
                 v->retiring_count > 0u)) {
                rc = cell_list_add(&rcx, v->cell);
                if (rc != LV_OK) {
                    goto out;
                }
            }
        }
    } else {
        for (j = 0u; j < uniq_count; ++j) {
            const norm_change *c = &uniq[j];
            if (c->kind == (uint32_t)LV_DEP_CHANGE_TASK_PLAN) {
                rc = cell_list_add(&rcx, c->consumer);
                if (rc != LV_OK) {
                    goto out;
                }
            }
            for (i = 0u; i < st->max_edges; ++i) {
                if (edge_matches_change(&st->edges[i], c) != 0) {
                    rc = cell_list_add(&rcx, st->edges[i].rec.consumer);
                    if (rc != LV_OK) {
                        goto out;
                    }
                }
            }
            rc = add_actual_ref_consumers(&rcx, c);
            if (rc != LV_OK) {
                goto out;
            }
            if (c->kind == (uint32_t)LV_DEP_CHANGE_PROVIDER &&
                lvmps_cell_id_valid(c->provider) != 0) {
                for (i = 0u; i < st->max_providers; ++i) {
                    const deps_provider_slot *p = &st->providers[i];
                    int match;
                    if (p->used == 0 || p->has_current == 0 ||
                        p->realm != c->realm) {
                        continue;
                    }
                    if (c->service_key != NULL &&
                        c->service_key[0] != '\0' &&
                        strcmp(p->service_key, c->service_key) != 0) {
                        continue;
                    }
                    match = (cell_eq(p->provider, c->provider) != 0 &&
                             (c->provider_gen == 0u ||
                              p->provider_gen == c->provider_gen)) ||
                            (lvmps_cell_id_valid(p->backend) != 0 &&
                             cell_eq(p->backend, c->provider) != 0 &&
                             (c->provider_gen == 0u ||
                              p->backend_gen == c->provider_gen));
                    if (match != 0) {
                        rc = add_publication_consumers(&rcx, p->realm,
                                                       p->service_key);
                        if (rc != LV_OK) {
                            goto out;
                        }
                    }
                }
            }
        }
    }
    rc = close_affected(&rcx);
    if (rc != LV_OK) {
        goto out;
    }
    if (rcx.affected.count == 0u) {
        res.struct_size = (uint32_t)sizeof(res);
        res.flags = 0u;
        res.round = 0u;
        res.changes_received = received;
        res.changes_unique = all != 0 ? 0u : uniq_count;
        res.changes_collapsed = collapsed;
        st->counters.refreshes += 1u;
        st->counters.changes += (uint64_t)received;
        st->counters.changes_collapsed += (uint64_t)collapsed;
        lvmps_diag_clear(&res.diag);
        *out = res;
        deps_ok(diag);
        rc = LV_OK;
        goto out;
    }
    rcx.work_count = rcx.affected.count;
    rcx.work = (cell_work *)calloc((size_t)rcx.work_count, sizeof(*rcx.work));
    if (rcx.work == NULL) {
        rc = deps_fail(st, NULL, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        goto out;
    }
    for (i = 0u; i < rcx.work_count; ++i) {
        rc = work_alloc(&rcx, i);
        if (rc != LV_OK) {
            goto out;
        }
    }
    /* Cycle fixpoint: add every cell on a wait cycle to the affected set. */
    for (;;) {
        cycle_result ct;
        int added = 0;
        (void)memset(&ct, 0, sizeof(ct));
        free(arcs);
        arcs = NULL;
        arc_count = 0u;
        rc = build_arcs(&rcx, &arcs, &arc_count);
        if (rc != LV_OK) {
            goto out;
        }
        rc = compute_cycles(&rcx, arcs, arc_count, &ct);
        if (rc != LV_OK) {
            goto out;
        }
        for (i = 0u; i < ct.nodes.count; ++i) {
            if (node_is_cyclic(&ct, arcs, arc_count, i) != 0 &&
                cell_list_find(&rcx.affected, ct.nodes.cells[i]) < 0) {
                added = 1;
            }
        }
        if (added == 0) {
            cycle_result_free(&cr);
            cr = ct;
            break;
        }
        for (i = 0u; i < ct.nodes.count; ++i) {
            if (node_is_cyclic(&ct, arcs, arc_count, i) != 0) {
                rc = cell_list_add(&rcx, ct.nodes.cells[i]);
                if (rc != LV_OK) {
                    cycle_result_free(&ct);
                    goto out;
                }
            }
        }
        cycle_result_free(&ct);
        if (rcx.affected.count > rcx.work_count) {
            uint32_t old_count = rcx.work_count;
            cell_work *nw = (cell_work *)realloc(
                rcx.work, (size_t)rcx.affected.count * sizeof(*nw));
            if (nw == NULL) {
                rc = deps_fail(st, NULL, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
                goto out;
            }
            rcx.work = nw;
            rcx.work_count = rcx.affected.count;
            for (i = old_count; i < rcx.work_count; ++i) {
                (void)memset(&rcx.work[i], 0, sizeof(rcx.work[i]));
                rc = work_alloc(&rcx, i);
                if (rc != LV_OK) {
                    goto out;
                }
            }
        }
    }
    /* Capacity check and empty view pre-creation for affected cells. */
    for (i = 0u; i < rcx.work_count; ++i) {
        if (deps_view_find(st, rcx.work[i].cell) == NULL) {
            new_views += 1u;
        }
    }
    if (st->views_used + new_views > st->max_cells) {
        rc = deps_fail(st, NULL, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        goto out;
    }
    for (i = 0u; i < rcx.work_count; ++i) {
        if (deps_view_find(st, rcx.work[i].cell) == NULL) {
            deps_view *v = deps_view_alloc(st, rcx.work[i].cell);
            if (v == NULL) {
                rc = deps_fail(st, NULL, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                               LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
                goto out;
            }
            rcx.work[i].new_view = 1;
        }
    }
    rc = apply_cycles(&rcx, arcs, arc_count, &cr);
    if (rc != LV_OK) {
        goto out;
    }
    st->round_counter += 1u;
    if (st->round_counter == 0u) {
        st->round_counter = 1u;
    }
    new_round = st->round_counter;
    next_res_id = st->next_resolution_id;
    rc = prepare_final(&rcx, new_round, &next_res_id, &changed, &conflicts,
                       &unres, &unsat);
    if (rc != LV_OK) {
        goto out;
    }
    (void)lvmps_clock_mono(&now);
    /* Commit: arrays are ready; swap desired views and update generations. */
    for (i = 0u; i < rcx.work_count; ++i) {
        cell_work *w = &rcx.work[i];
        deps_view *v = deps_view_find(st, w->cell);
        uint32_t declared;
        if (v == NULL) {
            rc = deps_fail(st, NULL, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                           LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
            goto out;
        }
        free(v->desired);
        v->desired = w->new_entries;
        w->new_entries = NULL;
        v->desired_count = w->new_count;
        v->desired_round = new_round;
        v->desired_at = now;
        v->desired_cycle_len = w->chain_len;
        memset(v->desired_cycle_cells, 0, sizeof(v->desired_cycle_cells));
        memset(v->desired_cycle_edge_ids, 0,
               sizeof(v->desired_cycle_edge_ids));
        for (j = 0u; j < w->chain_len && j < LVMPS_VIEW_MAX_CYCLE; ++j) {
            v->desired_cycle_cells[j] = w->chain_cells[j];
            v->desired_cycle_edge_ids[j] = w->chain_edge_ids[j];
        }
        declared = deps_declared_count(st, v->cell, 0);
        v->desired_status = deps_view_status_desired(st, v, declared);
        v->status = deps_view_status_committed(st, v, declared);
        for (j = 0u; j < v->desired_count; ++j) {
            deps_edge *slot = deps_edge_find(st, v->desired[j].res.edge_id);
            if (slot != NULL &&
                v->desired[j].res.binding_gen > slot->last_binding_gen) {
                slot->last_binding_gen = v->desired[j].res.binding_gen;
            }
        }
    }
    (void)lvmps_clock_mono(&now);
    st->next_resolution_id = next_res_id;
    committed = 1;
    /* Count cyclic SCCs in the final wait graph for stats. */
    if (cr.comp_count > 0) {
        uint8_t *seen = (uint8_t *)calloc((size_t)cr.comp_count, 1u);
        if (seen != NULL) {
            for (i = 0u; i < cr.nodes.count; ++i) {
                int cid = cr.comp[i];
                if (seen[cid] != 0) {
                    continue;
                }
                seen[cid] = 1u;
                if (node_is_cyclic(&cr, arcs, arc_count, i) != 0) {
                    cycle_sccs += 1u;
                }
            }
            free(seen);
        }
    }
    res.struct_size = (uint32_t)sizeof(res);
    res.flags = 0u;
    res.round = new_round;
    res.changes_received = received;
    res.changes_unique = all != 0 ? 0u : uniq_count;
    res.changes_collapsed = collapsed;
    res.affected_count = rcx.work_count;
    res.affected_returned = 0u;
    res.changed_count = changed;
    if (affected != NULL && affected_cap > 0u) {
        lv_cell_id *sorted = (lv_cell_id *)malloc(
            (size_t)rcx.work_count * sizeof(*sorted));
        if (sorted != NULL) {
            for (i = 0u; i < rcx.work_count; ++i) {
                sorted[i] = rcx.affected.items[i];
            }
            qsort(sorted, (size_t)rcx.work_count, sizeof(*sorted),
                  cell_cmp_qsort);
            for (i = 0u; i < rcx.work_count && i < affected_cap; ++i) {
                affected[i] = sorted[i];
            }
            res.affected_returned = (uint32_t)(
                rcx.work_count < affected_cap ? rcx.work_count : affected_cap);
            free(sorted);
        } else {
            for (i = 0u; i < rcx.work_count && i < affected_cap; ++i) {
                affected[i] = rcx.affected.items[i];
            }
            res.affected_returned = (uint32_t)(
                rcx.work_count < affected_cap ? rcx.work_count : affected_cap);
        }
    }
    for (i = 0u; i < rcx.work_count; ++i) {
        deps_view *v = deps_view_find(st, rcx.affected.items[i]);
        uint32_t declared;
        uint32_t ds;
        if (v == NULL) {
            continue;
        }
        declared = deps_declared_count(st, v->cell, 0);
        ds = deps_view_status_desired(st, v, declared);
        if (ds == (uint32_t)LV_VIEW_STATUS_SATISFIED) {
            res.satisfied_cells += 1u;
        } else if (ds == (uint32_t)LV_VIEW_STATUS_UNSATISFIED) {
            res.unsatisfied_cells += 1u;
        } else if (ds == (uint32_t)LV_VIEW_STATUS_CONFLICT) {
            res.conflicted_cells += 1u;
        } else if (ds == (uint32_t)LV_VIEW_STATUS_UNRESOLVABLE) {
            res.unresolvable_cells += 1u;
        } else if (ds == (uint32_t)LV_VIEW_STATUS_CYCLE) {
            res.cycle_cells += 1u;
        } else {
            res.empty_cells += 1u;
        }
    }
    st->counters.refreshes += 1u;
    st->counters.changes += (uint64_t)received;
    st->counters.changes_collapsed += (uint64_t)collapsed;
    st->counters.affected_cells += (uint64_t)rcx.work_count;
    st->counters.changed_cells += (uint64_t)changed;
    st->counters.conflict_states += (uint64_t)conflicts;
    st->counters.unresolvable_states += (uint64_t)unres;
    st->counters.unsatisfied_states += (uint64_t)unsat;
    st->counters.cycle_detections += (uint64_t)cycle_sccs;
    lvmps_diag_clear(&res.diag);
    *out = res;
    deps_ok(diag);
    rc = LV_OK;
out:
    if (committed == 0 && rcx.work != NULL) {
        for (i = 0u; i < rcx.work_count; ++i) {
            if (rcx.work[i].new_view != 0) {
                deps_view *v = deps_view_find(st, rcx.work[i].cell);
                if (v != NULL && v->desired == NULL && v->committed == NULL &&
                    v->retiring == NULL) {
                    memset(v, 0, sizeof(*v));
                    if (st->views_used > 0u) {
                        st->views_used -= 1u;
                    }
                }
            }
        }
    }
    free(uniq);
    if (rcx.work != NULL) {
        for (i = 0u; i < rcx.work_count; ++i) {
            free(rcx.work[i].base);
            free(rcx.work[i].new_entries);
        }
        free(rcx.work);
    }
    free(rcx.affected.items);
    free(arcs);
    cycle_result_free(&cr);
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

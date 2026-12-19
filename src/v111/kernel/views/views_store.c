/* lv-MPS v1.11 views: per-Cell desired/committed/retiring views and epochs.
 *
 * Implements get_view, list_view_entries, publish_view, release_retiring and
 * actual_refs from lvmps_deps_ops_v1 (include/lvmps/kernel/deps.h and
 * views.h). State lives in lv_deps_service (internal/deps/deps_internal.h);
 * every operation is serialized by the service mutex and invokes no plugin
 * callbacks. publish_view() is the only epoch transition: it is a CAS on the
 * committed epoch and desired round and swaps prepared arrays atomically.
 *
 * ASCII-only by contract.
 */
#include "internal/deps/deps_internal.h"

#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------- status helpers */

static uint32_t deps_status_from_entries(const deps_entry *entries,
                                         uint32_t count)
{
    uint32_t i;
    int conflict = 0;
    int unresolvable = 0;
    int unsatisfied = 0;
    if (count == 0u) {
        return (uint32_t)LV_VIEW_STATUS_EMPTY;
    }
    for (i = 0u; i < count; ++i) {
        uint32_t state = entries[i].res.state;
        if (state == (uint32_t)LV_DEP_STATE_CYCLE) {
            return (uint32_t)LV_VIEW_STATUS_CYCLE;
        }
        if (state == (uint32_t)LV_DEP_STATE_CONFLICT) {
            conflict = 1;
        } else if (state == (uint32_t)LV_DEP_STATE_UNRESOLVABLE) {
            unresolvable = 1;
        } else if (state != (uint32_t)LV_DEP_STATE_SATISFIED &&
                   state != (uint32_t)LV_DEP_STATE_OPTIONAL_ABSENT) {
            unsatisfied = 1;
        }
    }
    if (conflict != 0) {
        return (uint32_t)LV_VIEW_STATUS_CONFLICT;
    }
    if (unresolvable != 0) {
        return (uint32_t)LV_VIEW_STATUS_UNRESOLVABLE;
    }
    if (unsatisfied != 0) {
        return (uint32_t)LV_VIEW_STATUS_UNSATISFIED;
    }
    return (uint32_t)LV_VIEW_STATUS_SATISFIED;
}

uint32_t deps_view_status_committed(const lv_deps_service *st,
                                    const deps_view *v, uint32_t declared)
{
    (void)st;
    if (v == NULL || v->committed_count == 0u) {
        return declared == 0u ? (uint32_t)LV_VIEW_STATUS_EMPTY
                              : (uint32_t)LV_VIEW_STATUS_UNSATISFIED;
    }
    return deps_status_from_entries(v->committed, v->committed_count);
}

uint32_t deps_view_status_desired(const lv_deps_service *st,
                                  const deps_view *v, uint32_t declared)
{
    uint32_t status;
    (void)st;
    if (v == NULL || v->desired_count == 0u) {
        return declared == 0u ? (uint32_t)LV_VIEW_STATUS_EMPTY
                              : (uint32_t)LV_VIEW_STATUS_UNSATISFIED;
    }
    status = deps_status_from_entries(v->desired, v->desired_count);
    if (status == (uint32_t)LV_VIEW_STATUS_SATISFIED &&
        declared > v->desired_count) {
        /* A declared edge has not been refreshed into desired yet. */
        return (uint32_t)LV_VIEW_STATUS_UNSATISFIED;
    }
    return status;
}

void deps_view_state_counts(const lv_deps_service *st, const deps_view *v,
                            uint32_t *out_desired_status,
                            uint32_t *out_status)
{
    uint32_t declared = deps_declared_count(st, v->cell, 0);
    if (out_desired_status != NULL) {
        *out_desired_status = deps_view_status_desired(st, v, declared);
    }
    if (out_status != NULL) {
        *out_status = deps_view_status_committed(st, v, declared);
    }
}

void deps_view_entry_export(const deps_entry *in, lv_view_entry *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->kind = in->kind;
    out->state = in->state;
    out->view_epoch = in->view_epoch;
    out->resolution = in->res;
    out->resolution.struct_size = (uint32_t)sizeof(lv_resolution_binding);
}

/* --------------------------------------------------------------- get_view */

lv_err deps_op_get_view(void *ctx, lv_cell_id cell, lv_view_info *out,
                        lv_diag *diag)
{
    lv_deps_service *st = (lv_deps_service *)ctx;
    lv_err rc;
    deps_view *v;
    lv_view_info info;
    uint32_t declared;
    uint32_t desired_status;
    uint32_t status;
    uint32_t i;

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
        goto done;
    }
    if (out == NULL || !lvmps_cell_id_valid(cell) ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto done;
    }
    if (!deps_cell_known(st, cell)) {
        rc = deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DEP_DETAIL_CELL_UNKNOWN, DEPS_CNT_NONE);
        goto done;
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.cell = cell;
    v = deps_view_find(st, cell);
    declared = deps_declared_count(st, cell, 0);
    info.declared_edges = declared;
    if (v == NULL) {
        desired_status = deps_view_status_desired(st, NULL, declared);
        status = deps_view_status_committed(st, NULL, declared);
        info.status = status;
        info.desired_status = desired_status;
    } else {
        deps_view_state_counts(st, v, &desired_status, &status);
        info.epoch = v->epoch;
        info.desired_round = v->desired_round;
        info.committed_round = v->committed_round;
        info.status = status;
        info.desired_status = desired_status;
        info.committed_count = v->committed_count;
        info.desired_count = v->desired_count;
        info.retiring_count = v->retiring_count;
        if (desired_status == (uint32_t)LV_VIEW_STATUS_CYCLE) {
            info.cycle_source = (uint32_t)LV_VIEW_KIND_DESIRED;
            info.cycle_len = v->desired_cycle_len;
            if (info.cycle_len > LVMPS_VIEW_MAX_CYCLE) {
                info.cycle_len = 0u;
            }
            for (i = 0u; i < info.cycle_len; ++i) {
                info.cycle_cells[i] = v->desired_cycle_cells[i];
                info.cycle_edge_ids[i] = v->desired_cycle_edge_ids[i];
            }
        } else if (status == (uint32_t)LV_VIEW_STATUS_CYCLE) {
            info.cycle_source = (uint32_t)LV_VIEW_KIND_COMMITTED;
            info.cycle_len = v->committed_cycle_len;
            if (info.cycle_len > LVMPS_VIEW_MAX_CYCLE) {
                info.cycle_len = 0u;
            }
            for (i = 0u; i < info.cycle_len; ++i) {
                info.cycle_cells[i] = v->committed_cycle_cells[i];
                info.cycle_edge_ids[i] = v->committed_cycle_edge_ids[i];
            }
        }
        info.published_at = v->published_at;
        info.desired_at = v->desired_at;
    }
    *out = info;
    deps_ok(diag);
    rc = LV_OK;
done:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

/* ------------------------------------------------------ list_view_entries */

lv_err deps_op_list_view_entries(void *ctx, lv_cell_id cell, uint32_t kind,
                                 lv_view_entry *out, size_t cap,
                                 size_t *out_count, lv_diag *diag)
{
    lv_deps_service *st = (lv_deps_service *)ctx;
    lv_err rc;
    deps_view *v;
    const deps_entry *entries = NULL;
    uint32_t count = 0u;
    uint32_t i;
    size_t filled = 0u;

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
        goto done;
    }
    if (out_count == NULL || !lvmps_cell_id_valid(cell) ||
        (cap > 0u && out == NULL) ||
        (kind != (uint32_t)LV_VIEW_KIND_DESIRED &&
         kind != (uint32_t)LV_VIEW_KIND_COMMITTED &&
         kind != (uint32_t)LV_VIEW_KIND_RETIRING)) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto done;
    }
    if (!deps_cell_known(st, cell)) {
        rc = deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DEP_DETAIL_CELL_UNKNOWN, DEPS_CNT_NONE);
        goto done;
    }
    v = deps_view_find(st, cell);
    if (v != NULL) {
        if (kind == (uint32_t)LV_VIEW_KIND_DESIRED) {
            entries = v->desired;
            count = v->desired_count;
        } else if (kind == (uint32_t)LV_VIEW_KIND_COMMITTED) {
            entries = v->committed;
            count = v->committed_count;
        } else {
            entries = v->retiring;
            count = v->retiring_count;
        }
    }
    *out_count = (size_t)count;
    for (i = 0u; i < count && filled < cap; ++i) {
        deps_view_entry_export(&entries[i], &out[filled]);
        filled += 1u;
    }
    if (filled < (size_t)count) {
        rc = deps_fail(st, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_LIST, DEPS_CNT_NONE);
        goto done;
    }
    deps_ok(diag);
    rc = LV_OK;
done:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

/* ------------------------------------------------------------ publish_view */

static int deps_has_resolution(const deps_entry *entries, uint32_t count,
                               uint64_t resolution_id)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        if (entries[i].res.resolution_id == resolution_id) {
            return 1;
        }
    }
    return 0;
}

lv_err deps_op_publish_view(void *ctx,
                            const lv_view_publish_request *request,
                            lv_view_publish_result *out, lv_diag *diag)
{
    lv_deps_service *st = (lv_deps_service *)ctx;
    lv_err rc;
    deps_view *v;
    uint64_t old_epoch;
    uint64_t desired_round;
    uint64_t committed_round;
    uint32_t i;
    uint32_t added = 0u;
    uint32_t dropped = 0u;
    deps_entry *new_committed = NULL;
    deps_entry *new_retiring = NULL;
    uint32_t new_committed_count;
    uint32_t new_retiring_count;
    uint64_t new_epoch;
    lv_mono_time now;
    lv_view_publish_result res;
    uint32_t status;
    uint32_t desired_status;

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
        goto done;
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        request->reserved2 != 0u || out == NULL ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out)) ||
        !lvmps_cell_id_valid(request->cell)) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto done;
    }
    if (!deps_cell_known(st, request->cell)) {
        rc = deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DEP_DETAIL_CELL_UNKNOWN, DEPS_CNT_NONE);
        goto done;
    }
    v = deps_view_find(st, request->cell);
    old_epoch = v != NULL ? v->epoch : 0u;
    desired_round = v != NULL ? v->desired_round : 0u;
    committed_round = v != NULL ? v->committed_round : 0u;
    if (request->expected_epoch != old_epoch) {
        rc = deps_fail(st, diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_BINDING_STALE, LVMPS_DEP_DETAIL_EPOCH,
                       DEPS_CNT_STALE_EPOCH);
        goto done;
    }
    if (request->expected_round != 0u &&
        request->expected_round != desired_round) {
        rc = deps_fail(st, diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_BINDING_STALE, LVMPS_DEP_DETAIL_ROUND,
                       DEPS_CNT_NONE);
        goto done;
    }
    memset(&res, 0, sizeof(res));
    res.struct_size = (uint32_t)sizeof(res);
    if (v == NULL) {
        uint32_t declared = deps_declared_count(st, request->cell, 0);
        res.status = deps_view_status_committed(st, NULL, declared);
        res.desired_status = deps_view_status_desired(st, NULL, declared);
        res.old_epoch = 0u;
        res.new_epoch = 0u;
        res.round = 0u;
        *out = res;
        deps_ok(diag);
        st->counters.publishes += 1u;
        rc = LV_OK;
        goto done;
    }
    if (v->desired_count > 0u) {
        if (desired_round == 0u) {
            rc = deps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DEP_DETAIL_MIXED_ROUND, DEPS_CNT_NONE);
            goto done;
        }
        for (i = 0u; i < v->desired_count; ++i) {
            if (v->desired[i].res.round != desired_round ||
                v->desired[i].res.resolution_id == 0u) {
                rc = deps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DEP_DETAIL_MIXED_ROUND, DEPS_CNT_NONE);
                goto done;
            }
        }
    } else if (desired_round != 0u && desired_round == committed_round) {
        /* Nothing new and no entries: fall through to the no-op path. */
    }
    if (desired_round == committed_round) {
        deps_view_state_counts(st, v, &res.desired_status, &res.status);
        res.published = 0u;
        res.old_epoch = v->epoch;
        res.new_epoch = v->epoch;
        res.round = desired_round;
        *out = res;
        deps_ok(diag);
        st->counters.publishes += 1u;
        rc = LV_OK;
        goto done;
    }
    /* Count old committed entries that move to retiring or are dropped. */
    for (i = 0u; i < v->committed_count; ++i) {
        const deps_entry *old = &v->committed[i];
        if (deps_has_resolution(v->desired, v->desired_count,
                                old->res.resolution_id) != 0) {
            continue; /* same resolution identity stays committed */
        }
        if (old->res.provider_gen != 0u && old->res.provider.realm != 0u &&
            old->res.provider.instance != 0u &&
            old->res.provider.generation != 0u) {
            added += 1u;
        } else {
            dropped += 1u;
        }
    }
    if (st->retiring_total + (uint64_t)added > st->max_retiring_total) {
        rc = deps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        goto done;
    }
    new_committed_count = v->desired_count;
    new_retiring_count = v->retiring_count + added;
    if (new_committed_count > 0u) {
        new_committed = (deps_entry *)calloc((size_t)new_committed_count,
                                             sizeof(*new_committed));
    }
    if (new_retiring_count > 0u) {
        new_retiring = (deps_entry *)calloc((size_t)new_retiring_count,
                                            sizeof(*new_retiring));
    }
    if ((new_committed_count > 0u && new_committed == NULL) ||
        (new_retiring_count > 0u && new_retiring == NULL)) {
        free(new_committed);
        free(new_retiring);
        rc = deps_fail(st, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        goto done;
    }
    (void)lvmps_clock_mono(&now);
    new_epoch = v->epoch + 1u;
    if (new_epoch == 0u) {
        new_epoch = 1u;
    }
    for (i = 0u; i < new_committed_count; ++i) {
        new_committed[i] = v->desired[i];
        new_committed[i].kind = (uint32_t)LV_VIEW_KIND_COMMITTED;
        new_committed[i].state = new_committed[i].res.state;
        new_committed[i].view_epoch = new_epoch;
        new_committed[i].res.struct_size =
            (uint32_t)sizeof(lv_resolution_binding);
        new_committed[i].res.round = desired_round;
    }
    /* Preserve old surviving committed entries? They are replaced by the new
     * committed copy with the same resolution identity (same resolution_id). */
    for (i = 0u; i < v->retiring_count; ++i) {
        new_retiring[i] = v->retiring[i];
    }
    {
        uint32_t pos = v->retiring_count;
        for (i = 0u; i < v->committed_count; ++i) {
            deps_entry old = v->committed[i];
            if (deps_has_resolution(v->desired, v->desired_count,
                                    old.res.resolution_id) != 0) {
                continue;
            }
            if (old.res.provider_gen != 0u && old.res.provider.realm != 0u &&
                old.res.provider.instance != 0u &&
                old.res.provider.generation != 0u) {
                old.kind = (uint32_t)LV_VIEW_KIND_RETIRING;
                old.state = (uint32_t)LV_DEP_STATE_RETIRING;
                old.res.state = (uint32_t)LV_DEP_STATE_RETIRING;
                old.res.state_detail = NULL;
                old.res.last_error = LV_OK;
                old.res.last_reason = (uint32_t)LV_REASON_NONE;
                old.res.struct_size = (uint32_t)sizeof(lv_resolution_binding);
                new_retiring[pos] = old;
                pos += 1u;
            }
        }
    }
    free(v->committed);
    free(v->retiring);
    v->committed = new_committed;
    v->committed_count = new_committed_count;
    v->retiring = new_retiring;
    v->retiring_count = new_retiring_count;
    v->epoch = new_epoch;
    v->committed_round = desired_round;
    v->published_at = now;
    v->committed_cycle_len = v->desired_cycle_len;
    for (i = 0u; i < LVMPS_VIEW_MAX_CYCLE; ++i) {
        v->committed_cycle_cells[i] = v->desired_cycle_cells[i];
        v->committed_cycle_edge_ids[i] = v->desired_cycle_edge_ids[i];
    }
    deps_view_state_counts(st, v, &desired_status, &status);
    v->status = status;
    v->desired_status = desired_status;
    st->retiring_total += (uint64_t)added;
    st->counters.retiring_added += (uint64_t)added;
    st->counters.publishes += 1u;
    st->counters.published_epochs += 1u;
    res.struct_size = (uint32_t)sizeof(res);
    res.published = 1u;
    res.retired_added = added;
    res.retired_dropped = dropped;
    res.status = status;
    res.desired_status = desired_status;
    res.old_epoch = old_epoch;
    res.new_epoch = new_epoch;
    res.round = desired_round;
    lvmps_diag_clear(&res.diag);
    *out = res;
    deps_ok(diag);
    rc = LV_OK;
done:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

/* --------------------------------------------------------- release_retiring */

lv_err deps_op_release_retiring(void *ctx,
                                const lv_deps_release_retiring *request,
                                lv_diag *diag)
{
    lv_deps_service *st = (lv_deps_service *)ctx;
    lv_err rc;
    deps_view *v;
    uint32_t i;
    uint32_t found = UINT32_MAX;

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
        goto done;
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        (request->flags & ~(uint32_t)LV_DEPS_RELEASE_CLEANUP_VERIFIED) != 0u ||
        request->reserved != 0u || request->reserved2 != 0u ||
        !lvmps_cell_id_valid(request->cell) || request->resolution_id == 0u ||
        !deps_evidence_input_ok(&request->evidence)) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto done;
    }
    if (!deps_cell_known(st, request->cell)) {
        rc = deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DEP_DETAIL_CELL_UNKNOWN, DEPS_CNT_NONE);
        goto done;
    }
    if ((request->flags & (uint32_t)LV_DEPS_RELEASE_CLEANUP_VERIFIED) == 0u) {
        rc = deps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_DEP_DETAIL_CLEANUP_UNVERIFIED, DEPS_CNT_NONE);
        goto done;
    }
    v = deps_view_find(st, request->cell);
    if (v != NULL) {
        for (i = 0u; i < v->retiring_count; ++i) {
            if (v->retiring[i].res.resolution_id == request->resolution_id &&
                v->retiring[i].res.binding_gen ==
                    request->expected_binding_gen) {
                found = i;
                break;
            }
        }
    }
    if (found == UINT32_MAX) {
        rc = deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DEP_DETAIL_RESOLUTION_UNKNOWN, DEPS_CNT_NONE);
        goto done;
    }
    if (found + 1u < v->retiring_count) {
        memmove(&v->retiring[found], &v->retiring[found + 1u],
                (size_t)(v->retiring_count - found - 1u) *
                    sizeof(*v->retiring));
    }
    v->retiring_count -= 1u;
    if (st->retiring_total > 0u) {
        st->retiring_total -= 1u;
    }
    st->counters.retiring_released += 1u;
    deps_ok(diag);
    rc = LV_OK;
done:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

/* ------------------------------------------------------------ actual_refs */

static int deps_actual_ref_matches(const lv_dep_ref_query *q,
                                   const deps_entry *e)
{
    if (e->res.provider.realm != q->provider.realm ||
        e->res.provider.instance != q->provider.instance ||
        e->res.provider.generation != q->provider.generation) {
        return 0;
    }
    if (e->res.provider_gen != q->provider_gen) {
        return 0;
    }
    if (q->backend.realm != 0u || q->backend.instance != 0u ||
        q->backend.generation != 0u) {
        if (e->res.backend.realm != q->backend.realm ||
            e->res.backend.instance != q->backend.instance ||
            e->res.backend.generation != q->backend.generation ||
            e->res.backend_gen != q->backend_gen) {
            return 0;
        }
    }
    return 1;
}

static void deps_actual_ref_fill(const deps_view *v, const deps_entry *e,
                                 uint32_t placement, lv_dep_actual_ref *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->placement = placement;
    out->state = e->res.state;
    out->consumer = v->cell;
    out->edge_id = e->res.edge_id;
    out->resolution_id = e->res.resolution_id;
    out->binding_gen = e->res.binding_gen;
    out->provider_gen = e->res.provider_gen;
    out->provider = e->res.provider;
    out->backend = e->res.backend;
    out->backend_gen = e->res.backend_gen;
    out->view_epoch = e->view_epoch;
    out->realm = e->res.realm;
    out->service_key = e->res.service_key;
}

lv_err deps_op_actual_refs(void *ctx, const lv_dep_ref_query *query,
                           lv_dep_actual_ref *out, size_t cap,
                           size_t *out_count, lv_diag *diag)
{
    lv_deps_service *st = (lv_deps_service *)ctx;
    lv_err rc;
    uint32_t i;
    uint32_t j;
    size_t total = 0u;
    size_t filled = 0u;
    int backend_filter;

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
        goto done;
    }
    if (out_count == NULL || (cap > 0u && out == NULL) || query == NULL ||
        query->struct_size != (uint32_t)sizeof(*query) ||
        query->flags != 0u || query->reserved != 0u ||
        query->reserved2 != 0u || !lvmps_cell_id_valid(query->provider) ||
        query->provider_gen == 0u) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto done;
    }
    backend_filter = query->backend.realm != 0u ||
                     query->backend.instance != 0u ||
                     query->backend.generation != 0u;
    if (backend_filter != 0) {
        if (!lvmps_cell_id_valid(query->backend) ||
            query->backend_gen == 0u) {
            rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
            goto done;
        }
    } else if (query->backend_gen != 0u) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto done;
    }
    for (i = 0u; i < st->max_cells; ++i) {
        const deps_view *v = &st->views[i];
        if (v->used == 0) {
            continue;
        }
        for (j = 0u; j < v->committed_count; ++j) {
            if (deps_actual_ref_matches(query, &v->committed[j]) != 0) {
                total += 1u;
            }
        }
        for (j = 0u; j < v->retiring_count; ++j) {
            if (deps_actual_ref_matches(query, &v->retiring[j]) != 0) {
                total += 1u;
            }
        }
    }
    *out_count = total;
    if (filled < cap) {
        for (i = 0u; i < st->max_cells; ++i) {
            const deps_view *v = &st->views[i];
            if (v->used == 0) {
                continue;
            }
            for (j = 0u; j < v->committed_count && filled < cap; ++j) {
                if (deps_actual_ref_matches(query, &v->committed[j]) != 0) {
                    deps_actual_ref_fill(v, &v->committed[j],
                                         (uint32_t)LV_VIEW_KIND_COMMITTED,
                                         &out[filled]);
                    filled += 1u;
                }
            }
        }
        for (i = 0u; i < st->max_cells; ++i) {
            const deps_view *v = &st->views[i];
            if (v->used == 0) {
                continue;
            }
            for (j = 0u; j < v->retiring_count && filled < cap; ++j) {
                if (deps_actual_ref_matches(query, &v->retiring[j]) != 0) {
                    deps_actual_ref_fill(v, &v->retiring[j],
                                         (uint32_t)LV_VIEW_KIND_RETIRING,
                                         &out[filled]);
                    filled += 1u;
                }
            }
        }
    }
    if (filled < total) {
        rc = deps_fail(st, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_LIST, DEPS_CNT_NONE);
        goto done;
    }
    deps_ok(diag);
    rc = LV_OK;
done:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

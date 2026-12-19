/* lv-MPS v1.11 lifecycle service: stop, drain, fail, destroy and same-
 * generation lifecycle-ownership transfer (M3.C).
 *
 * Four independent stop facts: stop dispatch, cancel requested, work actually
 * stopped and completion withdrawn. request_stop never reports work stopped
 * (work_stopped is always 0); only drain may report DRAINED when every
 * authoritative count is zero. No timeout, quiet period or cancelled caller
 * proves drain. Destroy requires DRAINED (or FAILED with settled/takeover
 * evidence), CellCore permission and a zero pending snapshot; DESTROYED is
 * absorbing. Transfer is same-generation only, requires both confirmations and
 * explicit transfer of every pending responsibility, and never creates a
 * second owner. probe/observe callbacks are always invoked outside the lock.
 *
 * ASCII-only by contract.
 */
#include "internal/lifecycle/lifecycle_state.h"

#include <lvmps/kernel/fixed_point.h>

#include <stdint.h>
#include <stdlib.h>

static lv_err lc_ctl_arg_error(lv_diag *diag, uint32_t line)
{
    return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_LIFECYCLE_ARGS, line);
}

static lv_err lc_ctl_phase_error(lv_lifecycle_service *st, lv_diag *diag,
                                 lv_err err, uint32_t line)
{
    if (st != NULL) {
        __atomic_fetch_add(&st->phase_rejects, 1u, __ATOMIC_RELAXED);
    }
    return lc_diag_fail(diag, err, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_LIFECYCLE_PHASE, line);
}

static int lc_out_ok(const void *out, uint32_t size)
{
    if (out == NULL) {
        return 1;
    }
    {
        uint32_t declared;
        memcpy(&declared, out, sizeof(declared));
        return declared == 0u || declared == size;
    }
}

static int lc_id_eq(const lv_cell_id *a, const lv_cell_id *b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}

/* ---------------------------------------------------------------- stop */

/* Collect owned descendants of root (children whose lifecycle owner is the
 * node above them), in BFS order. Called with the service lock held. */
static lv_err lc_collect_owned_locked(lv_lifecycle_service *st,
                                      const lv_cell_id *root,
                                      lv_cell_id **out_ids,
                                      uint32_t *out_n)
{
    lv_cell_id *owned = NULL;
    lv_cell_id *queue = NULL;
    uint32_t owned_n = 0u;
    uint32_t owned_cap = 0u;
    uint32_t qh = 0u;
    uint32_t qt = 0u;
    uint32_t queue_cap = 0u;
    lv_err err = LV_OK;

    *out_ids = NULL;
    *out_n = 0u;
    owned_cap = 16u;
    queue_cap = 16u;
    owned = (lv_cell_id *)malloc(owned_cap * sizeof(*owned));
    queue = (lv_cell_id *)malloc(queue_cap * sizeof(*queue));
    if (owned == NULL || queue == NULL) {
        free(owned);
        free(queue);
        return LV_E_ARENA_FULL;
    }
    queue[qt++] = *root;
    while (qh < qt) {
        lv_cell_id node = queue[qh++];
        lv_cell_id *kids = NULL;
        uint32_t kn = 0u;
        uint32_t k;
        err = lc_children_collect_locked(st, &node, &kids, &kn);
        if (err != LV_OK) {
            break;
        }
        for (k = 0u; k < kn; ++k) {
            lv_cell_id kid = kids[k];
            lv_cell_info kci;
            lv_cell_id kowner;
            memset(&kci, 0, sizeof(kci));
            if (lvmps_cell_core_get(st->cells, &kid, &kci) != LV_OK) {
                continue;
            }
            lc_owner_resolve_locked(st, &kid, &kci, &kowner, NULL);
            if (!lc_id_eq(&kowner, &node)) {
                continue;
            }
            if (owned_n >= owned_cap) {
                uint32_t ncap = owned_cap * 2u;
                lv_cell_id *grown =
                    (lv_cell_id *)realloc(owned, ncap * sizeof(*grown));
                if (grown == NULL) {
                    err = LV_E_ARENA_FULL;
                    break;
                }
                owned = grown;
                owned_cap = ncap;
            }
            owned[owned_n++] = kid;
            if (qt >= queue_cap) {
                uint32_t ncap = queue_cap * 2u;
                lv_cell_id *grown =
                    (lv_cell_id *)realloc(queue, ncap * sizeof(*grown));
                if (grown == NULL) {
                    err = LV_E_ARENA_FULL;
                    break;
                }
                queue = grown;
                queue_cap = ncap;
            }
            queue[qt++] = kid;
        }
        free(kids);
        if (err != LV_OK) {
            break;
        }
    }
    free(queue);
    if (err != LV_OK) {
        free(owned);
        return err;
    }
    *out_ids = owned;
    *out_n = owned_n;
    return LV_OK;
}

static uint32_t lc_owned_children_stopping_locked(lv_lifecycle_service *st,
                                                  const lv_cell_id *root)
{
    lv_cell_id *kids = NULL;
    uint32_t kn = 0u;
    uint32_t i;
    uint32_t stopping = 0u;
    lv_err err = lc_children_collect_locked(st, root, &kids, &kn);
    if (err != LV_OK) {
        return 0u;
    }
    for (i = 0u; i < kn; ++i) {
        lv_cell_info ci;
        lv_cell_id owner;
        memset(&ci, 0, sizeof(ci));
        if (lvmps_cell_core_get(st->cells, &kids[i], &ci) != LV_OK) {
            continue;
        }
        lc_owner_resolve_locked(st, &kids[i], &ci, &owner, NULL);
        if (lc_id_eq(&owner, root) && ci.state == (uint32_t)LV_CELL_DRAINING) {
            stopping += 1u;
        }
    }
    free(kids);
    return stopping;
}

lv_err lc_op_request_stop(void *ctx, const lv_stop_request *request,
                          lv_stop_report *out, lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lc_stop_slot *ss = NULL;
    lv_cell_id *owned = NULL;
    uint32_t owned_n = 0u;
    lv_lifecycle_event *evs = NULL;
    uint32_t ev_n = 0u;
    uint32_t children_stopping = 0u;
    uint32_t cancel_requested = 0u;
    uint32_t completion_withdrawn = 0u;
    lv_mono_time now;
    lv_lifecycle_pending p;
    lv_cell_info after;
    uint32_t state_after;
    uint32_t i;
    lv_err err;
    int propagate;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        (request->flags & (uint32_t)LV_STOP_FLAG_RESERVED_MASK) != 0u ||
        request->reserved != 0u || !lvmps_cell_id_valid(request->cell) ||
        !lvmps_op_id_valid(request->op) ||
        !lvmps_cell_id_valid(request->actor) ||
        !lc_reason_valid(request->reason) ||
        !lc_evidence_valid(&request->evidence) ||
        (out != NULL &&
         out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    if (lc_now(&now) != LV_OK) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    propagate = (request->flags &
                 (uint32_t)LV_STOP_FLAG_PROPAGATE_CHILDREN) != 0u;

    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &request->cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (ci.state == (uint32_t)LV_CELL_DESTROYED) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_phase_error(st, diag, LV_E_DESTROYED, __LINE__);
    }
    if (ci.state == (uint32_t)LV_CELL_FAILED ||
        ci.state == (uint32_t)LV_CELL_CREATED ||
        ci.state == (uint32_t)LV_CELL_LOADING) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_phase_error(st, diag, LV_E_NOT_READY, __LINE__);
    }
    if (propagate) {
        err = lc_collect_owned_locked(st, &request->cell, &owned, &owned_n);
        if (err != LV_OK) {
            pthread_mutex_unlock(&st->lock);
            st->capacity_rejects += 1u;
            return lc_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                LVMPS_DETAIL_LIFECYCLE_CAPACITY, __LINE__);
        }
        evs = (lv_lifecycle_event *)calloc(
            (size_t)owned_n * 2u + 2u, sizeof(*evs));
        if (evs == NULL) {
            free(owned);
            pthread_mutex_unlock(&st->lock);
            st->capacity_rejects += 1u;
            return lc_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                LVMPS_DETAIL_LIFECYCLE_CAPACITY, __LINE__);
        }
    } else {
        evs = (lv_lifecycle_event *)calloc(2u, sizeof(*evs));
        if (evs == NULL) {
            pthread_mutex_unlock(&st->lock);
            st->capacity_rejects += 1u;
            return lc_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                LVMPS_DETAIL_LIFECYCLE_CAPACITY, __LINE__);
        }
    }

    err = lc_stop_get_or_add_locked(st, &request->cell, &ss);
    if (err != LV_OK || ss == NULL) {
        free(owned);
        free(evs);
        pthread_mutex_unlock(&st->lock);
        if (err == LV_E_POOL_FULL) {
            st->capacity_rejects += 1u;
            return lc_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                LVMPS_DETAIL_LIFECYCLE_CAPACITY, __LINE__);
        }
        return lc_ctl_arg_error(diag, __LINE__);
    }

    if (ci.state == (uint32_t)LV_CELL_READY ||
        ci.state == (uint32_t)LV_CELL_RUNNING) {
        err = lvmps_cell_core_transition(st->cells, &request->cell,
                                         (uint32_t)LV_CELL_DRAINING);
        if (err != LV_OK) {
            free(owned);
            free(evs);
            pthread_mutex_unlock(&st->lock);
            return lc_ctl_phase_error(st, diag, LV_E_NOT_READY, __LINE__);
        }
        lc_fill_event_locked(st, &evs[ev_n++], &request->cell,
                             (uint32_t)LV_LIFECYCLE_EVENT_STOP_REQUESTED,
                             (uint32_t)LV_LIFECYCLE_EVENT_FLAG_NONE,
                             request->reason, request->op,
                             &request->evidence, ci.in_flight, 0u, 0u);
        lc_fill_event_locked(st, &evs[ev_n++], &request->cell,
                             (uint32_t)LV_LIFECYCLE_EVENT_ADMISSION_CLOSED,
                             (uint32_t)LV_LIFECYCLE_EVENT_FLAG_NONE,
                             request->reason, request->op,
                             &request->evidence, ci.in_flight, 0u, 0u);
    } else {
        lc_fill_event_locked(st, &evs[ev_n++], &request->cell,
                             (uint32_t)LV_LIFECYCLE_EVENT_STOP_REQUESTED,
                             (uint32_t)LV_LIFECYCLE_EVENT_FLAG_NONE,
                             request->reason, request->op,
                             &request->evidence, ci.in_flight, 0u, 0u);
    }
    if ((request->flags & (uint32_t)LV_STOP_FLAG_CANCEL) != 0u) {
        ss->cancel_requested = 1u;
    }
    if ((request->flags &
         (uint32_t)LV_STOP_FLAG_WITHDRAW_COMPLETION) != 0u) {
        ss->completion_withdrawn = 1u;
    }
    ss->last_op = request->op;
    ss->last_reason = request->reason;
    ss->requested_at = now;
    cancel_requested = ss->cancel_requested;
    completion_withdrawn = ss->completion_withdrawn;
    st->stop_requests += 1u;

    if (propagate) {
        for (i = 0u; i < owned_n; ++i) {
            lv_cell_id kid = owned[i];
            lv_cell_info kci;
            lc_stop_slot *kss = NULL;
            uint32_t pflags =
                (uint32_t)(LV_LIFECYCLE_EVENT_FLAG_PARENT_STOP |
                           LV_LIFECYCLE_EVENT_FLAG_CHILD);
            memset(&kci, 0, sizeof(kci));
            if (lvmps_cell_core_get(st->cells, &kid, &kci) != LV_OK) {
                continue;
            }
            if (kci.state == (uint32_t)LV_CELL_READY ||
                kci.state == (uint32_t)LV_CELL_RUNNING) {
                if (lvmps_cell_core_transition(st->cells, &kid,
                                               (uint32_t)LV_CELL_DRAINING) !=
                    LV_OK) {
                    continue;
                }
                lc_fill_event_locked(st, &evs[ev_n++], &kid,
                                     (uint32_t)LV_LIFECYCLE_EVENT_STOP_REQUESTED,
                                     pflags, request->reason, request->op,
                                     &request->evidence, kci.in_flight, 0u, 0u);
                lc_fill_event_locked(st, &evs[ev_n++], &kid,
                                     (uint32_t)LV_LIFECYCLE_EVENT_ADMISSION_CLOSED,
                                     pflags, request->reason, request->op,
                                     &request->evidence, kci.in_flight, 0u, 0u);
            } else if (kci.state == (uint32_t)LV_CELL_DRAINING ||
                       kci.state == (uint32_t)LV_CELL_DRAINED) {
                lc_fill_event_locked(st, &evs[ev_n++], &kid,
                                     (uint32_t)LV_LIFECYCLE_EVENT_STOP_REQUESTED,
                                     pflags, request->reason, request->op,
                                     &request->evidence, kci.in_flight, 0u, 0u);
            } else {
                continue;
            }
            if (lc_stop_get_or_add_locked(st, &kid, &kss) == LV_OK &&
                kss != NULL) {
                if ((request->flags & (uint32_t)LV_STOP_FLAG_CANCEL) != 0u) {
                    kss->cancel_requested = 1u;
                }
                if ((request->flags &
                     (uint32_t)LV_STOP_FLAG_WITHDRAW_COMPLETION) != 0u) {
                    kss->completion_withdrawn = 1u;
                }
                kss->last_op = request->op;
                kss->last_reason = request->reason;
                kss->requested_at = now;
            }
        }
        children_stopping =
            lc_owned_children_stopping_locked(st, &request->cell);
    }
    state_after = ci.state;
    if (ci.state == (uint32_t)LV_CELL_READY ||
        ci.state == (uint32_t)LV_CELL_RUNNING) {
        state_after = (uint32_t)LV_CELL_DRAINING;
    }
    pthread_mutex_unlock(&st->lock);

    memset(&after, 0, sizeof(after));
    (void)lvmps_cell_core_get(st->cells, &request->cell, &after);
    memset(&p, 0, sizeof(p));
    (void)lc_probe_best_effort(st, &request->cell, &p);
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->cell = request->cell;
        out->state = state_after;
        out->admission_closed = 1u;
        out->cancel_requested = cancel_requested;
        out->completion_withdrawn = completion_withdrawn;
        out->work_stopped = 0u;
        out->in_flight =
            p.in_flight > after.in_flight ? p.in_flight : after.in_flight;
        out->pending_writes = p.pending_writes;
        out->background = p.background;
        out->children_stopping = children_stopping;
        out->op = request->op;
        out->requested_at = now;
    }
    lc_dispatch_events(st, evs, ev_n);
    free(evs);
    free(owned);
    lc_diag_ok(diag);
    return LV_OK;
}

/* ---------------------------------------------------------------- drain */

static uint32_t lc_drain_reasons(uint64_t in_flight, uint64_t pending_writes,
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

static lv_err lc_drain_sample_locked(lv_lifecycle_service *st,
                                     const lv_cell_id *cell,
                                     const lv_lifecycle_pending *p,
                                     lv_cell_info *out_ci,
                                     uint64_t *out_in_flight,
                                     uint64_t *out_children,
                                     uint64_t *out_end_items,
                                     lv_diag *diag, uint32_t line)
{
    uint32_t active = 0u;
    uint64_t internal_end;
    lv_err err;

    err = lc_cell_lookup_locked(st, cell, out_ci, diag, line);
    if (err != LV_OK) {
        return err;
    }
    err = lc_children_active_locked(st, cell, &active, NULL);
    if (err != LV_OK) {
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, line);
    }
    internal_end = lc_pending_end_items_locked(st, cell);
    *out_in_flight =
        p->in_flight > out_ci->in_flight ? p->in_flight : out_ci->in_flight;
    *out_children = active;
    *out_end_items = p->pending_end_items > internal_end
                         ? p->pending_end_items
                         : internal_end;
    return LV_OK;
}

lv_err lc_op_drain(void *ctx, const lv_drain_request *request,
                   lv_drain_state *out, lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lv_lifecycle_pending p;
    lv_lifecycle_event ev;
    lv_mono_time now;
    uint64_t in_flight = 0u;
    uint64_t children = 0u;
    uint64_t end_items = 0u;
    uint32_t state_before;
    uint32_t state_after;
    uint32_t reasons;
    uint32_t ready;
    lv_err err;
    int emitted = 0;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || !lvmps_cell_id_valid(request->cell) ||
        !lvmps_op_id_valid(request->op) ||
        !lvmps_cell_id_valid(request->actor) ||
        !lc_evidence_valid(&request->evidence) ||
        (out != NULL &&
         out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    if (lc_now(&now) != LV_OK) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &request->cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (ci.state != (uint32_t)LV_CELL_DRAINING &&
        ci.state != (uint32_t)LV_CELL_DRAINED) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_phase_error(st, diag, LV_E_NOT_READY, __LINE__);
    }
    state_before = ci.state;
    pthread_mutex_unlock(&st->lock);

    memset(&p, 0, sizeof(p));
    err = lc_probe_call(st, &request->cell, &p, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    err = lc_drain_sample_locked(st, &request->cell, &p, &ci, &in_flight,
                                 &children, &end_items, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (ci.state != (uint32_t)LV_CELL_DRAINING &&
        ci.state != (uint32_t)LV_CELL_DRAINED) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_phase_error(st, diag, LV_E_NOT_READY, __LINE__);
    }
    state_after = ci.state;
    if (ci.state == (uint32_t)LV_CELL_DRAINING && state_before ==
            (uint32_t)LV_CELL_DRAINING) {
        /* DRAINED is decided only by the three in-flight responsibility
         * classes (in-flight, delayed writes, background work). Children,
         * pending END items and external refs are reported as reasons and
         * block ready_to_destroy/destroy, not the DRAINED transition itself
         * (the END flow may declare items before draining; end_finish requires
         * DRAINED). */
        uint32_t block_reasons =
            lc_drain_reasons(in_flight, p.pending_writes, p.background, 0u,
                             0u, 0u);
        if (block_reasons == 0u) {
            err = lvmps_cell_core_transition(st->cells, &request->cell,
                                             (uint32_t)LV_CELL_DRAINED);
            if (err != LV_OK) {
                pthread_mutex_unlock(&st->lock);
                return lc_ctl_phase_error(st, diag, LV_E_NOT_READY,
                                          __LINE__);
            }
            state_after = (uint32_t)LV_CELL_DRAINED;
            st->drains_completed += 1u;
            lc_fill_event_locked(
                st, &ev, &request->cell,
                (uint32_t)LV_LIFECYCLE_EVENT_DRAINED,
                (uint32_t)LV_LIFECYCLE_EVENT_FLAG_NONE, LV_REASON_NONE,
                request->op, &request->evidence, 0u, 0u, 0u);
            emitted = 1;
        }
    }
    reasons = lc_drain_reasons(in_flight, p.pending_writes, p.background,
                               children, end_items, p.refs);
    ready = (state_after == (uint32_t)LV_CELL_DRAINED && reasons == 0u)
                ? 1u
                : 0u;
    if (state_after == (uint32_t)LV_CELL_DRAINING) {
        st->drain_incomplete += 1u;
    }
    pthread_mutex_unlock(&st->lock);

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->cell = request->cell;
        out->state = state_after;
        out->reasons = reasons;
        out->in_flight = in_flight;
        out->pending_writes = p.pending_writes;
        out->background = p.background;
        out->active_children = children;
        out->pending_end_items = end_items;
        out->refs = p.refs;
        out->ready_to_destroy = ready;
        out->sampled_at = now;
        if (p.evidence.kind != (uint32_t)LV_EVIDENCE_NONE) {
            out->evidence = p.evidence;
        } else {
            out->evidence = request->evidence;
        }
    }
    if (emitted != 0) {
        lc_dispatch_events(st, &ev, 1u);
    }
    lc_diag_ok(diag);
    return LV_OK;
}

/* ---------------------------------------------------------------- fail */

lv_err lc_op_fail(void *ctx, const lv_fail_request *request,
                  lv_lifecycle_info *out, lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lv_lifecycle_event ev;
    lv_mono_time now;
    int fault_unrecorded = 0;
    lv_err err;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        !lvmps_cell_id_valid(request->cell) ||
        !lvmps_op_id_valid(request->op) ||
        !lvmps_cell_id_valid(request->actor) ||
        !lc_reason_valid(request->reason) ||
        !lc_evidence_valid(&request->evidence) ||
        !lc_out_ok(out, (uint32_t)sizeof(*out))) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    if (lc_now(&now) != LV_OK) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &request->cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (ci.state == (uint32_t)LV_CELL_DESTROYED) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_phase_error(st, diag, LV_E_DESTROYED, __LINE__);
    }
    if (ci.state == (uint32_t)LV_CELL_FAILED) {
        pthread_mutex_unlock(&st->lock);
        if (out != NULL) {
            return lc_op_get_info(ctx, request->cell, out, diag);
        }
        lc_diag_ok(diag);
        return LV_OK;
    }
    err = lvmps_cell_core_transition(st->cells, &request->cell,
                                     (uint32_t)LV_CELL_FAILED);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_phase_error(st, diag, LV_E_NOT_READY, __LINE__);
    }
    st->fails += 1u;
    lc_fill_event_locked(st, &ev, &request->cell,
                         (uint32_t)LV_LIFECYCLE_EVENT_FAILED,
                         (uint32_t)LV_LIFECYCLE_EVENT_FLAG_NONE,
                         request->reason, request->op, &request->evidence,
                         ci.in_flight, 0u, 0u);
    if (st->faults != NULL) {
        lv_fault_record fr;
        lv_diag fdiag;
        memset(&fr, 0, sizeof(fr));
        memset(&fdiag, 0, sizeof(fdiag));
        fr.subject = request->cell;
        fr.op = request->op;
        fr.mode = ci.mode;
        fr.phase = (uint32_t)LV_FAULT_PHASE_EFFECTIVE;
        fr.reason = (uint32_t)request->reason;
        fr.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_TERMINATE;
        fr.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_TERMINATE;
        fr.flags = 0u;
        fr.evidence = request->evidence;
        if (lvmps_fault_emit(st->faults, &fr, &fdiag) != LV_OK) {
            fault_unrecorded = 1;
        }
    }
    pthread_mutex_unlock(&st->lock);
    lc_dispatch_events(st, &ev, 1u);
    if (out != NULL) {
        err = lc_op_get_info(ctx, request->cell, out, diag);
        if (err != LV_OK) {
            return err;
        }
    } else {
        lc_diag_ok(diag);
    }
    if (fault_unrecorded != 0 && diag != NULL) {
        diag->flags |= LV_DIAG_FLAG_FAULT_UNRECORDED;
    }
    return LV_OK;
}

/* -------------------------------------------------------------- destroy */

lv_err lc_op_destroy(void *ctx, const lv_destroy_request *request,
                     lv_lifecycle_info *out, lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lv_lifecycle_pending p;
    lv_lifecycle_event ev;
    lv_mono_time now;
    uint32_t state_before;
    uint32_t active = 0u;
    uint64_t internal_end;
    uint64_t end_pending;
    lv_err err;
    int from_failed;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || !lvmps_cell_id_valid(request->cell) ||
        !lvmps_op_id_valid(request->op) ||
        !lvmps_cell_id_valid(request->actor) ||
        !lc_evidence_valid(&request->evidence) ||
        !lc_out_ok(out, (uint32_t)sizeof(*out))) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    if (lc_now(&now) != LV_OK) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &request->cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (ci.state == (uint32_t)LV_CELL_DESTROYED) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_phase_error(st, diag, LV_E_DESTROYED, __LINE__);
    }
    if (ci.state != (uint32_t)LV_CELL_DRAINED &&
        ci.state != (uint32_t)LV_CELL_FAILED) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_phase_error(st, diag, LV_E_NOT_READY, __LINE__);
    }
    state_before = ci.state;
    pthread_mutex_unlock(&st->lock);

    memset(&p, 0, sizeof(p));
    err = lc_probe_call(st, &request->cell, &p, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &request->cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (ci.state == (uint32_t)LV_CELL_DESTROYED) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_phase_error(st, diag, LV_E_DESTROYED, __LINE__);
    }
    if (ci.state != (uint32_t)LV_CELL_DRAINED &&
        ci.state != (uint32_t)LV_CELL_FAILED) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_phase_error(st, diag, LV_E_NOT_READY, __LINE__);
    }
    from_failed = ci.state == (uint32_t)LV_CELL_FAILED;
    if (from_failed && !lc_evidence_present(&request->evidence)) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_DRAIN, __LINE__);
    }
    internal_end = lc_pending_end_items_locked(st, &request->cell);
    end_pending = p.pending_end_items > internal_end ? p.pending_end_items
                                                      : internal_end;
    if (end_pending > 0u) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_END, __LINE__);
    }
    if (p.pending_writes > 0u || p.background > 0u || p.refs > 0u ||
        p.in_flight > 0u || ci.in_flight > 0u) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_DRAIN, __LINE__);
    }
    err = lc_children_active_locked(st, &request->cell, &active, NULL);
    if (err != LV_OK || active > 0u) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_DRAIN, __LINE__);
    }
    err = lvmps_cell_core_transition(st->cells, &request->cell,
                                     (uint32_t)LV_CELL_DESTROYED);
    if (err != LV_OK) {
        lv_err mapped = err == LV_E_DRAINING ? LV_E_DRAINING : LV_E_NOT_READY;
        const char *detail = err == LV_E_DRAINING
                                 ? LVMPS_DETAIL_LIFECYCLE_DRAIN
                                 : LVMPS_DETAIL_LIFECYCLE_PHASE;
        pthread_mutex_unlock(&st->lock);
        if (mapped == LV_E_DRAINING) {
            return lc_diag_fail(diag, mapped, LV_REASON_NOT_READY, detail,
                                __LINE__);
        }
        return lc_ctl_phase_error(st, diag, mapped, __LINE__);
    }
    (void)from_failed;
    (void)state_before;
    st->destroys += 1u;
    lc_fill_event_locked(st, &ev, &request->cell,
                         (uint32_t)LV_LIFECYCLE_EVENT_DESTROYED,
                         (uint32_t)LV_LIFECYCLE_EVENT_FLAG_TERMINAL,
                         LV_REASON_NONE, request->op, &request->evidence, 0u,
                         p.pending_writes, p.background);
    pthread_mutex_unlock(&st->lock);
    lc_dispatch_events(st, &ev, 1u);
    if (out != NULL) {
        return lc_op_get_info(ctx, request->cell, out, diag);
    }
    lc_diag_ok(diag);
    return LV_OK;
}

/* -------------------------------------------------------------- transfer */

lv_err lc_op_transfer(void *ctx, const lv_transfer_request *request,
                      lv_owner_record *out, lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lv_cell_info rci;
    lv_cell_id owner;
    lc_owner_slot *rec = NULL;
    lc_owner_slot *oslot = NULL;
    lv_lifecycle_pending p;
    lv_lifecycle_event evs[2];
    lv_mono_time now;
    uint32_t active = 0u;
    uint64_t internal_end;
    uint64_t end_pending;
    uint32_t required = 0u;
    uint32_t have_flags;
    uint64_t owner_gen = 0u;
    lv_cell_id previous_owner;
    lv_err err;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        (request->flags & (uint32_t)LV_TRANSFER_RESERVED_MASK) != 0u ||
        request->reserved != 0u || !lvmps_cell_id_valid(request->cell) ||
        !lvmps_cell_id_valid(request->from_owner) ||
        !lvmps_cell_id_valid(request->to_owner) ||
        !lvmps_op_id_valid(request->op) ||
        !lvmps_cell_id_valid(request->actor) ||
        !lc_reason_valid(request->reason) ||
        !lc_evidence_valid(&request->evidence) ||
        !lc_evidence_valid(&request->from_confirm_evidence) ||
        !lc_evidence_valid(&request->to_confirm_evidence) ||
        !lc_out_ok(out, (uint32_t)sizeof(*out))) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    if (lc_now(&now) != LV_OK) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &request->cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (ci.state == (uint32_t)LV_CELL_DESTROYED) {
        pthread_mutex_unlock(&st->lock);
        st->transfer_rejects += 1u;
        return lc_ctl_phase_error(st, diag, LV_E_DESTROYED, __LINE__);
    }
    if (ci.state == (uint32_t)LV_CELL_CREATED ||
        ci.state == (uint32_t)LV_CELL_LOADING) {
        pthread_mutex_unlock(&st->lock);
        st->transfer_rejects += 1u;
        return lc_ctl_phase_error(st, diag, LV_E_NOT_READY, __LINE__);
    }
    lc_owner_resolve_locked(st, &request->cell, &ci, &owner, &rec);
    if (!lc_id_eq(&owner, &request->from_owner)) {
        pthread_mutex_unlock(&st->lock);
        st->transfer_rejects += 1u;
        st->owner_rejects += 1u;
        return lc_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_LIFECYCLE_OWNER, __LINE__);
    }
    /* Receiver: a different live Cell (READY/RUNNING). */
    memset(&rci, 0, sizeof(rci));
    err = lvmps_cell_core_get(st->cells, &request->to_owner, &rci);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        st->transfer_rejects += 1u;
        return lc_diag_fail(diag, LV_E_STALE_HANDLE,
                            LV_REASON_HANDLE_STALE,
                            LVMPS_DETAIL_LIFECYCLE_TRANSFER, __LINE__);
    }
    if (lc_id_eq(&request->to_owner, &request->from_owner) ||
        lc_id_eq(&request->to_owner, &request->cell) ||
        (rci.state != (uint32_t)LV_CELL_READY &&
         rci.state != (uint32_t)LV_CELL_RUNNING)) {
        pthread_mutex_unlock(&st->lock);
        st->transfer_rejects += 1u;
        return lc_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_LIFECYCLE_TRANSFER, __LINE__);
    }
    if (!lvmps_op_id_valid(request->from_confirm_op) ||
        !lvmps_op_id_valid(request->to_confirm_op) ||
        !lc_evidence_present(&request->from_confirm_evidence) ||
        !lc_evidence_present(&request->to_confirm_evidence)) {
        pthread_mutex_unlock(&st->lock);
        st->transfer_rejects += 1u;
        return lc_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_TRANSFER, __LINE__);
    }
    err = lc_children_active_locked(st, &request->cell, &active, NULL);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_arg_error(diag, __LINE__);
    }
    internal_end = lc_pending_end_items_locked(st, &request->cell);
    pthread_mutex_unlock(&st->lock);

    memset(&p, 0, sizeof(p));
    if (st->probe != NULL) {
        /* If a probe is configured it is authoritative for delayed writes /
         * background work; a probe failure fails closed instead of assuming
         * no pending obligations (responsibility is never dropped). */
        lv_err perr = lc_probe_call(st, &request->cell, &p, diag, __LINE__);
        if (perr != LV_OK) {
            return perr;
        }
    }
    end_pending = p.pending_end_items > internal_end ? p.pending_end_items
                                                      : internal_end;
    if (ci.in_flight > 0u || p.in_flight > 0u || p.pending_writes > 0u ||
        p.background > 0u || p.refs > 0u) {
        required |= (uint32_t)LV_TRANSFER_PENDING_OBLIGATIONS;
    }
    if (active > 0u) {
        required |= (uint32_t)LV_TRANSFER_CHILDREN;
    }
    if (end_pending > 0u) {
        required |= (uint32_t)LV_TRANSFER_END_ITEMS;
    }
    have_flags = request->flags;
    if ((required & ~have_flags) != 0u ||
        ((have_flags & (uint32_t)(LV_TRANSFER_PENDING_OBLIGATIONS |
                                  LV_TRANSFER_CHILDREN |
                                  LV_TRANSFER_EFFECTS |
                                  LV_TRANSFER_END_ITEMS)) != 0u &&
         !lc_evidence_present(&request->evidence))) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            st->transfer_rejects += 1u;
            pthread_mutex_unlock(&st->lock);
        }
        return lc_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_TRANSFER, __LINE__);
    }

    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_ctl_arg_error(diag, __LINE__);
    }
    /* Revalidate under the lock: the owner/state/receiver may have changed
     * while the probe ran. */
    err = lc_cell_lookup_locked(st, &request->cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (ci.state == (uint32_t)LV_CELL_DESTROYED ||
        ci.state == (uint32_t)LV_CELL_CREATED ||
        ci.state == (uint32_t)LV_CELL_LOADING) {
        pthread_mutex_unlock(&st->lock);
        st->transfer_rejects += 1u;
        return lc_ctl_phase_error(st, diag,
                                  ci.state == (uint32_t)LV_CELL_DESTROYED
                                      ? LV_E_DESTROYED
                                      : LV_E_NOT_READY,
                                  __LINE__);
    }
    lc_owner_resolve_locked(st, &request->cell, &ci, &owner, &rec);
    if (!lc_id_eq(&owner, &request->from_owner)) {
        pthread_mutex_unlock(&st->lock);
        st->transfer_rejects += 1u;
        st->owner_rejects += 1u;
        return lc_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_LIFECYCLE_OWNER, __LINE__);
    }
    memset(&rci, 0, sizeof(rci));
    if (lvmps_cell_core_get(st->cells, &request->to_owner, &rci) != LV_OK ||
        (rci.state != (uint32_t)LV_CELL_READY &&
         rci.state != (uint32_t)LV_CELL_RUNNING)) {
        pthread_mutex_unlock(&st->lock);
        st->transfer_rejects += 1u;
        return lc_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_LIFECYCLE_TRANSFER, __LINE__);
    }
    err = lc_children_active_locked(st, &request->cell, &active, NULL);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return lc_ctl_arg_error(diag, __LINE__);
    }
    internal_end = lc_pending_end_items_locked(st, &request->cell);
    end_pending = p.pending_end_items > internal_end ? p.pending_end_items
                                                      : internal_end;
    if ((active > 0u &&
         (have_flags & (uint32_t)LV_TRANSFER_CHILDREN) == 0u) ||
        (end_pending > 0u &&
         (have_flags & (uint32_t)LV_TRANSFER_END_ITEMS) == 0u)) {
        pthread_mutex_unlock(&st->lock);
        st->transfer_rejects += 1u;
        return lc_diag_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_TRANSFER, __LINE__);
    }
    if (rec == NULL) {
        oslot = lc_owner_alloc_locked(st);
        if (oslot == NULL) {
            pthread_mutex_unlock(&st->lock);
            st->capacity_rejects += 1u;
            st->transfer_rejects += 1u;
            return lc_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                LVMPS_DETAIL_LIFECYCLE_CAPACITY, __LINE__);
        }
        memset(oslot, 0, sizeof(*oslot));
        oslot->used = 1u;
        oslot->cell = request->cell;
        oslot->previous_owner = request->from_owner;
        oslot->owner_gen = 1u;
        oslot->owner = request->to_owner;
        oslot->last_op = request->op;
        oslot->since = now;
        previous_owner = request->from_owner;
        owner_gen = 1u;
    } else {
        oslot = rec;
        previous_owner = oslot->owner;
        oslot->previous_owner = previous_owner;
        oslot->owner = request->to_owner;
        oslot->owner_gen += 1u;
        oslot->last_op = request->op;
        oslot->since = now;
        owner_gen = oslot->owner_gen;
    }
    st->transfers_done += 1u;
    lc_fill_event_locked(st, &evs[0], &request->cell,
                         (uint32_t)LV_LIFECYCLE_EVENT_OWNER_TRANSFERRED,
                         (uint32_t)LV_LIFECYCLE_EVENT_FLAG_SAME_GENERATION,
                         request->reason, request->op, &request->evidence,
                         ci.in_flight, 0u, 0u);
    evs[0].old_owner = request->from_owner;
    evs[0].new_owner = request->to_owner;
    lc_fill_event_locked(st, &evs[1], &request->cell,
                         (uint32_t)LV_LIFECYCLE_EVENT_REAUTH_REQUIRED,
                         (uint32_t)LV_LIFECYCLE_EVENT_FLAG_SAME_GENERATION,
                         request->reason, request->op, &request->evidence,
                         ci.in_flight, 0u, 0u);
    evs[1].old_owner = request->from_owner;
    evs[1].new_owner = request->to_owner;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->cell = request->cell;
        out->lifecycle_owner = request->to_owner;
        out->previous_owner = previous_owner;
        out->owner_gen = owner_gen;
        out->control_gen = ci.control_gen;
        out->last_op = request->op;
        out->since = now;
    }
    pthread_mutex_unlock(&st->lock);
    lc_dispatch_events(st, evs, 2u);
    lc_diag_ok(diag);
    return LV_OK;
}

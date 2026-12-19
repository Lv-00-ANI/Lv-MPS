/* lv-MPS v1.11 lifecycle service: two-phase END (M3.C).
 *
 * END is DECLARED -> FINALIZING -> TERMINAL / FAILED. For every holding
 * relation the caller chooses exactly one action (release, transfer to a
 * confirmed receiver, or return to a pool). end_begin validates and freezes
 * the list, closes new admission (if not already closed) and records intent;
 * it executes no resource action. end_finish requires the Cell DRAINED, accepts
 * per-item terminal evidence and publishes TERMINAL only when every item has
 * terminal evidence. REFUSED/RESIDUAL/PENDING items keep responsibility
 * (FAILED/FINALIZING); END TERMINAL is not memory release and destroy remains a
 * separate call. Repeated identical terminal results are idempotent; a
 * different op/result is a conflict.
 *
 * ASCII-only by contract.
 */
#include "internal/lifecycle/lifecycle_state.h"

#include <lvmps/kernel/fixed_point.h>

#include <stdint.h>

static lv_err lc_end_arg_error(lv_diag *diag, uint32_t line)
{
    return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_LIFECYCLE_ARGS, line);
}

static lv_err lc_end_conflict(lv_lifecycle_service *st, lv_diag *diag,
                              lv_err err, lv_reason reason, uint32_t line)
{
    if (st != NULL) {
        __atomic_fetch_add(&st->end_conflicts, 1u, __ATOMIC_RELAXED);
    }
    return lc_diag_fail(diag, err, reason, LVMPS_DETAIL_LIFECYCLE_END, line);
}

static int lc_end_out_ok(const void *out, uint32_t size)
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

static int lc_id_eq2(const lv_cell_id *a, const lv_cell_id *b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}

static int lc_ev_equal(const lv_evidence *a, const lv_evidence *b)
{
    if (a->kind != b->kind || a->version != b->version || a->len != b->len ||
        a->digest != b->digest) {
        return 0;
    }
    if (a->len > 0u) {
        if (a->data == NULL || b->data == NULL) {
            return 0;
        }
        if (memcmp(a->data, b->data, a->len) != 0) {
            return 0;
        }
    }
    return 1;
}

static int lc_item_terminal(uint32_t state)
{
    return state == (uint32_t)LV_END_ITEM_RELEASED ||
           state == (uint32_t)LV_END_ITEM_TRANSFERRED ||
           state == (uint32_t)LV_END_ITEM_POOLED;
}

static int lc_item_residual(uint32_t state)
{
    return state == (uint32_t)LV_END_ITEM_REFUSED ||
           state == (uint32_t)LV_END_ITEM_RESIDUAL;
}

static int lc_result_state_valid(uint32_t state)
{
    return state == (uint32_t)LV_END_ITEM_PENDING ||
           state == (uint32_t)LV_END_ITEM_RELEASED ||
           state == (uint32_t)LV_END_ITEM_TRANSFERRED ||
           state == (uint32_t)LV_END_ITEM_POOLED ||
           state == (uint32_t)LV_END_ITEM_REFUSED ||
           state == (uint32_t)LV_END_ITEM_RESIDUAL;
}

static int lc_action_valid(uint32_t action)
{
    return action == (uint32_t)LV_END_ACTION_RELEASE ||
           action == (uint32_t)LV_END_ACTION_TRANSFER ||
           action == (uint32_t)LV_END_ACTION_POOL;
}

static void lc_end_recount(lc_end_slot *end)
{
    uint32_t i;
    end->terminal_items = 0u;
    end->pending_items = 0u;
    end->refused_items = 0u;
    end->residual_items = 0u;
    for (i = 0u; i < end->item_count; ++i) {
        uint32_t s = end->items[i].state;
        if (lc_item_terminal(s)) {
            end->terminal_items += 1u;
        } else if (lc_item_residual(s)) {
            if (s == (uint32_t)LV_END_ITEM_REFUSED) {
                end->refused_items += 1u;
            } else {
                end->residual_items += 1u;
            }
        } else {
            end->pending_items += 1u;
        }
    }
}

static uint32_t lc_end_next_state(const lc_end_slot *end)
{
    if (end->refused_items > 0u || end->residual_items > 0u) {
        return (uint32_t)LV_END_STATE_FAILED;
    }
    if (end->pending_items == 0u) {
        return (uint32_t)LV_END_STATE_TERMINAL;
    }
    if (end->terminal_items > 0u) {
        return (uint32_t)LV_END_STATE_FINALIZING;
    }
    return (uint32_t)LV_END_STATE_DECLARED;
}

static void lc_end_fill_record(const lc_end_slot *end, lv_end_record *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->end_id = end->end_id;
    out->cell = end->cell;
    out->state = end->state;
    out->item_count = end->item_count;
    out->terminal_items = end->terminal_items;
    out->pending_items = end->pending_items;
    out->refused_items = end->refused_items;
    out->residual_items = end->residual_items;
    out->cleanup_ref = end->cleanup_ref;
    out->op = end->op;
    out->actor = end->actor;
    out->evidence = end->evidence;
    out->declared_at = end->declared_at;
    out->updated_at = end->updated_at;
    out->terminal_at = end->terminal_at;
    out->items = end->items;
}

/* Validate one declaration. Called with the lock held (receiver lookup). */
static lv_err lc_end_check_decl_locked(lv_lifecycle_service *st,
                                       const lv_cell_id *cell,
                                       const lv_end_item_decl *d,
                                       lv_diag *diag, uint32_t line)
{
    int has_receiver;
    int has_pool;
    if (d == NULL || d->struct_size != (uint32_t)sizeof(*d) ||
        (d->flags & (uint32_t)LV_END_ITEM_FLAG_RESERVED_MASK) != 0u ||
        d->item_id == 0u || d->reserved != 0u || d->reserved2 != 0u ||
        d->reserved3 != 0u || !lc_action_valid(d->action) ||
        !lvmps_op_id_valid(d->op) ||
        !lc_evidence_valid(&d->receiver_evidence)) {
        return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH, line);
    }
    has_receiver = lvmps_cell_id_valid(d->receiver) ||
                   lvmps_op_id_valid(d->receiver_confirm_op) ||
                   lc_evidence_present(&d->receiver_evidence);
    has_pool = (d->pool_key != NULL && d->pool_key[0] != '\0') ||
               d->pool_gen != 0u;
    switch (d->action) {
    case LV_END_ACTION_RELEASE:
        if (has_receiver || has_pool) {
            return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH, line);
        }
        return LV_OK;
    case LV_END_ACTION_TRANSFER: {
        lv_cell_info rci;
        if (has_pool || !lvmps_cell_id_valid(d->receiver) ||
            !lvmps_op_id_valid(d->receiver_confirm_op) ||
            !lc_evidence_present(&d->receiver_evidence) ||
            lc_id_eq2(&d->receiver, cell)) {
            return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH, line);
        }
        memset(&rci, 0, sizeof(rci));
        if (lvmps_cell_core_get(st->cells, &d->receiver, &rci) != LV_OK) {
            return lc_end_conflict(st, diag, LV_E_OUT_OF_SCOPE,
                                   LV_REASON_MISSING_COVERAGE, line);
        }
        if (rci.state != (uint32_t)LV_CELL_READY &&
            rci.state != (uint32_t)LV_CELL_RUNNING) {
            return lc_end_conflict(st, diag, LV_E_OUT_OF_SCOPE,
                                   LV_REASON_OUT_OF_SCOPE, line);
        }
        return LV_OK;
    }
    case LV_END_ACTION_POOL:
        if (has_receiver || d->pool_key == NULL || d->pool_key[0] == '\0' ||
            strlen(d->pool_key) >= LC_POOL_KEY_BUF) {
            return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH, line);
        }
        return LV_OK;
    default:
        return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH, line);
    }
}

/* ---------------------------------------------------------------- end_begin */

lv_err lc_op_end_begin(void *ctx, const lv_end_spec *spec,
                       lv_end_record *out, lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lc_end_slot *end = NULL;
    lv_mono_time now;
    lv_lifecycle_event evs[2];
    uint32_t ev_n = 0u;
    uint32_t slot = 0u;
    uint32_t i;
    uint32_t j;
    int have_slot = 0;
    int transitioned = 0;
    lv_err err;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (spec == NULL || spec->struct_size != (uint32_t)sizeof(*spec) ||
        spec->flags != 0u || spec->reserved != 0u ||
        !lvmps_cell_id_valid(spec->cell) || !lvmps_op_id_valid(spec->op) ||
        !lvmps_cell_id_valid(spec->actor) ||
        !lc_evidence_valid(&spec->evidence) || spec->item_count == 0u ||
        spec->item_count > LVMPS_END_MAX_ITEMS || spec->items == NULL ||
        !lc_end_out_ok(out, (uint32_t)sizeof(*out))) {
        return lc_end_arg_error(diag, __LINE__);
    }
    if (lc_now(&now) != LV_OK) {
        return lc_end_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_end_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &spec->cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (ci.state == (uint32_t)LV_CELL_DESTROYED) {
        pthread_mutex_unlock(&st->lock);
        st->phase_rejects += 1u;
        return lc_diag_fail(diag, LV_E_DESTROYED, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_PHASE, __LINE__);
    }
    if (ci.state == (uint32_t)LV_CELL_FAILED ||
        ci.state == (uint32_t)LV_CELL_CREATED ||
        ci.state == (uint32_t)LV_CELL_LOADING) {
        pthread_mutex_unlock(&st->lock);
        st->phase_rejects += 1u;
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_PHASE, __LINE__);
    }
    /* Validate every item first: no side effect on any conflict. */
    for (i = 0u; i < spec->item_count; ++i) {
        const lv_end_item_decl *d = &spec->items[i];
        err = lc_end_check_decl_locked(st, &spec->cell, d, diag, __LINE__);
        if (err != LV_OK) {
            pthread_mutex_unlock(&st->lock);
            return err;
        }
        for (j = 0u; j < i; ++j) {
            if (spec->items[j].item_id == d->item_id) {
                pthread_mutex_unlock(&st->lock);
                return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH, __LINE__);
            }
            if (memcmp(&spec->items[j].op, &d->op, sizeof(d->op)) == 0) {
                pthread_mutex_unlock(&st->lock);
                return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH, __LINE__);
            }
        }
    }
    for (i = 0u; i < st->max_ends; ++i) {
        if (st->ends[i].used == 0u) {
            slot = i;
            have_slot = 1;
            break;
        }
    }
    if (!have_slot) {
        st->capacity_rejects += 1u;
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                            LVMPS_DETAIL_LIFECYCLE_CAPACITY, __LINE__);
    }
    if (st->next_end_id == UINT64_MAX) {
        st->capacity_rejects += 1u;
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                            LVMPS_DETAIL_LIFECYCLE_CAPACITY, __LINE__);
    }
    if (ci.state == (uint32_t)LV_CELL_READY ||
        ci.state == (uint32_t)LV_CELL_RUNNING) {
        err = lvmps_cell_core_transition(st->cells, &spec->cell,
                                         (uint32_t)LV_CELL_DRAINING);
        if (err != LV_OK) {
            pthread_mutex_unlock(&st->lock);
            st->phase_rejects += 1u;
            return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_DETAIL_LIFECYCLE_PHASE, __LINE__);
        }
        transitioned = 1;
    }
    end = &st->ends[slot];
    memset(end, 0, sizeof(*end));
    end->used = 1u;
    end->end_id = st->next_end_id;
    st->next_end_id += 1u;
    end->cell = spec->cell;
    end->state = (uint32_t)LV_END_STATE_DECLARED;
    end->item_count = spec->item_count;
    end->pending_items = spec->item_count;
    end->cleanup_ref = end->end_id;
    end->op = spec->op;
    end->actor = spec->actor;
    end->evidence = spec->evidence;
    end->declared_at = now;
    end->updated_at = now;
    for (i = 0u; i < spec->item_count; ++i) {
        const lv_end_item_decl *d = &spec->items[i];
        lv_end_item_record *r = &end->items[i];
        r->struct_size = (uint32_t)sizeof(*r);
        r->flags = 0u;
        r->item_id = d->item_id;
        r->action = d->action;
        r->state = (uint32_t)LV_END_ITEM_PENDING;
        r->receiver = d->receiver;
        r->receiver_confirm_op = d->receiver_confirm_op;
        r->op = d->op;
        r->pool_key = NULL;
        r->pool_gen = 0u;
        r->terminal_evidence.kind = (uint32_t)LV_EVIDENCE_NONE;
        end->receiver_evidence[i] = d->receiver_evidence;
        if (d->action == (uint32_t)LV_END_ACTION_POOL) {
            size_t n = strlen(d->pool_key);
            memcpy(end->pool_keys[i], d->pool_key, n);
            end->pool_keys[i][n] = '\0';
            r->pool_key = end->pool_keys[i];
            r->pool_gen = d->pool_gen;
        }
    }
    st->end_declares += 1u;
    lc_fill_event_locked(st, &evs[ev_n++], &spec->cell,
                         (uint32_t)LV_LIFECYCLE_EVENT_END_ISSUED,
                         (uint32_t)LV_LIFECYCLE_EVENT_FLAG_NONE,
                         LV_REASON_NONE, spec->op, &spec->evidence,
                         ci.in_flight, 0u, 0u);
    if (transitioned != 0) {
        lc_fill_event_locked(st, &evs[ev_n++], &spec->cell,
                             (uint32_t)LV_LIFECYCLE_EVENT_ADMISSION_CLOSED,
                             (uint32_t)LV_LIFECYCLE_EVENT_FLAG_NONE,
                             LV_REASON_NONE, spec->op, &spec->evidence,
                             ci.in_flight, 0u, 0u);
    }
    if (out != NULL) {
        lc_end_fill_record(end, out);
    }
    pthread_mutex_unlock(&st->lock);
    lc_dispatch_events(st, evs, ev_n);
    lc_diag_ok(diag);
    return LV_OK;
}

/* --------------------------------------------------------------- end_finish */

lv_err lc_op_end_finish(void *ctx, const lv_end_finish_request *request,
                        lv_end_record *out, lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lc_end_slot *end = NULL;
    lv_lifecycle_event ev;
    lv_mono_time now;
    uint32_t i;
    uint32_t prev_state;
    uint32_t new_state;
    int emitted = 0;
    int changed = 0;
    lv_err err;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->end_id == 0u ||
        !lvmps_op_id_valid(request->op) ||
        !lvmps_cell_id_valid(request->actor) ||
        !lc_evidence_valid(&request->evidence) ||
        (request->result_count > 0u && request->results == NULL) ||
        !lc_end_out_ok(out, (uint32_t)sizeof(*out))) {
        return lc_end_arg_error(diag, __LINE__);
    }
    if (lc_now(&now) != LV_OK) {
        return lc_end_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_end_arg_error(diag, __LINE__);
    }
    end = lc_end_find_locked(st, request->end_id);
    if (end == NULL) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                            LVMPS_DETAIL_LIFECYCLE_UNKNOWN, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &end->cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    /* Validate result entries structurally before any mutation. */
    for (i = 0u; i < request->result_count; ++i) {
        const lv_end_item_result *r = &request->results[i];
        if (r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
            r->item_id == 0u || !lc_result_state_valid(r->state) ||
            !lc_action_valid(r->action) || !lvmps_op_id_valid(r->op) ||
            !lc_evidence_valid(&r->evidence)) {
            pthread_mutex_unlock(&st->lock);
            return lc_end_arg_error(diag, __LINE__);
        }
    }
    if (end->state == (uint32_t)LV_END_STATE_TERMINAL) {
        /* Idempotent replay: every supplied result must be identical to the
         * recorded terminal result; any difference is a conflict. */
        for (i = 0u; i < request->result_count; ++i) {
            const lv_end_item_result *r = &request->results[i];
            uint32_t k;
            int found = 0;
            for (k = 0u; k < end->item_count; ++k) {
                const lv_end_item_record *it = &end->items[k];
                if (it->item_id != r->item_id) {
                    continue;
                }
                found = 1;
                if (it->state != r->state || it->action != r->action ||
                    memcmp(&it->op, &r->op, sizeof(r->op)) != 0 ||
                    !lc_ev_equal(&it->terminal_evidence, &r->evidence)) {
                    pthread_mutex_unlock(&st->lock);
                    return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                                           LV_REASON_TYPE_MISMATCH,
                                           __LINE__);
                }
                break;
            }
            if (found == 0) {
                pthread_mutex_unlock(&st->lock);
                return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH, __LINE__);
            }
        }
        st->end_finishes += 1u;
        if (out != NULL) {
            lc_end_fill_record(end, out);
        }
        pthread_mutex_unlock(&st->lock);
        lc_diag_ok(diag);
        return LV_OK;
    }
    if (ci.state != (uint32_t)LV_CELL_DRAINED) {
        pthread_mutex_unlock(&st->lock);
        st->phase_rejects += 1u;
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_PHASE, __LINE__);
    }
    prev_state = end->state;
    /* Apply results one by one; a conflict rejects the entire call without
     * mutating the record (validate first, then commit on a private copy). */
    {
        lc_end_slot work = *end;
        for (i = 0u; i < request->result_count; ++i) {
            const lv_end_item_result *r = &request->results[i];
            uint32_t k;
            int found = 0;
            lv_end_item_record *it = NULL;
            for (k = 0u; k < work.item_count; ++k) {
                if (work.items[k].item_id == r->item_id) {
                    found = 1;
                    it = &work.items[k];
                    break;
                }
            }
            if (found == 0 || it->action != r->action ||
                memcmp(&it->op, &r->op, sizeof(r->op)) != 0) {
                pthread_mutex_unlock(&st->lock);
                return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH, __LINE__);
            }
            if (it->state != (uint32_t)LV_END_ITEM_PENDING) {
                /* Already terminal or residual: only an identical result is
                 * idempotent; any other op/result is a conflict. */
                if (it->state != r->state ||
                    !lc_ev_equal(&it->terminal_evidence, &r->evidence)) {
                    pthread_mutex_unlock(&st->lock);
                    return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                                           LV_REASON_TYPE_MISMATCH,
                                           __LINE__);
                }
                continue;
            }
            if (r->state == (uint32_t)LV_END_ITEM_PENDING) {
                /* Still pending: record the observation, no terminal claim. */
                it->terminal_evidence = r->evidence;
                it->diag = r->diag;
                changed = 1;
                continue;
            }
            if (lc_item_terminal(r->state)) {
                int action_ok =
                    (r->state == (uint32_t)LV_END_ITEM_RELEASED &&
                     r->action == (uint32_t)LV_END_ACTION_RELEASE) ||
                    (r->state == (uint32_t)LV_END_ITEM_TRANSFERRED &&
                     r->action == (uint32_t)LV_END_ACTION_TRANSFER) ||
                    (r->state == (uint32_t)LV_END_ITEM_POOLED &&
                     r->action == (uint32_t)LV_END_ACTION_POOL);
                if (!action_ok || !lc_evidence_present(&r->evidence)) {
                    pthread_mutex_unlock(&st->lock);
                    return lc_end_conflict(st, diag, LV_E_TYPE_MISMATCH,
                                           LV_REASON_TYPE_MISMATCH,
                                           __LINE__);
                }
            }
            it->state = r->state;
            it->terminal_evidence = r->evidence;
            it->diag = r->diag;
            changed = 1;
        }
        if (changed != 0) {
            *end = work;
            lc_end_recount(end);
            new_state = lc_end_next_state(end);
            end->state = new_state;
            end->updated_at = now;
            if (new_state == (uint32_t)LV_END_STATE_TERMINAL) {
                end->terminal_at = now;
                if (prev_state != (uint32_t)LV_END_STATE_TERMINAL) {
                    st->end_terminals += 1u;
                    lc_fill_event_locked(
                        st, &ev, &end->cell,
                        (uint32_t)LV_LIFECYCLE_EVENT_END_TERMINAL,
                        (uint32_t)LV_LIFECYCLE_EVENT_FLAG_TERMINAL,
                        LV_REASON_NONE, request->op, &request->evidence,
                        ci.in_flight, 0u, 0u);
                    emitted = 1;
                }
            }
        }
    }
    st->end_finishes += 1u;
    if (out != NULL) {
        lc_end_fill_record(end, out);
    }
    pthread_mutex_unlock(&st->lock);
    if (emitted != 0) {
        lc_dispatch_events(st, &ev, 1u);
    }
    lc_diag_ok(diag);
    return LV_OK;
}

/* ---------------------------------------------------------------- get_end */

lv_err lc_op_get_end(void *ctx, uint64_t end_id, lv_end_record *out,
                     lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lc_end_slot *end;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (out == NULL || end_id == 0u ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return lc_end_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_end_arg_error(diag, __LINE__);
    }
    end = lc_end_find_locked(st, end_id);
    if (end == NULL) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                            LVMPS_DETAIL_LIFECYCLE_UNKNOWN, __LINE__);
    }
    lc_end_fill_record(end, out);
    pthread_mutex_unlock(&st->lock);
    lc_diag_ok(diag);
    return LV_OK;
}

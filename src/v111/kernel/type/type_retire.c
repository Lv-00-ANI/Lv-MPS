/* lv-MPS v1.11: type/checker retirement extension (M3, MPS-45).
 *
 * Additive extension exported by kplug.type_system as
 * lvmps_type_system_retire_ops_v1. The frozen M1/M2 type system ops are
 * unchanged. Retirement tombstones an unreferenced type version or checker
 * version:
 *   - a current (REGISTERED) type version must be superseded first;
 *   - live references are checked through the caller-supplied retire guard
 *     (a NULL guard fails closed);
 *   - a checker still bound by any non-retired type registration cannot be
 *     retired;
 *   - base types/checkers (kernel materials) cannot be user-retired;
 *   - an already retired target is an idempotent LV_OK/ALREADY_RETIRED.
 * Tombstones are in memory (record retained for audit, retired_at recorded).
 * They block re-registration (type_system.c), new pins (verify_type_pin),
 * view compilation/revalidation (type_view.c) and snapshot import
 * (type_snapshot.c). Persistence of retirement records is M6b's structure layer
 * (lead ruling D-4); M3 defines the in-memory semantics.
 *
 * ASCII-only by contract.
 */
#include "internal/type/type_state.h"

#include <lvmps/kernel/retire.h>

#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------- tombstones */

ts_retired_slot *ts_retired_find_type_locked(const ts_state *state,
                                             uint64_t type_id,
                                             uint64_t type_version)
{
    uint32_t i;
    if (state == NULL) {
        return NULL;
    }
    for (i = 0u; i < (uint32_t)TS_MAX_RETIRED; ++i) {
        ts_retired_slot *r = (ts_retired_slot *)&state->retired[i];
        if (atomic_load_explicit(&r->used, memory_order_acquire) != 0u &&
            r->kind == (uint32_t)LV_RETIRE_TARGET_TYPE &&
            r->type_id == type_id && r->type_version == type_version) {
            return r;
        }
    }
    return NULL;
}

ts_retired_slot *ts_retired_find_checker_locked(const ts_state *state,
                                                const char *checker_id,
                                                uint32_t version)
{
    uint32_t i;
    if (state == NULL || checker_id == NULL) {
        return NULL;
    }
    for (i = 0u; i < (uint32_t)TS_MAX_RETIRED; ++i) {
        ts_retired_slot *r = (ts_retired_slot *)&state->retired[i];
        if (atomic_load_explicit(&r->used, memory_order_acquire) != 0u &&
            r->kind == (uint32_t)LV_RETIRE_TARGET_CHECKER &&
            r->checker_version == version &&
            strcmp(r->checker_id, checker_id) == 0) {
            return r;
        }
    }
    return NULL;
}

int ts_type_is_retired_locked(const ts_state *state, uint64_t type_id,
                              uint64_t type_version)
{
    return ts_retired_find_type_locked(state, type_id, type_version) != NULL;
}

int ts_checker_is_retired_locked(const ts_state *state, const char *checker_id,
                                 uint32_t version)
{
    return ts_retired_find_checker_locked(state, checker_id, version) != NULL;
}

static ts_retired_slot *ts_retired_alloc_locked(ts_state *state)
{
    uint32_t i;
    for (i = 0u; i < (uint32_t)TS_MAX_RETIRED; ++i) {
        if (atomic_load_explicit(&state->retired[i].used,
                                 memory_order_acquire) == 0u) {
            return &state->retired[i];
        }
    }
    return NULL;
}

/* Mark every VALID check view for the target stale so the gate rejects new
 * admissions (E_CONSTRAINT_CHANGED) and cannot keep using a retired version.
 * Retiring never rewrites type/checker records or pins. Called with lock. */
static void ts_retire_views_for_type_locked(ts_state *state, uint64_t type_id,
                                            uint64_t type_version)
{
    uint32_t i;
    uint32_t changed = 0u;
    for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
        ts_view_slot *v = &state->views[i];
        if (atomic_load_explicit(&v->used, memory_order_acquire) == 0u ||
            v->type_id != type_id || v->type_version != type_version) {
            continue;
        }
        if (atomic_load_explicit(&v->state, memory_order_acquire) ==
            (uint32_t)LV_CHECK_VIEW_VALID) {
            atomic_store_explicit(&v->stale_reason,
                                  (uint32_t)LV_REASON_VERSION_MISMATCH,
                                  memory_order_release);
            atomic_store_explicit(&v->state,
                                  (uint32_t)LV_CHECK_VIEW_STALE,
                                  memory_order_release);
            changed += 1u;
        }
    }
    if (changed > 0u) {
        state->view_epoch += 1u;
        state->view_invalidations += changed;
    }
}

static void ts_retire_views_for_checker_locked(ts_state *state,
                                               uint64_t checker_id_hash,
                                               uint32_t checker_version)
{
    uint32_t i;
    uint32_t changed = 0u;
    for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
        ts_view_slot *v = &state->views[i];
        if (atomic_load_explicit(&v->used, memory_order_acquire) == 0u ||
            v->checker_id_hash != checker_id_hash ||
            v->checker_version != checker_version) {
            continue;
        }
        if (atomic_load_explicit(&v->state, memory_order_acquire) ==
            (uint32_t)LV_CHECK_VIEW_VALID) {
            atomic_store_explicit(&v->stale_reason,
                                  (uint32_t)LV_REASON_VERSION_MISMATCH,
                                  memory_order_release);
            atomic_store_explicit(&v->state,
                                  (uint32_t)LV_CHECK_VIEW_STALE,
                                  memory_order_release);
            changed += 1u;
        }
    }
    if (changed > 0u) {
        state->view_epoch += 1u;
        state->view_invalidations += changed;
    }
}

/* ------------------------------------------------------------- validation */

static void retire_ok(lv_diag *diag)
{
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
}

static int retire_evidence_valid(const lv_evidence *e)
{
    if (e == NULL || e->kind > (uint32_t)LV_EVIDENCE_DISPOSAL) {
        return 0;
    }
    if (e->len > 0u && e->data == NULL) {
        return 0;
    }
    return e->reserved == 0u;
}

static lv_err retire_report(lv_type_retire_report *out, uint32_t outcome,
                            uint64_t live_refs, uint64_t type_bindings,
                            uint64_t checker_bindings, uint64_t tombstone,
                            lv_err last_error, lv_reason reason)
{
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->outcome = outcome;
        out->live_refs = live_refs;
        out->type_bindings = type_bindings;
        out->checker_bindings = checker_bindings;
        out->tombstone = tombstone;
        out->last_error = last_error;
        out->reason = (uint32_t)reason;
    }
    return last_error;
}

static int retire_pin_valid(const lv_type_pin *p)
{
    return p->struct_size == (uint32_t)sizeof(*p) &&
           p->format == LVMPS_TYPE_PIN_FORMAT_V1 && p->reserved == 0u &&
           p->type_id != 0u && p->type_version != 0u &&
           p->content_hash != 0u;
}

/* Validate a checker target embedded in a retire request. Returns computed
 * hash through out_hash; empty/NULL id or zero version is rejected. */
static lv_err retire_checker_target(const char *checker_id,
                                    uint64_t checker_id_hash,
                                    uint32_t checker_version,
                                    uint64_t *out_hash, lv_diag *diag,
                                    uint32_t line)
{
    uint64_t calc;
    if (checker_id == NULL || checker_id[0] == '\0' ||
        !ts_str_fits(checker_id, TS_ID_BUF)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, line);
    }
    calc = lvmps_fnv1a64(checker_id, strlen(checker_id));
    if (checker_id_hash != 0u && checker_id_hash != calc) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, line);
    }
    if (checker_version == 0u) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, line);
    }
    *out_hash = calc;
    return LV_OK;
}

static lv_err retire_guard_query(const lv_retire_guard_ops *guard,
                                 const lv_retire_target *target,
                                 uint64_t *out_live_refs, lv_diag *diag,
                                 uint32_t line)
{
    lv_retire_query q;
    lv_diag gdiag;
    lv_err err;

    if (guard == NULL || guard->query == NULL || guard->ctx == NULL) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_GUARD, line);
    }
    memset(&q, 0, sizeof(q));
    memset(&gdiag, 0, sizeof(gdiag));
    q.struct_size = (uint32_t)sizeof(q);
    err = guard->query(guard->ctx, target, &q, &gdiag);
    if (err != LV_OK) {
        lv_reason gr = ts_pick_reason(gdiag.reason, LV_REASON_NOT_READY);
        return ts_fail(diag, err, gr, 0u, LVMPS_DETAIL_RETIRE_GUARD, line);
    }
    *out_live_refs = q.live_refs;
    return LV_OK;
}

/* ------------------------------------------------------------------ retire */

static lv_err retire_type_impl(void *ctx, const lv_type_retire_request *request,
                               lv_type_retire_report *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    lv_retire_target target;
    uint64_t live_refs = 0u;
    ts_type_slot *slot;
    ts_retired_slot *r;
    lv_err err;

    if (!ts_state_active(state)) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (request == NULL || request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        (request->kind != (uint32_t)LV_RETIRE_TARGET_TYPE &&
         request->kind != 0u) ||
        !retire_pin_valid(&request->type_pin) ||
        !lvmps_op_id_valid(request->op) ||
        !lvmps_cell_id_valid(request->actor) ||
        !retire_evidence_valid(&request->evidence) ||
        (out != NULL && out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (request->guard == NULL || request->guard->query == NULL ||
        request->guard->ctx == NULL) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_GUARD, __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    state->retire_calls += 1u;
    slot = ts_find_type_locked(state, request->type_pin.type_id,
                               request->type_pin.type_version);
    if (slot == NULL) {
        state->unknown_targets += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_REJECTED, 0u, 0u,
                            0u, 0u, LV_E_OUT_OF_SCOPE,
                            LV_REASON_MISSING_COVERAGE);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, 0u,
                       LVMPS_DETAIL_RETIRE_UNKNOWN, __LINE__);
    }
    r = ts_retired_find_type_locked(state, request->type_pin.type_id,
                                    request->type_pin.type_version);
    if (r != NULL) {
        uint64_t cached = slot->retire_live_refs;
        state->already_retired += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_ALREADY_RETIRED,
                            cached, 0u, 1u, 1u, LV_OK, LV_REASON_NONE);
        retire_ok(diag);
        return LV_OK;
    }
    if (slot->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT ||
        LVMPS_BASE_TYPE_IS_BASE(request->type_pin.type_id) ||
        ts_base_catalog_find(request->type_pin.type_id) != NULL ||
        ts_base_root_find(request->type_pin.type_id) != NULL) {
        state->rejected_kernel_material += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_REJECTED, 0u, 0u,
                            0u, 0u, LV_E_OUT_OF_SCOPE,
                            LV_REASON_OUT_OF_SCOPE);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                       LVMPS_DETAIL_RETIRE_KERNEL_MATERIAL, __LINE__);
    }
    if (atomic_load_explicit(&slot->status, memory_order_acquire) ==
        (uint32_t)LV_TYPE_STATUS_REGISTERED) {
        state->rejected_current += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_REJECTED, 0u, 0u,
                            0u, 0u, LV_E_NOT_READY, LV_REASON_NOT_READY);
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_CURRENT, __LINE__);
    }
    pthread_mutex_unlock(&state->lock);

    memset(&target, 0, sizeof(target));
    target.struct_size = (uint32_t)sizeof(target);
    target.kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    target.type_pin = request->type_pin;
    err = retire_guard_query(request->guard, &target, &live_refs, diag,
                             __LINE__);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    slot = ts_find_type_locked(state, request->type_pin.type_id,
                               request->type_pin.type_version);
    if (slot == NULL) {
        state->unknown_targets += 1u;
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, 0u,
                       LVMPS_DETAIL_RETIRE_UNKNOWN, __LINE__);
    }
    if (ts_type_is_retired_locked(state, request->type_pin.type_id,
                                  request->type_pin.type_version)) {
        state->already_retired += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_ALREADY_RETIRED,
                            slot->retire_live_refs, 0u, 1u, 1u, LV_OK,
                            LV_REASON_NONE);
        retire_ok(diag);
        return LV_OK;
    }
    slot->retire_live_refs = live_refs;
    if (live_refs > 0u) {
        state->rejected_refs += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_REJECTED,
                            live_refs, 0u, 0u, 0u, LV_E_DRAINING,
                            LV_REASON_NOT_READY);
        return ts_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_REFS, __LINE__);
    }
    r = ts_retired_alloc_locked(state);
    if (r == NULL) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, 0u,
                       LVMPS_DETAIL_RETIRE_CAPACITY, __LINE__);
    }
    memset(r, 0, sizeof(*r));
    r->kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    r->type_id = request->type_pin.type_id;
    r->type_version = request->type_pin.type_version;
    r->content_hash = request->type_pin.content_hash;
    r->retired_at.ns = 0u;
    r->retired_at.boot_generation = 0u;
    (void)lvmps_clock_mono(&r->retired_at);
    atomic_store_explicit(&r->used, 1u, memory_order_release);
    state->retired_count += 1u;
    ts_retire_views_for_type_locked(state, request->type_pin.type_id,
                                    request->type_pin.type_version);
    state->types_retired += 1u;
    pthread_mutex_unlock(&state->lock);
    (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_RETIRED, 0u, 0u, 1u,
                        1u, LV_OK, LV_REASON_NONE);
    retire_ok(diag);
    return LV_OK;
}

static lv_err retire_checker_impl(void *ctx,
                                  const lv_type_retire_request *request,
                                  lv_type_retire_report *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    lv_retire_target target;
    uint64_t hash = 0u;
    uint64_t live_refs = 0u;
    ts_checker_slot *slot;
    ts_retired_slot *r;
    uint64_t bindings;
    lv_err err;

    if (!ts_state_active(state)) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (request == NULL || request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        (request->kind != (uint32_t)LV_RETIRE_TARGET_CHECKER &&
         request->kind != 0u) ||
        !lvmps_op_id_valid(request->op) ||
        !lvmps_cell_id_valid(request->actor) ||
        !retire_evidence_valid(&request->evidence) ||
        (out != NULL && out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (request->guard == NULL || request->guard->query == NULL ||
        request->guard->ctx == NULL) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_GUARD, __LINE__);
    }
    err = retire_checker_target(request->checker_id,
                                request->checker_id_hash,
                                request->checker_version, &hash, diag,
                                __LINE__);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    state->retire_calls += 1u;
    slot = ts_find_checker_exact_locked(state, request->checker_id,
                                        request->checker_version);
    if (slot == NULL) {
        state->unknown_targets += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_REJECTED, 0u, 0u,
                            0u, 0u, LV_E_OUT_OF_SCOPE,
                            LV_REASON_MISSING_COVERAGE);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, 0u,
                       LVMPS_DETAIL_RETIRE_UNKNOWN, __LINE__);
    }
    r = ts_retired_find_checker_locked(state, request->checker_id,
                                       request->checker_version);
    if (r != NULL) {
        uint64_t cached = slot->retire_live_refs;
        state->already_retired += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_ALREADY_RETIRED,
                            cached, 0u, 0u, 1u, LV_OK, LV_REASON_NONE);
        retire_ok(diag);
        return LV_OK;
    }
    if (slot->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT ||
        (slot->flags & (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT) != 0u ||
        ts_is_base_checker_id(request->checker_id)) {
        state->rejected_kernel_material += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_REJECTED, 0u, 0u,
                            0u, 0u, LV_E_OUT_OF_SCOPE,
                            LV_REASON_OUT_OF_SCOPE);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                       LVMPS_DETAIL_RETIRE_KERNEL_MATERIAL, __LINE__);
    }
    pthread_mutex_unlock(&state->lock);

    memset(&target, 0, sizeof(target));
    target.struct_size = (uint32_t)sizeof(target);
    target.kind = (uint32_t)LV_RETIRE_TARGET_CHECKER;
    target.checker_id = slot->checker_id;
    target.checker_id_hash = hash;
    target.checker_version = request->checker_version;
    err = retire_guard_query(request->guard, &target, &live_refs, diag,
                             __LINE__);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    slot = ts_find_checker_exact_locked(state, request->checker_id,
                                        request->checker_version);
    if (slot == NULL) {
        state->unknown_targets += 1u;
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, 0u,
                       LVMPS_DETAIL_RETIRE_UNKNOWN, __LINE__);
    }
    if (ts_checker_is_retired_locked(state, request->checker_id,
                                     request->checker_version)) {
        state->already_retired += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_ALREADY_RETIRED,
                            slot->retire_live_refs, 0u, 0u, 1u, LV_OK,
                            LV_REASON_NONE);
        retire_ok(diag);
        return LV_OK;
    }
    slot->retire_live_refs = live_refs;
    if (live_refs > 0u) {
        state->rejected_refs += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_REJECTED,
                            live_refs, 0u, 0u, 0u, LV_E_DRAINING,
                            LV_REASON_NOT_READY);
        return ts_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_REFS, __LINE__);
    }
    /* A checker still bound by any non-retired type registration cannot be
     * retired. */
    bindings = 0u;
    {
        uint32_t i;
        for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
            const ts_type_slot *t = &state->types[i];
            if (atomic_load_explicit(&t->used, memory_order_acquire) == 0u) {
                continue;
            }
            if (ts_type_is_retired_locked(state, t->type_id,
                                          t->type_version)) {
                continue;
            }
            if (t->binding.checker_id_hash == hash &&
                t->binding.checker_version == request->checker_version) {
                bindings += 1u;
            }
        }
    }
    if (bindings > 0u) {
        state->rejected_type_bindings += 1u;
        pthread_mutex_unlock(&state->lock);
        (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_REJECTED, 0u,
                            bindings, 0u, 0u, LV_E_DRAINING,
                            LV_REASON_NOT_READY);
        return ts_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_TYPE_BINDING, __LINE__);
    }
    r = ts_retired_alloc_locked(state);
    if (r == NULL) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, 0u,
                       LVMPS_DETAIL_RETIRE_CAPACITY, __LINE__);
    }
    memset(r, 0, sizeof(*r));
    r->kind = (uint32_t)LV_RETIRE_TARGET_CHECKER;
    ts_copy_str(r->checker_id, sizeof(r->checker_id), request->checker_id);
    r->checker_id_hash = hash;
    r->checker_version = request->checker_version;
    (void)lvmps_clock_mono(&r->retired_at);
    atomic_store_explicit(&r->used, 1u, memory_order_release);
    state->retired_count += 1u;
    ts_retire_views_for_checker_locked(state, hash,
                                       request->checker_version);
    state->checkers_retired += 1u;
    pthread_mutex_unlock(&state->lock);
    (void)retire_report(out, (uint32_t)LV_RETIRE_OUTCOME_RETIRED, 0u, 0u, 0u,
                        1u, LV_OK, LV_REASON_NONE);
    retire_ok(diag);
    return LV_OK;
}

lv_err ts_op_retire_type(void *ctx, const lv_type_retire_request *request,
                         lv_type_retire_report *out, lv_diag *diag)
{
    return retire_type_impl(ctx, request, out, diag);
}

lv_err ts_op_retire_checker(void *ctx, const lv_type_retire_request *request,
                            lv_type_retire_report *out, lv_diag *diag)
{
    return retire_checker_impl(ctx, request, out, diag);
}

/* -------------------------------------------------------- get_retire_state */

lv_err ts_op_get_retire_state(void *ctx, const lv_retire_target *target,
                              lv_retire_state *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    uint32_t kind;
    ts_retired_slot *r = NULL;
    ts_type_slot *tslot = NULL;
    ts_checker_slot *cslot = NULL;
    uint64_t hash = 0u;
    lv_err err;

    if (!ts_state_active(state)) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (target == NULL || out == NULL ||
        target->struct_size != (uint32_t)sizeof(*target) ||
        target->flags != 0u || target->reserved != 0u ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    kind = target->kind;
    if (kind == (uint32_t)LV_RETIRE_TARGET_TYPE) {
        if (!retire_pin_valid(&target->type_pin)) {
            return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                           LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
        }
    } else if (kind == (uint32_t)LV_RETIRE_TARGET_CHECKER) {
        err = retire_checker_target(target->checker_id,
                                    target->checker_id_hash,
                                    target->checker_version, &hash, diag,
                                    __LINE__);
        if (err != LV_OK) {
            return err;
        }
    } else {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (kind == (uint32_t)LV_RETIRE_TARGET_TYPE) {
        tslot = ts_find_type_locked(state, target->type_pin.type_id,
                                    target->type_pin.type_version);
        r = ts_retired_find_type_locked(state, target->type_pin.type_id,
                                        target->type_pin.type_version);
    } else {
        cslot = ts_find_checker_exact_locked(state, target->checker_id,
                                             target->checker_version);
        r = ts_retired_find_checker_locked(state, target->checker_id,
                                           target->checker_version);
    }
    if (tslot == NULL && cslot == NULL && r == NULL) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, 0u,
                       LVMPS_DETAIL_RETIRE_UNKNOWN, __LINE__);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->kind = kind;
    out->retired = r != NULL ? 1u : 0u;
    out->registered = (tslot != NULL || cslot != NULL) ? 1u : 0u;
    if (kind == (uint32_t)LV_RETIRE_TARGET_TYPE && tslot != NULL &&
        atomic_load_explicit(&tslot->status, memory_order_acquire) ==
            (uint32_t)LV_TYPE_STATUS_REGISTERED) {
        out->current = 1u;
    }
    if (tslot != NULL) {
        out->live_refs = tslot->retire_live_refs;
    } else if (cslot != NULL) {
        out->live_refs = cslot->retire_live_refs;
    }
    if (r != NULL) {
        out->retired_at = r->retired_at;
    }
    pthread_mutex_unlock(&state->lock);
    retire_ok(diag);
    return LV_OK;
}

lv_err ts_op_retire_stats(void *ctx, lv_type_retire_stats *out,
                          lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;

    if (!ts_state_active(state)) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (out == NULL ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->retire_calls = state->retire_calls;
    out->types_retired = state->types_retired;
    out->checkers_retired = state->checkers_retired;
    out->already_retired = state->already_retired;
    out->rejected_refs = state->rejected_refs;
    out->rejected_type_bindings = state->rejected_type_bindings;
    out->rejected_current = state->rejected_current;
    out->rejected_kernel_material = state->rejected_kernel_material;
    out->unknown_targets = state->unknown_targets;
    out->resurrect_rejects = state->resurrect_rejects;
    pthread_mutex_unlock(&state->lock);
    retire_ok(diag);
    return LV_OK;
}

const lv_type_retire_ops *lvmps_type_plugin_retire_ops(void *state)
{
    ts_state *s = (ts_state *)state;
    return s == NULL ? NULL : &s->retire_ops;
}

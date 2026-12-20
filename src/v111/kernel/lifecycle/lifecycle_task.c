/* lv-MPS v1.11 lifecycle service: task sub-Cells and TaskPlan (M3.C).
 *
 * create_task creates a child Cell under a READY/RUNNING parent (CREATED ->
 * LOADING -> READY), with its own identity, quota source/units, effect domain,
 * stop/retire boundary and a task plan. Task creation never inherits the
 * parent's authorization: it records the task_set_id reference only. The task
 * Cell's role bits come from the appended lv_task_spec.roles field (always
 * including LVMPS_ROLE_TASK; zero/legacy struct_size defaults to TASK only).
 * Roles are structural/observational bits, never authorization. activate
 * performs the ready -> running transition; revise_plan is strictly additive
 * (new plan version, extra services/effects/quota/children only).
 *
 * ASCII-only by contract.
 */
#include "internal/lifecycle/lifecycle_state.h"

#include <lvmps/kernel/fixed_point.h>

#include <stdint.h>
#include <stdlib.h>

_Static_assert(sizeof(lv_task_spec) > LVMPS_TASK_SPEC_V1_SIZE,
               "lv_task_spec.roles must extend the legacy layout");

static void lc_copy_str(char *dst, size_t cap, const char *src)
{
    size_t n;
    if (dst == NULL || cap == 0u) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    n = strlen(src);
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int lc_list_valid(const char *const *items, uint32_t count,
                         uint32_t max, size_t cap)
{
    uint32_t i;
    if (count > max) {
        return 0;
    }
    if (count > 0u && items == NULL) {
        return 0;
    }
    for (i = 0u; i < count; ++i) {
        if (!lc_strobj_ok(items[i], cap)) {
            return 0;
        }
    }
    return 1;
}

static int lc_service_present(char items[][LC_SERVICE_KEY_BUF], uint32_t count,
                              const char *key)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        if (strcmp(items[i], key) == 0) {
            return 1;
        }
    }
    return 0;
}

static void lc_task_info_fill(lv_lifecycle_service *st, const lc_task_slot *t,
                              lv_task_info *out)
{
    lv_cell_info ci;
    lv_cell_id owner;
    lc_owner_slot *rec = NULL;
    uint32_t active = 0u;

    memset(&ci, 0, sizeof(ci));
    memset(&owner, 0, sizeof(owner));
    if (lvmps_cell_core_get(st->cells, &t->cell, &ci) == LV_OK) {
        lc_owner_resolve_locked(st, &t->cell, &ci, &owner, &rec);
        (void)lc_children_active_locked(st, &t->cell, &active, NULL);
    } else {
        owner = t->parent;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = t->flags;
    out->cell = t->cell;
    out->parent = t->parent;
    out->lifecycle_owner = owner;
    out->state = ci.state;
    out->roles = ci.roles;
    out->plan_version = t->plan_version;
    out->plan_revisions = t->plan_revisions;
    out->task_set_id = t->task_set_id;
    out->view_id = t->view_id;
    out->view_version = t->view_version;
    out->quota_source = t->quota_source;
    out->quota_units = t->quota_units;
    out->max_inflight = t->max_inflight;
    out->in_flight = ci.in_flight;
    out->reserved_units = ci.reserved_units;
    out->mode = t->mode;
    out->allowed_effects = t->allowed_effects;
    out->on_expiry = t->on_expiry;
    out->required_service_count = t->required_count;
    out->optional_service_count = t->optional_count;
    out->disposal_spec_count = t->disposal_count;
    out->required_services = t->required_ptrs;
    out->optional_services = t->optional_ptrs;
    out->disposal_specs = t->disposal_ptrs;
    out->subject = t->subject;
    out->output_contract = t->output_contract;
    out->goal = t->goal;
    out->completion_criteria = t->completion_criteria;
    out->completion_evidence = t->completion_evidence;
    out->deadline = t->deadline;
    out->response_deadline = t->response_deadline;
    out->created_at = t->created_at;
    out->updated_at = t->updated_at;
    out->child_count = active;
}

static lv_err lc_task_arg_error(lv_diag *diag, uint32_t line)
{
    return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_LIFECYCLE_ARGS, line);
}

static lv_err lc_task_phase_error(lv_lifecycle_service *st, lv_diag *diag,
                                  lv_err err, uint32_t line)
{
    if (st != NULL) {
        __atomic_fetch_add(&st->phase_rejects, 1u, __ATOMIC_RELAXED);
    }
    return lc_diag_fail(diag, err, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_LIFECYCLE_PHASE, line);
}

/* ------------------------------------------------------------- create_task */

lv_err lc_op_create_task(void *ctx, const lv_task_spec *spec,
                         lv_cell_id *out_task, lv_task_info *out,
                         lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info parent_ci;
    lv_cell_spec cspec;
    lv_cell_id child;
    lc_task_slot *t = NULL;
    lv_cell_id owner;
    lc_owner_slot *rec = NULL;
    lv_mono_time now;
    lv_lifecycle_event evs[2];
    lv_op_id eop;
    uint32_t task_roles;
    uint32_t i;
    uint32_t slot = 0u;
    int have_slot = 0;
    lv_err err;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (out_task == NULL || spec == NULL ||
        (spec->struct_size != (uint32_t)sizeof(*spec) &&
         spec->struct_size != LVMPS_TASK_SPEC_V1_SIZE) ||
        (spec->flags & (uint32_t)LV_TASK_FLAG_RESERVED_MASK) != 0u ||
        spec->reserved != 0u ||
        (spec->allowed_effects & ~(uint32_t)LV_TASK_EFFECT_ALL) != 0u ||
        spec->on_expiry > (uint32_t)LV_TASK_EXPIRY_ISOLATE ||
        !lvmps_cell_id_valid(spec->parent) || spec->plan_version == 0u ||
        spec->task_set_id == 0u || spec->quota_source == 0u ||
        spec->max_inflight < 1u ||
        (spec->mode != (uint32_t)LV_MODE_RESTRICTED &&
         spec->mode != (uint32_t)LV_MODE_UNRESTRICTED) ||
        !lc_strobj_ok(spec->subject, LC_TEXT_BUF) ||
        !lc_strobj_ok(spec->output_contract, LC_TEXT_BUF) ||
        !lc_strobj_ok(spec->goal, LC_TEXT_BUF) ||
        (spec->completion_criteria != NULL &&
         strlen(spec->completion_criteria) >= LC_TEXT_BUF) ||
        !lc_list_valid(spec->required_services, spec->required_service_count,
                       LVMPS_TASK_MAX_SERVICES, LC_SERVICE_KEY_BUF) ||
        !lc_list_valid(spec->optional_services, spec->optional_service_count,
                       LVMPS_TASK_MAX_SERVICES, LC_SERVICE_KEY_BUF) ||
        !lc_list_valid(spec->disposal_specs, spec->disposal_spec_count,
                       LVMPS_TASK_MAX_DISPOSALS, LC_TEXT_BUF) ||
        !lc_evidence_valid(&spec->completion_evidence) ||
        !lc_mono_valid(spec->deadline) ||
        !lc_mono_valid(spec->response_deadline)) {
        return lc_task_arg_error(diag, __LINE__);
    }
    /* Legacy callers (pre-roles struct_size) have no readable roles field:
     * they default to LVMPS_ROLE_TASK. New callers may request additional
     * valid role bits; unknown bits are rejected before any side effect and
     * LVMPS_ROLE_TASK is always present in the resulting Cell role set. */
    task_roles = (spec->struct_size == (uint32_t)sizeof(*spec))
                     ? spec->roles
                     : 0u;
    if ((task_roles & ~(uint32_t)LVMPS_ROLE_MASK) != 0u) {
        return lc_task_arg_error(diag, __LINE__);
    }
    task_roles |= (uint32_t)LVMPS_ROLE_TASK;
    if (spec->mode == (uint32_t)LV_MODE_UNRESTRICTED) {
        return lc_diag_fail(diag, LV_E_OUT_OF_SCOPE,
                            LV_REASON_MODE_VIOLATION,
                            LVMPS_DETAIL_LIFECYCLE_SCOPE, __LINE__);
    }
    if (lc_now(&now) != LV_OK) {
        return lc_task_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_task_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &spec->parent, &parent_ci, diag,
                                __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (spec->mode > parent_ci.mode) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_OUT_OF_SCOPE,
                            LV_REASON_MODE_VIOLATION,
                            LVMPS_DETAIL_LIFECYCLE_SCOPE, __LINE__);
    }
    if (parent_ci.state != (uint32_t)LV_CELL_READY &&
        parent_ci.state != (uint32_t)LV_CELL_RUNNING) {
        lv_err perr = LV_E_NOT_READY;
        if (parent_ci.state == (uint32_t)LV_CELL_DRAINING ||
            parent_ci.state == (uint32_t)LV_CELL_DRAINED) {
            perr = LV_E_DRAINING;
        } else if (parent_ci.state == (uint32_t)LV_CELL_DESTROYED ||
                   parent_ci.state == (uint32_t)LV_CELL_FAILED) {
            perr = LV_E_DESTROYED;
        }
        pthread_mutex_unlock(&st->lock);
        return lc_task_phase_error(st, diag, perr, __LINE__);
    }
    for (i = 0u; i < st->max_tasks; ++i) {
        if (st->tasks[i].used == 0u) {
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
    memset(&cspec, 0, sizeof(cspec));
    cspec.parent = spec->parent;
    cspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    cspec.roles = task_roles;
    cspec.image_ref = parent_ci.image_ref;
    cspec.max_inflight = spec->max_inflight;
    cspec.quota_units = spec->quota_units;
    memset(&child, 0, sizeof(child));
    err = lvmps_cell_core_add(st->cells, &cspec, &child);
    if (err != LV_OK) {
        lv_err mapped = err;
        const char *detail = LVMPS_DETAIL_LIFECYCLE_PHASE;
        lv_reason reason = LV_REASON_NOT_READY;
        if (err == LV_E_STALE_HANDLE) {
            mapped = LV_E_STALE_HANDLE;
            reason = LV_REASON_HANDLE_STALE;
            detail = LVMPS_DETAIL_LIFECYCLE_UNKNOWN;
        } else if (err == LV_E_ARENA_FULL) {
            mapped = LV_E_POOL_FULL;
            reason = LV_REASON_CAPACITY;
            detail = LVMPS_DETAIL_LIFECYCLE_CAPACITY;
            st->capacity_rejects += 1u;
        } else if (err == LV_E_OUT_OF_SCOPE) {
            mapped = LV_E_OUT_OF_SCOPE;
            reason = LV_REASON_MODE_VIOLATION;
            detail = LVMPS_DETAIL_LIFECYCLE_SCOPE;
        }
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, mapped, reason, detail, __LINE__);
    }
    err = lvmps_cell_core_transition(st->cells, &child,
                                     (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(st->cells, &child,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err != LV_OK) {
        (void)lvmps_cell_core_transition(st->cells, &child,
                                         (uint32_t)LV_CELL_FAILED);
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_LIFECYCLE_PHASE, __LINE__);
    }
    t = &st->tasks[slot];
    memset(t, 0, sizeof(*t));
    t->used = 1u;
    t->cell = child;
    t->parent = spec->parent;
    t->plan_version = spec->plan_version;
    t->plan_revisions = 0u;
    t->task_set_id = spec->task_set_id;
    t->view_id = spec->view_id;
    t->view_version = spec->view_version;
    t->quota_source = spec->quota_source;
    t->quota_units = spec->quota_units;
    t->max_inflight = spec->max_inflight;
    t->mode = spec->mode;
    t->allowed_effects = spec->allowed_effects;
    t->on_expiry = spec->on_expiry;
    t->flags = spec->flags;
    t->required_count = spec->required_service_count;
    t->optional_count = spec->optional_service_count;
    t->disposal_count = spec->disposal_spec_count;
    for (i = 0u; i < t->required_count; ++i) {
        lc_copy_str(t->required[i], sizeof(t->required[i]),
                    spec->required_services[i]);
        t->required_ptrs[i] = t->required[i];
    }
    for (i = 0u; i < t->optional_count; ++i) {
        lc_copy_str(t->optional[i], sizeof(t->optional[i]),
                    spec->optional_services[i]);
        t->optional_ptrs[i] = t->optional[i];
    }
    for (i = 0u; i < t->disposal_count; ++i) {
        lc_copy_str(t->disposal[i], sizeof(t->disposal[i]),
                    spec->disposal_specs[i]);
        t->disposal_ptrs[i] = t->disposal[i];
    }
    lc_copy_str(t->subject, sizeof(t->subject), spec->subject);
    lc_copy_str(t->output_contract, sizeof(t->output_contract),
                spec->output_contract);
    lc_copy_str(t->goal, sizeof(t->goal), spec->goal);
    lc_copy_str(t->completion_criteria, sizeof(t->completion_criteria),
                spec->completion_criteria);
    t->completion_evidence = spec->completion_evidence;
    t->deadline = spec->deadline;
    t->response_deadline = spec->response_deadline;
    t->created_at = now;
    t->updated_at = now;
    st->task_creates += 1u;

    lc_owner_resolve_locked(st, &child, &parent_ci, &owner, &rec);
    memset(&eop, 0, sizeof(eop));
    if (st->gate != NULL) {
        (void)lvmps_gate_op_id(st->gate, &eop);
    }
    lc_fill_event_locked(st, &evs[0], &child,
                         (uint32_t)LV_LIFECYCLE_EVENT_TASK_CREATED,
                         (uint32_t)(LV_LIFECYCLE_EVENT_FLAG_NEW_GENERATION |
                                    LV_LIFECYCLE_EVENT_FLAG_CHILD),
                         LV_REASON_NONE, eop, NULL, 0u, 0u, 0u);
    lc_fill_event_locked(st, &evs[1], &child,
                         (uint32_t)LV_LIFECYCLE_EVENT_REAUTH_REQUIRED,
                         (uint32_t)(LV_LIFECYCLE_EVENT_FLAG_NEW_GENERATION |
                                    LV_LIFECYCLE_EVENT_FLAG_CHILD),
                         LV_REASON_NONE, eop, NULL, 0u, 0u, 0u);
    *out_task = child;
    if (out != NULL) {
        if (out->struct_size != 0u &&
            out->struct_size != (uint32_t)sizeof(*out)) {
            /* Do not fail after the Cell exists: leave out zeroed. */
            memset(out, 0, sizeof(*out));
        } else {
            lc_task_info_fill(st, t, out);
        }
    }
    pthread_mutex_unlock(&st->lock);
    lc_dispatch_events(st, evs, 2u);
    lc_diag_ok(diag);
    return LV_OK;
}

/* ---------------------------------------------------------------- get_task */

lv_err lc_op_get_task(void *ctx, lv_cell_id task, lv_task_info *out,
                      lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lc_task_slot *t;
    lv_err err;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (out == NULL || !lvmps_cell_id_valid(task) ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return lc_task_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_task_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &task, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    t = lc_task_find_locked(st, &task);
    if (t == NULL) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_LIFECYCLE_PHASE, __LINE__);
    }
    lc_task_info_fill(st, t, out);
    pthread_mutex_unlock(&st->lock);
    lc_diag_ok(diag);
    return LV_OK;
}

/* ------------------------------------------------------------- revise_plan */

lv_err lc_op_revise_plan(void *ctx, lv_cell_id task,
                         const lv_task_revision *revision, lv_task_info *out,
                         lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lc_task_slot *t;
    lv_mono_time now;
    lv_lifecycle_event ev;
    uint32_t i;
    uint32_t j;
    lv_err err;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (revision == NULL ||
        revision->struct_size != (uint32_t)sizeof(*revision) ||
        revision->flags != 0u || revision->new_plan_version == 0u ||
        !lvmps_cell_id_valid(task) || !lvmps_op_id_valid(revision->op) ||
        !lvmps_cell_id_valid(revision->actor) ||
        !lc_evidence_valid(&revision->evidence) ||
        (revision->add_service_count >
             LVMPS_TASK_MAX_SERVICES ||
         (revision->add_service_count > 0u &&
          revision->add_required_services == NULL)) ||
        (revision->add_child_count > LVMPS_TASK_MAX_CHILDREN ||
         (revision->add_child_count > 0u &&
          revision->add_children == NULL))) {
        return lc_task_arg_error(diag, __LINE__);
    }
    if (!lc_list_valid(revision->add_required_services,
                       revision->add_service_count, LVMPS_TASK_MAX_SERVICES,
                       LC_SERVICE_KEY_BUF)) {
        return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
    }
    for (i = 0u; i < revision->add_child_count; ++i) {
        if (!lvmps_cell_id_valid(revision->add_children[i])) {
            return lc_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
        }
    }
    if (lc_now(&now) != LV_OK) {
        return lc_task_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_task_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &task, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    t = lc_task_find_locked(st, &task);
    if (t == NULL) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_LIFECYCLE_PHASE, __LINE__);
    }
    if ((t->flags & (uint32_t)LV_TASK_FLAG_DYNAMIC_EXPANSION) == 0u) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
    }
    if (ci.state != (uint32_t)LV_CELL_READY &&
        ci.state != (uint32_t)LV_CELL_RUNNING) {
        lv_err perr = (ci.state == (uint32_t)LV_CELL_DRAINING ||
                       ci.state == (uint32_t)LV_CELL_DRAINED)
                          ? LV_E_DRAINING
                          : LV_E_NOT_READY;
        pthread_mutex_unlock(&st->lock);
        return lc_task_phase_error(st, diag, perr, __LINE__);
    }
    if (revision->new_plan_version <= t->plan_version) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_VERSION_MISMATCH,
                            LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
    }
    if ((revision->add_effect_mask & ~(uint32_t)LV_TASK_EFFECT_ALL) != 0u) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
    }
    /* Services: additive only; duplicates (already required or repeated in the
     * revision) are rejected. */
    if (t->required_count + revision->add_service_count >
        LVMPS_TASK_MAX_SERVICES) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
    }
    for (i = 0u; i < revision->add_service_count; ++i) {
        const char *key = revision->add_required_services[i];
        if (lc_service_present(t->required, t->required_count, key)) {
            pthread_mutex_unlock(&st->lock);
            return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(revision->add_required_services[j], key) == 0) {
                pthread_mutex_unlock(&st->lock);
                return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH,
                                    LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
            }
        }
    }
    /* Quota: additive only; overflow is rejected. */
    if (revision->add_quota_units > 0u &&
        t->quota_units > UINT64_MAX - revision->add_quota_units) {
        pthread_mutex_unlock(&st->lock);
        return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
    }
    /* Children: must be live direct child Cells of this task and not already
     * recorded in the plan. */
    {
        uint32_t new_children = 0u;
        for (i = 0u; i < revision->add_child_count; ++i) {
            lv_cell_id kid = revision->add_children[i];
            lv_cell_info kci;
            memset(&kci, 0, sizeof(kci));
            if (lvmps_cell_core_get(st->cells, &kid, &kci) != LV_OK) {
                pthread_mutex_unlock(&st->lock);
                return lc_diag_fail(diag, LV_E_OUT_OF_SCOPE,
                                    LV_REASON_MISSING_COVERAGE,
                                    LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
            }
            if (memcmp(&kci.parent, &task, sizeof(task)) != 0 ||
                kci.state == (uint32_t)LV_CELL_DESTROYED) {
                pthread_mutex_unlock(&st->lock);
                return lc_diag_fail(diag, LV_E_OUT_OF_SCOPE,
                                    LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
            }
            for (j = 0u; j < t->planned_child_count; ++j) {
                if (memcmp(&t->planned_children[j], &kid,
                           sizeof(kid)) == 0) {
                    pthread_mutex_unlock(&st->lock);
                    return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                                        LV_REASON_TYPE_MISMATCH,
                                        LVMPS_DETAIL_LIFECYCLE_PLAN,
                                        __LINE__);
                }
            }
            for (j = 0u; j < i; ++j) {
                if (memcmp(&revision->add_children[j], &kid,
                           sizeof(kid)) == 0) {
                    pthread_mutex_unlock(&st->lock);
                    return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                                        LV_REASON_TYPE_MISMATCH,
                                        LVMPS_DETAIL_LIFECYCLE_PLAN,
                                        __LINE__);
                }
            }
            new_children += 1u;
        }
        if (t->planned_child_count + new_children >
            LVMPS_TASK_MAX_CHILDREN) {
            pthread_mutex_unlock(&st->lock);
            return lc_diag_fail(diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_DETAIL_LIFECYCLE_PLAN, __LINE__);
        }
    }
    /* Apply atomically (all validation above was side-effect free). */
    t->plan_version = revision->new_plan_version;
    t->plan_revisions += 1u;
    t->allowed_effects |= revision->add_effect_mask;
    t->quota_units += revision->add_quota_units;
    for (i = 0u; i < revision->add_service_count; ++i) {
        lc_copy_str(t->required[t->required_count],
                    sizeof(t->required[t->required_count]),
                    revision->add_required_services[i]);
        t->required_ptrs[t->required_count] = t->required[t->required_count];
        t->required_count += 1u;
    }
    for (i = 0u; i < revision->add_child_count; ++i) {
        t->planned_children[t->planned_child_count] =
            revision->add_children[i];
        t->planned_child_count += 1u;
    }
    t->updated_at = now;
    st->plan_revisions += 1u;

    lc_fill_event_locked(st, &ev, &task,
                         (uint32_t)LV_LIFECYCLE_EVENT_PLAN_REVISED,
                         (uint32_t)LV_LIFECYCLE_EVENT_FLAG_NONE,
                         LV_REASON_NONE, revision->op, &revision->evidence,
                         ci.in_flight, 0u, 0u);
    if (out != NULL) {
        if (out->struct_size == 0u ||
            out->struct_size == (uint32_t)sizeof(*out)) {
            lc_task_info_fill(st, t, out);
        } else {
            memset(out, 0, sizeof(*out));
        }
    }
    pthread_mutex_unlock(&st->lock);
    lc_dispatch_events(st, &ev, 1u);
    lc_diag_ok(diag);
    return LV_OK;
}

/* ----------------------------------------------------------------- activate */

lv_err lc_op_activate(void *ctx, const lv_lifecycle_activate *request,
                      lv_lifecycle_info *out, lv_diag *diag)
{
    lv_lifecycle_service *st = (lv_lifecycle_service *)ctx;
    lv_cell_info ci;
    lv_lifecycle_event ev;
    lc_task_slot *t;
    lv_err err;

    if (st == NULL || st->configured == 0u) {
        return lc_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_LIFECYCLE_ARGS, __LINE__);
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || !lvmps_cell_id_valid(request->cell) ||
        !lvmps_op_id_valid(request->op) ||
        !lvmps_cell_id_valid(request->actor) ||
        !lc_evidence_valid(&request->evidence)) {
        return lc_task_arg_error(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return lc_task_arg_error(diag, __LINE__);
    }
    err = lc_cell_lookup_locked(st, &request->cell, &ci, diag, __LINE__);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (ci.state != (uint32_t)LV_CELL_READY) {
        pthread_mutex_unlock(&st->lock);
        return lc_task_phase_error(st, diag, LV_E_NOT_READY, __LINE__);
    }
    err = lvmps_cell_core_transition(st->cells, &request->cell,
                                     (uint32_t)LV_CELL_RUNNING);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return lc_task_phase_error(st, diag, LV_E_NOT_READY, __LINE__);
    }
    t = lc_task_find_locked(st, &request->cell);
    if (t != NULL) {
        lv_mono_time now;
        if (lc_now(&now) == LV_OK) {
            t->updated_at = now;
        }
    }
    lc_fill_event_locked(st, &ev, &request->cell,
                         (uint32_t)LV_LIFECYCLE_EVENT_ACTIVATED,
                         (uint32_t)LV_LIFECYCLE_EVENT_FLAG_NONE,
                         LV_REASON_NONE, request->op, &request->evidence, 0u,
                         0u, 0u);
    pthread_mutex_unlock(&st->lock);
    lc_dispatch_events(st, &ev, 1u);
    if (out != NULL) {
        return lc_op_get_info(ctx, request->cell, out, diag);
    }
    lc_diag_ok(diag);
    return LV_OK;
}

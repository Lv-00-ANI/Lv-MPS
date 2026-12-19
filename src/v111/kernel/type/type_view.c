/* lv-MPS v1.11: compiled check views, revalidation, invalidation and the
 * fast CHECK gate hook of kplug.type_system (M2).
 *
 * Views are derived, versioned, content-hashed cache entries over a type
 * version, its bound checker, the checker dependency closure, the model
 * identity, the root identity and the CIC evidence triple. The type record
 * and checker registry remain authoritative. The gate hook only uses a VALID
 * view; STALE/INVALID views fail closed (E_CONSTRAINT_CHANGED or the stored
 * precise binding/CIC failure).
 */
#include "internal/type/type_state.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------- view helpers */

static const char *const k_view_component = LVMPS_TYPE_PLUGIN_ID;

static void view_diag(lv_diag *diag, lv_err err, lv_reason reason,
                      uint32_t budget_kind, const char *detail, uint32_t line)
{
    if (diag == NULL) {
        return;
    }
    memset(diag, 0, sizeof(*diag));
    diag->status = err;
    diag->reason = reason;
    diag->budget_kind = budget_kind;
    diag->component = k_view_component;
    diag->component_version = LVMPS_TYPE_PLUGIN_VERSION;
    diag->detail = detail;
    diag->location = "kplug.type_system.view";
    diag->line = line;
}

static lv_err view_fail(lv_diag *diag, lv_err err, lv_reason reason,
                        uint32_t budget_kind, const char *detail,
                        uint32_t line)
{
    view_diag(diag, err, reason, budget_kind, detail, line);
    return err;
}

static lv_reason view_reason_or(lv_reason primary, lv_reason fallback)
{
    if ((uint32_t)primary >= 1u &&
        (uint32_t)primary <= (uint32_t)LV_REASON_SLOW_PATH_DISALLOWED) {
        return primary;
    }
    return fallback;
}

static int view_state_valid(uint32_t st)
{
    return st == (uint32_t)LV_CHECK_VIEW_VALID ||
           st == (uint32_t)LV_CHECK_VIEW_STALE ||
           st == (uint32_t)LV_CHECK_VIEW_INVALID;
}

void ts_view_rebind(ts_view_slot *v)
{
    lv_check_view_info *info = &v->info;
    memset(info, 0, sizeof(*info));
    info->struct_size = (uint32_t)sizeof(*info);
    info->view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
    info->representation = LVMPS_CHECK_VIEW_REPR_V1;
    info->state = atomic_load_explicit(&v->state, memory_order_acquire);
    info->view_id = v->view_id;
    info->view_version = v->view_version;
    info->view_epoch = v->view_epoch;
    info->type_id = v->type_id;
    info->type_version = v->type_version;
    info->type_content_hash = v->type_content_hash;
    info->checker_id = v->checker_id;
    info->checker_id_hash = v->checker_id_hash;
    info->checker_version = v->checker_version;
    info->path_class = v->path_class;
    info->checker_content_hash = v->checker_content_hash;
    info->budget = v->budget;
    info->model_content_hash = v->model_content_hash;
    info->model_format = v->model_format;
    info->model_encoding_version = v->model_encoding_version;
    info->closure_hash = v->closure_hash;
    info->closure_count = v->closure_count;
    info->root_depth = v->root_depth;
    info->root_type_id = v->root_type_id;
    info->root_type_version = v->root_type_version;
    info->root_checker_id = v->root_checker_id;
    info->root_checker_version = v->root_checker_version;
    info->cic_evidence_kind = v->cic_evidence_kind;
    info->cic_evidence_version = v->cic_evidence_version;
    info->stale_reason =
        atomic_load_explicit(&v->stale_reason, memory_order_acquire);
    info->cic_evidence_digest = v->cic_evidence_digest;
    info->content_hash = v->content_hash;
    info->created_generation = v->created_generation;
    info->validated_generation = v->validated_generation;
}

void ts_view_copy_info(const ts_view_slot *v, lv_check_view_info *out)
{
    if (out == NULL) {
        return;
    }
    *out = v->info;
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = atomic_load_explicit((_Atomic uint32_t *)&v->state,
                                      memory_order_acquire);
    out->stale_reason =
        atomic_load_explicit((_Atomic uint32_t *)&v->stale_reason,
                             memory_order_acquire);
}

ts_view_slot *ts_find_view_by_id_locked(ts_state *state, uint64_t view_id)
{
    uint32_t i;
    for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
        ts_view_slot *v = &state->views[i];
        if (atomic_load_explicit(&v->used, memory_order_acquire) != 0u &&
            v->view_id == view_id) {
            return v;
        }
    }
    return NULL;
}

ts_view_slot *ts_find_latest_view_locked(ts_state *state, uint64_t type_id,
                                         uint64_t type_version)
{
    ts_view_slot *best = NULL;
    uint32_t i;
    for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
        ts_view_slot *v = &state->views[i];
        if (atomic_load_explicit(&v->used, memory_order_acquire) == 0u ||
            v->type_id != type_id || v->type_version != type_version) {
            continue;
        }
        if (best == NULL || v->view_version > best->view_version) {
            best = v;
        }
    }
    return best;
}

/* -------------------------------------------------------- closure build */

typedef struct ts_closure_entry {
    uint32_t index;
    uint64_t id_hash;
    uint32_t version;
    uint64_t content_hash;
    const char *id;
} ts_closure_entry;

static int ts_closure_has(const ts_closure_entry *e, uint32_t n,
                          uint32_t index)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (e[i].index == index) {
            return 1;
        }
    }
    return 0;
}

/* Collect the bound checker plus transitive dependencies using the resolved
 * dependency indices fixed at registration. Returns LV_OK or a binding error. */
static lv_err ts_view_closure_locked(ts_state *state,
                                     const ts_type_slot *tslot,
                                     ts_closure_entry *entries,
                                     uint32_t *out_count, lv_diag *diag)
{
    ts_checker_slot *bound;
    ts_closure_entry queue[TS_REACH_MAX];
    uint32_t head = 0u;
    uint32_t tail = 0u;
    uint32_t i;
    uint32_t j;

    if (tslot->checker_index >= (uint32_t)TS_MAX_CHECKERS) {
        return view_fail(diag, LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                         0u, LVMPS_DETAIL_VIEW_CHECKER_MISSING, __LINE__);
    }
    bound = &state->checkers[tslot->checker_index];
    if (atomic_load_explicit(&bound->used, memory_order_acquire) == 0u ||
        bound->ops_copy.check == NULL) {
        return view_fail(diag, LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                         0u, LVMPS_DETAIL_VIEW_CHECKER_MISSING, __LINE__);
    }
    if (bound->rooted == 0u || bound->root_type_id != tslot->root_type_id ||
        bound->root_type_version != tslot->root_type_version ||
        bound->root_checker_id_hash != tslot->root_checker_id_hash ||
        bound->root_checker_version != tslot->root_checker_version) {
        return view_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                         0u, LVMPS_DETAIL_VIEW_BINDING, __LINE__);
    }

    queue[tail].index = (uint32_t)tslot->checker_index;
    queue[tail].id = bound->checker_id;
    queue[tail].id_hash = bound->rec.checker_id_hash;
    queue[tail].version = bound->rec.checker_version;
    queue[tail].content_hash = bound->rec.content_hash;
    tail += 1u;

    while (head < tail) {
        ts_checker_slot *cs = &state->checkers[queue[head].index];
        uint32_t dep_count = cs->rec.dependency_count;
        for (i = 0u; i < dep_count; ++i) {
            uint32_t idx = cs->dep_resolved_index[i];
            ts_checker_slot *dep;
            if (idx >= (uint32_t)TS_MAX_CHECKERS) {
                return view_fail(diag, LV_E_UNJUDGED,
                                 LV_REASON_CHECKER_UNAVAILABLE, 0u,
                                 LVMPS_DETAIL_VIEW_CHECKER_MISSING, __LINE__);
            }
            dep = &state->checkers[idx];
            if (atomic_load_explicit(&dep->used, memory_order_acquire) == 0u ||
                dep->ops_copy.check == NULL) {
                return view_fail(diag, LV_E_UNJUDGED,
                                 LV_REASON_CHECKER_UNAVAILABLE, 0u,
                                 LVMPS_DETAIL_VIEW_CHECKER_MISSING, __LINE__);
            }
            if (strcmp(dep->checker_id, cs->deps[i].checker_id) != 0 ||
                dep->rec.checker_version < cs->deps[i].min_version ||
                dep->rec.checker_id_hash != cs->deps[i].checker_id_hash) {
                return view_fail(diag, LV_E_OUT_OF_SCOPE,
                                 LV_REASON_MISSING_COVERAGE, 0u,
                                 LVMPS_DETAIL_VIEW_BINDING, __LINE__);
            }
            if (dep->rooted == 0u ||
                dep->root_type_id != tslot->root_type_id ||
                dep->root_type_version != tslot->root_type_version ||
                dep->root_checker_id_hash != tslot->root_checker_id_hash ||
                dep->root_checker_version != tslot->root_checker_version) {
                return view_fail(diag, LV_E_OUT_OF_SCOPE,
                                 LV_REASON_MISSING_COVERAGE, 0u,
                                 LVMPS_DETAIL_VIEW_BINDING, __LINE__);
            }
            if (ts_closure_has(queue, tail, idx)) {
                continue;
            }
            if (tail >= (uint32_t)TS_REACH_MAX) {
                return view_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, 0u,
                                 LVMPS_DETAIL_VIEW_CAPACITY, __LINE__);
            }
            queue[tail].index = idx;
            queue[tail].id = dep->checker_id;
            queue[tail].id_hash = dep->rec.checker_id_hash;
            queue[tail].version = dep->rec.checker_version;
            queue[tail].content_hash = dep->rec.content_hash;
            tail += 1u;
        }
        head += 1u;
    }

    /* Sort ascending by (checker_id byte order, checker_version). */
    for (i = 0u; i < tail; ++i) {
        entries[i] = queue[i];
    }
    for (i = 1u; i < tail; ++i) {
        ts_closure_entry key = entries[i];
        j = i;
        while (j > 0u) {
            int cmp = strcmp(entries[j - 1u].id, key.id);
            if (cmp < 0 || (cmp == 0 && entries[j - 1u].version <= key.version)) {
                break;
            }
            entries[j] = entries[j - 1u];
            --j;
        }
        entries[j] = key;
    }
    *out_count = tail;
    return LV_OK;
}

static uint64_t ts_view_content_hash(const ts_view_slot *v)
{
    ts_hash x;
    x.h = UINT64_C(14695981039346656037);
    ts_hash_u32(&x, (uint32_t)LVMPS_CHECK_VIEW_FORMAT_V1);
    ts_hash_u32(&x, (uint32_t)LVMPS_CHECK_VIEW_REPR_V1);
    ts_hash_u64(&x, v->type_id);
    ts_hash_u64(&x, v->type_version);
    ts_hash_u64(&x, v->type_content_hash);
    ts_hash_str(&x, v->checker_id);
    ts_hash_u64(&x, v->checker_id_hash);
    ts_hash_u32(&x, v->checker_version);
    ts_hash_u32(&x, v->path_class);
    ts_hash_u64(&x, v->checker_content_hash);
    ts_hash_u64(&x, v->budget.steps);
    ts_hash_u64(&x, v->budget.bytes);
    ts_hash_u32(&x, v->budget.depth);
    ts_hash_u32(&x, v->budget.reserved);
    ts_hash_u64(&x, v->model_content_hash);
    ts_hash_u32(&x, v->model_format);
    ts_hash_u32(&x, v->model_encoding_version);
    ts_hash_u64(&x, v->closure_hash);
    ts_hash_u32(&x, v->closure_count);
    ts_hash_u32(&x, v->root_depth);
    ts_hash_u64(&x, v->root_type_id);
    ts_hash_u64(&x, v->root_type_version);
    ts_hash_str(&x, v->root_checker_id);
    ts_hash_u32(&x, v->root_checker_version);
    ts_hash_u32(&x, v->cic_evidence_kind);
    ts_hash_u32(&x, v->cic_evidence_version);
    ts_hash_u64(&x, v->cic_evidence_digest);
    return x.h == 0u ? UINT64_C(1) : x.h;
}

/* Prepare a view record from authoritative registry state and the given CIC
 * evidence triple. Does not assign view ids/epochs and does not publish. */
lv_err ts_view_prepare_locked(ts_state *state, const ts_type_slot *tslot,
                              uint32_t ev_kind, uint32_t ev_version,
                              uint64_t ev_digest, ts_view_slot *tmp,
                              lv_diag *diag)
{
    ts_checker_slot *cs;
    ts_closure_entry entries[TS_REACH_MAX];
    uint32_t count = 0u;
    uint32_t i;
    ts_hash ch;
    lv_err err;

    if (state == NULL || tslot == NULL || tmp == NULL) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    memset(tmp, 0, sizeof(*tmp));
    err = ts_view_closure_locked(state, tslot, entries, &count, diag);
    if (err != LV_OK) {
        return err;
    }
    cs = &state->checkers[tslot->checker_index];
    if (strcmp(cs->checker_id, tslot->binding.checker_id) != 0 ||
        cs->rec.checker_version != tslot->binding.checker_version ||
        cs->rec.checker_id_hash != tslot->binding.checker_id_hash ||
        cs->rec.content_hash != tslot->binding.content_hash ||
        cs->rec.path_class != tslot->binding.path_class ||
        cs->rec.budget.steps != tslot->binding.budget.steps ||
        cs->rec.budget.bytes != tslot->binding.budget.bytes ||
        cs->rec.budget.depth != tslot->binding.budget.depth ||
        cs->rec.dependency_count != tslot->binding.dependency_count) {
        return view_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                         0u, LVMPS_DETAIL_VIEW_BINDING, __LINE__);
    }

    if (ev_kind != (uint32_t)LV_EVIDENCE_CIC) {
        ev_kind = (uint32_t)LV_EVIDENCE_CIC;
        if (ev_version == 0u) {
            ev_version = (uint32_t)LVMPS_CIC_EVIDENCE_VERSION;
        }
        if (ev_digest == 0u) {
            ev_digest = tslot->rec.model.content_hash != 0u
                            ? tslot->rec.model.content_hash
                            : 1u;
        }
    }

    tmp->type_id = tslot->type_id;
    tmp->type_version = tslot->type_version;
    tmp->type_content_hash = tslot->content_hash;
    tmp->checker_index = tslot->checker_index;
    ts_copy_str(tmp->checker_id, sizeof(tmp->checker_id), cs->checker_id);
    tmp->checker_id_hash = cs->rec.checker_id_hash;
    tmp->checker_version = cs->rec.checker_version;
    tmp->path_class = cs->rec.path_class;
    tmp->checker_content_hash = cs->rec.content_hash;
    tmp->budget = cs->rec.budget;
    tmp->budget.reserved = 0u;
    tmp->model_content_hash = tslot->rec.model.content_hash;
    tmp->model_format = tslot->rec.model.format;
    tmp->model_encoding_version = tslot->rec.model.encoding_version;
    tmp->closure_count = count;
    tmp->root_depth = tslot->depth;
    tmp->root_type_id = tslot->root_type_id;
    tmp->root_type_version = tslot->root_type_version;
    ts_copy_str(tmp->root_checker_id, sizeof(tmp->root_checker_id),
                cs->root_checker_id);
    tmp->root_checker_version = tslot->root_checker_version;
    tmp->cic_evidence_kind = ev_kind;
    tmp->cic_evidence_version = ev_version;
    tmp->cic_evidence_digest = ev_digest;

    ch.h = UINT64_C(14695981039346656037);
    for (i = 0u; i < count; ++i) {
        ts_hash_str(&ch, entries[i].id);
        ts_hash_u64(&ch, entries[i].id_hash);
        ts_hash_u32(&ch, entries[i].version);
        ts_hash_u64(&ch, entries[i].content_hash);
    }
    tmp->closure_hash = ch.h == 0u ? UINT64_C(1) : ch.h;

    view_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    tmp->content_hash = ts_view_content_hash(tmp);

    /* Fill the public descriptor; view_id/version/epoch/state are assigned by
     * the publisher. */
    tmp->info.struct_size = (uint32_t)sizeof(tmp->info);
    tmp->info.view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
    tmp->info.representation = LVMPS_CHECK_VIEW_REPR_V1;
    tmp->info.state = (uint32_t)LV_CHECK_VIEW_VALID;
    tmp->info.type_id = tmp->type_id;
    tmp->info.type_version = tmp->type_version;
    tmp->info.type_content_hash = tmp->type_content_hash;
    tmp->info.checker_id = tmp->checker_id;
    tmp->info.checker_id_hash = tmp->checker_id_hash;
    tmp->info.checker_version = tmp->checker_version;
    tmp->info.path_class = tmp->path_class;
    tmp->info.checker_content_hash = tmp->checker_content_hash;
    tmp->info.budget = tmp->budget;
    tmp->info.model_content_hash = tmp->model_content_hash;
    tmp->info.model_format = tmp->model_format;
    tmp->info.model_encoding_version = tmp->model_encoding_version;
    tmp->info.closure_hash = tmp->closure_hash;
    tmp->info.closure_count = tmp->closure_count;
    tmp->info.root_depth = tmp->root_depth;
    tmp->info.root_type_id = tmp->root_type_id;
    tmp->info.root_type_version = tmp->root_type_version;
    tmp->info.root_checker_id = tmp->root_checker_id;
    tmp->info.root_checker_version = tmp->root_checker_version;
    tmp->info.cic_evidence_kind = tmp->cic_evidence_kind;
    tmp->info.cic_evidence_version = tmp->cic_evidence_version;
    tmp->info.cic_evidence_digest = tmp->cic_evidence_digest;
    tmp->info.content_hash = tmp->content_hash;
    return LV_OK;
}

static void view_mark_stale(ts_view_slot *v, lv_reason reason)
{
    atomic_store_explicit(&v->stale_reason, (uint32_t)reason,
                          memory_order_release);
    atomic_store_explicit(&v->state, (uint32_t)LV_CHECK_VIEW_STALE,
                          memory_order_release);
}

static void view_mark_invalid(ts_view_slot *v, lv_err status, lv_reason reason,
                              uint32_t budget_kind)
{
    v->failure_status = status;
    v->failure_reason = reason;
    v->failure_budget_kind = budget_kind;
    atomic_store_explicit(&v->stale_reason, (uint32_t)reason,
                          memory_order_release);
    atomic_store_explicit(&v->state, (uint32_t)LV_CHECK_VIEW_INVALID,
                          memory_order_release);
}

lv_err ts_view_publish_locked(ts_state *state, ts_type_slot *tslot,
                              uint32_t ev_kind, uint32_t ev_version,
                              uint64_t ev_digest, ts_view_slot **out_view,
                              lv_diag *diag)
{
    ts_view_slot tmp;
    ts_view_slot *slot;
    ts_view_slot *prev;
    uint32_t i;
    uint32_t idx = (uint32_t)TS_MAX_VIEWS;
    lv_err err;
    uint64_t gen;

    for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
        if (atomic_load_explicit(&state->views[i].used,
                                 memory_order_acquire) == 0u) {
            idx = i;
            break;
        }
    }
    if (idx == (uint32_t)TS_MAX_VIEWS) {
        return view_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, 0u,
                         LVMPS_DETAIL_VIEW_CAPACITY, __LINE__);
    }
    err = ts_view_prepare_locked(state, tslot, ev_kind, ev_version, ev_digest,
                                 &tmp, diag);
    if (err != LV_OK) {
        return err;
    }
    gen = atomic_load_explicit(&state->generation, memory_order_acquire);
    state->next_view_id += 1u;
    state->next_view_version += 1u;
    state->view_epoch += 1u;
    tmp.view_id = state->next_view_id;
    tmp.view_version = state->next_view_version;
    tmp.view_epoch = state->view_epoch;
    tmp.created_generation = gen;
    tmp.validated_generation = gen;
    atomic_store_explicit(&tmp.stale_reason, (uint32_t)LV_REASON_NONE,
                          memory_order_relaxed);
    atomic_store_explicit(&tmp.state, (uint32_t)LV_CHECK_VIEW_VALID,
                          memory_order_relaxed);
    tmp.used = 0u;

    /* A previous VALID view for the same (type, version) becomes STALE. */
    prev = ts_find_latest_view_locked(state, tslot->type_id,
                                      tslot->type_version);
    if (prev != NULL &&
        atomic_load_explicit(&prev->state, memory_order_acquire) ==
            (uint32_t)LV_CHECK_VIEW_VALID) {
        view_mark_stale(prev, LV_REASON_VERSION_MISMATCH);
    }

    slot = &state->views[idx];
    *slot = tmp;
    slot->used = 0u;
    atomic_store_explicit(&slot->state, (uint32_t)LV_CHECK_VIEW_VALID,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->stale_reason, (uint32_t)LV_REASON_NONE,
                          memory_order_relaxed);
    ts_view_rebind(slot);
    atomic_store_explicit(&slot->used, 1u, memory_order_release);
    atomic_fetch_add(&state->view_compiles, 1u);
    if (out_view != NULL) {
        *out_view = slot;
    }
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

/* ------------------------------------------------------ gate CHECK hook */

static void hook_fail(lv_hook_decision *out, lv_err status, lv_reason reason,
                      uint32_t budget_kind, const char *detail)
{
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = status;
    out->reason = reason;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_NONE;
    out->diag.status = status;
    out->diag.reason = reason;
    out->diag.budget_kind = budget_kind;
    out->diag.component = k_view_component;
    out->diag.component_version = LVMPS_TYPE_PLUGIN_VERSION;
    out->diag.detail = detail;
    out->diag.location = "type_check_evaluate";
}

static int hook_evidence_valid(const lv_evidence *ev)
{
    if (ev->kind > (uint32_t)LV_EVIDENCE_DISPOSAL) {
        return 0;
    }
    if (ev->len > 0u && ev->data == NULL) {
        return 0;
    }
    return 1;
}

static const ts_view_slot *hook_find_view(const ts_state *state,
                                          uint64_t type_id,
                                          uint64_t type_version)
{
    const ts_view_slot *best = NULL;
    uint32_t i;
    for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
        const ts_view_slot *v = &state->views[i];
        if (atomic_load_explicit((_Atomic uint32_t *)&v->used,
                                 memory_order_acquire) == 0u ||
            v->type_id != type_id || v->type_version != type_version) {
            continue;
        }
        if (best == NULL || v->view_version > best->view_version) {
            best = v;
        }
    }
    return best;
}

lv_err ts_type_check_evaluate(void *ctx, const lv_gate_request *request,
                              lv_hook_decision *out)
{
    ts_state *state = (ts_state *)ctx;
    const ts_type_slot *tslot = NULL;
    const ts_view_slot *view;
    const ts_checker_slot *cs;
    const lv_checker_ops *ops;
    lv_checker_query query;
    lv_verdict verdict;
    lv_err cret;
    lv_tri tri;
    lv_err status;
    lv_reason reason;
    uint32_t budget_kind;
    uint32_t tag;
    uint64_t version;
    uint32_t vstate;
    uint32_t i;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    hook_fail(out, LV_E_UNJUDGED, LV_REASON_UNDECIDABLE, 0u,
              "type check cannot judge");
    if (state == NULL || request == NULL) {
        out->status = LV_E_INTERNAL;
        out->reason = LV_REASON_INTERNAL;
        return LV_OK;
    }
    if (atomic_load_explicit(&state->active, memory_order_acquire) == 0u ||
        atomic_load_explicit(&state->sealed, memory_order_acquire) == 0u) {
        hook_fail(out, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                  "type root is not sealed");
        return LV_OK;
    }
    tag = request->target_type != 0u ? request->target_type
                                     : request->target.type;
    version = request->versions.type_version;
    if (tag == 0u || version == 0u) {
        hook_fail(out, LV_E_UNJUDGED, LV_REASON_MISSING_COVERAGE, 0u,
                  "request carries no type tag or type version");
        return LV_OK;
    }
    /* Lock-free immutable-slot scan (fast path: no allocation, no lock, no
     * syscall). */
    for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
        const ts_type_slot *cand = &state->types[i];
        if (atomic_load_explicit((_Atomic uint32_t *)&cand->used,
                                 memory_order_acquire) != 0u &&
            cand->handle_type_tag == tag && cand->type_version == version) {
            tslot = cand;
            break;
        }
    }
    if (tslot == NULL) {
        hook_fail(out, LV_E_UNJUDGED, LV_REASON_MISSING_COVERAGE, 0u,
                  "no registered type for the request tag/version");
        return LV_OK;
    }
    view = hook_find_view(state, tslot->type_id, tslot->type_version);
    if (view == NULL) {
        atomic_fetch_add(&state->view_state_rejects, 1u);
        hook_fail(out, LV_E_CONSTRAINT_CHANGED, LV_REASON_VERSION_MISMATCH,
                  0u, LVMPS_DETAIL_VIEW_STALE);
        return LV_OK;
    }
    vstate = atomic_load_explicit((_Atomic uint32_t *)&view->state,
                                  memory_order_acquire);
    if (vstate != (uint32_t)LV_CHECK_VIEW_VALID) {
        atomic_fetch_add(&state->view_state_rejects, 1u);
        if (vstate == (uint32_t)LV_CHECK_VIEW_INVALID &&
            view->failure_status != LV_OK) {
            lv_reason fr = view_reason_or(view->failure_reason,
                                          LV_REASON_VERSION_MISMATCH);
            hook_fail(out, view->failure_status, fr,
                      view->failure_budget_kind, LVMPS_DETAIL_VIEW_INVALID);
        } else {
            lv_reason sr = (lv_reason)atomic_load_explicit(
                (_Atomic uint32_t *)&view->stale_reason,
                memory_order_acquire);
            hook_fail(out, LV_E_CONSTRAINT_CHANGED,
                      view_reason_or(sr, LV_REASON_VERSION_MISMATCH), 0u,
                      vstate == (uint32_t)LV_CHECK_VIEW_STALE
                          ? LVMPS_DETAIL_VIEW_STALE
                          : LVMPS_DETAIL_VIEW_INVALID);
        }
        return LV_OK;
    }
    if (view->checker_index >= (uint32_t)TS_MAX_CHECKERS) {
        hook_fail(out, LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE, 0u,
                  LVMPS_DETAIL_VIEW_INVALID);
        return LV_OK;
    }
    cs = &state->checkers[view->checker_index];
    if (atomic_load_explicit((_Atomic uint32_t *)&cs->used,
                             memory_order_acquire) == 0u ||
        cs->ops_copy.check == NULL ||
        strcmp(cs->checker_id, view->checker_id) != 0 ||
        cs->rec.checker_version != view->checker_version ||
        cs->rec.content_hash != view->checker_content_hash) {
        hook_fail(out, LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE, 0u,
                  LVMPS_DETAIL_VIEW_INVALID);
        return LV_OK;
    }
    ops = &cs->ops_copy;

    memset(&query, 0, sizeof(query));
    query.op = request->op;
    query.subject = request->actor;
    query.type_id = view->type_id;
    query.type_version = view->type_version;
    query.content_hash = view->type_content_hash;
    query.target = request->target;
    query.mode = request->mode;
    query.facts_codec = 0u;
    query.facts.ptr = NULL;
    query.facts.len = 0u;
    query.view_epoch = request->versions.view_epoch;
    query.budget = view->budget;
    query.flags = 0u;
    query.reserved = 0u;

    memset(&verdict, 0, sizeof(verdict));
    verdict.verdict = LV_TRI_UNDECIDABLE;
    verdict.status = LV_E_INTERNAL;
    verdict.reason = LV_REASON_INTERNAL;
    cret = ops->check(ops->ctx, &query, &verdict);

    budget_kind = verdict.diag.budget_kind;
    tri = verdict.verdict;
    status = verdict.status;
    reason = ts_pick_reason(verdict.reason,
                            ts_pick_reason(verdict.diag.reason,
                                           LV_REASON_UNDECIDABLE));
    hook_fail(out, LV_E_UNJUDGED, reason, budget_kind, NULL);

    if (cret != LV_OK) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->status = cret;
        out->reason = ts_pick_reason(verdict.reason,
                                     ts_pick_reason(verdict.diag.reason,
                                                    LV_REASON_CHECKER_FAILED));
        out->diag.detail = verdict.diag.detail != NULL
                               ? verdict.diag.detail
                               : "checker returned an error";
        return LV_OK;
    }
    if (status != LV_OK) {
        out->verdict = (tri == LV_TRI_PROBLEM) ? LV_TRI_PROBLEM
                                               : LV_TRI_UNDECIDABLE;
        out->status = status;
        out->reason = ts_pick_reason(verdict.reason,
                                     ts_pick_reason(verdict.diag.reason,
                                                    LV_REASON_CHECKER_FAILED));
        out->diag.detail = verdict.diag.detail;
        return LV_OK;
    }
    if (tri == LV_TRI_LEGAL) {
        out->verdict = LV_TRI_LEGAL;
        out->status = LV_OK;
        out->reason = LV_REASON_NONE;
    } else if (tri == LV_TRI_PROBLEM) {
        out->verdict = LV_TRI_PROBLEM;
        out->status = LV_OK;
        out->reason = ts_pick_reason(verdict.reason,
                                     ts_pick_reason(verdict.diag.reason,
                                                    LV_REASON_OUT_OF_SCOPE));
        out->diag.detail = verdict.diag.detail;
    } else if (tri == LV_TRI_UNDECIDABLE) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->status = LV_OK;
        out->reason = ts_pick_reason(verdict.reason,
                                     ts_pick_reason(verdict.diag.reason,
                                                    LV_REASON_UNDECIDABLE));
        out->diag.detail = verdict.diag.detail;
    } else {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->status = LV_E_UNJUDGED;
        out->reason = ts_pick_reason(verdict.reason, LV_REASON_UNDECIDABLE);
        out->diag.detail = "checker returned an invalid verdict";
    }
    out->diag.status = out->status;
    out->diag.reason = out->reason;
    out->diag.budget_kind = budget_kind;
    if (hook_evidence_valid(&verdict.evidence)) {
        out->evidence = verdict.evidence;
    } else {
        out->evidence.kind = (uint32_t)LV_EVIDENCE_NONE;
        out->evidence.data = NULL;
        out->evidence.len = 0u;
        out->evidence.digest = 0u;
    }
    return LV_OK;
}

/* ----------------------------------------------------- view public ops */

static lv_err view_check_spec(const lv_check_view_spec *spec, lv_diag *diag)
{
    if (spec == NULL || spec->struct_size != (uint32_t)sizeof(*spec) ||
        spec->flags != 0u || spec->reserved != 0u || spec->reserved2 != 0u ||
        spec->type_id == 0u || spec->type_version == 0u) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (spec->view_format != LVMPS_CHECK_VIEW_FORMAT_V1 ||
        spec->representation != LVMPS_CHECK_VIEW_REPR_V1) {
        return view_fail(diag, LV_E_TYPE_MISMATCH,
                         LV_REASON_VERSION_MISMATCH, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    return LV_OK;
}

lv_err ts_op_compile_check_view(void *ctx, const lv_check_view_spec *spec,
                                lv_check_view_info *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    ts_type_slot *tslot;
    ts_view_slot *latest;
    ts_view_slot tmp;
    ts_view_slot *newv = NULL;
    lv_cic_model_ref model;
    uint32_t ev_kind;
    uint32_t ev_version;
    uint64_t ev_digest;
    lv_err err;
    lv_diag jdiag;

    if (!ts_state_active(state)) {
        return view_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (out == NULL) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    err = view_check_spec(spec, diag);
    if (err != LV_OK) {
        return err;
    }

    if (pthread_mutex_lock(&state->lock) != 0) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    tslot = ts_find_type_locked(state, spec->type_id, spec->type_version);
    if (tslot == NULL) {
        pthread_mutex_unlock(&state->lock);
        return view_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                         0u, LVMPS_DETAIL_VIEW_UNKNOWN, __LINE__);
    }
    if (ts_type_is_retired_locked(state, spec->type_id, spec->type_version)) {
        pthread_mutex_unlock(&state->lock);
        return view_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                         LVMPS_DETAIL_RETIRE_RETIRED, __LINE__);
    }
    latest = ts_find_latest_view_locked(state, spec->type_id,
                                        spec->type_version);
    if (latest != NULL &&
        atomic_load_explicit(&latest->state, memory_order_acquire) ==
            (uint32_t)LV_CHECK_VIEW_VALID) {
        err = ts_view_prepare_locked(state, tslot, tslot->cic_ev_kind,
                                     tslot->cic_ev_version, tslot->cic_ev_digest,
                                     &tmp, diag);
        if (err != LV_OK) {
            pthread_mutex_unlock(&state->lock);
            return err;
        }
        if (tmp.content_hash == latest->content_hash) {
            atomic_fetch_add(&state->view_compile_hits, 1u);
            ts_view_copy_info(latest, out);
            pthread_mutex_unlock(&state->lock);
            ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
            return LV_OK;
        }
    }
    model.format = tslot->rec.model.format;
    model.encoding_version = tslot->rec.model.encoding_version;
    model.bytes = tslot->rec.model.bytes;
    model.len = tslot->rec.model.len;
    model.content_hash = tslot->rec.model.content_hash;
    pthread_mutex_unlock(&state->lock);

    memset(&jdiag, 0, sizeof(jdiag));
    err = ts_judge_model_ex(state, &model, &ev_kind, &ev_version, &ev_digest,
                            &jdiag);
    if (err != LV_OK) {
        lv_reason jr = view_reason_or(jdiag.reason, LV_REASON_UNDECIDABLE);
        if (err == LV_E_TYPE_MISMATCH) {
            if (diag != NULL) {
                ts_diag(diag, err, jr, jdiag.budget_kind,
                        LVMPS_DETAIL_VIEW_CIC_PROBLEM, __LINE__);
            }
        } else {
            if (diag != NULL) {
                ts_diag(diag, err, jr, jdiag.budget_kind,
                        LVMPS_DETAIL_VIEW_CIC_UNDECIDABLE, __LINE__);
            }
        }
        return err;
    }

    if (pthread_mutex_lock(&state->lock) != 0) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    tslot = ts_find_type_locked(state, spec->type_id, spec->type_version);
    if (tslot == NULL) {
        pthread_mutex_unlock(&state->lock);
        return view_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                         0u, LVMPS_DETAIL_VIEW_UNKNOWN, __LINE__);
    }
    if (ts_type_is_retired_locked(state, spec->type_id, spec->type_version)) {
        pthread_mutex_unlock(&state->lock);
        return view_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                         LVMPS_DETAIL_RETIRE_RETIRED, __LINE__);
    }
    latest = ts_find_latest_view_locked(state, spec->type_id,
                                        spec->type_version);
    if (latest != NULL &&
        atomic_load_explicit(&latest->state, memory_order_acquire) ==
            (uint32_t)LV_CHECK_VIEW_VALID &&
        latest->cic_evidence_kind == ev_kind &&
        latest->cic_evidence_version == ev_version &&
        latest->cic_evidence_digest == ev_digest) {
        atomic_fetch_add(&state->view_compile_hits, 1u);
        ts_view_copy_info(latest, out);
        pthread_mutex_unlock(&state->lock);
        ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
        return LV_OK;
    }
    err = ts_view_publish_locked(state, tslot, ev_kind, ev_version, ev_digest,
                                 &newv, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&state->lock);
        return err;
    }
    ts_view_copy_info(newv, out);
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

static lv_err view_check_filter(const lv_check_view_filter *filter,
                                lv_diag *diag)
{
    if (filter == NULL || filter->struct_size != (uint32_t)sizeof(*filter) ||
        filter->flags != 0u || filter->reserved != 0u) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (filter->target_state != 0u &&
        !view_state_valid(filter->target_state)) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    return LV_OK;
}

lv_err ts_op_get_check_view(void *ctx, const lv_check_view_filter *filter,
                            lv_check_view_info *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    ts_view_slot *v = NULL;

    if (!ts_state_active(state)) {
        return view_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (out == NULL) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (view_check_filter(filter, diag) != LV_OK) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (filter->view_id != 0u) {
        v = ts_find_view_by_id_locked(state, filter->view_id);
    } else if (filter->type_id != 0u) {
        uint64_t ver = filter->type_version;
        if (ver == 0u) {
            uint32_t i;
            ts_type_slot *cur = NULL;
            for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
                ts_type_slot *cand = &state->types[i];
                if (atomic_load_explicit(&cand->used, memory_order_acquire) != 0u &&
                    cand->type_id == filter->type_id &&
                    atomic_load_explicit(&cand->status,
                                         memory_order_acquire) ==
                        (uint32_t)LV_TYPE_STATUS_REGISTERED) {
                    cur = cand;
                    break;
                }
            }
            if (cur != NULL) {
                ver = cur->type_version;
            }
        }
        if (ver != 0u) {
            v = ts_find_latest_view_locked(state, filter->type_id, ver);
        }
    } else {
        uint32_t i;
        for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
            ts_view_slot *cand = &state->views[i];
            if (atomic_load_explicit(&cand->used, memory_order_acquire) == 0u) {
                continue;
            }
            if (v == NULL || cand->view_version > v->view_version) {
                v = cand;
            }
        }
    }
    if (v == NULL) {
        pthread_mutex_unlock(&state->lock);
        return view_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                         0u, LVMPS_DETAIL_VIEW_UNKNOWN, __LINE__);
    }
    ts_view_copy_info(v, out);
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

static int view_filter_matches(const lv_check_view_filter *f,
                               const ts_view_slot *v)
{
    if (f->view_id != 0u) {
        return v->view_id == f->view_id;
    }
    if (f->type_id != 0u) {
        if (v->type_id != f->type_id) {
            return 0;
        }
        if (f->type_version != 0u && v->type_version != f->type_version) {
            return 0;
        }
        return 1;
    }
    return 1;
}

lv_err ts_op_invalidate_check_views(void *ctx,
                                    const lv_check_view_filter *filter,
                                    lv_reason reason,
                                    lv_check_view_result *result,
                                    lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    uint32_t i;
    uint32_t matched = 0u;
    uint32_t invalidated = 0u;
    int changed = 0;

    if (!ts_state_active(state)) {
        return view_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (result == NULL || result->struct_size > (uint32_t)sizeof(*result) ||
        (result->struct_size != 0u &&
         result->struct_size != (uint32_t)sizeof(*result))) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (view_check_filter(filter, diag) != LV_OK) {
        return LV_E_INTERNAL;
    }
    if ((uint32_t)reason < (uint32_t)LV_REASON_OUT_OF_SCOPE ||
        (uint32_t)reason > (uint32_t)LV_REASON_SLOW_PATH_DISALLOWED) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
        ts_view_slot *v = &state->views[i];
        uint32_t st;
        if (atomic_load_explicit(&v->used, memory_order_acquire) == 0u ||
            !view_filter_matches(filter, v)) {
            continue;
        }
        matched += 1u;
        st = atomic_load_explicit(&v->state, memory_order_acquire);
        if (filter->target_state != 0u) {
            if (st != filter->target_state) {
                continue;
            }
        } else if (st != (uint32_t)LV_CHECK_VIEW_VALID) {
            continue;
        }
        {
            lv_reason old = (lv_reason)atomic_load_explicit(
                &v->stale_reason, memory_order_acquire);
            if (st != (uint32_t)LV_CHECK_VIEW_STALE || old != reason) {
                view_mark_stale(v, reason);
                invalidated += 1u;
                changed = 1;
            }
        }
    }
    if (changed) {
        state->view_epoch += 1u;
        atomic_fetch_add(&state->view_invalidations, (uint64_t)invalidated);
    }
    memset(result, 0, sizeof(*result));
    result->struct_size = (uint32_t)sizeof(*result);
    result->matched = matched;
    result->invalidated = invalidated;
    result->view_epoch = state->view_epoch;
    result->last_error = LV_OK;
    result->last_reason = (uint32_t)LV_REASON_NONE;
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

typedef struct ts_pair64 {
    uint64_t id;
    uint64_t ver;
} ts_pair64;

static int view_pair_add(ts_pair64 *pairs, uint32_t *n, uint64_t id,
                         uint64_t ver)
{
    uint32_t i;
    for (i = 0u; i < *n; ++i) {
        if (pairs[i].id == id && pairs[i].ver == ver) {
            return 1;
        }
    }
    if (*n >= (uint32_t)TS_MAX_TYPES) {
        return 0;
    }
    pairs[*n].id = id;
    pairs[*n].ver = ver;
    *n += 1u;
    return 1;
}

lv_err ts_op_revalidate_check_views(void *ctx,
                                    const lv_check_view_filter *filter,
                                    lv_check_view_result *result,
                                    lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    ts_pair64 pairs[TS_MAX_TYPES];
    uint32_t npairs = 0u;
    uint32_t i;
    uint32_t matched = 0u;
    uint32_t still_valid = 0u;
    uint32_t recompiled = 0u;
    uint32_t invalidated = 0u;
    uint32_t failed = 0u;
    lv_err last_error = LV_OK;
    uint32_t last_reason = (uint32_t)LV_REASON_NONE;

    if (!ts_state_active(state)) {
        return view_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (result == NULL ||
        (result->struct_size != 0u &&
         result->struct_size != (uint32_t)sizeof(*result))) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (view_check_filter(filter, diag) != LV_OK) {
        return LV_E_INTERNAL;
    }

    if (pthread_mutex_lock(&state->lock) != 0) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
        ts_view_slot *v = &state->views[i];
        if (atomic_load_explicit(&v->used, memory_order_acquire) == 0u ||
            !view_filter_matches(filter, v)) {
            continue;
        }
        if (!view_pair_add(pairs, &npairs, v->type_id, v->type_version)) {
            pthread_mutex_unlock(&state->lock);
            return view_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, 0u,
                             LVMPS_DETAIL_VIEW_CAPACITY, __LINE__);
        }
    }
    pthread_mutex_unlock(&state->lock);

    for (i = 0u; i < npairs; ++i) {
        ts_view_slot *latest = NULL;
        ts_type_slot *tslot = NULL;
        ts_view_slot tmp;
        lv_diag bdiag;
        lv_err berr = LV_OK;
        int binding_ok = 1;
        uint32_t old_ev_kind = 0u;
        uint32_t old_ev_version = 0u;
        uint64_t old_ev_digest = 0u;
        uint64_t old_content_hash = 0u;
        lv_cic_model_ref model;
        uint32_t new_kind = 0u;
        uint32_t new_version = 0u;
        uint64_t new_digest = 0u;
        lv_err jerr = LV_OK;
        lv_diag jdiag;

        memset(&tmp, 0, sizeof(tmp));
        memset(&bdiag, 0, sizeof(bdiag));
        memset(&jdiag, 0, sizeof(jdiag));
        memset(&model, 0, sizeof(model));

        if (pthread_mutex_lock(&state->lock) != 0) {
            break;
        }
        latest = ts_find_latest_view_locked(state, pairs[i].id, pairs[i].ver);
        if (latest == NULL) {
            pthread_mutex_unlock(&state->lock);
            continue;
        }
        matched += 1u;
        old_ev_kind = latest->cic_evidence_kind;
        old_ev_version = latest->cic_evidence_version;
        old_ev_digest = latest->cic_evidence_digest;
        old_content_hash = latest->content_hash;
        tslot = ts_find_type_locked(state, pairs[i].id, pairs[i].ver);
        if (tslot == NULL) {
            binding_ok = 0;
            berr = LV_E_OUT_OF_SCOPE;
            view_diag(&bdiag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                      0u, LVMPS_DETAIL_VIEW_UNKNOWN, __LINE__);
        } else if (ts_type_is_retired_locked(state, pairs[i].id,
                                             pairs[i].ver)) {
            binding_ok = 0;
            berr = LV_E_OUT_OF_SCOPE;
            view_diag(&bdiag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                      LVMPS_DETAIL_RETIRE_RETIRED, __LINE__);
        } else {
            model.format = tslot->rec.model.format;
            model.encoding_version = tslot->rec.model.encoding_version;
            model.bytes = tslot->rec.model.bytes;
            model.len = tslot->rec.model.len;
            model.content_hash = tslot->rec.model.content_hash;
            berr = ts_view_prepare_locked(state, tslot, old_ev_kind,
                                          old_ev_version, old_ev_digest,
                                          &tmp, &bdiag);
            if (berr != LV_OK) {
                binding_ok = 0;
            } else if (tmp.content_hash != old_content_hash) {
                /* Derived binding differs from the stored view; recompile. */
            }
        }
        pthread_mutex_unlock(&state->lock);

        if (binding_ok) {
            jerr = ts_judge_model_ex(state, &model, &new_kind, &new_version,
                                     &new_digest, &jdiag);
        }

        if (pthread_mutex_lock(&state->lock) != 0) {
            break;
        }
        latest = ts_find_latest_view_locked(state, pairs[i].id, pairs[i].ver);
        if (latest == NULL) {
            pthread_mutex_unlock(&state->lock);
            continue;
        }
        if (!binding_ok) {
            lv_reason br = view_reason_or(bdiag.reason,
                                          LV_REASON_MISSING_COVERAGE);
            view_mark_invalid(latest, berr, br, bdiag.budget_kind);
            failed += 1u;
            invalidated += 1u;
            atomic_fetch_add(&state->view_invalidations, 1u);
            state->view_epoch += 1u;
            last_error = berr;
            last_reason = (uint32_t)br;
            pthread_mutex_unlock(&state->lock);
            continue;
        }
        if (jerr != LV_OK) {
            lv_reason jr = view_reason_or(jdiag.reason,
                                          jerr == LV_E_TYPE_MISMATCH
                                              ? LV_REASON_TYPE_MISMATCH
                                              : LV_REASON_UNDECIDABLE);
            view_mark_invalid(latest, jerr, jr, jdiag.budget_kind);
            failed += 1u;
            invalidated += 1u;
            atomic_fetch_add(&state->view_invalidations, 1u);
            state->view_epoch += 1u;
            last_error = jerr;
            last_reason = (uint32_t)jr;
            pthread_mutex_unlock(&state->lock);
            continue;
        }
        /* Judgement LEGAL. Decide whether the latest view still matches the
         * current binding and evidence triple. */
        tslot = ts_find_type_locked(state, pairs[i].id, pairs[i].ver);
        if (tslot == NULL) {
            view_mark_invalid(latest, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MISSING_COVERAGE, 0u);
            failed += 1u;
            invalidated += 1u;
            atomic_fetch_add(&state->view_invalidations, 1u);
            state->view_epoch += 1u;
            last_error = LV_E_OUT_OF_SCOPE;
            last_reason = (uint32_t)LV_REASON_MISSING_COVERAGE;
            pthread_mutex_unlock(&state->lock);
            continue;
        }
        {
            int same = 0;
            int can_keep = (atomic_load_explicit(&latest->state,
                                                 memory_order_acquire) ==
                            (uint32_t)LV_CHECK_VIEW_VALID) &&
                           latest->cic_evidence_kind == new_kind &&
                           latest->cic_evidence_version == new_version &&
                           latest->cic_evidence_digest == new_digest;
            if (can_keep) {
                lv_diag pdiag;
                memset(&pdiag, 0, sizeof(pdiag));
                if (ts_view_prepare_locked(state, tslot, new_kind, new_version,
                                           new_digest, &tmp, &pdiag) == LV_OK &&
                    tmp.content_hash == latest->content_hash) {
                    same = 1;
                }
            }
            if (same) {
                still_valid += 1u;
                latest->validated_generation =
                    atomic_load_explicit(&state->generation,
                                         memory_order_acquire);
                pthread_mutex_unlock(&state->lock);
            } else {
                ts_view_slot *newv = NULL;
                lv_diag pdiag;
                lv_err perr;
                memset(&pdiag, 0, sizeof(pdiag));
                perr = ts_view_publish_locked(state, tslot, new_kind,
                                              new_version, new_digest, &newv,
                                              &pdiag);
                if (perr == LV_OK) {
                    recompiled += 1u;
                } else {
                    lv_reason pr = view_reason_or(pdiag.reason,
                                                  LV_REASON_UNDECIDABLE);
                    view_mark_invalid(latest, perr, pr, pdiag.budget_kind);
                    failed += 1u;
                    invalidated += 1u;
                    atomic_fetch_add(&state->view_invalidations, 1u);
                    state->view_epoch += 1u;
                    last_error = perr;
                    last_reason = (uint32_t)pr;
                }
                pthread_mutex_unlock(&state->lock);
            }
        }
    }

    if (pthread_mutex_lock(&state->lock) == 0) {
        atomic_fetch_add(&state->view_revalidations, (uint64_t)matched);
        atomic_fetch_add(&state->view_revalidate_ok, (uint64_t)still_valid);
        atomic_fetch_add(&state->view_recompiled, (uint64_t)recompiled);
        atomic_fetch_add(&state->view_revalidate_failed, (uint64_t)failed);
        memset(result, 0, sizeof(*result));
        result->struct_size = (uint32_t)sizeof(*result);
        result->matched = matched;
        result->still_valid = still_valid;
        result->recompiled = recompiled;
        result->invalidated = invalidated;
        result->failed = failed;
        result->view_epoch = state->view_epoch;
        result->last_error = last_error;
        result->last_reason = last_reason;
        pthread_mutex_unlock(&state->lock);
    }
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

lv_err ts_op_check_view_stats(void *ctx, lv_check_view_stats *out,
                              lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    uint32_t i;
    uint32_t valid = 0u;
    uint32_t stale = 0u;
    uint32_t invalid = 0u;
    uint32_t count = 0u;

    if (!ts_state_active(state)) {
        return view_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (out == NULL) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return view_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         LVMPS_DETAIL_VIEW_ARGS, __LINE__);
    }
    for (i = 0u; i < (uint32_t)TS_MAX_VIEWS; ++i) {
        ts_view_slot *v = &state->views[i];
        uint32_t st;
        if (atomic_load_explicit(&v->used, memory_order_acquire) == 0u) {
            continue;
        }
        count += 1u;
        st = atomic_load_explicit(&v->state, memory_order_acquire);
        if (st == (uint32_t)LV_CHECK_VIEW_VALID) {
            valid += 1u;
        } else if (st == (uint32_t)LV_CHECK_VIEW_STALE) {
            stale += 1u;
        } else {
            invalid += 1u;
        }
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->view_count = count;
    out->valid_views = valid;
    out->stale_views = stale;
    out->invalid_views = invalid;
    out->view_epoch = state->view_epoch;
    out->compiles = atomic_load_explicit(&state->view_compiles,
                                         memory_order_relaxed);
    out->compile_hits = atomic_load_explicit(&state->view_compile_hits,
                                             memory_order_relaxed);
    out->invalidations = atomic_load_explicit(&state->view_invalidations,
                                              memory_order_relaxed);
    out->revalidations = atomic_load_explicit(&state->view_revalidations,
                                              memory_order_relaxed);
    out->revalidate_ok = atomic_load_explicit(&state->view_revalidate_ok,
                                              memory_order_relaxed);
    out->recompiled = atomic_load_explicit(&state->view_recompiled,
                                           memory_order_relaxed);
    out->revalidate_failed =
        atomic_load_explicit(&state->view_revalidate_failed,
                             memory_order_relaxed);
    out->state_rejects = atomic_load_explicit(&state->view_state_rejects,
                                              memory_order_relaxed);
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

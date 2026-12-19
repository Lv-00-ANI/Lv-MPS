/* lv-MPS v1.11 mode service: Cell creation/mode, cross-mode check, fast gate
 * hook (M4). Implements kernel/modes.h cell_add/cell_mode/cross_check and the
 * fast gate hook registered by modes_service.c.
 *
 * The gate hook is bounded, allocation-free and syscall-free beyond the
 * lvmps_clock_mono() read: it scans the fixed grant table under seqlocks, never
 * takes the service mutex, never calls auth host/user plugin code and never
 * allocates. A restricted actor/target pair takes the local fast path (no grant
 * lookup). An unrestricted actor requires an ACTIVE current ModeGrant for its
 * Cell (CELL scope first, then its DOMAIN scope) and matching mode tags.
 */
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/kernel/plugin.h>

#include "../../internal/modes/modes_internal.h"
#include "modes_priv.h"

#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

static uint32_t modes_life_under_lock(lv_mode_state *st,
                                      const lv_cell_id *cell) {
    uint32_t state;
    if (pthread_mutex_lock(&st->lock) != 0) {
        return MODES_LIFE_STALE;
    }
    state = modes_lifecycle_state_locked(st, cell);
    (void)pthread_mutex_unlock(&st->lock);
    return state;
}

/* --------------------------------------------------------- cell mode eval */

lv_err modes_cell_eval(lv_mode_state *st, const lv_cell_id *cell,
                       const lv_mono_time *now_opt, lv_mode_check_result *out,
                       lv_diag *diag) {
    const char *loc = "lvmps_mode.cell_mode";
    lv_mono_time now;
    lv_cell_info info;
    lv_cell_id root;
    uint64_t domain;
    uint32_t life;
    lv_err err;
    modes_record_copy copy;
    lv_binding_validation val;
    bool found;
    uint32_t scope = 0u;

    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = (uint32_t)LV_BINDING_STATE_ABSENT;
    out->mode = (uint32_t)LV_MODE_RESTRICTED;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;

    if (!modes_state_usable(st) || cell == NULL ||
        !lvmps_cell_id_valid(*cell)) {
        out->status = LV_E_INTERNAL;
        out->reason = LV_REASON_INTERNAL;
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (now_opt != NULL) {
        if (now_opt->boot_generation == 0u) {
            out->status = LV_E_INTERNAL;
            out->reason = LV_REASON_INTERNAL;
            return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                              LVMPS_MODE_DETAIL_ARGS);
        }
        now = *now_opt;
    } else if (modes_now(&now) != LV_OK) {
        out->status = LV_E_INTERNAL;
        out->reason = LV_REASON_INTERNAL;
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }

    /* Lifecycle block: a stopped/stale/failed/destroyed Cell fails closed for
     * all mode checks even though grant history is retained. */
    life = modes_life_under_lock(st, cell);
    if (life != MODES_LIFE_NONE) {
        lv_err lerr = LV_OK;
        lv_reason lreason = LV_REASON_NONE;
        const char *ldetail = NULL;
        modes_lifecycle_error(life, &lerr, &lreason, &ldetail);
        out->state = (uint32_t)LV_BINDING_STATE_REVOKED;
        out->mode = (uint32_t)LV_MODE_RESTRICTED;
        out->status = lerr;
        out->reason = lreason;
        return modes_fail(diag, lerr, lreason, loc, ldetail);
    }

    err = modes_cell_context(st, cell, &info, &root);
    if (err != LV_OK) {
        out->status = LV_E_STALE_HANDLE;
        out->reason = LV_REASON_HANDLE_STALE;
        return modes_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, loc,
                          LVMPS_MODE_DETAIL_CELL_UNKNOWN);
    }
    domain = modes_cell_domain(st, cell, &root);

    memset(&copy, 0, sizeof(copy));
    found = modes_grant_lookup_cell_copy(st, cell, domain, &copy, &scope);
    if (found && copy.rec.u.mode.authority ==
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN) {
        bool invalidated = false;
        (void)modes_revalidate_one(st, &copy.rec.key,
                                   copy.rec.record_generation, &invalidated,
                                   NULL);
        if (invalidated) {
            memset(&copy, 0, sizeof(copy));
            found = modes_grant_lookup_cell_copy(st, cell, domain, &copy,
                                                 &scope);
        }
    }
    if (info.mode == (uint32_t)LV_MODE_RESTRICTED) {
        /* Restricted default: only a CELL-scope record naming this cell is an
         * inconsistency. A revoked/expired CELL record leaves the safe
         * restricted default; an ACTIVE one contradicts the Cell's mode tag. */
        if (found && scope == (uint32_t)LV_BINDING_SCOPE_CELL) {
            memset(&val, 0, sizeof(val));
            val.struct_size = (uint32_t)sizeof(val);
            if (lvmps_binding_validate(&copy.rec, &now, &val, NULL) != LV_OK) {
                out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
                out->status = LV_E_TYPE_MISMATCH;
                out->reason = LV_REASON_TYPE_MISMATCH;
                return modes_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH, loc,
                                  LVMPS_MODE_DETAIL_GRANT_CORRUPT);
            }
            if (val.state == (uint32_t)LV_BINDING_STATE_ACTIVE) {
                out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
                out->status = LV_E_TYPE_MISMATCH;
                out->reason = LV_REASON_TYPE_MISMATCH;
                return modes_fail(diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH, loc,
                                  LVMPS_MODE_DETAIL_GRANT_CORRUPT);
            }
        }
        return LV_OK; /* restricted/ABSENT */
    }
    if (info.mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        out->status = LV_E_TYPE_MISMATCH;
        out->reason = LV_REASON_TYPE_MISMATCH;
        return modes_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          loc, LVMPS_MODE_DETAIL_GRANT_CORRUPT);
    }

    /* Unrestricted Cell: an active current grant is required; a missing one
     * fails closed (never downgraded to restricted, never allowed). */
    if (!found) {
        out->status = LV_E_NOT_READY;
        out->reason = LV_REASON_AUTH_MISSING;
        return modes_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, loc,
                          LVMPS_MODE_DETAIL_GRANT_MISSING);
    }
    out->grant_generation = copy.rec.record_generation;
    out->grant_content_hash = copy.rec.content_hash;
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    if (lvmps_binding_validate(&copy.rec, &now, &val, NULL) != LV_OK) {
        out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        out->status = LV_E_TYPE_MISMATCH;
        out->reason = LV_REASON_TYPE_MISMATCH;
        return modes_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          loc, LVMPS_MODE_DETAIL_GRANT_CORRUPT);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_REVOKED) {
        out->state = (uint32_t)LV_BINDING_STATE_REVOKED;
        out->mode = (uint32_t)LV_MODE_RESTRICTED;
        out->status = LV_E_OUT_OF_SCOPE;
        out->reason = LV_REASON_MODE_VIOLATION;
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_GRANT_REVOKED);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
        (void)atomic_fetch_add_explicit(&st->grants_expired, 1u,
                                        memory_order_relaxed);
        out->state = (uint32_t)LV_BINDING_STATE_EXPIRED;
        out->mode = (uint32_t)LV_MODE_RESTRICTED;
        out->status = LV_E_LEASE_EXPIRED;
        out->reason = LV_REASON_LEASE_EXPIRED;
        return modes_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                          loc, LVMPS_MODE_DETAIL_GRANT_EXPIRED);
    }
    if (copy.rec.u.mode.mode != info.mode ||
        (scope == (uint32_t)LV_BINDING_SCOPE_CELL &&
         !modes_cell_id_eq(copy.rec.key.cell, *cell)) ||
        (scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN &&
         copy.rec.key.domain != domain)) {
        out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        out->mode = (uint32_t)LV_MODE_RESTRICTED;
        out->status = LV_E_TYPE_MISMATCH;
        out->reason = LV_REASON_TYPE_MISMATCH;
        return modes_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          loc, LVMPS_MODE_DETAIL_GRANT_CORRUPT);
    }
    out->state = (uint32_t)LV_BINDING_STATE_ACTIVE;
    out->mode = copy.rec.u.mode.mode;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

lv_err modes_cell_mode(void *ctx, const lv_cell_id *cell,
                       lv_mode_check_result *out, lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)ctx;
    if (!modes_state_usable(st) || cell == NULL || out == NULL) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "lvmps_mode.cell_mode", LVMPS_MODE_DETAIL_ARGS);
    }
    if (out->struct_size != (uint32_t)sizeof(*out) || out->flags != 0u) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "lvmps_mode.cell_mode", LVMPS_MODE_DETAIL_ARGS);
    }
    (void)atomic_fetch_add_explicit(&st->checks, 1u, memory_order_relaxed);
    return modes_cell_eval(st, cell, NULL, out, diag);
}

/* -------------------------------------------------------------- cell add */

static void modes_cell_err_diag(lv_diag *diag, lv_err err,
                                const char *loc) {
    lv_reason reason = LV_REASON_INTERNAL;
    const char *detail = LVMPS_MODE_DETAIL_ARGS;
    switch (err) {
    case LV_E_ARENA_FULL:
    case LV_E_POOL_FULL:
        reason = LV_REASON_CAPACITY;
        detail = LVMPS_MODE_DETAIL_CAPACITY;
        break;
    case LV_E_STALE_HANDLE:
        reason = LV_REASON_HANDLE_STALE;
        detail = LVMPS_MODE_DETAIL_CELL_UNKNOWN;
        break;
    case LV_E_DRAINING:
    case LV_E_DESTROYED:
    case LV_E_NOT_READY:
        reason = LV_REASON_NOT_READY;
        detail = LVMPS_MODE_DETAIL_GRANT_MISSING;
        break;
    case LV_E_OUT_OF_SCOPE:
        reason = LV_REASON_MODE_VIOLATION;
        detail = LVMPS_MODE_DETAIL_GRANT_SCOPE;
        break;
    default:
        reason = LV_REASON_INTERNAL;
        detail = LVMPS_MODE_DETAIL_ARGS;
        break;
    }
    (void)modes_fail(diag, err, reason, loc, detail);
}

lv_err modes_cell_add(void *ctx, lv_cell_core *cells, const lv_cell_spec *spec,
                      const lv_binding_key *grant_key,
                      uint64_t grant_generation, lv_cell_id *out_id,
                      lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)ctx;
    const char *loc = "lvmps_mode.cell_add";
    lv_err err;
    lv_mono_time now;
    bool parent_zero;
    lv_cell_info pinfo;
    lv_cell_id proot = {0u, 0u, 0u};
    uint64_t child_domain;
    modes_record_copy copy;
    lv_binding_validation val;

    if (!modes_state_usable(st) || cells == NULL || spec == NULL ||
        out_id == NULL) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (spec->max_inflight < 1u || spec->reserved != 0u ||
        !modes_mode_known(spec->mode)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (spec->mode == (uint32_t)LV_MODE_RESTRICTED) {
        if (grant_key != NULL || grant_generation != 0u) {
            return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                              LVMPS_MODE_DETAIL_ARGS);
        }
        /* Default restricted path: no grant needed. The internal entry keeps
         * the M0 parent/state/capacity rules while also allowing an
         * unrestricted parent to create a restricted (default) child; the
         * public lvmps_cell_core_add remains unchanged. */
        err = lvmps_cell_internal_add_ex(cells, spec,
                                         (uint32_t)LV_MODE_RESTRICTED, out_id);
        if (err != LV_OK) {
            modes_cell_err_diag(diag, err, loc);
            return err;
        }
        return LV_OK;
    }

    /* Unrestricted creation: an explicit DOMAIN-scope ModeGrant is required. */
    if (grant_key == NULL) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_GRANT_MISSING);
    }
    if (!modes_key_valid(grant_key)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (grant_key->scope != (uint32_t)LV_BINDING_SCOPE_DOMAIN) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_GRANT_SCOPE);
    }
    parent_zero = modes_cell_id_zero(spec->parent);
    if (!parent_zero) {
        if (!lvmps_cell_id_valid(spec->parent)) {
            return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                              LVMPS_MODE_DETAIL_ARGS);
        }
        err = modes_cell_context(st, &spec->parent, &pinfo, &proot);
        if (err != LV_OK) {
            if (err == LV_E_STALE_HANDLE) {
                return modes_fail(diag, LV_E_STALE_HANDLE,
                                  LV_REASON_HANDLE_STALE, loc,
                                  LVMPS_MODE_DETAIL_CELL_UNKNOWN);
            }
            modes_cell_err_diag(diag, err, loc);
            return err;
        }
        child_domain = modes_root_owned_domain(st, &proot);
        if (grant_key->realm != spec->parent.realm) {
            return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_GRANT_SCOPE);
        }
    } else {
        /* Creating a root Cell: the DOMAIN-scope grant names the new domain
         * (non-zero; enforced by modes_key_valid). The root becomes that
         * domain's owner and its children inherit the same domain ID. */
        child_domain = grant_key->domain;
    }
    if (grant_key->domain != child_domain) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_GRANT_SCOPE);
    }

    if (!parent_zero) {
        uint32_t life = modes_life_under_lock(st, &spec->parent);
        if (life != MODES_LIFE_NONE) {
            lv_err lerr = LV_OK;
            lv_reason lreason = LV_REASON_NONE;
            const char *ldetail = NULL;
            modes_lifecycle_error(life, &lerr, &lreason, &ldetail);
            return modes_fail(diag, lerr, lreason, loc, ldetail);
        }
    }

    memset(&copy, 0, sizeof(copy));
    if (!modes_grant_lookup_exact_copy(st, grant_key, &copy)) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_GRANT_MISSING);
    }
    if (grant_generation != 0u &&
        grant_generation != copy.rec.record_generation) {
        return modes_fail(diag, LV_E_CONSTRAINT_CHANGED,
                          LV_REASON_BINDING_STALE, loc,
                          LVMPS_BINDING_DETAIL_GENERATION);
    }
    if (modes_now(&now) != LV_OK) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    if (lvmps_binding_validate(&copy.rec, &now, &val, NULL) != LV_OK) {
        return modes_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          loc, LVMPS_MODE_DETAIL_GRANT_CORRUPT);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_REVOKED) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_GRANT_REVOKED);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
        (void)atomic_fetch_add_explicit(&st->grants_expired, 1u,
                                        memory_order_relaxed);
        return modes_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                          loc, LVMPS_MODE_DETAIL_GRANT_EXPIRED);
    }
    if (copy.rec.u.mode.mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        return modes_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          loc, LVMPS_MODE_DETAIL_GRANT_CORRUPT);
    }

    err = modes_authority_validate(st, &copy.rec, &now, true, !parent_zero,
                                   parent_zero ? NULL : &pinfo,
                                   parent_zero ? NULL : &spec->parent,
                                   child_domain, false, diag);
    if (err != LV_OK) {
        return err;
    }

    if (parent_zero) {
        /* Root creation: reserve the domain mapping and add the Cell under the
         * same service lock so the mapping cannot be lost to a concurrent root
         * creation. */
        uint32_t free_idx = LVMPS_MODES_MAX_DOMAINS;
        uint32_t i;
        if (pthread_mutex_lock(&st->lock) != 0) {
            return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                              LVMPS_MODE_DETAIL_ARGS);
        }
        for (i = 0u; i < LVMPS_MODES_MAX_DOMAINS; ++i) {
            if (st->domains[i].used == 0u) {
                free_idx = i;
                break;
            }
        }
        if (free_idx == LVMPS_MODES_MAX_DOMAINS) {
            (void)pthread_mutex_unlock(&st->lock);
            return modes_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, loc,
                              LVMPS_MODE_DETAIL_CAPACITY);
        }
        err = lvmps_cell_internal_add_ex(cells, spec,
                                         (uint32_t)LV_MODE_UNRESTRICTED,
                                         out_id);
        if (err != LV_OK) {
            (void)pthread_mutex_unlock(&st->lock);
            modes_cell_err_diag(diag, err, loc);
            return err;
        }
        if (out_id->realm != grant_key->realm) {
            /* The DOMAIN grant realm must match the CellCore realm the new
             * root is created in; tear the just-created Cell down and fail
             * closed (no mapping, no observable unrestricted Cell). */
            (void)lvmps_cell_core_transition(cells, out_id,
                                             (uint32_t)LV_CELL_FAILED);
            (void)lvmps_cell_core_transition(cells, out_id,
                                             (uint32_t)LV_CELL_DESTROYED);
            (void)pthread_mutex_unlock(&st->lock);
            return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_GRANT_SCOPE);
        }
        st->domains[free_idx].used = 1u;
        st->domains[free_idx].root = *out_id;
        st->domains[free_idx].domain = child_domain;
        (void)pthread_mutex_unlock(&st->lock);
    } else {
        err = lvmps_cell_internal_add_ex(cells, spec,
                                         (uint32_t)LV_MODE_UNRESTRICTED,
                                         out_id);
        if (err != LV_OK) {
            modes_cell_err_diag(diag, err, loc);
            return err;
        }
    }
    (void)atomic_fetch_add_explicit(&st->cells_created_unrestricted, 1u,
                                    memory_order_relaxed);
    return LV_OK;
}

/* ------------------------------------------------------------ cross check */

lv_err modes_cross_check(void *ctx, const lv_mode_cross_check *request,
                         lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)ctx;
    const char *loc = "lvmps_mode.cross_check";
    lv_cell_info ainfo;
    lv_obj_info oinfo;
    lv_cell_info dinfo;
    lv_diag hdiag;
    lv_err err;
    uint32_t derived;

    if (!modes_state_usable(st) || request == NULL) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        !lvmps_cell_id_valid(request->actor) ||
        !modes_mode_known(request->actor_mode) ||
        !modes_mode_known(request->requested_mode) ||
        !modes_mode_known(request->target_mode) ||
        request->direction < (uint32_t)LV_MODE_CROSS_SAME ||
        request->direction > (uint32_t)LV_MODE_CROSS_CAPABILITY_TRANSFER ||
        (request->effect_kind != (uint32_t)LV_EFFECT_NONE &&
         request->effect_kind != (uint32_t)LV_EFFECT_STATE &&
         request->effect_kind != (uint32_t)LV_EFFECT_EXTERNAL)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    (void)atomic_fetch_add_explicit(&st->checks, 1u, memory_order_relaxed);

    /* Authoritative tags: actor mode from CellCore, target mode from the handle
     * table. A caller-asserted tag that differs is a tag mismatch. */
    err = lvmps_cell_core_get(st->cells, &request->actor, &ainfo);
    if (err != LV_OK) {
        return modes_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          loc, LVMPS_MODE_DETAIL_CELL_UNKNOWN);
    }
    if (ainfo.mode != request->actor_mode) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_TAG_MISMATCH);
    }
    memset(&hdiag, 0, sizeof(hdiag));
    err = lvmps_handle_require(st->handles, &request->target, 0u,
                               LVMPS_MODE_ANY, NULL, &oinfo, &hdiag);
    if (err != LV_OK) {
        return modes_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          loc, LVMPS_MODE_DETAIL_TAG_MISMATCH);
    }
    if (oinfo.mode != request->target_mode) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_TAG_MISMATCH);
    }
    if (request->requested_mode != request->target_mode) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_LAUNDER);
    }

    if (request->direction ==
        (uint32_t)LV_MODE_CROSS_CAPABILITY_TRANSFER) {
        if (!lvmps_cell_id_valid(request->destination) ||
            !modes_mode_known(request->destination_mode)) {
            return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                              LVMPS_MODE_DETAIL_ARGS);
        }
        err = lvmps_cell_core_get(st->cells, &request->destination, &dinfo);
        if (err != LV_OK) {
            return modes_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              loc, LVMPS_MODE_DETAIL_CELL_UNKNOWN);
        }
        if (dinfo.mode != request->destination_mode) {
            return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_TAG_MISMATCH);
        }
        if (request->actor_mode == (uint32_t)LV_MODE_RESTRICTED &&
            request->target_mode == (uint32_t)LV_MODE_UNRESTRICTED) {
            (void)atomic_fetch_add_explicit(&st->cross_denied, 1u,
                                            memory_order_relaxed);
            return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_CROSS_DENIED);
        }
        if (request->target_mode == (uint32_t)LV_MODE_UNRESTRICTED &&
            request->destination_mode == (uint32_t)LV_MODE_RESTRICTED) {
            (void)atomic_fetch_add_explicit(&st->capability_launder_denied,
                                            1u, memory_order_relaxed);
            return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_CAPABILITY_LAUNDER);
        }
        return LV_OK;
    }

    /* Non-transfer directions: destination must be zero and the advisory
     * direction must match the mode tags derived from the authoritative tags. */
    if (!modes_cell_id_zero(request->destination) ||
        request->destination_mode != 0u) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_LAUNDER);
    }
    if (request->actor_mode == request->target_mode) {
        derived = (uint32_t)LV_MODE_CROSS_SAME;
    } else if (request->actor_mode == (uint32_t)LV_MODE_RESTRICTED) {
        derived = (uint32_t)LV_MODE_CROSS_RESTRICTED_TO_UNRESTRICTED;
    } else {
        derived = (uint32_t)LV_MODE_CROSS_UNRESTRICTED_TO_RESTRICTED;
    }
    /* An actual restricted-actor -> unrestricted-target tag pair is a cross
     * denial regardless of the advisory direction field; a direction that
     * disagrees with the authoritative tags is a laundering inconsistency. */
    if (derived == (uint32_t)LV_MODE_CROSS_RESTRICTED_TO_UNRESTRICTED) {
        (void)atomic_fetch_add_explicit(&st->cross_denied, 1u,
                                        memory_order_relaxed);
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_CROSS_DENIED);
    }
    if (request->direction != derived) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_LAUNDER);
    }
    return LV_OK;
}

/* --------------------------------------------------------------- gate hook */

static lv_err modes_hook_decide(lv_hook_decision *out, lv_err status,
                                lv_reason reason, const char *location,
                                const char *detail, lv_tri verdict) {
    lvmps_mk_diag_set(&out->diag, status, reason, 0u, LVMPS_MODES_COMPONENT,
                      location);
    out->diag.detail = detail;
    out->verdict = verdict;
    out->status = status;
    out->reason = reason;
    return LV_OK;
}

lv_err lvmps_mode_gate_evaluate(void *ctx, const lv_gate_request *request,
                                lv_hook_decision *out) {
    modes_hook_token *token = (modes_hook_token *)ctx;
    lv_mode_state *st;
    const char *loc = "lvmps_mode.gate_hook";
    lv_cell_info ainfo;
    lv_obj_info oinfo;
    lv_diag hdiag;
    lv_err err;
    uint32_t life;
    lv_cell_id root;
    uint64_t domain;
    modes_fast_grant fg;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_E_INTERNAL;
    out->reason = LV_REASON_INTERNAL;
    if (request == NULL) {
        return LV_E_INTERNAL;
    }
    st = token != NULL ? atomic_load_explicit(&token->state,
                                              memory_order_acquire)
                       : NULL;
    if (st == NULL || st->magic != LVMPS_MODES_MAGIC ||
        atomic_load_explicit((_Atomic uint32_t *)&st->active,
                             memory_order_acquire) == 0u) {
        /* Destroyed/stale mode service: fail closed for every admission. */
        return modes_hook_decide(out, LV_E_NOT_READY, LV_REASON_NOT_READY, loc,
                                 LVMPS_MODE_DETAIL_GRANT_MISSING,
                                 LV_TRI_PROBLEM);
    }
    (void)atomic_fetch_add_explicit(&st->checks, 1u, memory_order_relaxed);

    err = lvmps_cell_core_get(st->cells, &request->actor, &ainfo);
    if (err != LV_OK) {
        return modes_hook_decide(out, LV_E_STALE_HANDLE,
                                 LV_REASON_HANDLE_STALE, loc,
                                 LVMPS_MODE_DETAIL_CELL_UNKNOWN,
                                 LV_TRI_PROBLEM);
    }
    life = modes_lifecycle_state_fast(st, &request->actor);
    if (life != MODES_LIFE_NONE) {
        lv_err lerr = LV_OK;
        lv_reason lreason = LV_REASON_NONE;
        const char *ldetail = NULL;
        modes_lifecycle_error(life, &lerr, &lreason, &ldetail);
        return modes_hook_decide(out, lerr, lreason, loc, ldetail,
                                 LV_TRI_PROBLEM);
    }
    memset(&hdiag, 0, sizeof(hdiag));
    err = lvmps_handle_require(st->handles, &request->target, 0u,
                               LVMPS_MODE_ANY, NULL, &oinfo, &hdiag);
    if (err != LV_OK) {
        lv_reason reason = err == LV_E_TYPE_MISMATCH
                               ? LV_REASON_TYPE_MISMATCH
                               : LV_REASON_HANDLE_STALE;
        return modes_hook_decide(out, err, reason, loc,
                                 LVMPS_MODE_DETAIL_TAG_MISMATCH,
                                 LV_TRI_PROBLEM);
    }
    if (!modes_mode_known(request->mode) || request->mode != oinfo.mode) {
        return modes_hook_decide(out, LV_E_OUT_OF_SCOPE,
                                 LV_REASON_MODE_VIOLATION, loc,
                                 LVMPS_MODE_DETAIL_TAG_MISMATCH,
                                 LV_TRI_PROBLEM);
    }
    if (ainfo.mode == (uint32_t)LV_MODE_RESTRICTED) {
        if (request->mode == (uint32_t)LV_MODE_RESTRICTED) {
            out->verdict = LV_TRI_LEGAL;
            out->status = LV_OK;
            out->reason = LV_REASON_NONE;
            return LV_OK;
        }
        return modes_hook_decide(out, LV_E_OUT_OF_SCOPE,
                                 LV_REASON_MODE_VIOLATION, loc,
                                 LVMPS_MODE_DETAIL_CROSS_DENIED,
                                 LV_TRI_PROBLEM);
    }
    if (ainfo.mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        return modes_hook_decide(out, LV_E_OUT_OF_SCOPE,
                                 LV_REASON_MODE_VIOLATION, loc,
                                 LVMPS_MODE_DETAIL_CROSS_DENIED,
                                 LV_TRI_PROBLEM);
    }

    /* Unrestricted actor: verify an active valid ModeGrant (CELL then DOMAIN)
     * for its Cell, lock-free and bounded. The target tag already matches the
     * request mode (no capability laundering). */
    err = modes_cell_context(st, &request->actor, NULL, &root);
    if (err != LV_OK) {
        return modes_hook_decide(out, LV_E_STALE_HANDLE,
                                 LV_REASON_HANDLE_STALE, loc,
                                 LVMPS_MODE_DETAIL_CELL_UNKNOWN,
                                 LV_TRI_PROBLEM);
    }
    domain = modes_cell_domain(st, &request->actor, &root);
    modes_fast_cell_grant(st, &request->actor, &root, domain, &fg);
    switch (fg.state) {
    case (uint32_t)LV_BINDING_STATE_ABSENT:
        return modes_hook_decide(out, LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                                 loc, LVMPS_MODE_DETAIL_GRANT_MISSING,
                                 LV_TRI_PROBLEM);
    case (uint32_t)LV_BINDING_STATE_REVOKED:
        return modes_hook_decide(out, LV_E_OUT_OF_SCOPE,
                                 LV_REASON_MODE_VIOLATION, loc,
                                 LVMPS_MODE_DETAIL_GRANT_REVOKED,
                                 LV_TRI_PROBLEM);
    case (uint32_t)LV_BINDING_STATE_EXPIRED:
        (void)atomic_fetch_add_explicit(&st->grants_expired, 1u,
                                        memory_order_relaxed);
        return modes_hook_decide(out, LV_E_LEASE_EXPIRED,
                                 LV_REASON_LEASE_EXPIRED, loc,
                                 LVMPS_MODE_DETAIL_GRANT_EXPIRED,
                                 LV_TRI_PROBLEM);
    case (uint32_t)LV_BINDING_STATE_ACTIVE:
        break;
    default:
        return modes_hook_decide(out, LV_E_TYPE_MISMATCH,
                                 LV_REASON_TYPE_MISMATCH, loc,
                                 LVMPS_MODE_DETAIL_GRANT_CORRUPT,
                                 LV_TRI_PROBLEM);
    }
    if (fg.mode != (uint32_t)LV_MODE_UNRESTRICTED ||
        (fg.key_scope == (uint32_t)LV_BINDING_SCOPE_CELL &&
         !modes_cell_id_eq(fg.key_cell, request->actor)) ||
        (fg.key_scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN &&
         fg.key_domain != domain)) {
        return modes_hook_decide(out, LV_E_TYPE_MISMATCH,
                                 LV_REASON_TYPE_MISMATCH, loc,
                                 LVMPS_MODE_DETAIL_GRANT_CORRUPT,
                                 LV_TRI_PROBLEM);
    }
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

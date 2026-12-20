/* lv-MPS v1.11 assembly default stage-8 verifier (M10 C2).
 *
 * Resolves the real type/auth/disposal/mode/constraint services bound to the
 * assembly service's (arena, cells, gate, faults) context and evaluates the
 * five verification dimensions against live state. Never installs views or
 * writes gate tuples; compile-only allow-view validation is bounded service
 * storage. Missing/unavailable services are represented as named non-READY
 * dimensions so stage 8 fails closed.
 *
 * ASCII-only by contract.
 */
#include "internal/assembly/assembly_lookup.h"
#include "internal/assembly/assembly_verify_internal.h"
#include "internal/constraint/constraint_internal.h"
#include "internal/type/type_service_lookup.h"

#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/disposal.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/kernel/type.h>

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define VERIFY_COMPONENT "lvmps.kernel.assembly.verify"
#define VERIFY_COMPONENT_VERSION 1u
#define VERIFY_MAX_CHAIN 64u

static void v_diag_clear(lv_diag *d) { lvmps_diag_clear(d); }

static void v_item_init(lv_assembly_verify_item *it, uint32_t dimension,
                        bool required) {
    memset(it, 0, sizeof(*it));
    it->struct_size = (uint32_t)sizeof(*it);
    it->dimension = dimension;
    it->flags = required ? (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED : 0u;
    it->state = (uint32_t)LV_ASSEMBLY_VERIFY_NONE;
    it->status = LV_OK;
    it->reason = LV_REASON_NONE;
}

static void v_item_na(lv_assembly_verify_item *it) {
    it->state = (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE;
    it->status = LV_OK;
    it->reason = LV_REASON_NONE;
    it->expected_version = 0u;
    it->observed_version = 0u;
    it->observed_generation = 0u;
    it->observed_ref_hash = 0u;
    v_diag_clear(&it->diag);
}

static void v_item_ready(lv_assembly_verify_item *it, uint64_t observed_version,
                         uint64_t observed_generation, uint64_t ref_hash) {
    it->state = (uint32_t)LV_ASSEMBLY_VERIFY_READY;
    it->status = LV_OK;
    it->reason = LV_REASON_NONE;
    it->observed_version = observed_version;
    it->observed_generation = observed_generation;
    it->observed_ref_hash = ref_hash;
    v_diag_clear(&it->diag);
}

static void v_item_fail(lv_assembly_verify_item *it, uint32_t state,
                        lv_err status, lv_reason reason, const char *loc) {
    it->state = state;
    it->status = status != LV_OK ? status : LV_E_NOT_READY;
    it->reason = reason != LV_REASON_NONE ? reason : LV_REASON_NOT_READY;
    v_diag_clear(&it->diag);
    it->diag.status = it->status;
    it->diag.reason = it->reason;
    it->diag.component = VERIFY_COMPONENT;
    it->diag.component_version = VERIFY_COMPONENT_VERSION;
    it->diag.detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
    it->diag.location = loc;
}

static lv_err v_fail_diag(lv_diag *diag, lv_err status, lv_reason reason,
                          const char *loc, const char *detail) {
    if (diag != NULL) {
        v_diag_clear(diag);
        diag->status = status;
        diag->reason = reason;
        diag->component = VERIFY_COMPONENT;
        diag->component_version = VERIFY_COMPONENT_VERSION;
        diag->detail = detail;
        diag->location = loc;
    }
    return status;
}

static lv_reason v_reason_or(const lv_diag *d, lv_reason fallback) {
    if (d != NULL && d->reason != LV_REASON_NONE) {
        return d->reason;
    }
    return fallback;
}

/* ------------------------------------------------------------- TYPE */

static void v_type(const lvmps_assembly_verify_env *env,
                   const lv_assembly_admission *adm,
                   lv_assembly_verify_item *it) {
    const lv_type_system_ops *tops = NULL;
    lv_type_record rec;
    lv_checker_record cr;
    lv_type_root_info ri;
    lv_check_view_filter f;
    lv_check_view_info vi;
    lv_diag d;
    lv_err e;
    uint32_t j;

    if (adm->type_pin.type_id == 0u) {
        v_item_na(it);
        return;
    }
    it->expected_version = adm->type_pin.type_version;
    v_diag_clear(&d);
    e = lvmps_type_service_lookup(env->cells, env->gate, &tops, &d);
    if (e != LV_OK || tops == NULL) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                    "verify.type.service");
        return;
    }
    if (tops->verify_type_pin == NULL || tops->get_checker == NULL ||
        tops->get_check_view == NULL || tops->resolve_root == NULL) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                    "verify.type.ops");
        return;
    }
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    v_diag_clear(&d);
    e = tops->verify_type_pin(tops->ctx, &adm->type_pin, &rec, &d);
    if (e != LV_OK) {
        if (e == LV_E_OUT_OF_SCOPE) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT,
                        LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                        "verify.type.pin_missing");
        } else if (e == LV_E_TYPE_MISMATCH) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        "verify.type.pin_mismatch");
        } else if (e == LV_E_UNJUDGED) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                        LV_E_UNJUDGED,
                        v_reason_or(&d, LV_REASON_CHECKER_UNAVAILABLE),
                        "verify.type.pin_unjudged");
        } else {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE, e,
                        v_reason_or(&d, LV_REASON_NOT_READY),
                        "verify.type.pin");
        }
        return;
    }
    it->observed_version = rec.type_version;
    it->observed_ref_hash = rec.content_hash;
    if (rec.type_id != adm->type_pin.type_id ||
        rec.type_version != adm->type_pin.type_version ||
        rec.content_hash != adm->type_pin.content_hash) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_CONSTRAINT_CHANGED, LV_REASON_VERSION_MISMATCH,
                    "verify.type.pin_mismatch");
        return;
    }
    if (rec.checker.checker_id == NULL ||
        rec.checker.checker_version == 0u ||
        rec.checker.content_hash == 0u ||
        rec.checker.path_class != (uint32_t)LV_CHECKER_FAST ||
        rec.checker.budget.steps == 0u || rec.checker.budget.bytes == 0u ||
        rec.checker.budget.depth == 0u) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                    "verify.type.checker_binding");
        return;
    }
    memset(&cr, 0, sizeof(cr));
    cr.struct_size = (uint32_t)sizeof(cr);
    v_diag_clear(&d);
    e = tops->get_checker(tops->ctx, rec.checker.checker_id,
                          rec.checker.checker_version, &cr, &d);
    if (e != LV_OK) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                    "verify.type.checker_missing");
        return;
    }
    if (cr.checker_id == NULL || cr.checker_version != rec.checker.checker_version ||
        cr.content_hash != rec.checker.content_hash ||
        cr.type_id != rec.type_id || cr.type_version != rec.type_version ||
        cr.path_class != (uint32_t)LV_CHECKER_FAST ||
        cr.budget.steps == 0u || cr.budget.bytes == 0u || cr.budget.depth == 0u) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    "verify.type.checker_mismatch");
        return;
    }
    if (rec.checker.dependency_count != 0u &&
        rec.checker.deps == NULL) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                    "verify.type.closure");
        return;
    }
    for (j = 0u; j < rec.checker.dependency_count; ++j) {
        if (rec.checker.deps[j].checker_id == NULL ||
            rec.checker.deps[j].checker_id_hash == 0u) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                        LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                        "verify.type.closure_dep");
            return;
        }
    }
    memset(&ri, 0, sizeof(ri));
    ri.struct_size = (uint32_t)sizeof(ri);
    v_diag_clear(&d);
    e = tops->resolve_root(tops->ctx, rec.type_id, rec.type_version, &ri, &d);
    if (e != LV_OK || ri.root_checker_id == NULL || ri.root_type_id == 0u ||
        ri.root_checker_version == 0u) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                    "verify.type.root");
        return;
    }
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.type_id = rec.type_id;
    f.type_version = rec.type_version;
    memset(&vi, 0, sizeof(vi));
    vi.struct_size = (uint32_t)sizeof(vi);
    v_diag_clear(&d);
    e = tops->get_check_view(tops->ctx, &f, &vi, &d);
    if (e != LV_OK) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                    "verify.type.view_missing");
        return;
    }
    if (vi.state != (uint32_t)LV_CHECK_VIEW_VALID) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                    "verify.type.view_not_valid");
        return;
    }
    if (vi.type_id != rec.type_id || vi.type_version != rec.type_version ||
        vi.type_content_hash != rec.content_hash || vi.checker_id == NULL ||
        strcmp(vi.checker_id, rec.checker.checker_id) != 0 ||
        vi.checker_version != rec.checker.checker_version ||
        vi.checker_content_hash != rec.checker.content_hash ||
        vi.root_type_id != ri.root_type_id ||
        vi.root_checker_version != ri.root_checker_version ||
        vi.closure_count == 0u ||
        vi.closure_count < (1u + rec.checker.dependency_count)) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_CONSTRAINT_CHANGED, LV_REASON_VERSION_MISMATCH,
                    "verify.type.view_mismatch");
        return;
    }
    v_item_ready(it, rec.type_version, vi.validated_generation,
                 rec.content_hash);
}

/* ------------------------------------------------------------- AUTH */

static const char *v_auth_detail(const lv_diag *d, const char *fallback) {
    if (d != NULL && d->detail != NULL) {
        return d->detail;
    }
    return fallback;
}

static void v_auth_fail_from(lv_assembly_verify_item *it, lv_err e,
                             const lv_diag *d, const char *loc) {
    (void)v_auth_detail(d, NULL);
    if (e == LV_E_NOT_READY) {
        if (d != NULL && d->reason == LV_REASON_AUTH_UNAVAILABLE) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                        LV_E_UNJUDGED, LV_REASON_AUTH_UNAVAILABLE, loc);
        } else {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT,
                        LV_E_NOT_READY, LV_REASON_AUTH_MISSING, loc);
        }
    } else if (e == LV_E_TYPE_MISMATCH) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_CORRUPT,
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, loc);
    } else if (e == LV_E_LEASE_EXPIRED) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED, loc);
    } else if (e == LV_E_OUT_OF_SCOPE) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_DENIED, loc);
    } else {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE, e,
                    d != NULL ? v_reason_or(d, LV_REASON_AUTH_UNAVAILABLE)
                              : LV_REASON_AUTH_UNAVAILABLE,
                    loc);
    }
}

static void v_auth(const lvmps_assembly_verify_env *env,
                   const lv_assembly_admission *adm,
                   lv_assembly_verify_item *it) {
    const lv_kernel_auth_ops *aops;
    lvmps_auth_actor_observation obs;
    lv_diag d;
    lv_err e;
    uint32_t flags = 0u;

    it->expected_version = adm->auth_version;
    aops = lvmps_auth_service_ops_for(env->arena, env->cells, env->gate);
    if (aops == NULL || aops->ctx == NULL) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_UNJUDGED, LV_REASON_AUTH_UNAVAILABLE,
                    "verify.auth.service");
        return;
    }
    memset(&obs, 0, sizeof(obs));
    obs.struct_size = (uint32_t)sizeof(obs);
    v_diag_clear(&d);
    e = lvmps_auth_service_observe_actor(aops->ctx, &adm->cell, &obs, &d);
    if (e != LV_OK) {
        v_auth_fail_from(it, e, &d, "verify.auth.observe");
        return;
    }
    if (obs.source == (uint32_t)LVMPS_AUTH_ACTOR_SOURCE_M4_BINDING) {
        if (obs.binding_kind == (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) {
            flags |= (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING;
        } else if (obs.binding_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
            flags |= (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_USER_BINDING;
        } else {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_CORRUPT,
                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        "verify.auth.kind");
            return;
        }
    } else if (obs.source == (uint32_t)LVMPS_AUTH_ACTOR_SOURCE_M1_BINDING) {
        if (obs.binding_kind == (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT) {
            flags |= (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING;
        } else if (obs.binding_kind == (uint32_t)LV_AUTH_BINDING_USER_PLUGIN) {
            flags |= (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_USER_BINDING;
        } else {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_CORRUPT,
                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        "verify.auth.legacy_kind");
            return;
        }
    } else {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT,
                    LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                    "verify.auth.missing");
        return;
    }
    it->flags |= flags;
    it->expected_version = adm->auth_version;
    it->observed_version = obs.auth_version;
    it->observed_generation = obs.observed_generation;
    it->observed_ref_hash = obs.content_hash;
    if (obs.auth_version == 0u) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                    "verify.auth.version_zero");
        return;
    }
    if (adm->auth_version != 0u && obs.auth_version != adm->auth_version) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_CONSTRAINT_CHANGED, LV_REASON_VERSION_MISMATCH,
                    "verify.auth.version_mismatch");
        return;
    }
    if (obs.binding_gen != adm->binding_gen ||
        obs.task_gen != adm->task_gen) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE,
                    "verify.auth.generation_mismatch");
        return;
    }
    v_item_ready(it, obs.auth_version, obs.observed_generation,
                 obs.content_hash);
}

/* ---------------------------------------------------------- DISPOSAL */

static lv_err v_root_instance(lv_cell_core *cells, const lv_cell_id *cell,
                              uint64_t *out_domain) {
    lv_cell_id cur = *cell;
    uint32_t depth;
    for (depth = 0u; depth < VERIFY_MAX_CHAIN; ++depth) {
        lv_cell_info info;
        memset(&info, 0, sizeof(info));
        if (lvmps_cell_core_get(cells, &cur, &info) != LV_OK) {
            return LV_E_STALE_HANDLE;
        }
        if (info.parent.realm == 0u && info.parent.instance == 0u &&
            info.parent.generation == 0u) {
            *out_domain = info.id.instance;
            return LV_OK;
        }
        cur = info.parent;
    }
    return LV_E_DEPTH_EXCEEDED;
}

static void v_disposal(const lvmps_assembly_verify_env *env,
                       const lv_assembly_admission *adm,
                       lv_assembly_verify_item *it) {
    lv_binding_key key;
    lv_binding_state bstate = (lv_binding_state)0;
    lv_binding_record rec;
    lv_mono_time now;
    lv_diag d;
    lv_err e;
    bool have = false;

    if (adm->disposal_version == 0u) {
        v_item_na(it);
        return;
    }
    it->expected_version = adm->disposal_version;
    memset(&now, 0, sizeof(now));
    if (lvmps_clock_mono(&now) != LV_OK) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_UNJUDGED, LV_REASON_DISPOSAL_UNAVAILABLE,
                    "verify.disposal.clock");
        return;
    }
    v_diag_clear(&d);
    memset(&rec, 0, sizeof(rec));
    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_CELL;
    key.realm = adm->cell.realm;
    key.cell = adm->cell;
    e = lvmps_disposal_host_lookup_binding(env->arena, &key,
                                           &now, &bstate, &rec, &d);
    if (e == LV_OK && bstate == LV_BINDING_STATE_ACTIVE) {
        have = true;
    } else if (bstate == LV_BINDING_STATE_ABSENT ||
               (e == LV_E_NOT_READY && bstate == LV_BINDING_STATE_ABSENT)) {
        uint64_t domain = 0u;
        lv_err re = v_root_instance(env->cells, &adm->cell, &domain);
        if (re != LV_OK) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                        re == LV_E_STALE_HANDLE ? LV_E_STALE_HANDLE : re,
                        re == LV_E_STALE_HANDLE ? LV_REASON_HANDLE_STALE
                                                : LV_REASON_NOT_READY,
                        "verify.disposal.root");
            return;
        }
        memset(&key, 0, sizeof(key));
        key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
        key.realm = adm->cell.realm;
        key.domain = domain;
        v_diag_clear(&d);
        memset(&rec, 0, sizeof(rec));
        bstate = (lv_binding_state)0;
        e = lvmps_disposal_host_lookup_binding(env->arena, &key,
                                               &now, &bstate, &rec, &d);
        if (e == LV_OK && bstate == LV_BINDING_STATE_ACTIVE) {
            have = true;
        }
    }
    if (!have) {
        if (bstate == LV_BINDING_STATE_ABSENT) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT,
                        LV_E_NOT_READY, LV_REASON_DISPOSAL_UNAVAILABLE,
                        "verify.disposal.absent");
        } else if (bstate == LV_BINDING_STATE_CORRUPT ||
                   e == LV_E_TYPE_MISMATCH) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_CORRUPT,
                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        "verify.disposal.corrupt");
        } else if (bstate == LV_BINDING_STATE_EXPIRED ||
                   e == LV_E_LEASE_EXPIRED) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                        LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                        "verify.disposal.expired");
        } else if (bstate == LV_BINDING_STATE_REVOKED ||
                   e == LV_E_OUT_OF_SCOPE) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                        LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                        "verify.disposal.revoked");
        } else {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                        LV_E_UNJUDGED, LV_REASON_DISPOSAL_UNAVAILABLE,
                        "verify.disposal.unavailable");
        }
        return;
    }
    it->observed_version = rec.record_generation;
    it->observed_generation = rec.record_generation;
    it->observed_ref_hash = rec.content_hash;
    if (rec.kind != (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING ||
        rec.record_generation == 0u) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_CORRUPT,
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    "verify.disposal.record");
        return;
    }
    if (rec.record_generation != adm->disposal_version) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_CONSTRAINT_CHANGED, LV_REASON_VERSION_MISMATCH,
                    "verify.disposal.version_mismatch");
        return;
    }
    if (rec.u.disposal.disposal_kind ==
        (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT) {
        it->flags |= (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING |
                     (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_FALLBACK_DEFAULT;
    } else if (rec.u.disposal.disposal_kind ==
               (uint32_t)LV_BINDING_DISPOSAL_PLUGIN) {
        it->flags |= (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_USER_BINDING;
    } else {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_CORRUPT,
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    "verify.disposal.kind");
        return;
    }
    v_item_ready(it, rec.record_generation, rec.record_generation,
                 rec.content_hash);
}

/* --------------------------------------------------------------- MODE */

static void v_mode(const lvmps_assembly_verify_env *env,
                   const lv_assembly_admission *adm,
                   lv_assembly_verify_item *it,
                   lv_assembly_verify_report *report) {
    lv_cell_info ci;
    const lv_mode_service_ops *mops;
    lv_mode_check_result mr;
    lv_diag d;
    lv_err e;

    memset(&ci, 0, sizeof(ci));
    if (lvmps_cell_core_get(env->cells, &adm->cell, &ci) != LV_OK) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                    "verify.mode.cell");
        return;
    }
    report->mode = ci.mode;
    it->expected_version = adm->mode;
    if (ci.mode != (uint32_t)LV_MODE_RESTRICTED &&
        ci.mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                    "verify.mode.actual");
        return;
    }
    if (adm->mode != ci.mode) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                    "verify.mode.mismatch");
        return;
    }
    if (adm->mode == (uint32_t)LV_MODE_RESTRICTED) {
        v_item_ready(it, 0u, 0u, 0u);
        return;
    }
    if (adm->mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                    LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                    "verify.mode.unknown");
        return;
    }
    mops = lvmps_mode_service_ops_for(env->arena, env->cells, env->gate);
    if (mops == NULL || mops->cell_mode == NULL) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                    "verify.mode.service");
        return;
    }
    memset(&mr, 0, sizeof(mr));
    mr.struct_size = (uint32_t)sizeof(mr);
    v_diag_clear(&d);
    e = mops->cell_mode(mops->ctx, &adm->cell, &mr, &d);
    if (e != LV_OK) {
        if (e == LV_E_LEASE_EXPIRED) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                        LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                        "verify.mode.grant_expired");
        } else if (e == LV_E_TYPE_MISMATCH) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_CORRUPT,
                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        "verify.mode.grant_corrupt");
        } else if (e == LV_E_NOT_READY || e == LV_E_OUT_OF_SCOPE) {
            if (d.reason == LV_REASON_MODE_VIOLATION ||
                d.reason == LV_REASON_AUTH_MISSING ||
                d.reason == LV_REASON_OUT_OF_SCOPE) {
                v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT,
                            LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                            "verify.mode.grant_missing");
            } else {
                v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH, e,
                            v_reason_or(&d, LV_REASON_MODE_VIOLATION),
                            "verify.mode.grant_denied");
            }
        } else {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE, e,
                        v_reason_or(&d, LV_REASON_NOT_READY),
                        "verify.mode.cell_mode");
        }
        return;
    }
    if (mr.state != (uint32_t)LV_BINDING_STATE_ACTIVE ||
        mr.mode != (uint32_t)LV_MODE_UNRESTRICTED ||
        mr.grant_generation == 0u) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT,
                    LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                    "verify.mode.grant_inactive");
        return;
    }
    v_item_ready(it, mr.grant_generation, mr.grant_generation,
                 mr.grant_content_hash);
}

/* --------------------------------------------------------- CONSTRAINT */

static void v_constraint(lvmps_assembly_verify_env *env,
                         const lv_assembly_admission *adm,
                         lv_assembly_verify_item *it,
                         lv_assembly_verify_report *report) {
    const lv_constraint_ops *cops;
    lv_allow_view_info vinfo;
    lv_allow_binding cb;
    lv_diag d;
    lv_err e;

    if (env->gate == NULL) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                    "verify.constraint.gate");
        return;
    }
    cops = lvmps_constraint_ops_for(env->arena, env->cells, env->gate);
    if (cops == NULL || cops->compile == NULL) {
        v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                    "verify.constraint.service");
        return;
    }
    /* Validate the allow view. verify_admission (precheck_only) uses the
     * read-only peek and leaves the constraint service untouched; stage 8
     * compiles a real view that it either installs (all_ready) or discards. */
    memset(&vinfo, 0, sizeof(vinfo));
    vinfo.struct_size = (uint32_t)sizeof(vinfo);
    v_diag_clear(&d);
    if (env->precheck_only != 0u) {
        e = lvmps_constraint_peek_compile(cops, &adm->view, &vinfo, &d);
        if (e != LV_OK) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE, e,
                        v_reason_or(&d, LV_REASON_NOT_READY),
                        "verify.constraint.peek");
            return;
        }
    } else {
        e = cops->compile(cops->ctx, &adm->view, &vinfo, &d);
        if (e != LV_OK) {
            v_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE, e,
                        v_reason_or(&d, LV_REASON_NOT_READY),
                        "verify.constraint.compile");
            return;
        }
        env->pending_view_id = vinfo.view_id;
        env->pending_view_version = vinfo.view_version;
        env->pending_view_hash = vinfo.content_hash;
        env->pending_valid = 1u;
    }
    if (cops->get_binding != NULL) {
        memset(&cb, 0, sizeof(cb));
        cb.struct_size = (uint32_t)sizeof(cb);
        v_diag_clear(&d);
        if (cops->get_binding(cops->ctx, &adm->cell, &cb, &d) == LV_OK) {
            report->view_epoch = cb.view_epoch;
        }
    }
    v_item_ready(it, vinfo.view_version, 0u, vinfo.content_hash);
}

static void v_finalize(lv_assembly_verify_report *report) {
    uint32_t i;
    uint32_t first = 0u;
    lv_err fstatus = LV_OK;
    lv_reason freason = LV_REASON_NONE;
    bool ready = true;

    report->struct_size = (uint32_t)sizeof(*report);
    report->flags = 0u;
    report->type_version = 0u;
    report->auth_version = 0u;
    report->disposal_version = 0u;
    report->constraint_version = 0u;
    report->all_ready = 0u;
    report->first_failed_dimension = 0u;
    report->first_status = LV_OK;
    report->first_reason = LV_REASON_NONE;
    for (i = 0u; i < LVMPS_ASSEMBLY_VERIFY_DIM_COUNT; ++i) {
        lv_assembly_verify_item *it = &report->items[i];
        bool item_ok = false;
        it->struct_size = (uint32_t)sizeof(*it);
        if (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY ||
            it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) {
            item_ok = true;
        }
        if (it->status != LV_OK) {
            item_ok = false;
        }
        if (!item_ok) {
            ready = false;
            if (first == 0u) {
                first = it->dimension;
                fstatus = it->status != LV_OK ? it->status : LV_E_NOT_READY;
                freason = it->reason != LV_REASON_NONE ? it->reason
                                                       : LV_REASON_NOT_READY;
            }
        }
        if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_TYPE && item_ok) {
            report->type_version = it->observed_version;
        } else if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH && item_ok) {
            report->auth_version = it->observed_version;
        } else if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL &&
                   item_ok) {
            report->disposal_version = it->observed_version;
        } else if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_CONSTRAINT &&
                   item_ok) {
            report->constraint_version = it->observed_version;
        }
    }
    report->all_ready = ready ? 1u : 0u;
    if (ready) {
        v_diag_clear(&report->diag);
        report->first_failed_dimension = 0u;
        report->first_status = LV_OK;
        report->first_reason = LV_REASON_NONE;
    } else {
        report->first_failed_dimension = first;
        report->first_status = fstatus;
        report->first_reason = freason;
        if (first >= 1u && first <= LVMPS_ASSEMBLY_VERIFY_DIM_COUNT) {
            report->diag = report->items[first - 1u].diag;
        } else {
            v_diag_clear(&report->diag);
            report->diag.status = fstatus;
            report->diag.reason = freason;
            report->diag.component = VERIFY_COMPONENT;
            report->diag.component_version = VERIFY_COMPONENT_VERSION;
            report->diag.detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
            report->diag.location = "verify.report";
        }
    }
}

lv_err lvmps_assembly_default_verify(void *ctx,
                                     const lv_assembly_admission *admission,
                                     lv_assembly_verify_report *out,
                                     lv_diag *diag) {
    lvmps_assembly_verify_env *env = (lvmps_assembly_verify_env *)ctx;

    if (env == NULL || admission == NULL || out == NULL ||
        admission->struct_size != (uint32_t)sizeof(*admission) ||
        admission->view.struct_size != (uint32_t)sizeof(admission->view)) {
        return v_fail_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "verify.args", LVMPS_DETAIL_ASSEMBLY_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->cell = admission->cell;
    out->mode = admission->mode;
    out->evidence = admission->evidence;
    env->pending_view_id = 0u;
    env->pending_view_version = 0u;
    env->pending_view_hash = 0u;
    env->pending_valid = 0u;
    v_item_init(&out->items[0], (uint32_t)LV_ASSEMBLY_VERIFY_TYPE, true);
    v_item_init(&out->items[1], (uint32_t)LV_ASSEMBLY_VERIFY_AUTH, true);
    v_item_init(&out->items[2], (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL, true);
    v_item_init(&out->items[3], (uint32_t)LV_ASSEMBLY_VERIFY_MODE, true);
    v_item_init(&out->items[4], (uint32_t)LV_ASSEMBLY_VERIFY_CONSTRAINT, true);
    v_type(env, admission, &out->items[0]);
    v_auth(env, admission, &out->items[1]);
    v_disposal(env, admission, &out->items[2]);
    v_mode(env, admission, &out->items[3], out);
    v_constraint(env, admission, &out->items[4], out);
    v_finalize(out);
    v_diag_clear(diag);
    return LV_OK;
}

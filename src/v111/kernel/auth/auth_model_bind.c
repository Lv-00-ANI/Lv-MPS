/* lv-MPS v1.11 kernel default authorization model (M4): B/L, policy/plan,
 * provider binding host, lifecycle and mode-grant host callbacks.
 *
 * See internal/auth/auth_model_internal.h and kernel/auth.h "Normative model
 * rules". All record state is guarded by the model mutex; user provider
 * callbacks in this file (mode-grant authorization) are invoked outside it.
 */
#include "../../internal/auth/auth_model_internal.h"

#include "../../internal/cell/cell_internal.h"

#include <stdlib.h>
#include <string.h>

#define AUTH_MAX_CHAIN 32u

static lv_err mb_fail(lv_diag *diag, lv_err err, lv_reason reason,
                      const char *loc, const char *detail) {
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->component = LVMPS_AUTH_COMPONENT;
        diag->component_version = 1u;
        diag->location = loc;
        diag->detail = detail;
    }
    return err;
}

static bool cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static bool cell_zero(lv_cell_id a) {
    return a.realm == 0u && a.instance == 0u && a.generation == 0u;
}

/* Root ancestor instance of a cell; used as the DOMAIN scope domain id. */
static lv_err root_instance_locked(struct auth_model_state *st,
                                   const lv_cell_id *cell, uint64_t *out_domain) {
    lv_cell_id cur;
    uint32_t depth;
    cur = *cell;
    for (depth = 0u; depth < AUTH_MAX_CHAIN; ++depth) {
        lv_cell_info info;
        if (lvmps_cell_core_get(st->cells, &cur, &info) != LV_OK) {
            return LV_E_STALE_HANDLE;
        }
        if (cell_zero(info.parent)) {
            *out_domain = info.id.instance;
            return LV_OK;
        }
        cur = info.parent;
    }
    return LV_E_INTERNAL;
}

/* Validate a binding record fetched from the store at the current clock and
 * map non-ACTIVE states to fail-closed diagnostics. */
static lv_err binding_state_at_locked(struct auth_model_state *st,
                                      const lv_binding_record *rec,
                                      lv_diag *diag) {
    lv_binding_validation val;
    lv_mono_time now;
    lv_err err;

    err = lvmps_auth_model_now(&now);
    if (err != LV_OK) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.binding.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    err = lvmps_binding_validate(rec, &now, &val, diag);
    if (err != LV_OK) {
        return err;
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_REVOKED) {
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "auth.binding.revoked", LVMPS_BINDING_DETAIL_REVOKED);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
        return mb_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                       "auth.binding.expired", LVMPS_BINDING_DETAIL_EXPIRED);
    }
    if (val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
        return mb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "auth.binding.state", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    return LV_OK;
}

static auth_provider_side *find_side_locked(struct auth_model_state *st,
                                            const lv_binding_key *key,
                                            uint64_t generation,
                                            uint64_t content_hash) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_PROVIDERS; ++i) {
        auth_provider_side *s = &st->prov[i];
        if (s->used && s->generation == generation &&
            s->content_hash == content_hash &&
            lvmps_binding_key_equal(&s->key, key)) {
            return s;
        }
    }
    return NULL;
}

/* Resolve a binding at one exact key; returns LV_OK on ACTIVE binding, else a
 * fail-closed error. out_side may be NULL. */
static lv_err resolve_binding_key_locked(struct auth_model_state *st,
                                         uint32_t kind,
                                         const lv_binding_key *key,
                                         lv_binding_record *out_binding,
                                         auth_provider_side **out_side,
                                         lv_diag *diag) {
    lv_binding_record rec;
    lv_err err;

    err = lvmps_binding_store_get(st->store, kind, key, 0u, &rec, diag);
    if (err != LV_OK) {
        return err;
    }
    err = binding_state_at_locked(st, &rec, diag);
    if (err != LV_OK) {
        return err;
    }
    if (out_binding != NULL) {
        *out_binding = rec;
    }
    if (out_side != NULL) {
        *out_side = NULL;
        if (rec.kind == (uint32_t)LV_BINDING_KIND_AUTH_BINDING &&
            rec.u.auth.auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
            *out_side = find_side_locked(st, &rec.key,
                                          rec.record_generation,
                                          rec.content_hash);
        }
    }
    return LV_OK;
}

lv_err lvmps_auth_model_resolve_actor_binding_locked(
    struct auth_model_state *st, const lv_cell_id *actor,
    lv_binding_record *out_binding, auth_provider_side **out_side,
    const lv_mono_time *now, lv_diag *diag) {
    lv_binding_key key;
    lv_binding_record rec;
    lv_binding_validation val;
    uint64_t domain = 0u;
    lv_err err;

    if (st == NULL || actor == NULL || !lvmps_cell_id_valid(*actor)) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.resolve.actor", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_CELL;
    key.realm = actor->realm;
    key.cell = *actor;
    err = lvmps_binding_store_get(st->store,
                                  (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                  &key, 0u, &rec, diag);
    if (err == LV_OK) {
        err = lvmps_binding_validate(&rec, now, &val, diag);
        if (err != LV_OK) {
            return err;
        }
        if (val.state == (uint32_t)LV_BINDING_STATE_REVOKED) {
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.resolve.cell.revoked",
                           LVMPS_BINDING_DETAIL_REVOKED);
        }
        if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
            return mb_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                           "auth.resolve.cell.expired",
                           LVMPS_BINDING_DETAIL_EXPIRED);
        }
        if (out_binding != NULL) {
            *out_binding = rec;
        }
        if (out_side != NULL) {
            *out_side = NULL;
            if (rec.u.auth.auth_kind ==
                (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
                *out_side = find_side_locked(st, &rec.key,
                                              rec.record_generation,
                                              rec.content_hash);
            }
        }
        return LV_OK;
    }
    if (err != LV_E_NOT_READY) {
        return err;
    }
    err = root_instance_locked(st, actor, &domain);
    if (err != LV_OK) {
        return mb_fail(diag, err,
                       err == LV_E_STALE_HANDLE ? LV_REASON_HANDLE_STALE
                                                : LV_REASON_INTERNAL,
                       "auth.resolve.root", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    key.realm = actor->realm;
    key.domain = domain;
    err = lvmps_binding_store_get(st->store,
                                  (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                  &key, 0u, &rec, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_binding_validate(&rec, now, &val, diag);
    if (err != LV_OK) {
        return err;
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_REVOKED) {
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "auth.resolve.domain.revoked",
                       LVMPS_BINDING_DETAIL_REVOKED);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
        return mb_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                       "auth.resolve.domain.expired",
                       LVMPS_BINDING_DETAIL_EXPIRED);
    }
    if (out_binding != NULL) {
        *out_binding = rec;
    }
    if (out_side != NULL) {
        *out_side = NULL;
        if (rec.u.auth.auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
            *out_side = find_side_locked(st, &rec.key, rec.record_generation,
                                          rec.content_hash);
        }
    }
    return LV_OK;
}

lv_err lvmps_auth_model_resolve_provider(struct auth_model_state *st,
                                         const lv_binding_key *key,
                                         lv_binding_record *out_binding,
                                         const lv_auth_ops **out_v1,
                                         const lv_auth_m4_ops **out_m4,
                                         lv_diag *diag) {
    lv_binding_record rec;
    auth_provider_side *side = NULL;
    lv_err err;

    if (out_v1 != NULL) {
        *out_v1 = NULL;
    }
    if (out_m4 != NULL) {
        *out_m4 = NULL;
    }
    if (st == NULL || key == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.resolve.provider.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.resolve.provider.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    err = resolve_binding_key_locked(st,
                                     (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                     key, &rec, &side, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (rec.u.auth.auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        if (side == NULL || side->v1 == NULL) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_UNAVAILABLE,
                           "auth.resolve.provider.unavailable",
                           LVMPS_AUTH_DETAIL_PROVIDER_UNAVAILABLE);
        }
        if (out_v1 != NULL) {
            *out_v1 = side->v1;
        }
        if (out_m4 != NULL) {
            *out_m4 = side->m4;
        }
    }
    if (out_binding != NULL) {
        *out_binding = rec;
    }
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_auth_model_resolve_actor(struct auth_model_state *st,
                                      const lv_cell_id *actor,
                                      lv_binding_record *out_binding,
                                      const lv_auth_ops **out_v1,
                                      const lv_auth_m4_ops **out_m4,
                                      lv_diag *diag) {
    lv_binding_record rec;
    auth_provider_side *side = NULL;
    lv_mono_time now;
    lv_err err;

    if (out_v1 != NULL) {
        *out_v1 = NULL;
    }
    if (out_m4 != NULL) {
        *out_m4 = NULL;
    }
    if (st == NULL || actor == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.resolve.actor.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    err = lvmps_auth_model_now(&now);
    if (err != LV_OK) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.resolve.actor.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.resolve.actor.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    err = lvmps_auth_model_resolve_actor_binding_locked(st, actor, &rec, &side,
                                                        &now, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (rec.u.auth.auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        if (side == NULL || side->v1 == NULL) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_UNAVAILABLE,
                           "auth.resolve.actor.unavailable",
                           LVMPS_AUTH_DETAIL_PROVIDER_UNAVAILABLE);
        }
        if (out_v1 != NULL) {
            *out_v1 = side->v1;
        }
        if (out_m4 != NULL) {
            *out_m4 = side->m4;
        }
    }
    if (out_binding != NULL) {
        *out_binding = rec;
    }
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

/* ------------------------------------------------------ plan compilation */

static uint64_t plan_content_hash(const lv_auth_decision_plan *p) {
    uint64_t words[16];
    uint32_t i;
    words[0] = p->subject.realm;
    words[1] = p->subject.instance;
    words[2] = p->subject.generation;
    words[3] = p->instance.realm;
    words[4] = p->instance.instance;
    words[5] = p->instance.generation;
    words[6] = p->binding_gen;
    words[7] = p->task_gen;
    words[8] = p->plan_id;
    words[9] = p->plan_version;
    words[10] = p->policy_version;
    words[11] = p->policy_generation;
    words[12] = p->grant_id;
    words[13] = p->auth_version;
    words[14] = p->p_ref;
    words[15] = p->mode;
    {
        uint64_t h = 0xcbf29ce484222325ULL;
        uint32_t w;
        for (w = 0u; w < 16u; ++w) {
            uint64_t v = words[w];
            uint32_t b;
            for (b = 0u; b < 8u; ++b) {
                h ^= (v >> (8u * b)) & 0xFFu;
                h *= 0x100000001b3ULL;
            }
        }
        h ^= p->provider_binding_hash;
        for (i = 0u; i < 8u; ++i) {
            h ^= (p->provider_binding_hash >> (8u * i)) & 0xFFu;
            h *= 0x100000001b3ULL;
        }
        h ^= (uint64_t)p->source_count | ((uint64_t)p->basis << 32);
        for (i = 0u; i < 8u; ++i) {
            h ^= (((uint64_t)p->source_count | ((uint64_t)p->basis << 32)) >>
                  (8u * i)) & 0xFFu;
            h *= 0x100000001b3ULL;
        }
        return h;
    }
}

/* Count effective active sources for a kernel-model subject: current active
 * grants of the subject (matching instance) plus the pinned B grant. */
static uint32_t count_sources_locked(struct auth_model_state *st,
                                     const lv_cell_id *subject,
                                     const lv_cell_id *instance,
                                     uint64_t pinned_grant_id,
                                     const lv_mono_time *now) {
    uint32_t i;
    uint32_t n = 0u;
    uint64_t seen[LVMPS_AUTH_MAX_SOURCES];
    uint32_t seen_n = 0u;
    for (i = 0u; i < LVMPS_AUTH_MAX_GRANT_ENTRIES; ++i) {
        auth_grant_entry *e = &st->grants[i];
        uint32_t k;
        bool dup = false;
        if (!e->used || !lvmps_auth_model_grant_is_current_locked(st, e) ||
            e->revoked || e->stale ||
            lvmps_auth_model_grant_expired_locked(st, e, now)) {
            continue;
        }
        if (!cell_eq(e->g.subject, *subject) &&
            !(pinned_grant_id != 0u && e->g.grant_id == pinned_grant_id)) {
            continue;
        }
        if (!cell_eq(e->g.target_instance, *instance)) {
            continue;
        }
        for (k = 0u; k < seen_n; ++k) {
            if (seen[k] == e->g.grant_id) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        if (seen_n < LVMPS_AUTH_MAX_SOURCES) {
            seen[seen_n++] = e->g.grant_id;
        }
        n++;
    }
    return n;
}

lv_err lvmps_auth_model_compile_plan_locked(struct auth_model_state *st,
                                            auth_b_entry *be,
                                            uint64_t binding_hash,
                                            const lv_binding_record *binding,
                                            const lv_mono_time *now,
                                            lv_auth_decision_plan *out,
                                            lv_diag *diag) {
    lv_auth_decision_plan p;
    auth_grant_entry *ge;
    auth_p_slot *ps;
    uint32_t i;

    if (st == NULL || be == NULL || out == NULL || binding == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.plan.compile.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(&p, 0, sizeof(p));
    p.struct_size = (uint32_t)sizeof(p);
    p.subject = be->b.subject;
    p.instance = be->b.instance;
    p.binding_gen = be->b.binding_gen;
    p.task_gen = be->b.task_gen;
    p.mode = be->b.mode;
    p.provider_binding_hash = binding_hash;
    p.compiled_view_id = be->b.compiled_view_id;
    p.compiled_view_version = be->b.compiled_view_version;

    if (binding->u.auth.auth_kind ==
        (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        if (be->b.grant_id != 0u || be->b.p_ref != 0u ||
            be->b.auth_version == 0u) {
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.plan.compile.user_binding",
                           LVMPS_AUTH_DETAIL_WRONG_PROVIDER);
        }
        p.basis = (uint32_t)LV_AUTH_PLAN_BASIS_USER_PROVIDER;
        p.policy_version = be->b.auth_version;
        p.policy_generation = st->policy_generation;
        p.grant_id = 0u;
        p.auth_version = be->b.auth_version;
        p.p_ref = 0u;
        p.source_count = 0u;
        be->b.policy_version = p.policy_version;
    } else if (binding->u.auth.auth_kind ==
               (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) {
        ge = lvmps_auth_model_grant_latest_locked(st, be->b.grant_id);
        if (ge == NULL) {
            return mb_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                           "auth.plan.compile.grant_unknown",
                           LVMPS_AUTH_DETAIL_GRANT_UNKNOWN);
        }
        if (be->b.auth_version != 0u &&
            be->b.auth_version != ge->g.auth_version) {
            return mb_fail(diag, LV_E_CONSTRAINT_CHANGED,
                           LV_REASON_VERSION_MISMATCH,
                           "auth.plan.compile.grant_version",
                           LVMPS_AUTH_DETAIL_VERSION_CHANGED);
        }
        if (ge->revoked) {
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.plan.compile.grant_revoked",
                           LVMPS_AUTH_DETAIL_GRANT_REVOKED);
        }
        if (ge->stale) {
            return mb_fail(diag, LV_E_CONSTRAINT_CHANGED,
                           LV_REASON_VERSION_MISMATCH,
                           "auth.plan.compile.grant_stale",
                           LVMPS_AUTH_DETAIL_GRANT_STALE);
        }
        if (lvmps_auth_model_grant_expired_locked(st, ge, now)) {
            return mb_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                           "auth.plan.compile.grant_expired",
                           LVMPS_AUTH_DETAIL_GRANT_EXPIRED);
        }
        if (be->b.p_ref != ge->g.p_ref ||
            !cell_eq(be->b.instance, ge->g.target_instance)) {
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                           "auth.plan.compile.grant_refs",
                           LVMPS_AUTH_DETAIL_CP_UNKNOWN);
        }
        ps = NULL;
        for (i = 0u; i < LVMPS_AUTH_MAX_P; ++i) {
            if (st->p[i].used &&
                st->p[i].snap.snapshot_version == ge->g.p_ref) {
                ps = &st->p[i];
                break;
            }
        }
        if (ps == NULL) {
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                           "auth.plan.compile.cp_unknown",
                           LVMPS_AUTH_DETAIL_CP_UNKNOWN);
        }
        p.basis = (uint32_t)LV_AUTH_PLAN_BASIS_KERNEL_MODEL;
        p.policy_version = st->policy_version;
        p.policy_generation = st->policy_generation;
        p.grant_id = ge->g.grant_id;
        p.auth_version = ge->g.auth_version;
        p.p_ref = ge->g.p_ref;
        p.expires_at = ge->g.expires_at;
        p.response_deadline = ge->g.response_deadline;
        p.source_count = count_sources_locked(st, &be->b.subject,
                                              &be->b.instance,
                                              ge->g.grant_id, now);
        be->b.policy_version = p.policy_version;
    } else {
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "auth.plan.compile.wrong_provider",
                       LVMPS_AUTH_DETAIL_WRONG_PROVIDER);
    }

    p.plan_version = st->next_plan_version + 1u;
    if (p.plan_version == 0u) {
        p.plan_version = 1u;
    }
    st->next_plan_version = p.plan_version;
    p.plan_id = p.plan_version;
    p.content_hash = plan_content_hash(&p);
    be->b.plan_version = p.plan_version;
    *out = p;
    return LV_OK;
}

static auth_plan_entry *upsert_plan_locked(struct auth_model_state *st,
                                           const lv_auth_decision_plan *p,
                                           bool *out_new) {
    auth_plan_entry *pe = lvmps_auth_model_find_plan_locked(st, &p->subject);
    uint32_t i;
    if (pe == NULL) {
        for (i = 0u; i < LVMPS_AUTH_MAX_PLANS; ++i) {
            if (!st->plans[i].used) {
                pe = &st->plans[i];
                break;
            }
        }
        if (out_new != NULL) {
            *out_new = true;
        }
    } else if (out_new != NULL) {
        *out_new = false;
    }
    if (pe == NULL) {
        return NULL;
    }
    pe->used = true;
    pe->p = *p;
    pe->p.struct_size = (uint32_t)sizeof(pe->p);
    return pe;
}

/* --------------------------------------------------------- B / L operations */

static bool subject_in_grant_scope_locked(struct auth_model_state *st,
                                          const lv_cell_id *subject,
                                          const lv_cell_id *grant_subject) {
    lv_cell_id cur;
    uint32_t depth;
    if (cell_eq(*subject, *grant_subject)) {
        return true;
    }
    cur = *subject;
    for (depth = 0u; depth < AUTH_MAX_CHAIN; ++depth) {
        lv_cell_info info;
        if (lvmps_cell_core_get(st->cells, &cur, &info) != LV_OK) {
            return false;
        }
        if (cell_zero(info.parent)) {
            return false;
        }
        cur = info.parent;
        if (cell_eq(cur, *grant_subject)) {
            return true;
        }
    }
    return false;
}

static auth_ledger_entry *upsert_ledger_locked(struct auth_model_state *st,
                                               const lv_cell_id *subject,
                                               bool *out_new) {
    auth_ledger_entry *le = lvmps_auth_model_find_ledger_locked(st, subject);
    uint32_t i;
    if (le == NULL) {
        for (i = 0u; i < LVMPS_AUTH_MAX_LEDGERS; ++i) {
            if (!st->ledgers[i].used) {
                le = &st->ledgers[i];
                break;
            }
        }
        if (out_new != NULL) {
            *out_new = true;
        }
    } else if (out_new != NULL) {
        *out_new = false;
    }
    if (le == NULL) {
        return NULL;
    }
    le->used = true;
    return le;
}

static lv_err op_task_bind(void *ctx, const lv_auth_local_binding *in,
                           lv_auth_local_binding *out, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    lv_auth_local_binding inl;
    lv_auth_local_binding nb;
    lv_binding_record binding;
    auth_provider_side *side = NULL;
    lv_cell_info sinfo;
    lv_cell_info iinfo;
    lv_mono_time now;
    auth_b_entry *old_b;
    auth_b_entry *be = NULL;
    auth_ledger_entry *le;
    auth_plan_entry *pe;
    lv_auth_decision_plan plan;
    bool le_new = false;
    uint64_t binding_hash;
    lv_err err;
    uint32_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || in == NULL || out == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.task_bind.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    inl = *in;
    memset(out, 0, sizeof(*out));
    if (inl.struct_size != (uint32_t)sizeof(inl) || inl.flags != 0u ||
        inl.reserved != 0u || !lvmps_cell_id_valid(inl.subject) ||
        !lvmps_cell_id_valid(inl.instance) || inl.binding_gen == 0u ||
        inl.task_gen == 0u ||
        (inl.mode != (uint32_t)LV_MODE_RESTRICTED &&
         inl.mode != (uint32_t)LV_MODE_UNRESTRICTED)) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.task_bind.fields", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (lvmps_auth_model_now(&now) != LV_OK) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.task_bind.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.task_bind.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (!st->active) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "auth.task_bind.inactive", LVMPS_AUTH_DETAIL_ARGS);
    }
    err = lvmps_cell_core_get(st->cells, &inl.subject, &sinfo);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "auth.task_bind.subject", LVMPS_AUTH_DETAIL_ARGS);
    }
    err = lvmps_cell_core_get(st->cells, &inl.instance, &iinfo);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "auth.task_bind.instance", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (!lvmps_auth_model_chain_ready_locked(st, &inl.subject) ||
        !lvmps_auth_model_chain_ready_locked(st, &inl.instance)) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "auth.task_bind.cell_state",
                       LVMPS_AUTH_DETAIL_CELL_STOPPED);
    }
    if (sinfo.mode != inl.mode) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                       "auth.task_bind.mode", LVMPS_AUTH_DETAIL_MODE_MISMATCH);
    }
    err = lvmps_auth_model_resolve_actor_binding_locked(st, &inl.subject,
                                                        &binding, &side, &now,
                                                        diag);
    if (err != LV_OK) {
        lv_err rerr = err;
        const char *detail = (diag != NULL) ? diag->detail : NULL;
        pthread_mutex_unlock(&st->lock);
        if (rerr == LV_E_NOT_READY) {
            return mb_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           "auth.task_bind.binding_missing",
                           LVMPS_AUTH_DETAIL_BINDING_MISSING);
        }
        if (rerr == LV_E_TYPE_MISMATCH) {
            return mb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "auth.task_bind.binding_corrupt",
                           LVMPS_AUTH_DETAIL_BINDING_CORRUPT);
        }
        (void)detail;
        return rerr;
    }
    binding_hash = binding.content_hash;
    memset(&nb, 0, sizeof(nb));
    nb.struct_size = (uint32_t)sizeof(nb);
    nb.subject = inl.subject;
    nb.instance = inl.instance;
    nb.binding_gen = inl.binding_gen;
    nb.task_gen = inl.task_gen;
    nb.service_protocol_version = LVMPS_AUTH_SERVICE_PROTOCOL_VERSION;
    nb.mode = inl.mode;

    if (binding.u.auth.auth_kind ==
        (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        if (inl.grant_id != 0u || inl.p_ref != 0u ||
            inl.auth_version == 0u) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.task_bind.user_fields",
                           LVMPS_AUTH_DETAIL_WRONG_PROVIDER);
        }
        if (side == NULL || side->v1 == NULL) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_UNAVAILABLE,
                           "auth.task_bind.provider_unavailable",
                           LVMPS_AUTH_DETAIL_PROVIDER_UNAVAILABLE);
        }
        nb.grant_id = 0u;
        nb.p_ref = 0u;
        nb.auth_version = inl.auth_version;
        nb.provider_binding_hash = binding_hash;
        nb.compiled_view_id = 0u;
        nb.compiled_view_version = 0u;
    } else if (binding.u.auth.auth_kind ==
               (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) {
        auth_grant_entry *ge;
        auth_p_slot *ps = NULL;
        if (inl.grant_id == 0u || inl.p_ref == 0u) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "auth.task_bind.kernel_fields",
                           LVMPS_AUTH_DETAIL_ARGS);
        }
        ge = lvmps_auth_model_grant_latest_locked(st, inl.grant_id);
        if (ge == NULL) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                           "auth.task_bind.grant_unknown",
                           LVMPS_AUTH_DETAIL_GRANT_UNKNOWN);
        }
        if (inl.auth_version != 0u &&
            inl.auth_version != ge->g.auth_version) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_CONSTRAINT_CHANGED,
                           LV_REASON_VERSION_MISMATCH,
                           "auth.task_bind.grant_version",
                           LVMPS_AUTH_DETAIL_VERSION_CHANGED);
        }
        if (ge->revoked) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.task_bind.grant_revoked",
                           LVMPS_AUTH_DETAIL_GRANT_REVOKED);
        }
        if (ge->stale) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_CONSTRAINT_CHANGED,
                           LV_REASON_VERSION_MISMATCH,
                           "auth.task_bind.grant_stale",
                           LVMPS_AUTH_DETAIL_GRANT_STALE);
        }
        if (lvmps_auth_model_grant_expired_locked(st, ge, &now)) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                           "auth.task_bind.grant_expired",
                           LVMPS_AUTH_DETAIL_GRANT_EXPIRED);
        }
        if (!subject_in_grant_scope_locked(st, &inl.subject,
                                           &ge->g.subject)) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           "auth.task_bind.subject_mismatch",
                           LVMPS_AUTH_DETAIL_SUBJECT_MISMATCH);
        }
        if (!cell_eq(inl.instance, ge->g.target_instance)) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                           "auth.task_bind.target_mismatch",
                           LVMPS_AUTH_DETAIL_TARGET_MISMATCH);
        }
        if (inl.p_ref != ge->g.p_ref) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                           "auth.task_bind.p_ref_mismatch",
                           LVMPS_AUTH_DETAIL_CP_UNKNOWN);
        }
        for (i = 0u; i < LVMPS_AUTH_MAX_P; ++i) {
            if (st->p[i].used &&
                st->p[i].snap.snapshot_version == ge->g.p_ref) {
                ps = &st->p[i];
                break;
            }
        }
        if (ps == NULL) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                           "auth.task_bind.cp_unknown",
                           LVMPS_AUTH_DETAIL_CP_UNKNOWN);
        }
        nb.grant_id = ge->g.grant_id;
        nb.auth_version = ge->g.auth_version;
        nb.p_ref = ge->g.p_ref;
        nb.provider_binding_hash = binding_hash;
        nb.compiled_view_id = ge->g.ct_view_id;
        nb.compiled_view_version = ge->g.ct_view_version;
    } else {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "auth.task_bind.wrong_provider",
                       LVMPS_AUTH_DETAIL_WRONG_PROVIDER);
    }

    /* Prepare the B slot and ledger before compiling so a capacity failure is
     * side-effect free. */
    old_b = lvmps_auth_model_find_b_locked(st, &inl.subject);
    if (old_b != NULL) {
        be = old_b;
    } else {
        for (i = 0u; i < LVMPS_AUTH_MAX_B; ++i) {
            if (!st->b[i].used) {
                be = &st->b[i];
                break;
            }
        }
    }
    if (be == NULL) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       "auth.task_bind.b_full", LVMPS_AUTH_DETAIL_CAPACITY);
    }
    le = upsert_ledger_locked(st, &inl.subject, &le_new);
    if (le == NULL) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       "auth.task_bind.ledger_full", LVMPS_AUTH_DETAIL_CAPACITY);
    }
    {
        auth_b_entry tmp;
        memset(&tmp, 0, sizeof(tmp));
        tmp.used = true;
        tmp.b = nb;
        err = lvmps_auth_model_compile_plan_locked(st, &tmp, binding_hash,
                                                   &binding, &now, &plan, diag);
        if (err != LV_OK) {
            if (le_new) {
                memset(le, 0, sizeof(*le));
            }
            pthread_mutex_unlock(&st->lock);
            return err;
        }
        nb = tmp.b;
    }
    if (lvmps_auth_model_find_plan_locked(st, &inl.subject) == NULL) {
        /* plan table may be full; check a free slot exists before commit */
        for (i = 0u; i < LVMPS_AUTH_MAX_PLANS; ++i) {
            if (!st->plans[i].used) {
                break;
            }
        }
        if (i == LVMPS_AUTH_MAX_PLANS) {
            if (le_new) {
                memset(le, 0, sizeof(*le));
            }
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                           "auth.task_bind.plan_full",
                           LVMPS_AUTH_DETAIL_CAPACITY);
        }
    }
    if (old_b != NULL) {
        auth_plan_entry *oldp = lvmps_auth_model_find_plan_locked(
            st, &inl.subject);
        if (oldp != NULL) {
            lvmps_auth_model_note_convergence_locked(
                st, &inl.subject, oldp->p.response_deadline);
        }
    }
    nb.effective_generation = st->next_effective_gen + 1u;
    if (nb.effective_generation == 0u) {
        nb.effective_generation = 1u;
    }
    st->next_effective_gen = nb.effective_generation;
    be->used = true;
    be->b = nb;
    atomic_store_explicit(&st->b_ever_used, 1u, memory_order_release);
    pe = upsert_plan_locked(st, &plan, NULL);
    if (pe == NULL) {
        /* should not happen: free slot checked above */
        if (le_new) {
            memset(le, 0, sizeof(*le));
        }
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       "auth.task_bind.plan_full2",
                       LVMPS_AUTH_DETAIL_CAPACITY);
    }
    (void)pe;
    if (lvmps_auth_model_find_ledger_locked(st, &inl.subject) == NULL) {
        /* unreachable: upsert returned a slot */
    }
    le->l.struct_size = (uint32_t)sizeof(le->l);
    le->l.flags = 0u;
    le->l.subject = inl.subject;
    le->l.binding_gen = nb.binding_gen;
    le->l.task_gen = nb.task_gen;
    le->l.in_flight = sinfo.in_flight;
    le->l.reserved_units = sinfo.reserved_units;
    le->l.consumed_units = le_new ? 0u : le->consumed_units;
    le->l.disposal_ref = 0u;
    le->l.last_converged_op_seq = le_new ? 0u : le->last_converged_op_seq;
    le->l.reserved2 = 0u;
    le->response_deadline = le_new ? plan.response_deadline
                                   : le->response_deadline;
    le->pending_convergence_ops = le_new ? 0u : le->pending_convergence_ops;
    le->l.pending_convergence_ops = le->pending_convergence_ops;
    le->l.response_deadline = le->response_deadline;
    st->st.task_binds += 1u;
    *out = nb;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_auth_model_op_task_bind(void *ctx, const lv_auth_local_binding *in,
                                     lv_auth_local_binding *out,
                                     lv_diag *diag) {
    return op_task_bind(ctx, in, out, diag);
}

lv_err lvmps_auth_model_op_task_unbind(void *ctx, const lv_cell_id *subject,
                                       lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    auth_b_entry *be;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || subject == NULL || !lvmps_cell_id_valid(*subject)) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.task_unbind.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.task_unbind.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    be = lvmps_auth_model_find_b_locked(st, subject);
    if (be == NULL) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "auth.task_unbind.missing",
                       LVMPS_AUTH_DETAIL_BINDING_MISSING);
    }
    lvmps_auth_model_drop_b_locked(st, subject, true);
    st->st.task_unbinds += 1u;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_auth_model_op_task_get_binding(void *ctx,
                                            const lv_cell_id *subject,
                                            lv_auth_local_binding *out,
                                            lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    auth_b_entry *be;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || subject == NULL || out == NULL ||
        !lvmps_cell_id_valid(*subject)) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.task_get_binding.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.task_get_binding.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    be = lvmps_auth_model_find_b_locked(st, subject);
    if (be == NULL) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "auth.task_get_binding.missing",
                       LVMPS_AUTH_DETAIL_BINDING_MISSING);
    }
    *out = be->b;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_auth_model_op_ledger_get(void *ctx, const lv_cell_id *subject,
                                      lv_auth_runtime_ledger *out,
                                      lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    auth_ledger_entry *le;
    lv_cell_info info;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || subject == NULL || out == NULL ||
        !lvmps_cell_id_valid(*subject)) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.ledger_get.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.ledger_get.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    le = lvmps_auth_model_find_ledger_locked(st, subject);
    if (le == NULL) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "auth.ledger_get.missing",
                       LVMPS_AUTH_DETAIL_BINDING_MISSING);
    }
    if (lvmps_cell_core_get(st->cells, subject, &info) == LV_OK) {
        le->l.in_flight = info.in_flight;
        le->l.reserved_units = info.reserved_units;
    }
    le->l.pending_convergence_ops = le->pending_convergence_ops;
    le->l.response_deadline = le->response_deadline;
    *out = le->l;
    out->struct_size = (uint32_t)sizeof(*out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

bool lvmps_auth_model_has_b(void *state, const lv_cell_id *subject) {
    struct auth_model_state *st = (struct auth_model_state *)state;
    bool found = false;
    if (st == NULL || subject == NULL || !lvmps_cell_id_valid(*subject)) {
        return false;
    }
    if (atomic_load_explicit(&st->b_ever_used, memory_order_acquire) == 0u) {
        return false; /* no M4 B has ever been installed: M1 fast path */
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return false;
    }
    found = lvmps_auth_model_find_b_locked(st, subject) != NULL;
    pthread_mutex_unlock(&st->lock);
    return found;
}

/* ---------------------------------------------------------- policy / plan */

lv_err lvmps_auth_model_op_policy_install(void *ctx, const lv_auth_policy_spec *spec,
                                          lv_auth_policy_info *out, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    lv_mono_time now;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL || out == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.policy_install.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->policy_version == 0u ||
        spec->content_hash == 0u || spec->evidence.flags != 0u ||
        spec->evidence.reserved != 0u ||
        spec->evidence.len > LVMPS_BINDING_PROOF_MAX ||
        (spec->evidence.len > 0u && spec->evidence.data == NULL)) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.policy_install.fields", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (lvmps_auth_model_now(&now) != LV_OK) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.policy_install.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.policy_install.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (st->policy_version != 0u) {
        if (spec->policy_version < st->policy_version) {
            pthread_mutex_unlock(&st->lock);
            return mb_fail(diag, LV_E_CONSTRAINT_CHANGED,
                           LV_REASON_VERSION_MISMATCH,
                           "auth.policy_install.lower",
                           LVMPS_AUTH_DETAIL_VERSION_CHANGED);
        }
        if (spec->policy_version == st->policy_version) {
            if (spec->content_hash != st->policy_hash) {
                pthread_mutex_unlock(&st->lock);
                return mb_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_VERSION_MISMATCH,
                               "auth.policy_install.conflict",
                               LVMPS_AUTH_DETAIL_POLICY_CONFLICT);
            }
            out->struct_size = (uint32_t)sizeof(*out);
            out->policy_version = st->policy_version;
            out->policy_generation = st->policy_generation;
            out->previous_policy_version = st->prev_policy_version;
            out->content_hash = st->policy_hash;
            out->installed_at_ns = st->policy_installed_ns;
            out->boot_generation = st->policy_boot_gen;
            pthread_mutex_unlock(&st->lock);
            return LV_OK;
        }
    }
    st->prev_policy_version = st->policy_version;
    st->policy_version = spec->policy_version;
    st->policy_generation += 1u;
    st->policy_hash = spec->content_hash;
    st->policy_installed_ns = now.ns;
    st->policy_boot_gen = now.boot_generation;
    out->struct_size = (uint32_t)sizeof(*out);
    out->policy_version = st->policy_version;
    out->policy_generation = st->policy_generation;
    out->previous_policy_version = st->prev_policy_version;
    out->content_hash = st->policy_hash;
    out->installed_at_ns = st->policy_installed_ns;
    out->boot_generation = st->policy_boot_gen;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_auth_model_op_plan_compile(void *ctx, const lv_cell_id *subject,
                                        lv_auth_decision_plan *out, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    auth_b_entry *be;
    lv_binding_record binding;
    auth_provider_side *side = NULL;
    lv_auth_decision_plan plan;
    lv_mono_time now;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || subject == NULL || out == NULL ||
        !lvmps_cell_id_valid(*subject)) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.plan_compile.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (lvmps_auth_model_now(&now) != LV_OK) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.plan_compile.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.plan_compile.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    be = lvmps_auth_model_find_b_locked(st, subject);
    if (be == NULL) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "auth.plan_compile.no_binding",
                       LVMPS_AUTH_DETAIL_BINDING_MISSING);
    }
    err = lvmps_auth_model_resolve_actor_binding_locked(st, subject, &binding,
                                                        &side, &now, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        if (err == LV_E_NOT_READY) {
            return mb_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           "auth.plan_compile.binding_missing",
                           LVMPS_AUTH_DETAIL_BINDING_MISSING);
        }
        return err;
    }
    if (binding.content_hash != be->b.provider_binding_hash) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_BINDING_STALE,
                       "auth.plan_compile.binding_changed",
                       LVMPS_AUTH_DETAIL_BINDING_STALE);
    }
    if (binding.u.auth.auth_kind ==
            (uint32_t)LV_BINDING_AUTH_USER_PLUGIN &&
        (side == NULL || side->v1 == NULL)) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_UNAVAILABLE,
                       "auth.plan_compile.provider_unavailable",
                       LVMPS_AUTH_DETAIL_PROVIDER_UNAVAILABLE);
    }
    {
        uint32_t i;
        bool has_plan = lvmps_auth_model_find_plan_locked(st, subject) != NULL;
        if (!has_plan) {
            for (i = 0u; i < LVMPS_AUTH_MAX_PLANS; ++i) {
                if (!st->plans[i].used) {
                    break;
                }
            }
            if (i == LVMPS_AUTH_MAX_PLANS) {
                pthread_mutex_unlock(&st->lock);
                return mb_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                               "auth.plan_compile.full",
                               LVMPS_AUTH_DETAIL_CAPACITY);
            }
        }
    }
    err = lvmps_auth_model_compile_plan_locked(st, be, binding.content_hash,
                                               &binding, &now, &plan, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    (void)upsert_plan_locked(st, &plan, NULL);
    *out = plan;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_auth_model_op_plan_get(void *ctx, const lv_cell_id *subject,
                                    lv_auth_decision_plan *out, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    auth_plan_entry *pe;
    auth_b_entry *be;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || subject == NULL || out == NULL ||
        !lvmps_cell_id_valid(*subject)) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.plan_get.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.plan_get.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    pe = lvmps_auth_model_find_plan_locked(st, subject);
    if (pe == NULL) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "auth.plan_get.missing", LVMPS_AUTH_DETAIL_PLAN_MISSING);
    }
    be = lvmps_auth_model_find_b_locked(st, subject);
    if (be == NULL || be->b.plan_version != pe->p.plan_version) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_CONSTRAINT_CHANGED,
                       "auth.plan_get.binding_stale",
                       LVMPS_AUTH_DETAIL_PLAN_STALE);
    }
    if (pe->p.policy_generation != st->policy_generation ||
        pe->p.policy_version != st->policy_version) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_CONSTRAINT_CHANGED,
                       "auth.plan_get.policy_stale",
                       LVMPS_AUTH_DETAIL_PLAN_STALE);
    }
    *out = pe->p;
    out->struct_size = (uint32_t)sizeof(*out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

/* ----------------------------------------------------- provider bind host */

static lv_err pretty_provider_ops(const lv_binding_record *request,
                                  const lv_auth_ops *v1,
                                  const lv_auth_m4_ops *m4, lv_diag *diag) {
    const lv_auth_binding_payload *a = &request->u.auth;
    if (a->auth_kind == (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) {
        if (v1 != NULL || m4 != NULL) {
            return mb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "auth.bind_provider.default_ops",
                           LVMPS_AUTH_DETAIL_PROVIDER_VERSION);
        }
        return LV_OK;
    }
    if (a->auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        const char *pid;
        uint64_t phash;
        if (v1 == NULL) {
            return mb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "auth.bind_provider.v1_missing",
                           LVMPS_AUTH_DETAIL_PROVIDER_VERSION);
        }
        if (v1->api_version != LVMPS_AUTH_API_VERSION ||
            v1->flags != 0u || v1->path_class == 0u ||
            v1->provider_id == NULL || v1->provider_id[0] == '\0' ||
            v1->decide == NULL) {
            return mb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "auth.bind_provider.v1_fields",
                           LVMPS_AUTH_DETAIL_PROVIDER_VERSION);
        }
        pid = v1->provider_id;
        phash = lvmps_fnv1a64(pid, strlen(pid));
        if (v1->provider_id_hash != phash ||
            v1->provider_id_hash != a->provider_id_hash ||
            v1->version != a->provider_version ||
            v1->path_class != a->provider_path_class) {
            return mb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "auth.bind_provider.v1_mismatch",
                           LVMPS_AUTH_DETAIL_PROVIDER_VERSION);
        }
        if (m4 != NULL) {
            if (m4->api_version != LVMPS_AUTH_M4_API_VERSION ||
                m4->struct_size != (uint32_t)sizeof(*m4) ||
                m4->flags != 0u || m4->decide_m4 == NULL ||
                (m4->caps & (uint32_t)LV_AUTH_M4_CAP_RESERVED_MASK) != 0u ||
                m4->caps != a->provider_caps) {
                return mb_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               "auth.bind_provider.m4_mismatch",
                               LVMPS_AUTH_DETAIL_PROVIDER_VERSION);
            }
        } else if (a->provider_caps != 0u) {
            return mb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "auth.bind_provider.m4_absent_caps",
                           LVMPS_AUTH_DETAIL_PROVIDER_VERSION);
        }
        return LV_OK;
    }
    return mb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                   "auth.bind_provider.kind", LVMPS_BINDING_DETAIL_CORRUPT);
}

static void provider_stats_remove_locked(struct auth_model_state *st,
                                         uint32_t auth_kind) {
    if (st->st.provider_bindings_active > 0u) {
        st->st.provider_bindings_active -= 1u;
    }
    if (auth_kind == (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) {
        if (st->st.provider_bindings_kernel_default > 0u) {
            st->st.provider_bindings_kernel_default -= 1u;
        }
    } else if (auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        if (st->st.provider_bindings_user > 0u) {
            st->st.provider_bindings_user -= 1u;
        }
    }
}

static void provider_stats_add_locked(struct auth_model_state *st,
                                      uint32_t auth_kind) {
    st->st.provider_bindings_active += 1u;
    if (auth_kind == (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) {
        st->st.provider_bindings_kernel_default += 1u;
    } else if (auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        st->st.provider_bindings_user += 1u;
    }
}

static bool record_is_active_locked(struct auth_model_state *st,
                                    const lv_binding_record *rec) {
    lv_binding_validation val;
    lv_mono_time now;
    (void)st;
    if (lvmps_clock_mono(&now) != LV_OK) {
        return false;
    }
    if (lvmps_binding_validate(rec, &now, &val, NULL) != LV_OK) {
        return false;
    }
    return val.state == (uint32_t)LV_BINDING_STATE_ACTIVE;
}

static lv_err op_bind_provider(void *ctx, const lv_binding_record *request,
                               const lv_auth_ops *provider_ops,
                               const lv_auth_m4_ops *m4_ops,
                               lv_binding_record *out, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    lv_binding_record req;
    lv_binding_record old;
    lv_binding_record stored;
    lv_binding_key key;
    bool have_old = false;
    bool old_active = false;
    auth_provider_side *side;
    lv_auth_binding_notify_fn notify = NULL;
    void *notify_ctx = NULL;
    uint64_t old_gen = 0u;
    uint64_t old_hash = 0u;
    uint32_t cause = (uint32_t)LV_AUTH_BINDING_CAUSE_REPLACED;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || request == NULL || out == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.bind_provider.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    req = *request;
    memset(out, 0, sizeof(*out));
    if (req.struct_size != (uint32_t)sizeof(req) ||
        req.kind != (uint32_t)LV_BINDING_KIND_AUTH_BINDING ||
        req.record_version != LVMPS_BINDING_RECORD_VERSION_V1 ||
        req.record_generation != 0u || req.content_hash != 0u ||
        req.issued_at_ns != 0u || req.key.reserved != 0u ||
        req.key.reserved2 != 0u ||
        (req.flags & (uint32_t)LV_BINDING_FLAG_RESERVED_MASK) != 0u) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.bind_provider.request", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (req.key.scope == (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT &&
        req.u.auth.auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "auth.bind_provider.user_kernel",
                       LVMPS_BINDING_DETAIL_USER_MANAGES_KERNEL);
    }
    if (req.u.auth.auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN &&
        req.u.auth.provider_id_hash == LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH) {
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "auth.bind_provider.replaces_kernel",
                       LVMPS_BINDING_DETAIL_USER_REPLACES_KERNEL);
    }
    if (req.u.auth.auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN &&
        req.u.auth.authority ==
            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN &&
        req.u.auth.provider_id_hash == req.u.auth.issuer_id_hash) {
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "auth.bind_provider.self_binding",
                       LVMPS_BINDING_DETAIL_SELF_BINDING);
    }
    err = pretty_provider_ops(&req, provider_ops, m4_ops, diag);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.bind_provider.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (st->strict_hot &&
        req.u.auth.auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN &&
        req.u.auth.provider_path_class == (uint32_t)LV_AUTH_SLOW) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_NOT_READY,
                       LV_REASON_SLOW_PATH_DISALLOWED,
                       "auth.bind_provider.slow",
                       LVMPS_AUTH_DETAIL_PROVIDER_SLOW);
    }
    key = req.key;
    if (lvmps_binding_store_get(st->store,
                                (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                &key, 0u, &old, NULL) == LV_OK) {
        have_old = true;
        old_active = record_is_active_locked(st, &old);
        old_gen = old.record_generation;
        old_hash = old.content_hash;
    }
    err = lvmps_binding_store_put(st->store, &req, &stored, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (have_old && old_active) {
        provider_stats_remove_locked(st, old.u.auth.auth_kind);
    }
    provider_stats_add_locked(st, stored.u.auth.auth_kind);
    side = find_side_locked(st, &stored.key, stored.record_generation,
                            stored.content_hash);
    if (side == NULL) {
        uint32_t i;
        for (i = 0u; i < LVMPS_AUTH_MAX_PROVIDERS; ++i) {
            if (!st->prov[i].used) {
                side = &st->prov[i];
                break;
            }
        }
    }
    if (side != NULL) {
        memset(side, 0, sizeof(*side));
        side->used = true;
        side->key = stored.key;
        side->generation = stored.record_generation;
        side->content_hash = stored.content_hash;
        side->auth_kind = stored.u.auth.auth_kind;
        side->provider_id_hash = stored.u.auth.provider_id_hash;
        side->provider_version = stored.u.auth.provider_version;
        side->v1 = provider_ops;
        side->m4 = m4_ops;
    }
    notify = st->binding_notify;
    notify_ctx = st->binding_notify_ctx;
    *out = stored;
    out->struct_size = (uint32_t)sizeof(*out);
    pthread_mutex_unlock(&st->lock);
    /* L0-M4-09: tell the host/mode service that the AuthBinding generation
     * changed (new binding or replacement) so DOMAIN_AUTH_PLUGIN ModeGrants
     * pinned to the old binding fail closed. Invoked outside the model lock. */
    if (notify != NULL &&
        (!have_old || old_gen != stored.record_generation ||
         old_hash != stored.content_hash)) {
        notify(notify_ctx, &stored.key, old_gen, old_hash,
               stored.record_generation, stored.content_hash, cause);
    }
    return LV_OK;
}

lv_err lvmps_auth_model_op_bind_provider(void *ctx,
                                         const lv_binding_record *request,
                                         const lv_auth_ops *provider_ops,
                                         const lv_auth_m4_ops *m4_ops,
                                         lv_binding_record *out,
                                         lv_diag *diag) {
    return op_bind_provider(ctx, request, provider_ops, m4_ops, out, diag);
}

static lv_err op_get_provider_binding(void *ctx, const lv_binding_key *key,
                                      lv_binding_record *out, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    lv_binding_record rec;
    lv_binding_validation val;
    lv_mono_time now;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || key == NULL || out == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.get_provider_binding.args",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (lvmps_auth_model_now(&now) != LV_OK) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.get_provider_binding.clock",
                       LVMPS_AUTH_DETAIL_CLOCK);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.get_provider_binding.lock",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    err = lvmps_binding_store_get(st->store,
                                  (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                  key, 0u, &rec, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    err = lvmps_binding_validate(&rec, &now, &val, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    *out = rec;
    out->struct_size = (uint32_t)sizeof(*out);
    if (val.state == (uint32_t)LV_BINDING_STATE_REVOKED) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "auth.get_provider_binding.revoked",
                       LVMPS_BINDING_DETAIL_REVOKED);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                       "auth.get_provider_binding.expired",
                       LVMPS_BINDING_DETAIL_EXPIRED);
    }
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_auth_model_op_get_provider_binding(void *ctx,
                                                const lv_binding_key *key,
                                                lv_binding_record *out,
                                                lv_diag *diag) {
    return op_get_provider_binding(ctx, key, out, diag);
}

static lv_err op_unbind_provider(void *ctx, const lv_binding_key *key,
                                 uint64_t expected_generation,
                                 const lv_binding_revoke_spec *spec,
                                 lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    lv_binding_record cur;
    lv_binding_record revoked;
    bool authorized;
    lv_auth_binding_notify_fn notify = NULL;
    void *notify_ctx = NULL;
    lv_binding_key done_key;
    uint64_t old_gen = 0u;
    uint64_t old_hash = 0u;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || key == NULL || spec == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.unbind_provider.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(&done_key, 0, sizeof(done_key));
    memset(&revoked, 0, sizeof(revoked));
    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->revoker_id_hash == 0u ||
        spec->evidence.flags != 0u || spec->evidence.reserved != 0u ||
        spec->evidence.len > LVMPS_BINDING_PROOF_MAX) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.unbind_provider.spec", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.unbind_provider.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    err = lvmps_binding_store_get(st->store,
                                  (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                  key, 0u, &cur, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (expected_generation != 0u &&
        expected_generation != cur.record_generation) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_BINDING_STALE,
                       "auth.unbind_provider.cas",
                       LVMPS_BINDING_DETAIL_GENERATION);
    }
    {
        bool kernel_scope =
            (cur.flags & LV_BINDING_FLAG_KERNEL_MATERIAL) != 0u ||
            cur.key.scope == (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT;
        bool issuer_match =
            spec->revoker_id_hash == cur.u.auth.issuer_id_hash ||
            (!cell_zero(cur.u.auth.issuer_cell) &&
             cell_eq(spec->revoker_cell, cur.u.auth.issuer_cell));
        if (kernel_scope) {
            authorized =
                spec->authority == (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH &&
                issuer_match;
            if (!authorized) {
                pthread_mutex_unlock(&st->lock);
                return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                               "auth.unbind_provider.kernel",
                               LVMPS_BINDING_DETAIL_USER_MANAGES_KERNEL);
            }
        } else {
            authorized =
                issuer_match ||
                spec->authority == (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH;
            if (!authorized) {
                pthread_mutex_unlock(&st->lock);
                return mb_fail(diag, LV_E_OUT_OF_SCOPE,
                               LV_REASON_OWNER_MISMATCH,
                               "auth.unbind_provider.unauthorized",
                               LVMPS_AUTH_DETAIL_REVOKE_UNAUTHORIZED);
            }
        }
    }
    {
        bool was_active = record_is_active_locked(st, &cur);
        err = lvmps_binding_store_revoke(
            st->store, (uint32_t)LV_BINDING_KIND_AUTH_BINDING, key,
            expected_generation, &revoked, diag);
        if (err != LV_OK) {
            pthread_mutex_unlock(&st->lock);
            return err;
        }
        if (was_active) {
            provider_stats_remove_locked(st, cur.u.auth.auth_kind);
        }
        done_key = cur.key;
        old_gen = cur.record_generation;
        old_hash = cur.content_hash;
        notify = st->binding_notify;
        notify_ctx = st->binding_notify_ctx;
    }
    pthread_mutex_unlock(&st->lock);
    /* L0-M4-09: removal/revocation invalidates ModeGrants pinned to this
     * binding generation; notify outside the lock. */
    if (notify != NULL) {
        notify(notify_ctx, &done_key, old_gen, old_hash,
               revoked.record_generation, revoked.content_hash,
               (uint32_t)LV_AUTH_BINDING_CAUSE_REVOKED);
    }
    return LV_OK;
}

lv_err lvmps_auth_model_op_unbind_provider(void *ctx,
                                           const lv_binding_key *key,
                                           uint64_t expected_generation,
                                           const lv_binding_revoke_spec *spec,
                                           lv_diag *diag) {
    return op_unbind_provider(ctx, key, expected_generation, spec, diag);
}

static lv_err op_list_provider_bindings(void *ctx, const lv_binding_key *filter,
                                        lv_binding_record *out, size_t cap,
                                        size_t *out_count, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    lv_err err;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out_count == NULL || (out == NULL && cap != 0u)) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.list_provider_bindings.args",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.list_provider_bindings.lock",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    err = lvmps_binding_store_list(st->store,
                                   (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                   filter, out, cap, out_count, diag);
    pthread_mutex_unlock(&st->lock);
    return err;
}

lv_err lvmps_auth_model_op_list_provider_bindings(void *ctx,
                                                  const lv_binding_key *filter,
                                                  lv_binding_record *out,
                                                  size_t cap,
                                                  size_t *out_count,
                                                  lv_diag *diag) {
    return op_list_provider_bindings(ctx, filter, out, cap, out_count, diag);
}

/* ------------------------------------------- L0-M4-09 binding lifecycle */

void lvmps_auth_model_set_binding_notifier(void *state,
                                           lv_auth_binding_notify_fn notify,
                                           void *ctx) {
    struct auth_model_state *st = (struct auth_model_state *)state;
    if (st == NULL) {
        return;
    }
    if (pthread_mutex_lock(&st->lock) == 0) {
        st->binding_notify = notify;
        st->binding_notify_ctx = ctx;
        pthread_mutex_unlock(&st->lock);
    }
}

/* Provider lifecycle invalidation (L0-M4-09): every current AuthBinding that
 * selects a user provider with the given identity (version 0 = any version)
 * is revoked (a new generation with FLAG_REVOKED is appended; history kept),
 * and the binding-change callback is invoked for each revoked binding after
 * the lock is released so ModeGrants pinned to it are invalidated. */
lv_err lvmps_auth_model_provider_unavailable(void *state,
                                             uint64_t provider_id_hash,
                                             uint32_t provider_version,
                                             lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)state;
    struct {
        lv_binding_key key;
        uint64_t old_gen;
        uint64_t old_hash;
        uint64_t new_gen;
        uint64_t new_hash;
    } ev[LVMPS_AUTH_MAX_PROVIDERS];
    uint32_t evn = 0u;
    uint32_t i;
    lv_auth_binding_notify_fn notify;
    void *notify_ctx;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || provider_id_hash == 0u) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.provider_unavailable.args",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.provider_unavailable.lock",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_AUTH_MAX_PROVIDERS && evn < LVMPS_AUTH_MAX_PROVIDERS;
         ++i) {
        auth_provider_side *s = &st->prov[i];
        lv_binding_record cur;
        lv_binding_record rev;
        lv_binding_validation val;
        lv_mono_time now;
        if (!s->used ||
            s->auth_kind != (uint32_t)LV_BINDING_AUTH_USER_PLUGIN ||
            s->provider_id_hash != provider_id_hash) {
            continue;
        }
        if (provider_version != 0u && s->provider_version != provider_version) {
            continue;
        }
        if (lvmps_binding_store_get(st->store,
                                    (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                    &s->key, 0u, &cur, NULL) != LV_OK) {
            continue;
        }
        if (cur.record_generation != s->generation ||
            cur.content_hash != s->content_hash ||
            (cur.flags & LV_BINDING_FLAG_REVOKED) != 0u) {
            continue; /* superseded/stale/revoked side entry */
        }
        memset(&rev, 0, sizeof(rev));
        if (lvmps_binding_store_revoke(
                st->store, (uint32_t)LV_BINDING_KIND_AUTH_BINDING, &s->key,
                0u, &rev, NULL) != LV_OK) {
            continue;
        }
        memset(&val, 0, sizeof(val));
        if (lvmps_clock_mono(&now) == LV_OK &&
            lvmps_binding_validate(&cur, &now, &val, NULL) == LV_OK &&
            val.state == (uint32_t)LV_BINDING_STATE_ACTIVE) {
            provider_stats_remove_locked(st, cur.u.auth.auth_kind);
        }
        ev[evn].key = cur.key;
        ev[evn].old_gen = cur.record_generation;
        ev[evn].old_hash = cur.content_hash;
        ev[evn].new_gen = rev.record_generation;
        ev[evn].new_hash = rev.content_hash;
        evn++;
    }
    notify = st->binding_notify;
    notify_ctx = st->binding_notify_ctx;
    pthread_mutex_unlock(&st->lock);
    if (notify != NULL) {
        for (i = 0u; i < evn; ++i) {
            notify(notify_ctx, &ev[i].key, ev[i].old_gen, ev[i].old_hash,
                   ev[i].new_gen, ev[i].new_hash,
                   (uint32_t)LV_AUTH_BINDING_CAUSE_UNAVAILABLE);
        }
    }
    return LV_OK;
}

void lvmps_auth_model_kick_binding_notify(void *state, uint32_t cause) {
    struct auth_model_state *st = (struct auth_model_state *)state;
    lv_auth_binding_notify_fn notify = NULL;
    void *ctx = NULL;
    lv_binding_key zero;
    if (st == NULL) {
        return;
    }
    if (pthread_mutex_lock(&st->lock) == 0) {
        notify = st->binding_notify;
        ctx = st->binding_notify_ctx;
        pthread_mutex_unlock(&st->lock);
    }
    if (notify != NULL) {
        memset(&zero, 0, sizeof(zero));
        notify(ctx, &zero, 0u, 0u, 0u, 0u, cause);
    }
}

/* ------------------------------------------------------------- lifecycle */

static void drop_b_for_cell_locked(struct auth_model_state *st,
                                   const lv_cell_id *cell) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_B; ++i) {
        auth_b_entry *be = &st->b[i];
        if (!be->used) {
            continue;
        }
        if (cell_eq(be->b.subject, *cell) || cell_eq(be->b.instance, *cell)) {
            lv_cell_id subj = be->b.subject;
            lvmps_auth_model_drop_b_locked(st, &subj, true);
        }
    }
    for (i = 0u; i < LVMPS_AUTH_MAX_LEDGERS; ++i) {
        auth_ledger_entry *le = &st->ledgers[i];
        if (le->used && cell_eq(le->l.subject, *cell)) {
            memset(le, 0, sizeof(*le));
        }
    }
}

static lv_err op_notify_lifecycle(void *ctx,
                                  const lv_binding_lifecycle_event *event,
                                  lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    lv_cell_info info;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || event == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.notify_lifecycle.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (event->struct_size != (uint32_t)sizeof(*event) ||
        (event->flags &
         (uint32_t)LV_BINDING_LIFECYCLE_FLAG_RESERVED_MASK) != 0u ||
        event->reserved != 0u || !lvmps_cell_id_valid(event->cell) ||
        event->kind < (uint32_t)LV_BINDING_LIFECYCLE_STOP_REQUESTED ||
        event->kind > (uint32_t)LV_BINDING_LIFECYCLE_DESTROYED) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.notify_lifecycle.fields",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.notify_lifecycle.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (lvmps_cell_core_get(st->cells, &event->cell, &info) != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "auth.notify_lifecycle.unknown", "auth.cell_unknown");
    }
    switch (event->kind) {
    case LV_BINDING_LIFECYCLE_STOP_REQUESTED:
    case LV_BINDING_LIFECYCLE_ADMISSION_CLOSED:
    case LV_BINDING_LIFECYCLE_END_TERMINAL:
        lvmps_auth_model_mark_cell_locked(st, &event->cell,
                                          AUTH_MARK_BLOCKED);
        lvmps_auth_model_invalidate_grants_locked(st, &event->cell, false);
        break;
    case LV_BINDING_LIFECYCLE_FAILED:
        lvmps_auth_model_mark_cell_locked(st, &event->cell,
                                          AUTH_MARK_BLOCKED);
        break;
    case LV_BINDING_LIFECYCLE_DESTROYED:
        /* Retain the independent grant ledger for audit/visibility; the cell
         * mark plus CellCore state make every grant unusable (decide fails
         * closed) while grant_get/list still show the retained entries. */
        lvmps_auth_model_mark_cell_locked(st, &event->cell,
                                          AUTH_MARK_BLOCKED);
        drop_b_for_cell_locked(st, &event->cell);
        break;
    case LV_BINDING_LIFECYCLE_REAUTH_REQUIRED:
        lvmps_auth_model_mark_cell_locked(st, &event->cell, AUTH_MARK_STALE);
        lvmps_auth_model_invalidate_grants_locked(st, &event->cell, false);
        drop_b_for_cell_locked(st, &event->cell);
        break;
    case LV_BINDING_LIFECYCLE_OWNER_TRANSFERRED:
        if ((event->flags & LV_BINDING_LIFECYCLE_FLAG_SAME_GENERATION) != 0u) {
            /* Same generation: independent grants remain valid under their
             * issuers and the existing B stays usable for them; parent-
             * delegated grants do not carry over (stale/fail closed). */
            lvmps_auth_model_mark_cell_locked(st, &event->cell,
                                              AUTH_MARK_TRANSFERRED);
            lvmps_auth_model_invalidate_grants_locked(st, &event->cell, true);
        } else {
            lvmps_auth_model_mark_cell_locked(st, &event->cell,
                                              AUTH_MARK_STALE);
            lvmps_auth_model_invalidate_grants_locked(st, &event->cell, false);
            drop_b_for_cell_locked(st, &event->cell);
        }
        break;
    default:
        break;
    }
    st->st.lifecycle_events += 1u;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_auth_model_op_notify_lifecycle(
    void *ctx, const lv_binding_lifecycle_event *event, lv_diag *diag) {
    return op_notify_lifecycle(ctx, event, diag);
}

/* ------------------------------------------- mode-grant host callbacks */

lv_err lvmps_auth_model_authorize_mode_grant(
    struct auth_model_state *st, const lv_binding_record *binding,
    const lv_binding_record *grant_request,
    const lv_auth_mode_grant_facts *facts, lv_auth_result *out,
    lv_diag *diag) {
    auth_provider_side *side = NULL;
    const lv_auth_m4_ops *m4 = NULL;
    lv_binding_record cur;
    lv_binding_validation val;
    lv_bytes_out encoded;
    uint8_t facts_buf[256];
    lv_auth_query query;
    lv_mono_time now;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || binding == NULL || facts == NULL || out == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.mode_grant.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    if (binding->kind != (uint32_t)LV_BINDING_KIND_AUTH_BINDING ||
        binding->u.auth.auth_kind !=
            (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                       "auth.mode_grant.kernel_default",
                       "mode.plugin_unsupported");
    }
    if (lvmps_auth_model_now(&now) != LV_OK) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.mode_grant.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.mode_grant.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(&val, 0, sizeof(val));
    err = lvmps_binding_store_get(st->store,
                                  (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                  &binding->key, 0u, &cur, diag);
    if (err == LV_OK) {
        err = lvmps_binding_validate(&cur, &now, &val, diag);
    }
    if (err != LV_OK || val.state != (uint32_t)LV_BINDING_STATE_ACTIVE ||
        cur.content_hash != binding->content_hash ||
        cur.record_generation != binding->record_generation) {
        pthread_mutex_unlock(&st->lock);
        return mb_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE,
                       "auth.mode_grant.binding_stale",
                       LVMPS_AUTH_DETAIL_BINDING_STALE);
    }
    side = find_side_locked(st, &cur.key, cur.record_generation,
                            cur.content_hash);
    if (side != NULL) {
        m4 = side->m4;
    }
    pthread_mutex_unlock(&st->lock);
    if (m4 == NULL || m4->decide_m4 == NULL ||
        (m4->caps & (uint32_t)LV_AUTH_M4_CAP_MODE_GRANT) == 0u) {
        return mb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                       "auth.mode_grant.unsupported",
                       "mode.plugin_unsupported");
    }
    memset(&encoded, 0, sizeof(encoded));
    encoded.buf = facts_buf;
    encoded.cap = sizeof(facts_buf);
    err = lvmps_auth_mode_grant_facts_encode(facts, &encoded, diag);
    if (err != LV_OK) {
        return mb_fail(diag, err,
                       err == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                              : LV_REASON_INTERNAL,
                       "auth.mode_grant.facts", LVMPS_AUTH_DETAIL_FACTS);
    }
    memset(&query, 0, sizeof(query));
    query.subject = facts->subject_cell;
    if (grant_request != NULL &&
        grant_request->kind == (uint32_t)LV_BINDING_KIND_MODE_GRANT) {
        query.owner = grant_request->u.mode.grantor_cell;
    }
    query.mode = facts->requested_mode;
    query.binding_gen = binding->record_generation;
    query.policy_version = facts->policy_version;
    query.now = now;
    query.facts.ptr = encoded.buf;
    query.facts.len = encoded.len;
    query.facts_codec = LVMPS_AUTH_FACTS_CODEC_MODE_GRANT_V1;
    query.flags = LV_AUTH_QUERY_FLAG_MODE_GRANT;
    err = m4->decide_m4(m4->ctx, &query, out);
    if (err != LV_OK) {
        memset(out, 0, sizeof(*out));
        out->verdict = LV_TRI_UNDECIDABLE;
        return mb_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_UNAVAILABLE,
                       "auth.mode_grant.provider",
                       LVMPS_AUTH_DETAIL_PROVIDER_UNAVAILABLE);
    }
    return LV_OK;
}

lv_err lvmps_auth_model_subject_relation(
    struct auth_model_state *st, const lv_binding_record *grant_request,
    uint64_t *out_relation, lv_diag *diag) {
    uint64_t rel = 0u;
    lv_cell_id subject_cell;
    bool has_subject = false;
    lv_binding_key key;
    lv_binding_record rec;
    lv_mono_time now;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || grant_request == NULL || out_relation == NULL) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.subject_relation.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    *out_relation = 0u;
    if (grant_request->kind != (uint32_t)LV_BINDING_KIND_MODE_GRANT) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.subject_relation.kind", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (lvmps_auth_model_now(&now) != LV_OK) {
        return mb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.subject_relation.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    memset(&subject_cell, 0, sizeof(subject_cell));
    if (grant_request->key.scope == (uint32_t)LV_BINDING_SCOPE_CELL &&
        lvmps_cell_id_valid(grant_request->key.cell)) {
        subject_cell = grant_request->key.cell;
        has_subject = true;
        if (lvmps_cell_id_valid(grant_request->u.mode.grantor_cell) &&
            cell_eq(subject_cell, grant_request->u.mode.grantor_cell)) {
            rel |= (uint64_t)LV_MODE_SUBJECT_REL_SELF;
        }
    } else if (grant_request->key.scope ==
                   (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT &&
               grant_request->key.component_id_hash ==
                   grant_request->u.mode.grantor_id_hash) {
        rel |= (uint64_t)LV_MODE_SUBJECT_REL_SELF;
    }
    if (has_subject && grant_request->u.mode.grantor_id_hash != 0u &&
        pthread_mutex_lock(&st->lock) == 0) {
        memset(&key, 0, sizeof(key));
        key.scope = (uint32_t)LV_BINDING_SCOPE_CELL;
        key.realm = subject_cell.realm;
        key.cell = subject_cell;
        if (lvmps_binding_store_get(st->store,
                                    (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                    &key, 0u, &rec, NULL) == LV_OK) {
            lv_binding_validation val;
            if (lvmps_binding_validate(&rec, &now, &val, NULL) == LV_OK &&
                val.state == (uint32_t)LV_BINDING_STATE_ACTIVE &&
                rec.u.auth.issuer_id_hash ==
                    grant_request->u.mode.grantor_id_hash) {
                rel |= (uint64_t)LV_MODE_SUBJECT_REL_BOUND_BY_GRANTOR;
            }
        }
        pthread_mutex_unlock(&st->lock);
    }
    *out_relation = rel;
    return LV_OK;
}



/* lv-MPS v1.11 kernel default authorization model (M4): decide / explain and
 * the AUTH hook fast-path routing for kernel-default and user providers.
 *
 * Multi-source evaluation: every current active grant of the subject (matching
 * B.instance) plus the pinned B grant is evaluated separately. Explicit deny
 * (matching Ct DENY, empty Ct, unit/ceiling overflow, P DENY) wins; any valid
 * ALLOW permits; missing coverage / no source is UNDECIDABLE/AUTH_MISSING;
 * unavailable issuer is UNDECIDABLE/AUTH_UNAVAILABLE. Parent/sibling grants are
 * never included. User provider callbacks are invoked outside the model lock.
 */
#include "../../internal/auth/auth_model_internal.h"

#include "../../internal/cell/cell_internal.h"

#include <string.h>

typedef struct eval_out {
    lv_auth_result res;
    auth_source_eval src[LVMPS_AUTH_MAX_SOURCES];
    uint32_t src_count;
    const char *detail;
} eval_out;

static void ev_zero(eval_out *ev) {
    memset(ev, 0, sizeof(*ev));
    ev->res.verdict = LV_TRI_UNDECIDABLE;
    ev->res.action = (uint32_t)LV_AUTH_UNDECIDED;
    ev->res.status = LV_OK;
    ev->res.reason = LV_REASON_AUTH_MISSING;
    ev->res.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    ev->res.evidence.version = LVMPS_AUTH_EVIDENCE_VERSION;
}

static void ev_set(eval_out *ev, lv_err status, lv_tri verdict,
                   lv_reason reason, uint32_t action, const char *detail,
                   const char *loc) {
    ev->res.status = status;
    ev->res.verdict = verdict;
    ev->res.reason = reason;
    ev->res.action = action;
    ev->detail = detail;
    lvmps_diag_clear(&ev->res.diag);
    ev->res.diag.status = status;
    ev->res.diag.reason = reason;
    ev->res.diag.component = LVMPS_AUTH_COMPONENT;
    ev->res.diag.component_version = 1u;
    ev->res.diag.location = loc;
    ev->res.diag.detail = detail;
}


static bool cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static bool handle_zero(const lv_handle *h) {
    lv_handle z;
    memset(&z, 0, sizeof(z));
    return memcmp(h, &z, sizeof(z)) == 0;
}

static auth_p_slot *find_p_by_version(struct auth_model_state *st,
                                      uint64_t version) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_P; ++i) {
        if (st->p[i].used && st->p[i].snap.snapshot_version == version) {
            return &st->p[i];
        }
    }
    return NULL;
}

/* Validate the query and decode OP facts. Returns LV_OK with a decision
 * already produced in ev (UNDECIDABLE/PROBLEM) or LV_OK with ev->res.status
 * field still OK/UNSET for continued evaluation; returns LV_E_INTERNAL only
 * for argument errors. Returns LV_E_AGAIN? not used. */
static lv_err validate_query_locked(struct auth_model_state *st,
                                    const lv_auth_query *query,
                                    lv_auth_op_facts *facts, eval_out *ev,
                                    lv_diag *diag) {
    lv_err err;

    if (query == NULL || facts == NULL || ev == NULL) {
        return LV_E_INTERNAL;
    }
    if (!lvmps_cell_id_valid(query->subject)) {
        lvmps_diag_clear(diag);
        return LV_E_INTERNAL;
    }
    if (query->mode != (uint32_t)LV_MODE_RESTRICTED &&
        query->mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        lvmps_diag_clear(diag);
        return LV_E_INTERNAL;
    }
    if ((query->flags & (uint32_t)LV_AUTH_QUERY_FLAG_RESERVED_MASK) != 0u) {
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
               (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_FACTS,
               "auth.decide.query_flags");
        return LV_OK;
    }
    if ((query->flags & (uint32_t)LV_AUTH_QUERY_FLAG_MODE_GRANT) != 0u ||
        query->facts_codec != LVMPS_AUTH_FACTS_CODEC_OP_V1 ||
        query->facts.ptr == NULL || query->facts.len == 0u) {
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
               (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_FACTS,
               "auth.decide.facts_codec");
        return LV_OK;
    }
    err = lvmps_auth_op_facts_decode(query->facts, facts, diag);
    if (err != LV_OK) {
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
               (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_FACTS,
               "auth.decide.facts_decode");
        return LV_OK;
    }
    if ((facts->flags & (uint32_t)LV_AUTH_OP_FLAG_RESERVED_MASK) != 0u ||
        facts->effect_kind > (uint32_t)LV_EFFECT_EXTERNAL) {
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
               (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_FACTS,
               "auth.decide.facts_flags");
        return LV_OK;
    }
    if (!handle_zero(&query->target)) {
        if (facts->target_type != query->target.type) {
            ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
                   (uint32_t)LV_AUTH_UNDECIDED,
                   LVMPS_AUTH_DETAIL_TARGET_MISMATCH,
                   "auth.decide.target_mismatch");
            return LV_OK;
        }
    }
    if (((query->flags & (uint32_t)LV_AUTH_QUERY_FLAG_CROSS_OBJECT) != 0u) !=
        ((facts->flags & (uint32_t)LV_AUTH_OP_FLAG_CROSS_OBJECT) != 0u)) {
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
               (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_FACTS,
               "auth.decide.cross_flag_mismatch");
        return LV_OK;
    }
    if ((facts->flags & (uint32_t)LV_AUTH_OP_FLAG_TARGET_OWNER_KNOWN) != 0u &&
        !lvmps_cell_id_valid(facts->target_owner)) {
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
               (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_FACTS,
               "auth.decide.target_owner");
        return LV_OK;
    }
    if ((facts->flags & (uint32_t)LV_AUTH_OP_FLAG_REVISION_BOUND) != 0u &&
        facts->target_revision == 0u) {
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
               (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_FACTS,
               "auth.decide.revision_bound");
        return LV_OK;
    }
    if ((facts->flags & (uint32_t)LV_AUTH_OP_FLAG_REQUIRE_PROCESS) != 0u &&
        facts->required_process == 0u) {
        ev_set(ev, LV_OK, LV_TRI_PROBLEM, LV_REASON_AUTH_DENIED,
               (uint32_t)LV_AUTH_DENY, LVMPS_AUTH_DETAIL_PROCESS_REQUIRED,
               "auth.decide.process_required");
        return LV_OK;
    }
    (void)st;
    return LV_OK;
}

static lv_err eval_one_source_locked(struct auth_model_state *st,
                                     auth_grant_entry *e, bool pinned,
                                     const lv_auth_query *query,
                                     const lv_auth_op_facts *facts,
                                     const auth_b_entry *be,
                                     const lv_mono_time *now,
                                     auth_source_eval *out) {
    lv_auth_grant *g = &e->g;
    auth_p_slot *ps;
    uint64_t ceiling;
    uint32_t i;
    bool allow_found = false;
    bool allow_satisfied = false;
    bool deny_found = false;
    bool over_limit = false;

    memset(out, 0, sizeof(*out));
    out->grant_id = g->grant_id;
    out->auth_version = g->auth_version;
    out->issuer_id_hash = g->issuer_id_hash;
    out->source_kind = g->source_kind;
    out->verdict = LV_TRI_UNDECIDABLE;
    out->reason = LV_REASON_AUTH_MISSING;

    /* Pinned grant state: superseded/revoked/expired/stale are explicit fail
     * closed. Live sources are filtered to current active grants beforehand. */
    if (pinned) {
        if (e->g.auth_version != be->b.auth_version) {
            out->verdict = LV_TRI_PROBLEM;
            out->reason = LV_REASON_AUTH_DENIED;
            out->status = LV_OK;
            out->detail = LVMPS_AUTH_DETAIL_GRANT_STALE;
            out->deny_source = true;
            return LV_OK;
        }
        if (e->revoked) {
            out->verdict = LV_TRI_PROBLEM;
            out->reason = LV_REASON_AUTH_DENIED;
            out->status = LV_OK;
            out->detail = LVMPS_AUTH_DETAIL_GRANT_REVOKED;
            out->deny_source = true;
            return LV_OK;
        }
        if (e->stale) {
            out->verdict = LV_TRI_UNDECIDABLE;
            out->reason = LV_REASON_CONSTRAINT_CHANGED;
            out->status = LV_E_CONSTRAINT_CHANGED;
            out->detail = LVMPS_AUTH_DETAIL_GRANT_STALE;
            return LV_OK;
        }
        if (lvmps_auth_model_grant_expired_locked(st, e, now)) {
            out->verdict = LV_TRI_PROBLEM;
            out->reason = LV_REASON_AUTH_DENIED;
            out->status = LV_OK;
            out->detail = LVMPS_AUTH_DETAIL_GRANT_EXPIRED;
            out->deny_source = true;
            return LV_OK;
        }
        if (!lvmps_auth_model_grant_is_current_locked(st, e)) {
            out->verdict = LV_TRI_PROBLEM;
            out->reason = LV_REASON_AUTH_DENIED;
            out->status = LV_OK;
            out->detail = LVMPS_AUTH_DETAIL_GRANT_STALE;
            out->deny_source = true;
            return LV_OK;
        }
    }
    if (!cell_eq(g->target_instance, be->b.instance)) {
        out->verdict = LV_TRI_PROBLEM;
        out->reason = LV_REASON_AUTH_DENIED;
        out->status = LV_OK;
        out->detail = LVMPS_AUTH_DETAIL_TARGET_MISMATCH;
        out->deny_source = true;
        return LV_OK;
    }
    /* Delegated parent chain: every pinned ancestor must remain current,
     * active and delegable. The walk is bounded by the public named bound
     * LVMPS_AUTH_MAX_PARENT_DEPTH (M10 WP-13): exactly that many
     * PARENT_DELEGATE hops are verified in full; needing one more hop is a
     * named, fail-closed depth rejection (LV_E_DEPTH_EXCEEDED /
     * LV_REASON_DEPTH_EXCEEDED / auth.parent_depth), never an unbounded walk
     * and never reported as a stale grant or issuer unavailability. */
    if (g->issuer_kind == (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE) {
        auth_grant_entry *child = e;
        uint32_t depth = 0u;
        for (;;) {
            auth_grant_entry *parent;
            if (child->g.issuer_kind !=
                (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE) {
                break;
            }
            if (depth == LVMPS_AUTH_MAX_PARENT_DEPTH) {
                out->verdict = LV_TRI_UNDECIDABLE;
                out->reason = LV_REASON_DEPTH_EXCEEDED;
                out->status = LV_E_DEPTH_EXCEEDED;
                out->detail = LVMPS_AUTH_DETAIL_PARENT_DEPTH;
                out->depth_exceeded = true;
                return LV_OK;
            }
            parent = lvmps_auth_model_grant_exact_locked(
                st, child->g.parent_auth_ref, child->g.parent_auth_version);
            /* A broken/revoked parent chain invalidates only this delegated
             * source (it is not an explicit deny by the subject): other
             * independent sources may still allow. With no other source the
             * aggregate fails closed (AUTH_MISSING or E_CONSTRAINT_CHANGED). */
            if (parent == NULL) {
                out->verdict = LV_TRI_UNDECIDABLE;
                out->reason = LV_REASON_AUTH_MISSING;
                out->status = LV_OK;
                out->detail = LVMPS_AUTH_DETAIL_PARENT_GRANT_MISSING;
                return LV_OK;
            }
            if (parent->revoked) {
                out->verdict = LV_TRI_UNDECIDABLE;
                out->reason = LV_REASON_AUTH_MISSING;
                out->status = LV_OK;
                out->detail = LVMPS_AUTH_DETAIL_GRANT_REVOKED;
                return LV_OK;
            }
            if (parent->stale) {
                out->verdict = LV_TRI_UNDECIDABLE;
                out->reason = LV_REASON_CONSTRAINT_CHANGED;
                out->status = LV_E_CONSTRAINT_CHANGED;
                out->detail = LVMPS_AUTH_DETAIL_GRANT_STALE;
                return LV_OK;
            }
            if (lvmps_auth_model_grant_expired_locked(st, parent, now)) {
                out->verdict = LV_TRI_UNDECIDABLE;
                out->reason = LV_REASON_AUTH_MISSING;
                out->status = LV_OK;
                out->detail = LVMPS_AUTH_DETAIL_GRANT_EXPIRED;
                return LV_OK;
            }
            if (!lvmps_auth_model_grant_is_current_locked(st, parent) ||
                (parent->g.flags & LV_AUTH_GRANT_FLAG_DELEGABLE) == 0u) {
                out->verdict = LV_TRI_UNDECIDABLE;
                out->reason = LV_REASON_AUTH_MISSING;
                out->status = LV_OK;
                out->detail = LVMPS_AUTH_DETAIL_GRANT_STALE;
                return LV_OK;
            }
            child = parent;
            depth++;
        }
    }
    /* Issuer availability. */
    if (lvmps_cell_id_valid(g->issuer_cell)) {
        if (!lvmps_auth_model_chain_ready_locked(st, &g->issuer_cell)) {
            out->verdict = LV_TRI_UNDECIDABLE;
            out->reason = LV_REASON_AUTH_UNAVAILABLE;
            out->status = LV_OK;
            out->detail = LVMPS_AUTH_DETAIL_ISSUER_UNAVAILABLE;
            out->unavailable = true;
            return LV_OK;
        }
    } else if (g->issuer_kind != (uint32_t)LV_AUTH_ISSUER_KERNEL) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->reason = LV_REASON_AUTH_UNAVAILABLE;
        out->status = LV_OK;
        out->detail = LVMPS_AUTH_DETAIL_ISSUER_UNAVAILABLE;
        out->unavailable = true;
        return LV_OK;
    }
    ps = find_p_by_version(st, g->p_ref);
    if (ps == NULL) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->reason = LV_REASON_AUTH_MISSING;
        out->status = LV_OK;
        out->detail = LVMPS_AUTH_DETAIL_CP_UNKNOWN;
        return LV_OK;
    }
    ceiling = ps->snap.param_limit_units;
    if (g->resource_limit_units != 0u &&
        (ceiling == 0u || g->resource_limit_units < ceiling)) {
        ceiling = g->resource_limit_units;
    }
    /* Explicit P DENY wins over any grant. */
    for (i = 0u; i < ps->snap.cp_count; ++i) {
        const lv_allow_entry *pe = &ps->snap.cp[i];
        if ((pe->flags & LV_ALLOW_ENTRY_DENY) == 0u) {
            continue;
        }
        if (pe->effect_kind != LVMPS_ALLOW_ANY &&
            pe->effect_kind != facts->effect_kind) {
            continue;
        }
        if (pe->target_type != 0u && pe->target_type != facts->target_type) {
            continue;
        }
        out->verdict = LV_TRI_PROBLEM;
        out->reason = LV_REASON_AUTH_DENIED;
        out->status = LV_OK;
        out->detail = LVMPS_AUTH_DETAIL_DENIED;
        out->deny_source = true;
        return LV_OK;
    }
    /* Evaluate Ct entries. */
    for (i = 0u; i < g->ct_count; ++i) {
        const lv_allow_entry *te = &e->ct[i];
        bool matches = (te->effect_kind == LVMPS_ALLOW_ANY ||
                        te->effect_kind == facts->effect_kind) &&
                       (te->target_type == 0u ||
                        te->target_type == facts->target_type);
        if (!matches) {
            continue;
        }
        if ((te->flags & LV_ALLOW_ENTRY_DENY) != 0u) {
            deny_found = true;
            continue;
        }
        allow_found = true;
        if ((te->max_units == 0u || facts->units <= te->max_units) &&
            (ceiling == 0u || facts->units <= ceiling)) {
            allow_satisfied = true;
        } else {
            over_limit = true;
        }
    }
    if (deny_found) {
        out->verdict = LV_TRI_PROBLEM;
        out->reason = LV_REASON_AUTH_DENIED;
        out->status = LV_OK;
        out->detail = LVMPS_AUTH_DETAIL_DENIED;
        out->deny_source = true;
        return LV_OK;
    }
    if (allow_satisfied) {
        out->verdict = LV_TRI_LEGAL;
        out->reason = LV_REASON_NONE;
        out->status = LV_OK;
        out->matched = true;
        out->allow_source = true;
        return LV_OK;
    }
    if (allow_found || over_limit) {
        out->verdict = LV_TRI_PROBLEM;
        out->reason = LV_REASON_AUTH_DENIED;
        out->status = LV_OK;
        out->detail = LVMPS_AUTH_DETAIL_DENIED;
        out->deny_source = true;
        return LV_OK;
    }
    if (g->ct_count == 0u) {
        out->verdict = LV_TRI_PROBLEM;
        out->reason = LV_REASON_AUTH_DENIED;
        out->status = LV_OK;
        out->detail = LVMPS_AUTH_DETAIL_DENIED;
        out->deny_source = true;
        return LV_OK;
    }
    out->verdict = LV_TRI_UNDECIDABLE;
    out->reason = LV_REASON_AUTH_MISSING;
    out->status = LV_OK;
    out->detail = LVMPS_AUTH_DETAIL_NO_COVERAGE;
    return LV_OK;
}

static uint64_t decision_evidence_digest(const struct auth_model_state *st,
                                         const auth_b_entry *be,
                                         const lv_auth_query *query,
                                         const lv_auth_op_facts *facts,
                                         const eval_out *ev) {
    uint64_t h = 0xcbf29ce484222325ULL;
    uint64_t words[24];
    uint32_t n = 0u;
    uint32_t i;
    words[n++] = st->policy_version;
    words[n++] = st->policy_generation;
    words[n++] = be->b.binding_gen;
    words[n++] = be->b.task_gen;
    words[n++] = be->b.effective_generation;
    words[n++] = be->b.plan_version;
    words[n++] = be->b.mode;
    words[n++] = query->mode;
    words[n++] = facts->effect_kind;
    words[n++] = facts->target_type;
    words[n++] = facts->units;
    words[n++] = facts->flags;
    words[n++] = (uint64_t)ev->src_count;
    for (i = 0u; i < ev->src_count && n + 2u <= 24u; ++i) {
        words[n++] = ev->src[i].grant_id;
        words[n++] = ((uint64_t)ev->src[i].auth_version << 8) |
                     (uint64_t)ev->src[i].verdict;
    }
    for (i = 0u; i < n; ++i) {
        uint32_t b;
        for (b = 0u; b < 8u; ++b) {
            h ^= (words[i] >> (8u * b)) & 0xFFu;
            h *= 0x100000001b3ULL;
        }
    }
    return h;
}

static lv_err eval_query_locked(struct auth_model_state *st,
                                const lv_auth_query *query, eval_out *ev,
                                lv_diag *diag) {
    lv_auth_op_facts facts;
    auth_b_entry *be;
    auth_plan_entry *pe;
    lv_binding_record binding;
    auth_provider_side *side = NULL;
    lv_mono_time now;
    lv_err err;
    uint32_t i;
    auth_source_ref refs[LVMPS_AUTH_MAX_SOURCES];
    uint32_t ref_count = 0u;
    uint32_t pinned_slot = UINT32_MAX;
    bool any_allow = false;
    bool any_deny = false;
    bool any_delegated = false;
    bool any_independent = false;
    bool any_unavailable = false;
    bool any_depth = false;
    bool any_stale = false;
    const char *stale_detail = NULL;
    const char *deny_detail = NULL;
    uint32_t verdict_bits = 0u;

    ev_zero(ev);
    if (lvmps_auth_model_now(&now) != LV_OK) {
        ev_set(ev, LV_E_INTERNAL, LV_TRI_UNDECIDABLE, LV_REASON_INTERNAL,
               (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_CLOCK,
               "auth.decide.clock");
        return LV_E_INTERNAL;
    }
    /* Time evidence: an explicit query.now is authoritative for expiry and
     * boot-generation checks (the gate/host supplies its clock evidence);
     * zero query.now falls back to the service clock. */
    if (query->now.ns != 0u || query->now.boot_generation != 0u) {
        now = query->now;
    }
    err = validate_query_locked(st, query, &facts, ev, diag);
    if (err != LV_OK) {
        ev_set(ev, LV_E_INTERNAL, LV_TRI_UNDECIDABLE, LV_REASON_INTERNAL,
               (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_ARGS,
               "auth.decide.args");
        return err;
    }
    if (ev->detail != NULL) {
        return LV_OK; /* facts/process rejection already decided */
    }
    if (facts.policy_version != 0u &&
        (st->policy_version == 0u ||
         facts.policy_version != st->policy_version)) {
        ev_set(ev, LV_E_CONSTRAINT_CHANGED, LV_TRI_UNDECIDABLE,
               LV_REASON_CONSTRAINT_CHANGED, (uint32_t)LV_AUTH_UNDECIDED,
               LVMPS_AUTH_DETAIL_VERSION_CHANGED, "auth.decide.policy_stale");
        return LV_OK;
    }
    be = lvmps_auth_model_find_b_locked(st, &query->subject);
    if (be == NULL) {
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_AUTH_MISSING,
               (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_BINDING_MISSING,
               "auth.decide.b_missing");
        return LV_OK;
    }
    if (be->b.binding_gen != query->binding_gen ||
        be->b.task_gen != query->task_gen) {
        ev_set(ev, LV_E_CONSTRAINT_CHANGED, LV_TRI_UNDECIDABLE,
               LV_REASON_BINDING_STALE, (uint32_t)LV_AUTH_UNDECIDED,
               LVMPS_AUTH_DETAIL_BINDING_STALE, "auth.decide.binding_versions");
        return LV_OK;
    }
    if (!lvmps_auth_model_chain_ready_locked(st, &query->subject)) {
        ev_set(ev, LV_OK, LV_TRI_PROBLEM, LV_REASON_AUTH_DENIED,
               (uint32_t)LV_AUTH_DENY, LVMPS_AUTH_DETAIL_CELL_STOPPED,
               "auth.decide.cell_state");
        return LV_OK;
    }
    err = lvmps_auth_model_resolve_actor_binding_locked(st, &query->subject,
                                                        &binding, &side, &now,
                                                        diag);
    if (err != LV_OK) {
        const char *det = (diag != NULL) ? diag->detail : NULL;
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_AUTH_MISSING,
               (uint32_t)LV_AUTH_UNDECIDED,
               det != NULL ? det : LVMPS_AUTH_DETAIL_BINDING_MISSING,
               "auth.decide.binding_resolve");
        return LV_OK;
    }
    if (binding.u.auth.auth_kind ==
        (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        ev_set(ev, LV_E_CONSTRAINT_CHANGED, LV_TRI_UNDECIDABLE,
               LV_REASON_CONSTRAINT_CHANGED, (uint32_t)LV_AUTH_UNDECIDED,
               be->b.provider_binding_hash == binding.content_hash
                   ? LVMPS_AUTH_DETAIL_WRONG_PROVIDER
                   : LVMPS_AUTH_DETAIL_BINDING_STALE,
               "auth.decide.wrong_provider");
        return LV_OK;
    }
    if (be->b.provider_binding_hash != binding.content_hash) {
        ev_set(ev, LV_E_CONSTRAINT_CHANGED, LV_TRI_UNDECIDABLE,
               LV_REASON_BINDING_STALE, (uint32_t)LV_AUTH_UNDECIDED,
               LVMPS_AUTH_DETAIL_BINDING_STALE, "auth.decide.binding_changed");
        return LV_OK;
    }
    pe = lvmps_auth_model_find_plan_locked(st, &query->subject);
    if (be->b.policy_version != st->policy_version || pe == NULL ||
        pe->p.plan_version != be->b.plan_version ||
        pe->p.policy_generation != st->policy_generation ||
        pe->p.policy_version != be->b.policy_version) {
        ev_set(ev, LV_E_CONSTRAINT_CHANGED, LV_TRI_UNDECIDABLE,
               LV_REASON_CONSTRAINT_CHANGED, (uint32_t)LV_AUTH_UNDECIDED,
               LVMPS_AUTH_DETAIL_PLAN_STALE, "auth.decide.plan_stale");
        return LV_OK;
    }
    if (query->policy_version != 0u &&
        query->policy_version != be->b.policy_version) {
        ev_set(ev, LV_E_CONSTRAINT_CHANGED, LV_TRI_UNDECIDABLE,
               LV_REASON_CONSTRAINT_CHANGED, (uint32_t)LV_AUTH_UNDECIDED,
               LVMPS_AUTH_DETAIL_VERSION_CHANGED, "auth.decide.query_policy");
        return LV_OK;
    }
    if (be->b.mode != query->mode) {
        ev_set(ev, LV_OK, LV_TRI_PROBLEM, LV_REASON_MODE_VIOLATION,
               (uint32_t)LV_AUTH_DENY, LVMPS_AUTH_DETAIL_MODE_MISMATCH,
               "auth.decide.mode");
        return LV_OK;
    }

    /* Collect sources: current active grants of the subject for B.instance,
     * plus the pinned B grant (which may be revoked/expired/stale). */
    for (i = 0u; i < LVMPS_AUTH_MAX_GRANT_ENTRIES; ++i) {
        auth_grant_entry *e = &st->grants[i];
        bool is_pinned =
            e->used && e->g.grant_id == be->b.grant_id && !e->revoked &&
            false;
        (void)is_pinned;
        if (!e->used || !lvmps_auth_model_grant_is_current_locked(st, e)) {
            continue;
        }
        if (e->g.grant_id == be->b.grant_id) {
            if (ref_count < LVMPS_AUTH_MAX_SOURCES) {
                auth_source_ref *r = &refs[ref_count];
                r->entry = e;
                r->grant_id = e->g.grant_id;
                r->auth_version = be->b.auth_version;
                r->pinned = true;
                pinned_slot = ref_count;
                ref_count++;
            }
            continue;
        }
        if (e->revoked || e->stale ||
            lvmps_auth_model_grant_expired_locked(st, e, &now)) {
            continue;
        }
        if (!cell_eq(e->g.subject, query->subject) ||
            !cell_eq(e->g.target_instance, be->b.instance)) {
            continue;
        }
        if (ref_count < LVMPS_AUTH_MAX_SOURCES) {
            auth_source_ref *r = &refs[ref_count];
            r->entry = e;
            r->grant_id = e->g.grant_id;
            r->auth_version = e->g.auth_version;
            r->pinned = false;
            ref_count++;
        }
    }
    (void)pinned_slot;

    for (i = 0u; i < ref_count; ++i) {
        auth_source_eval se;
        err = eval_one_source_locked(st, refs[i].entry, refs[i].pinned, query,
                                     &facts, be, &now, &se);
        if (err != LV_OK) {
            ev_set(ev, LV_E_INTERNAL, LV_TRI_UNDECIDABLE, LV_REASON_INTERNAL,
                   (uint32_t)LV_AUTH_UNDECIDED, LVMPS_AUTH_DETAIL_ARGS,
                   "auth.decide.source");
            return err;
        }
        ev->src[ev->src_count++] = se;
        if (se.allow_source) {
            any_allow = true;
            if (se.source_kind == (uint32_t)LV_AUTH_SOURCE_DELEGATED) {
                any_delegated = true;
            } else {
                any_independent = true;
            }
        } else if (se.deny_source) {
            if (!any_deny) {
                deny_detail = se.detail;
            }
            any_deny = true;
            verdict_bits |= 1u;
        } else if (se.depth_exceeded) {
            any_depth = true;
        } else if (se.unavailable) {
            any_unavailable = true;
        }
        if (se.status != LV_OK && !se.depth_exceeded) {
            verdict_bits |= 2u;
            if (!any_stale) {
                any_stale = true;
                stale_detail = se.detail;
            }
        }
    }
    (void)verdict_bits;
    ev->res.policy_version = be->b.policy_version;
    ev->res.evidence.digest =
        decision_evidence_digest(st, be, query, &facts, ev);
    ev->res.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    ev->res.evidence.version = LVMPS_AUTH_EVIDENCE_VERSION;
    ev->res.evidence.data = NULL;
    ev->res.evidence.len = 0u;
    ev->res.evidence.flags = 0u;
    ev->res.evidence.reserved = 0u;
    if (any_deny) {
        ev_set(ev, LV_OK, LV_TRI_PROBLEM, LV_REASON_AUTH_DENIED,
               (uint32_t)LV_AUTH_DENY, deny_detail, "auth.decide.aggregate");
        ev->res.flags = LV_AUTH_RESULT_FLAG_EXPLICIT_DEFAULT;
        if (facts.response_deadline.ns != 0u) {
            ev->res.flags |= LV_AUTH_RESULT_FLAG_RESPONSE_DEADLINE;
        }
        st->st.denies += 1u;
    } else if (any_allow) {
        uint32_t flags = LV_AUTH_RESULT_FLAG_EXPLICIT_DEFAULT;
        ev_set(ev, LV_OK, LV_TRI_LEGAL, LV_REASON_NONE,
               (uint32_t)LV_AUTH_ALLOW, NULL, "auth.decide.aggregate");
        if (any_delegated) {
            flags |= LV_AUTH_RESULT_FLAG_DELEGATED_SOURCE;
        }
        if (any_independent) {
            flags |= LV_AUTH_RESULT_FLAG_INDEPENDENT_SOURCE;
        }
        if (facts.response_deadline.ns != 0u) {
            flags |= LV_AUTH_RESULT_FLAG_RESPONSE_DEADLINE;
        }
        ev->res.flags = flags;
        st->st.allows += 1u;
        st->st.explicit_default_decisions += 1u;
    } else if (any_depth) {
        /* Named bounded rejection: a delegated source exceeded
         * LVMPS_AUTH_MAX_PARENT_DEPTH and no source allowed or explicitly
         * denied. Fail closed with the depth bound, not a stale grant. */
        ev_set(ev, LV_E_DEPTH_EXCEEDED, LV_TRI_UNDECIDABLE,
               LV_REASON_DEPTH_EXCEEDED, (uint32_t)LV_AUTH_UNDECIDED,
               LVMPS_AUTH_DETAIL_PARENT_DEPTH, "auth.decide.parent_depth");
        ev->res.flags = LV_AUTH_RESULT_FLAG_EXPLICIT_DEFAULT;
        st->st.undecidables += 1u;
    } else if (any_stale) {
        ev_set(ev, LV_E_CONSTRAINT_CHANGED, LV_TRI_UNDECIDABLE,
               LV_REASON_CONSTRAINT_CHANGED, (uint32_t)LV_AUTH_UNDECIDED,
               stale_detail != NULL ? stale_detail : LVMPS_AUTH_DETAIL_GRANT_STALE,
               "auth.decide.aggregate_stale");
        ev->res.flags = LV_AUTH_RESULT_FLAG_EXPLICIT_DEFAULT;
        st->st.undecidables += 1u;
    } else if (any_unavailable) {
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_AUTH_UNAVAILABLE,
               (uint32_t)LV_AUTH_UNDECIDED,
               LVMPS_AUTH_DETAIL_ISSUER_UNAVAILABLE,
               "auth.decide.aggregate");
        st->st.undecidables += 1u;
    } else {
        ev_set(ev, LV_OK, LV_TRI_UNDECIDABLE, LV_REASON_AUTH_MISSING,
               (uint32_t)LV_AUTH_UNDECIDED,
               ref_count > 0u ? LVMPS_AUTH_DETAIL_NO_COVERAGE
                              : LVMPS_AUTH_DETAIL_BINDING_MISSING,
               "auth.decide.aggregate");
        st->st.undecidables += 1u;
    }
    if (ev->res.flags == 0u) {
        ev->res.flags = LV_AUTH_RESULT_FLAG_EXPLICIT_DEFAULT;
    }
    for (i = 0u; i < ev->src_count; ++i) {
        if (ev->src[i].allow_source) {
            st->st.source_allows += 1u;
        } else if (ev->src[i].deny_source) {
            st->st.source_denies += 1u;
        }
    }
    return LV_OK;
}

static lv_err op_decide(void *ctx, const lv_auth_query *query,
                        lv_auth_result *out, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    eval_out ev;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_E_INTERNAL;
    out->action = (uint32_t)LV_AUTH_UNDECIDED;
    if (st == NULL || query == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return LV_E_INTERNAL;
    }
    err = eval_query_locked(st, query, &ev, diag);
    pthread_mutex_unlock(&st->lock);
    *out = ev.res;
    if (diag != NULL) {
        *diag = ev.res.diag;
    }
    return err;
}

static lv_err op_explain(void *ctx, const lv_auth_query *query,
                         lv_auth_source_info *out, size_t cap,
                         size_t *out_count, lv_auth_result *out_result,
                         lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    eval_out ev;
    lv_err err;
    size_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out_count == NULL || out_result == NULL ||
        (out == NULL && cap != 0u)) {
        return LV_E_INTERNAL;
    }
    *out_count = 0u;
    memset(out_result, 0, sizeof(*out_result));
    out_result->verdict = LV_TRI_UNDECIDABLE;
    out_result->status = LV_E_INTERNAL;
    out_result->action = (uint32_t)LV_AUTH_UNDECIDED;
    if (st == NULL || query == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return LV_E_INTERNAL;
    }
    err = eval_query_locked(st, query, &ev, diag);
    pthread_mutex_unlock(&st->lock);
    *out_result = ev.res;
    if (diag != NULL) {
        *diag = ev.res.diag;
    }
    *out_count = ev.src_count;
    if (err != LV_OK) {
        return err;
    }
    for (i = 0u; i < (size_t)ev.src_count && i < cap; ++i) {
        lv_auth_source_info *si = &out[i];
        memset(si, 0, sizeof(*si));
        si->struct_size = (uint32_t)sizeof(*si);
        si->source_kind = ev.src[i].source_kind;
        si->verdict = (uint32_t)ev.src[i].verdict;
        si->matched = ev.src[i].matched ? 1u : 0u;
        si->grant_id = ev.src[i].grant_id;
        si->auth_version = ev.src[i].auth_version;
        si->issuer_id_hash = ev.src[i].issuer_id_hash;
        si->policy_version = ev.res.policy_version;
        si->status = ev.src[i].status;
        si->reason = ev.src[i].reason;
    }
    if ((size_t)ev.src_count > cap) {
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

lv_err lvmps_auth_model_op_decide(void *ctx, const lv_auth_query *query,
                                  lv_auth_result *out, lv_diag *diag) {
    return op_decide(ctx, query, out, diag);
}

lv_err lvmps_auth_model_op_explain(void *ctx, const lv_auth_query *query,
                                   lv_auth_source_info *out, size_t cap,
                                   size_t *out_count,
                                   lv_auth_result *out_result, lv_diag *diag) {
    return op_explain(ctx, query, out, cap, out_count, out_result, diag);
}

/* ---------------------------------------------------------- AUTH hook path */

static void emit_provider_fault(struct auth_model_state *st,
                                const lv_gate_request *request,
                                lv_reason reason, lv_err err) {
    lv_fault_record fr;
    lv_diag fd;
    if (st == NULL || st->faults == NULL || request == NULL) {
        return;
    }
    memset(&fr, 0, sizeof(fr));
    fr.subject = request->actor;
    fr.op = request->op;
    fr.mode = request->mode;
    fr.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
    fr.reason = (uint32_t)reason;
    fr.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
    fr.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
    fr.flags = 0u;
    fr.fallback_used = 1u;
    fr.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    fr.evidence.version = LVMPS_AUTH_EVIDENCE_VERSION;
    fr.evidence.digest = (uint64_t)err;
    lvmps_diag_clear(&fd);
    (void)lvmps_fault_emit(st->faults, &fr, &fd);
}

static lv_err hook_from_eval(const eval_out *ev, lv_hook_decision *out) {
    memset(out, 0, sizeof(*out));
    out->evidence = ev->res.evidence;
    out->diag = ev->res.diag;
    out->status = ev->res.status;
    out->verdict = ev->res.verdict;
    out->reason = ev->res.reason;
    if (out->diag.detail == NULL) {
        out->diag.detail = ev->detail;
    }
    if (out->verdict != LV_TRI_LEGAL || out->status != LV_OK) {
        if (out->verdict == LV_TRI_LEGAL) {
            out->verdict = LV_TRI_UNDECIDABLE;
        }
    }
    return LV_OK;
}

static lv_err hook_user_provider(struct auth_model_state *st,
                                 const lv_gate_request *request,
                                 const lv_auth_local_binding *b,
                                 const auth_provider_side *side,
                                 const lv_auth_ops *v1, lv_hook_decision *out) {
    lv_auth_op_facts facts;
    lv_bytes_out enc;
    uint8_t fbuf[256];
    lv_auth_query query;
    lv_auth_result res;
    lv_mono_time now;
    lv_err err;

    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_OK;
    out->reason = LV_REASON_AUTH_UNAVAILABLE;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = LVMPS_AUTH_EVIDENCE_VERSION;
    lvmps_diag_clear(&out->diag);
    out->diag.component = LVMPS_AUTH_COMPONENT;
    out->diag.component_version = 1u;
    out->diag.location = "auth.hook.provider";
    if (v1 == NULL || v1->decide == NULL) {
        out->diag.detail = LVMPS_AUTH_DETAIL_PROVIDER_UNAVAILABLE;
        return LV_OK;
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        lvmps_mk_diag_set(&out->diag, LV_OK, LV_REASON_AUTH_UNAVAILABLE, 0u,
                          LVMPS_AUTH_COMPONENT, "auth.hook.clock");
        out->diag.detail = LVMPS_AUTH_DETAIL_CLOCK;
        return LV_OK;
    }
    memset(&facts, 0, sizeof(facts));
    facts.struct_size = (uint32_t)sizeof(facts);
    facts.flags = 0u;
    facts.effect_kind = request->effect_kind;
    facts.target_type = request->target_type != 0u
                            ? request->target_type
                            : (!handle_zero(&request->target)
                                   ? request->target.type
                                   : 0u);
    facts.units = request->reserved_units;
    facts.target_owner = (lv_cell_id){0u, 0u, 0u};
    facts.policy_version = 0u;
    memset(&enc, 0, sizeof(enc));
    enc.buf = fbuf;
    enc.cap = sizeof(fbuf);
    if (lvmps_auth_op_facts_encode(&facts, &enc, NULL) != LV_OK) {
        out->diag.detail = LVMPS_AUTH_DETAIL_FACTS;
        return LV_OK;
    }
    memset(&query, 0, sizeof(query));
    query.op = request->op;
    query.subject = request->actor;
    query.target = request->target;
    query.kind = request->effect_kind;
    query.mode = request->mode;
    query.binding_gen = request->versions.binding_gen;
    query.task_gen = request->versions.task_gen;
    query.view_epoch = request->versions.view_epoch;
    query.policy_version = b->policy_version;
    query.deadline = request->deadline;
    query.now = now;
    query.facts.ptr = enc.buf;
    query.facts.len = enc.len;
    query.facts_codec = LVMPS_AUTH_FACTS_CODEC_OP_V1;
    query.flags = 0u;
    memset(&res, 0, sizeof(res));
    res.verdict = LV_TRI_UNDECIDABLE;
    err = v1->decide(v1->ctx, &query, &res);
    (void)side;
    if (err != LV_OK || res.status != LV_OK) {
        emit_provider_fault(st, request, LV_REASON_AUTH_UNAVAILABLE,
                            err != LV_OK ? err : res.status);
        out->diag.status = LV_OK;
        out->diag.reason = LV_REASON_AUTH_UNAVAILABLE;
        out->diag.detail = (err != LV_OK || res.status != LV_OK)
                               ? LVMPS_AUTH_DETAIL_PROVIDER_FAILED
                               : out->diag.detail;
        return LV_OK;
    }
    if (res.verdict == LV_TRI_LEGAL &&
        res.policy_version != query.policy_version) {
        out->status = LV_E_CONSTRAINT_CHANGED;
        out->reason = LV_REASON_CONSTRAINT_CHANGED;
        out->diag.detail = LVMPS_AUTH_DETAIL_VERSION_CHANGED;
        return LV_OK;
    }
    out->evidence = res.evidence;
    if (res.verdict == LV_TRI_LEGAL) {
        out->verdict = LV_TRI_LEGAL;
        out->status = LV_OK;
        out->reason = LV_REASON_NONE;
        out->diag.detail = NULL;
    } else if (res.verdict == LV_TRI_PROBLEM) {
        out->verdict = LV_TRI_PROBLEM;
        out->status = LV_OK;
        out->reason = res.reason != LV_REASON_NONE ? res.reason
                                                   : LV_REASON_AUTH_DENIED;
        out->diag.detail = res.diag.detail != NULL ? res.diag.detail
                                                   : LVMPS_AUTH_DETAIL_DENIED;
    } else if (res.verdict == LV_TRI_UNDECIDABLE) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->status = LV_OK;
        out->reason = res.reason != LV_REASON_NONE ? res.reason
                                                   : LV_REASON_AUTH_MISSING;
        out->diag.detail = res.diag.detail;
    } else {
        emit_provider_fault(st, request, LV_REASON_AUTH_UNAVAILABLE,
                            LV_E_INTERNAL);
        out->verdict = LV_TRI_UNDECIDABLE;
        out->status = LV_OK;
        out->reason = LV_REASON_AUTH_UNAVAILABLE;
        out->diag.detail = LVMPS_AUTH_DETAIL_PROVIDER_FAILED;
    }
    return LV_OK;
}

lv_err lvmps_auth_model_hook_eval_locked(struct auth_model_state *st,
                                         const lv_gate_request *request,
                                         lv_hook_decision *out) {
    lv_auth_local_binding b;
    auth_provider_side *side = NULL;
    lv_auth_ops const *v1 = NULL;
    lv_binding_record binding;
    lv_auth_query query;
    lv_auth_op_facts facts;
    lv_bytes_out enc;
    uint8_t fbuf[256];
    lv_mono_time now;
    eval_out ev;
    lv_err err;

    if (out == NULL || st == NULL || request == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_OK;
    out->reason = LV_REASON_AUTH_MISSING;
    lvmps_diag_clear(&out->diag);
    out->diag.component = LVMPS_AUTH_COMPONENT;
    out->diag.component_version = 1u;
    out->diag.location = "auth.hook.evaluate";
    if (lvmps_auth_model_now(&now) != LV_OK) {
        return LV_OK;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (!st->active) {
        pthread_mutex_unlock(&st->lock);
        return LV_OK;
    }
    {
        auth_b_entry *be = lvmps_auth_model_find_b_locked(st, &request->actor);
        if (be == NULL) {
            pthread_mutex_unlock(&st->lock);
            out->diag.detail = LVMPS_AUTH_DETAIL_BINDING_MISSING;
            return LV_OK;
        }
        b = be->b;
    }
    if (b.auth_version != 0u &&
        request->versions.auth_version != b.auth_version) {
        pthread_mutex_unlock(&st->lock);
        out->status = LV_E_CONSTRAINT_CHANGED;
        out->reason = LV_REASON_VERSION_MISMATCH;
        out->diag.detail = LVMPS_AUTH_DETAIL_BINDING_STALE;
        return LV_OK;
    }
    err = lvmps_auth_model_resolve_actor_binding_locked(st, &request->actor,
                                                        &binding, &side, &now,
                                                        NULL);
    if (err != LV_OK) {
        /* Expired/revoked/corrupt/missing binding: fail closed, no fallback.
         * L0-M4-09: kick the binding-change callback so ModeGrants pinned to a
         * now-invalid AuthBinding are invalidated (host revalidates). */
        pthread_mutex_unlock(&st->lock);
        lvmps_auth_model_kick_binding_notify(
            st, (uint32_t)LV_AUTH_BINDING_CAUSE_UNAVAILABLE);
        if (err == LV_E_OUT_OF_SCOPE || err == LV_E_LEASE_EXPIRED ||
            err == LV_E_TYPE_MISMATCH) {
            out->diag.detail = LVMPS_AUTH_DETAIL_BINDING_CORRUPT;
            return LV_OK;
        }
        out->diag.detail = LVMPS_AUTH_DETAIL_BINDING_MISSING;
        return LV_OK;
    }
    if (binding.u.auth.auth_kind == (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        if (side != NULL) {
            v1 = side->v1;
        }
        if (b.binding_gen != request->versions.binding_gen ||
            b.task_gen != request->versions.task_gen) {
            pthread_mutex_unlock(&st->lock);
            out->status = LV_E_CONSTRAINT_CHANGED;
            out->reason = LV_REASON_BINDING_STALE;
            out->diag.detail = LVMPS_AUTH_DETAIL_BINDING_STALE;
            return LV_OK;
        }
        if (b.provider_binding_hash != binding.content_hash) {
            pthread_mutex_unlock(&st->lock);
            out->status = LV_E_CONSTRAINT_CHANGED;
            out->reason = LV_REASON_BINDING_STALE;
            out->diag.detail = LVMPS_AUTH_DETAIL_BINDING_STALE;
            return LV_OK;
        }
        pthread_mutex_unlock(&st->lock);
        if (side == NULL) {
            /* L0-M4-09: user binding without registered provider ops means the
             * provider is unavailable; revoke its bindings and notify so
             * DOMAIN_AUTH_PLUGIN ModeGrants fail closed immediately. */
            (void)lvmps_auth_model_provider_unavailable(
                st, binding.u.auth.provider_id_hash,
                binding.u.auth.provider_version, NULL);
        }
        return hook_user_provider(st, request, &b, side, v1, out);
    }
    /* Kernel default: evaluate the model under the lock. */
    memset(&facts, 0, sizeof(facts));
    facts.struct_size = (uint32_t)sizeof(facts);
    facts.effect_kind = request->effect_kind;
    facts.target_type = request->target_type != 0u
                            ? request->target_type
                            : (!handle_zero(&request->target)
                                   ? request->target.type
                                   : 0u);
    facts.units = request->reserved_units;
    facts.target_owner = (lv_cell_id){0u, 0u, 0u};
    memset(&enc, 0, sizeof(enc));
    enc.buf = fbuf;
    enc.cap = sizeof(fbuf);
    if (lvmps_auth_op_facts_encode(&facts, &enc, NULL) != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        out->diag.detail = LVMPS_AUTH_DETAIL_FACTS;
        return LV_OK;
    }
    memset(&query, 0, sizeof(query));
    query.op = request->op;
    query.subject = request->actor;
    query.target = request->target;
    query.kind = request->effect_kind;
    query.mode = request->mode;
    query.binding_gen = request->versions.binding_gen;
    query.task_gen = request->versions.task_gen;
    query.view_epoch = request->versions.view_epoch;
    query.policy_version = 0u;
    query.deadline = request->deadline;
    query.now = now;
    query.facts.ptr = enc.buf;
    query.facts.len = enc.len;
    query.facts_codec = LVMPS_AUTH_FACTS_CODEC_OP_V1;
    query.flags = 0u;
    err = eval_query_locked(st, &query, &ev, NULL);
    pthread_mutex_unlock(&st->lock);
    if (err != LV_OK) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->status = LV_OK;
        out->reason = LV_REASON_AUTH_UNAVAILABLE;
        out->diag.detail = LVMPS_AUTH_DETAIL_ARGS;
        return LV_OK;
    }
    return hook_from_eval(&ev, out);
}

/* decide/explain ops call this with lock held; see op_decide/op_explain. */

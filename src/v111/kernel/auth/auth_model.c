/* lv-MPS v1.11 kernel default authorization model (M4): state, P, T, stats.
 *
 * Implements the M4 addendum of kernel/auth.h in the kplug.kernel_auth
 * instance: capability snapshots P, grants T (parent-delegated and
 * independent), multi-source evaluation (auth_model_decide.c), local binding
 * B, runtime ledger L, policy/plan and provider binding host
 * (auth_model_bind.c). See internal/auth/auth_model_internal.h for state.
 *
 * All control-plane operations take the model mutex. The AUTH hook also takes
 * it for bounded in-memory decision work; user provider callbacks are invoked
 * outside the lock (auth_model_decide.c releases it around provider calls).
 */
#include "../../internal/auth/auth_model_internal.h"

#include "../../internal/cell/cell_internal.h"
#include "../../internal/cell/gate_internal.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define AUTH_MAX_CHAIN 32u

lv_err lvmps_auth_model_install_ops(struct auth_model_state *st);

/* ------------------------------------------------------------- diagnostics */

static lv_err am_fail(lv_diag *diag, lv_err err, lv_reason reason,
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

/* ------------------------------------------------------------- byte writer */

typedef struct am_writer {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool overflow;
} am_writer;

static void amw_u32(am_writer *w, uint32_t v) {
    uint32_t i;
    if (w->overflow || w->len + 4u > w->cap) {
        w->overflow = true;
        return;
    }
    for (i = 0u; i < 4u; ++i) {
        w->buf[w->len + i] = (uint8_t)(v >> (8u * i));
    }
    w->len += 4u;
}

static void amw_u64(am_writer *w, uint64_t v) {
    uint32_t i;
    if (w->overflow || w->len + 8u > w->cap) {
        w->overflow = true;
        return;
    }
    for (i = 0u; i < 8u; ++i) {
        w->buf[w->len + i] = (uint8_t)(v >> (8u * i));
    }
    w->len += 8u;
}

static void amw_cell(am_writer *w, lv_cell_id c) {
    amw_u64(w, c.realm);
    amw_u64(w, c.instance);
    amw_u64(w, c.generation);
}

static void amw_time(am_writer *w, lv_mono_time t) {
    amw_u64(w, t.ns);
    amw_u64(w, t.boot_generation);
}

static bool time_nonzero(lv_mono_time t) {
    return t.ns != 0u || t.boot_generation != 0u;
}

lv_err lvmps_auth_model_now(lv_mono_time *out) {
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    return lvmps_clock_mono(out);
}

/* ------------------------------------------------------- lifecycle marks */

static auth_cell_mark *find_mark_locked(struct auth_model_state *st,
                                        const lv_cell_id *cell) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_MARKS; ++i) {
        auth_cell_mark *m = &st->marks[i];
        if (m->used && m->cell.realm == cell->realm &&
            m->cell.instance == cell->instance &&
            m->cell.generation == cell->generation) {
            return m;
        }
    }
    return NULL;
}

void lvmps_auth_model_mark_cell_locked(struct auth_model_state *st,
                                      const lv_cell_id *cell, uint32_t flags) {
    auth_cell_mark *m = find_mark_locked(st, cell);
    if (m == NULL) {
        uint32_t i;
        for (i = 0u; i < LVMPS_AUTH_MAX_MARKS; ++i) {
            if (!st->marks[i].used) {
                m = &st->marks[i];
                m->used = true;
                m->cell = *cell;
                m->flags = 0u;
                break;
            }
        }
    }
    if (m != NULL) {
        m->flags |= flags;
    }
}

/* A Cell chain is ready when the cell and every ancestor are READY/RUNNING
 * and none carries a BLOCKED lifecycle mark. Unknown cells are not ready. */
bool lvmps_auth_model_chain_ready_locked(const struct auth_model_state *st,
                                         const lv_cell_id *cell) {
    lv_cell_id cur;
    uint32_t depth;
    if (st == NULL || st->cells == NULL || cell == NULL ||
        !lvmps_cell_id_valid(*cell)) {
        return false;
    }
    cur = *cell;
    for (depth = 0u; depth < AUTH_MAX_CHAIN; ++depth) {
        lv_cell_info info;
        auth_cell_mark *m;
        if (lvmps_cell_core_get(st->cells, &cur, &info) != LV_OK) {
            return false;
        }
        if (info.state != (uint32_t)LV_CELL_READY &&
            info.state != (uint32_t)LV_CELL_RUNNING) {
            return false;
        }
        m = find_mark_locked((struct auth_model_state *)st, &cur);
        if (m != NULL && (m->flags & AUTH_MARK_BLOCKED) != 0u) {
            return false;
        }
        if (info.parent.realm == 0u && info.parent.instance == 0u &&
            info.parent.generation == 0u) {
            return true;
        }
        cur = info.parent;
    }
    return false;
}

bool lvmps_auth_model_cell_blocked_locked(const struct auth_model_state *st,
                                          const lv_cell_id *cell) {
    return !lvmps_auth_model_chain_ready_locked(st, cell);
}

lv_err lvmps_auth_model_cell_ready_locked(const struct auth_model_state *st,
                                          const lv_cell_id *cell,
                                          bool require_running) {
    lv_cell_info info;
    if (st == NULL || st->cells == NULL || cell == NULL ||
        !lvmps_cell_id_valid(*cell)) {
        return LV_E_INTERNAL;
    }
    if (lvmps_cell_core_get(st->cells, cell, &info) != LV_OK) {
        return LV_E_STALE_HANDLE;
    }
    if (info.state == (uint32_t)LV_CELL_READY &&
        (require_running || true)) {
        return LV_OK;
    }
    if (info.state == (uint32_t)LV_CELL_RUNNING) {
        return LV_OK;
    }
    return LV_E_NOT_READY;
}

/* ----------------------------------------------------------- grant helpers */

auth_grant_entry *lvmps_auth_model_grant_latest_locked(
    struct auth_model_state *st, uint64_t grant_id) {
    auth_grant_entry *best = NULL;
    uint32_t i;
    if (grant_id == 0u) {
        return NULL;
    }
    for (i = 0u; i < LVMPS_AUTH_MAX_GRANT_ENTRIES; ++i) {
        auth_grant_entry *e = &st->grants[i];
        if (!e->used || e->g.grant_id != grant_id) {
            continue;
        }
        if (best == NULL || e->g.auth_version > best->g.auth_version) {
            best = e;
        }
    }
    return best;
}

auth_grant_entry *lvmps_auth_model_grant_exact_locked(
    struct auth_model_state *st, uint64_t grant_id, uint64_t auth_version) {
    uint32_t i;
    if (grant_id == 0u || auth_version == 0u) {
        return NULL;
    }
    for (i = 0u; i < LVMPS_AUTH_MAX_GRANT_ENTRIES; ++i) {
        auth_grant_entry *e = &st->grants[i];
        if (e->used && e->g.grant_id == grant_id &&
            e->g.auth_version == auth_version) {
            return e;
        }
    }
    return NULL;
}

bool lvmps_auth_model_grant_is_current_locked(const struct auth_model_state *st,
                                              const auth_grant_entry *e) {
    auth_grant_entry *latest;
    if (e == NULL || !e->used) {
        return false;
    }
    latest = lvmps_auth_model_grant_latest_locked(
        (struct auth_model_state *)st, e->g.grant_id);
    return latest == e;
}

bool lvmps_auth_model_grant_expired_locked(const struct auth_model_state *st,
                                           const auth_grant_entry *e,
                                           const lv_mono_time *now) {
    (void)st;
    if (e == NULL || e->g.expires_at.ns == 0u) {
        return false;
    }
    if (now == NULL || now->boot_generation != e->g.expires_at.boot_generation) {
        return true;
    }
    return now->ns >= e->g.expires_at.ns;
}

void lvmps_auth_model_grant_output(const struct auth_model_state *st,
                                   const auth_grant_entry *e,
                                   const lv_mono_time *now, bool is_latest,
                                   lv_auth_grant *out) {
    if (e == NULL || out == NULL) {
        return;
    }
    *out = e->g;
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = e->g.flags;
    if (e->revoked) {
        out->flags |= LV_AUTH_GRANT_FLAG_REVOKED;
    }
    if (!is_latest) {
        out->flags |= LV_AUTH_GRANT_FLAG_SUPERSEDED;
    }
    if (lvmps_auth_model_grant_expired_locked(st, e, now)) {
        out->flags |= LV_AUTH_GRANT_FLAG_EXPIRED;
    }
    out->ct = e->ct;
    out->ct_count = e->g.ct_count;
    out->authority_proof.data = e->proof;
    out->authority_proof.len = e->g.authority_proof.len;
    out->content_hash = e->content_hash;
}

auth_b_entry *lvmps_auth_model_find_b_locked(struct auth_model_state *st,
                                             const lv_cell_id *subject) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_B; ++i) {
        if (st->b[i].used && st->b[i].b.subject.realm == subject->realm &&
            st->b[i].b.subject.instance == subject->instance &&
            st->b[i].b.subject.generation == subject->generation) {
            return &st->b[i];
        }
    }
    return NULL;
}

auth_ledger_entry *lvmps_auth_model_find_ledger_locked(
    struct auth_model_state *st, const lv_cell_id *subject) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_LEDGERS; ++i) {
        if (st->ledgers[i].used &&
            st->ledgers[i].l.subject.realm == subject->realm &&
            st->ledgers[i].l.subject.instance == subject->instance &&
            st->ledgers[i].l.subject.generation == subject->generation) {
            return &st->ledgers[i];
        }
    }
    return NULL;
}

auth_plan_entry *lvmps_auth_model_find_plan_locked(struct auth_model_state *st,
                                                   const lv_cell_id *subject) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_PLANS; ++i) {
        if (st->plans[i].used && st->plans[i].p.subject.realm == subject->realm &&
            st->plans[i].p.subject.instance == subject->instance &&
            st->plans[i].p.subject.generation == subject->generation) {
            return &st->plans[i];
        }
    }
    return NULL;
}

void lvmps_auth_model_invalidate_grants_locked(struct auth_model_state *st,
                                               const lv_cell_id *cell,
                                               bool delegated_only) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_GRANT_ENTRIES; ++i) {
        auth_grant_entry *e = &st->grants[i];
        bool hit_subject;
        bool hit_target;
        bool hit_issuer;
        if (!e->used) {
            continue;
        }
        if (delegated_only &&
            e->g.issuer_kind != (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE) {
            continue;
        }
        hit_subject = e->g.subject.realm == cell->realm &&
                      e->g.subject.instance == cell->instance &&
                      e->g.subject.generation == cell->generation;
        hit_target = e->g.target_instance.realm == cell->realm &&
                     e->g.target_instance.instance == cell->instance &&
                     e->g.target_instance.generation == cell->generation;
        hit_issuer = e->g.issuer_cell.realm == cell->realm &&
                     e->g.issuer_cell.instance == cell->instance &&
                     e->g.issuer_cell.generation == cell->generation;
        if (hit_subject || hit_target || (hit_issuer && !delegated_only)) {
            e->stale = true;
        }
    }
}

void lvmps_auth_model_drop_b_locked(struct auth_model_state *st,
                                    const lv_cell_id *subject,
                                    bool drop_ledger) {
    auth_b_entry *be = lvmps_auth_model_find_b_locked(st, subject);
    auth_ledger_entry *le;
    if (be != NULL) {
        memset(be, 0, sizeof(*be));
    }
    if (drop_ledger) {
        le = lvmps_auth_model_find_ledger_locked(st, subject);
        if (le != NULL) {
            memset(le, 0, sizeof(*le));
        }
    }
}

void lvmps_auth_model_note_convergence_locked(struct auth_model_state *st,
                                              const lv_cell_id *subject,
                                              lv_mono_time deadline) {
    auth_ledger_entry *le = lvmps_auth_model_find_ledger_locked(st, subject);
    if (le == NULL) {
        return;
    }
    le->pending_convergence_ops += 1u;
    if (deadline.ns != 0u) {
        if (le->response_deadline.ns == 0u ||
            deadline.ns > le->response_deadline.ns) {
            le->response_deadline = deadline;
        }
    } else if (le->response_deadline.ns == 0u) {
        lv_mono_time now;
        if (lvmps_clock_mono(&now) == LV_OK) {
            le->response_deadline.ns = now.ns;
            le->response_deadline.boot_generation = now.boot_generation;
        }
    }
}

/* --------------------------------------------------- P capability snapshots */

static auth_p_slot *find_p_locked(struct auth_model_state *st,
                                  uint64_t snapshot_version) {
    uint32_t i;
    if (snapshot_version == 0u) {
        return NULL;
    }
    for (i = 0u; i < LVMPS_AUTH_MAX_P; ++i) {
        if (st->p[i].used &&
            st->p[i].snap.snapshot_version == snapshot_version) {
            return &st->p[i];
        }
    }
    return NULL;
}

static bool allow_entry_valid(const lv_allow_entry *e) {
    if (e->reserved != 0u) {
        return false;
    }
    if ((e->flags & ~(uint32_t)LV_ALLOW_ENTRY_DENY) != 0u) {
        return false;
    }
    if (e->effect_kind != LVMPS_ALLOW_ANY &&
        e->effect_kind > (uint32_t)LV_EFFECT_EXTERNAL) {
        return false;
    }
    return true;
}

static uint64_t p_content_hash(const lv_auth_capability_snapshot *s,
                               const lv_allow_entry *cp) {
    uint8_t buf[2048];
    am_writer w;
    uint32_t i;
    memset(&w, 0, sizeof(w));
    w.buf = buf;
    w.cap = sizeof(buf);
    amw_u64(&w, s->type_content_hash);
    amw_u64(&w, s->impl_version);
    amw_u64(&w, s->param_limit_units);
    amw_u64(&w, s->compiled_rule_version);
    amw_u64(&w, s->cp_view_id);
    amw_u64(&w, s->cp_view_version);
    amw_u32(&w, s->cp_count);
    amw_u32(&w, s->cp_format);
    amw_u64(&w, s->source_ref);
    for (i = 0u; i < s->cp_count; ++i) {
        amw_u32(&w, cp[i].effect_kind);
        amw_u32(&w, cp[i].target_type);
        amw_u32(&w, cp[i].flags);
        amw_u32(&w, cp[i].reserved);
        amw_u64(&w, cp[i].max_units);
    }
    if (w.overflow) {
        return 0u;
    }
    return lvmps_fnv1a64(buf, w.len);
}

static lv_err op_capability_install(void *ctx,
                                    const lv_auth_capability_snapshot *in,
                                    lv_auth_capability_snapshot *out,
                                    lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    auth_p_slot *slot = NULL;
    uint32_t i;
    uint64_t version;
    uint64_t hash;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || in == NULL || out == NULL) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.capability.install.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (in->struct_size != (uint32_t)sizeof(*in) || in->flags != 0u ||
        in->reserved != 0u || in->snapshot_version != 0u ||
        in->cp_count > LVMPS_AUTH_MAX_CP_ENTRIES ||
        in->cp_format != LVMPS_ALLOW_ENTRY_FORMAT_M1 ||
        (in->cp_count > 0u && in->cp == NULL)) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.capability.install.fields",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    for (i = 0u; i < in->cp_count; ++i) {
        if (!allow_entry_valid(&in->cp[i])) {
            return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "auth.capability.install.entry",
                           LVMPS_AUTH_DETAIL_ARGS);
        }
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.capability.install.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (!st->active) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "auth.capability.install.inactive",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_AUTH_MAX_P; ++i) {
        if (!st->p[i].used) {
            slot = &st->p[i];
            break;
        }
    }
    if (slot == NULL) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       "auth.capability.install.full", LVMPS_AUTH_DETAIL_CAPACITY);
    }
    version = st->next_p_version + 1u;
    if (version == 0u) {
        version = 1u;
    }
    st->next_p_version = version;
    memset(slot, 0, sizeof(*slot));
    slot->used = true;
    slot->snap = *in;
    slot->snap.snapshot_version = version;
    slot->snap.struct_size = (uint32_t)sizeof(slot->snap);
    if (in->cp_count > 0u) {
        memcpy(slot->cp, in->cp, (size_t)in->cp_count * sizeof(in->cp[0]));
    }
    slot->snap.cp = slot->cp;
    hash = p_content_hash(&slot->snap, slot->cp);
    if (hash == 0u) {
        memset(slot, 0, sizeof(*slot));
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.capability.install.hash", LVMPS_AUTH_DETAIL_ARGS);
    }
    slot->snap.content_hash = hash;
    *out = slot->snap;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err op_capability_get(void *ctx, uint64_t snapshot_version,
                                lv_auth_capability_snapshot *out,
                                lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    auth_p_slot *slot;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.capability.get.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (pthread_mutex_lock(&st->lock) != 0) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.capability.get.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    slot = find_p_locked(st, snapshot_version);
    if (slot == NULL) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       "auth.capability.get.unknown", LVMPS_AUTH_DETAIL_CP_UNKNOWN);
    }
    *out = slot->snap;
    out->cp = slot->cp;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

/* ---------------------------------------------------------- grant checking */

static bool ct_entry_valid(const lv_allow_entry *e) {
    return allow_entry_valid(e);
}


static bool ct_base_covers(const lv_allow_entry *sup,
                           const lv_allow_entry *child) {
    /* Child key set must be a subset of sup's key set, and units covered. */
    if (child->effect_kind == LVMPS_ALLOW_ANY) {
        if (sup->effect_kind != LVMPS_ALLOW_ANY) {
            return false;
        }
    } else if (sup->effect_kind != LVMPS_ALLOW_ANY &&
               sup->effect_kind != child->effect_kind) {
        return false;
    }
    if (child->target_type == 0u) {
        if (sup->target_type != 0u) {
            return false;
        }
    } else if (sup->target_type != 0u &&
               sup->target_type != child->target_type) {
        return false;
    }
    if (sup->max_units == 0u) {
        return true;
    }
    return child->max_units != 0u && child->max_units <= sup->max_units;
}

static bool ct_deny_conflicts(const lv_allow_entry *child,
                              const lv_allow_entry *deny) {
    /* Does deny (in the superset scope) overlap any key the child allows? */
    if (deny->effect_kind != LVMPS_ALLOW_ANY &&
        child->effect_kind != LVMPS_ALLOW_ANY &&
        deny->effect_kind != child->effect_kind) {
        return false;
    }
    if (deny->target_type != 0u && child->target_type != 0u &&
        deny->target_type != child->target_type) {
        return false;
    }
    return true;
}

/* child Ct subset of S (parent Ct or P.Cp). */
static bool ct_subset(const lv_allow_entry *child, uint32_t child_n,
                      const lv_allow_entry *sup, uint32_t sup_n) {
    uint32_t i;
    for (i = 0u; i < child_n; ++i) {
        uint32_t j;
        bool covered = false;
        if ((child[i].flags & LV_ALLOW_ENTRY_DENY) != 0u) {
            continue; /* a child DENY only restricts further */
        }
        for (j = 0u; j < sup_n; ++j) {
            if ((sup[j].flags & LV_ALLOW_ENTRY_DENY) != 0u) {
                if (ct_deny_conflicts(&child[i], &sup[j])) {
                    return false;
                }
            }
        }
        for (j = 0u; j < sup_n; ++j) {
            if ((sup[j].flags & LV_ALLOW_ENTRY_DENY) != 0u) {
                continue;
            }
            if (ct_base_covers(&sup[j], &child[i])) {
                covered = true;
                break;
            }
        }
        if (!covered) {
            return false;
        }
    }
    return true;
}

static uint64_t min_nonzero_u64(uint64_t a, uint64_t b) {
    if (a == 0u) {
        return b;
    }
    if (b == 0u) {
        return a;
    }
    return a < b ? a : b;
}

/* 0 = no additional ceiling. Returns true if child ceiling <= parent ceiling. */
static bool ceiling_within(uint64_t child, uint64_t parent) {
    if (child == 0u) {
        return parent == 0u;
    }
    return parent == 0u || child <= parent;
}

static uint64_t eff_ceiling(const auth_p_slot *p, uint64_t resource_limit) {
    return min_nonzero_u64(p->snap.param_limit_units, resource_limit);
}

/* Check independent/delegated unit ceilings on child Ct entries. */
static bool ct_entries_within_ceiling(const lv_allow_entry *ct, uint32_t n,
                                      uint64_t ceiling) {
    uint32_t i;
    if (ceiling == 0u) {
        return true;
    }
    for (i = 0u; i < n; ++i) {
        if ((ct[i].flags & LV_ALLOW_ENTRY_DENY) != 0u) {
            continue;
        }
        if (ct[i].max_units != 0u && ct[i].max_units > ceiling) {
            return false;
        }
    }
    return true;
}

/* Is issuer_cell a strict ancestor of subject (not the subject itself)? */
static bool issuer_is_ancestor_locked(struct auth_model_state *st,
                                      const lv_cell_id *subject,
                                      const lv_cell_id *issuer) {
    lv_cell_id cur;
    uint32_t depth;
    if (!lvmps_cell_id_valid(*issuer) || st->cells == NULL) {
        return false;
    }
    cur = *subject;
    for (depth = 0u; depth < AUTH_MAX_CHAIN; ++depth) {
        lv_cell_info info;
        if (lvmps_cell_core_get(st->cells, &cur, &info) != LV_OK) {
            return false;
        }
        cur = info.parent;
        if (cur.realm == 0u && cur.instance == 0u && cur.generation == 0u) {
            return false;
        }
        if (cur.realm == issuer->realm && cur.instance == issuer->instance &&
            cur.generation == issuer->generation) {
            return true;
        }
    }
    return false;
}

/* Validate issuer authority and containment; fills source_kind and effective
 * ceiling. parent (when non-NULL) is the pinned parent grant entry. */
static lv_err validate_grant_scope_locked(struct auth_model_state *st,
                                          const lv_auth_grant *in,
                                          const auth_p_slot *p,
                                          auth_grant_entry *parent,
                                          const lv_mono_time *now,
                                          uint32_t *out_source_kind,
                                          uint64_t *out_ceiling,
                                          lv_diag *diag) {
    uint64_t ceiling;
    uint64_t parent_ceiling;
    lv_cell_info info;
    lv_err err;

    ceiling = eff_ceiling(p, in->resource_limit_units);
    *out_ceiling = ceiling;

    switch (in->issuer_kind) {
    case LV_AUTH_ISSUER_PARENT_DELEGATE: {
        lv_cell_id effective_owner;
        if (parent == NULL) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                           "auth.grant.parent_missing",
                           LVMPS_AUTH_DETAIL_PARENT_GRANT_MISSING);
        }
        if (!issuer_is_ancestor_locked(st, &in->subject, &in->issuer_cell)) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           "auth.grant.not_parent", LVMPS_AUTH_DETAIL_NOT_PARENT);
        }
        if (parent->g.issuer_kind != (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE &&
            parent->g.issuer_kind != (uint32_t)LV_AUTH_ISSUER_RESOURCE_OWNER &&
            parent->g.issuer_kind != (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER &&
            parent->g.issuer_kind != (uint32_t)LV_AUTH_ISSUER_KERNEL) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.grant.parent_kind",
                           LVMPS_AUTH_DETAIL_PARENT_NOT_DELEGABLE);
        }
        if (parent->revoked || parent->stale ||
            !lvmps_auth_model_grant_is_current_locked(st, parent) ||
            lvmps_auth_model_grant_expired_locked(st, parent, now) ||
            (parent->g.flags & LV_AUTH_GRANT_FLAG_DELEGABLE) == 0u) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.grant.parent_not_delegable",
                           LVMPS_AUTH_DETAIL_PARENT_NOT_DELEGABLE);
        }
        if (parent->g.subject.realm != in->issuer_cell.realm ||
            parent->g.subject.instance != in->issuer_cell.instance ||
            parent->g.subject.generation != in->issuer_cell.generation) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           "auth.grant.parent_subject_not_issuer",
                           LVMPS_AUTH_DETAIL_NOT_PARENT);
        }
        if (in->target_instance.realm != parent->g.target_instance.realm ||
            in->target_instance.instance != parent->g.target_instance.instance ||
            in->target_instance.generation !=
                parent->g.target_instance.generation ||
            in->p_ref != parent->g.p_ref) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.grant.parent_target",
                           LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS);
        }
        effective_owner = in->resource_owner.realm == 0u &&
                                  in->resource_owner.instance == 0u &&
                                  in->resource_owner.generation == 0u
                              ? in->target_instance
                              : in->resource_owner;
        {
            lv_cell_id parent_owner =
                parent->g.resource_owner.realm == 0u &&
                        parent->g.resource_owner.instance == 0u &&
                        parent->g.resource_owner.generation == 0u
                    ? parent->g.target_instance
                    : parent->g.resource_owner;
            if (effective_owner.realm != parent_owner.realm ||
                effective_owner.instance != parent_owner.instance ||
                effective_owner.generation != parent_owner.generation) {
                return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                               "auth.grant.parent_owner",
                               LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS);
            }
        }
        if (!ct_subset(in->ct, in->ct_count, parent->ct,
                       parent->g.ct_count)) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.grant.parent_ct",
                           LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS);
        }
        parent_ceiling = eff_ceiling(p, parent->g.resource_limit_units);
        if (!ceiling_within(ceiling, parent_ceiling)) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.grant.parent_ceiling",
                           LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS);
        }
        if (parent->g.expires_at.ns != 0u) {
            if (in->expires_at.ns == 0u ||
                in->expires_at.boot_generation !=
                    parent->g.expires_at.boot_generation ||
                in->expires_at.ns > parent->g.expires_at.ns) {
                return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                               "auth.grant.parent_expiry",
                               LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS);
            }
        }
        if (!ct_entries_within_ceiling(in->ct, in->ct_count, ceiling)) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.grant.parent_units",
                           LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS);
        }
        *out_source_kind = (uint32_t)LV_AUTH_SOURCE_DELEGATED;
        return LV_OK;
    }
    case LV_AUTH_ISSUER_RESOURCE_OWNER: {
        lv_cell_id effective_owner =
            in->resource_owner.realm == 0u &&
                    in->resource_owner.instance == 0u &&
                    in->resource_owner.generation == 0u
                ? in->target_instance
                : in->resource_owner;
        if (!lvmps_cell_id_valid(in->issuer_cell) ||
            in->issuer_cell.realm != effective_owner.realm ||
            in->issuer_cell.instance != effective_owner.instance ||
            in->issuer_cell.generation != effective_owner.generation ||
            in->issuer_cell.realm != in->subject.realm) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           "auth.grant.resource_owner",
                           LVMPS_AUTH_DETAIL_ISSUER_UNAUTHORIZED);
        }
        if (!lvmps_auth_model_chain_ready_locked(st, &in->issuer_cell)) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_UNAVAILABLE,
                           "auth.grant.issuer_unavailable",
                           LVMPS_AUTH_DETAIL_ISSUER_UNAVAILABLE);
        }
        if (!ct_subset(in->ct, in->ct_count, p->snap.cp,
                       p->snap.cp_count) ||
            !ct_entries_within_ceiling(in->ct, in->ct_count, ceiling)) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.grant.cp_subset",
                           LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS);
        }
        *out_source_kind = (uint32_t)LV_AUTH_SOURCE_INDEPENDENT;
        return LV_OK;
    }
    case LV_AUTH_ISSUER_DOMAIN_OWNER: {
        if (!lvmps_cell_id_valid(in->issuer_cell) ||
            in->issuer_cell.realm != in->subject.realm) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           "auth.grant.domain_owner",
                           LVMPS_AUTH_DETAIL_ISSUER_UNAUTHORIZED);
        }
        err = lvmps_cell_core_get(st->cells, &in->issuer_cell, &info);
        if (err != LV_OK) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           "auth.grant.domain_owner_unknown",
                           LVMPS_AUTH_DETAIL_ISSUER_UNAUTHORIZED);
        }
        if (info.parent.realm != 0u || info.parent.instance != 0u ||
            info.parent.generation != 0u) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           "auth.grant.domain_owner_not_root",
                           LVMPS_AUTH_DETAIL_ISSUER_UNAUTHORIZED);
        }
        if (!lvmps_auth_model_chain_ready_locked(st, &in->issuer_cell)) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_UNAVAILABLE,
                           "auth.grant.issuer_unavailable",
                           LVMPS_AUTH_DETAIL_ISSUER_UNAVAILABLE);
        }
        if (!ct_subset(in->ct, in->ct_count, p->snap.cp,
                       p->snap.cp_count) ||
            !ct_entries_within_ceiling(in->ct, in->ct_count, ceiling)) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.grant.cp_subset",
                           LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS);
        }
        *out_source_kind = (uint32_t)LV_AUTH_SOURCE_INDEPENDENT;
        return LV_OK;
    }
    case LV_AUTH_ISSUER_KERNEL: {
        if (lvmps_cell_id_valid(in->issuer_cell) &&
            !lvmps_auth_model_chain_ready_locked(st, &in->issuer_cell)) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_UNAVAILABLE,
                           "auth.grant.issuer_unavailable",
                           LVMPS_AUTH_DETAIL_ISSUER_UNAVAILABLE);
        }
        if (!ct_subset(in->ct, in->ct_count, p->snap.cp,
                       p->snap.cp_count) ||
            !ct_entries_within_ceiling(in->ct, in->ct_count, ceiling)) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.grant.cp_subset",
                           LVMPS_AUTH_DETAIL_DELEGATION_EXCEEDS);
        }
        *out_source_kind = (uint32_t)LV_AUTH_SOURCE_ROOT;
        return LV_OK;
    }
    case LV_AUTH_ISSUER_OTHER_AUTHORITY: {
        /* No host authority registry is available in this instance: an
         * unverifiable independent authority fails closed. */
        if (in->authority_proof.len == 0u) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           "auth.grant.other_no_proof",
                           LVMPS_AUTH_DETAIL_ISSUER_UNAUTHORIZED);
        }
        return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       "auth.grant.other_unverified",
                       LVMPS_AUTH_DETAIL_ISSUER_UNAUTHORIZED);
    }
    default:
        return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       "auth.grant.issuer_kind",
                       LVMPS_AUTH_DETAIL_ISSUER_UNAUTHORIZED);
    }
}

static uint64_t grant_content_hash(const lv_auth_grant *g,
                                   const lv_allow_entry *ct,
                                   const uint8_t *proof) {
    uint8_t buf[4096];
    am_writer w;
    uint32_t i;
    memset(&w, 0, sizeof(w));
    w.buf = buf;
    w.cap = sizeof(buf);
    amw_u64(&w, g->grant_id);
    amw_u64(&w, g->auth_version);
    amw_u32(&w, g->flags);
    amw_u64(&w, g->issuer_domain);
    amw_u32(&w, g->issuer_kind);
    amw_u32(&w, g->source_kind);
    amw_cell(&w, g->issuer_cell);
    amw_u64(&w, g->issuer_id_hash);
    amw_cell(&w, g->subject);
    amw_cell(&w, g->principal);
    amw_cell(&w, g->target_instance);
    amw_cell(&w, g->resource_owner);
    amw_u64(&w, g->predecessor_ref);
    amw_u64(&w, g->parent_auth_ref);
    amw_u64(&w, g->parent_auth_version);
    amw_u64(&w, g->p_ref);
    amw_u64(&w, g->resource_limit_units);
    amw_u64(&w, g->ct_view_id);
    amw_u64(&w, g->ct_view_version);
    amw_u32(&w, g->ct_count);
    amw_u32(&w, g->ct_format);
    for (i = 0u; i < g->ct_count; ++i) {
        amw_u32(&w, ct[i].effect_kind);
        amw_u32(&w, ct[i].target_type);
        amw_u32(&w, ct[i].flags);
        amw_u32(&w, ct[i].reserved);
        amw_u64(&w, ct[i].max_units);
    }
    amw_u32(&w, g->expiry_action);
    amw_time(&w, g->valid_from);
    amw_time(&w, g->expires_at);
    amw_time(&w, g->response_deadline);
    amw_u32(&w, g->authority_proof.kind);
    amw_u32(&w, g->authority_proof.version);
    amw_u64(&w, g->authority_proof.digest);
    amw_u32(&w, (uint32_t)g->authority_proof.len);
    if (g->authority_proof.len > 0u) {
        uint32_t k;
        for (k = 0u; k < (uint32_t)g->authority_proof.len; ++k) {
            amw_u32(&w, proof[k]);
        }
    }
    if (w.overflow) {
        return 0u;
    }
    return lvmps_fnv1a64(buf, w.len);
}

static lv_err op_grant_issue(void *ctx, const lv_auth_grant *in,
                             lv_auth_grant *out, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    lv_auth_grant inl;
    lv_mono_time now;
    auth_p_slot *p;
    auth_grant_entry *parent = NULL;
    auth_grant_entry *pred = NULL;
    auth_grant_entry *slot = NULL;
    uint32_t source_kind = 0u;
    uint64_t ceiling = 0u;
    uint64_t target_id;
    uint64_t new_version;
    uint32_t i;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || in == NULL || out == NULL) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    inl = *in;
    memset(out, 0, sizeof(*out));
    if (inl.struct_size != (uint32_t)sizeof(inl) ||
        (inl.flags & ~(uint32_t)LV_AUTH_GRANT_FLAG_DELEGABLE) != 0u ||
        inl.reserved != 0u || inl.reserved2 != 0u ||
        inl.ct_count > LVMPS_AUTH_MAX_CT_ENTRIES ||
        inl.ct_format != LVMPS_ALLOW_ENTRY_FORMAT_M1 ||
        (inl.ct_count > 0u && inl.ct == NULL) ||
        inl.issuer_domain == 0u || inl.issuer_id_hash == 0u ||
        !lvmps_cell_id_valid(inl.subject) ||
        !lvmps_cell_id_valid(inl.target_instance)) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.fields", LVMPS_AUTH_DETAIL_ARGS);
    }
    if ((inl.principal.realm != 0u || inl.principal.instance != 0u ||
         inl.principal.generation != 0u) &&
        !lvmps_cell_id_valid(inl.principal)) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.principal", LVMPS_AUTH_DETAIL_ARGS);
    }
    if ((inl.issuer_cell.realm != 0u || inl.issuer_cell.instance != 0u ||
         inl.issuer_cell.generation != 0u) &&
        !lvmps_cell_id_valid(inl.issuer_cell)) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.issuer_cell", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (inl.issuer_kind < (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE ||
        inl.issuer_kind > (uint32_t)LV_AUTH_ISSUER_OTHER_AUTHORITY) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.issuer_kind", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (inl.expiry_action > (uint32_t)LV_AUTH_EXPIRY_ESCALATE) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.expiry_action",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    for (i = 0u; i < inl.ct_count; ++i) {
        if (!ct_entry_valid(&inl.ct[i])) {
            return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "auth.grant.issue.ct",
                           LVMPS_AUTH_DETAIL_ARGS);
        }
    }
    if (time_nonzero(inl.expires_at) || time_nonzero(inl.valid_from) ||
        time_nonzero(inl.response_deadline)) {
        if (inl.expires_at.ns != 0u && inl.expires_at.boot_generation == 0u) {
            return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "auth.grant.issue.expires_boot",
                           LVMPS_AUTH_DETAIL_ARGS);
        }
        if (inl.valid_from.ns != 0u && inl.valid_from.boot_generation == 0u) {
            return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "auth.grant.issue.valid_boot",
                           LVMPS_AUTH_DETAIL_ARGS);
        }
        if (inl.response_deadline.ns != 0u &&
            inl.response_deadline.boot_generation == 0u) {
            return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "auth.grant.issue.deadline_boot",
                           LVMPS_AUTH_DETAIL_ARGS);
        }
    }
    if (inl.valid_from.ns != 0u && inl.expires_at.ns != 0u &&
        (inl.valid_from.boot_generation != inl.expires_at.boot_generation ||
         inl.expires_at.ns <= inl.valid_from.ns)) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.validity",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    if (inl.issuer_kind == (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE) {
        if (inl.parent_auth_ref == 0u || inl.parent_auth_version == 0u) {
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                           "auth.grant.issue.parent_ref",
                           LVMPS_AUTH_DETAIL_PARENT_GRANT_MISSING);
        }
    } else if (inl.parent_auth_ref != 0u || inl.parent_auth_version != 0u) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.parent_unexpected",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (!st->active) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "auth.grant.issue.inactive", LVMPS_AUTH_DETAIL_ARGS);
    }
    p = find_p_locked(st, inl.p_ref);
    if (p == NULL) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       "auth.grant.issue.cp", LVMPS_AUTH_DETAIL_CP_UNKNOWN);
    }
    if (inl.issuer_kind == (uint32_t)LV_AUTH_ISSUER_PARENT_DELEGATE) {
        parent = lvmps_auth_model_grant_exact_locked(
            st, inl.parent_auth_ref, inl.parent_auth_version);
        if (parent == NULL) {
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                           "auth.grant.issue.parent_unknown",
                           LVMPS_AUTH_DETAIL_PARENT_GRANT_MISSING);
        }
    }
    if (inl.predecessor_ref != 0u) {
        if (inl.grant_id != 0u && inl.grant_id != inl.predecessor_ref) {
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "auth.grant.issue.predecessor_id",
                           LVMPS_AUTH_DETAIL_ARGS);
        }
        pred = lvmps_auth_model_grant_latest_locked(st, inl.predecessor_ref);
        if (pred == NULL) {
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                           "auth.grant.issue.predecessor_unknown",
                           LVMPS_AUTH_DETAIL_GRANT_UNKNOWN);
        }
        if (inl.auth_version != 0u &&
            inl.auth_version != pred->g.auth_version) {
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_CONSTRAINT_CHANGED,
                           LV_REASON_VERSION_MISMATCH,
                           "auth.grant.issue.predecessor_version",
                           LVMPS_AUTH_DETAIL_VERSION_CHANGED);
        }
        if (pred->revoked) {
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           "auth.grant.issue.predecessor_revoked",
                           LVMPS_AUTH_DETAIL_GRANT_REVOKED);
        }
        if (pred->stale) {
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_CONSTRAINT_CHANGED,
                           LV_REASON_VERSION_MISMATCH,
                           "auth.grant.issue.predecessor_stale",
                           LVMPS_AUTH_DETAIL_GRANT_STALE);
        }
        if (lvmps_auth_model_grant_expired_locked(st, pred, &now)) {
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                           "auth.grant.issue.predecessor_expired",
                           LVMPS_AUTH_DETAIL_GRANT_EXPIRED);
        }
        if (pred->g.subject.realm != inl.subject.realm ||
            pred->g.subject.instance != inl.subject.instance ||
            pred->g.subject.generation != inl.subject.generation ||
            pred->g.target_instance.realm != inl.target_instance.realm ||
            pred->g.target_instance.instance != inl.target_instance.instance ||
            pred->g.target_instance.generation !=
                inl.target_instance.generation) {
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "auth.grant.issue.predecessor_target",
                           LVMPS_AUTH_DETAIL_ARGS);
        }
        if (pred->g.issuer_domain != inl.issuer_domain ||
            pred->g.issuer_kind != inl.issuer_kind ||
            pred->g.issuer_id_hash != inl.issuer_id_hash ||
            pred->g.issuer_cell.realm != inl.issuer_cell.realm ||
            pred->g.issuer_cell.instance != inl.issuer_cell.instance ||
            pred->g.issuer_cell.generation != inl.issuer_cell.generation) {
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           "auth.grant.issue.predecessor_issuer",
                           LVMPS_AUTH_DETAIL_ISSUER_UNAUTHORIZED);
        }
    } else {
        if (inl.grant_id != 0u || inl.auth_version != 0u) {
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "auth.grant.issue.new_ids", LVMPS_AUTH_DETAIL_ARGS);
        }
    }
    err = validate_grant_scope_locked(st, &inl, p, parent, &now,
                                      &source_kind, &ceiling, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    for (i = 0u; i < LVMPS_AUTH_MAX_GRANT_ENTRIES; ++i) {
        if (!st->grants[i].used) {
            slot = &st->grants[i];
            break;
        }
    }
    if (slot == NULL) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       "auth.grant.issue.full", LVMPS_AUTH_DETAIL_CAPACITY);
    }
    if (pred != NULL) {
        target_id = pred->g.grant_id;
        new_version = pred->g.auth_version + 1u;
    } else {
        target_id = st->next_grant_id + 1u;
        if (target_id == 0u) {
            target_id = 1u;
        }
        st->next_grant_id = target_id;
        new_version = 1u;
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = true;
    slot->g = inl;
    slot->g.struct_size = (uint32_t)sizeof(slot->g);
    slot->g.flags = inl.flags & LV_AUTH_GRANT_FLAG_DELEGABLE;
    slot->g.grant_id = target_id;
    slot->g.auth_version = new_version;
    slot->g.source_kind = source_kind;
    slot->g.predecessor_ref = inl.predecessor_ref;
    slot->g.ct = slot->ct;
    slot->g.ct_count = inl.ct_count;
    if (inl.ct_count > 0u) {
        memcpy(slot->ct, inl.ct, (size_t)inl.ct_count * sizeof(inl.ct[0]));
    }
    if (inl.authority_proof.len > 0u && inl.authority_proof.data != NULL) {
        if (inl.authority_proof.len > LVMPS_BINDING_PROOF_MAX) {
            memset(slot, 0, sizeof(*slot));
            pthread_mutex_unlock(&st->lock);
            return am_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "auth.grant.issue.proof",
                           LVMPS_BINDING_DETAIL_CORRUPT);
        }
        memcpy(slot->proof, inl.authority_proof.data,
               inl.authority_proof.len);
        slot->g.authority_proof.data = slot->proof;
    } else {
        slot->g.authority_proof.data = NULL;
        slot->g.authority_proof.len = 0u;
    }
    slot->g.resource_limit_units = inl.resource_limit_units;
    slot->content_hash = grant_content_hash(&slot->g, slot->ct, slot->proof);
    if (slot->content_hash == 0u) {
        memset(slot, 0, sizeof(*slot));
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.issue.hash", LVMPS_AUTH_DETAIL_ARGS);
    }
    slot->g.content_hash = slot->content_hash;
    (void)ceiling;
    st->st.grants_issued += 1u;
    if (source_kind == (uint32_t)LV_AUTH_SOURCE_DELEGATED) {
        st->st.grants_delegated += 1u;
    } else if (source_kind == (uint32_t)LV_AUTH_SOURCE_INDEPENDENT) {
        st->st.grants_independent += 1u;
    }
    if (pred != NULL) {
        st->st.grants_superseded += 1u;
        lvmps_auth_model_note_convergence_locked(st, &pred->g.subject,
                                                 pred->g.response_deadline);
    }
    lvmps_auth_model_grant_output(st, slot, &now, true, out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err op_grant_get(void *ctx, uint64_t grant_id, uint64_t auth_version,
                           lv_auth_grant *out, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    auth_grant_entry *e;
    auth_grant_entry *latest = NULL;
    lv_mono_time now;
    bool is_latest;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.get.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (lvmps_clock_mono(&now) != LV_OK) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.get.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.get.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    e = auth_version == 0u
            ? lvmps_auth_model_grant_latest_locked(st, grant_id)
            : lvmps_auth_model_grant_exact_locked(st, grant_id, auth_version);
    if (e == NULL) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "auth.grant.get.unknown", LVMPS_AUTH_DETAIL_GRANT_UNKNOWN);
    }
    latest = lvmps_auth_model_grant_latest_locked(st, grant_id);
    is_latest = latest == e;
    lvmps_auth_model_grant_output(st, e, &now, is_latest, out);
    if (e->revoked) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "auth.grant.get.revoked", LVMPS_AUTH_DETAIL_GRANT_REVOKED);
    }
    if (!is_latest || e->stale) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_VERSION_MISMATCH, "auth.grant.get.stale",
                       LVMPS_AUTH_DETAIL_GRANT_STALE);
    }
    if (lvmps_auth_model_grant_expired_locked(st, e, &now)) {
        if (!e->expired_counted) {
            e->expired_counted = true;
            st->st.grants_expired += 1u;
        }
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                       "auth.grant.get.expired", LVMPS_AUTH_DETAIL_GRANT_EXPIRED);
    }
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err op_grant_list(void *ctx, const lv_cell_id *subject,
                            lv_auth_grant *out, size_t cap, size_t *out_count,
                            lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    lv_mono_time now;
    uint32_t i;
    size_t total = 0u;
    size_t written = 0u;
    bool filter = subject != NULL &&
                  (subject->realm != 0u || subject->instance != 0u ||
                   subject->generation != 0u);

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out_count == NULL || (out == NULL && cap != 0u)) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.list.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    *out_count = 0u;
    if (filter && !lvmps_cell_id_valid(*subject)) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.list.subject", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.list.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.list.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_AUTH_MAX_GRANT_ENTRIES; ++i) {
        auth_grant_entry *e = &st->grants[i];
        if (!e->used) {
            continue;
        }
        if (!lvmps_auth_model_grant_is_current_locked(st, e)) {
            continue;
        }
        if (filter &&
            (e->g.subject.realm != subject->realm ||
             e->g.subject.instance != subject->instance ||
             e->g.subject.generation != subject->generation)) {
            continue;
        }
        if (written < cap && out != NULL) {
            lvmps_auth_model_grant_output(st, e, &now, true, &out[written]);
            out[written].struct_size = (uint32_t)sizeof(out[written]);
            written++;
        }
        total++;
    }
    pthread_mutex_unlock(&st->lock);
    *out_count = total;
    if (written < total) {
        return am_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       "auth.grant.list.capacity", LVMPS_AUTH_DETAIL_CAPACITY);
    }
    return LV_OK;
}

static lv_err op_grant_revoke(void *ctx, uint64_t grant_id,
                              uint64_t expected_auth_version,
                              const lv_binding_revoke_spec *spec,
                              lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    auth_grant_entry *e;
    lv_mono_time now;
    bool authorized;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.revoke.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->revoker_id_hash == 0u ||
        spec->evidence.flags != 0u || spec->evidence.reserved != 0u ||
        spec->evidence.len > LVMPS_BINDING_PROOF_MAX) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.revoke.spec", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.revoke.clock", LVMPS_AUTH_DETAIL_CLOCK);
    }
    if (spec->effective_at.ns != 0u &&
        (spec->effective_at.boot_generation != now.boot_generation ||
         spec->effective_at.ns > now.ns)) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.revoke.effective_at",
                       LVMPS_AUTH_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.grant.revoke.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    e = lvmps_auth_model_grant_latest_locked(st, grant_id);
    if (e == NULL) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "auth.grant.revoke.unknown",
                       LVMPS_AUTH_DETAIL_GRANT_UNKNOWN);
    }
    if (expected_auth_version != 0u &&
        expected_auth_version != e->g.auth_version) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_VERSION_MISMATCH,
                       "auth.grant.revoke.version",
                       LVMPS_AUTH_DETAIL_VERSION_CHANGED);
    }
    authorized =
        spec->revoker_id_hash == e->g.issuer_id_hash ||
        (lvmps_cell_id_valid(e->g.issuer_cell) &&
         spec->revoker_cell.realm == e->g.issuer_cell.realm &&
         spec->revoker_cell.instance == e->g.issuer_cell.instance &&
         spec->revoker_cell.generation == e->g.issuer_cell.generation) ||
        (spec->authority == (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH &&
         e->g.issuer_kind == (uint32_t)LV_AUTH_ISSUER_KERNEL);
    if (!authorized) {
        pthread_mutex_unlock(&st->lock);
        return am_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       "auth.grant.revoke.unauthorized",
                       LVMPS_AUTH_DETAIL_REVOKE_UNAUTHORIZED);
    }
    if (e->revoked) {
        pthread_mutex_unlock(&st->lock);
        return LV_OK;
    }
    e->revoked = true;
    st->st.grants_revoked += 1u;
    lvmps_auth_model_note_convergence_locked(st, &e->g.subject,
                                             e->g.response_deadline);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err op_stats(void *ctx, lv_auth_model_stats *out, lv_diag *diag) {
    struct auth_model_state *st = (struct auth_model_state *)ctx;
    uint32_t i;
    uint32_t grants_active = 0u;
    uint32_t plans_active = 0u;
    lv_mono_time now;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.stats.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (out->struct_size != (uint32_t)sizeof(*out)) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.stats.struct", LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(&now, 0, sizeof(now));
    (void)lvmps_clock_mono(&now);
    if (pthread_mutex_lock(&st->lock) != 0) {
        return am_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "auth.stats.lock", LVMPS_AUTH_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_AUTH_MAX_GRANT_ENTRIES; ++i) {
        auth_grant_entry *e = &st->grants[i];
        if (e->used && lvmps_auth_model_grant_is_current_locked(st, e) &&
            !e->revoked && !e->stale &&
            !lvmps_auth_model_grant_expired_locked(st, e, &now)) {
            grants_active++;
        }
    }
    for (i = 0u; i < LVMPS_AUTH_MAX_PLANS; ++i) {
        if (st->plans[i].used &&
            st->plans[i].p.policy_generation == st->policy_generation) {
            plans_active++;
        }
    }
    *out = st->st;
    out->struct_size = (uint32_t)sizeof(*out);
    out->capabilities = (uint32_t)(LV_AUTH_M4_CAP_CROSS_OBJECT |
                                   LV_AUTH_M4_CAP_MODE_GRANT);
    out->grants_active = grants_active;
    out->plans_active = plans_active;
    out->policy_generation = st->policy_generation;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

/* -------------------------------------------------------------- lifecycle */

lv_err lvmps_auth_model_create(const lv_kernel_plugin_env *env,
                               void **out_state,
                               lv_kernel_auth_model_ops **out_ops) {
    struct auth_model_state *st;
    lv_err err;

    if (out_state != NULL) {
        *out_state = NULL;
    }
    if (out_ops != NULL) {
        *out_ops = NULL;
    }
    if (env == NULL || out_state == NULL || out_ops == NULL ||
        env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION ||
        env->struct_size < (uint32_t)sizeof(*env)) {
        return LV_E_INTERNAL;
    }
    if (env->gate == NULL || env->cells == NULL) {
        return LV_E_NOT_READY;
    }
    st = (struct auth_model_state *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    err = lvmps_binding_store_create(&st->store);
    if (err != LV_OK) {
        (void)pthread_mutex_destroy(&st->lock);
        free(st);
        return err;
    }
    st->ops.api_version = LVMPS_KERNEL_AUTH_MODEL_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_kernel_auth_model_ops);
    st->ops.ctx = st;
    st->cells = env->cells;
    st->gate = env->gate;
    st->faults = env->faults;
    st->strict_hot =
        (lvmps_gate_internal_flags(env->gate) & LV_GATE_FLAG_STRICT_HOT) != 0u;
    st->st.struct_size = (uint32_t)sizeof(lv_auth_model_stats);
    err = lvmps_auth_model_install_ops(st);
    if (err != LV_OK) {
        lvmps_binding_store_destroy(st->store);
        (void)pthread_mutex_destroy(&st->lock);
        free(st);
        return err;
    }
    st->active = true;
    *out_state = st;
    *out_ops = &st->ops;
    return LV_OK;
}

lv_err lvmps_auth_model_destroy(void *state) {
    struct auth_model_state *st = (struct auth_model_state *)state;
    if (st == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) == 0) {
        st->active = false;
        pthread_mutex_unlock(&st->lock);
    }
    lvmps_binding_store_destroy(st->store);
    st->store = NULL;
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
    return LV_OK;
}

void lvmps_auth_model_set_strict_hot(void *state, bool strict) {
    struct auth_model_state *st = (struct auth_model_state *)state;
    if (st == NULL) {
        return;
    }
    if (pthread_mutex_lock(&st->lock) == 0) {
        st->strict_hot = strict;
        pthread_mutex_unlock(&st->lock);
    }
}

/* ---------------------------------------------------------------- ops table */

lv_err lvmps_auth_model_op_task_bind(void *ctx, const lv_auth_local_binding *in,
                                     lv_auth_local_binding *out, lv_diag *diag);
lv_err lvmps_auth_model_op_task_unbind(void *ctx, const lv_cell_id *subject,
                                       lv_diag *diag);
lv_err lvmps_auth_model_op_task_get_binding(void *ctx, const lv_cell_id *subject,
                                            lv_auth_local_binding *out,
                                            lv_diag *diag);
lv_err lvmps_auth_model_op_ledger_get(void *ctx, const lv_cell_id *subject,
                                      lv_auth_runtime_ledger *out, lv_diag *diag);
lv_err lvmps_auth_model_op_policy_install(void *ctx,
                                          const lv_auth_policy_spec *spec,
                                          lv_auth_policy_info *out,
                                          lv_diag *diag);
lv_err lvmps_auth_model_op_plan_compile(void *ctx, const lv_cell_id *subject,
                                        lv_auth_decision_plan *out,
                                        lv_diag *diag);
lv_err lvmps_auth_model_op_plan_get(void *ctx, const lv_cell_id *subject,
                                    lv_auth_decision_plan *out, lv_diag *diag);
lv_err lvmps_auth_model_op_decide(void *ctx, const lv_auth_query *query,
                                  lv_auth_result *out, lv_diag *diag);
lv_err lvmps_auth_model_op_explain(void *ctx, const lv_auth_query *query,
                                   lv_auth_source_info *out, size_t cap,
                                   size_t *out_count,
                                   lv_auth_result *out_result, lv_diag *diag);
lv_err lvmps_auth_model_op_bind_provider(void *ctx,
                                         const lv_binding_record *request,
                                         const lv_auth_ops *provider_ops,
                                         const lv_auth_m4_ops *m4_ops,
                                         lv_binding_record *out, lv_diag *diag);
lv_err lvmps_auth_model_op_get_provider_binding(void *ctx,
                                                const lv_binding_key *key,
                                                lv_binding_record *out,
                                                lv_diag *diag);
lv_err lvmps_auth_model_op_unbind_provider(void *ctx,
                                           const lv_binding_key *key,
                                           uint64_t expected_generation,
                                           const lv_binding_revoke_spec *spec,
                                           lv_diag *diag);
lv_err lvmps_auth_model_op_list_provider_bindings(void *ctx,
                                                  const lv_binding_key *filter,
                                                  lv_binding_record *out,
                                                  size_t cap, size_t *out_count,
                                                  lv_diag *diag);
lv_err lvmps_auth_model_op_notify_lifecycle(
    void *ctx, const lv_binding_lifecycle_event *event, lv_diag *diag);

lv_err lvmps_auth_model_install_ops(struct auth_model_state *st) {
    if (st == NULL) {
        return LV_E_INTERNAL;
    }
    st->ops.capability_install = op_capability_install;
    st->ops.capability_get = op_capability_get;
    st->ops.grant_issue = op_grant_issue;
    st->ops.grant_get = op_grant_get;
    st->ops.grant_list = op_grant_list;
    st->ops.grant_revoke = op_grant_revoke;
    st->ops.task_bind = lvmps_auth_model_op_task_bind;
    st->ops.task_unbind = lvmps_auth_model_op_task_unbind;
    st->ops.task_get_binding = lvmps_auth_model_op_task_get_binding;
    st->ops.ledger_get = lvmps_auth_model_op_ledger_get;
    st->ops.policy_install = lvmps_auth_model_op_policy_install;
    st->ops.plan_compile = lvmps_auth_model_op_plan_compile;
    st->ops.plan_get = lvmps_auth_model_op_plan_get;
    st->ops.decide = lvmps_auth_model_op_decide;
    st->ops.explain = lvmps_auth_model_op_explain;
    st->ops.bind_provider = lvmps_auth_model_op_bind_provider;
    st->ops.get_provider_binding = lvmps_auth_model_op_get_provider_binding;
    st->ops.unbind_provider = lvmps_auth_model_op_unbind_provider;
    st->ops.list_provider_bindings =
        lvmps_auth_model_op_list_provider_bindings;
    st->ops.notify_lifecycle = lvmps_auth_model_op_notify_lifecycle;
    st->ops.stats = op_stats;
    return LV_OK;
}

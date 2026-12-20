/* lv-MPS v1.11: five-dimension ownership service (kernel plugin kplug.resource).
 *
 * Implements include/lvmps/kernel/ownership.h: per (object, object_generation,
 * dimension) single-owner records, acquire/derive, two-party generation-bound
 * transfer, obligations with unknown-effect retention, END RELEASE/TRANSFER/
 * POOL, check_write guard, queries, stats and fail-closed error mapping.
 *
 * Wiring (all real, no stubs):
 *   - type: every non-zero type_pin is verified against the real type system
 *     (verify_type_pin) and the declared per-dimension ownership rule
 *     (COATTACHED / NON_TRANSFERABLE / SEPARABLE) is enforced;
 *   - identity: actor and CELL owner ids are checked against the real
 *     CellCore registry;
 *   - gate: service open requires the live gate and all mutating requests
 *     carry a valid gate-issued operation id;
 *   - faults: every rejected mutating call (and rejected check_write) with a
 *     valid actor cell appends an immutable minimal fault fact to the real
 *     lv_fault_log (never deleted or suppressed);
 *   - store: when configured, one complete journal event (record + transfer +
 *     changed obligations) is appended through the real M6b store ops at the
 *     required durability BEFORE the in-memory state is updated or success is
 *     reported; open() replays the service's writer stream (crash recovery);
 *     failures/unknown outcomes leave the in-memory view untouched and return
 *     LV_E_NOT_READY (ownership.store).
 *
 * Concurrency: one mutex per service instance linearizes every operation.
 * No callbacks are invoked while the lock is held except the bounded fault
 * log append and the store append (both kernel fixed-point services).
 */
#define _POSIX_C_SOURCE 200809L

#include "internal/ownership/ownership_internal.h"
#include "internal/cell/cell_internal.h"
#include "ownership_codec.h"

#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/type.h>
#include <lvmps/type.h>

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define OWN_COMPONENT "lvmps.kernel.ownership"
#define OWN_LOCATION "ownership_service.c"

typedef struct own_plugin_state {
    lv_ownership_ops ops;
    lv_kernel_plugin_env env;
} own_plugin_state;

struct lv_ownership {
    pthread_mutex_t lock;
    lv_ownership_config cfg;
    own_record_slot *records;
    own_transfer_slot *transfers;
    own_obligation_slot *obligations;
    uint32_t max_records;
    uint32_t max_transfers;
    uint32_t max_obligations;
    uint64_t next_record_id;
    uint64_t next_transfer_id;
    uint64_t next_obligation_id;
    lv_ownership_stats stats;
};

/* ---------------------------------------------------------- diagnostics */

static lv_err own_fail_diag(lv_diag *diag, lv_err err, lv_reason reason,
                            const char *detail, uint32_t line)
{
    lvmps_mk_diag_set(diag, err, reason, 0u, OWN_COMPONENT, OWN_LOCATION);
    if (diag != NULL) {
        diag->line = line;
        diag->detail = detail;
    }
    return err;
}

static void own_clear_diag(lv_diag *diag, const char *location)
{
    lvmps_mk_diag_set(diag, LV_OK, LV_REASON_NONE, 0u, OWN_COMPONENT,
                      location);
}

static lv_err own_args(lv_diag *diag, uint32_t line)
{
    return own_fail_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_OWNERSHIP_DETAIL_ARGS, line);
}

static lv_err own_unknown(lv_diag *diag, uint32_t line)
{
    return own_fail_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                         LVMPS_OWNERSHIP_DETAIL_UNKNOWN, line);
}

static lv_err own_not_owner(lv_diag *diag, uint32_t line)
{
    return own_fail_diag(diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                         LVMPS_OWNERSHIP_DETAIL_NOT_OWNER, line);
}

static lv_err own_dual_owner(lv_diag *diag, uint32_t line)
{
    return own_fail_diag(diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                         LVMPS_OWNERSHIP_DETAIL_DUAL_OWNER, line);
}

static lv_err own_stale(lv_diag *diag, uint32_t line)
{
    return own_fail_diag(diag, LV_E_CONSTRAINT_CHANGED,
                         LV_REASON_BINDING_STALE, LVMPS_OWNERSHIP_DETAIL_STALE,
                         line);
}

static lv_err own_capacity(lv_diag *diag, uint32_t line)
{
    return own_fail_diag(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                         LVMPS_OWNERSHIP_DETAIL_CAPACITY, line);
}

/* ---------------------------------------------------------- basic checks */

static bool own_dim_valid(uint32_t dim)
{
    return dim != 0u && (dim & ~(uint32_t)LV_OWNERSHIP_DIM_MASK) == 0u &&
           (dim & (dim - 1u)) == 0u;
}

static bool own_owner_kind_valid(uint32_t kind)
{
    return kind == (uint32_t)LV_OWNERSHIP_OWNER_CELL ||
           kind == (uint32_t)LV_OWNERSHIP_OWNER_LOGICAL ||
           kind == (uint32_t)LV_OWNERSHIP_OWNER_POOL;
}

static bool own_ob_kind_valid(uint32_t kind)
{
    return kind >= (uint32_t)LV_OWNERSHIP_OBLIGATION_PENDING_EFFECT &&
           kind <= (uint32_t)LV_OWNERSHIP_OBLIGATION_OTHER;
}

static bool own_record_state_valid(uint32_t state)
{
    return state >= (uint32_t)LV_OWNERSHIP_STATE_HELD &&
           state <= (uint32_t)LV_OWNERSHIP_STATE_ISOLATED;
}

static bool own_transfer_state_valid(uint32_t state)
{
    return state >= (uint32_t)LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER &&
           state <= (uint32_t)LV_OWNERSHIP_TRANSFER_ISOLATED;
}

static bool own_ob_state_valid(uint32_t state)
{
    return state >= (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN &&
           state <= (uint32_t)LV_OWNERSHIP_OBLIGATION_ISOLATED;
}

static bool own_cell_zero(const lv_cell_id *c)
{
    return c->realm == 0u && c->instance == 0u && c->generation == 0u;
}

static bool own_owner_equal(const lv_ownership_owner *a,
                            const lv_ownership_owner *b)
{
    return a->kind == b->kind && a->owner_id_hash == b->owner_id_hash &&
           a->cell.realm == b->cell.realm &&
           a->cell.instance == b->cell.instance &&
           a->cell.generation == b->cell.generation;
}

static lv_err own_validate_key_shape(const lv_ownership_key *key,
                                     lv_diag *diag, uint32_t line)
{
    if (key == NULL || key->struct_size != (uint32_t)sizeof(*key) ||
        key->flags != 0u || key->reserved != 0u || key->object_id == 0u ||
        key->object_generation == 0u || !own_dim_valid(key->dimension)) {
        return own_args(diag, line);
    }
    return LV_OK;
}

static lv_err own_validate_owner_shape(const lv_ownership_owner *o,
                                       lv_diag *diag, uint32_t line)
{
    if (o == NULL || o->reserved != 0u || o->owner_id_hash == 0u ||
        !own_owner_kind_valid(o->kind)) {
        return own_args(diag, line);
    }
    if (o->kind == (uint32_t)LV_OWNERSHIP_OWNER_CELL &&
        !lvmps_cell_id_valid(o->cell)) {
        return own_args(diag, line);
    }
    if (o->kind == (uint32_t)LV_OWNERSHIP_OWNER_LOGICAL &&
        !own_cell_zero(&o->cell)) {
        return own_args(diag, line);
    }
    return LV_OK;
}

/* Full owner validation: shape plus real CellCore existence for CELL (and a
 * non-zero pool cell, if supplied). */
static lv_err own_validate_owner(lv_ownership *st,
                                 const lv_ownership_owner *o, lv_diag *diag,
                                 uint32_t line)
{
    lv_err err;
    lv_cell_info ci;
    err = own_validate_owner_shape(o, diag, line);
    if (err != LV_OK) {
        return err;
    }
    if (o->kind == (uint32_t)LV_OWNERSHIP_OWNER_CELL ||
        (o->kind == (uint32_t)LV_OWNERSHIP_OWNER_POOL &&
         !own_cell_zero(&o->cell))) {
        err = lvmps_cell_core_get(st->cfg.cells, &o->cell, &ci);
        if (err != LV_OK) {
            return own_unknown(diag, line);
        }
    }
    return LV_OK;
}

static lv_err own_validate_actor(lv_ownership *st, lv_cell_id actor,
                                 uint64_t actor_hash, lv_diag *diag,
                                 uint32_t line)
{
    lv_cell_info ci;
    lv_err err;
    if (!lvmps_cell_id_valid(actor) || actor_hash == 0u) {
        return own_args(diag, line);
    }
    err = lvmps_cell_core_get(st->cfg.cells, &actor, &ci);
    if (err != LV_OK) {
        return own_fail_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                             LVMPS_OWNERSHIP_DETAIL_ARGS, line);
    }
    return LV_OK;
}

static lv_err own_validate_op(const lv_op_id *op, lv_diag *diag,
                              uint32_t line)
{
    if (op == NULL || !lvmps_op_id_valid(*op)) {
        return own_args(diag, line);
    }
    return LV_OK;
}

static bool own_owner_matches_actor(const lv_ownership_owner *o,
                                    lv_cell_id actor, uint64_t actor_hash)
{
    if (o->owner_id_hash != actor_hash) {
        return false;
    }
    if (!own_cell_zero(&o->cell)) {
        return o->cell.realm == actor.realm &&
               o->cell.instance == actor.instance &&
               o->cell.generation == actor.generation;
    }
    return o->kind != (uint32_t)LV_OWNERSHIP_OWNER_CELL;
}

static bool own_integration_actor(uint64_t actor_hash)
{
    return actor_hash == (uint64_t)LVMPS_OWNERSHIP_INTEGRATION_EFFECTS_HASH ||
           actor_hash == (uint64_t)LVMPS_OWNERSHIP_INTEGRATION_OUTBOX_HASH ||
           actor_hash == (uint64_t)LVMPS_OWNERSHIP_INTEGRATION_RECOVERY_HASH;
}

static lv_err own_validate_evidence_shape(const lv_evidence *ev, lv_diag *diag,
                                          uint32_t line)
{
    if (ev == NULL) {
        return LV_OK;
    }
    if (ev->kind > (uint32_t)LV_EVIDENCE_DISPOSAL ||
        ev->len > (size_t)LVMPS_OWNERSHIP_EVIDENCE_MAX ||
        (ev->len > 0u && ev->data == NULL)) {
        return own_args(diag, line);
    }
    return LV_OK;
}

static bool own_evidence_nonempty(const lv_evidence *ev)
{
    return ev != NULL && ev->len > 0u && ev->data != NULL;
}

/* Import evidence into a bounded inline buffer. dst.evidence.data stays NULL
 * internally; outputs re-point it at the slot buffer. */
static lv_err own_ev_import(lv_evidence *dst, uint8_t *buf,
                            const lv_evidence *src, lv_diag *diag,
                            uint32_t line)
{
    lv_err err;
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return LV_OK;
    }
    err = own_validate_evidence_shape(src, diag, line);
    if (err != LV_OK) {
        return err;
    }
    *dst = *src;
    dst->data = NULL;
    dst->len = src->len;
    if (src->len > 0u) {
        memcpy(buf, src->data, src->len);
        if (dst->digest == 0u) {
            dst->digest = lvmps_fnv1a64(src->data, src->len);
        }
    }
    return LV_OK;
}

static void own_fill_record(const own_record_slot *s, lv_ownership_record *out)
{
    *out = s->rec;
    out->struct_size = (uint32_t)sizeof(*out);
    out->evidence.data = s->rec.evidence.len > 0u ? s->ev : NULL;
}

static void own_fill_transfer(const own_transfer_slot *s,
                              lv_ownership_transfer *out)
{
    *out = s->tr;
    out->struct_size = (uint32_t)sizeof(*out);
    out->evidence.data = s->tr.evidence.len > 0u ? s->ev : NULL;
}

static void own_fill_obligation(const own_obligation_slot *s,
                                lv_ownership_obligation *out)
{
    *out = s->ob;
    out->struct_size = (uint32_t)sizeof(*out);
    out->evidence.data = s->ob.evidence.len > 0u ? s->ev : NULL;
}

/* -------------------------------------------------------------- lookups */

static uint32_t own_find_record(const lv_ownership *st, uint64_t object_id,
                                uint64_t object_generation, uint32_t dimension)
{
    uint32_t i;
    for (i = 0u; i < st->max_records; ++i) {
        const lv_ownership_record *r = &st->records[i].rec;
        if (r->record_id != 0u && r->object_id == object_id &&
            r->object_generation == object_generation &&
            r->dimension == dimension) {
            return i;
        }
    }
    return UINT32_MAX;
}

static uint32_t own_find_record_by_id(const lv_ownership *st, uint64_t id)
{
    uint32_t i;
    for (i = 0u; i < st->max_records; ++i) {
        if (st->records[i].rec.record_id == id) {
            return i;
        }
    }
    return UINT32_MAX;
}

static uint32_t own_find_transfer(const lv_ownership *st, uint64_t id)
{
    uint32_t i;
    for (i = 0u; i < st->max_transfers; ++i) {
        if (st->transfers[i].tr.transfer_id == id) {
            return i;
        }
    }
    return UINT32_MAX;
}

static uint32_t own_find_obligation(const lv_ownership *st, uint64_t id)
{
    uint32_t i;
    for (i = 0u; i < st->max_obligations; ++i) {
        if (st->obligations[i].ob.obligation_id == id) {
            return i;
        }
    }
    return UINT32_MAX;
}

static uint32_t own_free_record(const lv_ownership *st)
{
    uint32_t i;
    for (i = 0u; i < st->max_records; ++i) {
        if (st->records[i].rec.record_id == 0u) {
            return i;
        }
    }
    return UINT32_MAX;
}

static uint32_t own_free_transfer(const lv_ownership *st)
{
    uint32_t i;
    for (i = 0u; i < st->max_transfers; ++i) {
        if (st->transfers[i].tr.transfer_id == 0u) {
            return i;
        }
    }
    return UINT32_MAX;
}

static uint32_t own_free_obligation(const lv_ownership *st)
{
    uint32_t i;
    for (i = 0u; i < st->max_obligations; ++i) {
        if (st->obligations[i].ob.obligation_id == 0u) {
            return i;
        }
    }
    return UINT32_MAX;
}

static uint64_t own_open_obligations(const lv_ownership *st,
                                     const lv_ownership_record *rec)
{
    uint64_t n = 0u;
    uint32_t i;
    for (i = 0u; i < st->max_obligations; ++i) {
        const lv_ownership_obligation *o = &st->obligations[i].ob;
        if (o->obligation_id != 0u && o->object_id == rec->object_id &&
            o->object_generation == rec->object_generation &&
            o->dimension == rec->dimension &&
            o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN) {
            n++;
        }
    }
    return n;
}

static bool own_pool_active(const lv_ownership *st,
                            const lv_ownership_owner *pool)
{
    uint32_t i;
    for (i = 0u; i < st->max_records; ++i) {
        const lv_ownership_record *r = &st->records[i].rec;
        if (r->record_id != 0u &&
            r->owner.kind == (uint32_t)LV_OWNERSHIP_OWNER_POOL &&
            own_owner_equal(&r->owner, pool)) {
            return true;
        }
    }
    for (i = 0u; i < st->max_transfers; ++i) {
        const lv_ownership_transfer *t = &st->transfers[i].tr;
        if (t->transfer_id == 0u) {
            continue;
        }
        if ((t->from.kind == (uint32_t)LV_OWNERSHIP_OWNER_POOL &&
             own_owner_equal(&t->from, pool)) ||
            (t->to.kind == (uint32_t)LV_OWNERSHIP_OWNER_POOL &&
             own_owner_equal(&t->to, pool))) {
            return true;
        }
    }
    for (i = 0u; i < st->max_obligations; ++i) {
        const lv_ownership_obligation *o = &st->obligations[i].ob;
        if (o->obligation_id != 0u &&
            o->responsible.kind == (uint32_t)LV_OWNERSHIP_OWNER_POOL &&
            own_owner_equal(&o->responsible, pool)) {
            return true;
        }
    }
    return false;
}

/* COATTACHED: a later dimension of the same object generation must stay with
 * the owner already established for the object (the type default owner is the
 * owner that acquired the first declared dimension). ENDED records do not
 * bind a live owner. */
static bool own_coattached_conflict(const lv_ownership *st, uint64_t object_id,
                                    uint64_t object_generation,
                                    uint32_t dimension,
                                    const lv_ownership_owner *owner)
{
    uint32_t i;
    for (i = 0u; i < st->max_records; ++i) {
        const lv_ownership_record *r = &st->records[i].rec;
        if (r->record_id == 0u || r->object_id != object_id ||
            r->object_generation != object_generation ||
            r->dimension == dimension ||
            r->state == (uint32_t)LV_OWNERSHIP_STATE_ENDED) {
            continue;
        }
        if (!own_owner_equal(&r->owner, owner)) {
            return true;
        }
    }
    return false;
}

/* --------------------------------------------------- statistics / flags */

static uint32_t own_flags_with_counts(uint32_t base_flags,
                                      const lv_ownership_record *r)
{
    uint32_t f = base_flags &
                 ((uint32_t)LV_OWNERSHIP_FLAG_COATTACHED |
                  (uint32_t)LV_OWNERSHIP_FLAG_NON_TRANSFERABLE |
                  (uint32_t)LV_OWNERSHIP_FLAG_ENDED |
                  (uint32_t)LV_OWNERSHIP_FLAG_ISOLATED);
    if (r->unknown_effects > 0u) {
        f |= (uint32_t)LV_OWNERSHIP_FLAG_UNKNOWN_OBLIGATIONS;
    }
    if (r->unknown_effects > 0u || r->obligations_handed_over > 0u) {
        f |= (uint32_t)LV_OWNERSHIP_FLAG_RESPONSIBILITY_RETAINED;
    }
    return f;
}

static void own_recompute_counts(lv_ownership *st)
{
    uint32_t i;
    uint64_t objects = 0u;
    uint64_t held = 0u;
    uint64_t pending = 0u;
    uint64_t ended = 0u;
    uint64_t isolated = 0u;
    uint64_t ob_open = 0u;
    uint64_t ob_handed = 0u;
    uint64_t ob_settled = 0u;
    uint64_t unknown = 0u;
    uint64_t started = 0u;
    uint64_t confirmed = 0u;
    uint64_t declined = 0u;

    for (i = 0u; i < st->max_records; ++i) {
        const lv_ownership_record *r = &st->records[i].rec;
        if (r->record_id == 0u) {
            continue;
        }
        objects++;
        if (r->state == (uint32_t)LV_OWNERSHIP_STATE_HELD) {
            held++;
        } else if (r->state == (uint32_t)LV_OWNERSHIP_STATE_TRANSFER_PENDING) {
            pending++;
        } else if (r->state == (uint32_t)LV_OWNERSHIP_STATE_ENDED) {
            ended++;
        } else if (r->state == (uint32_t)LV_OWNERSHIP_STATE_ISOLATED) {
            isolated++;
        }
        unknown += r->unknown_effects;
    }
    for (i = 0u; i < st->max_obligations; ++i) {
        const lv_ownership_obligation *o = &st->obligations[i].ob;
        if (o->obligation_id == 0u) {
            continue;
        }
        if (o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN) {
            ob_open++;
        } else if (o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER) {
            ob_handed++;
        } else if (o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_SETTLED) {
            ob_settled++;
        }
    }
    for (i = 0u; i < st->max_transfers; ++i) {
        const lv_ownership_transfer *t = &st->transfers[i].tr;
        if (t->transfer_id == 0u) {
            continue;
        }
        started++;
        if (t->state == (uint32_t)LV_OWNERSHIP_TRANSFER_CONFIRMED) {
            confirmed++;
        } else if (t->state == (uint32_t)LV_OWNERSHIP_TRANSFER_CANCELED) {
            declined++;
        }
    }
    st->stats.objects = objects;
    st->stats.held = held;
    st->stats.transfer_pending = pending;
    st->stats.ended = ended;
    st->stats.isolated = isolated;
    st->stats.obligations_open = ob_open;
    st->stats.obligations_handed_over = ob_handed;
    st->stats.obligations_settled = ob_settled;
    st->stats.unknown_effects = unknown;
    st->stats.transfers_started = started;
    st->stats.transfers_confirmed = confirmed;
    st->stats.transfers_declined = declined;
}

/* Recompute one record's obligation counters from the current obligation
 * slots, optionally overriding the slots listed in idx[] with tmp[]. */
static void own_recalc_record(lv_ownership *st, own_record_slot *rec,
                              const uint32_t *idx,
                              const own_obligation_slot *tmp, uint32_t ntmp)
{
    uint64_t open = 0u;
    uint64_t handed = 0u;
    uint64_t settled = 0u;
    uint64_t unknown = 0u;
    uint32_t i;
    for (i = 0u; i < st->max_obligations; ++i) {
        const lv_ownership_obligation *o = &st->obligations[i].ob;
        uint32_t j;
        bool replaced = false;
        for (j = 0u; j < ntmp; ++j) {
            if (idx[j] == i) {
                o = &tmp[j].ob;
                replaced = true;
                break;
            }
        }
        if (!replaced && o->obligation_id == 0u) {
            continue;
        }
        if (o->obligation_id == 0u || o->object_id != rec->rec.object_id ||
            o->object_generation != rec->rec.object_generation ||
            o->dimension != rec->rec.dimension) {
            continue;
        }
        if (o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN) {
            open++;
        } else if (o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER) {
            handed++;
        } else if (o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_SETTLED) {
            settled++;
        }
        if (o->kind == (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT &&
            o->state != (uint32_t)LV_OWNERSHIP_OBLIGATION_SETTLED) {
            unknown++;
        }
    }
    rec->rec.obligations_open = open;
    rec->rec.obligations_handed_over = handed;
    rec->rec.obligations_settled = settled;
    rec->rec.unknown_effects = unknown;
    rec->rec.flags = own_flags_with_counts(rec->rec.flags, &rec->rec);
}

/* --------------------------------------------------- type declaration */

static lv_err own_type_decl(lv_ownership *st, lv_diag *diag,
                            const lv_type_pin *pin, uint32_t dimension,
                            uint32_t *out_dim_flags, uint32_t *out_rec_flags,
                            bool *out_declared, uint32_t line)
{
    lv_type_record rec;
    lv_diag tdiag;
    lv_err err;
    uint32_t i;
    bool found_decl = false;
    uint32_t decl_flags = 0u;
    uint32_t rec_flags = 0u;

    *out_dim_flags = 0u;
    *out_rec_flags = 0u;
    if (out_declared != NULL) {
        *out_declared = false;
    }
    if (pin == NULL || pin->type_id == 0u) {
        return LV_OK; /* no type declaration: explicit mechanism rules only */
    }
    if (pin->struct_size != (uint32_t)sizeof(*pin) ||
        pin->format != LVMPS_TYPE_PIN_FORMAT_V1 || pin->type_version == 0u ||
        pin->content_hash == 0u || pin->reserved != 0u) {
        return own_args(diag, line);
    }
    if (st->cfg.types == NULL || st->cfg.types->verify_type_pin == NULL ||
        st->cfg.types->api_version < LVMPS_TYPE_SYSTEM_API_VERSION_M2) {
        return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_OWNERSHIP_DETAIL_TYPE, line);
    }
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    memset(&tdiag, 0, sizeof(tdiag));
    err = st->cfg.types->verify_type_pin(st->cfg.types->ctx, pin, &rec, &tdiag);
    if (err != LV_OK) {
        if (err == LV_E_NOT_READY) {
            return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                 LVMPS_OWNERSHIP_DETAIL_TYPE, line);
        }
        if (err == LV_E_INTERNAL) {
            return own_fail_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                 LVMPS_OWNERSHIP_DETAIL_TYPE, line);
        }
        return own_fail_diag(diag, LV_E_OUT_OF_SCOPE,
                             LV_REASON_MISSING_COVERAGE,
                             LVMPS_OWNERSHIP_DETAIL_TYPE, line);
    }
    if ((rec.ownership.dimensions & dimension) == 0u) {
        return own_fail_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                             LVMPS_OWNERSHIP_DETAIL_TYPE, line);
    }
    for (i = 0u; i < rec.ownership.dim_decl_count; ++i) {
        const lv_ownership_dim_decl *d = &rec.ownership.dim_decls[i];
        if (d->dimension == dimension) {
            found_decl = true;
            decl_flags = d->flags;
            break;
        }
    }
    if (rec.ownership.dim_decl_count > 0u && !found_decl) {
        return own_fail_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                             LVMPS_OWNERSHIP_DETAIL_TYPE, line);
    }
    if ((decl_flags & (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED) != 0u) {
        rec_flags |= (uint32_t)LV_OWNERSHIP_FLAG_COATTACHED;
    }
    if ((decl_flags & (uint32_t)LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE) != 0u) {
        rec_flags |= (uint32_t)LV_OWNERSHIP_FLAG_NON_TRANSFERABLE;
    }
    *out_dim_flags = decl_flags;
    *out_rec_flags = rec_flags;
    if (out_declared != NULL) {
        *out_declared = found_decl;
    }
    return LV_OK;
}

/* ---------------------------------------------------------- clock / fault */

static lv_err own_now(lv_ownership *st, lv_mono_time *out, lv_diag *diag,
                      uint32_t line)
{
    memset(out, 0, sizeof(*out));
    if (st->cfg.clock == NULL ||
        st->cfg.clock(st->cfg.clock_ctx, out) != LV_OK || out->ns == 0u) {
        return own_fail_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             LVMPS_OWNERSHIP_DETAIL_ARGS, line);
    }
    return LV_OK;
}

static void own_emit_fault(lv_ownership *st, const lv_cell_id *actor,
                           const lv_op_id *op, const lv_evidence *ev,
                           const lv_diag *diag)
{
    lv_fault_record fr;
    lv_cell_info ci;
    lv_diag fdiag;
    lv_evidence fev;

    if (st == NULL || st->cfg.faults == NULL || actor == NULL ||
        !lvmps_cell_id_valid(*actor)) {
        return;
    }
    memset(&fr, 0, sizeof(fr));
    memset(&ci, 0, sizeof(ci));
    if (lvmps_cell_core_get(st->cfg.cells, actor, &ci) == LV_OK) {
        fr.mode = ci.mode;
    } else {
        fr.mode = (uint32_t)LV_MODE_RESTRICTED;
    }
    fr.subject = *actor;
    if (op != NULL && lvmps_op_id_valid(*op)) {
        fr.op = *op;
    }
    fr.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
    fr.reason = diag != NULL ? (uint32_t)diag->reason : (uint32_t)LV_REASON_INTERNAL;
    fr.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
    fr.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
    fr.flags = (uint32_t)LV_FAULT_FLAG_NONE;
    if (ev != NULL) {
        memset(&fev, 0, sizeof(fev));
        if (ev->kind <= (uint32_t)LV_EVIDENCE_DISPOSAL) {
            fev.kind = ev->kind;
            fev.version = ev->version;
            if (ev->len > 0u && ev->data != NULL) {
                fev.data = ev->data;
                fev.len = ev->len > (size_t)LVMPS_FAULT_EVIDENCE_MAX
                              ? (size_t)LVMPS_FAULT_EVIDENCE_MAX
                              : ev->len;
            }
            fr.evidence = fev;
        }
    }
    memset(&fdiag, 0, sizeof(fdiag));
    (void)lvmps_fault_emit(st->cfg.faults, &fr, &fdiag);
}

static void own_account_fail(lv_ownership *st, lv_diag *diag,
                             const lv_cell_id *actor, const lv_op_id *op,
                             const lv_evidence *ev)
{
    if (st == NULL) {
        return;
    }
    st->stats.rejects++;
    if (diag != NULL && diag->detail != NULL) {
        if (strcmp(diag->detail, LVMPS_OWNERSHIP_DETAIL_STALE) == 0) {
            st->stats.stale_rejects++;
        } else if (strcmp(diag->detail, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER) == 0 ||
                   strcmp(diag->detail, LVMPS_OWNERSHIP_DETAIL_DUAL_OWNER) == 0) {
            st->stats.owner_rejects++;
        } else if (strcmp(diag->detail, LVMPS_OWNERSHIP_DETAIL_CAPACITY) == 0) {
            st->stats.capacity_rejects++;
        }
    }
    if (actor != NULL) {
        own_emit_fault(st, actor, op, ev, diag);
    }
}

/* ------------------------------------------------------- persistence */

static lv_err own_persist_event(lv_ownership *st, uint32_t kind,
                                lv_diag *diag, uint32_t line,
                                const own_record_slot *rec,
                                const own_transfer_slot *tr,
                                const own_obligation_slot *const *obs,
                                uint32_t nobs, const lv_op_id *op,
                                const lv_cell_id *subject)
{
    uint8_t *payload = NULL;
    size_t plen = 0u;
    lv_store_log_append spec;
    lv_store_log_append_result ares;
    lv_diag sdiag;
    lv_err err;

    if (st->cfg.store == NULL) {
        return LV_OK; /* validated at open: AT0 context-local only */
    }
    err = own_event_encode(kind, rec, tr, obs, nobs, &payload, &plen);
    if (err != LV_OK) {
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_STORE, line);
    }
    if (plen > (size_t)LVMPS_STORE_LOG_RECORD_MAX) {
        free(payload);
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_STORE, line);
    }
    memset(&spec, 0, sizeof(spec));
    memset(&ares, 0, sizeof(ares));
    memset(&sdiag, 0, sizeof(sdiag));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.flags = 0u;
    spec.writer_id = st->cfg.writer_id;
    spec.kind = (uint32_t)LV_LOG_KIND_CUSTOM;
    if (op != NULL) {
        spec.op = *op;
    }
    if (subject != NULL) {
        spec.subject = *subject;
    }
    spec.payload.ptr = payload;
    spec.payload.len = plen;
    spec.required_durability = st->cfg.required_durability;
    ares.struct_size = (uint32_t)sizeof(ares);
    err = st->cfg.store->append_log(st->cfg.store_handle, &spec, &ares, &sdiag);
    if (err != LV_OK || ares.outcome != (uint32_t)LV_STORE_OUTCOME_COMPLETED ||
        ares.persisted != 1u ||
        ares.achieved_durability < st->cfg.required_durability ||
        ares.sequence == 0u) {
        uint32_t outcome = ares.outcome;
        free(payload);
        if (err == LV_E_ARENA_FULL || err == LV_E_POOL_FULL) {
            return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                 LVMPS_OWNERSHIP_DETAIL_STORE, line);
        }
        if (outcome == (uint32_t)LV_STORE_OUTCOME_UNKNOWN) {
            return own_fail_diag(diag, LV_E_NOT_READY,
                                 LV_REASON_UNKNOWN_OUTCOME,
                                 LVMPS_OWNERSHIP_DETAIL_STORE, line);
        }
        return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_OWNERSHIP_DETAIL_STORE, line);
    }
    free(payload);
    return LV_OK;
}

static lv_err own_replay_upsert_record(lv_ownership *st,
                                       const own_record_slot *in)
{
    lv_diag ld;
    uint32_t idx;
    const lv_ownership_record *r = &in->rec;
    memset(&ld, 0, sizeof(ld));
    if (r->record_id == 0u || r->object_id == 0u ||
        r->object_generation == 0u || !own_dim_valid(r->dimension) ||
        !own_record_state_valid(r->state) || r->ownership_generation == 0u ||
        r->record_generation == 0u || r->reserved != 0u ||
        own_validate_owner_shape(&r->owner, &ld, 0u) != LV_OK) {
        return LV_E_TYPE_MISMATCH;
    }
    idx = own_find_record_by_id(st, r->record_id);
    if (idx != UINT32_MAX) {
        st->records[idx] = *in;
        return LV_OK;
    }
    if (own_find_record(st, r->object_id, r->object_generation,
                        r->dimension) != UINT32_MAX) {
        return LV_E_TYPE_MISMATCH;
    }
    idx = own_free_record(st);
    if (idx == UINT32_MAX) {
        return LV_E_POOL_FULL;
    }
    st->records[idx] = *in;
    return LV_OK;
}

static lv_err own_replay_upsert_transfer(lv_ownership *st,
                                         const own_transfer_slot *in)
{
    lv_diag ld;
    uint32_t idx;
    const lv_ownership_transfer *t = &in->tr;
    memset(&ld, 0, sizeof(ld));
    if (t->transfer_id == 0u || t->object_id == 0u ||
        t->object_generation == 0u || !own_dim_valid(t->dimension) ||
        !own_transfer_state_valid(t->state) ||
        own_validate_owner_shape(&t->from, &ld, 0u) != LV_OK ||
        own_validate_owner_shape(&t->to, &ld, 0u) != LV_OK ||
        t->required_confirmations != 2u || t->reserved != 0u) {
        return LV_E_TYPE_MISMATCH;
    }
    idx = own_find_transfer(st, t->transfer_id);
    if (idx != UINT32_MAX) {
        st->transfers[idx] = *in;
        return LV_OK;
    }
    idx = own_free_transfer(st);
    if (idx == UINT32_MAX) {
        return LV_E_POOL_FULL;
    }
    st->transfers[idx] = *in;
    return LV_OK;
}

static lv_err own_replay_upsert_obligation(lv_ownership *st,
                                           const own_obligation_slot *in)
{
    lv_diag ld;
    uint32_t idx;
    const lv_ownership_obligation *o = &in->ob;
    memset(&ld, 0, sizeof(ld));
    if (o->obligation_id == 0u || o->object_id == 0u ||
        o->object_generation == 0u || !own_dim_valid(o->dimension) ||
        !own_ob_kind_valid(o->kind) || !own_ob_state_valid(o->state) ||
        o->obligation_generation == 0u || o->flags != 0u ||
        o->reserved != 0u || o->reserved2 != 0u ||
        own_validate_owner_shape(&o->responsible, &ld, 0u) != LV_OK) {
        return LV_E_TYPE_MISMATCH;
    }
    idx = own_find_obligation(st, o->obligation_id);
    if (idx != UINT32_MAX) {
        st->obligations[idx] = *in;
        return LV_OK;
    }
    idx = own_free_obligation(st);
    if (idx == UINT32_MAX) {
        return LV_E_POOL_FULL;
    }
    st->obligations[idx] = *in;
    return LV_OK;
}

static lv_err own_replay_one(lv_ownership *st, const own_event *ev)
{
    uint32_t i;
    lv_err err;
    for (i = 0u; i < ev->n_records; ++i) {
        err = own_replay_upsert_record(st, &ev->records[i]);
        if (err != LV_OK) {
            return err;
        }
    }
    for (i = 0u; i < ev->n_transfers; ++i) {
        err = own_replay_upsert_transfer(st, &ev->transfers[i]);
        if (err != LV_OK) {
            return err;
        }
    }
    for (i = 0u; i < ev->n_obligations; ++i) {
        err = own_replay_upsert_obligation(st, &ev->obligations[i]);
        if (err != LV_OK) {
            return err;
        }
    }
    return LV_OK;
}

static lv_err own_replay(lv_ownership *st, lv_diag *diag)
{
    uint8_t *payload = NULL;
    lv_log_record *recs = NULL;
    uint64_t from_seq = 0u;
    uint32_t page;
    lv_err result = LV_OK;
    uint32_t i;

    payload = (uint8_t *)malloc((size_t)LVMPS_STORE_LOG_RECORD_MAX);
    recs = (lv_log_record *)calloc(32u, sizeof(*recs));
    if (payload == NULL || recs == NULL) {
        free(payload);
        free(recs);
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_STORE, __LINE__);
    }
    for (page = 0u; page < 100000u; ++page) {
        lv_store_log_scan scan;
        lv_store_log_scan_result sres;
        lv_diag sdiag;
        lv_err err;

        memset(&scan, 0, sizeof(scan));
        memset(&sres, 0, sizeof(sres));
        memset(&sdiag, 0, sizeof(sdiag));
        memset(recs, 0, 32u * sizeof(*recs));
        scan.struct_size = (uint32_t)sizeof(scan);
        scan.flags = 0u;
        scan.writer_id = st->cfg.writer_id;
        scan.from_sequence = from_seq;
        scan.out_records = recs;
        scan.record_cap = 32u;
        scan.payload_buf = payload;
        scan.payload_cap = (size_t)LVMPS_STORE_LOG_RECORD_MAX;
        sres.struct_size = (uint32_t)sizeof(sres);
        err = st->cfg.store->scan_log(st->cfg.store_handle, &scan, &sres,
                                      &sdiag);
        if (err != LV_OK) {
            result = own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_OWNERSHIP_DETAIL_STORE, __LINE__);
            break;
        }
        for (i = 0u; i < sres.records_read; ++i) {
            own_event ev;
            err = own_event_decode(recs[i].payload.ptr,
                                   recs[i].payload.len, &ev);
            if (err != LV_OK) {
                result = own_fail_diag(diag, LV_E_NOT_READY,
                                       LV_REASON_NOT_READY,
                                       LVMPS_OWNERSHIP_DETAIL_STORE, __LINE__);
                break;
            }
            err = own_replay_one(st, &ev);
            own_event_free(&ev);
            if (err != LV_OK) {
                if (err == LV_E_POOL_FULL) {
                    result = own_fail_diag(diag, LV_E_POOL_FULL,
                                           LV_REASON_CAPACITY,
                                           LVMPS_OWNERSHIP_DETAIL_CAPACITY,
                                           __LINE__);
                } else {
                    result = own_fail_diag(diag, LV_E_NOT_READY,
                                           LV_REASON_NOT_READY,
                                           LVMPS_OWNERSHIP_DETAIL_STORE,
                                           __LINE__);
                }
                break;
            }
        }
        if (result != LV_OK) {
            break;
        }
        if ((sres.flags & (uint32_t)LV_STORE_LOG_SCAN_FLAG_HAS_MORE) == 0u) {
            break;
        }
        if (sres.next_sequence != 0u) {
            from_seq = sres.next_sequence;
        } else if (sres.records_read > 0u) {
            from_seq = recs[sres.records_read - 1u].sequence + 1u;
        } else {
            result = own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_OWNERSHIP_DETAIL_STORE, __LINE__);
            break;
        }
    }
    free(payload);
    free(recs);
    return result;
}

static void own_finish_replay_counters(lv_ownership *st)
{
    uint32_t i;
    uint64_t max_record = 0u;
    uint64_t max_transfer = 0u;
    uint64_t max_obligation = 0u;
    uint64_t ended_records = 0u;
    for (i = 0u; i < st->max_records; ++i) {
        const lv_ownership_record *r = &st->records[i].rec;
        if (r->record_id > max_record) {
            max_record = r->record_id;
        }
        if (r->state == (uint32_t)LV_OWNERSHIP_STATE_ENDED) {
            ended_records++;
        }
    }
    for (i = 0u; i < st->max_transfers; ++i) {
        if (st->transfers[i].tr.transfer_id > max_transfer) {
            max_transfer = st->transfers[i].tr.transfer_id;
        }
    }
    for (i = 0u; i < st->max_obligations; ++i) {
        if (st->obligations[i].ob.obligation_id > max_obligation) {
            max_obligation = st->obligations[i].ob.obligation_id;
        }
    }
    st->next_record_id = max_record + 1u;
    st->next_transfer_id = max_transfer + 1u;
    st->next_obligation_id = max_obligation + 1u;
    own_recompute_counts(st);
    st->stats.end_actions = ended_records;
}

/* --------------------------------------------------------- acquire/derive */

static lv_err own_do_acquire(lv_ownership *st,
                             const lv_ownership_acquire_request *req,
                             lv_ownership_record *out, lv_diag *diag)
{
    lv_err err;
    uint32_t idx;
    uint32_t dim_flags = 0u;
    uint32_t rec_flags = 0u;
    own_record_slot tmp;
    lv_mono_time now;

    if (req == NULL) {
        return own_args(diag, __LINE__);
    }
    if (req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->object_id == 0u ||
        req->object_generation == 0u || !own_dim_valid(req->dimension)) {
        return own_args(diag, __LINE__);
    }
    err = own_validate_op(&req->op, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_actor(st, req->actor, req->actor_id_hash, diag,
                             __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_owner(st, &req->owner, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_evidence_shape(&req->evidence, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    if (own_find_record(st, req->object_id, req->object_generation,
                        req->dimension) != UINT32_MAX) {
        return own_dual_owner(diag, __LINE__);
    }
    idx = own_free_record(st);
    if (idx == UINT32_MAX) {
        return own_capacity(diag, __LINE__);
    }
    if (!own_owner_matches_actor(&req->owner, req->actor,
                                 req->actor_id_hash)) {
        return own_not_owner(diag, __LINE__);
    }
    err = own_type_decl(st, diag, &req->type_pin, req->dimension, &dim_flags,
                        &rec_flags, NULL, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    (void)dim_flags;
    if ((rec_flags & (uint32_t)LV_OWNERSHIP_FLAG_COATTACHED) != 0u &&
        own_coattached_conflict(st, req->object_id, req->object_generation,
                                req->dimension, &req->owner)) {
        return own_fail_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE,
                             __LINE__);
    }
    err = own_now(st, &now, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    memset(&tmp, 0, sizeof(tmp));
    tmp.rec.struct_size = (uint32_t)sizeof(tmp.rec);
    tmp.rec.flags = rec_flags;
    tmp.rec.record_id = st->next_record_id;
    tmp.rec.object_id = req->object_id;
    tmp.rec.object_generation = req->object_generation;
    tmp.rec.dimension = req->dimension;
    tmp.rec.state = (uint32_t)LV_OWNERSHIP_STATE_HELD;
    tmp.rec.owner = req->owner;
    tmp.rec.ownership_generation = 1u;
    tmp.rec.record_generation = 1u;
    tmp.rec.pending_transfer_id = 0u;
    tmp.rec.type_pin = req->type_pin;
    tmp.rec.created_op = req->op;
    tmp.rec.updated_op = req->op;
    err = own_ev_import(&tmp.rec.evidence, tmp.ev, &req->evidence, diag,
                        __LINE__);
    if (err != LV_OK) {
        return err;
    }
    tmp.rec.created_at = now;
    tmp.rec.updated_at = now;
    err = own_persist_event(st, OWN_JEV_ACQUIRE, diag, __LINE__, &tmp, NULL,
                            NULL, 0u, &req->op, &req->actor);
    if (err != LV_OK) {
        return err;
    }
    st->records[idx] = tmp;
    st->next_record_id++;
    own_recompute_counts(st);
    if (out != NULL) {
        own_fill_record(&st->records[idx], out);
    }
    own_clear_diag(diag, "lvmps_ownership_acquire");
    return LV_OK;
}

static lv_err own_do_derive(lv_ownership *st,
                            const lv_ownership_derive_request *req,
                            lv_ownership_record *out, lv_diag *diag)
{
    lv_err err;
    uint32_t pidx;
    uint32_t cidx;
    uint32_t dim_flags = 0u;
    uint32_t rec_flags = 0u;
    uint32_t effective_flags = 0u;
    uint32_t effective_rec_flags = 0u;
    bool has_decl = false;
    lv_type_pin pin;
    lv_ownership_owner child_owner;
    own_record_slot tmp;
    lv_mono_time now;

    if (req == NULL) {
        return own_args(diag, __LINE__);
    }
    if (req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->parent_object_id == 0u ||
        req->parent_object_generation == 0u || req->child_object_id == 0u ||
        req->child_object_generation == 0u || !own_dim_valid(req->dimension)) {
        return own_args(diag, __LINE__);
    }
    err = own_validate_op(&req->op, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_actor(st, req->actor, req->actor_id_hash, diag,
                             __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_owner(st, &req->child_owner, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_evidence_shape(&req->evidence, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    pidx = own_find_record(st, req->parent_object_id,
                           req->parent_object_generation, req->dimension);
    if (pidx == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    if (!own_owner_matches_actor(&st->records[pidx].rec.owner, req->actor,
                                 req->actor_id_hash)) {
        return own_not_owner(diag, __LINE__);
    }
    if (req->expected_parent_ownership_generation !=
        st->records[pidx].rec.ownership_generation) {
        return own_stale(diag, __LINE__);
    }
    if (st->records[pidx].rec.state != (uint32_t)LV_OWNERSHIP_STATE_HELD &&
        st->records[pidx].rec.state !=
            (uint32_t)LV_OWNERSHIP_STATE_TRANSFER_PENDING) {
        return own_not_owner(diag, __LINE__);
    }
    if (own_find_record(st, req->child_object_id,
                        req->child_object_generation,
                        req->dimension) != UINT32_MAX) {
        return own_dual_owner(diag, __LINE__);
    }
    cidx = own_free_record(st);
    if (cidx == UINT32_MAX) {
        return own_capacity(diag, __LINE__);
    }
    memset(&pin, 0, sizeof(pin));
    if (req->type_pin.type_id != 0u) {
        pin = req->type_pin;
    } else if (st->records[pidx].rec.type_pin.type_id != 0u) {
        pin = st->records[pidx].rec.type_pin;
    }
    err = own_type_decl(st, diag, &pin, req->dimension, &dim_flags,
                        &rec_flags, &has_decl, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    effective_flags = dim_flags;
    effective_rec_flags = rec_flags;
    child_owner = req->child_owner;
    if ((effective_rec_flags & (uint32_t)LV_OWNERSHIP_FLAG_COATTACHED) != 0u) {
        /* COATTACHED forces the derived child to the parent's current owner. */
        child_owner = st->records[pidx].rec.owner;
    } else if (has_decl &&
               (effective_flags & (uint32_t)LV_OWNERSHIP_DIM_FLAG_SEPARABLE) ==
                   0u) {
        /* Without SEPARABLE the child may not be separated from the parent
         * owner (M1 profile with no M2 extension imposes no such rule). */
        if (!own_owner_equal(&child_owner, &st->records[pidx].rec.owner)) {
            return own_fail_diag(diag, LV_E_OUT_OF_SCOPE,
                                 LV_REASON_OUT_OF_SCOPE,
                                 LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE,
                                 __LINE__);
        }
    }
    err = own_now(st, &now, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    memset(&tmp, 0, sizeof(tmp));
    tmp.rec.struct_size = (uint32_t)sizeof(tmp.rec);
    tmp.rec.flags = effective_rec_flags;
    tmp.rec.record_id = st->next_record_id;
    tmp.rec.object_id = req->child_object_id;
    tmp.rec.object_generation = req->child_object_generation;
    tmp.rec.dimension = req->dimension;
    tmp.rec.state = (uint32_t)LV_OWNERSHIP_STATE_HELD;
    tmp.rec.owner = child_owner;
    tmp.rec.ownership_generation = 1u;
    tmp.rec.record_generation = 1u;
    tmp.rec.type_pin = pin;
    tmp.rec.created_op = req->op;
    tmp.rec.updated_op = req->op;
    err = own_ev_import(&tmp.rec.evidence, tmp.ev, &req->evidence, diag,
                        __LINE__);
    if (err != LV_OK) {
        return err;
    }
    tmp.rec.created_at = now;
    tmp.rec.updated_at = now;
    err = own_persist_event(st, OWN_JEV_DERIVE, diag, __LINE__, &tmp, NULL,
                            NULL, 0u, &req->op, &req->actor);
    if (err != LV_OK) {
        return err;
    }
    st->records[cidx] = tmp;
    st->next_record_id++;
    own_recompute_counts(st);
    if (out != NULL) {
        own_fill_record(&st->records[cidx], out);
    }
    own_clear_diag(diag, "lvmps_ownership_derive");
    return LV_OK;
}

/* ------------------------------------------------------------- transfer */

static lv_err own_do_transfer_begin(lv_ownership *st,
                                    const lv_ownership_transfer_request *req,
                                    lv_ownership_transfer *out,
                                    lv_diag *diag)
{
    lv_err err;
    uint32_t ri;
    uint32_t ti;
    own_record_slot tmp_rec;
    own_transfer_slot tmp_tr;
    lv_mono_time now;

    if (req == NULL) {
        return own_args(diag, __LINE__);
    }
    if (req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->object_id == 0u ||
        req->object_generation == 0u || !own_dim_valid(req->dimension)) {
        return own_args(diag, __LINE__);
    }
    err = own_validate_op(&req->op, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_actor(st, req->actor, req->actor_id_hash, diag,
                             __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_owner(st, &req->receiver, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_evidence_shape(&req->evidence, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    ri = own_find_record(st, req->object_id, req->object_generation,
                         req->dimension);
    if (ri == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    if (!own_owner_matches_actor(&st->records[ri].rec.owner, req->actor,
                                 req->actor_id_hash)) {
        return own_not_owner(diag, __LINE__);
    }
    if (st->records[ri].rec.state != (uint32_t)LV_OWNERSHIP_STATE_HELD) {
        return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE, __LINE__);
    }
    if (req->expected_ownership_generation !=
        st->records[ri].rec.ownership_generation) {
        return own_stale(diag, __LINE__);
    }
    if ((st->records[ri].rec.flags &
         (uint32_t)LV_OWNERSHIP_FLAG_NON_TRANSFERABLE) != 0u) {
        return own_fail_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE,
                             __LINE__);
    }
    if (own_owner_equal(&req->receiver, &st->records[ri].rec.owner)) {
        return own_args(diag, __LINE__);
    }
    ti = own_free_transfer(st);
    if (ti == UINT32_MAX) {
        return own_capacity(diag, __LINE__);
    }
    err = own_now(st, &now, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    tmp_rec = st->records[ri];
    memset(&tmp_tr, 0, sizeof(tmp_tr));
    tmp_tr.tr.struct_size = (uint32_t)sizeof(tmp_tr.tr);
    tmp_tr.tr.transfer_id = st->next_transfer_id;
    tmp_tr.tr.object_id = tmp_rec.rec.object_id;
    tmp_tr.tr.object_generation = tmp_rec.rec.object_generation;
    tmp_tr.tr.dimension = tmp_rec.rec.dimension;
    tmp_tr.tr.state = (uint32_t)LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER;
    tmp_tr.tr.from = tmp_rec.rec.owner;
    tmp_tr.tr.to = req->receiver;
    tmp_tr.tr.expected_ownership_generation =
        tmp_rec.rec.ownership_generation;
    tmp_tr.tr.open_obligations_at_begin = own_open_obligations(st, &tmp_rec.rec);
    tmp_tr.tr.confirmations = 1u;
    tmp_tr.tr.required_confirmations = 2u;
    tmp_tr.tr.begin_op = req->op;
    tmp_tr.tr.created_at = now;
    err = own_ev_import(&tmp_tr.tr.evidence, tmp_tr.ev, &req->evidence, diag,
                        __LINE__);
    if (err != LV_OK) {
        return err;
    }
    tmp_rec.rec.pending_transfer_id = tmp_tr.tr.transfer_id;
    tmp_rec.rec.state = (uint32_t)LV_OWNERSHIP_STATE_TRANSFER_PENDING;
    tmp_rec.rec.record_generation++;
    tmp_rec.rec.updated_op = req->op;
    tmp_rec.rec.updated_at = now;
    err = own_ev_import(&tmp_rec.rec.evidence, tmp_rec.ev, &req->evidence, diag,
                        __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_persist_event(st, OWN_JEV_TRANSFER_BEGIN, diag, __LINE__,
                            &tmp_rec, &tmp_tr, NULL, 0u, &req->op,
                            &req->actor);
    if (err != LV_OK) {
        return err;
    }
    st->records[ri] = tmp_rec;
    st->transfers[ti] = tmp_tr;
    st->next_transfer_id++;
    own_recompute_counts(st);
    if (out != NULL) {
        own_fill_transfer(&st->transfers[ti], out);
    }
    own_clear_diag(diag, "lvmps_ownership_transfer_begin");
    return LV_OK;
}

static lv_err own_do_transfer_confirm(
    lv_ownership *st, const lv_ownership_transfer_confirm_request *req,
    lv_ownership_transfer *out, lv_ownership_record *out_record, lv_diag *diag)
{
    lv_err err = LV_OK;
    uint32_t ti;
    uint32_t ri;
    const lv_ownership_transfer *tr;
    own_record_slot tmp_rec;
    own_transfer_slot tmp_tr;
    lv_mono_time now;
    uint32_t *open_idx = NULL;
    own_obligation_slot *tmp_obs = NULL;
    uint32_t *resolved = NULL;
    const own_obligation_slot **obs_ptrs = NULL;
    uint32_t nopen = 0u;
    uint32_t oi;
    uint32_t k;

    if (req == NULL) {
        return own_args(diag, __LINE__);
    }
    if (req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->transfer_id == 0u ||
        (req->accept != 0u && req->accept != 1u) ||
        (req->resolution_count > 0u && req->resolutions == NULL) ||
        req->resolution_count > 1000000u) {
        return own_args(diag, __LINE__);
    }
    err = own_validate_op(&req->op, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_actor(st, req->actor, req->actor_id_hash, diag,
                             __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_evidence_shape(&req->evidence, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    ti = own_find_transfer(st, req->transfer_id);
    if (ti == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    tr = &st->transfers[ti].tr;
    if (tr->state != (uint32_t)LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER) {
        return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE, __LINE__);
    }
    if (!own_owner_matches_actor(&tr->to, req->actor, req->actor_id_hash)) {
        return own_not_owner(diag, __LINE__);
    }
    if (req->expected_ownership_generation !=
        tr->expected_ownership_generation) {
        return own_stale(diag, __LINE__);
    }
    ri = own_find_record(st, tr->object_id, tr->object_generation,
                         tr->dimension);
    if (ri == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    if (st->records[ri].rec.pending_transfer_id != tr->transfer_id ||
        (st->records[ri].rec.state !=
             (uint32_t)LV_OWNERSHIP_STATE_TRANSFER_PENDING &&
         st->records[ri].rec.state != (uint32_t)LV_OWNERSHIP_STATE_ENDING) ||
        st->records[ri].rec.ownership_generation !=
            tr->expected_ownership_generation) {
        return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE, __LINE__);
    }
    err = own_now(st, &now, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    if (req->accept == 0u) {
        tmp_rec = st->records[ri];
        tmp_tr = st->transfers[ti];
        tmp_rec.rec.pending_transfer_id = 0u;
        tmp_rec.rec.state = (uint32_t)LV_OWNERSHIP_STATE_HELD;
        tmp_rec.rec.record_generation++;
        tmp_rec.rec.updated_op = req->op;
        tmp_rec.rec.updated_at = now;
        err = own_ev_import(&tmp_rec.rec.evidence, tmp_rec.ev, &req->evidence,
                            diag, __LINE__);
        if (err != LV_OK) {
            return err;
        }
        tmp_tr.tr.state = (uint32_t)LV_OWNERSHIP_TRANSFER_CANCELED;
        tmp_tr.tr.confirm_op = req->op;
        tmp_tr.tr.decided_at = now;
        err = own_ev_import(&tmp_tr.tr.evidence, tmp_tr.ev, &req->evidence,
                            diag, __LINE__);
        if (err != LV_OK) {
            return err;
        }
        err = own_persist_event(st, OWN_JEV_TRANSFER_DECLINE, diag, __LINE__,
                                &tmp_rec, &tmp_tr, NULL, 0u, &req->op,
                                &req->actor);
        if (err != LV_OK) {
            return err;
        }
        st->records[ri] = tmp_rec;
        st->transfers[ti] = tmp_tr;
        own_recompute_counts(st);
        if (out != NULL) {
            own_fill_transfer(&st->transfers[ti], out);
        }
        if (out_record != NULL) {
            own_fill_record(&st->records[ri], out_record);
        }
        own_clear_diag(diag, "lvmps_ownership_transfer_confirm");
        return LV_OK;
    }

    for (oi = 0u; oi < st->max_obligations; ++oi) {
        const lv_ownership_obligation *o = &st->obligations[oi].ob;
        if (o->obligation_id != 0u && o->object_id == tr->object_id &&
            o->object_generation == tr->object_generation &&
            o->dimension == tr->dimension &&
            o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN) {
            nopen++;
        }
    }
    if (nopen > 0u) {
        uint32_t w = 0u;
        open_idx = (uint32_t *)calloc(nopen, sizeof(*open_idx));
        tmp_obs = (own_obligation_slot *)calloc(nopen, sizeof(*tmp_obs));
        resolved = (uint32_t *)calloc(nopen, sizeof(*resolved));
        obs_ptrs = (const own_obligation_slot **)calloc(nopen,
                                                        sizeof(*obs_ptrs));
        if (open_idx == NULL || tmp_obs == NULL || resolved == NULL ||
            obs_ptrs == NULL) {
            err = own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_OWNERSHIP_DETAIL_CAPACITY, __LINE__);
            goto cleanup;
        }
        for (oi = 0u; oi < st->max_obligations && w < nopen; ++oi) {
            const lv_ownership_obligation *o = &st->obligations[oi].ob;
            if (o->obligation_id != 0u && o->object_id == tr->object_id &&
                o->object_generation == tr->object_generation &&
                o->dimension == tr->dimension &&
                o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN) {
                open_idx[w] = oi;
                w++;
            }
        }
    }

    for (k = 0u; k < req->resolution_count; ++k) {
        const lv_ownership_resolution *res = &req->resolutions[k];
        uint32_t p;
        uint32_t found_pos = UINT32_MAX;
        const lv_ownership_obligation *o;

        if (res->struct_size != (uint32_t)sizeof(*res) ||
            res->flags != 0u || res->reserved != 0u ||
            res->reserved2 != 0u || res->obligation_id == 0u ||
            (res->resolution != (uint32_t)LV_OWNERSHIP_RESOLUTION_SETTLE &&
             res->resolution !=
                 (uint32_t)LV_OWNERSHIP_RESOLUTION_HANDOVER)) {
            err = own_args(diag, __LINE__);
            goto cleanup;
        }
        oi = own_find_obligation(st, res->obligation_id);
        if (oi == UINT32_MAX) {
            err = own_unknown(diag, __LINE__);
            goto cleanup;
        }
        o = &st->obligations[oi].ob;
        if (o->object_id != tr->object_id ||
            o->object_generation != tr->object_generation ||
            o->dimension != tr->dimension) {
            err = own_unknown(diag, __LINE__);
            goto cleanup;
        }
        if (o->state != (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN) {
            err = own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS, __LINE__);
            goto cleanup;
        }
        if (res->expected_obligation_generation != 0u &&
            res->expected_obligation_generation != o->obligation_generation) {
            err = own_stale(diag, __LINE__);
            goto cleanup;
        }
        for (p = 0u; p < nopen; ++p) {
            if (open_idx[p] == oi) {
                found_pos = p;
                break;
            }
        }
        if (found_pos == UINT32_MAX) {
            err = own_unknown(diag, __LINE__);
            goto cleanup;
        }
        if (resolved[found_pos] != 0u) {
            err = own_args(diag, __LINE__);
            goto cleanup;
        }
        tmp_obs[found_pos] = st->obligations[oi];
        if (res->resolution == (uint32_t)LV_OWNERSHIP_RESOLUTION_SETTLE) {
            if (!own_evidence_nonempty(&res->evidence)) {
                if (o->kind ==
                    (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT) {
                    err = own_fail_diag(diag, LV_E_NOT_READY,
                                        LV_REASON_NOT_READY,
                                        LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT,
                                        __LINE__);
                } else {
                    err = own_args(diag, __LINE__);
                }
                goto cleanup;
            }
            err = own_ev_import(&tmp_obs[found_pos].ob.evidence,
                                tmp_obs[found_pos].ev, &res->evidence, diag,
                                __LINE__);
            if (err != LV_OK) {
                goto cleanup;
            }
            tmp_obs[found_pos].ob.state =
                (uint32_t)LV_OWNERSHIP_OBLIGATION_SETTLED;
            tmp_obs[found_pos].ob.obligation_generation++;
            tmp_obs[found_pos].ob.op = req->op;
            tmp_obs[found_pos].ob.updated_at = now;
        } else {
            err = own_validate_owner(st, &res->new_responsible, diag,
                                     __LINE__);
            if (err != LV_OK) {
                goto cleanup;
            }
            if (!own_owner_equal(&res->new_responsible, &tr->to)) {
                if (o->kind ==
                    (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT) {
                    err = own_fail_diag(
                        diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                        LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT, __LINE__);
                } else {
                    err = own_args(diag, __LINE__);
                }
                goto cleanup;
            }
            if (!own_evidence_nonempty(&res->evidence)) {
                if (o->kind ==
                    (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT) {
                    err = own_fail_diag(diag, LV_E_NOT_READY,
                                        LV_REASON_NOT_READY,
                                        LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT,
                                        __LINE__);
                } else {
                    err = own_args(diag, __LINE__);
                }
                goto cleanup;
            }
            err = own_ev_import(&tmp_obs[found_pos].ob.evidence,
                                tmp_obs[found_pos].ev, &res->evidence, diag,
                                __LINE__);
            if (err != LV_OK) {
                goto cleanup;
            }
            tmp_obs[found_pos].ob.state =
                (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER;
            tmp_obs[found_pos].ob.responsible = tr->to;
            tmp_obs[found_pos].ob.obligation_generation++;
            tmp_obs[found_pos].ob.op = req->op;
            tmp_obs[found_pos].ob.updated_at = now;
        }
        resolved[found_pos] = 1u;
    }
    for (k = 0u; k < nopen; ++k) {
        if (resolved[k] == 0u) {
            err = own_fail_diag(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                                LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS, __LINE__);
            goto cleanup;
        }
    }

    tmp_rec = st->records[ri];
    tmp_tr = st->transfers[ti];
    {
        uint64_t n_settled = 0u;
        uint64_t n_handed = 0u;
        uint64_t n_unknown_handed = 0u;
        for (k = 0u; k < nopen; ++k) {
            const lv_ownership_obligation *o = &tmp_obs[k].ob;
            if (o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_SETTLED) {
                n_settled++;
            } else if (o->state ==
                       (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER) {
                n_handed++;
                if (o->kind ==
                    (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT) {
                    n_unknown_handed++;
                }
            }
        }
        tmp_tr.tr.obligations_settled = n_settled;
        tmp_tr.tr.obligations_handed_over = n_handed;
        tmp_tr.tr.unknown_effects_handed_over = n_unknown_handed;
    }
    tmp_tr.tr.state = (uint32_t)LV_OWNERSHIP_TRANSFER_CONFIRMED;
    tmp_tr.tr.confirmations = 3u;
    tmp_tr.tr.new_ownership_generation =
        tmp_rec.rec.ownership_generation + 1u;
    tmp_tr.tr.confirm_op = req->op;
    tmp_tr.tr.decided_at = now;
    err = own_ev_import(&tmp_tr.tr.evidence, tmp_tr.ev, &req->evidence, diag,
                        __LINE__);
    if (err != LV_OK) {
        goto cleanup;
    }
    tmp_rec.rec.owner = tmp_tr.tr.to;
    tmp_rec.rec.ownership_generation = tmp_tr.tr.new_ownership_generation;
    tmp_rec.rec.state = (uint32_t)LV_OWNERSHIP_STATE_HELD;
    tmp_rec.rec.pending_transfer_id = 0u;
    tmp_rec.rec.record_generation++;
    tmp_rec.rec.updated_op = req->op;
    tmp_rec.rec.updated_at = now;
    err = own_ev_import(&tmp_rec.rec.evidence, tmp_rec.ev, &req->evidence, diag,
                        __LINE__);
    if (err != LV_OK) {
        goto cleanup;
    }
    own_recalc_record(st, &tmp_rec, open_idx, tmp_obs, nopen);
    for (k = 0u; k < nopen; ++k) {
        obs_ptrs[k] = &tmp_obs[k];
    }
    err = own_persist_event(st, OWN_JEV_TRANSFER_CONFIRM, diag, __LINE__,
                            &tmp_rec, &tmp_tr, obs_ptrs, nopen, &req->op,
                            &req->actor);
    if (err != LV_OK) {
        goto cleanup;
    }
    st->records[ri] = tmp_rec;
    st->transfers[ti] = tmp_tr;
    for (k = 0u; k < nopen; ++k) {
        st->obligations[open_idx[k]] = tmp_obs[k];
    }
    own_recompute_counts(st);
    if (out != NULL) {
        own_fill_transfer(&st->transfers[ti], out);
    }
    if (out_record != NULL) {
        own_fill_record(&st->records[ri], out_record);
    }
    own_clear_diag(diag, "lvmps_ownership_transfer_confirm");

cleanup:
    free(open_idx);
    free(tmp_obs);
    free(resolved);
    free(obs_ptrs);
    return err;
}

static lv_err own_do_end(lv_ownership *st,
                         const lv_ownership_end_request *req,
                         lv_ownership_record *out,
                         lv_ownership_transfer *out_transfer, lv_diag *diag)
{
    lv_err err = LV_OK;
    uint32_t ri;
    uint32_t ti = UINT32_MAX;
    uint32_t action;
    own_record_slot tmp_rec;
    own_transfer_slot tmp_tr;
    lv_mono_time now;
    uint32_t *open_idx = NULL;
    own_obligation_slot *tmp_obs = NULL;
    const own_obligation_slot **obs_ptrs = NULL;
    uint32_t nopen = 0u;
    uint32_t oi;
    uint32_t k;

    if (req == NULL) {
        return own_args(diag, __LINE__);
    }
    if (req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->object_id == 0u ||
        req->object_generation == 0u || !own_dim_valid(req->dimension) ||
        (req->resolution_count > 0u && req->resolutions == NULL)) {
        return own_args(diag, __LINE__);
    }
    action = req->action;
    if (action != (uint32_t)LV_OWNERSHIP_END_RELEASE &&
        action != (uint32_t)LV_OWNERSHIP_END_TRANSFER &&
        action != (uint32_t)LV_OWNERSHIP_END_POOL) {
        return own_args(diag, __LINE__);
    }
    err = own_validate_op(&req->op, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_actor(st, req->actor, req->actor_id_hash, diag,
                             __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_evidence_shape(&req->evidence, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    ri = own_find_record(st, req->object_id, req->object_generation,
                         req->dimension);
    if (ri == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    if (!own_owner_matches_actor(&st->records[ri].rec.owner, req->actor,
                                 req->actor_id_hash)) {
        return own_not_owner(diag, __LINE__);
    }
    if (req->expected_ownership_generation !=
        st->records[ri].rec.ownership_generation) {
        return own_stale(diag, __LINE__);
    }
    if (st->records[ri].rec.state != (uint32_t)LV_OWNERSHIP_STATE_HELD) {
        return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE, __LINE__);
    }
    if (out_transfer != NULL) {
        memset(out_transfer, 0, sizeof(*out_transfer));
    }
    err = own_now(st, &now, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }

    if (action == (uint32_t)LV_OWNERSHIP_END_RELEASE) {
        if (st->records[ri].rec.obligations_open > 0u) {
            return own_fail_diag(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                                 LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS, __LINE__);
        }
        tmp_rec = st->records[ri];
        tmp_rec.rec.state = (uint32_t)LV_OWNERSHIP_STATE_ENDED;
        tmp_rec.rec.ownership_generation++;
        tmp_rec.rec.record_generation++;
        tmp_rec.rec.pending_transfer_id = 0u;
        tmp_rec.rec.flags |= (uint32_t)LV_OWNERSHIP_FLAG_ENDED;
        tmp_rec.rec.updated_op = req->op;
        tmp_rec.rec.updated_at = now;
        err = own_ev_import(&tmp_rec.rec.evidence, tmp_rec.ev, &req->evidence,
                            diag, __LINE__);
        if (err != LV_OK) {
            return err;
        }
        tmp_rec.rec.flags =
            own_flags_with_counts(tmp_rec.rec.flags, &tmp_rec.rec);
        err = own_persist_event(st, OWN_JEV_END_RELEASE, diag, __LINE__,
                                &tmp_rec, NULL, NULL, 0u, &req->op,
                                &req->actor);
        if (err != LV_OK) {
            return err;
        }
        st->records[ri] = tmp_rec;
        own_recompute_counts(st);
        st->stats.end_actions++;
        if (out != NULL) {
            own_fill_record(&st->records[ri], out);
        }
        own_clear_diag(diag, "lvmps_ownership_end");
        return LV_OK;
    }

    if (action == (uint32_t)LV_OWNERSHIP_END_TRANSFER) {
        err = own_validate_owner(st, &req->target, diag, __LINE__);
        if (err != LV_OK) {
            return err;
        }
        if ((st->records[ri].rec.flags &
             (uint32_t)LV_OWNERSHIP_FLAG_NON_TRANSFERABLE) != 0u) {
            return own_fail_diag(diag, LV_E_OUT_OF_SCOPE,
                                 LV_REASON_OUT_OF_SCOPE,
                                 LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE,
                                 __LINE__);
        }
        if (own_owner_equal(&req->target, &st->records[ri].rec.owner)) {
            return own_args(diag, __LINE__);
        }
        ti = own_free_transfer(st);
        if (ti == UINT32_MAX) {
            return own_capacity(diag, __LINE__);
        }
        tmp_rec = st->records[ri];
        memset(&tmp_tr, 0, sizeof(tmp_tr));
        tmp_tr.tr.struct_size = (uint32_t)sizeof(tmp_tr.tr);
        tmp_tr.tr.transfer_id = st->next_transfer_id;
        tmp_tr.tr.object_id = tmp_rec.rec.object_id;
        tmp_tr.tr.object_generation = tmp_rec.rec.object_generation;
        tmp_tr.tr.dimension = tmp_rec.rec.dimension;
        tmp_tr.tr.state = (uint32_t)LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER;
        tmp_tr.tr.from = tmp_rec.rec.owner;
        tmp_tr.tr.to = req->target;
        tmp_tr.tr.expected_ownership_generation =
            tmp_rec.rec.ownership_generation;
        tmp_tr.tr.open_obligations_at_begin =
            own_open_obligations(st, &tmp_rec.rec);
        tmp_tr.tr.confirmations = 1u;
        tmp_tr.tr.required_confirmations = 2u;
        tmp_tr.tr.begin_op = req->op;
        tmp_tr.tr.created_at = now;
        err = own_ev_import(&tmp_tr.tr.evidence, tmp_tr.ev, &req->evidence,
                            diag, __LINE__);
        if (err != LV_OK) {
            return err;
        }
        tmp_rec.rec.pending_transfer_id = tmp_tr.tr.transfer_id;
        tmp_rec.rec.state = (uint32_t)LV_OWNERSHIP_STATE_ENDING;
        tmp_rec.rec.record_generation++;
        tmp_rec.rec.updated_op = req->op;
        tmp_rec.rec.updated_at = now;
        err = own_ev_import(&tmp_rec.rec.evidence, tmp_rec.ev, &req->evidence,
                            diag, __LINE__);
        if (err != LV_OK) {
            return err;
        }
        err = own_persist_event(st, OWN_JEV_END_TRANSFER, diag, __LINE__,
                                &tmp_rec, &tmp_tr, NULL, 0u, &req->op,
                                &req->actor);
        if (err != LV_OK) {
            return err;
        }
        st->records[ri] = tmp_rec;
        st->transfers[ti] = tmp_tr;
        st->next_transfer_id++;
        own_recompute_counts(st);
        st->stats.end_actions++;
        if (out != NULL) {
            own_fill_record(&st->records[ri], out);
        }
        if (out_transfer != NULL) {
            own_fill_transfer(&st->transfers[ti], out_transfer);
        }
        own_clear_diag(diag, "lvmps_ownership_end");
        return LV_OK;
    }

    /* END POOL: active pool owner takes over immediately; open obligations
     * are handed to the pool and remain responsible/unknown. */
    err = own_validate_owner(st, &req->target, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    if (req->target.kind != (uint32_t)LV_OWNERSHIP_OWNER_POOL) {
        return own_not_owner(diag, __LINE__);
    }
    if ((st->records[ri].rec.flags &
         (uint32_t)LV_OWNERSHIP_FLAG_NON_TRANSFERABLE) != 0u) {
        return own_fail_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE,
                             __LINE__);
    }
    if (!own_pool_active(st, &req->target)) {
        return own_not_owner(diag, __LINE__);
    }
    for (oi = 0u; oi < st->max_obligations; ++oi) {
        const lv_ownership_obligation *o = &st->obligations[oi].ob;
        if (o->obligation_id != 0u && o->object_id == req->object_id &&
            o->object_generation == req->object_generation &&
            o->dimension == req->dimension &&
            o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN) {
            nopen++;
        }
    }
    if (nopen > 0u) {
        uint32_t w = 0u;
        open_idx = (uint32_t *)calloc(nopen, sizeof(*open_idx));
        tmp_obs = (own_obligation_slot *)calloc(nopen, sizeof(*tmp_obs));
        obs_ptrs = (const own_obligation_slot **)calloc(nopen,
                                                        sizeof(*obs_ptrs));
        if (open_idx == NULL || tmp_obs == NULL || obs_ptrs == NULL) {
            err = own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_OWNERSHIP_DETAIL_CAPACITY, __LINE__);
            goto pool_cleanup;
        }
        for (oi = 0u; oi < st->max_obligations && w < nopen; ++oi) {
            const lv_ownership_obligation *o = &st->obligations[oi].ob;
            if (o->obligation_id != 0u && o->object_id == req->object_id &&
                o->object_generation == req->object_generation &&
                o->dimension == req->dimension &&
                o->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN) {
                open_idx[w] = oi;
                tmp_obs[w] = st->obligations[oi];
                err = own_ev_import(&tmp_obs[w].ob.evidence, tmp_obs[w].ev,
                                    &req->evidence, diag, __LINE__);
                if (err != LV_OK) {
                    goto pool_cleanup;
                }
                tmp_obs[w].ob.state =
                    (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER;
                tmp_obs[w].ob.responsible = req->target;
                tmp_obs[w].ob.obligation_generation++;
                tmp_obs[w].ob.op = req->op;
                tmp_obs[w].ob.updated_at = now;
                obs_ptrs[w] = &tmp_obs[w];
                w++;
            }
        }
    }
    tmp_rec = st->records[ri];
    tmp_rec.rec.owner = req->target;
    tmp_rec.rec.ownership_generation++;
    tmp_rec.rec.record_generation++;
    tmp_rec.rec.pending_transfer_id = 0u;
    tmp_rec.rec.state = (uint32_t)LV_OWNERSHIP_STATE_HELD;
    tmp_rec.rec.updated_op = req->op;
    tmp_rec.rec.updated_at = now;
    err = own_ev_import(&tmp_rec.rec.evidence, tmp_rec.ev, &req->evidence,
                        diag, __LINE__);
    if (err != LV_OK) {
        goto pool_cleanup;
    }
    own_recalc_record(st, &tmp_rec, open_idx, tmp_obs, nopen);
    err = own_persist_event(st, OWN_JEV_END_POOL, diag, __LINE__, &tmp_rec,
                            NULL, obs_ptrs, nopen, &req->op, &req->actor);
    if (err != LV_OK) {
        goto pool_cleanup;
    }
    st->records[ri] = tmp_rec;
    for (k = 0u; k < nopen; ++k) {
        st->obligations[open_idx[k]] = tmp_obs[k];
    }
    own_recompute_counts(st);
    st->stats.end_actions++;
    if (out != NULL) {
        own_fill_record(&st->records[ri], out);
    }
    own_clear_diag(diag, "lvmps_ownership_end");

pool_cleanup:
    free(open_idx);
    free(tmp_obs);
    free(obs_ptrs);
    return err;
}

/* ----------------------------------------------------------- obligations */

static lv_err own_do_obligation_add(
    lv_ownership *st, const lv_ownership_obligation_add_request *req,
    lv_ownership_obligation *out, lv_diag *diag)
{
    lv_err err;
    uint32_t ri;
    uint32_t oi;
    own_record_slot tmp_rec;
    own_obligation_slot tmp_ob;
    lv_mono_time now;

    if (req == NULL) {
        return own_args(diag, __LINE__);
    }
    if (req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->object_id == 0u ||
        req->object_generation == 0u || !own_dim_valid(req->dimension) ||
        !own_ob_kind_valid(req->kind)) {
        return own_args(diag, __LINE__);
    }
    err = own_validate_op(&req->op, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_actor(st, req->actor, req->actor_id_hash, diag,
                             __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_evidence_shape(&req->evidence, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    ri = own_find_record(st, req->object_id, req->object_generation,
                         req->dimension);
    if (ri == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    if (!own_owner_matches_actor(&st->records[ri].rec.owner, req->actor,
                                 req->actor_id_hash) &&
        !own_integration_actor(req->actor_id_hash)) {
        return own_not_owner(diag, __LINE__);
    }
    if (st->records[ri].rec.state == (uint32_t)LV_OWNERSHIP_STATE_ISOLATED) {
        return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE, __LINE__);
    }
    oi = own_free_obligation(st);
    if (oi == UINT32_MAX) {
        return own_capacity(diag, __LINE__);
    }
    err = own_now(st, &now, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    memset(&tmp_ob, 0, sizeof(tmp_ob));
    tmp_ob.ob.struct_size = (uint32_t)sizeof(tmp_ob.ob);
    tmp_ob.ob.obligation_id = st->next_obligation_id;
    tmp_ob.ob.object_id = req->object_id;
    tmp_ob.ob.object_generation = req->object_generation;
    tmp_ob.ob.dimension = req->dimension;
    tmp_ob.ob.kind = req->kind;
    tmp_ob.ob.state = (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN;
    tmp_ob.ob.responsible = st->records[ri].rec.owner;
    tmp_ob.ob.obligation_generation = 1u;
    tmp_ob.ob.ref = req->ref;
    tmp_ob.ob.op = req->op;
    err = own_ev_import(&tmp_ob.ob.evidence, tmp_ob.ev, &req->evidence, diag,
                        __LINE__);
    if (err != LV_OK) {
        return err;
    }
    tmp_ob.ob.created_at = now;
    tmp_ob.ob.updated_at = now;

    tmp_rec = st->records[ri];
    tmp_rec.rec.obligations_open++;
    if (req->kind == (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT) {
        tmp_rec.rec.unknown_effects++;
    }
    tmp_rec.rec.flags = own_flags_with_counts(tmp_rec.rec.flags, &tmp_rec.rec);
    tmp_rec.rec.record_generation++;
    tmp_rec.rec.updated_op = req->op;
    tmp_rec.rec.updated_at = now;
    err = own_ev_import(&tmp_rec.rec.evidence, tmp_rec.ev, &req->evidence,
                        diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    {
        const own_obligation_slot *ptr = &tmp_ob;
        err = own_persist_event(st, OWN_JEV_OBLIGATION_ADD, diag, __LINE__,
                                &tmp_rec, NULL, &ptr, 1u, &req->op,
                                &req->actor);
    }
    if (err != LV_OK) {
        return err;
    }
    st->records[ri] = tmp_rec;
    st->obligations[oi] = tmp_ob;
    st->next_obligation_id++;
    own_recompute_counts(st);
    if (out != NULL) {
        own_fill_obligation(&st->obligations[oi], out);
    }
    own_clear_diag(diag, "lvmps_ownership_obligation_add");
    return LV_OK;
}

static lv_err own_do_obligation_resolve(
    lv_ownership *st, const lv_ownership_obligation_resolve_request *req,
    lv_ownership_obligation *out, lv_diag *diag)
{
    lv_err err;
    uint32_t oi;
    uint32_t ri;
    const lv_ownership_resolution *res;
    const lv_ownership_obligation *old;
    own_obligation_slot tmp_ob;
    own_record_slot tmp_rec;
    lv_mono_time now;
    uint64_t open;
    uint64_t handed;
    uint64_t settled;
    uint64_t unknown;
    uint32_t old_state;

    if (req == NULL) {
        return own_args(diag, __LINE__);
    }
    if (req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->obligation_id == 0u) {
        return own_args(diag, __LINE__);
    }
    res = &req->resolution;
    if (res->struct_size != (uint32_t)sizeof(*res) || res->flags != 0u ||
        res->reserved != 0u || res->reserved2 != 0u ||
        (res->resolution != (uint32_t)LV_OWNERSHIP_RESOLUTION_SETTLE &&
         res->resolution != (uint32_t)LV_OWNERSHIP_RESOLUTION_HANDOVER)) {
        return own_args(diag, __LINE__);
    }
    err = own_validate_op(&req->op, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_actor(st, req->actor, req->actor_id_hash, diag,
                             __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_evidence_shape(&res->evidence, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    oi = own_find_obligation(st, req->obligation_id);
    if (oi == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    old = &st->obligations[oi].ob;
    if (res->obligation_id != 0u &&
        res->obligation_id != old->obligation_id) {
        return own_args(diag, __LINE__);
    }
    ri = own_find_record(st, old->object_id, old->object_generation,
                         old->dimension);
    if (ri == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    if (!own_owner_matches_actor(&old->responsible, req->actor,
                                 req->actor_id_hash) &&
        !own_owner_matches_actor(&st->records[ri].rec.owner, req->actor,
                                 req->actor_id_hash) &&
        !own_integration_actor(req->actor_id_hash)) {
        return own_not_owner(diag, __LINE__);
    }
    if (old->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_SETTLED) {
        return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS, __LINE__);
    }
    if (old->state == (uint32_t)LV_OWNERSHIP_OBLIGATION_ISOLATED) {
        return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS, __LINE__);
    }
    if (res->expected_obligation_generation != 0u &&
        res->expected_obligation_generation != old->obligation_generation) {
        return own_stale(diag, __LINE__);
    }
    err = own_now(st, &now, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    old_state = old->state;
    tmp_ob = st->obligations[oi];
    tmp_rec = st->records[ri];
    open = tmp_rec.rec.obligations_open;
    handed = tmp_rec.rec.obligations_handed_over;
    settled = tmp_rec.rec.obligations_settled;
    unknown = tmp_rec.rec.unknown_effects;

    if (res->resolution == (uint32_t)LV_OWNERSHIP_RESOLUTION_SETTLE) {
        if (!own_evidence_nonempty(&res->evidence)) {
            if (old->kind ==
                (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT) {
                return own_fail_diag(diag, LV_E_NOT_READY,
                                     LV_REASON_NOT_READY,
                                     LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT,
                                     __LINE__);
            }
            return own_args(diag, __LINE__);
        }
        err = own_ev_import(&tmp_ob.ob.evidence, tmp_ob.ev, &res->evidence,
                            diag, __LINE__);
        if (err != LV_OK) {
            return err;
        }
        tmp_ob.ob.state = (uint32_t)LV_OWNERSHIP_OBLIGATION_SETTLED;
        tmp_ob.ob.obligation_generation++;
        tmp_ob.ob.op = req->op;
        tmp_ob.ob.updated_at = now;
        if (old_state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN) {
            open--;
            settled++;
            if (old->kind ==
                (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT) {
                unknown--;
            }
        } else {
            handed--;
            settled++;
            if (old->kind ==
                (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT) {
                unknown--;
            }
        }
    } else {
        err = own_validate_owner(st, &res->new_responsible, diag, __LINE__);
        if (err != LV_OK) {
            return err;
        }
        if (old_state == (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER &&
            res->expected_obligation_generation == 0u) {
            return own_stale(diag, __LINE__);
        }
        /* HANDOVER requires a NEW responsible owner for every open state: a
         * self-handover (same kind/hash/cell) moves no responsibility and
         * must never clear obligations_open or bypass END RELEASE draining. */
        if (own_owner_equal(&res->new_responsible, &old->responsible)) {
            return own_args(diag, __LINE__);
        }
        if (!own_evidence_nonempty(&res->evidence)) {
            if (old->kind ==
                (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT) {
                return own_fail_diag(diag, LV_E_NOT_READY,
                                     LV_REASON_NOT_READY,
                                     LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT,
                                     __LINE__);
            }
            return own_args(diag, __LINE__);
        }
        err = own_ev_import(&tmp_ob.ob.evidence, tmp_ob.ev, &res->evidence,
                            diag, __LINE__);
        if (err != LV_OK) {
            return err;
        }
        tmp_ob.ob.state = (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER;
        tmp_ob.ob.responsible = res->new_responsible;
        tmp_ob.ob.obligation_generation++;
        tmp_ob.ob.op = req->op;
        tmp_ob.ob.updated_at = now;
        if (old_state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN) {
            open--;
            handed++;
        }
    }
    tmp_rec.rec.obligations_open = open;
    tmp_rec.rec.obligations_handed_over = handed;
    tmp_rec.rec.obligations_settled = settled;
    tmp_rec.rec.unknown_effects = unknown;
    tmp_rec.rec.flags = own_flags_with_counts(tmp_rec.rec.flags, &tmp_rec.rec);
    tmp_rec.rec.record_generation++;
    tmp_rec.rec.updated_op = req->op;
    tmp_rec.rec.updated_at = now;
    err = own_ev_import(&tmp_rec.rec.evidence, tmp_rec.ev, &res->evidence, diag,
                        __LINE__);
    if (err != LV_OK) {
        return err;
    }
    {
        const own_obligation_slot *ptr = &tmp_ob;
        err = own_persist_event(st, OWN_JEV_OBLIGATION_RESOLVE, diag, __LINE__,
                                &tmp_rec, NULL, &ptr, 1u, &req->op,
                                &req->actor);
    }
    if (err != LV_OK) {
        return err;
    }
    st->records[ri] = tmp_rec;
    st->obligations[oi] = tmp_ob;
    own_recompute_counts(st);
    if (out != NULL) {
        own_fill_obligation(&st->obligations[oi], out);
    }
    own_clear_diag(diag, "lvmps_ownership_obligation_resolve");
    return LV_OK;
}

/* ----------------------------------------------------- check/query surface */

static lv_err own_do_check_write(lv_ownership *st,
                                 const lv_ownership_write_check *chk,
                                 lv_ownership_record *out, lv_diag *diag)
{
    lv_err err;
    uint32_t ri;
    if (chk == NULL) {
        return own_args(diag, __LINE__);
    }
    if (chk->struct_size != (uint32_t)sizeof(*chk) || chk->flags != 0u ||
        chk->reserved != 0u || chk->object_id == 0u ||
        chk->object_generation == 0u || !own_dim_valid(chk->dimension) ||
        chk->ownership_generation == 0u) {
        return own_args(diag, __LINE__);
    }
    err = own_validate_op(&chk->op, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    err = own_validate_actor(st, chk->actor, chk->actor_id_hash, diag,
                             __LINE__);
    if (err != LV_OK) {
        return err;
    }
    ri = own_find_record(st, chk->object_id, chk->object_generation,
                         chk->dimension);
    if (ri == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    if (!own_owner_matches_actor(&st->records[ri].rec.owner, chk->actor,
                                 chk->actor_id_hash)) {
        return own_not_owner(diag, __LINE__);
    }
    if (chk->ownership_generation !=
        st->records[ri].rec.ownership_generation) {
        return own_stale(diag, __LINE__);
    }
    if (st->records[ri].rec.state != (uint32_t)LV_OWNERSHIP_STATE_HELD &&
        st->records[ri].rec.state !=
            (uint32_t)LV_OWNERSHIP_STATE_TRANSFER_PENDING) {
        return own_not_owner(diag, __LINE__);
    }
    if (out != NULL) {
        own_fill_record(&st->records[ri], out);
    }
    own_clear_diag(diag, "lvmps_ownership_check_write");
    return LV_OK;
}

static lv_err own_do_get(const lv_ownership *st, const lv_ownership_key *key,
                         lv_ownership_record *out, lv_diag *diag)
{
    uint32_t ri;
    lv_err err;
    if (out == NULL) {
        return own_args(diag, __LINE__);
    }
    err = own_validate_key_shape(key, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    ri = own_find_record(st, key->object_id, key->object_generation,
                         key->dimension);
    if (ri == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    own_fill_record(&st->records[ri], out);
    own_clear_diag(diag, "lvmps_ownership_get");
    return LV_OK;
}

static lv_err own_do_get_transfer(const lv_ownership *st, uint64_t transfer_id,
                                  lv_ownership_transfer *out, lv_diag *diag)
{
    uint32_t ti;
    if (out == NULL || transfer_id == 0u) {
        return own_args(diag, __LINE__);
    }
    ti = own_find_transfer(st, transfer_id);
    if (ti == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    own_fill_transfer(&st->transfers[ti], out);
    own_clear_diag(diag, "lvmps_ownership_get_transfer");
    return LV_OK;
}

static int own_cmp_record_ptr(const void *a, const void *b)
{
    const own_record_slot *sa = *(const own_record_slot *const *)a;
    const own_record_slot *sb = *(const own_record_slot *const *)b;
    if (sa->rec.record_id < sb->rec.record_id) {
        return -1;
    }
    if (sa->rec.record_id > sb->rec.record_id) {
        return 1;
    }
    return 0;
}

static int own_cmp_transfer_ptr(const void *a, const void *b)
{
    const own_transfer_slot *sa = *(const own_transfer_slot *const *)a;
    const own_transfer_slot *sb = *(const own_transfer_slot *const *)b;
    if (sa->tr.transfer_id < sb->tr.transfer_id) {
        return -1;
    }
    if (sa->tr.transfer_id > sb->tr.transfer_id) {
        return 1;
    }
    return 0;
}

static int own_cmp_obligation_ptr(const void *a, const void *b)
{
    const own_obligation_slot *sa = *(const own_obligation_slot *const *)a;
    const own_obligation_slot *sb = *(const own_obligation_slot *const *)b;
    if (sa->ob.obligation_id < sb->ob.obligation_id) {
        return -1;
    }
    if (sa->ob.obligation_id > sb->ob.obligation_id) {
        return 1;
    }
    return 0;
}

static lv_err own_do_list(const lv_ownership *st,
                          const lv_ownership_filter *filter,
                          lv_ownership_record *out, uint32_t cap,
                          uint32_t *out_count, lv_diag *diag)
{
    uint32_t i;
    uint32_t total = 0u;
    uint32_t w = 0u;
    uint32_t nout;
    const own_record_slot **arr = NULL;
    lv_err err;

    if (filter == NULL || out_count == NULL) {
        return own_args(diag, __LINE__);
    }
    if (filter->struct_size != (uint32_t)sizeof(*filter) ||
        filter->flags != 0u || filter->reserved != 0u ||
        (filter->dimension != 0u && !own_dim_valid(filter->dimension)) ||
        (filter->state != 0u && !own_record_state_valid(filter->state)) ||
        (cap > 0u && out == NULL)) {
        return own_args(diag, __LINE__);
    }
    if (filter->owner.owner_id_hash != 0u) {
        err = own_validate_owner_shape(&filter->owner, diag, __LINE__);
        if (err != LV_OK) {
            return err;
        }
    }
    for (i = 0u; i < st->max_records; ++i) {
        const lv_ownership_record *r = &st->records[i].rec;
        if (r->record_id == 0u) {
            continue;
        }
        if (filter->object_id != 0u && r->object_id != filter->object_id) {
            continue;
        }
        if (filter->object_generation != 0u &&
            r->object_generation != filter->object_generation) {
            continue;
        }
        if (filter->dimension != 0u && r->dimension != filter->dimension) {
            continue;
        }
        if (filter->state != 0u && r->state != filter->state) {
            continue;
        }
        if (filter->owner.owner_id_hash != 0u &&
            !own_owner_equal(&r->owner, &filter->owner)) {
            continue;
        }
        total++;
    }
    *out_count = total;
    if (total == 0u) {
        own_clear_diag(diag, "lvmps_ownership_list");
        return LV_OK;
    }
    arr = (const own_record_slot **)malloc((size_t)total * sizeof(*arr));
    if (arr == NULL) {
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_CAPACITY, __LINE__);
    }
    for (i = 0u; i < st->max_records && w < total; ++i) {
        const lv_ownership_record *r = &st->records[i].rec;
        if (r->record_id == 0u) {
            continue;
        }
        if (filter->object_id != 0u && r->object_id != filter->object_id) {
            continue;
        }
        if (filter->object_generation != 0u &&
            r->object_generation != filter->object_generation) {
            continue;
        }
        if (filter->dimension != 0u && r->dimension != filter->dimension) {
            continue;
        }
        if (filter->state != 0u && r->state != filter->state) {
            continue;
        }
        if (filter->owner.owner_id_hash != 0u &&
            !own_owner_equal(&r->owner, &filter->owner)) {
            continue;
        }
        arr[w] = &st->records[i];
        w++;
    }
    qsort(arr, total, sizeof(*arr), own_cmp_record_ptr);
    nout = total < cap ? total : cap;
    for (i = 0u; i < nout; ++i) {
        own_fill_record(arr[i], &out[i]);
    }
    free(arr);
    if (total > cap) {
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_CAPACITY, __LINE__);
    }
    own_clear_diag(diag, "lvmps_ownership_list");
    return LV_OK;
}

static lv_err own_do_list_transfers(const lv_ownership *st,
                                    const lv_ownership_transfer_filter *filter,
                                    lv_ownership_transfer *out, uint32_t cap,
                                    uint32_t *out_count, lv_diag *diag)
{
    uint32_t i;
    uint32_t total = 0u;
    uint32_t w = 0u;
    uint32_t nout;
    const own_transfer_slot **arr = NULL;

    if (filter == NULL || out_count == NULL) {
        return own_args(diag, __LINE__);
    }
    if (filter->struct_size != (uint32_t)sizeof(*filter) ||
        filter->flags != 0u || filter->reserved != 0u ||
        (filter->dimension != 0u && !own_dim_valid(filter->dimension)) ||
        (filter->state != 0u && !own_transfer_state_valid(filter->state)) ||
        (cap > 0u && out == NULL)) {
        return own_args(diag, __LINE__);
    }
    for (i = 0u; i < st->max_transfers; ++i) {
        const lv_ownership_transfer *t = &st->transfers[i].tr;
        if (t->transfer_id == 0u) {
            continue;
        }
        if (filter->object_id != 0u && t->object_id != filter->object_id) {
            continue;
        }
        if (filter->dimension != 0u && t->dimension != filter->dimension) {
            continue;
        }
        if (filter->state != 0u && t->state != filter->state) {
            continue;
        }
        total++;
    }
    *out_count = total;
    if (total == 0u) {
        own_clear_diag(diag, "lvmps_ownership_list_transfers");
        return LV_OK;
    }
    arr = (const own_transfer_slot **)malloc((size_t)total * sizeof(*arr));
    if (arr == NULL) {
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_CAPACITY, __LINE__);
    }
    for (i = 0u; i < st->max_transfers && w < total; ++i) {
        const lv_ownership_transfer *t = &st->transfers[i].tr;
        if (t->transfer_id == 0u) {
            continue;
        }
        if (filter->object_id != 0u && t->object_id != filter->object_id) {
            continue;
        }
        if (filter->dimension != 0u && t->dimension != filter->dimension) {
            continue;
        }
        if (filter->state != 0u && t->state != filter->state) {
            continue;
        }
        arr[w] = &st->transfers[i];
        w++;
    }
    qsort(arr, total, sizeof(*arr), own_cmp_transfer_ptr);
    nout = total < cap ? total : cap;
    for (i = 0u; i < nout; ++i) {
        own_fill_transfer(arr[i], &out[i]);
    }
    free(arr);
    if (total > cap) {
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_CAPACITY, __LINE__);
    }
    own_clear_diag(diag, "lvmps_ownership_list_transfers");
    return LV_OK;
}

static lv_err own_do_list_obligations(const lv_ownership *st,
                                      const lv_ownership_key *key,
                                      lv_ownership_obligation *out,
                                      uint32_t cap, uint32_t *out_count,
                                      lv_diag *diag)
{
    uint32_t i;
    uint32_t total = 0u;
    uint32_t w = 0u;
    uint32_t nout;
    const own_obligation_slot **arr = NULL;
    lv_err err;

    if (out_count == NULL || (cap > 0u && out == NULL)) {
        return own_args(diag, __LINE__);
    }
    err = own_validate_key_shape(key, diag, __LINE__);
    if (err != LV_OK) {
        return err;
    }
    if (own_find_record(st, key->object_id, key->object_generation,
                        key->dimension) == UINT32_MAX) {
        return own_unknown(diag, __LINE__);
    }
    for (i = 0u; i < st->max_obligations; ++i) {
        const lv_ownership_obligation *o = &st->obligations[i].ob;
        if (o->obligation_id != 0u && o->object_id == key->object_id &&
            o->object_generation == key->object_generation &&
            o->dimension == key->dimension) {
            total++;
        }
    }
    *out_count = total;
    if (total == 0u) {
        own_clear_diag(diag, "lvmps_ownership_list_obligations");
        return LV_OK;
    }
    arr = (const own_obligation_slot **)malloc((size_t)total * sizeof(*arr));
    if (arr == NULL) {
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_CAPACITY, __LINE__);
    }
    for (i = 0u; i < st->max_obligations && w < total; ++i) {
        const lv_ownership_obligation *o = &st->obligations[i].ob;
        if (o->obligation_id != 0u && o->object_id == key->object_id &&
            o->object_generation == key->object_generation &&
            o->dimension == key->dimension) {
            arr[w] = &st->obligations[i];
            w++;
        }
    }
    qsort(arr, total, sizeof(*arr), own_cmp_obligation_ptr);
    nout = total < cap ? total : cap;
    for (i = 0u; i < nout; ++i) {
        own_fill_obligation(arr[i], &out[i]);
    }
    free(arr);
    if (total > cap) {
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_CAPACITY, __LINE__);
    }
    own_clear_diag(diag, "lvmps_ownership_list_obligations");
    return LV_OK;
}

static lv_err own_do_stats(const lv_ownership *st, lv_ownership_stats *out,
                           lv_diag *diag)
{
    if (out == NULL || out->struct_size != (uint32_t)sizeof(*out) ||
        out->flags != 0u) {
        return own_args(diag, __LINE__);
    }
    own_recompute_counts((lv_ownership *)st);
    *out = st->stats;
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    own_clear_diag(diag, "lvmps_ownership_stats");
    return LV_OK;
}

/* ------------------------------------------------------- public wrappers */

static lv_err own_op_acquire(lv_ownership *ownership,
                             const lv_ownership_acquire_request *request,
                             lv_ownership_record *out, lv_diag *diag)
{
    lv_err err;
    if (ownership == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&ownership->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_acquire(ownership, request, out, diag);
    if (err != LV_OK) {
        own_account_fail(ownership, diag,
                         request != NULL ? &request->actor : NULL,
                         request != NULL ? &request->op : NULL,
                         request != NULL ? &request->evidence : NULL);
    }
    (void)pthread_mutex_unlock(&ownership->lock);
    return err;
}

static lv_err own_op_derive(lv_ownership *ownership,
                            const lv_ownership_derive_request *request,
                            lv_ownership_record *out, lv_diag *diag)
{
    lv_err err;
    if (ownership == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&ownership->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_derive(ownership, request, out, diag);
    if (err != LV_OK) {
        own_account_fail(ownership, diag,
                         request != NULL ? &request->actor : NULL,
                         request != NULL ? &request->op : NULL,
                         request != NULL ? &request->evidence : NULL);
    }
    (void)pthread_mutex_unlock(&ownership->lock);
    return err;
}

static lv_err own_op_transfer_begin(lv_ownership *ownership,
    const lv_ownership_transfer_request *request,
    lv_ownership_transfer *out, lv_diag *diag)
{
    lv_err err;
    if (ownership == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&ownership->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_transfer_begin(ownership, request, out, diag);
    if (err != LV_OK) {
        own_account_fail(ownership, diag,
                         request != NULL ? &request->actor : NULL,
                         request != NULL ? &request->op : NULL,
                         request != NULL ? &request->evidence : NULL);
    }
    (void)pthread_mutex_unlock(&ownership->lock);
    return err;
}

static lv_err own_op_transfer_confirm(lv_ownership *ownership,
    const lv_ownership_transfer_confirm_request *request,
    lv_ownership_transfer *out, lv_ownership_record *out_record, lv_diag *diag)
{
    lv_err err;
    if (ownership == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&ownership->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_transfer_confirm(ownership, request, out, out_record, diag);
    if (err != LV_OK) {
        own_account_fail(ownership, diag,
                         request != NULL ? &request->actor : NULL,
                         request != NULL ? &request->op : NULL,
                         request != NULL ? &request->evidence : NULL);
    }
    (void)pthread_mutex_unlock(&ownership->lock);
    return err;
}

static lv_err own_op_end(lv_ownership *ownership,
                         const lv_ownership_end_request *request,
                         lv_ownership_record *out,
                         lv_ownership_transfer *out_transfer, lv_diag *diag)
{
    lv_err err;
    if (ownership == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&ownership->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_end(ownership, request, out, out_transfer, diag);
    if (err != LV_OK) {
        own_account_fail(ownership, diag,
                         request != NULL ? &request->actor : NULL,
                         request != NULL ? &request->op : NULL,
                         request != NULL ? &request->evidence : NULL);
    }
    (void)pthread_mutex_unlock(&ownership->lock);
    return err;
}

static lv_err own_op_check_write(const lv_ownership *ownership,
                                 const lv_ownership_write_check *check,
                                 lv_ownership_record *out, lv_diag *diag)
{
    lv_err err;
    lv_ownership *st = (lv_ownership *)(uintptr_t)ownership;
    if (st == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_check_write(st, check, out, diag);
    if (err != LV_OK) {
        own_account_fail(st, diag, check != NULL ? &check->actor : NULL,
                         check != NULL ? &check->op : NULL, NULL);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return err;
}

static lv_err own_op_obligation_add(lv_ownership *ownership,
    const lv_ownership_obligation_add_request *request,
    lv_ownership_obligation *out, lv_diag *diag)
{
    lv_err err;
    if (ownership == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&ownership->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_obligation_add(ownership, request, out, diag);
    if (err != LV_OK) {
        own_account_fail(ownership, diag,
                         request != NULL ? &request->actor : NULL,
                         request != NULL ? &request->op : NULL,
                         request != NULL ? &request->evidence : NULL);
    }
    (void)pthread_mutex_unlock(&ownership->lock);
    return err;
}

static lv_err own_op_obligation_resolve(lv_ownership *ownership,
    const lv_ownership_obligation_resolve_request *request,
    lv_ownership_obligation *out, lv_diag *diag)
{
    lv_err err;
    if (ownership == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&ownership->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_obligation_resolve(ownership, request, out, diag);
    if (err != LV_OK) {
        own_account_fail(ownership, diag,
                         request != NULL ? &request->actor : NULL,
                         request != NULL ? &request->op : NULL,
                         request != NULL ? &request->resolution.evidence : NULL);
    }
    (void)pthread_mutex_unlock(&ownership->lock);
    return err;
}

static lv_err own_op_get(const lv_ownership *ownership,
                         const lv_ownership_key *key,
                         lv_ownership_record *out, lv_diag *diag)
{
    lv_err err;
    lv_ownership *st = (lv_ownership *)(uintptr_t)ownership;
    if (st == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_get(st, key, out, diag);
    if (err != LV_OK) {
        own_account_fail(st, diag, NULL, NULL, NULL);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return err;
}

static lv_err own_op_list(const lv_ownership *ownership,
                          const lv_ownership_filter *filter,
                          lv_ownership_record *out, uint32_t cap,
                          uint32_t *out_count, lv_diag *diag)
{
    lv_err err;
    lv_ownership *st = (lv_ownership *)(uintptr_t)ownership;
    if (st == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_list(st, filter, out, cap, out_count, diag);
    if (err != LV_OK) {
        own_account_fail(st, diag, NULL, NULL, NULL);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return err;
}

static lv_err own_op_get_transfer(const lv_ownership *ownership,
                                  uint64_t transfer_id,
                                  lv_ownership_transfer *out, lv_diag *diag)
{
    lv_err err;
    lv_ownership *st = (lv_ownership *)(uintptr_t)ownership;
    if (st == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_get_transfer(st, transfer_id, out, diag);
    if (err != LV_OK) {
        own_account_fail(st, diag, NULL, NULL, NULL);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return err;
}

static lv_err own_op_list_transfers(const lv_ownership *ownership,
                                    const lv_ownership_transfer_filter *filter,
                                    lv_ownership_transfer *out, uint32_t cap,
                                    uint32_t *out_count, lv_diag *diag)
{
    lv_err err;
    lv_ownership *st = (lv_ownership *)(uintptr_t)ownership;
    if (st == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_list_transfers(st, filter, out, cap, out_count, diag);
    if (err != LV_OK) {
        own_account_fail(st, diag, NULL, NULL, NULL);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return err;
}

static lv_err own_op_list_obligations(const lv_ownership *ownership,
                                      const lv_ownership_key *key,
                                      lv_ownership_obligation *out,
                                      uint32_t cap, uint32_t *out_count,
                                      lv_diag *diag)
{
    lv_err err;
    lv_ownership *st = (lv_ownership *)(uintptr_t)ownership;
    if (st == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_list_obligations(st, key, out, cap, out_count, diag);
    if (err != LV_OK) {
        own_account_fail(st, diag, NULL, NULL, NULL);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return err;
}

static lv_err own_op_stats(const lv_ownership *ownership,
                           lv_ownership_stats *out, lv_diag *diag)
{
    lv_err err;
    lv_ownership *st = (lv_ownership *)(uintptr_t)ownership;
    if (st == NULL) {
        return own_args(diag, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return own_args(diag, __LINE__);
    }
    err = own_do_stats(st, out, diag);
    if (err != LV_OK) {
        own_account_fail(st, diag, NULL, NULL, NULL);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return err;
}

/* --------------------------------------------------------- open / close */

static lv_err own_op_open(void *ctx, const lv_ownership_config *cfg,
                          lv_ownership **out, lv_diag *diag)
{
    (void)ctx;
    lv_ownership *st;
    lv_err err = LV_OK;
    lv_diag sdiag;
    lv_store_info info;

    if (out == NULL) {
        return own_args(diag, __LINE__);
    }
    *out = NULL;
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->reserved != 0u) {
        return own_args(diag, __LINE__);
    }
    if (cfg->arena == NULL || cfg->cells == NULL || cfg->gate == NULL ||
        cfg->faults == NULL || cfg->types == NULL || cfg->clock == NULL ||
        cfg->max_objects == 0u || cfg->max_obligations == 0u ||
        cfg->max_transfers == 0u) {
        return own_args(diag, __LINE__);
    }
    if (cfg->types->verify_type_pin == NULL ||
        cfg->types->api_version < LVMPS_TYPE_SYSTEM_API_VERSION_M2) {
        return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_OWNERSHIP_DETAIL_TYPE, __LINE__);
    }
    if (cfg->store == NULL) {
        if (cfg->required_durability != (uint32_t)LV_AT0_CONTEXT) {
            return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                 LVMPS_OWNERSHIP_DETAIL_STORE, __LINE__);
        }
    } else {
        if (cfg->store_handle == NULL || cfg->writer_id == 0u ||
            cfg->store->append_log == NULL || cfg->store->scan_log == NULL) {
            return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                 LVMPS_OWNERSHIP_DETAIL_STORE, __LINE__);
        }
        if (cfg->store->api_version != LVMPS_STORE_API_VERSION ||
            cfg->store->struct_size < (uint32_t)sizeof(lv_store_ops)) {
            return own_fail_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                 LVMPS_OWNERSHIP_DETAIL_STORE, __LINE__);
        }
        if (cfg->required_durability < (uint32_t)LV_AT1_ATOMIC_REPLACE ||
            cfg->required_durability > (uint32_t)LV_AT2_MULTI_FILE) {
            return own_fail_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                 LVMPS_OWNERSHIP_DETAIL_STORE, __LINE__);
        }
        if (cfg->store->info != NULL) {
            memset(&info, 0, sizeof(info));
            memset(&sdiag, 0, sizeof(sdiag));
            info.struct_size = (uint32_t)sizeof(info);
            err = cfg->store->info(cfg->store_handle, &info, &sdiag);
            if (err != LV_OK ||
                info.effective_durability < cfg->required_durability) {
                return own_fail_diag(diag, LV_E_NOT_READY,
                                     LV_REASON_NOT_READY,
                                     LVMPS_OWNERSHIP_DETAIL_STORE, __LINE__);
            }
        }
    }
    st = (lv_ownership *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_CAPACITY, __LINE__);
    }
    st->records = (own_record_slot *)calloc((size_t)cfg->max_objects,
                                            sizeof(*st->records));
    st->transfers = (own_transfer_slot *)calloc((size_t)cfg->max_transfers,
                                                sizeof(*st->transfers));
    st->obligations =
        (own_obligation_slot *)calloc((size_t)cfg->max_obligations,
                                      sizeof(*st->obligations));
    if (st->records == NULL || st->transfers == NULL ||
        st->obligations == NULL) {
        free(st->records);
        free(st->transfers);
        free(st->obligations);
        free(st);
        return own_fail_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                             LVMPS_OWNERSHIP_DETAIL_CAPACITY, __LINE__);
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st->records);
        free(st->transfers);
        free(st->obligations);
        free(st);
        return own_args(diag, __LINE__);
    }
    st->cfg = *cfg;
    st->max_records = cfg->max_objects;
    st->max_transfers = cfg->max_transfers;
    st->max_obligations = cfg->max_obligations;
    st->next_record_id = 1u;
    st->next_transfer_id = 1u;
    st->next_obligation_id = 1u;
    if (cfg->store != NULL) {
        err = own_replay(st, diag);
        if (err != LV_OK) {
            (void)pthread_mutex_destroy(&st->lock);
            free(st->records);
            free(st->transfers);
            free(st->obligations);
            free(st);
            return err;
        }
        own_finish_replay_counters(st);
    } else {
        own_recompute_counts(st);
    }
    *out = st;
    own_clear_diag(diag, "lvmps_ownership_open");
    return LV_OK;
}

static lv_err own_op_close(lv_ownership *ownership, lv_diag *diag)
{
    if (ownership == NULL) {
        return own_args(diag, __LINE__);
    }
    (void)pthread_mutex_destroy(&ownership->lock);
    free(ownership->records);
    free(ownership->transfers);
    free(ownership->obligations);
    free(ownership);
    own_clear_diag(diag, "lvmps_ownership_close");
    return LV_OK;
}

/* ---------------------------------------------------- plugin lifecycle */

lv_err lvmps_ownership_plugin_init(const lv_kernel_plugin_env *env,
                                   void **out_state,
                                   const lv_ownership_ops **out_ops)
{
    own_plugin_state *ps;

    if (out_state == NULL || out_ops == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    if (env == NULL || env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION ||
        env->struct_size != (uint32_t)sizeof(*env)) {
        return LV_E_INTERNAL;
    }
    if (env->gate == NULL || env->cells == NULL || env->faults == NULL ||
        env->arena == NULL) {
        return LV_E_NOT_READY;
    }
    ps = (own_plugin_state *)calloc(1u, sizeof(*ps));
    if (ps == NULL) {
        return LV_E_ARENA_FULL;
    }
    ps->env = *env;
    ps->ops.api_version = LVMPS_OWNERSHIP_API_VERSION;
    ps->ops.struct_size = (uint32_t)sizeof(lv_ownership_ops);
    ps->ops.ctx = ps;
    ps->ops.open = own_op_open;
    ps->ops.close = own_op_close;
    ps->ops.acquire = own_op_acquire;
    ps->ops.derive = own_op_derive;
    ps->ops.transfer_begin = own_op_transfer_begin;
    ps->ops.transfer_confirm = own_op_transfer_confirm;
    ps->ops.end = own_op_end;
    ps->ops.check_write = own_op_check_write;
    ps->ops.obligation_add = own_op_obligation_add;
    ps->ops.obligation_resolve = own_op_obligation_resolve;
    ps->ops.get = own_op_get;
    ps->ops.list = own_op_list;
    ps->ops.get_transfer = own_op_get_transfer;
    ps->ops.list_transfers = own_op_list_transfers;
    ps->ops.list_obligations = own_op_list_obligations;
    ps->ops.stats = own_op_stats;
    *out_state = ps;
    *out_ops = &ps->ops;
    return LV_OK;
}

lv_err lvmps_ownership_plugin_fini(void *state)
{
    if (state == NULL) {
        return LV_OK;
    }
    free(state);
    return LV_OK;
}

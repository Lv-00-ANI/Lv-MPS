/* lv-MPS v1.11 retire guard: live-reference registry (kplug.lifecycle;
 * MPS-45, M3.C).
 *
 * Holds register references from a holder Cell (instance/task/binding) to a
 * target type version, checker version, authorization/disposal provider,
 * protocol implementation or plugin (load_id/cell). Holds are never silently
 * dropped: a lingering hold (even after the holder is destroyed) blocks
 * retirement/unload until release() succeeds. A hold is one-time and released
 * explicitly; releasing an unknown/released hold fails closed. query() matches
 * the selector fields present for the target kind; a PLUGIN query matches any
 * hold whose load_id or cell matches, so provider/plugin holds block
 * unload_checked. All-zero query matches nothing.
 *
 * ASCII-only by contract.
 */
#include "internal/lifecycle/lifecycle_internal.h"

#include <lvmps/kernel/fixed_point.h>

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RG_COMPONENT "lvmps.retire.guard"
#define RG_COMPONENT_VERSION 1u
#define RG_ID_BUF 128u
#define RG_MAX_HOLDS_CAP 4096u
#define RG_MAX_HOLDERS_CAP 4096u

typedef struct rg_hold {
    uint8_t used;
    uint8_t pad[7];
    uint64_t hold_id;
    lv_cell_id holder;
    lv_op_id op;
    uint32_t kind;
    uint32_t pad2;
    lv_type_pin type_pin;
    char checker_id[RG_ID_BUF];
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t pad3;
    char provider_id[RG_ID_BUF];
    uint64_t provider_id_hash;
    uint32_t provider_version;
    uint32_t pad4;
    uint64_t load_id;
    lv_cell_id cell;
    uint64_t protocol_version;
    uint64_t protocol_content_hash;
    uint64_t count;
    lv_evidence evidence;
} rg_hold;

typedef struct lv_retire_guard_service {
    lv_retire_guard_ops ops;
    pthread_mutex_t lock;
    lv_arena *arena;
    lv_cell_core *cells;
    uint32_t configured;
    uint32_t max_holds;
    uint32_t max_holders;
    rg_hold *holds;
    uint64_t next_hold_id;
    uint64_t holds_total;
    uint64_t releases_total;
    uint64_t rejects_total;
    uint64_t stale_rejects;
    uint64_t capacity_rejects;
} lv_retire_guard_service;

typedef struct rg_norm {
    uint32_t kind; /* 0 = empty query */
    lv_type_pin type_pin;
    char checker_id[RG_ID_BUF];
    uint64_t checker_id_hash;
    uint32_t checker_version;
    char provider_id[RG_ID_BUF];
    uint64_t provider_id_hash;
    uint32_t provider_version;
    uint32_t pad;
    uint64_t load_id;
    lv_cell_id cell;
    uint64_t protocol_version;
    uint64_t protocol_content_hash;
} rg_norm;

static lv_err rg_fail(lv_diag *diag, lv_err err, lv_reason reason,
                      const char *detail, uint32_t line)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = err;
        diag->reason = reason;
        diag->budget_kind = (uint32_t)LV_BUDGET_NONE;
        diag->flags = 0u;
        diag->component_version = RG_COMPONENT_VERSION;
        diag->line = line;
        diag->component = RG_COMPONENT;
        diag->detail = detail;
    }
    return err;
}

static void rg_ok(lv_diag *diag)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = LV_OK;
        diag->reason = (uint32_t)LV_REASON_NONE;
        diag->component = RG_COMPONENT;
        diag->component_version = RG_COMPONENT_VERSION;
    }
}

static int rg_id_eq(const lv_cell_id *a, const lv_cell_id *b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}

static int rg_cell_zero(const lv_cell_id *c)
{
    return c->realm == 0u && c->instance == 0u && c->generation == 0u;
}

static int rg_evidence_valid(const lv_evidence *e)
{
    if (e->kind > (uint32_t)LV_EVIDENCE_DISPOSAL) {
        return 0;
    }
    if (e->len > 0u && e->data == NULL) {
        return 0;
    }
    return e->reserved == 0u;
}

static int rg_pin_valid(const lv_type_pin *p)
{
    return p->struct_size == (uint32_t)sizeof(*p) &&
           p->format == LVMPS_TYPE_PIN_FORMAT_V1 && p->reserved == 0u &&
           p->type_id != 0u && p->type_version != 0u &&
           p->content_hash != 0u;
}

static int rg_pin_empty(const lv_type_pin *p)
{
    return (p->struct_size == 0u || p->struct_size == (uint32_t)sizeof(*p)) &&
           p->format == 0u && p->type_id == 0u && p->type_version == 0u &&
           p->content_hash == 0u && p->reserved == 0u;
}

static int rg_target_any_selector(const lv_retire_target *t)
{
    return t->type_pin.type_id != 0u || t->type_pin.type_version != 0u ||
           t->type_pin.content_hash != 0u || t->checker_id != NULL ||
           t->checker_id_hash != 0u || t->checker_version != 0u ||
           t->provider_id != NULL || t->provider_id_hash != 0u ||
           t->provider_version != 0u || t->load_id != 0u ||
           !rg_cell_zero(&t->cell) || t->protocol_version != 0u ||
           t->protocol_content_hash != 0u;
}

/* Normalize/validate a target. query=0 requires a complete hold target;
 * query=1 accepts the selector fields present for the kind (all-zero query is
 * an empty selector that matches nothing). */
static lv_err rg_norm_target(const lv_retire_target *t, int query,
                             rg_norm *out, lv_diag *diag, uint32_t line)
{
    memset(out, 0, sizeof(*out));
    if (t == NULL || t->struct_size != (uint32_t)sizeof(*t) ||
        t->flags != 0u || t->reserved != 0u) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, line);
    }
    if (t->kind == (uint32_t)LV_RETIRE_TARGET_NONE) {
        if (query != 0 && !rg_target_any_selector(t)) {
            out->kind = 0u;
            return LV_OK;
        }
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, line);
    }
    switch (t->kind) {
    case LV_RETIRE_TARGET_TYPE:
        if (query != 0) {
            if (rg_pin_empty(&t->type_pin)) {
                out->kind = 0u;
                return LV_OK;
            }
            if (t->type_pin.struct_size != (uint32_t)sizeof(t->type_pin) ||
                t->type_pin.format != LVMPS_TYPE_PIN_FORMAT_V1 ||
                t->type_pin.reserved != 0u ||
                (t->type_pin.type_id == 0u &&
                 t->type_pin.type_version == 0u &&
                 t->type_pin.content_hash == 0u)) {
                return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_DETAIL_RETIRE_ARGS, line);
            }
            out->kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
            out->type_pin = t->type_pin;
            return LV_OK;
        }
        if (!rg_pin_valid(&t->type_pin)) {
            return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_RETIRE_ARGS, line);
        }
        out->kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
        out->type_pin = t->type_pin;
        return LV_OK;
    case LV_RETIRE_TARGET_CHECKER: {
        uint64_t hash = t->checker_id_hash;
        if (t->checker_id != NULL) {
            if (t->checker_id[0] == '\0' ||
                strlen(t->checker_id) >= RG_ID_BUF) {
                return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_DETAIL_RETIRE_ARGS, line);
            }
            {
                uint64_t calc = lvmps_fnv1a64(t->checker_id,
                                              strlen(t->checker_id));
                if (hash != 0u && hash != calc) {
                    return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_DETAIL_RETIRE_ARGS, line);
                }
                hash = calc;
            }
            memcpy(out->checker_id, t->checker_id,
                   strlen(t->checker_id) + 1u);
        }
        out->checker_id_hash = hash;
        out->checker_version = t->checker_version;
        if (query != 0) {
            if (out->checker_id[0] == '\0' && hash == 0u &&
                t->checker_version == 0u) {
                out->kind = 0u;
                return LV_OK;
            }
            out->kind = (uint32_t)LV_RETIRE_TARGET_CHECKER;
            return LV_OK;
        }
        if (out->checker_id[0] == '\0' || t->checker_version == 0u) {
            return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_RETIRE_ARGS, line);
        }
        out->kind = (uint32_t)LV_RETIRE_TARGET_CHECKER;
        return LV_OK;
    }
    case LV_RETIRE_TARGET_AUTH_PROVIDER:
    case LV_RETIRE_TARGET_DISPOSAL_PROVIDER: {
        uint64_t hash = t->provider_id_hash;
        if (!rg_cell_zero(&t->cell) && !lvmps_cell_id_valid(t->cell)) {
            return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_RETIRE_ARGS, line);
        }
        if (t->provider_id != NULL) {
            if (t->provider_id[0] == '\0' ||
                strlen(t->provider_id) >= RG_ID_BUF) {
                return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_DETAIL_RETIRE_ARGS, line);
            }
            {
                uint64_t calc = lvmps_fnv1a64(t->provider_id,
                                              strlen(t->provider_id));
                if (hash != 0u && hash != calc) {
                    return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_DETAIL_RETIRE_ARGS, line);
                }
                hash = calc;
            }
            memcpy(out->provider_id, t->provider_id,
                   strlen(t->provider_id) + 1u);
        }
        out->provider_id_hash = hash;
        out->provider_version = t->provider_version;
        out->load_id = t->load_id;
        out->cell = t->cell;
        if (query != 0) {
            if (out->provider_id[0] == '\0' && hash == 0u &&
                t->provider_version == 0u && t->load_id == 0u &&
                rg_cell_zero(&t->cell)) {
                out->kind = 0u;
                return LV_OK;
            }
            out->kind = t->kind;
            return LV_OK;
        }
        if (out->provider_id[0] == '\0' || t->provider_version == 0u) {
            return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_RETIRE_ARGS, line);
        }
        out->kind = t->kind;
        return LV_OK;
    }
    case LV_RETIRE_TARGET_PROTOCOL_IMPL:
        if (!rg_cell_zero(&t->cell) && !lvmps_cell_id_valid(t->cell)) {
            return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_RETIRE_ARGS, line);
        }
        if (t->protocol_content_hash == 0u && t->protocol_version == 0u &&
            t->load_id == 0u && rg_cell_zero(&t->cell)) {
            if (query != 0) {
                out->kind = 0u;
                return LV_OK;
            }
            return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_RETIRE_ARGS, line);
        }
        out->kind = (uint32_t)LV_RETIRE_TARGET_PROTOCOL_IMPL;
        out->protocol_content_hash = t->protocol_content_hash;
        out->protocol_version = t->protocol_version;
        out->load_id = t->load_id;
        out->cell = t->cell;
        return LV_OK;
    case LV_RETIRE_TARGET_PLUGIN:
        if (!rg_cell_zero(&t->cell) && !lvmps_cell_id_valid(t->cell)) {
            return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_RETIRE_ARGS, line);
        }
        if (t->load_id == 0u && rg_cell_zero(&t->cell)) {
            if (query != 0) {
                out->kind = 0u;
                return LV_OK;
            }
            return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_RETIRE_ARGS, line);
        }
        out->kind = (uint32_t)LV_RETIRE_TARGET_PLUGIN;
        out->load_id = t->load_id;
        out->cell = t->cell;
        return LV_OK;
    default:
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, line);
    }
}

static int rg_hold_matches(const rg_hold *h, const rg_norm *q)
{
    if (q->kind == 0u) {
        return 0;
    }
    if (q->kind == (uint32_t)LV_RETIRE_TARGET_PLUGIN) {
        if (q->load_id != 0u && h->load_id == q->load_id) {
            return 1;
        }
        if (lvmps_cell_id_valid(q->cell) && rg_id_eq(&h->cell, &q->cell)) {
            return 1;
        }
        return 0;
    }
    if (h->kind != q->kind) {
        return 0;
    }
    switch (q->kind) {
    case LV_RETIRE_TARGET_TYPE:
        if (q->type_pin.type_id != 0u &&
            h->type_pin.type_id != q->type_pin.type_id) {
            return 0;
        }
        if (q->type_pin.type_version != 0u &&
            h->type_pin.type_version != q->type_pin.type_version) {
            return 0;
        }
        if (q->type_pin.content_hash != 0u &&
            h->type_pin.content_hash != q->type_pin.content_hash) {
            return 0;
        }
        return q->type_pin.type_id != 0u || q->type_pin.type_version != 0u ||
               q->type_pin.content_hash != 0u;
    case LV_RETIRE_TARGET_CHECKER:
        if (q->checker_id[0] != '\0' &&
            strcmp(h->checker_id, q->checker_id) != 0) {
            return 0;
        }
        if (q->checker_id_hash != 0u &&
            h->checker_id_hash != q->checker_id_hash) {
            return 0;
        }
        if (q->checker_version != 0u &&
            h->checker_version != q->checker_version) {
            return 0;
        }
        return q->checker_id[0] != '\0' || q->checker_id_hash != 0u ||
               q->checker_version != 0u;
    case LV_RETIRE_TARGET_AUTH_PROVIDER:
    case LV_RETIRE_TARGET_DISPOSAL_PROVIDER:
        if (q->provider_id[0] != '\0' &&
            strcmp(h->provider_id, q->provider_id) != 0) {
            return 0;
        }
        if (q->provider_id_hash != 0u &&
            h->provider_id_hash != q->provider_id_hash) {
            return 0;
        }
        if (q->provider_version != 0u &&
            h->provider_version != q->provider_version) {
            return 0;
        }
        if (q->load_id != 0u && h->load_id != q->load_id) {
            return 0;
        }
        if (lvmps_cell_id_valid(q->cell) && !rg_id_eq(&h->cell, &q->cell)) {
            return 0;
        }
        return q->provider_id[0] != '\0' || q->provider_id_hash != 0u ||
               q->provider_version != 0u || q->load_id != 0u ||
               lvmps_cell_id_valid(q->cell);
    case LV_RETIRE_TARGET_PROTOCOL_IMPL:
        if (q->protocol_content_hash != 0u &&
            h->protocol_content_hash != q->protocol_content_hash) {
            return 0;
        }
        if (q->protocol_version != 0u &&
            h->protocol_version != q->protocol_version) {
            return 0;
        }
        if (q->load_id != 0u && h->load_id != q->load_id) {
            return 0;
        }
        if (lvmps_cell_id_valid(q->cell) && !rg_id_eq(&h->cell, &q->cell)) {
            return 0;
        }
        return q->protocol_content_hash != 0u || q->protocol_version != 0u ||
               q->load_id != 0u || lvmps_cell_id_valid(q->cell);
    default:
        return 0;
    }
}

/* Counts distinct live holders; returns live holds count. */
static uint32_t rg_count_live_locked(const lv_retire_guard_service *st,
                                     uint32_t *out_holders)
{
    uint32_t i;
    uint32_t live = 0u;
    uint32_t holders = 0u;
    for (i = 0u; i < st->max_holds; ++i) {
        const rg_hold *h = &st->holds[i];
        uint32_t j;
        int seen = 0;
        if (h->used == 0u) {
            continue;
        }
        live += 1u;
        for (j = 0u; j < i; ++j) {
            if (st->holds[j].used != 0u &&
                rg_id_eq(&st->holds[j].holder, &h->holder)) {
                seen = 1;
                break;
            }
        }
        if (seen == 0) {
            holders += 1u;
        }
    }
    if (out_holders != NULL) {
        *out_holders = holders;
    }
    return live;
}

static int rg_holder_live_locked(const lv_retire_guard_service *st,
                                 const lv_cell_id *holder)
{
    uint32_t i;
    for (i = 0u; i < st->max_holds; ++i) {
        if (st->holds[i].used != 0u &&
            rg_id_eq(&st->holds[i].holder, holder)) {
            return 1;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- configure */

static lv_err rg_op_configure(void *ctx, const lv_retire_guard_config *cfg,
                              lv_diag *diag)
{
    lv_retire_guard_service *st = (lv_retire_guard_service *)ctx;
    uint32_t max_holds;
    uint32_t max_holders;
    rg_hold *holds;

    if (st == NULL) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (st->configured != 0u) {
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->arena == NULL || cfg->cells == NULL) {
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    max_holds = cfg->max_holds != 0u ? cfg->max_holds
                                     : LVMPS_RETIRE_MAX_HOLDS;
    max_holders = cfg->max_holders != 0u ? cfg->max_holders
                                         : LVMPS_RETIRE_MAX_HOLDERS;
    if (max_holds > RG_MAX_HOLDS_CAP || max_holders > RG_MAX_HOLDERS_CAP) {
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_RETIRE_CAPACITY, __LINE__);
    }
    holds = (rg_hold *)calloc(max_holds, sizeof(*holds));
    if (holds == NULL) {
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_RETIRE_CAPACITY, __LINE__);
    }
    st->arena = cfg->arena;
    st->cells = cfg->cells;
    st->max_holds = max_holds;
    st->max_holders = max_holders;
    st->holds = holds;
    st->next_hold_id = 1u;
    st->configured = 1u;
    pthread_mutex_unlock(&st->lock);
    rg_ok(diag);
    return LV_OK;
}

/* -------------------------------------------------------------------- hold */

static lv_err rg_op_hold(void *ctx, const lv_retire_hold *spec,
                         lv_retire_hold *out, lv_diag *diag)
{
    lv_retire_guard_service *st = (lv_retire_guard_service *)ctx;
    rg_norm norm;
    lv_cell_info ci;
    rg_hold *h = NULL;
    uint32_t i;
    uint32_t live;
    uint32_t holders = 0u;
    lv_err err;

    if (st == NULL) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    err = rg_norm_target(spec != NULL ? &spec->target : NULL, 0, &norm, diag,
                         __LINE__);
    if (err != LV_OK) {
        st->rejects_total += 1u;
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (spec == NULL || spec->struct_size != (uint32_t)sizeof(*spec) ||
        spec->flags != 0u || spec->count < 1u ||
        !lvmps_cell_id_valid(spec->holder) ||
        !lvmps_op_id_valid(spec->op) || !rg_evidence_valid(&spec->evidence)) {
        st->rejects_total += 1u;
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    memset(&ci, 0, sizeof(ci));
    if (lvmps_cell_core_get(st->cells, &spec->holder, &ci) != LV_OK) {
        st->rejects_total += 1u;
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DETAIL_RETIRE_HOLD, __LINE__);
    }
    live = rg_count_live_locked(st, &holders);
    if (live >= st->max_holds ||
        (!rg_holder_live_locked(st, &spec->holder) &&
         holders >= st->max_holders)) {
        st->rejects_total += 1u;
        st->capacity_rejects += 1u;
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_RETIRE_CAPACITY, __LINE__);
    }
    for (i = 0u; i < st->max_holds; ++i) {
        if (st->holds[i].used == 0u) {
            h = &st->holds[i];
            break;
        }
    }
    if (h == NULL) {
        st->rejects_total += 1u;
        st->capacity_rejects += 1u;
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_RETIRE_CAPACITY, __LINE__);
    }
    if (st->next_hold_id == UINT64_MAX) {
        st->rejects_total += 1u;
        st->capacity_rejects += 1u;
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_RETIRE_CAPACITY, __LINE__);
    }
    memset(h, 0, sizeof(*h));
    h->used = 1u;
    h->hold_id = st->next_hold_id;
    st->next_hold_id += 1u;
    h->holder = spec->holder;
    h->op = spec->op;
    h->kind = norm.kind;
    h->type_pin = norm.type_pin;
    memcpy(h->checker_id, norm.checker_id, sizeof(h->checker_id));
    h->checker_id_hash = norm.checker_id_hash;
    h->checker_version = norm.checker_version;
    memcpy(h->provider_id, norm.provider_id, sizeof(h->provider_id));
    h->provider_id_hash = norm.provider_id_hash;
    h->provider_version = norm.provider_version;
    h->load_id = norm.load_id;
    h->cell = norm.cell;
    h->protocol_version = norm.protocol_version;
    h->protocol_content_hash = norm.protocol_content_hash;
    h->count = spec->count;
    h->evidence = spec->evidence;
    st->holds_total += 1u;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->hold_id = h->hold_id;
        out->holder = h->holder;
        out->op = h->op;
        out->target.struct_size = (uint32_t)sizeof(out->target);
        out->target.kind = h->kind;
        out->target.type_pin = h->type_pin;
        out->target.checker_id =
            h->checker_id[0] != '\0' ? h->checker_id : NULL;
        out->target.checker_id_hash = h->checker_id_hash;
        out->target.checker_version = h->checker_version;
        out->target.provider_id =
            h->provider_id[0] != '\0' ? h->provider_id : NULL;
        out->target.provider_id_hash = h->provider_id_hash;
        out->target.provider_version = h->provider_version;
        out->target.load_id = h->load_id;
        out->target.cell = h->cell;
        out->target.protocol_version = h->protocol_version;
        out->target.protocol_content_hash = h->protocol_content_hash;
        out->count = h->count;
        out->evidence = h->evidence;
    }
    pthread_mutex_unlock(&st->lock);
    rg_ok(diag);
    return LV_OK;
}

/* ----------------------------------------------------------------- release */

static lv_err rg_op_release(void *ctx, uint64_t hold_id, lv_diag *diag)
{
    lv_retire_guard_service *st = (lv_retire_guard_service *)ctx;
    uint32_t i;
    int found = 0;

    if (st == NULL) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (hold_id == 0u) {
        st->rejects_total += 1u;
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    for (i = 0u; i < st->max_holds; ++i) {
        rg_hold *h = &st->holds[i];
        if (h->used != 0u && h->hold_id == hold_id) {
            h->used = 0u;
            found = 1;
            break;
        }
    }
    if (found == 0) {
        st->stale_rejects += 1u;
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DETAIL_RETIRE_HOLD, __LINE__);
    }
    st->releases_total += 1u;
    pthread_mutex_unlock(&st->lock);
    rg_ok(diag);
    return LV_OK;
}

/* ------------------------------------------------------------------- query */

static lv_err rg_op_query(void *ctx, const lv_retire_target *target,
                          lv_retire_query *out, lv_diag *diag)
{
    lv_retire_guard_service *st = (lv_retire_guard_service *)ctx;
    rg_norm norm;
    uint32_t i;
    uint64_t live_holds = 0u;
    uint64_t live_refs = 0u;
    uint64_t holders = 0u;
    uint64_t by_kind[8];
    uint32_t holder_ids_n = 0u;
    lv_cell_id holder_ids[64];
    lv_err err;

    memset(by_kind, 0, sizeof(by_kind));
    if (st == NULL) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (out == NULL ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    err = rg_norm_target(target, 1, &norm, diag, __LINE__);
    if (err != LV_OK) {
        st->rejects_total += 1u;
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    for (i = 0u; i < st->max_holds; ++i) {
        const rg_hold *h = &st->holds[i];
        uint32_t k;
        int seen = 0;
        if (h->used == 0u || !rg_hold_matches(h, &norm)) {
            continue;
        }
        live_holds += 1u;
        live_refs += h->count;
        if (h->kind < 8u) {
            by_kind[h->kind] += h->count;
        }
        for (k = 0u; k < holder_ids_n; ++k) {
            if (rg_id_eq(&holder_ids[k], &h->holder)) {
                seen = 1;
                break;
            }
        }
        if (seen == 0) {
            if (holder_ids_n < 64u) {
                holder_ids[holder_ids_n++] = h->holder;
            }
            holders += 1u;
        }
    }
    pthread_mutex_unlock(&st->lock);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->live_holds = live_holds;
    out->live_refs = live_refs;
    out->holders = holders;
    for (i = 0u; i < 8u; ++i) {
        out->by_kind[i] = by_kind[i];
    }
    rg_ok(diag);
    return LV_OK;
}

/* ------------------------------------------------------------------- stats */

static lv_err rg_op_stats(void *ctx, lv_retire_guard_stats *out,
                          lv_diag *diag)
{
    lv_retire_guard_service *st = (lv_retire_guard_service *)ctx;
    uint32_t holders = 0u;
    uint32_t live;

    if (st == NULL) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (out == NULL ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return rg_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return rg_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_RETIRE_ARGS, __LINE__);
    }
    live = rg_count_live_locked(st, &holders);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->live_holds = live;
    out->live_holders = holders;
    out->holds = st->holds_total;
    out->releases = st->releases_total;
    out->rejects = st->rejects_total;
    out->stale_rejects = st->stale_rejects;
    out->capacity_rejects = st->capacity_rejects;
    pthread_mutex_unlock(&st->lock);
    rg_ok(diag);
    return LV_OK;
}

/* ------------------------------------------------------- service lifetime */

lv_err lvmps_retire_guard_service_create(const lv_kernel_plugin_env *env,
                                         void **out_state,
                                         const lv_retire_guard_ops **out_ops)
{
    lv_retire_guard_service *st;

    if (out_state == NULL || out_ops == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    if (env == NULL || env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION ||
        env->struct_size != (uint32_t)sizeof(*env)) {
        return LV_E_INTERNAL;
    }
    if (env->cells == NULL) {
        return LV_E_NOT_READY;
    }
    st = (lv_retire_guard_service *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    st->arena = env->arena;
    st->cells = env->cells;
    st->ops.api_version = LVMPS_RETIRE_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_retire_guard_ops);
    st->ops.ctx = st;
    st->ops.configure = rg_op_configure;
    st->ops.hold = rg_op_hold;
    st->ops.release = rg_op_release;
    st->ops.query = rg_op_query;
    st->ops.stats = rg_op_stats;
    *out_state = st;
    *out_ops = &st->ops;
    return LV_OK;
}

lv_err lvmps_retire_guard_service_destroy(void *state)
{
    lv_retire_guard_service *st = (lv_retire_guard_service *)state;

    if (st == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) == 0) {
        st->configured = 0u;
        free(st->holds);
        st->holds = NULL;
        pthread_mutex_unlock(&st->lock);
    }
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
    return LV_OK;
}

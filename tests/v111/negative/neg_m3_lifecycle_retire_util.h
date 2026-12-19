/* Shared setup for M3.C retire negative tests (real type system/base roots/
 * CIC decider, real retire guard, real retire extension). Not a test source.
 */
#ifndef NEG_M3_LIFECYCLE_RETIRE_UTIL_H
#define NEG_M3_LIFECYCLE_RETIRE_UTIL_H

#include "unit/m2_type_test_util.h"

#include "internal/lifecycle/lifecycle_internal.h"
#include "internal/type/type_internal.h"

#include <lvmps/kernel/retire.h>

typedef struct n3r_env {
    m1ty_env ty;
    void *gstate;
    const lv_retire_guard_ops *g;
    const lv_type_retire_ops *tr;
    m1ty_task holder;
    lv_type_record rec1;
    lv_type_record rec2;
    uint8_t model[8192];
    size_t mlen;
    uint64_t mhash;
    uint64_t type_id;
    lv_type_pin pin1;
    lv_type_pin pin2;
    lv_cell_id actor;
    lv_op_id op;
} n3r_env;

static inline void n3r_pin(lv_type_pin *pin, uint64_t type_id, uint64_t ver,
                           uint64_t hash)
{
    memset(pin, 0, sizeof(*pin));
    pin->struct_size = (uint32_t)sizeof(*pin);
    pin->format = LVMPS_TYPE_PIN_FORMAT_V1;
    pin->type_id = type_id;
    pin->type_version = ver;
    pin->content_hash = hash;
}

static inline void n3r_type_target(lv_retire_target *t, const lv_type_pin *pin)
{
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    t->kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    t->type_pin = *pin;
}

static inline lv_err n3r_start(n3r_env *n, uint64_t type_id)
{
    lv_retire_guard_config gcfg;
    lv_err err;

    memset(n, 0, sizeof(*n));
    n->type_id = type_id;
    err = m1ty_env_start(&n->ty, 1, 0);
    if (err != LV_OK) {
        return err;
    }
    n->tr = lvmps_type_plugin_retire_ops(n->ty.ts_state);
    err = lvmps_retire_guard_service_create(&n->ty.env, &n->gstate, &n->g);
    if (err != LV_OK || n->tr == NULL || n->g == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.struct_size = (uint32_t)sizeof(gcfg);
    gcfg.arena = n->ty.arena;
    gcfg.cells = n->ty.cells;
    gcfg.max_holds = 16u;
    gcfg.max_holders = 16u;
    err = n->g->configure(n->g->ctx, &gcfg, NULL);
    if (err != LV_OK) {
        return err;
    }
    err = m1ty_make_task(&n->ty, 128u, 4u, 1u, &n->holder);
    if (err != LV_OK) {
        return err;
    }
    n->actor = n->holder.cell;
    err = m2ty_model("negret", n->model, sizeof(n->model), &n->mlen,
                     &n->mhash);
    if (err != LV_OK) {
        return err;
    }
    err = m2ty_add_versioned_pair(&n->ty, type_id, (uint32_t)type_id,
                                  "negret", 1u, 0u, NULL, n->model, n->mlen,
                                  n->mhash, NULL, NULL, &n->rec1);
    if (err != LV_OK) {
        return err;
    }
    err = m2ty_add_versioned_pair(&n->ty, type_id, (uint32_t)type_id,
                                  "negret", 2u, 0u, NULL, n->model, n->mlen,
                                  n->mhash, NULL, NULL, &n->rec2);
    if (err != LV_OK) {
        return err;
    }
    n3r_pin(&n->pin1, type_id, 1u, n->rec1.content_hash);
    n3r_pin(&n->pin2, type_id, 2u, n->rec2.content_hash);
    (void)lvmps_gate_op_id(n->ty.gate, &n->op);
    return LV_OK;
}

static inline void n3r_stop(n3r_env *n)
{
    if (n->gstate != NULL) {
        (void)lvmps_retire_guard_service_destroy(n->gstate);
        n->gstate = NULL;
    }
    m1ty_env_stop(&n->ty);
}

static inline lv_err n3r_hold(n3r_env *n, const lv_retire_target *target,
                              uint64_t count, uint64_t *out_id)
{
    lv_retire_hold h;
    lv_retire_hold o;
    lv_err err;

    memset(&h, 0, sizeof(h));
    h.struct_size = (uint32_t)sizeof(h);
    h.holder = n->actor;
    h.op = n->op;
    h.target = *target;
    h.count = count;
    h.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    h.evidence.version = 1u;
    memset(&o, 0, sizeof(o));
    err = n->g->hold(n->g->ctx, &h, &o, NULL);
    if (err == LV_OK && out_id != NULL) {
        *out_id = o.hold_id;
    }
    return err;
}

static inline lv_err n3r_retire_type(n3r_env *n, const lv_type_pin *pin,
                                     lv_type_retire_report *rep,
                                     int with_guard)
{
    lv_type_retire_request req;
    lv_op_id op;

    (void)lvmps_gate_op_id(n->ty.gate, &op);
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    req.type_pin = *pin;
    req.op = op;
    req.actor = n->actor;
    req.guard = with_guard != 0 ? n->g : NULL;
    req.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req.evidence.version = 1u;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    return n->tr->retire_type(n->tr->ctx, &req, rep, &n->ty.diag);
}

static inline lv_err n3r_retire_checker(n3r_env *n, const char *id,
                                        uint64_t hash, uint32_t ver,
                                        lv_type_retire_report *rep)
{
    lv_type_retire_request req;
    lv_op_id op;

    (void)lvmps_gate_op_id(n->ty.gate, &op);
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.kind = (uint32_t)LV_RETIRE_TARGET_CHECKER;
    req.checker_id = id;
    req.checker_id_hash = hash;
    req.checker_version = ver;
    req.op = op;
    req.actor = n->actor;
    req.guard = n->g;
    req.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req.evidence.version = 1u;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    return n->tr->retire_checker(n->tr->ctx, &req, rep, &n->ty.diag);
}

static inline int n3r_detail_is(const m1ty_env *e, const char *tok)
{
    return e->diag.detail != NULL && strcmp(e->diag.detail, tok) == 0;
}

static inline int n3r_state(n3r_env *n, const lv_retire_target *t,
                            lv_retire_state *st)
{
    memset(st, 0, sizeof(*st));
    st->struct_size = (uint32_t)sizeof(*st);
    return n->tr->get_retire_state(n->tr->ctx, t, st, &n->ty.diag) == LV_OK;
}

#endif /* NEG_M3_LIFECYCLE_RETIRE_UTIL_H */

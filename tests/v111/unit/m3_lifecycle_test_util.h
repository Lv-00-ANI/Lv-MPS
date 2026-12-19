/* M3.C lifecycle test utility (implementation-side tests).
 *
 * Builds a real minimal host (arena, handle table, CellCore, fault log, gate)
 * and starts the real lifecycle service through its host-exported wrapper
 * (lvmps_lifecycle_service_create) with a controllable probe and an event
 * recorder. No mechanism is stubbed: transitions go through CellCore and the
 * real gate op-id generator.
 */
#ifndef M3_LIFECYCLE_TEST_UTIL_H
#define M3_LIFECYCLE_TEST_UTIL_H

#include "internal/lifecycle/lifecycle_internal.h"

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define M3L_REALM UINT64_C(0x4D334C43)
#define M3L_DOMAIN UINT64_C(0x4D334C43)
#define M3L_ARENA_BYTES (4u * 1024u * 1024u)
#define M3L_MAX_EVENTS 256u
#define M3L_MAX_TASKS 32u
#define M3L_MAX_TRANSFERS 16u
#define M3L_MAX_ENDS 16u

typedef struct m3l_result {
    int passed;
    int failed;
} m3l_result;

typedef struct m3l_probe {
    uint64_t in_flight;
    uint64_t pending_writes;
    uint64_t background;
    uint64_t pending_end_items;
    uint64_t refs;
    lv_err status;
    int calls;
    int override_status;
    uint32_t bad_struct_size;
    /* Optional reentrancy probe: call stats() from inside the probe callback
     * to prove callbacks run outside the service lock. */
    const lv_lifecycle_ops *reenter_ops;
    int reentered;
    int reenter_ok;
} m3l_probe;

typedef struct m3l_obs {
    lv_lifecycle_event ev[M3L_MAX_EVENTS];
    uint32_t n;
    uint32_t total;
    const lv_lifecycle_ops *reenter_ops;
    int reentered;
    int reenter_ok;
} m3l_obs;

typedef struct m3l_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_kernel_plugin_env env;
    void *state;
    const lv_lifecycle_ops *ops;
    m3l_probe probe;
    m3l_obs obs;
    lv_diag diag;
} m3l_env;

static inline void m3l_check(m3l_result *r, const char *name, int cond,
                             const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m3l_check(m3l_result *r, const char *name, int cond,
                             const char *fmt, ...)
{
    va_list ap;
    if (cond) {
        r->passed++;
        printf("PASS %s\n", name);
        return;
    }
    r->failed++;
    printf("FAIL %s: ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static inline int m3l_finish(const m3l_result *r, const char *probe)
{
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

static inline int m3l_cell_eq(lv_cell_id a, lv_cell_id b)
{
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static inline int m3l_cell_zero(lv_cell_id a)
{
    return a.realm == 0u && a.instance == 0u && a.generation == 0u;
}

static inline lv_err m3l_probe_cb(void *ctx, const lv_cell_id *cell,
                                  lv_lifecycle_pending *out)
{
    m3l_probe *p = (m3l_probe *)ctx;
    (void)cell;
    p->calls++;
    if (p->reenter_ops != NULL) {
        lv_lifecycle_stats st;
        lv_diag d;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        memset(&d, 0, sizeof(d));
        p->reentered += 1;
        if (p->reenter_ops->stats(p->reenter_ops->ctx, &st, &d) == LV_OK) {
            p->reenter_ok += 1;
        }
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = p->bad_struct_size != 0u ? p->bad_struct_size
                                                : (uint32_t)sizeof(*out);
    if (p->override_status != 0) {
        return p->status;
    }
    out->in_flight = p->in_flight;
    out->pending_writes = p->pending_writes;
    out->background = p->background;
    out->pending_end_items = p->pending_end_items;
    out->refs = p->refs;
    return LV_OK;
}

static inline void m3l_observe_cb(void *ctx, const lv_lifecycle_event *event)
{
    m3l_obs *o = (m3l_obs *)ctx;
    o->total++;
    if (o->n < M3L_MAX_EVENTS) {
        o->ev[o->n++] = *event;
    }
    if (o->reenter_ops != NULL) {
        lv_lifecycle_stats st;
        lv_diag d;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        memset(&d, 0, sizeof(d));
        o->reentered += 1;
        if (o->reenter_ops->stats(o->reenter_ops->ctx, &st, &d) == LV_OK) {
            o->reenter_ok += 1;
        }
    }
}

static inline uint32_t m3l_obs_count(const m3l_obs *o, uint32_t kind)
{
    uint32_t i;
    uint32_t c = 0u;
    for (i = 0u; i < o->n; ++i) {
        if (o->ev[i].kind == kind) {
            c += 1u;
        }
    }
    return c;
}

static inline int m3l_obs_seen_before(const m3l_obs *o, uint32_t a, uint32_t b)
{
    uint32_t i;
    uint32_t ia = UINT32_MAX;
    uint32_t ib = UINT32_MAX;
    for (i = 0u; i < o->n; ++i) {
        if (o->ev[i].kind == a && ia == UINT32_MAX) {
            ia = i;
        }
        if (o->ev[i].kind == b && ib == UINT32_MAX) {
            ib = i;
        }
    }
    return ia != UINT32_MAX && ib != UINT32_MAX && ia < ib;
}

static inline void m3l_obs_reset(m3l_obs *o)
{
    memset(o, 0, sizeof(*o));
}

static inline void m3l_probe_reset(m3l_probe *p)
{
    const lv_lifecycle_ops *ro = p->reenter_ops;
    memset(p, 0, sizeof(*p));
    p->reenter_ops = ro;
    p->status = LV_OK;
}

static inline lv_err m3l_start(m3l_env *e, int with_probe, int with_observe)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_lifecycle_config lcfg;
    lv_err err;

    memset(e, 0, sizeof(*e));
    lvmps_diag_clear(&e->diag);
    e->probe.status = LV_OK;
    e->arena_mem = aligned_alloc(64u, M3L_ARENA_BYTES);
    if (e->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_arena_create(e->arena_mem, M3L_ARENA_BYTES, &e->arena);
    if (err != LV_OK) {
        return err;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M3L_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 256u;
    err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M3L_REALM;
    ccfg.max_cells = 64u;
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 64u;
    fcfg.reserved = 8u;
    err = lvmps_fault_log_create(e->arena, &fcfg, &e->faults);
    if (err != LV_OK) {
        return err;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = M3L_DOMAIN;
    gcfg.max_hooks = 4u;
    gcfg.max_tickets = 64u;
    gcfg.required_hook_kinds = 0u;
    err = lvmps_gate_create(&gcfg, &e->gate);
    if (err != LV_OK) {
        return err;
    }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    memset(&e->env, 0, sizeof(e->env));
    e->env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    e->env.struct_size = (uint32_t)sizeof(e->env);
    e->env.arena = e->arena;
    e->env.handles = e->handles;
    e->env.cells = e->cells;
    e->env.gate = e->gate;
    e->env.faults = e->faults;
    e->env.plugin_id = LVMPS_LIFECYCLE_PLUGIN_ID;
    e->env.plugin_id_hash = LVMPS_LIFECYCLE_PLUGIN_ID_HASH;
    e->env.plugin_version = LVMPS_LIFECYCLE_PLUGIN_VERSION;
    err = lvmps_lifecycle_service_create(&e->env, &e->state, &e->ops);
    if (err != LV_OK || e->ops == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.struct_size = (uint32_t)sizeof(lcfg);
    lcfg.arena = e->arena;
    lcfg.cells = e->cells;
    lcfg.gate = e->gate;
    lcfg.faults = e->faults;
    lcfg.probe = with_probe ? m3l_probe_cb : NULL;
    lcfg.probe_ctx = &e->probe;
    lcfg.observe = with_observe ? m3l_observe_cb : NULL;
    lcfg.observe_ctx = &e->obs;
    lcfg.max_tasks = M3L_MAX_TASKS;
    lcfg.max_transfers = M3L_MAX_TRANSFERS;
    lcfg.max_ends = M3L_MAX_ENDS;
    lvmps_diag_clear(&e->diag);
    return e->ops->configure(e->ops->ctx, &lcfg, &e->diag);
}

static inline void m3l_stop(m3l_env *e)
{
    if (e->state != NULL) {
        (void)lvmps_lifecycle_service_destroy(e->state);
        e->state = NULL;
        e->ops = NULL;
    }
    if (e->arena_mem != NULL) {
        free(e->arena_mem);
        e->arena_mem = NULL;
    }
}

static inline lv_err m3l_op(m3l_env *e, lv_op_id *out)
{
    memset(out, 0, sizeof(*out));
    return lvmps_gate_op_id(e->gate, out);
}

/* Create a Cell under parent (or root when parent is all-zero) and move it to
 * READY (run=0) or RUNNING (run=1). */
static inline lv_err m3l_make_cell(m3l_env *e, lv_cell_id parent, int run,
                                   lv_cell_id *out)
{
    lv_cell_spec spec;
    lv_cell_id id;
    lv_err err;

    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 8u;
    spec.quota_units = 128u;
    memset(&id, 0, sizeof(id));
    err = lvmps_cell_core_add(e->cells, &spec, &id);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(e->cells, &id,
                                     (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &id,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK && run != 0) {
        err = lvmps_cell_core_transition(e->cells, &id,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    if (err == LV_OK && out != NULL) {
        *out = id;
    }
    return err;
}

static inline void m3l_spec_init(lv_task_spec *spec, lv_cell_id parent)
{
    memset(spec, 0, sizeof(*spec));
    spec->struct_size = (uint32_t)sizeof(*spec);
    spec->flags = (uint32_t)LV_TASK_FLAG_DYNAMIC_EXPANSION;
    spec->parent = parent;
    spec->plan_version = 1u;
    spec->task_set_id = UINT64_C(0x7A5C);
    spec->quota_source = UINT64_C(0x9001);
    spec->quota_units = 64u;
    spec->max_inflight = 4u;
    spec->mode = (uint32_t)LV_MODE_RESTRICTED;
    spec->allowed_effects = (uint32_t)LV_TASK_EFFECT_STATE;
    spec->on_expiry = (uint32_t)LV_TASK_EXPIRY_CANCEL;
    spec->subject = "subject";
    spec->output_contract = "output";
    spec->goal = "goal";
    spec->completion_criteria = "criteria";
}

static inline lv_err m3l_create_task(m3l_env *e, lv_cell_id parent,
                                     lv_cell_id *out_task, lv_task_info *out)
{
    lv_task_spec spec;
    m3l_spec_init(&spec, parent);
    memset(out_task, 0, sizeof(*out_task));
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&e->diag);
    return e->ops->create_task(e->ops->ctx, &spec, out_task, out, &e->diag);
}

static inline lv_err m3l_stop_req(m3l_env *e, lv_cell_id cell, uint32_t flags,
                                  lv_stop_report *out)
{
    lv_stop_request req;
    lv_op_id op;
    lv_err err;
    memset(&req, 0, sizeof(req));
    err = m3l_op(e, &op);
    if (err != LV_OK) {
        return err;
    }
    req.struct_size = (uint32_t)sizeof(req);
    req.flags = flags;
    req.cell = cell;
    req.op = op;
    req.actor = cell;
    req.reason = LV_REASON_NOT_READY;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&e->diag);
    return e->ops->request_stop(e->ops->ctx, &req, out, &e->diag);
}

static inline lv_err m3l_drain(m3l_env *e, lv_cell_id cell,
                               lv_drain_state *out)
{
    lv_drain_request req;
    lv_op_id op;
    lv_err err;
    memset(&req, 0, sizeof(req));
    err = m3l_op(e, &op);
    if (err != LV_OK) {
        return err;
    }
    req.struct_size = (uint32_t)sizeof(req);
    req.cell = cell;
    req.op = op;
    req.actor = cell;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&e->diag);
    return e->ops->drain(e->ops->ctx, &req, out, &e->diag);
}

static inline lv_err m3l_destroy(m3l_env *e, lv_cell_id cell,
                                 lv_lifecycle_info *out)
{
    lv_destroy_request req;
    lv_op_id op;
    lv_err err;
    memset(&req, 0, sizeof(req));
    err = m3l_op(e, &op);
    if (err != LV_OK) {
        return err;
    }
    req.struct_size = (uint32_t)sizeof(req);
    req.cell = cell;
    req.op = op;
    req.actor = cell;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&e->diag);
    return e->ops->destroy(e->ops->ctx, &req, out, &e->diag);
}

static inline lv_err m3l_fail(m3l_env *e, lv_cell_id cell,
                              lv_lifecycle_info *out)
{
    lv_fail_request req;
    lv_op_id op;
    lv_err err;
    memset(&req, 0, sizeof(req));
    err = m3l_op(e, &op);
    if (err != LV_OK) {
        return err;
    }
    req.struct_size = (uint32_t)sizeof(req);
    req.cell = cell;
    req.op = op;
    req.actor = cell;
    req.reason = LV_REASON_NOT_READY;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&e->diag);
    return e->ops->fail(e->ops->ctx, &req, out, &e->diag);
}

static inline lv_err m3l_get_info(m3l_env *e, lv_cell_id cell,
                                  lv_lifecycle_info *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&e->diag);
    return e->ops->get_info(e->ops->ctx, cell, out, &e->diag);
}

static inline lv_err m3l_activate(m3l_env *e, lv_cell_id cell,
                                  lv_lifecycle_info *out)
{
    lv_lifecycle_activate req;
    lv_op_id op;
    lv_err err;
    memset(&req, 0, sizeof(req));
    err = m3l_op(e, &op);
    if (err != LV_OK) {
        return err;
    }
    req.struct_size = (uint32_t)sizeof(req);
    req.cell = cell;
    req.op = op;
    req.actor = cell;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&e->diag);
    return e->ops->activate(e->ops->ctx, &req, out, &e->diag);
}

static inline int m3l_detail_is(const lv_diag *d, const char *tok)
{
    return d->detail != NULL && strcmp(d->detail, tok) == 0;
}

#endif /* M3_LIFECYCLE_TEST_UTIL_H */

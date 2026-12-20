/* M10 WP-11 task-role test utility (implementation-side tests).
 *
 * Builds on the real M3 lifecycle host stack (arena, handle table, CellCore,
 * fault log, gate, real lifecycle service) and opens a real protocol_system
 * over the same CellCore so a created task Cell can be exercised as a
 * protocol-instance carrier. No mechanism is stubbed.
 *
 * Test-only header (not installed, not part of the public ABI).
 */
#ifndef M10_TASK_ROLES_TEST_UTIL_H
#define M10_TASK_ROLES_TEST_UTIL_H

#include "unit/m3_lifecycle_test_util.h"
#include "internal/protocol/protocol_internal.h"

#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/protocol.h>
#include <lvmps/protocol.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct tr_env {
    m3l_env lc;
    void *proto_state;
    const lv_protocol_system_ops *proto;
    lv_cell_id proto_sys;
    lv_cell_id ctrl;
    uint64_t ctrl_gen;
    uint64_t def_hash;
    lv_protocol_method method;
    lv_protocol_semantics sem;
    lv_protocol_definition def;
} tr_env;

typedef struct tr_hook_ctx {
    int calls;
    int allow;
} tr_hook_ctx;

typedef struct tr_gate_fx {
    lv_gate *gate;
    lv_handle target;
    lv_gate_versions versions;
    tr_hook_ctx hook;
} tr_gate_fx;

static inline lv_cell_id tr_zero(void)
{
    lv_cell_id z;
    memset(&z, 0, sizeof(z));
    return z;
}

static inline lv_err tr_add_cell(tr_env *e, lv_cell_id parent, uint32_t roles,
                                 int run, lv_cell_id *out)
{
    lv_cell_spec spec;
    lv_cell_id id;
    lv_err err;

    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.roles = roles;
    spec.image_ref = UINT64_C(0x7A5C11);
    spec.max_inflight = 8u;
    spec.quota_units = 256u;
    memset(&id, 0, sizeof(id));
    err = lvmps_cell_core_add(e->lc.cells, &spec, &id);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(e->lc.cells, &id,
                                     (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->lc.cells, &id,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK && run != 0) {
        err = lvmps_cell_core_transition(e->lc.cells, &id,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    if (err == LV_OK && out != NULL) {
        *out = id;
    }
    return err;
}

static inline lv_protocol_governance tr_gov(tr_env *e, lv_cell_id actor)
{
    lv_protocol_governance g;

    memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g);
    g.realm = M3L_REALM;
    (void)lvmps_gate_op_id(e->lc.gate, &g.op);
    g.actor = actor;
    g.control_gen = e->ctrl_gen;
    g.controller = e->ctrl;
    g.auth_version = 1u;
    g.mode = (uint32_t)LV_MODE_RESTRICTED;
    return g;
}

static inline lv_err tr_create_instance(tr_env *e, lv_cell_id cell,
                                        lv_protocol_instance_record *out)
{
    lv_protocol_instance_spec sp;
    lv_protocol_governance g;

    memset(&sp, 0, sizeof(sp));
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    g = tr_gov(e, e->ctrl);
    sp.struct_size = (uint32_t)sizeof(sp);
    sp.gov = g;
    sp.realm = M3L_REALM;
    sp.cell = cell;
    sp.protocol_id = e->def.protocol_id;
    sp.protocol_version = 1u;
    sp.content_hash = e->def_hash;
    sp.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    lvmps_diag_clear(&e->lc.diag);
    return e->proto->create_instance(e->proto->ctx, &sp, out, &e->lc.diag);
}

static inline lv_err tr_publish_instance(tr_env *e, uint64_t instance_id,
                                         lv_protocol_instance_record *out)
{
    lv_protocol_governance g;

    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    g = tr_gov(e, e->ctrl);
    lvmps_diag_clear(&e->lc.diag);
    return e->proto->publish_instance(e->proto->ctx, instance_id, &g, out,
                                      &e->lc.diag);
}

static inline lv_err tr_start(tr_env *e, int with_probe, int with_observe)
{
    lv_protocol_system_config pcfg;
    lv_protocol_domain_spec ds;
    lv_protocol_domain_record drec;
    lv_protocol_governance g;
    lv_protocol_record rec;
    lv_err err;

    memset(e, 0, sizeof(*e));
    err = m3l_start(&e->lc, with_probe, with_observe);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_protocol_system_create(&e->proto_state, &e->proto);
    if (err != LV_OK || e->proto == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.struct_size = (uint32_t)sizeof(pcfg);
    pcfg.arena = e->lc.arena;
    pcfg.cells = e->lc.cells;
    pcfg.gate = e->lc.gate;
    pcfg.faults = e->lc.faults;
    pcfg.max_definitions = 32u;
    pcfg.max_instances = 32u;
    pcfg.max_groups = 8u;
    pcfg.max_implementations = 8u;
    pcfg.max_domains = 4u;
    lvmps_diag_clear(&e->lc.diag);
    err = e->proto->configure(e->proto->ctx, &pcfg, &e->lc.diag);
    if (err != LV_OK) {
        return err;
    }
    err = tr_add_cell(e, tr_zero(), (uint32_t)LVMPS_ROLE_META_PROTOCOL, 1,
                      &e->ctrl);
    if (err != LV_OK) {
        return err;
    }
    err = tr_add_cell(e, tr_zero(), (uint32_t)LVMPS_ROLE_PROTOCOL_SYSTEM, 1,
                      &e->proto_sys);
    if (err != LV_OK) {
        return err;
    }
    memset(&ds, 0, sizeof(ds));
    memset(&drec, 0, sizeof(drec));
    ds.struct_size = (uint32_t)sizeof(ds);
    ds.flags = (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
    ds.realm = M3L_REALM;
    ds.domain_name = "m10.task.roles.domain";
    ds.system_cell = e->proto_sys;
    ds.controller = e->ctrl;
    ds.control_gen = 1u;
    drec.struct_size = (uint32_t)sizeof(drec);
    err = e->proto->register_domain(e->proto->ctx, &ds, &drec, &e->lc.diag);
    if (err != LV_OK) {
        return err;
    }
    e->ctrl_gen = 1u;

    memset(&e->method, 0, sizeof(e->method));
    e->method.name = "ping";
    e->method.signature = "ping(bytes)->bytes";
    e->method.effect_kind = (uint32_t)LV_PROTOCOL_EFFECT_NONE;
    memset(&e->sem, 0, sizeof(e->sem));
    e->sem.applicable_scope = "m10 realm";
    e->sem.io = "bytes in; bytes out";
    e->sem.pre_post = "caller authorized; success means returned";
    e->sem.timing = "idempotent by op id";
    e->sem.effects = "none";
    e->sem.ownership = "borrow during call";
    e->sem.observation = "re-observe on failure";
    memset(&e->def, 0, sizeof(e->def));
    e->def.struct_size = (uint32_t)sizeof(e->def);
    e->def.definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    e->def.encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1;
    e->def.protocol_id = "m10.task.roles.p1";
    e->def.protocol_version = 1u;
    e->def.major = 1u;
    e->def.minor = 0u;
    e->def.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    e->def.method_count = 1u;
    e->def.methods = &e->method;
    e->def.semantics = e->sem;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    g = tr_gov(e, e->ctrl);
    lvmps_diag_clear(&e->lc.diag);
    err = e->proto->register_definition(e->proto->ctx, &e->def, &g, &rec,
                                        &e->lc.diag);
    if (err != LV_OK) {
        return err;
    }
    e->def_hash = rec.content_hash;
    return LV_OK;
}

static inline void tr_stop(tr_env *e)
{
    if (e->proto_state != NULL) {
        lvmps_protocol_system_destroy(e->proto_state);
        e->proto_state = NULL;
        e->proto = NULL;
    }
    m3l_stop(&e->lc);
}

static inline void tr_spec_init(lv_task_spec *spec, lv_cell_id parent)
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
    spec->roles = 0u;
}

static inline lv_err tr_create_task(tr_env *e, const lv_task_spec *spec,
                                    lv_cell_id *out_task,
                                    lv_task_info *out_info)
{
    memset(out_task, 0, sizeof(*out_task));
    if (out_info != NULL) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->struct_size = (uint32_t)sizeof(*out_info);
    }
    lvmps_diag_clear(&e->lc.diag);
    return e->lc.ops->create_task(e->lc.ops->ctx, spec, out_task, out_info,
                                  &e->lc.diag);
}

static inline lv_err tr_get_task(tr_env *e, lv_cell_id task,
                                 lv_task_info *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&e->lc.diag);
    return e->lc.ops->get_task(e->lc.ops->ctx, task, out, &e->lc.diag);
}

static inline lv_err tr_get_info(tr_env *e, lv_cell_id cell,
                                 lv_lifecycle_info *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&e->lc.diag);
    return e->lc.ops->get_info(e->lc.ops->ctx, cell, out, &e->lc.diag);
}

static inline int tr_cell_roles(tr_env *e, lv_cell_id cell, uint32_t *out)
{
    lv_cell_info ci;
    memset(&ci, 0, sizeof(ci));
    if (lvmps_cell_core_get(e->lc.cells, &cell, &ci) != LV_OK) {
        return 0;
    }
    *out = ci.roles;
    return 1;
}

static inline uint32_t tr_child_count(tr_env *e, lv_cell_id parent)
{
    lv_cell_info ci;
    memset(&ci, 0, sizeof(ci));
    if (lvmps_cell_core_get(e->lc.cells, &parent, &ci) != LV_OK) {
        return UINT32_MAX;
    }
    return ci.children;
}

static inline lv_err tr_stats(tr_env *e, lv_lifecycle_stats *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return e->lc.ops->stats(e->lc.ops->ctx, out, &e->lc.diag);
}

static inline lv_err tr_proto_stats(tr_env *e, lv_protocol_system_stats *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&e->lc.diag);
    return e->proto->stats(e->proto->ctx, out, &e->lc.diag);
}

static inline lv_err tr_hook_eval(void *ctx, const lv_gate_request *req,
                                  lv_hook_decision *out)
{
    tr_hook_ctx *h = (tr_hook_ctx *)ctx;
    (void)req;
    h->calls += 1;
    out->verdict = h->allow != 0 ? LV_TRI_LEGAL : LV_TRI_PROBLEM;
    out->status = LV_OK;
    out->reason = h->allow != 0 ? LV_REASON_NONE : LV_REASON_OUT_OF_SCOPE;
    return LV_OK;
}

static inline lv_err tr_target_count(void *ctx, const lv_ticket *ticket,
                                     const lv_gate_request *req,
                                     lv_finish_report *report)
{
    int *calls = (int *)ctx;
    (void)ticket;
    (void)req;
    *calls += 1;
    report->outcome = (uint32_t)LV_FINISH_PERFORMED;
    report->target_status = LV_OK;
    return LV_OK;
}

/* Create a separate real gate over the same cells/handles/faults. When
 * with_hook is 0 and require_auth is 1 the gate has no AUTH hook and must
 * fail closed. */
static inline lv_err tr_gate_fx_init(tr_env *e, tr_gate_fx *g, int with_hook,
                                     int require_auth)
{
    lv_gate_config cfg;
    lv_handle_spec hs;
    lv_gate_hook h;
    lv_err err;

    memset(g, 0, sizeof(*g));
    memset(&hs, 0, sizeof(hs));
    hs.owner = e->ctrl;
    hs.type = 0x22u;
    hs.mode = (uint32_t)LV_MODE_RESTRICTED;
    err = lvmps_handle_issue(e->lc.handles, &hs, &g->target);
    if (err != LV_OK) {
        return err;
    }
    memset(&g->versions, 0, sizeof(g->versions));
    g->versions.view_epoch = 1u;
    g->versions.service_gen = 2u;
    g->versions.binding_gen = 3u;
    g->versions.task_gen = 4u;
    g->versions.type_version = 5u;
    g->versions.auth_version = 6u;
    g->versions.constraint_version = 7u;
    g->versions.disposal_version = 8u;
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = e->lc.arena;
    cfg.handles = e->lc.handles;
    cfg.cells = e->lc.cells;
    cfg.faults = e->lc.faults;
    cfg.issuance_domain = M3L_DOMAIN;
    cfg.max_hooks = 4u;
    cfg.max_tickets = 32u;
    cfg.required_hook_kinds = require_auth != 0
                                  ? (uint32_t)LV_GATE_REQUIRE_AUTH
                                  : 0u;
    cfg.flags = 0u;
    cfg.fault_observer = NULL;
    err = lvmps_gate_create(&cfg, &g->gate);
    if (err != LV_OK) {
        return err;
    }
    if (with_hook != 0) {
        memset(&h, 0, sizeof(h));
        h.api_version = LVMPS_GATE_HOOK_API_VERSION;
        h.kind = (uint32_t)LV_GATE_HOOK_AUTH;
        h.path_class = (uint32_t)LV_HOOK_PATH_FAST;
        h.flags = 0u;
        h.id = "m10.task.roles.auth";
        h.id_hash = lvmps_fnv1a64(h.id, strlen(h.id));
        h.version = 1u;
        h.reserved = 0u;
        h.ctx = &g->hook;
        h.evaluate = tr_hook_eval;
        err = lvmps_gate_add_hook(g->gate, &h, NULL);
        if (err != LV_OK) {
            return err;
        }
    }
    return LV_OK;
}

static inline lv_err tr_gate_bind_cell(tr_gate_fx *g, lv_cell_id cell)
{
    lv_cell_id c = cell;
    return lvmps_gate_set_versions(g->gate, &c, &g->versions, NULL);
}

static inline lv_err tr_gate_call(tr_gate_fx *g, lv_cell_id actor,
                                  int *out_called, lv_diag *diag)
{
    lv_gate_request req;
    lv_finish_report rep;
    lv_mono_time now;
    lv_err err;

    memset(&req, 0, sizeof(req));
    memset(&rep, 0, sizeof(rep));
    *out_called = 0;
    err = lvmps_gate_op_id(g->gate, &req.op);
    if (err != LV_OK) {
        return err;
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        return LV_E_INTERNAL;
    }
    now.ns += 60000000000ULL;
    req.actor = actor;
    req.target = g->target;
    req.target_type = 0u;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    req.effect_kind = (uint32_t)LV_EFFECT_NONE;
    req.reserved_units = 1u;
    req.versions = g->versions;
    req.deadline = now;
    req.disposal_ref = 0u;
    req.flags = 0u;
    req.reserved = 0u;
    lvmps_diag_clear(diag);
    return lvmps_gate_invoke(g->gate, &req, tr_target_count, out_called, &rep,
                             diag);
}

#endif /* M10_TASK_ROLES_TEST_UTIL_H */

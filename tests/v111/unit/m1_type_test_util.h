/* M1.B type-system test utility (implementation-side tests).
 *
 * Builds a real minimal host (arena, handle table, CellCore, fault log, judge,
 * gate) and starts the real type-system / base-checkers / base-types plugin
 * implementations through their host-exported wrappers (the same entry points
 * the kplug .so wrappers call). The CIC decider is the real lvcic-model
 * decider bound to the judge as LV_JUDGE_TYPE. Tests exercise the public
 * lv_type_system_ops / lv_base_type_catalog / lv_type_system_ops CHECK hook
 * behaviour through the real gate; no mechanism is stubbed.
 */
#ifndef M1_TYPE_TEST_UTIL_H
#define M1_TYPE_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/type.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/type.h>

#include "cic/cic.h"
#include "internal/type/type_internal.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define M1TY_REALM UINT64_C(0x4D315459)
#define M1TY_DOMAIN UINT64_C(0x4D315459)
#define M1TY_ARENA_BYTES (8u * 1024u * 1024u)
#define M1TY_WS_BYTES 49152u
#define M1TY_MODEL_BYTES 16384u

typedef struct m1ty_result {
    int passed;
    int failed;
} m1ty_result;

static inline void m1ty_check(m1ty_result *r, const char *name, int cond,
                              const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m1ty_check(m1ty_result *r, const char *name, int cond,
                              const char *fmt, ...) {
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

static inline int m1ty_finish(const m1ty_result *r, const char *probe) {
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

typedef struct m1ty_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_judge *judge;
    lv_gate *gate;
    unsigned char decider_ws[M1TY_WS_BYTES] __attribute__((aligned(16)));
    lv_cic_decider decider;
    int decider_ready;
    void *ts_state;
    const lv_type_system_ops *ts;
    void *bc_state;
    const lv_base_checkers_ops *bc;
    void *bt_state;
    const lv_base_types_ops *bt;
    lv_kernel_plugin_env env;
    lv_diag diag;
} m1ty_env;

static inline void m1ty_env_zero(m1ty_env *e) {
    memset(e, 0, sizeof(*e));
    lvmps_diag_clear(&e->diag);
}

/* Build host objects and start the type system. with_base installs the base
 * checker/type root and seals; gate_required_check sets the gate's
 * required-hook kind CHECK (the type system always registers its fast CHECK
 * hook). Returns the first error. */
static inline lv_err m1ty_env_start(m1ty_env *e, int with_base,
                                    int gate_required_check) {
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_cic_decider_config dcfg;
    lv_err err;

    m1ty_env_zero(e);
    e->arena_mem = aligned_alloc(64u, M1TY_ARENA_BYTES);
    if (e->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_arena_create(e->arena_mem, M1TY_ARENA_BYTES, &e->arena);
    if (err != LV_OK) {
        return err;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M1TY_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 512u;
    err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M1TY_REALM;
    ccfg.max_cells = 64u;
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 128u;
    fcfg.reserved = 16u;
    err = lvmps_fault_log_create(e->arena, &fcfg, &e->faults);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_judge_create(e->arena, &e->judge);
    if (err != LV_OK) {
        return err;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = M1TY_DOMAIN;
    gcfg.max_hooks = 8u;
    gcfg.max_tickets = 64u;
    gcfg.required_hook_kinds = gate_required_check
                                   ? (uint32_t)LV_GATE_REQUIRE_CHECK
                                   : 0u;
    gcfg.flags = 0u;
    err = lvmps_gate_create(&gcfg, &e->gate);
    if (err != LV_OK) {
        return err;
    }

    memset(&dcfg, 0, sizeof(dcfg));
    dcfg.api_version = LVCIC_DECIDER_API_VERSION;
    dcfg.judge_kind = (uint32_t)LV_JUDGE_TYPE;
    lvcic_limits_default(&dcfg.limits);
    dcfg.workspace = e->decider_ws;
    dcfg.workspace_bytes = sizeof(e->decider_ws);
    err = lvmps_cic_decider_init(&e->decider, &dcfg, &e->diag);
    if (err != LV_OK) {
        return err;
    }
    e->decider_ready = 1;
    err = lvmps_judge_bind(e->judge, lvmps_cic_decider_view(&e->decider),
                           &e->diag);
    if (err != LV_OK) {
        return err;
    }

    memset(&e->env, 0, sizeof(e->env));
    e->env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    e->env.struct_size = (uint32_t)sizeof(e->env);
    e->env.arena = e->arena;
    e->env.handles = e->handles;
    e->env.cells = e->cells;
    e->env.gate = e->gate;
    e->env.faults = e->faults;
    e->env.judge = e->judge;
    e->env.plugin_id = LVMPS_TYPE_PLUGIN_ID;
    e->env.plugin_id_hash = LVMPS_TYPE_PLUGIN_ID_HASH;
    e->env.plugin_version = LVMPS_TYPE_PLUGIN_VERSION;

    err = lvmps_type_plugin_init(&e->env, &e->ts_state, &e->ts);
    if (err != LV_OK || e->ts == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    if (with_base) {
        err = lvmps_base_checkers_plugin_init(&e->env, &e->bc_state, &e->bc);
        if (err != LV_OK) {
            return err;
        }
        err = lvmps_base_types_plugin_init(&e->env, &e->bt_state, &e->bt);
        if (err != LV_OK) {
            return err;
        }
        err = e->bc->install(e->bc->ctx, e->ts, &e->diag);
        if (err != LV_OK) {
            return err;
        }
        err = e->bt->install(e->bt->ctx, e->ts, &e->diag);
        if (err != LV_OK) {
            return err;
        }
        err = e->ts->seal(e->ts->ctx, &e->diag);
        if (err != LV_OK) {
            return err;
        }
    }
    return LV_OK;
}

static inline void m1ty_env_stop(m1ty_env *e) {
    if (e->bt_state != NULL) {
        (void)lvmps_base_types_plugin_fini(e->bt_state);
        e->bt_state = NULL;
    }
    if (e->bc_state != NULL) {
        (void)lvmps_base_checkers_plugin_fini(e->bc_state);
        e->bc_state = NULL;
    }
    if (e->ts_state != NULL) {
        (void)lvmps_type_plugin_fini(e->ts_state);
        e->ts_state = NULL;
        e->ts = NULL;
    }
    if (e->decider_ready != 0) {
        lvmps_cic_decider_fini(&e->decider);
        e->decider_ready = 0;
    }
    if (e->arena_mem != NULL) {
        free(e->arena_mem);
        e->arena_mem = NULL;
    }
}

/* ---------------------------------------------------- checker callbacks */

typedef struct m1ty_obs {
    int calls;
    uint64_t type_id;
    uint64_t type_version;
    uint64_t content_hash;
    uint64_t budget_steps;
    uint64_t budget_bytes;
    uint32_t budget_depth;
    uint32_t mode;
} m1ty_obs;

static inline lv_err m1ty_make_verdict(lv_verdict *out, lv_tri tri,
                                       lv_reason reason, lv_err status) {
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = tri;
    out->status = status;
    out->reason = reason;
    return status;
}

static inline lv_err m1ty_check_legal(void *ctx, const lv_checker_query *q,
                                      lv_verdict *out) {
    m1ty_obs *o = (m1ty_obs *)ctx;
    if (o != NULL) {
        o->calls++;
        if (q != NULL) {
            o->type_id = q->type_id;
            o->type_version = q->type_version;
            o->content_hash = q->content_hash;
            o->budget_steps = q->budget.steps;
            o->budget_bytes = q->budget.bytes;
            o->budget_depth = q->budget.depth;
            o->mode = q->mode;
        }
    }
    return m1ty_make_verdict(out, LV_TRI_LEGAL, LV_REASON_NONE, LV_OK);
}

static inline lv_err m1ty_check_problem(void *ctx, const lv_checker_query *q,
                                        lv_verdict *out) {
    if (ctx != NULL) {
        ((m1ty_obs *)ctx)->calls++;
    }
    (void)q;
    return m1ty_make_verdict(out, LV_TRI_PROBLEM, LV_REASON_OUT_OF_SCOPE,
                             LV_OK);
}

static inline lv_err m1ty_check_undecidable(void *ctx,
                                            const lv_checker_query *q,
                                            lv_verdict *out) {
    if (ctx != NULL) {
        ((m1ty_obs *)ctx)->calls++;
    }
    (void)q;
    return m1ty_make_verdict(out, LV_TRI_UNDECIDABLE, LV_REASON_UNDECIDABLE,
                             LV_OK);
}

static inline lv_err m1ty_check_budget(void *ctx, const lv_checker_query *q,
                                       lv_verdict *out) {
    if (ctx != NULL) {
        ((m1ty_obs *)ctx)->calls++;
    }
    (void)q;
    return m1ty_make_verdict(out, LV_TRI_UNDECIDABLE,
                             LV_REASON_BUDGET_EXHAUSTED, LV_OK);
}

static inline lv_err m1ty_check_error(void *ctx, const lv_checker_query *q,
                                      lv_verdict *out) {
    if (ctx != NULL) {
        ((m1ty_obs *)ctx)->calls++;
    }
    (void)q;
    (void)m1ty_make_verdict(out, LV_TRI_LEGAL, LV_REASON_CHECKER_FAILED,
                            LV_E_INTERNAL);
    return LV_E_INTERNAL;
}

static inline lv_err m1ty_check_invalid(void *ctx, const lv_checker_query *q,
                                        lv_verdict *out) {
    if (ctx != NULL) {
        ((m1ty_obs *)ctx)->calls++;
    }
    (void)q;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = (lv_tri)99;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

/* ------------------------------------------------- user pair registration */

typedef struct m1ty_pair {
    lv_type_record type;
    lv_checker_record checker;
    char checker_id[64];
    char type_name[64];
    uint64_t type_id;
    uint32_t handle_tag;
} m1ty_pair;

static inline lv_err m1ty_build_minimal_model(const char *scope,
                                              uint8_t *bytes, size_t cap,
                                              size_t *out_len,
                                              uint64_t *out_hash) {
    static lv_cic_model model;
    lv_err err;
    size_t len = 0u;
    uint64_t hash = 0u;
    lvcic_model_reset(&model);
    err = lvcic_model_build_minimal(&model, scope, "none", "none");
    if (err != LV_OK) {
        return err;
    }
    err = lvcic_model_encode(&model, bytes, cap, &len);
    if (err != LV_OK || len == 0u) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    err = lvcic_model_hash(&model, &hash);
    if (err != LV_OK || hash == 0u || hash != lvmps_fnv1a64(bytes, len)) {
        return LV_E_INTERNAL;
    }
    *out_len = len;
    *out_hash = hash;
    return LV_OK;
}

static inline void m1ty_fill_type_registration(lv_type_registration *reg,
                                               uint64_t type_id,
                                               uint32_t tag,
                                               const char *name,
                                               const char *checker_id,
                                               uint64_t checker_hash,
                                               uint32_t checker_version,
                                               const uint8_t *model,
                                               size_t model_len,
                                               uint64_t model_hash,
                                               const char *summary,
                                               const char *residual_note,
                                               uint64_t member_id,
                                               uint64_t member_version) {
    static const char *const ctor_names[] = {"construct"};
    static const char *const field_names[] = {"field"};
    static const char *const proto_names[] = {"protocol"};
    static const char *const eff_names[] = {"effect"};
    static const char *const owner_rules[] = {"transfer by explicit owner grant"};
    static const char *const end_rules[] = {"release on END"};
    static const char *const owners[] = {"resource owner"};
    static lv_type_ref member;
    static lv_type_composition comp;
    static lv_type_ownership own;
    static lv_model_scope scope;
    static lv_checker_ref cref;

    memset(reg, 0, sizeof(*reg));
    memset(&comp, 0, sizeof(comp));
    memset(&own, 0, sizeof(own));
    memset(&scope, 0, sizeof(scope));
    memset(&cref, 0, sizeof(cref));
    memset(&member, 0, sizeof(member));

    reg->struct_size = (uint32_t)sizeof(*reg);
    reg->origin = (uint32_t)LV_TYPE_ORIGIN_USER;
    reg->flags = 0u;
    reg->handle_type_tag = tag;
    reg->type_id = type_id;
    reg->type_version = 1u;
    reg->type_id_name = name;

    reg->model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    reg->model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
    reg->model.bytes = model;
    reg->model.len = model_len;
    reg->model.content_hash = model_hash;

    scope.summary = summary != NULL ? summary : "m1 type test model";
    scope.residual_note = residual_note != NULL
                              ? residual_note
                              : "behavioral correctness is not modeled";
    scope.flags = 0u;
    scope.reserved = 0u;
    reg->scope = scope;

    cref.checker_id = checker_id;
    cref.checker_id_hash = checker_hash;
    cref.checker_version = checker_version;
    cref.flags = 0u;
    reg->checker = cref;

    member.type_id = member_id;
    member.type_version = member_version;
    member.role = (uint32_t)LV_TYPE_MEMBER_COMPONENT;
    member.flags = 0u;
    comp.constructors = ctor_names;
    comp.constructor_count = 1u;
    comp.fields = field_names;
    comp.field_count = 1u;
    comp.protocols = proto_names;
    comp.protocol_count = 1u;
    comp.effect_specs = eff_names;
    comp.effect_spec_count = 1u;
    comp.members = &member;
    comp.member_count = 1u;
    comp.flags = 0u;
    comp.reserved = 0u;
    reg->composition = comp;

    own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
                     LV_OWNERSHIP_DIM_LIFECYCLE;
    own.flags = 0u;
    own.default_owner = "resource owner";
    own.transfer_rules = owner_rules;
    own.transfer_rule_count = 1u;
    own.end_actions = end_rules;
    own.end_action_count = 1u;
    own.obligations = owners;
    own.obligation_count = 1u;
    own.derivation_rules = NULL;
    own.derivation_rule_count = 0u;
    reg->ownership = own;
    reg->reserved = 0u;
    reg->reserved2 = 0u;
}

/* Register a rooted USER checker (depends on the base.memory root checker)
 * bound to type_id/v1, then a valid USER type with a minimal CIC model. */
static inline lv_err m1ty_add_pair(m1ty_env *e, uint64_t type_id,
                                   uint32_t tag, const char *tag_name,
                                   lv_err (*check)(void *,
                                                   const lv_checker_query *,
                                                   lv_verdict *),
                                   void *check_ctx, m1ty_pair *out) {
    lv_checker_ops ops;
    lv_checker_dep dep;
    lv_checker_registration creg;
    lv_type_registration treg;
    lv_type_record base_rec;
    uint8_t model[M1TY_MODEL_BYTES];
    size_t model_len = 0u;
    uint64_t model_hash = 0u;
    lv_err err;
    char scope[96];

    memset(out, 0, sizeof(*out));
    out->type_id = type_id;
    out->handle_tag = tag;
    (void)snprintf(out->checker_id, sizeof(out->checker_id),
                   "user.m1ty.checker.%s", tag_name != NULL ? tag_name : "x");
    (void)snprintf(out->type_name, sizeof(out->type_name),
                   "user.m1ty.type.%s", tag_name != NULL ? tag_name : "x");
    (void)snprintf(scope, sizeof(scope), "user.m1ty.%s",
                   tag_name != NULL ? tag_name : "x");

    memset(&base_rec, 0, sizeof(base_rec));
    base_rec.struct_size = (uint32_t)sizeof(base_rec);
    err = e->ts->get_type(e->ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &base_rec,
                          &e->diag);
    if (err != LV_OK) {
        return err;
    }
    if (base_rec.checker.checker_id == NULL ||
        base_rec.checker.checker_id_hash == 0u ||
        base_rec.checker.checker_version == 0u) {
        return LV_E_NOT_READY;
    }
    memset(&dep, 0, sizeof(dep));
    dep.checker_id = base_rec.checker.checker_id;
    dep.checker_id_hash = base_rec.checker.checker_id_hash;
    dep.min_version = base_rec.checker.checker_version;
    dep.reserved = 0u;

    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = (uint32_t)LV_CHECKER_FAST;
    ops.version = 1u;
    ops.flags = 0u;
    ops.checker_id = out->checker_id;
    ops.checker_id_hash =
        lvmps_fnv1a64(out->checker_id, strlen(out->checker_id));
    ops.type_id = type_id;
    ops.type_version = 1u;
    ops.content_hash =
        lvmps_fnv1a64(out->type_name, strlen(out->type_name)) ^
        UINT64_C(0x5A5A5A5A);
    if (ops.content_hash == 0u) {
        ops.content_hash = 1u;
    }
    ops.budget.steps = 200000u;
    ops.budget.bytes = 65536u;
    ops.budget.depth = 16u;
    ops.budget.reserved = 0u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.reserved = 0u;
    ops.ctx = check_ctx;
    ops.check = check != NULL ? check : m1ty_check_legal;

    memset(&creg, 0, sizeof(creg));
    creg.struct_size = (uint32_t)sizeof(creg);
    creg.origin = (uint32_t)LV_TYPE_ORIGIN_USER;
    creg.flags = 0u;
    creg.reserved = 0u;
    creg.ops = &ops;
    out->checker.struct_size = (uint32_t)sizeof(out->checker);
    err = e->ts->register_checker(e->ts->ctx, &creg, &out->checker, &e->diag);
    if (err != LV_OK) {
        return err;
    }

    err = m1ty_build_minimal_model(scope, model, sizeof(model), &model_len,
                                   &model_hash);
    if (err != LV_OK) {
        return err;
    }
    m1ty_fill_type_registration(&treg, type_id, tag, out->type_name,
                                out->checker_id,
                                out->checker.checker_id_hash, 1u, model,
                                model_len, model_hash, NULL, NULL,
                                LV_BASE_TYPE_MEMORY, 1u);
    out->type.struct_size = (uint32_t)sizeof(out->type);
    return e->ts->register_type(e->ts->ctx, &treg, &out->type, &e->diag);
}

/* ------------------------------------------------------------ gate tasks */

typedef struct m1ty_task {
    lv_cell_id cell;
    lv_gate_versions versions;
} m1ty_task;

typedef struct m1ty_target_obs {
    int calls;
    int effects;
} m1ty_target_obs;

static inline lv_err m1ty_target_count(void *ctx, const lv_ticket *ticket,
                                       const lv_gate_request *request,
                                       lv_finish_report *report) {
    m1ty_target_obs *o = (m1ty_target_obs *)ctx;
    (void)ticket;
    (void)request;
    if (o == NULL || report == NULL) {
        return LV_E_INTERNAL;
    }
    o->calls++;
    report->outcome = (uint32_t)LV_FINISH_PERFORMED;
    report->target_status = LV_OK;
    o->effects++;
    return LV_OK;
}

static inline lv_err m1ty_make_task(m1ty_env *e, uint64_t quota_units,
                                    uint32_t max_inflight,
                                    uint64_t type_version, m1ty_task *out) {
    lv_cell_spec spec;
    lv_gate_versions gv;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.parent = (lv_cell_id){0u, 0u, 0u};
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.quota_units = quota_units;
    spec.max_inflight = max_inflight;
    err = lvmps_cell_core_add(e->cells, &spec, &out->cell);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(e->cells, &out->cell,
                                     (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &out->cell,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &out->cell,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    if (err != LV_OK) {
        return err;
    }
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = 1u;
    gv.service_gen = 1u;
    gv.binding_gen = 1u;
    gv.task_gen = 1u;
    gv.type_version = type_version;
    gv.auth_version = 0u;
    gv.constraint_version = 0u;
    gv.disposal_version = 0u;
    err = lvmps_gate_set_versions(e->gate, &out->cell, &gv, &e->diag);
    if (err != LV_OK) {
        return err;
    }
    out->versions = gv;
    return LV_OK;
}

static inline lv_err m1ty_fill_request(m1ty_env *e, const m1ty_task *task,
                                       uint32_t target_tag,
                                       lv_gate_request *req) {
    lv_handle target;
    lv_handle_spec hspec;
    lv_mono_time now;
    lv_err err;
    memset(&hspec, 0, sizeof(hspec));
    hspec.owner = task->cell;
    hspec.type = target_tag;
    hspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    err = lvmps_handle_issue(e->handles, &hspec, &target);
    if (err != LV_OK) {
        return err;
    }
    memset(req, 0, sizeof(*req));
    err = lvmps_gate_op_id(e->gate, &req->op);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_clock_mono(&now);
    if (err != LV_OK) {
        return err;
    }
    req->actor = task->cell;
    req->target = target;
    req->target_type = target_tag;
    req->mode = (uint32_t)LV_MODE_RESTRICTED;
    req->effect_kind = (uint32_t)LV_EFFECT_NONE;
    req->reserved_units = 0u;
    req->versions = task->versions;
    req->deadline.ns = now.ns + UINT64_C(60000000000);
    req->deadline.boot_generation = now.boot_generation;
    req->flags = 0u;
    req->reserved = 0u;
    return LV_OK;
}


/* Build a minimal model with an ill-typed obligation (decl P : Sort 0;
 * obligation P : P) so the CIC type judge reports PROBLEM. */
static inline lv_err m1ty_build_bad_obligation_model(uint8_t *bytes,
                                                     size_t cap,
                                                     size_t *out_len,
                                                     uint64_t *out_hash) {
    static lv_cic_model model;
    uint32_t sort0 = 0u;
    uint32_t decl = 0u;
    uint32_t prop = 0u;
    size_t len = 0u;
    lv_err err;
    lvcic_model_reset(&model);
    err = lvcic_model_set_meta(&model, "m1ty bad obligation", "none", "none");
    if (err != LV_OK) {
        return err;
    }
    err = lvcic_term_sort(&model, 0u, &sort0);
    if (err != LV_OK) {
        return err;
    }
    err = lvcic_model_add_decl(&model, 0u, sort0, LVCIC_MODEL_NONE, &decl);
    if (err != LV_OK) {
        return err;
    }
    err = lvcic_term_const(&model, decl, &prop);
    if (err != LV_OK) {
        return err;
    }
    err = lvcic_model_add_obligation(&model, prop, prop, NULL);
    if (err != LV_OK) {
        return err;
    }
    err = lvcic_model_encode(&model, bytes, cap, &len);
    if (err != LV_OK || len == 0u) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    *out_hash = lvmps_fnv1a64(bytes, len);
    if (*out_hash == 0u) {
        *out_hash = 1u;
    }
    *out_len = len;
    return LV_OK;
}

/* Build a minimal model whose second declaration has a nested Pi type of the
 * given depth (depth + 2 terms) so the CIC depth budget is exercised. */
static inline lv_err m1ty_build_deep_model(uint8_t *bytes, size_t cap,
                                           uint32_t depth, size_t *out_len,
                                           uint64_t *out_hash) {
    static lv_cic_model model;
    uint32_t sort0 = 0u;
    uint32_t prev = 0u;
    uint32_t node = 0u;
    uint32_t decl = 0u;
    uint32_t i;
    size_t len = 0u;
    lv_err err;
    if (depth == 0u || depth > 200u) {
        return LV_E_INTERNAL;
    }
    lvcic_model_reset(&model);
    err = lvcic_model_set_meta(&model, "m1ty deep model", "none", "none");
    if (err != LV_OK) {
        return err;
    }
    err = lvcic_term_sort(&model, 0u, &sort0);
    if (err != LV_OK) {
        return err;
    }
    err = lvcic_model_add_decl(&model, 0u, sort0, LVCIC_MODEL_NONE, &decl);
    if (err != LV_OK) {
        return err;
    }
    prev = sort0;
    for (i = 0u; i < depth; ++i) {
        err = lvcic_term_pi(&model, sort0, prev, &node);
        if (err != LV_OK) {
            return err;
        }
        prev = node;
    }
    err = lvcic_model_add_decl(&model, 0u, prev, LVCIC_MODEL_NONE, &decl);
    if (err != LV_OK) {
        return err;
    }
    err = lvcic_model_encode(&model, bytes, cap, &len);
    if (err != LV_OK || len == 0u) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    *out_hash = lvmps_fnv1a64(bytes, len);
    if (*out_hash == 0u) {
        *out_hash = 1u;
    }
    *out_len = len;
    return LV_OK;
}

/* Register a dedicated USER checker bound to type_id/v1 (depends on the
 * base.memory root checker) and then a USER type with the supplied canonical
 * model bytes. Used to exercise CIC verdict/error mapping at registration. */
static inline lv_err m1ty_add_custom_type(m1ty_env *e, uint64_t type_id,
                                          uint32_t tag, const char *tag_name,
                                          const uint8_t *model,
                                          size_t model_len,
                                          uint64_t model_hash,
                                          lv_type_record *out) {
    lv_checker_ops ops;
    lv_checker_dep dep;
    lv_checker_registration creg;
    lv_type_registration treg;
    lv_type_record base_rec;
    lv_checker_record ckrec;
    char checker_id[64];
    char type_name[64];
    char summary[96];
    lv_err err;

    memset(out, 0, sizeof(*out));
    (void)snprintf(checker_id, sizeof(checker_id), "user.m1ty.checker.%s",
                   tag_name != NULL ? tag_name : "c");
    (void)snprintf(type_name, sizeof(type_name), "user.m1ty.type.%s",
                   tag_name != NULL ? tag_name : "c");
    (void)snprintf(summary, sizeof(summary), "m1ty custom model %s",
                   tag_name != NULL ? tag_name : "c");
    memset(&base_rec, 0, sizeof(base_rec));
    base_rec.struct_size = (uint32_t)sizeof(base_rec);
    err = e->ts->get_type(e->ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &base_rec,
                          &e->diag);
    if (err != LV_OK) {
        return err;
    }
    memset(&dep, 0, sizeof(dep));
    dep.checker_id = base_rec.checker.checker_id;
    dep.checker_id_hash = base_rec.checker.checker_id_hash;
    dep.min_version = base_rec.checker.checker_version;

    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = (uint32_t)LV_CHECKER_FAST;
    ops.version = 1u;
    ops.checker_id = checker_id;
    ops.checker_id_hash = lvmps_fnv1a64(checker_id, strlen(checker_id));
    ops.type_id = type_id;
    ops.type_version = 1u;
    ops.content_hash = lvmps_fnv1a64(type_name, strlen(type_name)) ^
                       UINT64_C(0x11223344);
    if (ops.content_hash == 0u) {
        ops.content_hash = 1u;
    }
    ops.budget.steps = 200000u;
    ops.budget.bytes = 65536u;
    ops.budget.depth = 16u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.check = m1ty_check_legal;

    memset(&creg, 0, sizeof(creg));
    creg.struct_size = (uint32_t)sizeof(creg);
    creg.origin = (uint32_t)LV_TYPE_ORIGIN_USER;
    creg.ops = &ops;
    memset(&ckrec, 0, sizeof(ckrec));
    ckrec.struct_size = (uint32_t)sizeof(ckrec);
    err = e->ts->register_checker(e->ts->ctx, &creg, &ckrec, &e->diag);
    if (err != LV_OK) {
        return err;
    }
    m1ty_fill_type_registration(&treg, type_id, tag, type_name, checker_id,
                                ckrec.checker_id_hash, 1u, model, model_len,
                                model_hash, summary, NULL,
                                LV_BASE_TYPE_MEMORY, 1u);
    out->struct_size = (uint32_t)sizeof(*out);
    return e->ts->register_type(e->ts->ctx, &treg, out, &e->diag);
}

#endif /* M1_TYPE_TEST_UTIL_H */


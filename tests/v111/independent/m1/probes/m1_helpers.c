/* Shared probe-side helpers implementation. */
#include "m1_helpers.h"
#include "m1_model.h"

#include <stdio.h>
#include <string.h>

lv_err m1_root_dep(m1_fixture *fx, lv_checker_dep *out_dep,
                   uint64_t *out_base_type_id, uint32_t *out_base_checker_version,
                   lv_diag *diag) {
    lv_type_record rec;
    lv_err err;
    if (fx->services.type_system == NULL || out_dep == NULL) return LV_E_NOT_READY;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    err = fx->services.type_system->get_type(fx->services.type_system->ctx,
                                             LV_BASE_TYPE_MEMORY, 1u, &rec, diag);
    if (err != LV_OK) return err;
    if (rec.checker.checker_id == NULL || rec.checker.checker_id_hash == 0u ||
        rec.checker.checker_version == 0u) {
        return LV_E_NOT_READY;
    }
    memset(out_dep, 0, sizeof(*out_dep));
    out_dep->checker_id = rec.checker.checker_id;
    out_dep->checker_id_hash = rec.checker.checker_id_hash;
    out_dep->min_version = rec.checker.checker_version;
    if (out_base_type_id != NULL) *out_base_type_id = rec.type_id;
    if (out_base_checker_version != NULL) *out_base_checker_version = rec.checker.checker_version;
    return LV_OK;
}

lv_err m1_register_user_checker(m1_fixture *fx, const lv_checker_ops *ops,
                                lv_checker_record *out, lv_diag *diag) {
    lv_checker_registration reg;
    if (fx->services.type_system == NULL || ops == NULL) return LV_E_NOT_READY;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.flags = 0u;
    reg.ops = ops;
    return fx->services.type_system->register_checker(
        fx->services.type_system->ctx, &reg, out, diag);
}

void m1_user_type_spec_default(m1_user_type_spec *spec, uint64_t type_id,
                               uint32_t handle_tag, const char *checker_id,
                               uint64_t checker_hash, uint32_t checker_version) {
    memset(spec, 0, sizeof(*spec));
    spec->type_id = type_id;
    spec->type_version = 1u;
    spec->handle_type_tag = handle_tag;
    spec->name = "user.m1v.probe.type";
    spec->checker_id = checker_id;
    spec->checker_hash = checker_hash;
    spec->checker_version = checker_version;
    spec->member_type_id = LV_BASE_TYPE_MEMORY;
    spec->member_type_version = 1u;
}

lv_err m1_register_user_type(m1_fixture *fx, const m1_user_type_spec *spec,
                             lv_type_record *out, lv_diag *diag) {
    lv_type_registration reg;
    lv_checker_ref cref;
    lv_type_ref memb;
    static const char *const ctor_names[] = {"construct"};
    static const char *const field_names[] = {"field"};
    static const char *const proto_names[] = {"protocol"};
    static const char *const eff_names[] = {"effect"};
    static const char *const owner_rules[] = {"transfer by explicit owner grant"};
    static const char *const end_rules[] = {"release on END"};
    static const char *const owners[] = {"resource owner"};
    lv_model_scope scope;
    lv_type_ownership own;
    lv_type_composition comp;
    uint8_t model_buf[1024];
    size_t model_len = 0u;
    lv_err err;
    if (fx->services.type_system == NULL || spec == NULL) return LV_E_NOT_READY;
    memset(&reg, 0, sizeof(reg));
    memset(&scope, 0, sizeof(scope));
    memset(&own, 0, sizeof(own));
    memset(&comp, 0, sizeof(comp));
    memset(&cref, 0, sizeof(cref));
    memset(&memb, 0, sizeof(memb));

    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.flags = spec->use_base_flag ? LV_TYPE_FLAG_BASE_ROOT : LV_TYPE_FLAG_NONE;
    reg.handle_type_tag = spec->use_low_tag ? 0x1500u : spec->handle_type_tag;
    reg.type_id = spec->use_base_id ? (uint64_t)LV_BASE_TYPE_MEMORY : spec->type_id;
    reg.type_version = spec->type_version;
    reg.type_id_name = spec->use_base_name ? LVMPS_BASE_TYPE_MEMORY_NAME : spec->name;

    if (!spec->omit_model) {
        if (spec->model != NULL && spec->model_len > 0u) {
            reg.model.bytes = spec->model;
            reg.model.len = spec->model_len;
        } else {
            model_len = m1_model_minimal(model_buf, sizeof(model_buf),
                                         spec->scope ? spec->scope : "user.m1v.probe",
                                         spec->abstractions ? spec->abstractions : "none",
                                         spec->residuals ? spec->residuals : "none");
            reg.model.bytes = model_buf;
            reg.model.len = model_len;
        }
        reg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
        reg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
        reg.model.content_hash = lvmps_fnv1a64(reg.model.bytes, reg.model.len);
    }

    if (!spec->omit_scope) {
        scope.summary = spec->scope ? spec->scope : "user.m1v.probe type model";
        scope.residual_note = spec->residuals ? spec->residuals : "behavior residual not modeled";
        if (spec->abstractions != NULL) {
            scope.abstractions = &spec->abstractions;
            scope.abstraction_count = 1u;
        }
        scope.residuals = &spec->residuals;
        scope.residual_count = spec->residuals != NULL ? 1u : 0u;
        reg.scope = scope;
    }

    cref.checker_id = spec->checker_id;
    cref.checker_id_hash = spec->checker_id ? lvmps_fnv1a64(spec->checker_id, strlen(spec->checker_id)) : 0u;
    cref.checker_version = spec->checker_version;
    cref.flags = LV_CHECKER_REF_FLAG_NONE;
    reg.checker = cref;

    if (!spec->omit_composition) {
        memb.type_id = spec->member_type_id;
        memb.type_version = spec->member_type_version;
        memb.role = LV_TYPE_MEMBER_COMPONENT;
        memb.flags = 0u;
        comp.constructors = ctor_names;
        comp.constructor_count = 1u;
        comp.fields = field_names;
        comp.field_count = 1u;
        comp.protocols = proto_names;
        comp.protocol_count = 1u;
        comp.effect_specs = eff_names;
        comp.effect_spec_count = 1u;
        comp.members = &memb;
        comp.member_count = spec->member_type_id != 0u ? 1u : 0u;
        reg.composition = comp;
    }

    if (!spec->omit_ownership) {
        own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
                         LV_OWNERSHIP_DIM_LIFECYCLE;
        own.default_owner = "resource owner";
        own.transfer_rules = owner_rules;
        own.transfer_rule_count = 1u;
        own.end_actions = end_rules;
        own.end_action_count = 1u;
        own.obligations = owners;
        own.obligation_count = 1u;
        reg.ownership = own;
    }

    memset(out, 0, sizeof(*out));
    if (out != NULL) out->struct_size = (uint32_t)sizeof(*out);
    err = fx->services.type_system->register_type(fx->services.type_system->ctx,
                                                  &reg, out, diag);
    return err;
}

lv_err m1_setup_user_pair(m1_fixture *fx, uint64_t type_id, uint32_t handle_tag,
                          const char *tag_name,
                          lv_err (*check)(void *, const lv_checker_query *, lv_verdict *),
                          void *check_ctx, m1_user_pair *out, lv_diag *diag) {
    lv_checker_dep dep;
    lv_checker_ops ops;
    lv_checker_record crec;
    m1_user_type_spec spec;
    lv_err err;
    if (fx == NULL || out == NULL || tag_name == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->type_id = type_id;
    out->handle_tag = handle_tag;
    (void)snprintf(out->checker_id, sizeof(out->checker_id), "user.m1v.checker.%s", tag_name);
    (void)snprintf(out->type_name, sizeof(out->type_name), "user.m1v.type.%s", tag_name);
    err = m1_root_dep(fx, &dep, NULL, NULL, diag);
    if (err != LV_OK) return err;
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = LV_CHECKER_FAST;
    ops.version = 1u;
    ops.flags = 0u;
    ops.checker_id = out->checker_id;
    ops.checker_id_hash = lvmps_fnv1a64(out->checker_id, strlen(out->checker_id));
    ops.type_id = type_id;
    ops.type_version = 1u;
    ops.content_hash = lvmps_fnv1a64(out->type_name, strlen(out->type_name)) ^ 0x5A5A5A5Aull;
    if (ops.content_hash == 0u) ops.content_hash = 1u;
    ops.budget.steps = 200000ull;
    ops.budget.bytes = 65536ull;
    ops.budget.depth = 8u;
    ops.budget.reserved = 0u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.ctx = check_ctx;
    ops.check = check != NULL ? check : m1_check_legal;
    memset(&crec, 0, sizeof(crec));
    crec.struct_size = (uint32_t)sizeof(crec);
    err = m1_register_user_checker(fx, &ops, &crec, diag);
    if (err != LV_OK) return err;
    out->checker = crec;

    m1_user_type_spec_default(&spec, type_id, handle_tag, out->checker_id,
                              ops.checker_id_hash, 1u);
    spec.name = out->type_name;
    err = m1_register_user_type(fx, &spec, &out->type, diag);
    return err;
}

lv_err m1_setup_task(m1_fixture *fx, lv_cell_id parent, uint64_t quota_units,
                     uint32_t max_inflight, const lv_allow_entry *entries,
                     uint32_t entry_count, uint64_t type_version,
                     uint64_t policy_version, m1_bound_task *out,
                     lv_diag *diag) {
    lv_err err;
    if (fx == NULL || out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    err = m1_fx_make_task(fx, parent, quota_units, max_inflight, &out->task, diag);
    if (err != LV_OK) return err;
    err = m1_fx_bind_task(fx, out->task, entries, entry_count, type_version,
                          policy_version, &out->binding, &out->auth, diag);
    return err;
}

static lv_err m1_make_verdict(lv_verdict *out, lv_tri tri, lv_reason reason,
                              lv_err status) {
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->verdict = tri;
    out->status = status;
    out->reason = reason;
    return status;
}

lv_err m1_check_legal(void *ctx, const lv_checker_query *query, lv_verdict *out) {
    m1_check_obs *obs = (m1_check_obs *)ctx;
    if (obs != NULL) {
        obs->calls++;
        obs->saw_query = query != NULL;
        if (query != NULL) {
            obs->last_type_id = query->type_id;
            obs->last_type_version = query->type_version;
            obs->last_content_hash = query->content_hash;
            obs->last_budget_steps = query->budget.steps;
            obs->last_budget_bytes = query->budget.bytes;
            obs->last_budget_depth = query->budget.depth;
            obs->last_mode = query->mode;
        }
    }
    return m1_make_verdict(out, LV_TRI_LEGAL, LV_REASON_NONE, LV_OK);
}

lv_err m1_check_problem(void *ctx, const lv_checker_query *query, lv_verdict *out) {
    if (ctx != NULL) ((m1_check_obs *)ctx)->calls++;
    (void)query;
    return m1_make_verdict(out, LV_TRI_PROBLEM, LV_REASON_OUT_OF_SCOPE, LV_OK);
}

lv_err m1_check_undecidable(void *ctx, const lv_checker_query *query, lv_verdict *out) {
    if (ctx != NULL) ((m1_check_obs *)ctx)->calls++;
    (void)query;
    return m1_make_verdict(out, LV_TRI_UNDECIDABLE, LV_REASON_UNDECIDABLE, LV_OK);
}

lv_err m1_check_error(void *ctx, const lv_checker_query *query, lv_verdict *out) {
    if (ctx != NULL) ((m1_check_obs *)ctx)->calls++;
    (void)query;
    m1_make_verdict(out, LV_TRI_LEGAL, LV_REASON_CHECKER_FAILED, LV_E_INTERNAL);
    return LV_E_INTERNAL;
}

lv_err m1_check_invalid_verdict(void *ctx, const lv_checker_query *query, lv_verdict *out) {
    if (ctx != NULL) ((m1_check_obs *)ctx)->calls++;
    (void)query;
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->verdict = (lv_tri)99;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

lv_err m1_check_budget(void *ctx, const lv_checker_query *query, lv_verdict *out) {
    if (ctx != NULL) {
        m1_check_obs *obs = (m1_check_obs *)ctx;
        obs->calls++;
        if (query != NULL) {
            obs->last_budget_steps = query->budget.steps;
            obs->last_budget_bytes = query->budget.bytes;
            obs->last_budget_depth = query->budget.depth;
        }
    }
    return m1_make_verdict(out, LV_TRI_UNDECIDABLE, LV_REASON_BUDGET_EXHAUSTED, LV_OK);
}

lv_err m1_target_count(void *ctx, const lv_ticket *ticket,
                       const lv_gate_request *request,
                       lv_finish_report *report) {
    m1_target_obs *obs = (m1_target_obs *)ctx;
    (void)ticket;
    (void)request;
    if (obs == NULL || report == NULL) return LV_E_INTERNAL;
    obs->calls++;
    if (obs->outcome_override) {
        report->outcome = obs->outcome;
    } else {
        report->outcome = LV_FINISH_PERFORMED;
    }
    report->target_status = obs->ret_status;
    if (obs->ret_status == LV_OK && report->outcome == LV_FINISH_PERFORMED) {
        obs->effects++;
    }
    return obs->ret_status;
}
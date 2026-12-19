/* M4 independent verification helpers implementation. */
#include "m4_helpers.h"
#include "m4_model.h"

#include <string.h>

lv_binding_key m4_key_domain(uint64_t realm, uint64_t domain) {
    lv_binding_key k;
    memset(&k, 0, sizeof(k));
    k.scope = LV_BINDING_SCOPE_DOMAIN;
    k.realm = realm;
    k.domain = domain;
    return k;
}

lv_binding_key m4_key_cell(lv_cell_id cell, uint64_t domain) {
    lv_binding_key k;
    memset(&k, 0, sizeof(k));
    k.scope = LV_BINDING_SCOPE_CELL;
    k.realm = cell.realm;
    k.domain = domain;
    k.cell = cell;
    return k;
}

lv_binding_key m4_key_component(uint64_t realm, uint64_t domain, uint64_t comp_hash, uint32_t comp_ver) {
    lv_binding_key k;
    memset(&k, 0, sizeof(k));
    k.scope = LV_BINDING_SCOPE_COMPONENT;
    k.realm = realm;
    k.domain = domain;
    k.component_id_hash = comp_hash;
    k.component_version = comp_ver;
    return k;
}

lv_binding_key m4_key_kernel_component(uint64_t realm, uint64_t domain, uint64_t comp_hash, uint32_t comp_ver) {
    lv_binding_key k;
    memset(&k, 0, sizeof(k));
    k.scope = LV_BINDING_SCOPE_KERNEL_COMPONENT;
    k.realm = realm;
    k.domain = domain;
    k.component_id_hash = comp_hash;
    k.component_version = comp_ver;
    return k;
}

lv_binding_key m4_key_instance(uint64_t realm, uint64_t domain, uint64_t instance) {
    lv_binding_key k;
    memset(&k, 0, sizeof(k));
    k.scope = LV_BINDING_SCOPE_INSTANCE;
    k.realm = realm;
    k.domain = domain;
    k.instance = instance;
    return k;
}

lv_binding_record m4_rec_auth_default(lv_binding_key key, uint32_t authority,
                                      uint64_t issuer_hash, lv_cell_id issuer_cell,
                                      uint32_t flags) {
    lv_binding_record r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.kind = LV_BINDING_KIND_AUTH_BINDING;
    r.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r.flags = flags;
    r.key = key;
    r.u.auth.auth_kind = LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT;
    r.u.auth.authority = authority;
    r.u.auth.provider_path_class = LV_AUTH_FAST;
    r.u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    r.u.auth.provider_version = 1u;
    r.u.auth.provider_caps = 0u;
    r.u.auth.provider_id_hash = LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
    r.u.auth.issuer_id_hash = issuer_hash != 0u ? issuer_hash : M4_ISSUER_HASH;
    r.u.auth.issuer_cell = issuer_cell;
    return r;
}

lv_binding_record m4_rec_auth_cell_default(lv_cell_id cell, uint64_t issuer_hash) {
    lv_binding_key k = m4_key_cell(cell, 0u);
    return m4_rec_auth_default(k, LV_BINDING_AUTHORITY_DOMAIN_OWNER, issuer_hash, cell, 0u);
}

lv_binding_record m4_rec_auth_domain_default(uint64_t realm, uint64_t domain, uint64_t issuer_hash) {
    lv_binding_key k = m4_key_domain(realm, domain);
    return m4_rec_auth_default(k, LV_BINDING_AUTHORITY_DOMAIN_OWNER, issuer_hash, (lv_cell_id){0,0,0}, 0u);
}

lv_binding_record m4_rec_mode_grant(const m4_mode_grant_spec *s) {
    lv_binding_record r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.kind = LV_BINDING_KIND_MODE_GRANT;
    r.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r.flags = s->flags;
    r.key = s->key;
    r.expires_at_ns = s->expires_ns;
    r.boot_generation = s->boot_generation;
    r.u.mode.mode = LV_MODE_UNRESTRICTED;
    r.u.mode.authority = s->authority;
    r.u.mode.scope_flags = s->scope_flags;
    r.u.mode.subject_relation = s->subject_relation;
    r.u.mode.grantor_id_hash = s->grantor_hash;
    r.u.mode.grantor_cell = s->grantor_cell;
    r.u.mode.authority_binding_hash = s->authority_binding_hash;
    r.u.mode.parent_grant_generation = s->parent_grant_generation;
    r.u.mode.authority_proof.kind = s->proof != NULL ? LV_EVIDENCE_POLICY : LV_EVIDENCE_NONE;
    r.u.mode.authority_proof.version = s->proof != NULL ? 1u : 0u;
    r.u.mode.authority_proof.data = s->proof;
    r.u.mode.authority_proof.len = s->proof_len;
    r.u.mode.authority_proof.digest = s->proof != NULL ? lvmps_fnv1a64(s->proof, s->proof_len) : 0u;
    return r;
}

lv_binding_record m4_rec_disposal_default(lv_binding_key key, uint32_t authority,
                                          uint64_t issuer_hash, lv_cell_id issuer_cell,
                                          uint32_t flags) {
    lv_binding_record r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.kind = LV_BINDING_KIND_DISPOSAL_BINDING;
    r.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r.flags = flags;
    r.key = key;
    r.u.disposal.disposal_kind = LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
    r.u.disposal.authority = authority;
    r.u.disposal.provider_path_class = 0u;
    r.u.disposal.provider_api_version = 0u;
    r.u.disposal.provider_version = 0u;
    r.u.disposal.provider_id_hash = 0u;
    r.u.disposal.issuer_id_hash = issuer_hash != 0u ? issuer_hash : M4_ISSUER_HASH;
    r.u.disposal.issuer_cell = issuer_cell;
    return r;
}

lv_binding_record m4_rec_type_binding(lv_binding_key key, uint64_t type_id,
                                      uint64_t type_version, uint64_t type_hash,
                                      const lv_checker_pin *pins, uint32_t pin_count,
                                      uint64_t generation) {
    lv_binding_record r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.kind = LV_BINDING_KIND_TYPE_BINDING;
    r.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r.flags = 0u;
    r.key = key;
    r.record_generation = generation;
    r.issued_at_ns = 1u;
    r.u.type.format = LVMPS_TYPE_BINDING_FORMAT_V1;
    r.u.type.pin_flags = 0u;
    r.u.type.type_id = type_id;
    r.u.type.type_version = type_version;
    r.u.type.type_content_hash = type_hash;
    r.u.type.type_model_hash = M4_MODEL_HASH;
    r.u.type.checker_pin_count = pin_count;
    for (uint32_t i = 0; i < pin_count && i < LVMPS_TYPE_BINDING_MAX_CHECKER_PINS; i++) {
        r.u.type.checker_pins[i] = pins[i];
    }
    return r;
}

lv_allow_entry m4_allow(uint32_t effect_kind, uint32_t target_type, uint64_t max_units) {
    lv_allow_entry e;
    memset(&e, 0, sizeof(e));
    e.effect_kind = effect_kind;
    e.target_type = target_type;
    e.flags = LV_ALLOW_ENTRY_ALLOW;
    e.max_units = max_units;
    return e;
}

lv_allow_entry m4_deny(uint32_t effect_kind, uint32_t target_type, uint64_t max_units) {
    lv_allow_entry e = m4_allow(effect_kind, target_type, max_units);
    e.flags = LV_ALLOW_ENTRY_DENY;
    return e;
}

lv_err m4_fx_install_p(m4_fixture *fx, const lv_allow_entry *cp, uint32_t cp_count,
                       uint64_t param_limit, lv_auth_capability_snapshot *out,
                       lv_diag *diag) {
    lv_auth_capability_snapshot in;
    if (fx == NULL || fx->model == NULL || out == NULL) return LV_E_NOT_READY;
    memset(&in, 0, sizeof(in));
    in.struct_size = (uint32_t)sizeof(in);
    in.flags = 0u;
    in.snapshot_version = 0u;
    in.type_content_hash = M4_TYPE_HASH;
    in.impl_version = M4_IMPL_VERSION;
    in.param_limit_units = param_limit;
    in.compiled_rule_version = M4_RULE_VERSION;
    in.cp_view_id = 0x7001u;
    in.cp_view_version = 1u;
    in.cp_count = cp_count;
    in.cp_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    in.cp = cp;
    in.source_ref = 0x7002u;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return fx->model->capability_install(fx->model->ctx, &in, out, diag);
}

lv_auth_grant m4_grant_build(const m4_grant_spec *s) {
    lv_auth_grant g;
    memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g);
    g.flags = s->flags;
    g.issuer_domain = s->issuer_domain != 0u ? s->issuer_domain : M4_ISSUER_DOMAIN;
    g.issuer_kind = s->issuer_kind;
    g.issuer_cell = s->issuer_cell;
    g.issuer_id_hash = s->issuer_hash != 0u ? s->issuer_hash : M4_ISSUER_HASH;
    g.subject = s->subject;
    g.target_instance = s->instance;
    g.resource_owner = s->resource_owner;
    g.predecessor_ref = s->predecessor_ref;
    g.parent_auth_ref = s->parent_ref;
    g.parent_auth_version = s->parent_ver;
    g.p_ref = s->p_ref;
    g.resource_limit_units = s->resource_limit;
    g.ct = s->ct;
    g.ct_count = s->ct_count;
    g.ct_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    g.expiry_action = s->expiry_action != 0u ? s->expiry_action : LV_AUTH_EXPIRY_RECLAIM;
    g.valid_from.ns = s->valid_from_ns;
    g.valid_from.boot_generation = s->boot_gen;
    g.expires_at.ns = s->expires_ns;
    g.expires_at.boot_generation = s->boot_gen;
    g.response_deadline.ns = s->response_deadline_ns;
    g.response_deadline.boot_generation = s->boot_gen;
    g.authority_proof.kind = s->proof != NULL ? LV_EVIDENCE_POLICY : LV_EVIDENCE_NONE;
    g.authority_proof.version = s->proof != NULL ? 1u : 0u;
    g.authority_proof.data = s->proof;
    g.authority_proof.len = s->proof_len;
    g.authority_proof.digest = s->proof != NULL ? lvmps_fnv1a64(s->proof, s->proof_len) : 0u;
    return g;
}

lv_err m4_fx_bind_default_auth_domain(m4_fixture *fx, lv_cell_id root,
                                      lv_binding_record *out, lv_diag *diag) {
    lv_binding_record req = m4_rec_auth_domain_default(root.realm, root.instance, M4_DOMAIN_OWNER_HASH);
    lv_binding_record rec;
    lv_err err;
    memset(&rec, 0, sizeof(rec));
    if (fx == NULL || fx->model == NULL) return LV_E_NOT_READY;
    err = fx->model->bind_provider(fx->model->ctx, &req, NULL, NULL, &rec, diag);
    if (err == LV_OK && out != NULL) *out = rec;
    return err;
}

lv_err m4_fx_task_bind(m4_fixture *fx, lv_cell_id subject, lv_cell_id instance,
                       uint64_t grant_id, uint64_t auth_version, uint64_t p_ref,
                       uint64_t binding_gen, uint64_t task_gen, uint64_t mode,
                       lv_auth_local_binding *out, lv_diag *diag) {
    lv_auth_local_binding in;
    lv_auth_local_binding res;
    lv_err err;
    if (fx == NULL || fx->model == NULL) return LV_E_NOT_READY;
    memset(&in, 0, sizeof(in));
    in.struct_size = (uint32_t)sizeof(in);
    in.flags = 0u;
    in.subject = subject;
    in.instance = instance;
    in.binding_gen = binding_gen != 0u ? binding_gen : 1u;
    in.task_gen = task_gen != 0u ? task_gen : 1u;
    in.grant_id = grant_id;
    in.auth_version = auth_version;
    in.p_ref = p_ref;
    in.service_protocol_version = 1u;
    in.mode = mode;
    memset(&res, 0, sizeof(res));
    res.struct_size = (uint32_t)sizeof(res);
    err = fx->model->task_bind(fx->model->ctx, &in, &res, diag);
    if (err == LV_OK && out != NULL) *out = res;
    return err;
}

lv_err m4_target_ok(void *ctx, const lv_ticket *ticket,
                    const lv_gate_request *request, lv_finish_report *report) {
    m4_target_obs *obs = (m4_target_obs *)ctx;
    (void)request;
    if (obs != NULL) {
        obs->calls++;
        if (ticket != NULL) obs->last_ticket = *ticket;
    }
    if (report != NULL) {
        report->outcome = LV_FINISH_PERFORMED;
        report->target_status = LV_OK;
    }
    return LV_OK;
}

lv_err m4_fx_invoke(m4_fixture *fx, lv_gate_request *req, m4_target_obs *obs,
                    lv_finish_report *out_report, lv_diag *diag) {
    lv_finish_report rep;
    lv_err err;
    memset(&rep, 0, sizeof(rep));
    err = lvmps_gate_invoke(fx->gate, req, m4_target_ok, obs, &rep, diag);
    if (out_report != NULL) *out_report = rep;
    if (obs != NULL) obs->last_report = rep;
    return err;
}

lv_err m4_fx_install_allow_view(m4_fixture *fx, lv_cell_id task,
                                const lv_allow_entry *entries, uint32_t count,
                                lv_allow_binding *out, lv_diag *diag) {
    lv_allow_view_spec vs;
    lv_allow_view_info vi;
    lv_allow_binding b;
    lv_err err;
    if (fx == NULL || fx->services.constraint == NULL) return LV_E_NOT_READY;
    memset(&vs, 0, sizeof(vs));
    vs.struct_size = (uint32_t)sizeof(vs);
    vs.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    vs.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    vs.entry_count = count;
    vs.entry_size = (uint32_t)sizeof(lv_allow_entry);
    vs.entries = entries;
    memset(&vi, 0, sizeof(vi));
    err = fx->services.constraint->compile(fx->services.constraint->ctx, &vs, &vi, diag);
    if (err != LV_OK) return err;
    memset(&b, 0, sizeof(b));
    err = fx->services.constraint->install(fx->services.constraint->ctx, &task,
                                           vi.view_id, vi.view_version, &b, diag);
    if (err == LV_OK && out != NULL) *out = b;
    return err;
}
lv_err m4_query_make_facts(m4_fixture *fx, const m4_query_spec *s,
                           m4_query_facts *out, lv_diag *diag) {
    lv_bytes_out bo;
    lv_err err;
    if (fx == NULL || s == NULL || out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->facts.struct_size = (uint32_t)sizeof(out->facts);
    out->facts.flags = s->op_flags;
    out->facts.effect_kind = s->effect_kind;
    out->facts.target_type = s->target_type;
    out->facts.units = s->units;
    out->facts.target_object_id = s->target_object_id;
    out->facts.target_revision = s->target_revision;
    out->facts.target_owner = s->target_owner;
    out->facts.required_process = s->required_process;
    out->facts.process_version = s->process_version;
    out->facts.authority_ref = s->authority_ref;
    out->facts.policy_version = s->policy_version;
    out->facts.response_deadline.ns = s->response_deadline_ns;
    out->facts.response_deadline.boot_generation = lvmps_boot_generation();
    bo.buf = out->buf;
    bo.cap = sizeof(out->buf);
    bo.len = 0u;
    err = lvmps_auth_op_facts_encode(&out->facts, &bo, diag);
    if (err != LV_OK) return err;
    out->len = bo.len;
    return LV_OK;
}

lv_err m4_query_make(m4_fixture *fx, const m4_query_spec *s,
                     const m4_query_facts *facts, lv_auth_query *out,
                     lv_diag *diag) {
    lv_mono_time now;
    lv_err err;
    if (fx == NULL || s == NULL || out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    err = lvmps_gate_op_id(fx->gate, &out->op);
    if (err != LV_OK) return err;
    err = lvmps_clock_mono(&now);
    if (err != LV_OK) return err;
    out->subject = s->subject;
    out->owner = s->target_owner;
    out->target = s->target;
    out->kind = 0u;
    out->mode = s->mode;
    out->binding_gen = s->binding_gen;
    out->task_gen = s->task_gen;
    out->view_epoch = s->view_epoch;
    out->policy_version = s->policy_version;
    out->deadline.ns = now.ns + 30000000000ull;
    out->deadline.boot_generation = now.boot_generation;
    out->now = now;
    if (facts != NULL) {
        out->facts.ptr = facts->buf;
        out->facts.len = facts->len;
        out->facts_codec = LVMPS_AUTH_FACTS_CODEC_OP_V1;
    } else {
        out->facts.ptr = NULL;
        out->facts.len = 0u;
        out->facts_codec = LVMPS_AUTH_FACTS_CODEC_NONE;
    }
    out->flags = s->flags;
    out->budget.steps = 100000ull;
    out->budget.bytes = 65536ull;
    out->budget.depth = 8u;
    (void)diag;
    return LV_OK;
}

lv_err m4_model_decide(m4_fixture *fx, const m4_query_spec *s,
                       lv_auth_result *out, lv_diag *diag) {
    m4_query_facts qf;
    lv_auth_query q;
    lv_err err;
    if (fx == NULL || fx->model == NULL || s == NULL || out == NULL) return LV_E_NOT_READY;
    memset(out, 0, sizeof(*out));
    err = m4_query_make_facts(fx, s, &qf, diag);
    if (err != LV_OK) return err;
    err = m4_query_make(fx, s, &qf, &q, diag);
    if (err != LV_OK) return err;
    return fx->model->decide(fx->model->ctx, &q, out, diag);
}

lv_err m4_mode_facts_encode(const lv_auth_mode_grant_facts *facts, uint8_t *buf,
                            size_t cap, size_t *out_len, lv_diag *diag) {
    lv_bytes_out bo;
    lv_err err;
    bo.buf = buf;
    bo.cap = cap;
    bo.len = 0u;
    err = lvmps_auth_mode_grant_facts_encode(facts, &bo, diag);
    if (err == LV_OK && out_len != NULL) *out_len = bo.len;
    return err;
}

const char *m4_diag_detail(const lv_diag *diag) {
    if (diag == NULL || diag->detail == NULL) return "(null)";
    return diag->detail;
}
/* ---- minimal gate-visible type/checker/view for gate admission probes ---- */

#define M4_GATE_TYPE_ID UINT64_C(0x4D340001)
#define M4_GATE_CHECKER_ID "user.m4v.gate.checker"

static lv_err m4_gate_check_legal(void *ctx, const lv_checker_query *query,
                                  lv_verdict *out) {
    (void)ctx;
    (void)query;
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

lv_err m4_fx_setup_gate_type(m4_fixture *fx, uint32_t handle_tag, lv_diag *diag) {
    lv_type_record base;
    lv_checker_dep dep;
    lv_checker_ops ops;
    lv_checker_registration creg;
    lv_checker_record crec;
    lv_type_registration treg;
    lv_type_record trec;
    lv_model_scope mscope;
    lv_type_ref memb;
    lv_type_composition comp;
    lv_type_ownership own;
    lv_check_view_spec cvs;
    lv_check_view_info cvi;
    uint8_t model[1024];
    size_t mlen;
    static const char *const ctor_names[] = {"construct"};
    static const char *const field_names[] = {"field"};
    static const char *const proto_names[] = {"protocol"};
    static const char *const eff_names[] = {"effect"};
    static const char *const owner_rules[] = {"transfer by explicit owner grant"};
    static const char *const end_rules[] = {"release on END"};
    static const char *const owners[] = {"resource owner"};
    lv_err err;

    if (fx == NULL || fx->services.type_system == NULL) return LV_E_NOT_READY;
    memset(&base, 0, sizeof(base));
    base.struct_size = (uint32_t)sizeof(base);
    err = fx->services.type_system->get_type(fx->services.type_system->ctx,
                                             LV_BASE_TYPE_MEMORY, 1u, &base, diag);
    if (err != LV_OK) return err;
    if (base.checker.checker_id == NULL || base.checker.checker_id_hash == 0u ||
        base.checker.checker_version == 0u) {
        return LV_E_NOT_READY;
    }
    memset(&dep, 0, sizeof(dep));
    dep.checker_id = base.checker.checker_id;
    dep.checker_id_hash = base.checker.checker_id_hash;
    dep.min_version = base.checker.checker_version;

    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = LV_CHECKER_FAST;
    ops.version = 1u;
    ops.checker_id = M4_GATE_CHECKER_ID;
    ops.checker_id_hash = lvmps_fnv1a64(M4_GATE_CHECKER_ID, strlen(M4_GATE_CHECKER_ID));
    ops.type_id = M4_GATE_TYPE_ID;
    ops.type_version = 1u;
    ops.content_hash = lvmps_fnv1a64("user.m4v.gate.type", strlen("user.m4v.gate.type")) ^ UINT64_C(0x5A5A5A5A);
    if (ops.content_hash == 0u) ops.content_hash = 1u;
    ops.budget.steps = 200000ull;
    ops.budget.bytes = 65536ull;
    ops.budget.depth = 8u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.ctx = NULL;
    ops.check = m4_gate_check_legal;
    memset(&creg, 0, sizeof(creg));
    creg.struct_size = (uint32_t)sizeof(creg);
    creg.origin = LV_TYPE_ORIGIN_USER;
    creg.ops = &ops;
    memset(&crec, 0, sizeof(crec));
    crec.struct_size = (uint32_t)sizeof(crec);
    err = fx->services.type_system->register_checker(fx->services.type_system->ctx,
                                                     &creg, &crec, diag);
    if (err != LV_OK) return err;

    mlen = m4_model_minimal(model, sizeof(model), "user.m4v.gate.scope",
                            "abstraction", "residual");
    if (mlen == 0u) return LV_E_INTERNAL;
    memset(&treg, 0, sizeof(treg));
    memset(&mscope, 0, sizeof(mscope));
    memset(&memb, 0, sizeof(memb));
    memset(&comp, 0, sizeof(comp));
    memset(&own, 0, sizeof(own));
    treg.struct_size = (uint32_t)sizeof(treg);
    treg.origin = LV_TYPE_ORIGIN_USER;
    treg.flags = LV_TYPE_FLAG_NONE;
    treg.handle_type_tag = handle_tag;
    treg.type_id = M4_GATE_TYPE_ID;
    treg.type_version = 1u;
    treg.type_id_name = "user.m4v.gate.type";
    treg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    treg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
    treg.model.bytes = model;
    treg.model.len = mlen;
    treg.model.content_hash = lvmps_fnv1a64(model, mlen);
    mscope.summary = "user.m4v.gate type model";
    mscope.residual_note = "behavior residual not modeled";
    treg.scope = mscope;
    treg.checker.checker_id = M4_GATE_CHECKER_ID;
    treg.checker.checker_id_hash = ops.checker_id_hash;
    treg.checker.checker_version = 1u;
    treg.checker.flags = LV_CHECKER_REF_FLAG_NONE;
    memb.type_id = LV_BASE_TYPE_MEMORY;
    memb.type_version = 1u;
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
    comp.member_count = 1u;
    treg.composition = comp;
    own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_LIFECYCLE;
    own.default_owner = "resource owner";
    own.transfer_rules = owner_rules;
    own.transfer_rule_count = 1u;
    own.end_actions = end_rules;
    own.end_action_count = 1u;
    own.obligations = owners;
    own.obligation_count = 1u;
    treg.ownership = own;
    memset(&trec, 0, sizeof(trec));
    trec.struct_size = (uint32_t)sizeof(trec);
    err = fx->services.type_system->register_type(fx->services.type_system->ctx,
                                                  &treg, &trec, diag);
    if (err != LV_OK) return err;

    memset(&cvs, 0, sizeof(cvs));
    cvs.struct_size = (uint32_t)sizeof(cvs);
    cvs.type_id = M4_GATE_TYPE_ID;
    cvs.type_version = 1u;
    cvs.view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
    cvs.representation = LVMPS_CHECK_VIEW_REPR_V1;
    memset(&cvi, 0, sizeof(cvi));
    cvi.struct_size = (uint32_t)sizeof(cvi);
    err = fx->services.type_system->compile_check_view(fx->services.type_system->ctx,
                                                       &cvs, &cvi, diag);
    return err;
}

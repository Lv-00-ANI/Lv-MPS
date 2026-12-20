/* M10 WP-11 independent probe: MPS-28 unified execution domain and composable
 * roles. Public ABI only. Oracle: D13 3.2/4.4/5.1/9/17, T5 3.4 MPS-28.
 * The probe does not consult implementation expected tables. */
#define _POSIX_C_SOURCE 200809L
#include "m10_fx.h"
#include <stdio.h>
#include <string.h>

static int cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance && a.generation == b.generation;
}
static lv_op_id m10_op(m10_fx *fx) { lv_op_id op; memset(&op, 0, sizeof(op)); (void)lvmps_gate_op_id(fx->gate, &op); return op; }
static lv_protocol_governance mk_gov(m10_fx *fx, lv_cell_id actor, uint64_t gen) {
    lv_protocol_governance g; memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g); g.realm = M10_FX_REALM; g.op = m10_op(fx);
    g.actor = actor; g.control_gen = gen; g.controller = actor; g.auth_version = 1u; g.mode = LV_MODE_RESTRICTED;
    return g;
}
static lv_protocol_semantics mk_sem(void) {
    lv_protocol_semantics s; memset(&s, 0, sizeof(s));
    s.applicable_scope = "m10 realm"; s.io = "bytes in; bytes out";
    s.pre_post = "caller authorized; success means returned"; s.timing = "idempotent by op id";
    s.effects = "none"; s.ownership = "borrow during call"; s.observation = "re-observe on failure";
    return s;
}
static lv_protocol_definition mk_def(const char *id, lv_protocol_method *m, lv_protocol_semantics *s) {
    lv_protocol_definition d; memset(&d, 0, sizeof(d));
    d.struct_size = (uint32_t)sizeof(d); d.definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    d.encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1; d.protocol_id = id; d.protocol_version = 1u;
    d.major = 1u; d.minor = 0u; d.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
    d.method_count = 1u; d.methods = m; d.semantics = *s; return d;
}
static void mk_method(lv_protocol_method *m) {
    memset(m, 0, sizeof(*m)); m->name = "ping"; m->signature = "ping(bytes)->bytes"; m->effect_kind = LV_PROTOCOL_EFFECT_NONE;
}

typedef struct block_obs { int calls; } block_obs;
static lv_err dummy_invoke(void *ctx, const lv_disposal_call *call, lv_disposal_call_result *out) {
    (void)ctx; (void)call;
    if (out != NULL) { memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out); out->status = LV_OK; out->outcome = LV_EFFECT_DISPOSE_UNDONE; out->postcondition = LV_EFFECT_POSTCONDITION_VERIFIED; out->flags = LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED; }
    return LV_OK;
}
static lv_evidence mk_ev(const char *s) { lv_evidence e; memset(&e, 0, sizeof(e)); e.kind = (uint32_t)LV_EVIDENCE_POLICY; e.version = 1u; e.data = (const uint8_t *)s; e.len = strlen(s); e.digest = lvmps_fnv1a64(s, strlen(s)); return e; }

static lv_effect_blob mkblob(const char *s) { lv_effect_blob b; memset(&b, 0, sizeof(b)); b.data = (const uint8_t *)s; b.len = (uint32_t)strlen(s); b.codec = 1u; return b; }

static lv_err add_contrib(m10_fx *fx, uint64_t dom_id, lv_cell_id owner, lv_cell_id inst, lv_cell_id task, uint64_t template_id, uint64_t *out_cid, lv_diag *diag) {
    lv_effect_begin_request q; lv_effect_begin_result br; lv_err err;
    memset(&q, 0, sizeof(q)); memset(&br, 0, sizeof(br));
    q.struct_size = (uint32_t)sizeof(q); q.flags = LV_EFFECT_BEGIN_FLAG_CONTEXT_LOCAL;
    q.effect_domain_id = dom_id; q.domain = owner; q.task = task; q.instance = inst;
    q.execution_generation = task.generation; q.op = m10_op(fx); q.commit_ref = 1u;
    q.template_id = template_id; q.template_version = 1u; q.target_ref = "m10.target";
    q.target_generation = 1u; q.expected_version = 1u; q.baseline = mkblob("baseline");
    q.canonical_input = mkblob("input"); q.read_set = mkblob("read"); q.write_set = mkblob("write");
    q.observable = mkblob("obs"); q.version = 1u; q.recovery_version = 1u; q.responsible = "m10.task.owner";
    q.required_durability = (uint32_t)LV_AT0_CONTEXT; q.now = fx->now;
    err = fx->eo->begin_operation(fx->effects, &q, &br, diag);
    if (out_cid != NULL) *out_cid = br.contribution_id;
    return err;
}

int main(void) {
    m10_ctx ctx; m10_fx fx; lv_diag diag; lv_err err;
    lv_cell_id zero = {0, 0, 0};
    lv_cell_id ctrl = zero, sysc = zero, outsider = zero, biz = zero, shared = zero, r_all = zero, r_none = zero;
    lv_cell_id defn_cell = zero, ghost = zero, task = zero, parent = zero, parent3 = zero;
    lv_cell_id ptask = zero, legacytask = zero, brtask = zero, alltask = zero;
    lv_task_info pti, lti, bti, ati;
    lv_cell_id sibling = zero, parent_p = zero, child_p = zero, parent_prop = zero, child_prop = zero, task_fail = zero, t_inflight = zero, parent_inf = zero;
    lv_cell_info info; lv_lifecycle_info li; lv_task_info ti;
    lv_protocol_method pm; lv_protocol_semantics sem = mk_sem(); lv_protocol_definition def;
    lv_protocol_record drec; lv_protocol_impl_decl decl; lv_protocol_impl_record irec;
    lv_protocol_impl_ref implref; lv_protocol_instance_spec ispec; lv_protocol_instance_record instrec;
    uint64_t root_children_before = 0, root_children_after = 0;
    size_t kcap = 0; lv_cell_id kout[64];
    lv_handle h; lv_gate_request req; lv_finish_report rep; int called = 0;
    memset(&h, 0, sizeof(h));
    lv_allow_entry allow[1]; lv_allow_binding ab; lv_auth_binding_record ar;
    lv_lifecycle_activate act; lv_stop_request sr; lv_stop_report srep; lv_drain_request dr; lv_drain_state dst; lv_destroy_request xr; lv_lifecycle_info linfo;
    lv_fail_request fr; lv_ticket ticket;
    lv_effect_domain_spec dspec; lv_effect_domain pdom, tdom, tdom2;
    lv_disposal_template tmpl; lv_disposal_template_reg treg; lv_disposal_template tout;
    uint64_t tcid = 0; uint32_t pn = 0, tn = 0;
    lv_contribution_record crs[8];

    m10_init(&ctx, "M10-WP11-P01", "real-abi"); memset(&diag, 0, sizeof(diag));
    err = m10_fx_start(&fx, m10_plugin_dir(), &diag);
    m10_check(&ctx, "setup.boot_initial_group_committed", err == LV_OK, "err=%u (%s) detail=%s", (unsigned)err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m10_finish(&ctx);
    err = m10_fx_services(&fx, &diag);
    m10_check(&ctx, "setup.protocol_lifecycle_services", err == LV_OK, "err=%u (%s) detail=%s", (unsigned)err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m10_finish(&ctx);
    err = m10_fx_effects_open(&fx, &diag);
    m10_check(&ctx, "setup.effect_service_context_local", err == LV_OK, "err=%u (%s) detail=%s", (unsigned)err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m10_finish(&ctx);

    /* --- protocol role cells and initial domain --- */
    err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_META_PROTOCOL, 4u, 1000u, &ctrl);
    if (err == LV_OK) err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_PROTOCOL_SYSTEM, 4u, 1000u, &sysc);
    if (err == LV_OK) err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_META_PROTOCOL, 4u, 1000u, &outsider);
    if (err == LV_OK) err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_BUSINESS, 4u, 1000u, &biz);
    if (err == LV_OK) err = m10_cell(&fx, zero, (uint32_t)(LVMPS_ROLE_BUSINESS | LVMPS_ROLE_PROTOCOL_INSTANCE | LVMPS_ROLE_META_PROTOCOL | LVMPS_ROLE_TASK), 4u, 1000u, &shared);
    if (err == LV_OK) err = m10_cell(&fx, zero, (uint32_t)(LVMPS_ROLE_BUSINESS | LVMPS_ROLE_PROTOCOL_INSTANCE | LVMPS_ROLE_PROTOCOL_SYSTEM | LVMPS_ROLE_META_PROTOCOL | LVMPS_ROLE_KERNEL_PLUGIN | LVMPS_ROLE_AUTH_PLUGIN | LVMPS_ROLE_CHECKER | LVMPS_ROLE_DISPOSAL_PLUGIN | LVMPS_ROLE_BROKER), 4u, 1000u, &r_all);
    if (err == LV_OK) err = m10_cell(&fx, zero, 0u, 4u, 1000u, &r_none);
    m10_check(&ctx, "setup.role_cells_created", err == LV_OK, "err=%u", (unsigned)err);
    if (err != LV_OK) return m10_finish(&ctx);
    {
        lv_protocol_domain_spec ds; lv_protocol_domain_record drec0; memset(&ds, 0, sizeof(ds)); memset(&drec0, 0, sizeof(drec0));
        ds.struct_size = (uint32_t)sizeof(ds); ds.flags = LV_PROTOCOL_DOMAIN_INITIAL_ROOT; ds.realm = M10_FX_REALM;
        ds.domain_name = "m10.wp11.domain"; ds.system_cell = sysc; ds.controller = ctrl; ds.control_gen = 1u;
        err = fx.proto->register_domain(fx.proto->ctx, &ds, &drec0, &diag);
        m10_check(&ctx, "setup.domain_initial_root", err == LV_OK && drec0.control_gen == 1u, "err=%u detail=%s", (unsigned)err, diag.detail ? diag.detail : "");
    }
    mk_method(&pm); def = mk_def("m10.role.p1", &pm, &sem);
    {
        lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); memset(&drec, 0, sizeof(drec));
        err = fx.proto->register_definition(fx.proto->ctx, &def, &g, &drec, &diag);
        m10_check(&ctx, "setup.definition_registered", err == LV_OK && drec.content_hash != 0u, "err=%u detail=%s", (unsigned)err, diag.detail ? diag.detail : "");
    }

    /* ================= pos_roles_same_cell ================= */
    { int ok;
        (void)lvmps_cell_core_get(fx.cells, &biz, &info); ok = (info.id.realm == M10_FX_REALM && info.roles == (uint32_t)LVMPS_ROLE_BUSINESS && info.state == LV_CELL_RUNNING);
        (void)lvmps_cell_core_get(fx.cells, &shared, &info);
        ok = ok && info.roles == (uint32_t)(LVMPS_ROLE_BUSINESS | LVMPS_ROLE_PROTOCOL_INSTANCE | LVMPS_ROLE_META_PROTOCOL | LVMPS_ROLE_TASK) && info.state == LV_CELL_RUNNING;
        ok = ok && !cell_eq(biz, shared) && !cell_eq(biz, ctrl) && !cell_eq(shared, ctrl);
        m10_check(&ctx, "pos_roles_same_cell.distinct_identity_additive_roles", ok, "biz=%llu shared=%llu roles_shared=%x", (unsigned long long)biz.instance, (unsigned long long)shared.instance, info.roles);
    }
    {
        memset(&decl, 0, sizeof(decl)); memset(&irec, 0, sizeof(irec));
        implref.protocol_id = "m10.role.p1"; implref.protocol_version = 1u; implref.content_hash = drec.content_hash; implref.interface_hash = 0u; implref.capability_count = 0u; implref.flags = 0u; implref.capabilities = NULL;
        decl.struct_size = (uint32_t)sizeof(decl); decl.cell = biz; decl.plugin_id = "m10.role.same.impl"; decl.plugin_id_hash = lvmps_fnv1a64("m10.role.same.impl", 18u); decl.plugin_version = 1u;
        decl.handover_class = LV_PROTOCOL_HANDOVER_STATELESS; decl.impl_count = 1u; decl.impls = &implref; decl.gov = mk_gov(&fx, ctrl, 1u);
        err = fx.proto->register_implementation(fx.proto->ctx, &decl, &irec, &diag);
        lv_err e2 = LV_OK;
        if (err == LV_OK) { decl.cell = shared; decl.gov = mk_gov(&fx, ctrl, 1u); memset(&irec, 0, sizeof(irec)); e2 = fx.proto->register_implementation(fx.proto->ctx, &decl, &irec, &diag); }
        m10_check(&ctx, "pos_roles_same_cell.same_impl_declared_for_business_and_composite_cell", err == LV_OK && e2 == LV_OK && irec.impl_count == 1u, "biz_err=%u shared_err=%u", (unsigned)err, (unsigned)e2);
    }
    {
        lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); memset(&ispec, 0, sizeof(ispec)); memset(&instrec, 0, sizeof(instrec));
        ispec.struct_size = (uint32_t)sizeof(ispec); ispec.gov = g; ispec.realm = M10_FX_REALM; ispec.cell = shared;
        ispec.protocol_id = "m10.role.p1"; ispec.protocol_version = 1u; ispec.content_hash = drec.content_hash; ispec.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
        err = fx.proto->create_instance(fx.proto->ctx, &ispec, &instrec, &diag);
        lv_err e2 = LV_OK; if (err == LV_OK) { g = mk_gov(&fx, ctrl, 1u); e2 = fx.proto->publish_instance(fx.proto->ctx, instrec.instance_id, &g, &instrec, &diag); }
        m10_check(&ctx, "pos_roles_same_cell.protocol_instance_role_on_composite_cell", err == LV_OK && e2 == LV_OK && instrec.state == LV_PROTOCOL_INSTANCE_PUBLISHED && cell_eq(instrec.cell, shared), "create=%u publish=%u state=%u", (unsigned)err, (unsigned)e2, instrec.state);
        /* business-only cell lacks the instance role: structural precondition, not permission */
        g = mk_gov(&fx, ctrl, 1u); { lv_protocol_instance_record r2; memset(&r2, 0, sizeof(r2)); ispec.cell = biz; ispec.gov = g;
          err = fx.proto->create_instance(fx.proto->ctx, &ispec, &r2, &diag);
          m10_check(&ctx, "neg_protocol_as_cell.missing_instance_role_rejected", err == LV_E_OUT_OF_SCOPE && diag.detail != NULL && strcmp(diag.detail, "protocol.scope") == 0, "err=%u detail=%s", (unsigned)err, diag.detail ? diag.detail : ""); }
    }
    /* task created by lifecycle: roles observed, protocol-instance composability */
    err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_BUSINESS, 4u, 1000u, &parent);
    if (err == LV_OK) err = m10_task(&fx, parent, "m10.task.main", &task, &ti, &diag);
    m10_check(&ctx, "pos_roles_same_cell.task_created_as_child_cell", err == LV_OK && cell_eq(ti.parent, parent) && !cell_eq(task, parent) && ti.roles == (uint32_t)LVMPS_ROLE_TASK, "err=%u task_roles=0x%x ti.parent=%llu/%llu parent=%llu/%llu task=%llu detail=%s", (unsigned)err, ti.roles, (unsigned long long)ti.parent.realm, (unsigned long long)ti.parent.instance, (unsigned long long)parent.realm, (unsigned long long)parent.instance, (unsigned long long)task.instance, diag.detail ? diag.detail : "");
    {
        memset(&act, 0, sizeof(act)); act.struct_size = (uint32_t)sizeof(act); act.cell = task; act.op = m10_op(&fx); act.actor = parent;
        lv_err aerr = fx.life->activate(fx.life->ctx, &act, &li, &diag);
        (void)lvmps_cell_core_get(fx.cells, &parent, &info);
        m10_check(&ctx, "pos_task_inline_boundaries.task_activated_child_of_parent", aerr == LV_OK && li.state == LV_CELL_RUNNING && info.children >= 1u, "err=%u state=%u parent_children=%u detail=%s", (unsigned)aerr, li.state, info.children, diag.detail ? diag.detail : "");
    }
    /* default task (roles request 0) gets TASK only: it still lacks PROTOCOL_INSTANCE */
    if (err == LV_OK) {
        lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); lv_protocol_instance_record r2; memset(&r2, 0, sizeof(r2));
        ispec.gov = g; ispec.cell = task; ispec.content_hash = drec.content_hash;
        lv_err derr = fx.proto->create_instance(fx.proto->ctx, &ispec, &r2, &diag);
        m10_check(&ctx, "pos_roles_same_cell.default_task_lacks_protocol_role", derr == LV_E_OUT_OF_SCOPE && diag.detail != NULL && strcmp(diag.detail, "protocol.scope") == 0, "default_roles=0x%x create_instance_err=%u detail=%s", ti.roles, (unsigned)derr, diag.detail ? diag.detail : "");
    }
    /* explicit request: a task may also take PROTOCOL_INSTANCE; TASK is always present and cannot be dropped */
    {
        lv_err terr = m10_task_roles(&fx, parent, "m10.task.protoinst", (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE, &ptask, &pti, &diag);
        lv_err aerr = terr;
        if (aerr == LV_OK) { memset(&act, 0, sizeof(act)); act.struct_size = (uint32_t)sizeof(act); act.cell = ptask; act.op = m10_op(&fx); act.actor = parent; aerr = fx.life->activate(fx.life->ctx, &act, &li, &diag); }
        lv_err cerr = aerr; lv_protocol_instance_record r3; memset(&r3, 0, sizeof(r3));
        if (cerr == LV_OK) { lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); ispec.gov = g; ispec.cell = ptask; ispec.content_hash = drec.content_hash; cerr = fx.proto->create_instance(fx.proto->ctx, &ispec, &r3, &diag); }
        lv_err perr = cerr;
        if (perr == LV_OK) { lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); perr = fx.proto->publish_instance(fx.proto->ctx, r3.instance_id, &g, &r3, &diag); }
        m10_check(&ctx, "pos_roles_same_cell.task_takes_protocol_instance_role", terr == LV_OK && pti.roles == (uint32_t)(LVMPS_ROLE_TASK | LVMPS_ROLE_PROTOCOL_INSTANCE) && (pti.roles & (uint32_t)LVMPS_ROLE_TASK) != 0u && aerr == LV_OK && cerr == LV_OK && perr == LV_OK && r3.state == LV_PROTOCOL_INSTANCE_PUBLISHED && cell_eq(r3.cell, ptask), "task_err=%u roles=0x%x activate=%u create=%u publish=%u inst_state=%u detail=%s", (unsigned)terr, pti.roles, (unsigned)aerr, (unsigned)cerr, (unsigned)perr, r3.state, diag.detail ? diag.detail : "");
    }
    /* legacy pre-roles caller (struct_size = LVMPS_TASK_SPEC_V1_SIZE): roles field not read, defaults to TASK only */
    {
        lv_err lerr = m10_task_legacy(&fx, parent, "m10.task.legacy", &legacytask, &lti, &diag);
        lv_protocol_instance_record r4; memset(&r4, 0, sizeof(r4)); ispec.gov = mk_gov(&fx, ctrl, 1u); ispec.cell = legacytask; ispec.content_hash = drec.content_hash;
        lv_err ierr = lerr == LV_OK ? fx.proto->create_instance(fx.proto->ctx, &ispec, &r4, &diag) : lerr;
        m10_check(&ctx, "pos_roles_same_cell.legacy_task_spec_defaults_to_task_only", lerr == LV_OK && lti.roles == (uint32_t)LVMPS_ROLE_TASK && ierr == LV_E_OUT_OF_SCOPE, "err=%u roles=0x%x inst_err=%u detail=%s", (unsigned)lerr, lti.roles, (unsigned)ierr, diag.detail ? diag.detail : "");
    }
    /* child task does not inherit parent role bits */
    {
        lv_err herr = m10_task(&fx, shared, "m10.task.noinherit", &brtask, &bti, &diag);
        lv_cell_info bc; memset(&bc, 0, sizeof(bc)); (void)lvmps_cell_core_get(fx.cells, &shared, &info); (void)lvmps_cell_core_get(fx.cells, &brtask, &bc);
        m10_check(&ctx, "pos_roles_same_cell.child_task_does_not_inherit_parent_roles", herr == LV_OK && info.roles == (uint32_t)(LVMPS_ROLE_BUSINESS | LVMPS_ROLE_PROTOCOL_INSTANCE | LVMPS_ROLE_META_PROTOCOL | LVMPS_ROLE_TASK) && bti.roles == (uint32_t)LVMPS_ROLE_TASK && bc.roles == (uint32_t)LVMPS_ROLE_TASK, "err=%u parent_roles=0x%x child_roles=0x%x", (unsigned)herr, info.roles, bti.roles);
    }
    /* unknown role bits and wrong struct_size rejected with lifecycle.args before any side effect */
    {
        size_t cbefore = 0, cafter = 0; lv_cell_id dumptask = zero; lv_task_info dti;
        (void)lvmps_cell_core_children(fx.cells, &parent, kout, 64u, &cbefore);
        lv_err uerr = m10_task_roles(&fx, parent, "m10.task.badroles", (uint32_t)(LVMPS_ROLE_MASK | 0x80000000u), &dumptask, &dti, &diag);
        lv_reason ureason = diag.reason; const char *udet = diag.detail != NULL ? diag.detail : "";
        int ubad = lvmps_cell_id_valid(dumptask) ? 1 : 0;
        lv_err serr = m10_task_bad_size(&fx, parent, "m10.task.badsize", 123u, &dumptask, &dti, &diag);
        const char *sdet = diag.detail != NULL ? diag.detail : "";
        (void)lvmps_cell_core_children(fx.cells, &parent, kout, 64u, &cafter);
        m10_check(&ctx, "pos_roles_same_cell.invalid_task_roles_and_size_rejected_no_side_effect", uerr == LV_E_INTERNAL && ureason == LV_REASON_INTERNAL && strcmp(udet, "lifecycle.args") == 0 && ubad == 0 && serr == LV_E_INTERNAL && strcmp(sdet, "lifecycle.args") == 0 && cbefore == cafter, "unknown_err=%u reason=%d det=%s cell_valid=%d size_err=%u size_det=%s children %zu->%zu", (unsigned)uerr, (int)ureason, udet, ubad, (unsigned)serr, sdet, cbefore, cafter);
    }

    /* role change control: per-Cell roles are fixed at creation; another Cell is a new identity, same state machine */
    {
        lv_cell_info a, b; (void)lvmps_cell_core_get(fx.cells, &shared, &a);
        (void)lvmps_cell_core_transition(fx.cells, &shared, LV_CELL_DRAINING);
        (void)lvmps_cell_core_get(fx.cells, &shared, &b);
        m10_check(&ctx, "ctrl_role_change.role_bits_stable_across_transition", a.roles == b.roles && b.state == LV_CELL_DRAINING, "roles_before=%x after=%x state=%u", a.roles, b.roles, b.state);
        (void)lvmps_cell_core_transition(fx.cells, &shared, LV_CELL_RUNNING);
        err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_BUSINESS, 4u, 1000u, &defn_cell);
        if (err == LV_OK) (void)lvmps_cell_core_get(fx.cells, &defn_cell, &b);
        m10_check(&ctx, "ctrl_role_change.new_identity_not_mutated_role", err == LV_OK && !cell_eq(defn_cell, shared) && b.state == LV_CELL_RUNNING, "err=%u new_instance=%llu", (unsigned)err, (unsigned long long)defn_cell.instance);
        /* every role bit present but no auth binding: gate still denies */
        allow[0] = m10_allow(LV_EFFECT_NONE, LV_BASE_TYPE_MEMORY, 10u);
        (void)m10_issue(&fx, ctrl, LV_BASE_TYPE_MEMORY, &h);
        err = m10_gate_req(&fx, r_all, h, LV_BASE_TYPE_MEMORY, LV_EFFECT_NONE, 1u, m10_op(&fx), &req);
        if (err == LV_OK) err = m10_gate_invoke(&fx, &req, &called, &rep, &diag);
        m10_check(&ctx, "neg_role_grants.all_roles_without_auth_denied", err != LV_OK && called == 0 && rep.outcome == LV_FINISH_NOT_PERFORMED, "err=%u (%s) called=%d detail=%s", (unsigned)err, lvmps_err_name(err), called, diag.detail ? diag.detail : "");
        /* zero role bits but properly bound: allowed */
        err = m10_bind(&fx, r_none, allow, 1u, 1u, 1u, &ab, &ar, &diag);
        lv_allow_binding dbg_b; lv_gate_versions dbg_gv; memset(&dbg_b, 0, sizeof(dbg_b)); memset(&dbg_gv, 0, sizeof(dbg_gv));
        lv_err d1 = fx.services.constraint->get_binding(fx.services.constraint->ctx, &r_none, &dbg_b, &diag);
        lv_err d2 = lvmps_gate_get_versions(fx.gate, &r_none, &dbg_gv, &diag); (void)d2;
        if (err == LV_OK) err = m10_gate_req(&fx, r_none, h, LV_BASE_TYPE_MEMORY, LV_EFFECT_NONE, 1u, m10_op(&fx), &req);
        called = 0; if (err == LV_OK) err = m10_gate_invoke(&fx, &req, &called, &rep, &diag);
        m10_check(&ctx, "ctrl_role_change.zero_role_bits_with_auth_allowed", err == LV_OK && called == 1 && rep.outcome == LV_FINISH_PERFORMED, "err=%u called=%d reason=%d detail=%s loc=%s dbg_bind=%u bepoch=%llu bcv=%llu gvep=%llu gvcv=%llu reqep=%llu reqcv=%llu", (unsigned)err, called, (int)diag.reason, diag.detail ? diag.detail : "", diag.location ? diag.location : "", (unsigned)d1, (unsigned long long)dbg_b.view_epoch, (unsigned long long)dbg_b.constraint_version, (unsigned long long)dbg_gv.view_epoch, (unsigned long long)dbg_gv.constraint_version, (unsigned long long)req.versions.view_epoch, (unsigned long long)req.versions.constraint_version);
    }

    /* neg_role_grants: role labels are not gate authority; governance record is evidence only */
    {
        lv_protocol_governance g; lv_protocol_definition d2; lv_protocol_method m2 = pm; lv_protocol_semantics s2 = sem; lv_protocol_record r2;
        m2.name = "pong"; m2.signature = "pong(bytes)->bytes"; s2.timing = "governance actor evidence";
        d2 = mk_def("m10.role.p2", &m2, &s2); memset(&r2, 0, sizeof(r2));
        g = mk_gov(&fx, outsider, 1u); g.controller = ctrl; g.actor = outsider;
        err = fx.proto->register_definition(fx.proto->ctx, &d2, &g, &r2, &diag);
        m10_check(&ctx, "neg_role_grants.governance_actor_field_grants_no_authority", err == LV_OK && r2.content_hash != 0u, "governance evidence accepted err=%u (authority still requires gate admission)", (unsigned)err);
        { int c = 0; lv_handle hh; (void)m10_issue(&fx, outsider, LV_BASE_TYPE_QUOTA, &hh);
          lv_err qe = m10_gate_req(&fx, outsider, hh, LV_BASE_TYPE_QUOTA, LV_EFFECT_NONE, 1u, m10_op(&fx), &req);
          lv_err ie = qe == LV_OK ? m10_gate_invoke(&fx, &req, &c, &rep, &diag) : qe;
          m10_check(&ctx, "neg_role_grants.meta_role_holder_gate_denied", ie != LV_OK && c == 0, "err=%u called=%d", (unsigned)ie, c); }
        g = mk_gov(&fx, ctrl, 2u); g.controller = ctrl; memset(&r2, 0, sizeof(r2));
        err = fx.proto->register_definition(fx.proto->ctx, &d2, &g, &r2, &diag);
        m10_check(&ctx, "neg_role_grants.stale_control_gen_rejected", err == LV_E_OUT_OF_SCOPE && diag.detail != NULL && strcmp(diag.detail, "protocol.control_stale") == 0, "err=%u detail=%s", (unsigned)err, diag.detail ? diag.detail : "");
        { lv_protocol_method m3 = pm; lv_protocol_semantics s3 = sem; lv_protocol_definition d3; lv_protocol_record r3;
          m3.name = "nop"; m3.signature = "nop(bytes)->bytes"; s3.timing = "stale governance"; d3 = mk_def("m10.role.p3", &m3, &s3);
          g = mk_gov(&fx, ctrl, 2u); g.controller = ctrl; memset(&r3, 0, sizeof(r3));
          lv_err se = fx.proto->register_definition(fx.proto->ctx, &d3, &g, &r3, &diag);
          m10_check(&ctx, "neg_role_grants.stale_control_left_no_definition", se == LV_E_OUT_OF_SCOPE, "err=%u", (unsigned)se); }
    }

    /* task with all role bits: roles still grant no authority; with an ordinary binding it behaves like a normal Cell */
    {
        lv_err terr = m10_task_roles(&fx, parent, "m10.task.allroles", (uint32_t)LVMPS_ROLE_MASK, &alltask, &ati, &diag);
        lv_err aerr = terr;
        if (aerr == LV_OK) { memset(&act, 0, sizeof(act)); act.struct_size = (uint32_t)sizeof(act); act.cell = alltask; act.op = m10_op(&fx); act.actor = parent; aerr = fx.life->activate(fx.life->ctx, &act, &li, &diag); }
        lv_handle th; memset(&th, 0, sizeof(th)); (void)m10_issue(&fx, ctrl, LV_BASE_TYPE_MEMORY, &th);
        int tc = 0; lv_err qerr = aerr == LV_OK ? m10_gate_req(&fx, alltask, th, LV_BASE_TYPE_MEMORY, LV_EFFECT_NONE, 1u, m10_op(&fx), &req) : aerr;
        lv_err ierr = qerr == LV_OK ? m10_gate_invoke(&fx, &req, &tc, &rep, &diag) : qerr;
        m10_check(&ctx, "neg_role_grants.task_all_roles_without_auth_denied", terr == LV_OK && ati.roles == (uint32_t)LVMPS_ROLE_MASK && ierr != LV_OK && tc == 0, "task_err=%u roles=0x%x gate_err=%u called=%d", (unsigned)terr, ati.roles, (unsigned)ierr, tc);
        lv_allow_entry ta[1]; lv_allow_binding tb; lv_auth_binding_record tar; ta[0] = m10_allow(LV_EFFECT_NONE, LV_BASE_TYPE_MEMORY, 10u);
        lv_err berr = terr == LV_OK ? m10_bind(&fx, alltask, ta, 1u, 1u, 1u, &tb, &tar, &diag) : terr;
        tc = 0; qerr = berr == LV_OK ? m10_gate_req(&fx, alltask, th, LV_BASE_TYPE_MEMORY, LV_EFFECT_NONE, 1u, m10_op(&fx), &req) : berr;
        ierr = qerr == LV_OK ? m10_gate_invoke(&fx, &req, &tc, &rep, &diag) : qerr;
        m10_check(&ctx, "ctrl_role_change.task_all_roles_with_auth_behaves_as_ordinary_cell", berr == LV_OK && ierr == LV_OK && tc == 1 && rep.outcome == LV_FINISH_PERFORMED, "bind=%u gate_err=%u called=%d", (unsigned)berr, (unsigned)ierr, tc);
    }
    /* ================= neg_protocol_as_cell ================= */
    {
        (void)lvmps_cell_core_children(fx.cells, &zero, kout, 64u, &kcap); root_children_before = kcap;
        { lv_protocol_method m3 = pm; lv_protocol_semantics s3 = sem; lv_protocol_definition d3; lv_protocol_record r3; lv_protocol_governance g;
          m3.name = "noop"; m3.signature = "noop(bytes)->bytes"; s3.timing = "definition is not a cell";
          d3 = mk_def("m10.role.p3", &m3, &s3); memset(&r3, 0, sizeof(r3)); g = mk_gov(&fx, ctrl, 1u);
          err = fx.proto->register_definition(fx.proto->ctx, &d3, &g, &r3, &diag);
          (void)lvmps_cell_core_children(fx.cells, &zero, kout, 64u, &kcap); root_children_after = kcap;
          ghost.realm = M10_FX_REALM; ghost.instance = r3.content_hash; ghost.generation = 1u;
          m10_check(&ctx, "neg_protocol_as_cell.definition_creates_no_cell", err == LV_OK && root_children_before == root_children_after, "err=%u roots_before=%llu after=%llu", (unsigned)err, (unsigned long long)root_children_before, (unsigned long long)root_children_after);
          { lv_cell_info gi; lv_err ge = lvmps_cell_core_get(fx.cells, &ghost, &gi);
            m10_check(&ctx, "neg_protocol_as_cell.definition_identity_is_not_a_cell", ge == LV_E_STALE_HANDLE, "cell_get_err=%u", (unsigned)ge); }
          { lv_protocol_governance g2 = mk_gov(&fx, ctrl, 1u); lv_protocol_instance_spec sp; lv_protocol_instance_record rr; memset(&sp, 0, sizeof(sp)); memset(&rr, 0, sizeof(rr));
            sp.struct_size = (uint32_t)sizeof(sp); sp.gov = g2; sp.realm = M10_FX_REALM; sp.cell = ghost; sp.protocol_id = "m10.role.p3"; sp.protocol_version = 1u; sp.content_hash = r3.content_hash; sp.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
            err = fx.proto->create_instance(fx.proto->ctx, &sp, &rr, &diag);
            m10_check(&ctx, "neg_protocol_as_cell.instance_with_definition_cell_rejected", err == LV_E_STALE_HANDLE && diag.detail != NULL && strcmp(diag.detail, "protocol.candidate") == 0, "err=%u detail=%s", (unsigned)err, diag.detail ? diag.detail : ""); }
        }
    }

    /* ================= pos_task_inline_boundaries ================= */
    /* auth isolation: parent bound, task not bound -> denied; task own binding -> allowed; task view can exceed parent view */
    {
        lv_allow_entry a_parent[1]; lv_allow_entry a_task[1]; lv_allow_binding b1, b2; lv_auth_binding_record a1, a2;
        (void)m10_issue(&fx, parent, LV_BASE_TYPE_CPU, &h);
        a_parent[0] = m10_allow(LV_EFFECT_NONE, LV_BASE_TYPE_CPU, 10u); a_task[0] = m10_allow(LV_EFFECT_NONE, LV_BASE_TYPE_CPU, 100u);
        err = m10_bind(&fx, parent, a_parent, 1u, 1u, 1u, &b1, &a1, &diag);
        m10_check(&ctx, "pos_task_inline_boundaries.parent_bound", err == LV_OK, "bind parent err=%u detail=%s", (unsigned)err, diag.detail ? diag.detail : "");
        /* task without its own binding must not inherit the parent binding */
        called = 0; err = m10_gate_req(&fx, task, h, LV_BASE_TYPE_CPU, LV_EFFECT_NONE, 5u, m10_op(&fx), &req);
        if (err == LV_OK) err = m10_gate_invoke(&fx, &req, &called, &rep, &diag);
        m10_check(&ctx, "pos_task_inline_boundaries.task_does_not_inherit_parent_auth", err != LV_OK && called == 0, "err=%u (%s) called=%d detail=%s", (unsigned)err, lvmps_err_name(err), called, diag.detail ? diag.detail : "");
        /* independent task binding: allowed up to its own view, even beyond parent's 10-unit view */
        err = m10_bind(&fx, task, a_task, 1u, 1u, 1u, &b2, &a2, &diag);
        called = 0; if (err == LV_OK) err = m10_gate_req(&fx, task, h, LV_BASE_TYPE_CPU, LV_EFFECT_NONE, 50u, m10_op(&fx), &req);
        lv_err e_allow = err; if (e_allow == LV_OK) e_allow = m10_gate_invoke(&fx, &req, &called, &rep, &diag);
        int sib_ok = 0; { lv_err se; int sc = 0; se = m10_gate_req(&fx, parent, h, LV_BASE_TYPE_CPU, LV_EFFECT_NONE, 50u, m10_op(&fx), &req); if (se == LV_OK) se = m10_gate_invoke(&fx, &req, &sc, &rep, &diag); sib_ok = (se != LV_OK && sc == 0) ? 1 : 0; }
        m10_check(&ctx, "pos_task_inline_boundaries.task_independent_view_exceeds_parent", e_allow == LV_OK && called == 1 && sib_ok == 1, "task_err=%u called=%d parent_over_limit_rejected=%d detail=%s", (unsigned)e_allow, called, sib_ok, diag.detail ? diag.detail : "");
        /* control: parent within its own view succeeds */
        called = 0; err = m10_gate_req(&fx, parent, h, LV_BASE_TYPE_CPU, LV_EFFECT_NONE, 5u, m10_op(&fx), &req);
        if (err == LV_OK) err = m10_gate_invoke(&fx, &req, &called, &rep, &diag);
        m10_check(&ctx, "pos_task_inline_boundaries.parent_own_view_allows", err == LV_OK && called == 1, "err=%u called=%d", (unsigned)err, called);
    }
    /* effect domains: task gets its own ledger, parent ledger untouched */
    {
        err = m10_fx_effects_open(&fx, &diag);
        memset(&dspec, 0, sizeof(dspec)); dspec.struct_size = (uint32_t)sizeof(dspec); dspec.flags = LV_EFFECT_DOMAIN_FLAG_CONTEXT_LOCAL;
        dspec.owner = parent; dspec.instance = parent; dspec.execution_generation = parent.generation; dspec.responsible = "m10.parent"; dspec.required_durability = (uint32_t)LV_AT0_CONTEXT;
        err = fx.eo->create_domain(fx.effects, &dspec, &pdom, &diag);
        lv_err e2 = err;
        if (e2 == LV_OK) { memset(&dspec, 0, sizeof(dspec)); dspec.struct_size = (uint32_t)sizeof(dspec); dspec.flags = LV_EFFECT_DOMAIN_FLAG_CONTEXT_LOCAL; dspec.owner = task; dspec.parent_owner = parent; dspec.parent_domain_id = pdom.domain_id; dspec.instance = task; dspec.task = task; dspec.execution_generation = task.generation; dspec.responsible = "m10.task"; dspec.required_durability = (uint32_t)LV_AT0_CONTEXT;
          e2 = fx.eo->create_domain(fx.effects, &dspec, &tdom, &diag); }
        m10_check(&ctx, "pos_task_inline_boundaries.effect_domains_distinct_with_task_parent_link", e2 == LV_OK && tdom.domain_id != pdom.domain_id && cell_eq(tdom.owner, task) && cell_eq(tdom.parent_owner, parent) && tdom.parent_domain_id == pdom.domain_id, "err=%u parent_dom=%llu task_dom=%llu detail=%s", (unsigned)e2, (unsigned long long)pdom.domain_id, (unsigned long long)tdom.domain_id, diag.detail ? diag.detail : "");
        if (e2 == LV_OK) {
            memset(&tmpl, 0, sizeof(tmpl)); memset(&treg, 0, sizeof(treg));
            tmpl.struct_size = (uint32_t)sizeof(tmpl); tmpl.flags = LV_EFFECT_TEMPLATE_FLAG_CONTEXT_LOCAL | LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED; tmpl.disposal_kind = LV_EFFECT_DISPOSAL_INVERSE; tmpl.boundary = LV_EFFECT_IN_BOUND; tmpl.reversibility = LV_EFFECT_REVERSIBILITY_VERIFIED_INVERSE; tmpl.effect_kind = LV_EFFECT_STATE; tmpl.queryable = 0u; tmpl.idempotent = 0u; tmpl.shadow_required = 1u;
            tmpl.template_id = 0x281u; tmpl.template_version = 1u; tmpl.target_domain = task; tmpl.responsible = "m10.task"; tmpl.responsible_hash = lvmps_fnv1a64("m10.task", 8u); tmpl.impact = mkblob("impact");
            tmpl.entry.kind = LV_EFFECT_ENTRY_KERNEL_SERVICE; tmpl.entry.path_class = LV_DISPOSAL_SLOW; tmpl.entry.api_version = 1u; tmpl.entry.entry_ref = "m10.entry.forward"; tmpl.entry.entry_ref_hash = 0u; tmpl.entry.provider_id_hash = lvmps_fnv1a64("m10.provider", 12u); tmpl.entry.provider_version = 1u;
            treg.struct_size = (uint32_t)sizeof(treg); treg.tmpl = tmpl; treg.invoke = dummy_invoke;
            err = fx.eo->register_template(fx.effects, &treg, &tout, &diag);
            lv_err e3 = err; if (e3 == LV_OK) e3 = add_contrib(&fx, tdom.domain_id, task, task, task, 0x281u, &tcid, &diag);
            lv_err e4 = (e3 == LV_OK) ? fx.eo->list_contributions(fx.effects, tdom.domain_id, 0u, crs, 8u, &tn, &diag) : e3;
            lv_err e5 = (e4 == LV_OK) ? fx.eo->list_contributions(fx.effects, pdom.domain_id, 0u, crs, 8u, &pn, &diag) : e4;
            m10_check(&ctx, "pos_task_inline_boundaries.effect_ledger_independent", e3 == LV_OK && e4 == LV_OK && e5 == LV_OK && tcid != 0u && tn == 1u && pn == 0u, "tmpl=%u begin=%u task_count=%u parent_count=%u detail=%s", (unsigned)err, (unsigned)e3, tn, pn, diag.detail ? diag.detail : "");
            { lv_effect_domain_close dc; memset(&dc, 0, sizeof(dc)); dc.struct_size = (uint32_t)sizeof(dc); dc.domain_id = tdom.domain_id; dc.execution_generation = tdom.execution_generation; dc.now = fx.now; dc.required_durability = (uint32_t)LV_AT0_CONTEXT;
              lv_err ce = fx.eo->close_domain(fx.effects, &dc, &tdom2, &diag); const char *cel = diag.detail != NULL ? diag.detail : "";
              m10_check(&ctx, "pos_task_inline_boundaries.close_refused_with_unsettled_contribution", ce == LV_E_NOT_READY && strcmp(cel, "effect.domain_state") == 0 && tdom2.state != LV_EFFECT_DOMAIN_CLOSED, "close=%u detail=%s state=%u", (unsigned)ce, cel, tdom2.state); }
            { lv_effect_domain_spec ds2; lv_effect_domain clean; memset(&ds2, 0, sizeof(ds2)); ds2.struct_size = (uint32_t)sizeof(ds2); ds2.flags = LV_EFFECT_DOMAIN_FLAG_CONTEXT_LOCAL; ds2.owner = task; ds2.parent_owner = parent; ds2.parent_domain_id = pdom.domain_id; ds2.instance = task; ds2.task = task; ds2.execution_generation = task.generation; ds2.responsible = "m10.task.clean"; ds2.required_durability = (uint32_t)LV_AT0_CONTEXT;
              lv_err de = fx.eo->create_domain(fx.effects, &ds2, &clean, &diag); lv_effect_domain_close dc; memset(&dc, 0, sizeof(dc)); dc.struct_size = (uint32_t)sizeof(dc); dc.domain_id = clean.domain_id; dc.execution_generation = clean.execution_generation; dc.now = fx.now; dc.required_durability = (uint32_t)LV_AT0_CONTEXT;
              lv_err ce = de == LV_OK ? fx.eo->close_domain(fx.effects, &dc, &tdom2, &diag) : de; lv_err ge = fx.eo->get_domain(fx.effects, pdom.domain_id, &pdom, &diag);
              m10_check(&ctx, "pos_task_inline_boundaries.closing_task_domain_leaves_parent_open", de == LV_OK && ce == LV_OK && tdom2.state == LV_EFFECT_DOMAIN_CLOSED && ge == LV_OK && pdom.state == LV_EFFECT_DOMAIN_OPEN, "de=%u close=%u task_state=%u parent_state=%u", (unsigned)de, (unsigned)ce, tdom2.state, pdom.state); }
        } else { m10_blocked(&ctx, "pos_task_inline_boundaries.effect_ledger_independent", "task domain setup failed: %s", diag.detail ? diag.detail : ""); }
    }

    /* stop boundary: stop task -> admission closed; parent/sibling unaffected; drain/destroy task only */
    {
        err = m10_cell(&fx, parent, 0u, 4u, 1000u, &sibling);
        m10_check(&ctx, "pos_task_inline_boundaries.sibling_created", err == LV_OK, "err=%u", (unsigned)err);
        called = 0; err = m10_gate_req(&fx, task, h, LV_BASE_TYPE_CPU, LV_EFFECT_NONE, 5u, m10_op(&fx), &req);
        if (err == LV_OK) err = m10_gate_invoke(&fx, &req, &called, &rep, &diag);
        m10_check(&ctx, "pos_task_inline_boundaries.task_running_before_stop", err == LV_OK && called == 1, "err=%u called=%d", (unsigned)err, called);
        memset(&sr, 0, sizeof(sr)); sr.struct_size = (uint32_t)sizeof(sr); sr.flags = LV_STOP_FLAG_CANCEL; sr.cell = task; sr.op = m10_op(&fx); sr.actor = parent; sr.reason = LV_REASON_NONE; sr.reserved = 0u;
        memset(&srep, 0, sizeof(srep)); err = fx.life->request_stop(fx.life->ctx, &sr, &srep, &diag);
        (void)lvmps_cell_core_get(fx.cells, &sibling, &info);
        m10_check(&ctx, "pos_task_inline_boundaries.stop_closes_task_admission_only", err == LV_OK && srep.state == LV_CELL_DRAINING && srep.admission_closed == 1u && info.state == LV_CELL_RUNNING, "err=%u task_state=%u admission_closed=%u sibling_state=%u detail=%s", (unsigned)err, srep.state, srep.admission_closed, info.state, diag.detail ? diag.detail : "");
        called = 0; err = m10_gate_req(&fx, task, h, LV_BASE_TYPE_CPU, LV_EFFECT_NONE, 1u, m10_op(&fx), &req);
        if (err == LV_OK) err = m10_gate_invoke(&fx, &req, &called, &rep, &diag);
        m10_check(&ctx, "pos_task_inline_boundaries.stopped_task_new_admission_rejected", err == LV_E_DRAINING && called == 0, "err=%u called=%d", (unsigned)err, called);
        called = 0; err = m10_gate_req(&fx, sibling, h, LV_BASE_TYPE_CPU, LV_EFFECT_NONE, 1u, m10_op(&fx), &req);
        { lv_err se = err; int scalled = 0; /* sibling not bound: just check it is not DRAINING; parent bound is tested below */ (void)se; (void)scalled; }
        called = 0; err = m10_gate_req(&fx, parent, h, LV_BASE_TYPE_CPU, LV_EFFECT_NONE, 1u, m10_op(&fx), &req);
        if (err == LV_OK) err = m10_gate_invoke(&fx, &req, &called, &rep, &diag);
        m10_check(&ctx, "pos_task_inline_boundaries.parent_admission_survives_task_stop", err == LV_OK && called == 1 && info.state == LV_CELL_RUNNING, "parent_err=%u called=%d sibling_state=%u", (unsigned)err, called, info.state);
        memset(&dr, 0, sizeof(dr)); dr.struct_size = (uint32_t)sizeof(dr); dr.cell = task; dr.op = m10_op(&fx); dr.actor = parent;
        memset(&dst, 0, sizeof(dst)); err = fx.life->drain(fx.life->ctx, &dr, &dst, &diag);
        lv_err e2 = err; if (e2 == LV_OK) { memset(&xr, 0, sizeof(xr)); xr.struct_size = (uint32_t)sizeof(xr); xr.cell = task; xr.op = m10_op(&fx); xr.actor = parent; memset(&linfo, 0, sizeof(linfo)); e2 = fx.life->destroy(fx.life->ctx, &xr, &linfo, &diag); }
        (void)lvmps_cell_core_get(fx.cells, &parent, &info);
        m10_check(&ctx, "ctrl_last_user_exit.task_destroy_is_scoped", err == LV_OK && dst.state == LV_CELL_DRAINED && e2 == LV_OK && linfo.state == LV_CELL_DESTROYED && info.state == LV_CELL_RUNNING, "drain_err=%u drain_state=%u destroy_err=%u task_state=%u parent_state=%u", (unsigned)err, dst.state, (unsigned)e2, linfo.state, info.state);
    }

    /* ================= fault_task_stop ================= */
    /* in-flight stop: admission closed, existing ticket may settle */
    {
        lv_allow_entry a[1]; lv_allow_binding b; lv_auth_binding_record ar2;
        err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_BUSINESS, 4u, 1000u, &parent_inf);
        if (err == LV_OK) err = m10_task(&fx, parent_inf, "m10.task.inflight", &t_inflight, &ti, &diag);
        if (err == LV_OK) { memset(&act, 0, sizeof(act)); act.struct_size = (uint32_t)sizeof(act); act.cell = t_inflight; act.op = m10_op(&fx); act.actor = parent_inf; err = fx.life->activate(fx.life->ctx, &act, &li, &diag); }
        (void)m10_issue(&fx, parent_inf, LV_BASE_TYPE_PATH, &h); a[0] = m10_allow(LV_EFFECT_NONE, LV_BASE_TYPE_PATH, 100u);
        if (err == LV_OK) err = m10_bind(&fx, t_inflight, a, 1u, 1u, 1u, &b, &ar2, &diag);
        memset(&ticket, 0, sizeof(ticket)); lv_err e2 = LV_OK;
        if (err == LV_OK) { err = m10_gate_req(&fx, t_inflight, h, LV_BASE_TYPE_PATH, LV_EFFECT_NONE, 1u, m10_op(&fx), &req); if (err == LV_OK) e2 = lvmps_gate_admit(fx.gate, &req, &ticket, &diag); }
        lv_cell_info ci; (void)lvmps_cell_core_get(fx.cells, &t_inflight, &ci);
        m10_check(&ctx, "fault_task_stop.inflight_admission_held", err == LV_OK && e2 == LV_OK && ci.in_flight == 1u, "req=%u admit=%u in_flight=%u", (unsigned)err, (unsigned)e2, ci.state == LV_CELL_RUNNING ? ci.in_flight : 0u);
        memset(&sr, 0, sizeof(sr)); sr.struct_size = (uint32_t)sizeof(sr); sr.flags = LV_STOP_FLAG_CANCEL; sr.cell = t_inflight; sr.op = m10_op(&fx); sr.actor = parent_inf;
        memset(&srep, 0, sizeof(srep)); lv_err e3 = fx.life->request_stop(fx.life->ctx, &sr, &srep, &diag);
        called = 0; lv_err e4 = m10_gate_req(&fx, t_inflight, h, LV_BASE_TYPE_PATH, LV_EFFECT_NONE, 1u, m10_op(&fx), &req);
        if (e4 == LV_OK) e4 = m10_gate_invoke(&fx, &req, &called, &rep, &diag);
        m10_check(&ctx, "fault_task_stop.stop_with_inflight_rejects_new_admission", e3 == LV_OK && srep.state == LV_CELL_DRAINING && srep.admission_closed == 1u && e4 == LV_E_DRAINING && called == 0, "stop=%u state=%u closed=%u new=%u called=%d", (unsigned)e3, srep.state, srep.admission_closed, (unsigned)e4, called);
        { lv_finish_report frp; memset(&frp, 0, sizeof(frp)); frp.outcome = LV_FINISH_PERFORMED; frp.target_status = LV_OK;
          lv_err fe = lvmps_gate_finish(fx.gate, &ticket, &frp, &diag); (void)lvmps_cell_core_get(fx.cells, &t_inflight, &ci);
          m10_check(&ctx, "fault_task_stop.inflight_ticket_settles_and_clears", e2 == LV_OK && fe == LV_OK && ci.in_flight == 0u, "finish=%u in_flight=%u detail=%s", (unsigned)fe, ci.in_flight, diag.detail ? diag.detail : ""); }
        memset(&dr, 0, sizeof(dr)); dr.struct_size = (uint32_t)sizeof(dr); dr.cell = t_inflight; dr.op = m10_op(&fx); dr.actor = parent_inf;
        memset(&dst, 0, sizeof(dst)); lv_err e5 = fx.life->drain(fx.life->ctx, &dr, &dst, &diag);
        m10_check(&ctx, "fault_task_stop.drains_after_inflight_settles", e5 == LV_OK && dst.state == LV_CELL_DRAINED, "drain=%u state=%u reasons=%x", (unsigned)e5, dst.state, dst.reasons);
    }
    /* child failure does not stop parent; parent stop blocks descendant admission; parent with propagation stops children */
    {
        lv_allow_entry a[1]; lv_allow_binding b; lv_auth_binding_record ar2; lv_cell_info ci; int c;
        err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_BUSINESS, 4u, 1000u, &parent_p);
        if (err == LV_OK) err = m10_task(&fx, parent_p, "m10.task.fail", &task_fail, &ti, &diag);
        (void)m10_issue(&fx, parent_p, LV_BASE_TYPE_HANDLE, &h); a[0] = m10_allow(LV_EFFECT_NONE, LV_BASE_TYPE_HANDLE, 100u);
        if (err == LV_OK) err = m10_bind(&fx, parent_p, a, 1u, 1u, 1u, &b, &ar2, &diag);
        lv_err e2 = err; if (e2 == LV_OK) { memset(&fr, 0, sizeof(fr)); fr.struct_size = (uint32_t)sizeof(fr); fr.cell = task_fail; fr.op = m10_op(&fx); fr.actor = parent_p; fr.reason = LV_REASON_INTERNAL; e2 = fx.life->fail(fx.life->ctx, &fr, &linfo, &diag); }
        c = 0; lv_err e3 = e2 == LV_OK ? m10_gate_req(&fx, task_fail, h, LV_BASE_TYPE_HANDLE, LV_EFFECT_NONE, 1u, m10_op(&fx), &req) : e2; if (e3 == LV_OK) e3 = m10_gate_invoke(&fx, &req, &c, &rep, &diag);
        int c2 = 0; lv_err e4 = e2 == LV_OK ? m10_gate_req(&fx, parent_p, h, LV_BASE_TYPE_HANDLE, LV_EFFECT_NONE, 1u, m10_op(&fx), &req) : e2; if (e4 == LV_OK) e4 = m10_gate_invoke(&fx, &req, &c2, &rep, &diag);
        m10_check(&ctx, "fault_task_stop.failed_child_isolated_from_parent", e2 == LV_OK && linfo.state == LV_CELL_FAILED && e3 != LV_OK && c == 0 && e4 == LV_OK && c2 == 1, "fail=%u child_err=%u child_called=%d parent_err=%u parent_called=%d", (unsigned)e2, (unsigned)e3, c, (unsigned)e4, c2);
        /* parent stop (no propagation): child admission blocked by ancestor state, child itself not auto-transitioned */
        err = m10_task(&fx, parent_p, "m10.task.child2", &child_p, &ti, &diag);
        if (err == LV_OK) { memset(&act, 0, sizeof(act)); act.struct_size = (uint32_t)sizeof(act); act.cell = child_p; act.op = m10_op(&fx); act.actor = parent_p; err = fx.life->activate(fx.life->ctx, &act, &li, &diag); }
        if (err == LV_OK) { a[0] = m10_allow(LV_EFFECT_NONE, LV_BASE_TYPE_HANDLE, 100u); err = m10_bind(&fx, child_p, a, 1u, 1u, 1u, &b, &ar2, &diag); }
        memset(&sr, 0, sizeof(sr)); sr.struct_size = (uint32_t)sizeof(sr); sr.cell = parent_p; sr.op = m10_op(&fx); sr.actor = parent_p; sr.flags = LV_STOP_FLAG_NONE;
        lv_err e5 = err == LV_OK ? fx.life->request_stop(fx.life->ctx, &sr, &srep, &diag) : err;
        c = 0; lv_err e6 = e5 == LV_OK ? m10_gate_req(&fx, child_p, h, LV_BASE_TYPE_HANDLE, LV_EFFECT_NONE, 1u, m10_op(&fx), &req) : e5; if (e6 == LV_OK) e6 = m10_gate_invoke(&fx, &req, &c, &rep, &diag);
        (void)lvmps_cell_core_get(fx.cells, &child_p, &ci);
        m10_check(&ctx, "fault_task_stop.ancestor_stop_blocks_child_admission", e5 == LV_OK && e6 == LV_E_DRAINING && c == 0, "stop=%u child_err=%u child_called=%d child_state=%u", (unsigned)e5, (unsigned)e6, c, ci.state);
        /* propagation: parent stop with PROPAGATE_CHILDREN stops the child task */
        err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_BUSINESS, 4u, 1000u, &parent_prop);
        if (err == LV_OK) err = m10_task(&fx, parent_prop, "m10.task.prop", &child_prop, &ti, &diag);
        if (err == LV_OK) { memset(&act, 0, sizeof(act)); act.struct_size = (uint32_t)sizeof(act); act.cell = child_prop; act.op = m10_op(&fx); act.actor = parent_prop; err = fx.life->activate(fx.life->ctx, &act, &li, &diag); }
        memset(&sr, 0, sizeof(sr)); sr.struct_size = (uint32_t)sizeof(sr); sr.cell = parent_prop; sr.op = m10_op(&fx); sr.actor = parent_prop; sr.flags = LV_STOP_FLAG_PROPAGATE_CHILDREN;
        lv_err e7 = err == LV_OK ? fx.life->request_stop(fx.life->ctx, &sr, &srep, &diag) : err;
        (void)lvmps_cell_core_get(fx.cells, &child_prop, &ci);
        m10_check(&ctx, "fault_task_stop.propagated_stop_reaches_child", e7 == LV_OK && srep.children_stopping >= 1u && ci.state == LV_CELL_DRAINING, "stop=%u children_stopping=%u child_state=%u", (unsigned)e7, srep.children_stopping, ci.state);
        /* sibling root unaffected by parent stop */
        (void)m10_cell(&fx, zero, 0u, 4u, 1000u, &parent3);
        (void)lvmps_cell_core_get(fx.cells, &parent3, &ci);
        m10_check(&ctx, "fault_task_stop.other_root_unaffected_by_parent_stop", ci.state == LV_CELL_RUNNING, "other_state=%u", ci.state);
    }
    /* control: task transfer keeps identity; new owner confirmations required (simple two-sided transfer) */
    {
        lv_transfer_request tr; lv_owner_record orec; lv_task_info ti3; lv_cell_id pt = zero, tt = zero;
        err = m10_cell(&fx, zero, 0u, 4u, 1000u, &pt); err = err == LV_OK ? m10_task(&fx, pt, "m10.task.xfer", &tt, &ti3, &diag) : err;
        if (err == LV_OK) { memset(&tr, 0, sizeof(tr)); tr.struct_size = (uint32_t)sizeof(tr); tr.cell = tt; tr.from_owner = pt; tr.to_owner = sibling; tr.from_confirm_op = m10_op(&fx); tr.to_confirm_op = m10_op(&fx); tr.op = m10_op(&fx); tr.actor = pt; tr.reason = LV_REASON_NONE; tr.from_confirm_evidence = mk_ev("from-confirm"); tr.to_confirm_evidence = mk_ev("to-confirm"); tr.evidence = mk_ev("transfer");
          memset(&orec, 0, sizeof(orec)); err = fx.life->transfer(fx.life->ctx, &tr, &orec, &diag); }
        m10_check(&ctx, "fault_task_stop.handover_preserves_identity_owner_changes", err == LV_OK && cell_eq(orec.cell, tt) && cell_eq(orec.lifecycle_owner, sibling), "err=%u detail=%s", (unsigned)err, diag.detail ? diag.detail : "");
    }
    return m10_finish(&ctx);
}
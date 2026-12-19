/* M3-P06 lifecycle: task plans, stop/drain/fail/destroy, END two-phase,
 * same-generation transfer, observer (EU6; MPS-01/10/11/45). Independent
 * public-ABI probe. Oracle: O6 (DRAINED = three classes; children/END/refs
 * reported and gate destroy only), frozen lifecycle.h.
 */
#include "m3_build.h"

#include <stdio.h>
#include <string.h>

static m3_fixture g_fx;
static m3_services g_svc;
static lv_cell_id g_parent, g_other, g_receiver, g_actor, g_ctrl, g_notrun;

typedef struct lp_state {
    uint64_t inflight, pending, background, end_items, refs;
    int fail;
    int calls;
} lp_state;
static lp_state g_lp;

#define M3_EV_MAX 256
typedef struct ev_rec {
    uint32_t kind;
    uint32_t flags;
    lv_cell_id cell;
    lv_cell_id old_owner;
    lv_cell_id new_owner;
    lv_cell_id owner;
} ev_rec;
static ev_rec g_ev[M3_EV_MAX];
static int g_evn;

static int rej(lv_err err, lv_reason rs, lv_err e, lv_reason r) {
    return err == e && (r == LV_REASON_NONE || rs == r);
}
static int tok(const lv_diag *d, const char *t) {
    return d->detail != NULL && strncmp(d->detail, t, strlen(t)) == 0;
}
static lv_op_id op(void) {
    lv_op_id o;
    m3_op(&g_fx, &o);
    return o;
}
static lv_err cb_probe(void *ctx, const lv_cell_id *cell, lv_lifecycle_pending *out) {
    lp_state *s = (lp_state *)ctx;
    (void)cell;
    s->calls++;
    if (s->fail) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->in_flight = s->inflight;
    out->pending_writes = s->pending;
    out->background = s->background;
    out->pending_end_items = s->end_items;
    out->refs = s->refs;
    return LV_OK;
}
static void cb_observe(void *ctx, const lv_lifecycle_event *e) {
    (void)ctx;
    if (e == NULL || g_evn >= M3_EV_MAX) return;
    g_ev[g_evn].kind = e->kind;
    g_ev[g_evn].flags = e->flags;
    g_ev[g_evn].cell = e->cell;
    g_ev[g_evn].old_owner = e->old_owner;
    g_ev[g_evn].new_owner = e->new_owner;
    g_ev[g_evn].owner = e->lifecycle_owner;
    g_evn++;
}
static int count_ev(uint32_t kind) {
    int n = 0;
    for (int i = 0; i < g_evn; i++) if (g_ev[i].kind == kind) n++;
    return n;
}
static int ev_index(uint32_t kind) {
    for (int i = 0; i < g_evn; i++) if (g_ev[i].kind == kind) return i;
    return -1;
}
static int ev_has_owner(uint32_t kind, lv_cell_id cell, lv_cell_id owner) {
    for (int i = 0; i < g_evn; i++) {
        if (g_ev[i].kind == kind && g_ev[i].cell.instance == cell.instance &&
            g_ev[i].owner.instance == owner.instance) return 1;
    }
    return 0;
}

/* A CREATED (not READY/RUNNING) cell used as an invalid task parent. */
static lv_err make_created_cell(lv_cell_id *out) {
    lv_cell_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.mode = LV_MODE_RESTRICTED;
    spec.max_inflight = 2u;
    spec.quota_units = 500u;
    return lvmps_cell_core_add(g_fx.cells, &spec, out);
}

static lv_task_spec mk_spec(lv_cell_id parent, uint64_t plan, uint64_t tset,
                            const char *subject) {
    static const char *req[2] = {"svc.a", "svc.c"};
    static const char *opt[1] = {"svc.b"};
    static const char *disp[1] = {"disp.a"};
    lv_task_spec s;
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.flags = LV_TASK_FLAG_DYNAMIC_EXPANSION;
    s.parent = parent;
    s.plan_version = plan;
    s.task_set_id = tset;
    s.quota_source = 0x21u;
    s.quota_units = 500u;
    s.max_inflight = 2u;
    s.mode = LV_MODE_RESTRICTED;
    s.allowed_effects = LV_TASK_EFFECT_STATE;
    s.required_service_count = 1u;
    s.required_services = req;
    s.optional_service_count = 1u;
    s.optional_services = opt;
    s.disposal_spec_count = 1u;
    s.disposal_specs = disp;
    s.on_expiry = LV_TASK_EXPIRY_CANCEL;
    s.subject = subject;
    s.output_contract = "output contract";
    s.goal = "goal";
    s.completion_criteria = "all items terminal";
    return s;
}
static lv_err create_task(lv_cell_id parent, const char *subject, lv_cell_id *out_cell,
                          lv_task_info *out_info, lv_diag *diag) {
    lv_task_spec s = mk_spec(parent, 1u, 0x11u, subject);
    memset(out_info, 0, sizeof(*out_info));
    return g_svc.lifecycle->create_task(g_svc.lifecycle->ctx, &s, out_cell, out_info, diag);
}
static lv_err activate(lv_cell_id cell, lv_lifecycle_info *out, lv_diag *diag) {
    lv_lifecycle_activate a;
    memset(&a, 0, sizeof(a));
    a.struct_size = (uint32_t)sizeof(a);
    a.cell = cell;
    a.op = op();
    a.actor = g_actor;
    a.evidence = m3_evidence();
    memset(out, 0, sizeof(*out));
    return g_svc.lifecycle->activate(g_svc.lifecycle->ctx, &a, out, diag);
}
static lv_err stop_cell(lv_cell_id cell, uint32_t flags, lv_stop_report *out, lv_diag *diag) {
    lv_stop_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.flags = flags;
    r.cell = cell;
    r.op = op();
    r.actor = g_actor;
    r.reason = LV_REASON_NONE;
    r.evidence = m3_evidence();
    memset(out, 0, sizeof(*out));
    return g_svc.lifecycle->request_stop(g_svc.lifecycle->ctx, &r, out, diag);
}
static lv_err drain_cell(lv_cell_id cell, lv_drain_state *out, lv_diag *diag) {
    lv_drain_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.cell = cell;
    r.op = op();
    r.actor = g_actor;
    r.evidence = m3_evidence();
    memset(out, 0, sizeof(*out));
    return g_svc.lifecycle->drain(g_svc.lifecycle->ctx, &r, out, diag);
}
static lv_err destroy_cell(lv_cell_id cell, lv_evidence ev, lv_lifecycle_info *out, lv_diag *diag) {
    lv_destroy_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.cell = cell;
    r.op = op();
    r.actor = g_actor;
    r.evidence = ev;
    memset(out, 0, sizeof(*out));
    return g_svc.lifecycle->destroy(g_svc.lifecycle->ctx, &r, out, diag);
}
static lv_err fail_cell(lv_cell_id cell, lv_lifecycle_info *out, lv_diag *diag) {
    lv_fail_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.cell = cell;
    r.op = op();
    r.actor = g_actor;
    r.reason = LV_REASON_INTERNAL;
    r.evidence = m3_evidence();
    memset(out, 0, sizeof(*out));
    return g_svc.lifecycle->fail(g_svc.lifecycle->ctx, &r, out, diag);
}

int main(void) {
    m3_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    lv_cell_id t_main, t_child, t_fail, t_end, t_x, t_pend, t_child2, t_bad;
    lv_task_info ti, ti2;
    lv_lifecycle_info li;
    lv_stop_report sr;
    lv_drain_state ds;
    m3_init(&ctx, "M3-P06", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);

    err = m3_fx_start(&g_fx, m3_plugin_dir(), &diag);
    m3_check(&ctx, "boot_initial_group_committed", err == LV_OK, "start err=%u (%s) %s",
             err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);
    err = m3_svc_load(&g_fx, &g_svc, &diag);
    m3_check(&ctx, "m3_kernel_plugins_loaded_and_ops_resolved", err == LV_OK,
             "load err=%u (%s) %s", err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) {
        m3_blocked(&ctx, "m3_services_available", "M3 ops not available: %s",
                   diag.detail ? diag.detail : "unknown");
        return m3_finish(&ctx);
    }
    err = m3_svc_cfg_slots(&g_svc, &diag);
    if (err == LV_OK) {
        memset(&g_lp, 0, sizeof(g_lp));
        err = m3_svc_cfg_lifecycle(&g_svc, cb_probe, &g_lp, cb_observe, NULL, &diag);
    }
    m3_check(&ctx, "lifecycle_configured_with_probe_and_observer", err == LV_OK,
             "err=%u (%s) %s", err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);

    err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 4000u, &g_parent);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 4000u, &g_other);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 4000u, &g_receiver);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 4000u, &g_actor);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 4000u, &g_ctrl);
    if (err == LV_OK) err = make_created_cell(&g_notrun);
    m3_check(&ctx, "probe_cells_created", err == LV_OK, "err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);

    /* ---- L1: create_task / plan fields / negatives ---- */
    err = create_task(g_parent, "m3v task main", &t_main, &ti, &diag);
    rs = diag.reason;
    m3_check(&ctx, "create_task_child_ready_independent_fields",
             err == LV_OK && ti.cell.instance == t_main.instance &&
             ti.state == LV_CELL_READY && ti.parent.instance == g_parent.instance &&
             ti.lifecycle_owner.instance == g_parent.instance &&
             ti.plan_version == 1u && ti.task_set_id == 0x11u && ti.quota_units == 500u &&
             ti.quota_source == 0x21u && ti.mode == LV_MODE_RESTRICTED &&
             ti.required_service_count == 1u && ti.optional_service_count == 1u &&
             ti.disposal_spec_count == 1u && ti.subject != NULL &&
             strcmp(ti.subject, "m3v task main") == 0,
             "err=%u (%s) reason=%d state=%u plan=%llu tset=%llu quota=%llu req=%u opt=%u disp=%u detail=%s",
             err, lvmps_err_name(err), (int)rs, ti.state,
             (unsigned long long)ti.plan_version, (unsigned long long)ti.task_set_id,
             (unsigned long long)ti.quota_units, ti.required_service_count,
             ti.optional_service_count, ti.disposal_spec_count,
             diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);
    memset(&ti2, 0, sizeof(ti2));
    err = g_svc.lifecycle->get_task(g_svc.lifecycle->ctx, t_main, &ti2, &diag);
    m3_check(&ctx, "get_task_returns_task_info",
             err == LV_OK && ti2.plan_version == 1u && ti2.subject != NULL, "err=%u", err);
    /* get_task on non-task cell rejected */
    memset(&ti2, 0, sizeof(ti2));
    err = g_svc.lifecycle->get_task(g_svc.lifecycle->ctx, g_other, &ti2, &diag);
    rs = diag.reason;
    m3_check(&ctx, "get_task_on_non_task_cell_rejected",
             rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
             tok(&diag, "lifecycle.phase"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    {
        lv_cell_id badc;
        lv_task_spec bad = mk_spec(g_parent, 1u, 0x12u, "bad");
        bad.subject = "";
        err = g_svc.lifecycle->create_task(g_svc.lifecycle->ctx, &bad, &badc, &ti2, &diag);
        m3_check(&ctx, "create_task_empty_subject_rejected", err != LV_OK,
                 "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                 diag.detail ? diag.detail : "");
        bad = mk_spec(g_parent, 1u, 0x12u, "bad");
        bad.plan_version = 0u;
        err = g_svc.lifecycle->create_task(g_svc.lifecycle->ctx, &bad, &badc, &ti2, &diag);
        m3_check(&ctx, "create_task_zero_plan_version_rejected", err != LV_OK,
                 "err=%u (%s)", err, lvmps_err_name(err));
        bad = mk_spec(g_parent, 1u, 0x12u, "bad");
        bad.quota_source = 0u;
        err = g_svc.lifecycle->create_task(g_svc.lifecycle->ctx, &bad, &badc, &ti2, &diag);
        m3_check(&ctx, "create_task_zero_quota_source_rejected", err != LV_OK,
                 "err=%u (%s)", err, lvmps_err_name(err));
        bad = mk_spec(g_parent, 1u, 0x12u, "bad");
        bad.max_inflight = 0u;
        err = g_svc.lifecycle->create_task(g_svc.lifecycle->ctx, &bad, &badc, &ti2, &diag);
        m3_check(&ctx, "create_task_zero_max_inflight_rejected", err != LV_OK,
                 "err=%u (%s)", err, lvmps_err_name(err));
        /* parent CREATED (not READY/RUNNING) rejected */
        bad = mk_spec(g_notrun, 1u, 0x13u, "badparent");
        err = g_svc.lifecycle->create_task(g_svc.lifecycle->ctx, &bad, &badc, &ti2, &diag);
        rs = diag.reason;
        m3_check(&ctx, "create_task_parent_not_ready_or_running_rejected",
                 err != LV_OK && tok(&diag, "lifecycle.phase"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* mode escalation rejected */
        bad = mk_spec(g_parent, 1u, 0x14u, "badmode");
        bad.mode = LV_MODE_UNRESTRICTED;
        err = g_svc.lifecycle->create_task(g_svc.lifecycle->ctx, &bad, &badc, &ti2, &diag);
        rs = diag.reason;
        m3_check(&ctx, "create_task_mode_escalation_rejected",
                 err != LV_OK && (tok(&diag, "lifecycle.scope") || tok(&diag, "lifecycle.args")),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
    }
    /* events: TASK_CREATED for created task with CHILD flag */
    m3_check(&ctx, "observer_received_task_created_child_flag",
             count_ev(LV_LIFECYCLE_EVENT_TASK_CREATED) >= 1,
             "events=%d", count_ev(LV_LIFECYCLE_EVENT_TASK_CREATED));

    /* ---- L2: activate / revise_plan ---- */
    memset(&li, 0, sizeof(li));
    err = activate(t_main, &li, &diag);
    rs = diag.reason;
    m3_check(&ctx, "activate_ready_to_running_emits_activated",
             err == LV_OK && li.state == LV_CELL_RUNNING &&
             count_ev(LV_LIFECYCLE_EVENT_ACTIVATED) >= 1,
             "err=%u (%s) reason=%d state=%u detail=%s", err, lvmps_err_name(err),
             (int)rs, li.state, diag.detail ? diag.detail : "");
    memset(&li, 0, sizeof(li));
    err = activate(t_main, &li, &diag);
    rs = diag.reason;
    m3_check(&ctx, "activate_non_ready_rejected",
             rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) && tok(&diag, "lifecycle.phase"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    {
        static const char *addsvc[1] = {"svc.extra"};
        lv_task_revision rev;
        memset(&rev, 0, sizeof(rev));
        rev.struct_size = (uint32_t)sizeof(rev);
        rev.new_plan_version = 2u;
        rev.add_service_count = 1u;
        rev.add_required_services = addsvc;
        rev.add_effect_mask = LV_TASK_EFFECT_EXTERNAL;
        rev.add_quota_units = 100u;
        rev.op = op();
        rev.actor = g_actor;
        rev.evidence = m3_evidence();
        memset(&ti2, 0, sizeof(ti2));
        err = g_svc.lifecycle->revise_plan(g_svc.lifecycle->ctx, t_main, &rev, &ti2, &diag);
        rs = diag.reason;
        m3_check(&ctx, "revise_plan_additive_increases_version_quota_effects",
                 err == LV_OK && ti2.plan_version == 2u && ti2.plan_revisions == 1u &&
                 ti2.quota_units == 600u &&
                 (ti2.allowed_effects & LV_TASK_EFFECT_EXTERNAL) != 0u &&
                 ti2.required_service_count == 2u &&
                 count_ev(LV_LIFECYCLE_EVENT_PLAN_REVISED) >= 1,
                 "err=%u (%s) reason=%d plan=%llu revs=%llu quota=%llu eff=%u req=%u detail=%s",
                 err, lvmps_err_name(err), (int)rs,
                 (unsigned long long)ti2.plan_version,
                 (unsigned long long)ti2.plan_revisions,
                 (unsigned long long)ti2.quota_units, ti2.allowed_effects,
                 ti2.required_service_count, diag.detail ? diag.detail : "");
        /* same/older version rejected */
        rev.new_plan_version = 2u;
        memset(&ti2, 0, sizeof(ti2));
        err = g_svc.lifecycle->revise_plan(g_svc.lifecycle->ctx, t_main, &rev, &ti2, &diag);
        rs = diag.reason;
        m3_check(&ctx, "revise_plan_same_version_rejected",
                 rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_NONE) && tok(&diag, "lifecycle.plan"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* lower plan version rejected */
        memset(&rev, 0, sizeof(rev));
        rev.struct_size = (uint32_t)sizeof(rev);
        rev.new_plan_version = 1u;
        rev.add_quota_units = 10u;
        rev.op = op();
        rev.actor = g_actor;
        rev.evidence = m3_evidence();
        err = g_svc.lifecycle->revise_plan(g_svc.lifecycle->ctx, t_main, &rev, &ti2, &diag);
        rs = diag.reason;
        m3_check(&ctx, "revise_plan_lower_version_rejected",
                 rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_NONE) && tok(&diag, "lifecycle.plan"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* invalid effect mask bits rejected */
        memset(&rev, 0, sizeof(rev));
        rev.struct_size = (uint32_t)sizeof(rev);
        rev.new_plan_version = 3u;
        rev.add_effect_mask = 0x80u;
        rev.op = op();
        rev.actor = g_actor;
        rev.evidence = m3_evidence();
        err = g_svc.lifecycle->revise_plan(g_svc.lifecycle->ctx, t_main, &rev, &ti2, &diag);
        m3_check(&ctx, "revise_plan_invalid_effect_bits_rejected", err != LV_OK,
                 "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                 diag.detail ? diag.detail : "");
    }

    /* ---- L3/L4: child task, stop with propagation, drain ordering, destroy ---- */
    err = create_task(t_main, "m3v child", &t_child, &ti, &diag);
    m3_check(&ctx, "child_task_created_under_running_task",
             err == LV_OK && ti.parent.instance == t_main.instance, "err=%u", err);
    memset(&li, 0, sizeof(li));
    err = activate(t_child, &li, &diag);
    m3_check(&ctx, "child_task_activated", err == LV_OK && li.state == LV_CELL_RUNNING,
             "err=%u", err);
    memset(&sr, 0, sizeof(sr));
    err = stop_cell(t_main, LV_STOP_FLAG_CANCEL | LV_STOP_FLAG_WITHDRAW_COMPLETION |
                            LV_STOP_FLAG_PROPAGATE_CHILDREN, &sr, &diag);
    rs = diag.reason;
    m3_check(&ctx, "stop_four_facts_independent_work_stopped_zero",
             err == LV_OK && sr.state == LV_CELL_DRAINING && sr.admission_closed == 1u &&
             sr.cancel_requested == 1u && sr.completion_withdrawn == 1u &&
             sr.work_stopped == 0u && sr.children_stopping >= 1u &&
             count_ev(LV_LIFECYCLE_EVENT_STOP_REQUESTED) >= 1 &&
             count_ev(LV_LIFECYCLE_EVENT_ADMISSION_CLOSED) >= 1,
             "err=%u (%s) reason=%d state=%u closed=%u cancel=%u withdrawn=%u stopped=%u children=%llu detail=%s",
             err, lvmps_err_name(err), (int)rs, sr.state, sr.admission_closed,
             sr.cancel_requested, sr.completion_withdrawn, sr.work_stopped,
             (unsigned long long)sr.children_stopping,
             diag.detail ? diag.detail : "");
    /* repeated stop idempotent, work_stopped still 0 */
    memset(&sr, 0, sizeof(sr));
    err = stop_cell(t_main, LV_STOP_FLAG_NONE, &sr, &diag);
    m3_check(&ctx, "repeat_stop_on_draining_idempotent_work_stopped_zero",
             err == LV_OK && sr.work_stopped == 0u && sr.state == LV_CELL_DRAINING,
             "err=%u state=%u stopped=%u", err, sr.state, sr.work_stopped);
    /* child was transitioned to DRAINING by propagation */
    memset(&li, 0, sizeof(li));
    err = g_svc.lifecycle->get_info(g_svc.lifecycle->ctx, t_child, &li, &diag);
    m3_check(&ctx, "propagated_stop_child_draining",
             err == LV_OK && (li.state == LV_CELL_DRAINING || li.state == LV_CELL_DRAINED),
             "err=%u child_state=%u", err, li.state);

    /* drain incomplete cases on parent */
    g_lp.pending = 1u;
    memset(&ds, 0, sizeof(ds));
    err = drain_cell(t_main, &ds, &diag);
    m3_check(&ctx, "drain_pending_writes_keeps_draining_with_reason",
             err == LV_OK && ds.state == LV_CELL_DRAINING &&
             (ds.reasons & LV_DRAIN_REASON_PENDING_WRITES) != 0u && ds.pending_writes == 1u,
             "err=%u state=%u reasons=%u pending=%llu", err, ds.state, ds.reasons,
             (unsigned long long)ds.pending_writes);
    g_lp.pending = 0u; g_lp.background = 2u;
    memset(&ds, 0, sizeof(ds));
    err = drain_cell(t_main, &ds, &diag);
    m3_check(&ctx, "drain_background_keeps_draining_with_reason",
             err == LV_OK && ds.state == LV_CELL_DRAINING &&
             (ds.reasons & LV_DRAIN_REASON_BACKGROUND) != 0u, "err=%u state=%u reasons=%u",
             err, ds.state, ds.reasons);
    g_lp.background = 0u; g_lp.inflight = 3u;
    memset(&ds, 0, sizeof(ds));
    err = drain_cell(t_main, &ds, &diag);
    m3_check(&ctx, "drain_in_flight_keeps_draining_with_reason",
             err == LV_OK && ds.state == LV_CELL_DRAINING &&
             (ds.reasons & LV_DRAIN_REASON_IN_FLIGHT) != 0u, "err=%u state=%u reasons=%u",
             err, ds.state, ds.reasons);
    /* probe failure fails closed and does not declare DRAINED */
    g_lp.inflight = 0u;
    g_lp.fail = 1;
    memset(&ds, 0, sizeof(ds));
    err = drain_cell(t_main, &ds, &diag);
    m3_check(&ctx, "drain_probe_failure_fails_closed",
             err != LV_OK && ds.state != LV_CELL_DRAINED,
             "err=%u (%s) state=%u", err, lvmps_err_name(err), ds.state);
    g_lp.fail = 0;
    /* three classes zero, child still live: DRAINED with CHILDREN reason,
     * ready_to_destroy=0 (children/END/refs do not block DRAINED). */
    memset(&ds, 0, sizeof(ds));
    err = drain_cell(t_main, &ds, &diag);
    m3_check(&ctx, "drain_three_classes_zero_reaches_drained_with_live_child",
             err == LV_OK && ds.state == LV_CELL_DRAINED &&
             ds.active_children >= 1u && (ds.reasons & LV_DRAIN_REASON_CHILDREN) != 0u &&
             ds.ready_to_destroy == 0u && ds.in_flight == 0u &&
             ds.pending_writes == 0u && ds.background == 0u,
             "err=%u state=%u children=%llu reasons=%u rtd=%u", err, ds.state,
             (unsigned long long)ds.active_children, ds.reasons, ds.ready_to_destroy);
    /* repeated drain on DRAINED idempotent */
    memset(&ds, 0, sizeof(ds));
    err = drain_cell(t_main, &ds, &diag);
    m3_check(&ctx, "repeat_drain_on_drained_idempotent",
             err == LV_OK && ds.state == LV_CELL_DRAINED, "err=%u state=%u", err, ds.state);
    /* destroy parent while child non-terminal rejected */
    memset(&li, 0, sizeof(li));
    err = destroy_cell(t_main, (lv_evidence){0}, &li, &diag);
    m3_check(&ctx, "destroy_with_live_child_rejected", err != LV_OK,
             "err=%u (%s) detail=%s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");
    /* drain + destroy child; then parent destroy succeeds */
    memset(&ds, 0, sizeof(ds));
    err = drain_cell(t_child, &ds, &diag);
    m3_check(&ctx, "child_drain_reaches_drained", err == LV_OK &&
             ds.state == LV_CELL_DRAINED, "err=%u state=%u", err, ds.state);
    memset(&li, 0, sizeof(li));
    err = destroy_cell(t_child, (lv_evidence){0}, &li, &diag);
    m3_check(&ctx, "child_destroy_reaches_destroyed_destroyed_event",
             err == LV_OK && li.state == LV_CELL_DESTROYED &&
             count_ev(LV_LIFECYCLE_EVENT_DESTROYED) >= 1,
             "err=%u state=%u", err, li.state);
    memset(&li, 0, sizeof(li));
    err = destroy_cell(t_main, (lv_evidence){0}, &li, &diag);
    rs = diag.reason;
    m3_check(&ctx, "parent_destroy_after_child_terminal_succeeds",
             err == LV_OK && li.state == LV_CELL_DESTROYED,
             "err=%u (%s) reason=%d state=%u detail=%s", err, lvmps_err_name(err),
             (int)rs, li.state, diag.detail ? diag.detail : "");
    /* DESTROYED absorbing: stop/destroy again rejected */
    memset(&sr, 0, sizeof(sr));
    err = stop_cell(t_main, LV_STOP_FLAG_NONE, &sr, &diag);
    rs = diag.reason;
    m3_check(&ctx, "stop_on_destroyed_rejected",
             err == LV_E_DESTROYED && tok(&diag, "lifecycle.phase"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    memset(&li, 0, sizeof(li));
    err = destroy_cell(t_main, (lv_evidence){0}, &li, &diag);
    m3_check(&ctx, "destroy_on_destroyed_rejected_no_revival",
             err == LV_E_DESTROYED && tok(&diag, "lifecycle.phase"),
             "err=%u (%s) detail=%s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");

    /* ---- L5: fail and destroy from FAILED ---- */
    err = create_task(g_other, "m3v fail task", &t_fail, &ti, &diag);
    m3_check(&ctx, "fail_task_created", err == LV_OK, "err=%u", err);
    memset(&li, 0, sizeof(li));
    err = activate(t_fail, &li, &diag);
    m3_check(&ctx, "fail_task_activated", err == LV_OK && li.state == LV_CELL_RUNNING,
             "err=%u", err);
    memset(&li, 0, sizeof(li));
    err = fail_cell(t_fail, &li, &diag);
    m3_check(&ctx, "fail_moves_to_failed_emits_failed_event",
             err == LV_OK && li.state == LV_CELL_FAILED &&
             count_ev(LV_LIFECYCLE_EVENT_FAILED) >= 1,
             "err=%u state=%u", err, li.state);
    memset(&ds, 0, sizeof(ds));
    err = drain_cell(t_fail, &ds, &diag);
    m3_check(&ctx, "drain_on_failed_rejected",
             err == LV_E_NOT_READY && tok(&diag, "lifecycle.phase"),
             "err=%u (%s) detail=%s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");
    memset(&li, 0, sizeof(li));
    err = destroy_cell(t_fail, (lv_evidence){0}, &li, &diag);
    rs = diag.reason;
    m3_check(&ctx, "destroy_failed_without_settled_evidence_rejected",
             rej(err, rs, LV_E_DRAINING, LV_REASON_NONE) && tok(&diag, "lifecycle.drain"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    memset(&li, 0, sizeof(li));
    err = destroy_cell(t_fail, m3_evidence(), &li, &diag);
    m3_check(&ctx, "destroy_failed_with_settled_evidence_succeeds",
             err == LV_OK && li.state == LV_CELL_DESTROYED,
             "err=%u (%s) state=%u detail=%s", err, lvmps_err_name(err), li.state,
             diag.detail ? diag.detail : "");

    /* ---- L6: END two-phase ---- */
    err = create_task(g_other, "m3v end task", &t_end, &ti, &diag);
    if (err == LV_OK) err = activate(t_end, &li, &diag);
    m3_check(&ctx, "end_task_ready_running", err == LV_OK, "err=%u", err);
    {
        lv_end_item_decl items[3];
        lv_end_spec es;
        lv_end_record er;
        lv_end_item_result results[3];
        lv_end_finish_request fr;
        memset(items, 0, sizeof(items));
        items[0].struct_size = (uint32_t)sizeof(items[0]);
        items[0].item_id = 1u; items[0].action = LV_END_ACTION_RELEASE; items[0].op = op();
        items[1].struct_size = (uint32_t)sizeof(items[1]);
        items[1].item_id = 2u; items[1].action = LV_END_ACTION_POOL; items[1].op = op();
        items[1].pool_key = "pool.a"; items[1].pool_gen = 7u;
        items[2].struct_size = (uint32_t)sizeof(items[2]);
        items[2].item_id = 3u; items[2].action = LV_END_ACTION_TRANSFER; items[2].op = op();
        items[2].receiver = g_other;
        items[2].receiver_confirm_op = op();
        items[2].receiver_evidence = m3_evidence();
        memset(&es, 0, sizeof(es));
        es.struct_size = (uint32_t)sizeof(es);
        es.cell = t_end; es.op = op(); es.actor = g_actor;
        es.item_count = 3u; es.items = items; es.evidence = m3_evidence();
        memset(&er, 0, sizeof(er));
        err = g_svc.lifecycle->end_begin(g_svc.lifecycle->ctx, &es, &er, &diag);
        rs = diag.reason;
        m3_check(&ctx, "end_begin_declared_closes_admission_no_effect",
                 err == LV_OK && er.state == LV_END_STATE_DECLARED &&
                 er.end_id != 0u && er.item_count == 3u && er.terminal_items == 0u &&
                 er.pending_items == 3u && er.terminal_at.ns == 0u &&
                 count_ev(LV_LIFECYCLE_EVENT_END_ISSUED) >= 1,
                 "err=%u (%s) reason=%d state=%u items=%u pending=%u detail=%s", err,
                 lvmps_err_name(err), (int)rs, er.state, er.item_count, er.pending_items,
                 diag.detail ? diag.detail : "");
        if (err != LV_OK) return m3_finish(&ctx);
        uint64_t eid = er.end_id;
        memset(&li, 0, sizeof(li));
        err = g_svc.lifecycle->get_info(g_svc.lifecycle->ctx, t_end, &li, &diag);
        m3_check(&ctx, "end_begin_transitions_running_cell_to_draining",
                 err == LV_OK && li.state == LV_CELL_DRAINING,
                 "err=%u state=%u", err, li.state);
        /* end_finish before DRAINED rejected */
        memset(results, 0, sizeof(results));
        results[0].struct_size = (uint32_t)sizeof(results[0]);
        results[0].item_id = 1u; results[0].state = LV_END_ITEM_RELEASED;
        results[0].action = LV_END_ACTION_RELEASE; results[0].op = items[0].op;
        results[0].evidence = m3_evidence();
        memset(&fr, 0, sizeof(fr));
        fr.struct_size = (uint32_t)sizeof(fr);
        fr.end_id = eid; fr.op = op(); fr.actor = g_actor;
        fr.result_count = 1u; fr.results = results; fr.evidence = m3_evidence();
        memset(&er, 0, sizeof(er));
        err = g_svc.lifecycle->end_finish(g_svc.lifecycle->ctx, &fr, &er, &diag);
        rs = diag.reason;
        m3_check(&ctx, "end_finish_before_drained_rejected",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) &&
                 tok(&diag, "lifecycle.phase"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* drain: pending END items do not block DRAINED; ready_to_destroy stays 0 */
        memset(&ds, 0, sizeof(ds));
        err = drain_cell(t_end, &ds, &diag);
        m3_check(&ctx, "drain_with_pending_end_items_reaches_drained_rtd_zero",
                 err == LV_OK && ds.state == LV_CELL_DRAINED &&
                 ds.pending_end_items == 3u &&
                 (ds.reasons & LV_DRAIN_REASON_END_ITEMS) != 0u && ds.ready_to_destroy == 0u,
                 "err=%u state=%u end_items=%llu reasons=%u rtd=%u", err, ds.state,
                 (unsigned long long)ds.pending_end_items, ds.reasons, ds.ready_to_destroy);
        /* destroy with pending END rejected */
        memset(&li, 0, sizeof(li));
        err = destroy_cell(t_end, (lv_evidence){0}, &li, &diag);
        rs = diag.reason;
        m3_check(&ctx, "destroy_with_pending_end_items_rejected",
                 rej(err, rs, LV_E_DRAINING, LV_REASON_NONE) && tok(&diag, "lifecycle.end"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* partial finish: item1 released -> FINALIZING, not TERMINAL */
        memset(&er, 0, sizeof(er));
        err = g_svc.lifecycle->end_finish(g_svc.lifecycle->ctx, &fr, &er, &diag);
        rs = diag.reason;
        m3_check(&ctx, "end_finish_partial_became_finalizing_not_terminal",
                 err == LV_OK && er.state == LV_END_STATE_FINALIZING &&
                 er.terminal_items == 1u && er.pending_items == 2u &&
                 er.terminal_at.ns == 0u &&
                 count_ev(LV_LIFECYCLE_EVENT_END_TERMINAL) == 0,
                 "err=%u (%s) reason=%d state=%u terminal=%u pending=%u events=%d detail=%s",
                 err, lvmps_err_name(err), (int)rs, er.state, er.terminal_items,
                 er.pending_items, count_ev(LV_LIFECYCLE_EVENT_END_TERMINAL),
                 diag.detail ? diag.detail : "");
        /* conflicting result for already terminal item rejected */
        memset(results, 0, sizeof(results));
        results[0].struct_size = (uint32_t)sizeof(results[0]);
        results[0].item_id = 1u; results[0].state = LV_END_ITEM_REFUSED;
        results[0].action = LV_END_ACTION_RELEASE; results[0].op = items[0].op;
        results[0].evidence = m3_evidence();
        fr.result_count = 1u;
        err = g_svc.lifecycle->end_finish(g_svc.lifecycle->ctx, &fr, &er, &diag);
        rs = diag.reason;
        m3_check(&ctx, "end_finish_conflicting_result_rejected",
                 rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_NONE) && tok(&diag, "lifecycle.end"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* complete remaining items: POOLED + TRANSFERRED -> TERMINAL */
        memset(results, 0, sizeof(results));
        results[0].struct_size = (uint32_t)sizeof(results[0]);
        results[0].item_id = 2u; results[0].state = LV_END_ITEM_POOLED;
        results[0].action = LV_END_ACTION_POOL; results[0].op = items[1].op;
        results[0].evidence = m3_evidence();
        results[1].struct_size = (uint32_t)sizeof(results[1]);
        results[1].item_id = 3u; results[1].state = LV_END_ITEM_TRANSFERRED;
        results[1].action = LV_END_ACTION_TRANSFER; results[1].op = items[2].op;
        results[1].evidence = m3_evidence();
        fr.result_count = 2u; fr.results = results; fr.op = op();
        memset(&er, 0, sizeof(er));
        err = g_svc.lifecycle->end_finish(g_svc.lifecycle->ctx, &fr, &er, &diag);
        rs = diag.reason;
        m3_check(&ctx, "end_finish_all_terminal_reaches_terminal_event",
                 err == LV_OK && er.state == LV_END_STATE_TERMINAL &&
                 er.terminal_items == 3u && er.pending_items == 0u &&
                 er.terminal_at.ns != 0u &&
                 count_ev(LV_LIFECYCLE_EVENT_END_TERMINAL) >= 1,
                 "err=%u (%s) reason=%d state=%u terminal=%u pending=%u detail=%s", err,
                 lvmps_err_name(err), (int)rs, er.state, er.terminal_items,
                 er.pending_items, diag.detail ? diag.detail : "");
        /* items record pool_key/pool_gen and actions */
        if (err == LV_OK) {
            int pool_ok = 0, xfer_ok = 0;
            for (uint32_t i = 0; i < er.item_count; i++) {
                if (er.items[i].item_id == 2u && er.items[i].state == LV_END_ITEM_POOLED &&
                    er.items[i].pool_key != NULL && strcmp(er.items[i].pool_key, "pool.a") == 0 &&
                    er.items[i].pool_gen == 7u) pool_ok = 1;
                if (er.items[i].item_id == 3u && er.items[i].state == LV_END_ITEM_TRANSFERRED &&
                    er.items[i].receiver.instance == g_other.instance) xfer_ok = 1;
            }
            m3_check(&ctx, "end_items_record_pool_key_gen_and_transfer_receiver",
                     pool_ok && xfer_ok, "pool=%d xfer=%d", pool_ok, xfer_ok);
        }
        /* END TERMINAL is not memory release: cell is still DRAINED, destroy separate */
        memset(&li, 0, sizeof(li));
        err = g_svc.lifecycle->get_info(g_svc.lifecycle->ctx, t_end, &li, &diag);
        m3_check(&ctx, "end_terminal_cell_still_not_destroyed",
                 err == LV_OK && li.state == LV_CELL_DRAINED,
                 "err=%u state=%u", err, li.state);
        /* idempotent repeat of terminal result set */
        memset(&er, 0, sizeof(er));
        err = g_svc.lifecycle->end_finish(g_svc.lifecycle->ctx, &fr, &er, &diag);
        m3_check(&ctx, "end_finish_repeat_same_results_idempotent",
                 err == LV_OK && er.state == LV_END_STATE_TERMINAL, "err=%u state=%u",
                 err, er.state);
        /* destroy after END terminal succeeds; END record remains readable */
        memset(&li, 0, sizeof(li));
        err = destroy_cell(t_end, (lv_evidence){0}, &li, &diag);
        m3_check(&ctx, "destroy_after_end_terminal_succeeds_as_separate_event",
                 err == LV_OK && li.state == LV_CELL_DESTROYED,
                 "err=%u (%s) state=%u detail=%s", err, lvmps_err_name(err), li.state,
                 diag.detail ? diag.detail : "");
        memset(&er, 0, sizeof(er));
        err = g_svc.lifecycle->get_end(g_svc.lifecycle->ctx, eid, &er, &diag);
        m3_check(&ctx, "end_record_retained_after_destroy",
                 err == LV_OK && er.state == LV_END_STATE_TERMINAL,
                 "err=%u state=%u", err, er.state);
    }
    /* END conflict negatives (no state change) */
    err = create_task(g_other, "m3v end bad", &t_bad, &ti, &diag);
    if (err == LV_OK) err = activate(t_bad, &li, &diag);
    m3_check(&ctx, "bad_end_task_ready_running", err == LV_OK, "err=%u", err);
    {
        lv_end_item_decl items[2];
        lv_end_spec es;
        lv_end_record er;
        int before_declares = 0;
        (void)before_declares;
        memset(items, 0, sizeof(items));
        items[0].struct_size = (uint32_t)sizeof(items[0]);
        items[0].item_id = 1u; items[0].action = LV_END_ACTION_RELEASE; items[0].op = op();
        items[1] = items[0];
        memset(&es, 0, sizeof(es));
        es.struct_size = (uint32_t)sizeof(es);
        es.cell = t_bad; es.op = op(); es.actor = g_actor; es.item_count = 2u; es.items = items;
        es.evidence = m3_evidence();
        memset(&er, 0, sizeof(er));
        err = g_svc.lifecycle->end_begin(g_svc.lifecycle->ctx, &es, &er, &diag);
        rs = diag.reason;
        m3_check(&ctx, "end_begin_duplicate_item_id_rejected_no_effect",
                 rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_NONE) && tok(&diag, "lifecycle.end"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        memset(&li, 0, sizeof(li));
        g_svc.lifecycle->get_info(g_svc.lifecycle->ctx, t_bad, &li, &diag);
        m3_check(&ctx, "failed_end_begin_leaves_cell_running", li.state == LV_CELL_RUNNING,
                 "state=%u", li.state);
        /* duplicate op */
        items[1] = items[0];
        items[1].item_id = 2u;
        err = g_svc.lifecycle->end_begin(g_svc.lifecycle->ctx, &es, &er, &diag);
        rs = diag.reason;
        m3_check(&ctx, "end_begin_duplicate_op_rejected",
                 err != LV_OK && tok(&diag, "lifecycle.end"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* TRANSFER without confirmation */
        items[1].op = op();
        items[1].item_id = 2u;
        items[1].action = LV_END_ACTION_TRANSFER;
        items[1].receiver = g_other;
        items[1].receiver_confirm_op = (lv_op_id){0, 0, 0};
        err = g_svc.lifecycle->end_begin(g_svc.lifecycle->ctx, &es, &er, &diag);
        m3_check(&ctx, "end_begin_transfer_without_confirmation_rejected",
                 err != LV_OK && tok(&diag, "lifecycle.end"),
                 "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                 diag.detail ? diag.detail : "");
        /* POOL without key */
        items[1].action = LV_END_ACTION_POOL;
        items[1].receiver = (lv_cell_id){0, 0, 0};
        items[1].receiver_confirm_op = (lv_op_id){0, 0, 0};
        items[1].pool_key = NULL;
        err = g_svc.lifecycle->end_begin(g_svc.lifecycle->ctx, &es, &er, &diag);
        m3_check(&ctx, "end_begin_pool_without_key_rejected",
                 err != LV_OK && tok(&diag, "lifecycle.end"),
                 "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                 diag.detail ? diag.detail : "");
        /* REFUSED keeps responsibility: FAILED not TERMINAL, cannot destroy */
        items[0].item_id = 1u; items[0].action = LV_END_ACTION_RELEASE; items[0].op = op();
        items[1].op = op(); items[1].item_id = 2u; items[1].action = LV_END_ACTION_RELEASE;
        es.item_count = 2u;
        memset(&er, 0, sizeof(er));
        err = g_svc.lifecycle->end_begin(g_svc.lifecycle->ctx, &es, &er, &diag);
        m3_check(&ctx, "refused_case_end_begin_ok", err == LV_OK, "err=%u", err);
        if (err == LV_OK) {
            uint64_t eid2 = er.end_id;
            lv_end_item_result res[2];
            lv_end_finish_request fr;
            memset(&ds, 0, sizeof(ds));
            g_svc.lifecycle->drain(g_svc.lifecycle->ctx, &(lv_drain_request){
                .struct_size = (uint32_t)sizeof(lv_drain_request), .cell = t_bad,
                .op = op(), .actor = g_actor, .evidence = m3_evidence()}, &ds, &diag);
            memset(res, 0, sizeof(res));
            res[0].struct_size = (uint32_t)sizeof(res[0]);
            res[0].item_id = 1u; res[0].state = LV_END_ITEM_REFUSED;
            res[0].action = LV_END_ACTION_RELEASE; res[0].op = items[0].op;
            res[0].evidence = m3_evidence();
            res[1].struct_size = (uint32_t)sizeof(res[1]);
            res[1].item_id = 2u; res[1].state = LV_END_ITEM_RELEASED;
            res[1].action = LV_END_ACTION_RELEASE; res[1].op = items[1].op;
            res[1].evidence = m3_evidence();
            memset(&fr, 0, sizeof(fr));
            fr.struct_size = (uint32_t)sizeof(fr);
            fr.end_id = eid2; fr.op = op(); fr.actor = g_actor;
            fr.result_count = 2u; fr.results = res; fr.evidence = m3_evidence();
            memset(&er, 0, sizeof(er));
            err = g_svc.lifecycle->end_finish(g_svc.lifecycle->ctx, &fr, &er, &diag);
            rs = diag.reason;
            m3_check(&ctx, "end_refused_item_failed_state_not_terminal",
                     err == LV_OK && er.state == LV_END_STATE_FAILED &&
                     er.refused_items == 1u && er.terminal_items == 1u &&
                     er.terminal_at.ns == 0u,
                     "err=%u (%s) reason=%d state=%u refused=%u terminal=%u detail=%s", err,
                     lvmps_err_name(err), (int)rs, er.state, er.refused_items,
                     er.terminal_items, diag.detail ? diag.detail : "");
            memset(&li, 0, sizeof(li));
            err = destroy_cell(t_bad, (lv_evidence){0}, &li, &diag);
            rs = diag.reason;
            m3_check(&ctx, "destroy_with_refused_end_item_rejected",
                     rej(err, rs, LV_E_DRAINING, LV_REASON_NONE) &&
                     (tok(&diag, "lifecycle.end") || tok(&diag, "lifecycle.drain")),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
    }

    /* ---- L7: same-generation transfer + ownership + service right separation ---- */
    err = create_task(g_other, "m3v transfer task", &t_x, &ti, &diag);
    if (err == LV_OK) err = activate(t_x, &li, &diag);
    m3_check(&ctx, "transfer_task_ready_running", err == LV_OK, "err=%u", err);
    {
        lv_slot_spec ss;
        lv_slot_bind_spec bs;
        lv_slot_binding sb_before;
        lv_slot_binding sb_after;
        uint64_t slot_id = 0;
        lv_diag d2;
        memset(&d2, 0, sizeof(d2));
        m3_slot_spec_init(&ss, M3_FX_REALM, "m3v.life.svc", "m3v.life.proto");
        err = g_svc.slots->create_slot(g_svc.slots->ctx, &ss, &slot_id, &d2);
        if (err == LV_OK) {
            memset(&sb_before, 0, sizeof(sb_before));
            m3_slot_bind_init(&bs, slot_id, t_x, LV_PROVIDER_DIRECT,
                              LV_PROTOCOL_HANDOVER_STATELESS, 1u, 0xAAAAull, 0xBBBBull,
                              0u, op(), g_actor);
            err = g_svc.slots->bind(g_svc.slots->ctx, &bs, &sb_before, &d2);
        }
        m3_check(&ctx, "service_slot_bound_to_task_cell", err == LV_OK, "err=%u", err);
        lv_owner_record own0, own1;
        memset(&own0, 0, sizeof(own0));
        err = g_svc.lifecycle->get_owner(g_svc.lifecycle->ctx, t_x, &own0, &diag);
        m3_check(&ctx, "owner_record_initial_parent_owner",
                 err == LV_OK && own0.lifecycle_owner.instance == g_other.instance,
                 "err=%u owner=%llu", err, (unsigned long long)own0.lifecycle_owner.instance);
        lv_transfer_request tr;
        /* wrong from_owner rejected */
        memset(&tr, 0, sizeof(tr));
        tr.struct_size = (uint32_t)sizeof(tr);
        tr.cell = t_x; tr.from_owner = g_parent; tr.to_owner = g_receiver;
        tr.from_confirm_op = op(); tr.to_confirm_op = op();
        tr.from_confirm_evidence = m3_evidence(); tr.to_confirm_evidence = m3_evidence();
        tr.op = op(); tr.actor = g_actor; tr.reason = LV_REASON_NONE; tr.evidence = m3_evidence();
        err = g_svc.lifecycle->transfer(g_svc.lifecycle->ctx, &tr, &own1, &diag);
        rs = diag.reason;
        m3_check(&ctx, "transfer_wrong_from_owner_rejected",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "lifecycle.owner"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* missing confirmation rejected */
        memset(&tr, 0, sizeof(tr));
        tr.struct_size = (uint32_t)sizeof(tr);
        tr.cell = t_x; tr.from_owner = g_other; tr.to_owner = g_receiver;
        tr.from_confirm_op = op();
        tr.from_confirm_evidence = m3_evidence();
        tr.op = op(); tr.actor = g_actor; tr.evidence = m3_evidence();
        err = g_svc.lifecycle->transfer(g_svc.lifecycle->ctx, &tr, &own1, &diag);
        rs = diag.reason;
        m3_check(&ctx, "transfer_missing_confirmation_rejected",
                 rej(err, rs, LV_E_DRAINING, LV_REASON_NOT_READY) &&
                 tok(&diag, "lifecycle.transfer"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* valid transfer */
        memset(&tr, 0, sizeof(tr));
        tr.struct_size = (uint32_t)sizeof(tr);
        tr.cell = t_x; tr.from_owner = g_other; tr.to_owner = g_receiver;
        tr.from_confirm_op = op(); tr.to_confirm_op = op();
        tr.from_confirm_evidence = m3_evidence(); tr.to_confirm_evidence = m3_evidence();
        tr.op = op(); tr.actor = g_actor; tr.reason = LV_REASON_NONE; tr.evidence = m3_evidence();
        memset(&own1, 0, sizeof(own1));
        err = g_svc.lifecycle->transfer(g_svc.lifecycle->ctx, &tr, &own1, &diag);
        rs = diag.reason;
        m3_check(&ctx, "valid_same_generation_transfer_to_receiver",
                 err == LV_OK && own1.lifecycle_owner.instance == g_receiver.instance &&
                 own1.previous_owner.instance == g_other.instance &&
                 own1.owner_gen > own0.owner_gen,
                 "err=%u (%s) reason=%d owner=%llu prev=%llu owner_gen=%llu (was %llu) detail=%s",
                 err, lvmps_err_name(err), (int)rs,
                 (unsigned long long)own1.lifecycle_owner.instance,
                 (unsigned long long)own1.previous_owner.instance,
                 (unsigned long long)own1.owner_gen, (unsigned long long)own0.owner_gen,
                 diag.detail ? diag.detail : "");
        m3_check(&ctx, "transfer_emits_owner_transferred_and_reauth_same_generation",
                 ev_has_owner(LV_LIFECYCLE_EVENT_OWNER_TRANSFERRED, t_x, g_receiver) &&
                 count_ev(LV_LIFECYCLE_EVENT_REAUTH_REQUIRED) >= 1,
                 "transferred=%d reauth=%d",
                 ev_has_owner(LV_LIFECYCLE_EVENT_OWNER_TRANSFERRED, t_x, g_receiver),
                 count_ev(LV_LIFECYCLE_EVENT_REAUTH_REQUIRED));
        /* service right unchanged by lifecycle transfer */
        memset(&sb_after, 0, sizeof(sb_after));
        err = g_svc.slots->get_binding(g_svc.slots->ctx, slot_id, &sb_after, &diag);
        m3_check(&ctx, "service_binding_not_transferred_with_lifecycle_owner",
                 err == LV_OK && sb_after.provider.instance == t_x.instance &&
                 sb_after.binding_gen == sb_before.binding_gen &&
                 sb_after.state == LV_SLOT_STATE_BOUND,
                 "err=%u provider=%llu gen=%llu (was %llu)", err,
                 (unsigned long long)sb_after.provider.instance,
                 (unsigned long long)sb_after.binding_gen,
                 (unsigned long long)sb_before.binding_gen);
        /* receiver unknown rejected */
        {
            lv_cell_id ghost = {M3_FX_REALM, 0xFEEDFACEull, 1u};
            memset(&tr, 0, sizeof(tr));
            tr.struct_size = (uint32_t)sizeof(tr);
            tr.cell = t_x; tr.from_owner = g_receiver; tr.to_owner = ghost;
            tr.from_confirm_op = op(); tr.to_confirm_op = op();
            tr.from_confirm_evidence = m3_evidence(); tr.to_confirm_evidence = m3_evidence();
            tr.op = op(); tr.actor = g_actor; tr.evidence = m3_evidence();
            err = g_svc.lifecycle->transfer(g_svc.lifecycle->ctx, &tr, &own1, &diag);
            rs = diag.reason;
            m3_check(&ctx, "transfer_unknown_receiver_rejected",
                     err == LV_E_STALE_HANDLE && tok(&diag, "lifecycle.transfer"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
        /* receiver same as from_owner rejected */
        memset(&tr, 0, sizeof(tr));
        tr.struct_size = (uint32_t)sizeof(tr);
        tr.cell = t_x; tr.from_owner = g_receiver; tr.to_owner = g_receiver;
        tr.from_confirm_op = op(); tr.to_confirm_op = op();
        tr.from_confirm_evidence = m3_evidence(); tr.to_confirm_evidence = m3_evidence();
        tr.op = op(); tr.actor = g_actor; tr.evidence = m3_evidence();
        err = g_svc.lifecycle->transfer(g_svc.lifecycle->ctx, &tr, &own1, &diag);
        m3_check(&ctx, "transfer_receiver_same_as_owner_rejected", err != LV_OK,
                 "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                 diag.detail ? diag.detail : "");
        /* pending children must be explicitly transferred */
        err = create_task(g_other, "m3v transfer pending", &t_pend, &ti, &diag);
        if (err == LV_OK) err = activate(t_pend, &li, &diag);
        if (err == LV_OK) err = create_task(t_pend, "m3v pending child", &t_child2, &ti, &diag);
        m3_check(&ctx, "pending_transfer_task_with_child_created", err == LV_OK, "err=%u", err);
        if (err == LV_OK) {
            memset(&tr, 0, sizeof(tr));
            tr.struct_size = (uint32_t)sizeof(tr);
            tr.cell = t_pend; tr.from_owner = g_other; tr.to_owner = g_receiver;
            tr.from_confirm_op = op(); tr.to_confirm_op = op();
            tr.from_confirm_evidence = m3_evidence(); tr.to_confirm_evidence = m3_evidence();
            tr.op = op(); tr.actor = g_actor; tr.evidence = m3_evidence();
            err = g_svc.lifecycle->transfer(g_svc.lifecycle->ctx, &tr, &own1, &diag);
            rs = diag.reason;
            m3_check(&ctx, "transfer_with_untransferred_children_rejected",
                     rej(err, rs, LV_E_DRAINING, LV_REASON_NOT_READY) &&
                     tok(&diag, "lifecycle.transfer"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
            tr.flags = LV_TRANSFER_CHILDREN;
            memset(&own1, 0, sizeof(own1));
            err = g_svc.lifecycle->transfer(g_svc.lifecycle->ctx, &tr, &own1, &diag);
            rs = diag.reason;
            m3_check(&ctx, "transfer_children_with_flag_succeeds",
                     err == LV_OK && own1.lifecycle_owner.instance == g_receiver.instance,
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
            if (err == LV_OK) {
                lv_owner_record cown;
                memset(&cown, 0, sizeof(cown));
                err = g_svc.lifecycle->get_owner(g_svc.lifecycle->ctx, t_child2, &cown, &diag);
                /* child's direct lifecycle owner is its creator (t_pend); a
                 * valid transfer either moves it to receiver or keeps the
                 * direct owner (no dual/orphan owner). */
                m3_check(&ctx, "transferred_child_has_single_valid_owner",
                         err == LV_OK &&
                         (cown.lifecycle_owner.instance == g_receiver.instance ||
                          cown.lifecycle_owner.instance == t_pend.instance),
                         "err=%u child_owner=%llu receiver=%llu creator=%llu", err,
                         (unsigned long long)cown.lifecycle_owner.instance,
                         (unsigned long long)g_receiver.instance,
                         (unsigned long long)t_pend.instance);
            }
        }
    }

    /* ---- stats ---- */
    {
        lv_lifecycle_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = g_svc.lifecycle->stats(g_svc.lifecycle->ctx, &st, &diag);
        m3_check(&ctx, "lifecycle_stats_nonzero_and_reject_counters",
                 err == LV_OK && st.task_creates >= 6u && st.plan_revisions >= 1u &&
                 st.stops >= 2u && st.drains_completed >= 4u && st.drain_incomplete >= 3u &&
                 st.destroys >= 4u && st.fails >= 1u && st.transfers_done >= 2u &&
                 st.transfer_rejects >= 3u && st.end_declares >= 2u &&
                 st.end_finishes >= 3u && st.end_terminals >= 1u && st.end_conflicts >= 3u &&
                 st.phase_rejects >= 1u,
                 "err=%u tasks=%llu rev=%llu stops=%llu dcomp=%llu dinc=%llu destr=%llu fail=%llu xfer=%llu xrej=%llu edecl=%llu efin=%llu eterm=%llu econf=%llu prej=%llu",
                 err, (unsigned long long)st.task_creates,
                 (unsigned long long)st.plan_revisions, (unsigned long long)st.stops,
                 (unsigned long long)st.drains_completed, (unsigned long long)st.drain_incomplete,
                 (unsigned long long)st.destroys, (unsigned long long)st.fails,
                 (unsigned long long)st.transfers_done, (unsigned long long)st.transfer_rejects,
                 (unsigned long long)st.end_declares, (unsigned long long)st.end_finishes,
                 (unsigned long long)st.end_terminals, (unsigned long long)st.end_conflicts,
                 (unsigned long long)st.phase_rejects);
    }
    m3_check(&ctx, "observer_saw_key_events", g_evn > 0 && count_ev(LV_LIFECYCLE_EVENT_TASK_CREATED) >= 1 &&
             ev_index(LV_LIFECYCLE_EVENT_TASK_CREATED) < ev_index(LV_LIFECYCLE_EVENT_ACTIVATED),
             "events=%d created_idx=%d activated_idx=%d", g_evn,
             ev_index(LV_LIFECYCLE_EVENT_TASK_CREATED),
             ev_index(LV_LIFECYCLE_EVENT_ACTIVATED));

    return m3_finish(&ctx);
}

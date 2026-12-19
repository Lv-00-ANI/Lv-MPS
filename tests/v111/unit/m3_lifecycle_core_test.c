/* M3.C lifecycle core unit test: tasks/plan/activate, stop four facts,
 * drain three-class rule (children/END/refs reported, not blocking DRAINED),
 * fail/destroy, probe fail-closed, flags legality and statistics.
 * Real CellCore/gate/fault host; real lifecycle service; no stubs.
 */
#include "unit/m3_lifecycle_test_util.h"

#include <lvmps/kernel/lifecycle.h>
#include <lvmps/kernel/retire.h>

int main(void)
{
    m3l_result r;
    m3l_env e;
    lv_err err;
    lv_cell_id root;
    lv_cell_id task;
    lv_cell_id task2;
    lv_cell_id task_nd;
    lv_cell_id kid;
    lv_cell_id dcell;
    lv_cell_id fcell;
    lv_cell_id unknown;
    lv_task_info ti;
    lv_task_info ti2;
    lv_lifecycle_info li;
    lv_owner_record orc;
    lv_stop_report sr;
    lv_drain_state ds;
    lv_lifecycle_stats st;
    lv_task_spec spec;
    lv_task_revision rev;
    lv_cell_id zero;
    uint32_t fault_before = 0u;
    uint32_t fault_after = 0u;
    uint32_t i;
    int capacity_hit = 0;
    lv_err cap_err = LV_OK;
    static const char *const svc_a[] = {"svc.a"};

    memset(&r, 0, sizeof(r));
    memset(&zero, 0, sizeof(zero));
    memset(&unknown, 0, sizeof(unknown));
    unknown.realm = M3L_REALM;
    unknown.instance = 9999u;
    unknown.generation = 1u;

    err = m3l_start(&e, 1, 1);
    m3l_check(&r, "start", err == LV_OK && e.ops != NULL &&
                  e.ops->api_version == LVMPS_LIFECYCLE_API_VERSION &&
                  e.ops->struct_size == (uint32_t)sizeof(lv_lifecycle_ops),
              "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3l_finish(&r, "m3_lifecycle_core_test");
    }

    /* ---- read-only / unknown cell ---- */
    err = m3l_get_info(&e, unknown, &li);
    m3l_check(&r, "unknown_cell_info",
              err == LV_E_STALE_HANDLE &&
                  e.diag.reason == LV_REASON_HANDLE_STALE &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_UNKNOWN),
              "err=%s reason=%s detail=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason),
              e.diag.detail ? e.diag.detail : "?");

    err = m3l_make_cell(&e, zero, 1, &root);
    m3l_check(&r, "make_root", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* ---- create_task: positive + plan fields + events ---- */
    m3l_obs_reset(&e.obs);
    err = m3l_create_task(&e, root, &task, &ti);
    m3l_check(&r, "create_task",
              err == LV_OK && ti.state == (uint32_t)LV_CELL_READY &&
                  m3l_cell_eq(ti.parent, root) &&
                  m3l_cell_eq(ti.lifecycle_owner, root) &&
                  ti.plan_version == 1u && ti.plan_revisions == 0u &&
                  ti.quota_units == 64u && ti.task_set_id == UINT64_C(0x7A5C) &&
                  ti.allowed_effects == (uint32_t)LV_TASK_EFFECT_STATE &&
                  ti.on_expiry == (uint32_t)LV_TASK_EXPIRY_CANCEL &&
                  ti.subject != NULL && strcmp(ti.subject, "subject") == 0 &&
                  ti.goal != NULL && strcmp(ti.goal, "goal") == 0 &&
                  ti.output_contract != NULL &&
                  strcmp(ti.output_contract, "output") == 0 &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_TASK_CREATED) == 1u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_REAUTH_REQUIRED) == 1u,
              "err=%s detail=%s state=%u", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?", ti.state);

    memset(&ti2, 0, sizeof(ti2));
    ti2.struct_size = (uint32_t)sizeof(ti2);
    err = e.ops->get_task(e.ops->ctx, task, &ti2, &e.diag);
    m3l_check(&r, "get_task",
              err == LV_OK && m3l_cell_eq(ti2.cell, task) &&
                  ti2.plan_version == 1u &&
                  ti2.completion_criteria != NULL &&
                  strcmp(ti2.completion_criteria, "criteria") == 0,
              "err=%s", lvmps_err_name(err));

    err = m3l_get_info(&e, root, &li);
    m3l_check(&r, "parent_child_count", err == LV_OK && li.child_count == 1u,
              "err=%s children=%llu", lvmps_err_name(err),
              (unsigned long long)li.child_count);

    err = e.ops->get_owner(e.ops->ctx, task, &orc, &e.diag);
    m3l_check(&r, "get_owner_default",
              err == LV_OK && m3l_cell_eq(orc.lifecycle_owner, root) &&
                  orc.owner_gen == 0u && m3l_cell_zero(orc.previous_owner),
              "err=%s", lvmps_err_name(err));

    /* non-task get_task */
    memset(&ti2, 0, sizeof(ti2));
    ti2.struct_size = (uint32_t)sizeof(ti2);
    err = e.ops->get_task(e.ops->ctx, root, &ti2, &e.diag);
    m3l_check(&r, "get_task_non_task",
              err == LV_E_OUT_OF_SCOPE &&
                  e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PHASE),
              "err=%s reason=%s detail=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason),
              e.diag.detail ? e.diag.detail : "?");

    /* mode escalation */
    m3l_spec_init(&spec, root);
    spec.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    err = e.ops->create_task(e.ops->ctx, &spec, &task2, NULL, &e.diag);
    m3l_check(&r, "create_task_mode_escalation",
              err == LV_E_OUT_OF_SCOPE &&
                  e.diag.reason == LV_REASON_MODE_VIOLATION &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_SCOPE),
              "err=%s reason=%s detail=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason),
              e.diag.detail ? e.diag.detail : "?");

    /* reserved task flag rejected */
    m3l_spec_init(&spec, root);
    spec.flags = 0x80u;
    err = e.ops->create_task(e.ops->ctx, &spec, &task2, NULL, &e.diag);
    m3l_check(&r, "create_task_reserved_flag",
              err == LV_E_INTERNAL &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_ARGS),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* legal task flags accepted (DYNAMIC_EXPANSION | SOLIDIFIED_TEMPLATE) */
    m3l_spec_init(&spec, root);
    spec.flags = (uint32_t)(LV_TASK_FLAG_DYNAMIC_EXPANSION |
                            LV_TASK_FLAG_SOLIDIFIED_TEMPLATE);
    memset(&ti2, 0, sizeof(ti2));
    ti2.struct_size = (uint32_t)sizeof(ti2);
    err = e.ops->create_task(e.ops->ctx, &spec, &task2, &ti2, &e.diag);
    m3l_check(&r, "create_task_legal_flags",
              err == LV_OK &&
                  ti2.flags ==
                      (uint32_t)(LV_TASK_FLAG_DYNAMIC_EXPANSION |
                                 LV_TASK_FLAG_SOLIDIFIED_TEMPLATE),
              "err=%s flags=0x%x", lvmps_err_name(err), ti2.flags);

    /* task without dynamic expansion cannot be revised */
    m3l_spec_init(&spec, root);
    spec.flags = 0u;
    err = e.ops->create_task(e.ops->ctx, &spec, &task_nd, NULL, &e.diag);
    m3l_check(&r, "create_task_no_dynamic", err == LV_OK, "err=%s",
              lvmps_err_name(err));

    /* ---- activate: READY -> RUNNING only ---- */
    err = m3l_activate(&e, task, &li);
    m3l_check(&r, "activate",
              err == LV_OK && li.state == (uint32_t)LV_CELL_RUNNING &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_ACTIVATED) == 1u &&
                  m3l_obs_seen_before(&e.obs, LV_LIFECYCLE_EVENT_TASK_CREATED,
                                      LV_LIFECYCLE_EVENT_ACTIVATED) != 0,
              "err=%s state=%u", lvmps_err_name(err), li.state);
    err = m3l_activate(&e, task, NULL);
    m3l_check(&r, "activate_not_ready",
              err == LV_E_NOT_READY &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PHASE),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* ---- revise_plan: additive only ---- */
    err = m3l_make_cell(&e, task, 0, &kid);
    m3l_check(&r, "make_child", err == LV_OK, "err=%s", lvmps_err_name(err));
    memset(&rev, 0, sizeof(rev));
    rev.struct_size = (uint32_t)sizeof(rev);
    rev.new_plan_version = 2u;
    rev.add_service_count = 1u;
    rev.add_required_services = svc_a;
    rev.add_effect_mask = (uint32_t)LV_TASK_EFFECT_EXTERNAL;
    rev.add_child_count = 1u;
    rev.add_children = &kid;
    rev.add_quota_units = 10u;
    (void)m3l_op(&e, &rev.op);
    rev.actor = task;
    rev.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    m3l_obs_reset(&e.obs);
    memset(&ti2, 0, sizeof(ti2));
    ti2.struct_size = (uint32_t)sizeof(ti2);
    err = e.ops->revise_plan(e.ops->ctx, task, &rev, &ti2, &e.diag);
    m3l_check(&r, "revise_plan_additive",
              err == LV_OK && ti2.plan_version == 2u &&
                  ti2.plan_revisions == 1u && ti2.quota_units == 74u &&
                  ti2.allowed_effects ==
                      (uint32_t)(LV_TASK_EFFECT_STATE |
                                 LV_TASK_EFFECT_EXTERNAL) &&
                  ti2.required_service_count == 1u &&
                  ti2.required_services != NULL &&
                  strcmp(ti2.required_services[0], "svc.a") == 0 &&
                  ti2.child_count == 1u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_PLAN_REVISED) == 1u,
              "err=%s ver=%llu rev=%llu quota=%llu detail=%s",
              lvmps_err_name(err), (unsigned long long)ti2.plan_version,
              (unsigned long long)ti2.plan_revisions,
              (unsigned long long)ti2.quota_units,
              e.diag.detail ? e.diag.detail : "?");

    /* version must increase */
    rev.new_plan_version = 2u;
    rev.add_service_count = 0u;
    rev.add_effect_mask = 0u;
    rev.add_child_count = 0u;
    rev.add_quota_units = 0u;
    err = e.ops->revise_plan(e.ops->ctx, task, &rev, &ti2, &e.diag);
    m3l_check(&r, "revise_plan_version_not_greater",
              err == LV_E_TYPE_MISMATCH &&
                  e.diag.reason == LV_REASON_VERSION_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PLAN),
              "err=%s reason=%s detail=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason),
              e.diag.detail ? e.diag.detail : "?");

    /* duplicate service */
    rev.new_plan_version = 3u;
    rev.add_service_count = 1u;
    rev.add_required_services = svc_a;
    err = e.ops->revise_plan(e.ops->ctx, task, &rev, &ti2, &e.diag);
    m3l_check(&r, "revise_plan_duplicate_service",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PLAN),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* unknown effect bit */
    rev.add_service_count = 0u;
    rev.add_effect_mask = 1u << 5;
    err = e.ops->revise_plan(e.ops->ctx, task, &rev, &ti2, &e.diag);
    m3l_check(&r, "revise_plan_unknown_effect",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PLAN),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* non-child add */
    rev.add_effect_mask = 0u;
    rev.add_child_count = 1u;
    rev.add_children = &root;
    err = e.ops->revise_plan(e.ops->ctx, task, &rev, &ti2, &e.diag);
    m3l_check(&r, "revise_plan_non_child",
              err == LV_E_OUT_OF_SCOPE &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PLAN),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* duplicate child */
    rev.add_children = &kid;
    err = e.ops->revise_plan(e.ops->ctx, task, &rev, &ti2, &e.diag);
    m3l_check(&r, "revise_plan_duplicate_child",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PLAN),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* failed revisions changed nothing */
    err = e.ops->get_task(e.ops->ctx, task, &ti2, &e.diag);
    m3l_check(&r, "revise_plan_failure_no_change",
              err == LV_OK && ti2.plan_version == 2u &&
                  ti2.plan_revisions == 1u && ti2.quota_units == 74u,
              "err=%s ver=%llu rev=%llu", lvmps_err_name(err),
              (unsigned long long)ti2.plan_version,
              (unsigned long long)ti2.plan_revisions);

    /* revise on task without dynamic expansion */
    rev.new_plan_version = 2u;
    rev.add_child_count = 0u;
    rev.add_effect_mask = 0u;
    err = e.ops->revise_plan(e.ops->ctx, task_nd, &rev, &ti2, &e.diag);
    m3l_check(&r, "revise_plan_not_dynamic",
              err == LV_E_TYPE_MISMATCH &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PLAN),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* ---- stop: four independent facts, work_stopped always 0 ---- */
    m3l_obs_reset(&e.obs);
    err = m3l_stop_req(&e, task, 0u, &sr);
    m3l_check(&r, "stop_closes_admission",
              err == LV_OK && sr.state == (uint32_t)LV_CELL_DRAINING &&
                  sr.admission_closed == 1u && sr.cancel_requested == 0u &&
                  sr.completion_withdrawn == 0u && sr.work_stopped == 0u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_STOP_REQUESTED) ==
                      1u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_ADMISSION_CLOSED) ==
                      1u &&
                  m3l_obs_seen_before(&e.obs,
                                      LV_LIFECYCLE_EVENT_STOP_REQUESTED,
                                      LV_LIFECYCLE_EVENT_ADMISSION_CLOSED) !=
                      0,
              "err=%s state=%u", lvmps_err_name(err), sr.state);
    err = m3l_get_info(&e, task, &li);
    m3l_check(&r, "stop_state_draining",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DRAINING,
              "err=%s state=%u", lvmps_err_name(err), li.state);

    /* legal STOP flags accepted; repeat stop is idempotent, no second
     * ADMISSION_CLOSED; propagates to owned child; report keeps facts */
    err = m3l_stop_req(&e, task,
                       (uint32_t)(LV_STOP_FLAG_CANCEL |
                                  LV_STOP_FLAG_WITHDRAW_COMPLETION |
                                  LV_STOP_FLAG_PROPAGATE_CHILDREN),
                       &sr);
    m3l_check(&r, "stop_legal_flags_repeat",
              err == LV_OK && sr.state == (uint32_t)LV_CELL_DRAINING &&
                  sr.admission_closed == 1u && sr.cancel_requested == 1u &&
                  sr.completion_withdrawn == 1u && sr.work_stopped == 0u &&
                  sr.children_stopping == 1u &&
                  /* one ADMISSION_CLOSED for the task and one propagated to the
                   * owned child; the earlier non-propagating stop emitted one */
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_ADMISSION_CLOSED) ==
                      2u,
              "err=%s state=%u cancel=%u withdraw=%u children=%llu "
              "closed_events=%u detail=%s",
              lvmps_err_name(err), sr.state, sr.cancel_requested,
              sr.completion_withdrawn, (unsigned long long)sr.children_stopping,
              m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_ADMISSION_CLOSED),
              e.diag.detail ? e.diag.detail : "?");
    err = m3l_get_info(&e, kid, &li);
    m3l_check(&r, "stop_propagated_child",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DRAINING,
              "err=%s state=%u", lvmps_err_name(err), li.state);

    /* reserved STOP flag rejected, no state change */
    err = m3l_stop_req(&e, task, 0x80u, &sr);
    m3l_check(&r, "stop_reserved_flag",
              err == LV_E_INTERNAL &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_ARGS),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* ---- drain: children do NOT block DRAINED; reasons/ready report them ---- */
    m3l_obs_reset(&e.obs);
    m3l_probe_reset(&e.probe);
    err = m3l_drain(&e, task, &ds);
    m3l_check(&r, "drain_children_reported_not_blocking",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINED &&
                  (ds.reasons & (uint32_t)LV_DRAIN_REASON_CHILDREN) != 0u &&
                  ds.active_children == 1u && ds.ready_to_destroy == 0u &&
                  ds.in_flight == 0u && ds.pending_writes == 0u &&
                  ds.background == 0u && ds.refs == 0u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_DRAINED) == 1u,
              "err=%s state=%u reasons=0x%x children=%llu ready=%u "
              "detail=%s",
              lvmps_err_name(err), ds.state, ds.reasons,
              (unsigned long long)ds.active_children, ds.ready_to_destroy,
              e.diag.detail ? e.diag.detail : "?");

    /* repeated drain on DRAINED is idempotent and emits no second DRAINED */
    err = m3l_drain(&e, task, &ds);
    m3l_check(&r, "drain_repeat_idempotent",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINED &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_DRAINED) == 1u,
              "err=%s state=%u", lvmps_err_name(err), ds.state);

    /* destroy blocked by active child */
    err = m3l_destroy(&e, task, &li);
    m3l_check(&r, "destroy_blocked_by_child",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_DRAIN),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* drain+destroy the child, then the task can be destroyed */
    err = m3l_drain(&e, kid, &ds);
    m3l_check(&r, "drain_child", err == LV_OK &&
              ds.state == (uint32_t)LV_CELL_DRAINED &&
              ds.ready_to_destroy == 1u, "err=%s state=%u ready=%u",
              lvmps_err_name(err), ds.state, ds.ready_to_destroy);
    err = m3l_destroy(&e, kid, &li);
    m3l_check(&r, "destroy_child",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DESTROYED,
              "err=%s state=%u detail=%s", lvmps_err_name(err), li.state,
              e.diag.detail ? e.diag.detail : "?");

    err = m3l_drain(&e, task, &ds);
    m3l_check(&r, "drain_after_child_gone",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINED &&
                  ds.active_children == 0u && ds.reasons == 0u &&
                  ds.ready_to_destroy == 1u,
              "err=%s state=%u reasons=0x%x ready=%u", lvmps_err_name(err),
              ds.state, ds.reasons, ds.ready_to_destroy);
    err = m3l_destroy(&e, task, &li);
    m3l_check(&r, "destroy_task",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DESTROYED,
              "err=%s state=%u detail=%s", lvmps_err_name(err), li.state,
              e.diag.detail ? e.diag.detail : "?");

    /* DESTROYED absorbing: stop/drain/destroy rejected */
    err = m3l_stop_req(&e, task, 0u, &sr);
    m3l_check(&r, "stop_on_destroyed",
              err == LV_E_DESTROYED &&
                  e.diag.reason == LV_REASON_NOT_READY &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PHASE),
              "err=%s reason=%s detail=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason),
              e.diag.detail ? e.diag.detail : "?");
    err = m3l_drain(&e, task, &ds);
    m3l_check(&r, "drain_on_destroyed",
              err == LV_E_NOT_READY &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PHASE),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    err = m3l_destroy(&e, task, &li);
    m3l_check(&r, "destroy_twice",
              err == LV_E_DESTROYED &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PHASE),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    err = m3l_get_info(&e, task, &li);
    m3l_check(&r, "destroyed_get_info",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DESTROYED,
              "err=%s state=%u", lvmps_err_name(err), li.state);

    /* ---- drain: three in-flight classes block DRAINED; refs do not ---- */
    err = m3l_make_cell(&e, zero, 1, &dcell);
    m3l_check(&r, "make_drain_cell", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    err = m3l_stop_req(&e, dcell, 0u, NULL);
    m3l_check(&r, "stop_drain_cell", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    m3l_obs_reset(&e.obs);
    m3l_probe_reset(&e.probe);
    e.probe.pending_writes = 2u;
    err = m3l_drain(&e, dcell, &ds);
    m3l_check(&r, "drain_pending_writes_block",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINING &&
                  (ds.reasons & (uint32_t)LV_DRAIN_REASON_PENDING_WRITES) !=
                      0u &&
                  ds.pending_writes == 2u && ds.ready_to_destroy == 0u &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_DRAINED) == 0u,
              "err=%s state=%u reasons=0x%x pw=%llu", lvmps_err_name(err),
              ds.state, ds.reasons, (unsigned long long)ds.pending_writes);
    m3l_probe_reset(&e.probe);
    e.probe.background = 3u;
    e.probe.in_flight = 4u;
    err = m3l_drain(&e, dcell, &ds);
    m3l_check(&r, "drain_background_inflight_block",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINING &&
                  (ds.reasons & (uint32_t)LV_DRAIN_REASON_BACKGROUND) != 0u &&
                  (ds.reasons & (uint32_t)LV_DRAIN_REASON_IN_FLIGHT) != 0u &&
                  ds.in_flight == 4u && ds.background == 3u,
              "err=%s state=%u reasons=0x%x", lvmps_err_name(err), ds.state,
              ds.reasons);
    /* probe error fails closed with lifecycle.probe, state stays DRAINING */
    m3l_probe_reset(&e.probe);
    e.probe.override_status = 1;
    e.probe.status = LV_E_OUT_OF_SCOPE;
    err = m3l_drain(&e, dcell, &ds);
    m3l_check(&r, "drain_probe_error_fail_closed",
              err == LV_E_OUT_OF_SCOPE &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PROBE),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    err = m3l_get_info(&e, dcell, &li);
    m3l_check(&r, "drain_probe_error_state", err == LV_OK &&
              li.state == (uint32_t)LV_CELL_DRAINING, "state=%u", li.state);
    /* refs only: DRAINED per header (three classes zero), reasons REFS,
     * ready_to_destroy=0, destroy blocked */
    m3l_probe_reset(&e.probe);
    e.probe.refs = 5u;
    err = m3l_drain(&e, dcell, &ds);
    m3l_check(&r, "drain_refs_reported_not_blocking",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINED &&
                  (ds.reasons & (uint32_t)LV_DRAIN_REASON_REFS) != 0u &&
                  ds.refs == 5u && ds.ready_to_destroy == 0u,
              "err=%s state=%u reasons=0x%x refs=%llu", lvmps_err_name(err),
              ds.state, ds.reasons, (unsigned long long)ds.refs);
    err = m3l_destroy(&e, dcell, &li);
    m3l_check(&r, "destroy_blocked_by_refs",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_DRAIN),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    m3l_probe_reset(&e.probe);
    err = m3l_drain(&e, dcell, &ds);
    m3l_check(&r, "drain_refs_cleared",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINED &&
                  ds.reasons == 0u && ds.ready_to_destroy == 1u,
              "err=%s state=%u reasons=0x%x", lvmps_err_name(err), ds.state,
              ds.reasons);
    err = m3l_destroy(&e, dcell, &li);
    m3l_check(&r, "destroy_after_refs_cleared",
              err == LV_OK && li.state == (uint32_t)LV_CELL_DESTROYED,
              "err=%s state=%u", lvmps_err_name(err), li.state);

    /* ---- fail / destroy FAILED requires takeover or settled evidence ---- */
    err = m3l_make_cell(&e, zero, 1, &fcell);
    m3l_check(&r, "make_fail_cell", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    (void)lvmps_fault_count(e.faults, &fault_before);
    m3l_obs_reset(&e.obs);
    err = m3l_fail(&e, fcell, &li);
    (void)lvmps_fault_count(e.faults, &fault_after);
    m3l_check(&r, "fail_cell",
              err == LV_OK && li.state == (uint32_t)LV_CELL_FAILED &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_FAILED) == 1u &&
                  fault_after == fault_before + 1u,
              "err=%s state=%u events=%u faults=%u->%u", lvmps_err_name(err),
              li.state, m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_FAILED),
              fault_before, fault_after);
    err = m3l_fail(&e, fcell, &li);
    m3l_check(&r, "fail_idempotent",
              err == LV_OK && li.state == (uint32_t)LV_CELL_FAILED &&
                  m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_FAILED) == 1u,
              "err=%s state=%u", lvmps_err_name(err), li.state);
    err = m3l_destroy(&e, fcell, &li);
    m3l_check(&r, "destroy_failed_requires_evidence",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_DRAIN),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    {
        lv_destroy_request dreq;
        lv_op_id dop;
        memset(&dreq, 0, sizeof(dreq));
        (void)m3l_op(&e, &dop);
        dreq.struct_size = (uint32_t)sizeof(dreq);
        dreq.cell = fcell;
        dreq.op = dop;
        dreq.actor = fcell;
        dreq.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
        dreq.evidence.version = 1u;
        memset(&li, 0, sizeof(li));
        li.struct_size = (uint32_t)sizeof(li);
        m3l_obs_reset(&e.obs);
        lvmps_diag_clear(&e.diag);
        err = e.ops->destroy(e.ops->ctx, &dreq, &li, &e.diag);
        m3l_check(&r, "destroy_failed_with_evidence",
                  err == LV_OK && li.state == (uint32_t)LV_CELL_DESTROYED &&
                      m3l_obs_count(&e.obs, LV_LIFECYCLE_EVENT_DESTROYED) == 1u,
                  "err=%s state=%u detail=%s", lvmps_err_name(err), li.state,
                  e.diag.detail ? e.diag.detail : "?");
    }

    /* ---- parent state rules for create_task ---- */
    err = m3l_make_cell(&e, zero, 1, &dcell);
    if (err == LV_OK) {
        err = m3l_stop_req(&e, dcell, 0u, NULL);
    }
    err = m3l_create_task(&e, dcell, &task2, NULL);
    m3l_check(&r, "create_task_parent_draining",
              err == LV_E_DRAINING &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_PHASE),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* ---- capacity: task table exhausted fails closed ---- */
    for (i = 0u; i < 64u; ++i) {
        err = m3l_create_task(&e, root, &task2, NULL);
        if (err != LV_OK) {
            capacity_hit = 1;
            cap_err = err;
            break;
        }
    }
    m3l_check(&r, "task_capacity_fail_closed",
              capacity_hit != 0 && cap_err == LV_E_POOL_FULL &&
                  e.diag.reason == LV_REASON_CAPACITY &&
                  m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_CAPACITY),
              "hit=%d err=%s detail=%s", capacity_hit, lvmps_err_name(cap_err),
              e.diag.detail ? e.diag.detail : "?");

    /* ---- stats ---- */
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.ops->stats(e.ops->ctx, &st, &e.diag);
    m3l_check(&r, "stats",
              err == LV_OK && st.tasks == M3L_MAX_TASKS &&
                  st.task_creates == M3L_MAX_TASKS &&
                  st.plan_revisions == 1u && st.stops >= 4u &&
                  st.drains_completed >= 3u && st.drain_incomplete >= 2u &&
                  st.fails == 1u && st.destroys >= 4u &&
                  st.phase_rejects > 0u && st.capacity_rejects >= 1u,
              "err=%s tasks=%u creates=%llu planrev=%llu stops=%llu "
              "drains=%llu incomplete=%llu fails=%llu destroys=%llu "
              "phase_rej=%llu cap_rej=%llu",
              lvmps_err_name(err), st.tasks,
              (unsigned long long)st.task_creates,
              (unsigned long long)st.plan_revisions,
              (unsigned long long)st.stops,
              (unsigned long long)st.drains_completed,
              (unsigned long long)st.drain_incomplete,
              (unsigned long long)st.fails,
              (unsigned long long)st.destroys,
              (unsigned long long)st.phase_rejects,
              (unsigned long long)st.capacity_rejects);

    m3l_stop(&e);
    return m3l_finish(&r, "m3_lifecycle_core_test");
}

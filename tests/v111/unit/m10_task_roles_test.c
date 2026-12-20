/* M10 WP-11 task-role unit tests (G-28-1).
 *
 * Covers the public lv_task_spec.roles contract through the real lifecycle
 * service and CellCore: default TASK role, explicit role masks (including a
 * task carrying PROTOCOL_INSTANCE and becoming a protocol instance through
 * the real protocol_system), legacy pre-roles struct_size compatibility,
 * unknown-role rejection before side effects, roles as structural bits only
 * (the real gate still requires its own binding and auth hook), independent
 * stop boundaries, and concurrent creation with mixed role masks.
 */
#define _POSIX_C_SOURCE 200809L

#include "unit/m10_task_roles_test_util.h"

#include <lvmps/kernel/protocol.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

_Static_assert(LVMPS_TASK_SPEC_V1_SIZE == 248u,
               "legacy lv_task_spec size is pinned for old callers");
_Static_assert(offsetof(lv_task_spec, roles) == LVMPS_TASK_SPEC_V1_SIZE,
               "roles must be the trailing appended field");
_Static_assert(sizeof(lv_task_spec) > LVMPS_TASK_SPEC_V1_SIZE,
               "current lv_task_spec must be larger than its legacy size");

static int g_failed = 0;

static int tr_detail_is(const lv_diag *d, const char *tok)
{
    return d->detail != NULL && strcmp(d->detail, tok) == 0;
}

static void test_layout_and_defaults(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_task_spec spec;
    lv_task_info ti;
    lv_task_info ti2;
    lv_lifecycle_info li;
    uint32_t roles = 0u;
    lv_err err;

    memset(&r, 0, sizeof(r));
    m3l_check(&r, "layout.legacy_size_is_248",
              LVMPS_TASK_SPEC_V1_SIZE == 248u &&
                  offsetof(lv_task_spec, roles) == 248u,
              "v1=%u offset=%zu", (unsigned)LVMPS_TASK_SPEC_V1_SIZE,
              offsetof(lv_task_spec, roles));
    m3l_check(&r, "layout.roles_extends_struct",
              sizeof(lv_task_spec) > LVMPS_TASK_SPEC_V1_SIZE,
              "sizeof=%zu", sizeof(lv_task_spec));

    err = tr_start(&e, 1, 0);
    m3l_check(&r, "setup.lifecycle_and_protocol", err == LV_OK,
              "err=%u detail=%s", (unsigned)err,
              e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    if (err != LV_OK) {
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    err = tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                      &parent);
    m3l_check(&r, "setup.parent_cell", err == LV_OK, "err=%u",
              (unsigned)err);
    if (err != LV_OK) {
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }

    tr_spec_init(&spec, parent);
    spec.roles = 0u;
    err = tr_create_task(&e, &spec, &task, &ti);
    m3l_check(&r, "default.zero_roles_create_ok",
              err == LV_OK && lvmps_cell_id_valid(task),
              "err=%u (%s) detail=%s", (unsigned)err,
              lvmps_err_name(err),
              e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    m3l_check(&r, "default.info_roles_is_task",
              err == LV_OK && ti.roles == (uint32_t)LVMPS_ROLE_TASK,
              "roles=0x%x", ti.roles);
    m3l_check(&r, "default.cell_roles_is_task",
              tr_cell_roles(&e, task, &roles) &&
                  roles == (uint32_t)LVMPS_ROLE_TASK,
              "roles=0x%x", roles);
    m3l_check(&r, "default.get_task_roles_is_task",
              tr_get_task(&e, task, &ti2) == LV_OK &&
                  ti2.roles == (uint32_t)LVMPS_ROLE_TASK,
              "roles=0x%x", ti2.roles);
    m3l_check(&r, "default.get_info_roles_is_task",
              tr_get_info(&e, task, &li) == LV_OK &&
                  li.roles == (uint32_t)LVMPS_ROLE_TASK,
              "roles=0x%x", li.roles);
    m3l_check(&r, "default.structure_unchanged",
              ti.parent.realm == parent.realm &&
                  ti.parent.instance == parent.instance &&
                  ti.parent.generation == parent.generation &&
                  ti.mode == (uint32_t)LV_MODE_RESTRICTED &&
                  ti.quota_units == 64u && ti.max_inflight == 4u &&
                  li.state == (uint32_t)LV_CELL_READY,
              "mode=%u quota=%llu max_inflight=%llu state=%u",
              ti.mode, (unsigned long long)ti.quota_units,
              (unsigned long long)ti.max_inflight, li.state);
    tr_stop(&e);
    g_failed += m3l_finish(&r, "m10_task_roles_test");
}

static void test_explicit_protocol_instance_role(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_cell_id plain_task;
    lv_task_spec spec;
    lv_task_info ti;
    lv_task_info ti2;
    lv_lifecycle_info li;
    lv_protocol_instance_record rec;
    lv_protocol_instance_record rec2;
    uint32_t roles = 0u;
    uint32_t expected = (uint32_t)(LVMPS_ROLE_TASK |
                                   LVMPS_ROLE_PROTOCOL_INSTANCE);
    lv_err err;

    memset(&r, 0, sizeof(r));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK) {
        m3l_check(&r, "setup.explicit", 0, "start err=%u", (unsigned)err);
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    err = tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                      &parent);
    m3l_check(&r, "setup.explicit_parent", err == LV_OK, "err=%u",
              (unsigned)err);
    tr_spec_init(&spec, parent);
    spec.roles = (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE;
    err = tr_create_task(&e, &spec, &task, &ti);
    m3l_check(&r, "explicit.protocol_instance_task_created",
              err == LV_OK && ti.roles == expected,
              "err=%u (%s) roles=0x%x want=0x%x detail=%s", (unsigned)err,
              lvmps_err_name(err), ti.roles, expected,
              e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    m3l_check(&r, "explicit.cell_roles_add_task",
              tr_cell_roles(&e, task, &roles) && roles == expected,
              "roles=0x%x want=0x%x", roles, expected);
    m3l_check(&r, "explicit.get_task_roles",
              tr_get_task(&e, task, &ti2) == LV_OK &&
                  ti2.roles == expected,
              "roles=0x%x", ti2.roles);
    m3l_check(&r, "explicit.get_info_roles",
              tr_get_info(&e, task, &li) == LV_OK && li.roles == expected,
              "roles=0x%x", li.roles);

    err = m3l_activate(&e.lc, task, &li);
    m3l_check(&r, "explicit.activate_keeps_roles",
              err == LV_OK && li.state == (uint32_t)LV_CELL_RUNNING &&
                  li.roles == expected &&
                  li.mode == (uint32_t)LV_MODE_RESTRICTED,
              "err=%u state=%u roles=0x%x mode=%u", (unsigned)err,
              li.state, li.roles, li.mode);
    m3l_check(&r, "explicit.prologue_no_instance_side_effect",
              tr_create_instance(&e, task, &rec) == LV_OK &&
                  rec.state == (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED &&
                  rec.cell.realm == task.realm &&
                  rec.cell.instance == task.instance &&
                  rec.cell.generation == task.generation,
              "err=%u detail=%s state=%u", (unsigned)err,
              e.lc.diag.detail != NULL ? e.lc.diag.detail : "",
              rec.state);
    err = tr_publish_instance(&e, rec.instance_id, &rec2);
    m3l_check(&r, "explicit.task_can_publish_protocol_instance",
              err == LV_OK &&
                  rec2.state == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED &&
                  rec2.cell.instance == task.instance &&
                  rec2.generation == task.generation,
              "err=%u (%s) state=%u detail=%s", (unsigned)err,
              lvmps_err_name(err), rec2.state,
              e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    m3l_check(&r, "explicit.roles_quota_parent_unchanged",
              tr_get_task(&e, task, &ti2) == LV_OK &&
                  ti2.roles == expected &&
                  ti2.quota_units == 64u && ti2.max_inflight == 4u &&
                  ti2.mode == (uint32_t)LV_MODE_RESTRICTED &&
                  ti2.parent.instance == parent.instance &&
                  tr_get_info(&e, parent, &li) == LV_OK &&
                  li.state == (uint32_t)LV_CELL_RUNNING,
              "roles=0x%x quota=%llu parent_state=%u", ti2.roles,
              (unsigned long long)ti2.quota_units, li.state);

    /* Control: a default task (TASK only) still fails the protocol-system
     * PROTOCOL_INSTANCE structural precondition; roles do not replace it. */
    tr_spec_init(&spec, parent);
    spec.roles = 0u;
    err = tr_create_task(&e, &spec, &plain_task, &ti);
    m3l_check(&r, "explicit.default_task_created",
              err == LV_OK && ti.roles == (uint32_t)LVMPS_ROLE_TASK,
              "err=%u roles=0x%x", (unsigned)err, ti.roles);
    err = tr_create_instance(&e, plain_task, &rec);
    m3l_check(&r, "explicit.default_task_lacks_instance_role",
              err == LV_E_OUT_OF_SCOPE && tr_detail_is(&e.lc.diag,
                                                       "protocol.scope"),
              "err=%u (%s) detail=%s", (unsigned)err,
              lvmps_err_name(err),
              e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    tr_stop(&e);
    g_failed += m3l_finish(&r, "m10_task_roles_test");
}

static void test_explicit_role_combinations(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    const uint32_t requests[] = {
        (uint32_t)LVMPS_ROLE_TASK,
        (uint32_t)LVMPS_ROLE_BUSINESS,
        (uint32_t)(LVMPS_ROLE_PROTOCOL_INSTANCE |
                   LVMPS_ROLE_META_PROTOCOL),
        (uint32_t)(LVMPS_ROLE_PROTOCOL_SYSTEM | LVMPS_ROLE_BROKER),
        (uint32_t)LVMPS_ROLE_MASK,
        (uint32_t)(LVMPS_ROLE_MASK & ~(uint32_t)LVMPS_ROLE_TASK)
    };
    size_t i;
    lv_err err;

    memset(&r, 0, sizeof(r));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK) {
        m3l_check(&r, "setup.combos", 0, "start err=%u", (unsigned)err);
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    err = tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                      &parent);
    for (i = 0u; i < sizeof(requests) / sizeof(requests[0]); ++i) {
        lv_cell_id task;
        lv_task_spec spec;
        lv_task_info ti;
        uint32_t want = requests[i] | (uint32_t)LVMPS_ROLE_TASK;
        uint32_t cell_roles = 0u;
        char name[64];
        (void)snprintf(name, sizeof(name), "combo[%zu].request=0x%x", i,
                       requests[i]);
        tr_spec_init(&spec, parent);
        spec.roles = requests[i];
        err = tr_create_task(&e, &spec, &task, &ti);
        m3l_check(&r, name,
                  err == LV_OK && ti.roles == want &&
                      tr_cell_roles(&e, task, &cell_roles) &&
                      cell_roles == want,
                  "err=%u info=0x%x cell=0x%x want=0x%x", (unsigned)err,
                  ti.roles, cell_roles, want);
    }
    tr_stop(&e);
    g_failed += m3l_finish(&r, "m10_task_roles_test");
}

static void test_legacy_struct_size_and_bad_sizes(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_task_spec spec;
    lv_task_info ti;
    lv_lifecycle_stats before;
    lv_lifecycle_stats after;
    const uint32_t bad_sizes[] = {LVMPS_TASK_SPEC_V1_SIZE - 4u,
                                  LVMPS_TASK_SPEC_V1_SIZE + 4u,
                                  (uint32_t)sizeof(lv_task_spec) + 4u,
                                  0u, 4u};
    size_t i;
    lv_err err;

    memset(&r, 0, sizeof(r));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK) {
        m3l_check(&r, "setup.legacy", 0, "start err=%u", (unsigned)err);
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    err = tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                      &parent);
    if (err != LV_OK) {
        m3l_check(&r, "setup.legacy_parent", 0, "err=%u", (unsigned)err);
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }

    /* Simulate an old caller: struct_size is the pre-roles size and the bytes
     * after it (our roles slot) are garbage. The implementation must ignore
     * them, default to TASK, and never reject because of them. */
    tr_spec_init(&spec, parent);
    spec.struct_size = LVMPS_TASK_SPEC_V1_SIZE;
    spec.roles = 0xFFFFFFFFu;
    err = tr_create_task(&e, &spec, &task, &ti);
    m3l_check(&r, "legacy.old_size_garbage_ignored_default_task",
              err == LV_OK && ti.roles == (uint32_t)LVMPS_ROLE_TASK &&
                  tr_get_task(&e, task, &ti) == LV_OK &&
                  ti.roles == (uint32_t)LVMPS_ROLE_TASK,
              "err=%u (%s) roles=0x%x detail=%s", (unsigned)err,
              lvmps_err_name(err), ti.roles,
              e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    tr_spec_init(&spec, parent);
    spec.struct_size = LVMPS_TASK_SPEC_V1_SIZE;
    spec.roles = (1u << 31) | (1u << 10);
    err = tr_create_task(&e, &spec, &task, &ti);
    m3l_check(&r, "legacy.unknown_tail_bits_not_read",
              err == LV_OK && ti.roles == (uint32_t)LVMPS_ROLE_TASK,
              "err=%u roles=0x%x", (unsigned)err, ti.roles);

    m3l_check(&r, "sizes.snapshot", tr_stats(&e, &before) == LV_OK,
              "stats failed");
    for (i = 0u; i < sizeof(bad_sizes) / sizeof(bad_sizes[0]); ++i) {
        lv_cell_id bad = tr_zero();
        char name[64];
        (void)snprintf(name, sizeof(name), "sizes.bad_struct_size[%zu]=%u",
                       i, (unsigned)bad_sizes[i]);
        tr_spec_init(&spec, parent);
        spec.struct_size = bad_sizes[i];
        spec.roles = (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE;
        err = tr_create_task(&e, &spec, &bad, NULL);
        m3l_check(&r, name,
                  err == LV_E_INTERNAL &&
                      e.lc.diag.reason == LV_REASON_INTERNAL &&
                      tr_detail_is(&e.lc.diag, LVMPS_DETAIL_LIFECYCLE_ARGS) &&
                      !lvmps_cell_id_valid(bad),
                  "err=%u reason=%d detail=%s", (unsigned)err,
                  (int)e.lc.diag.reason,
                  e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    }
    m3l_check(&r, "sizes.failed_calls_no_side_effect",
              tr_stats(&e, &after) == LV_OK &&
                  after.task_creates == before.task_creates &&
                  after.tasks == before.tasks &&
                  tr_child_count(&e, parent) == before.tasks,
              "before tasks=%u creates=%llu after tasks=%u creates=%llu",
              before.tasks, (unsigned long long)before.task_creates,
              after.tasks, (unsigned long long)after.task_creates);
    tr_stop(&e);
    g_failed += m3l_finish(&r, "m10_task_roles_test");
}

static void test_unknown_role_bits_rejected(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_task_spec spec;
    lv_task_info ti;
    lv_lifecycle_stats before;
    lv_lifecycle_stats after;
    const uint32_t bad_roles[] = {1u << 10, 1u << 30, 1u << 31,
                                  (uint32_t)LVMPS_ROLE_MASK | (1u << 10),
                                  0xFFFFFC00u, 0xFFFFFFFFu};
    size_t i;
    lv_err err;

    memset(&r, 0, sizeof(r));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK) {
        m3l_check(&r, "setup.unknown", 0, "start err=%u", (unsigned)err);
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    err = tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                      &parent);
    if (err != LV_OK) {
        m3l_check(&r, "setup.unknown_parent", 0, "err=%u", (unsigned)err);
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    m3l_check(&r, "unknown.snapshot", tr_stats(&e, &before) == LV_OK,
              "stats failed");
    for (i = 0u; i < sizeof(bad_roles) / sizeof(bad_roles[0]); ++i) {
        lv_cell_id bad = tr_zero();
        char name[64];
        (void)snprintf(name, sizeof(name), "unknown.roles=0x%x rejected",
                       bad_roles[i]);
        tr_spec_init(&spec, parent);
        spec.roles = bad_roles[i];
        err = tr_create_task(&e, &spec, &bad, &ti);
        m3l_check(&r, name,
                  err == LV_E_INTERNAL &&
                      e.lc.diag.reason == LV_REASON_INTERNAL &&
                      tr_detail_is(&e.lc.diag, LVMPS_DETAIL_LIFECYCLE_ARGS) &&
                      !lvmps_cell_id_valid(bad),
                  "err=%u reason=%d detail=%s", (unsigned)err,
                  (int)e.lc.diag.reason,
                  e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    }
    m3l_check(&r, "unknown.no_cell_task_or_slot_leak",
              tr_stats(&e, &after) == LV_OK &&
                  after.task_creates == before.task_creates &&
                  after.tasks == before.tasks &&
                  tr_child_count(&e, parent) == before.tasks,
              "before tasks=%u creates=%llu after tasks=%u creates=%llu",
              before.tasks, (unsigned long long)before.task_creates,
              after.tasks, (unsigned long long)after.task_creates);
    /* Capacity/slot remains usable after rejected attempts. */
    tr_spec_init(&spec, parent);
    spec.roles = (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE;
    err = tr_create_task(&e, &spec, &task, &ti);
    m3l_check(&r, "unknown.valid_retry_succeeds_after_rejects",
              err == LV_OK &&
                  ti.roles == (uint32_t)(LVMPS_ROLE_TASK |
                                          LVMPS_ROLE_PROTOCOL_INSTANCE) &&
                  tr_stats(&e, &after) == LV_OK &&
                  after.task_creates == before.task_creates + 1u &&
                  after.tasks == before.tasks + 1u,
              "err=%u roles=0x%x tasks=%u creates=%llu", (unsigned)err,
              ti.roles, after.tasks,
              (unsigned long long)after.task_creates);
    tr_stop(&e);
    g_failed += m3l_finish(&r, "m10_task_roles_test");
}

static void test_roles_are_not_gate_permission(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_cell_id plain;
    lv_task_spec spec;
    lv_task_info ti;
    lv_lifecycle_info li;
    tr_gate_fx missing;
    tr_gate_fx gate;
    lv_diag diag;
    int called = 0;
    lv_err err;

    memset(&r, 0, sizeof(r));
    memset(&diag, 0, sizeof(diag));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK) {
        m3l_check(&r, "setup.gate", 0, "start err=%u", (unsigned)err);
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    err = tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                      &parent);
    if (err == LV_OK) {
        err = tr_add_cell(&e, parent, (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                          &plain);
    }
    tr_spec_init(&spec, parent);
    spec.roles = (uint32_t)(LVMPS_ROLE_MASK & ~(uint32_t)LVMPS_ROLE_TASK);
    if (err == LV_OK) {
        err = tr_create_task(&e, &spec, &task, &ti);
    }
    m3l_check(&r, "gate.setup_all_role_task_and_plain_cell",
              err == LV_OK && ti.roles == (uint32_t)LVMPS_ROLE_MASK,
              "err=%u roles=0x%x", (unsigned)err, ti.roles);
    if (err != LV_OK) {
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    err = m3l_activate(&e.lc, task, &li);
    m3l_check(&r, "gate.task_activated", err == LV_OK &&
              li.state == (uint32_t)LV_CELL_RUNNING, "err=%u state=%u",
              (unsigned)err, li.state);

    /* Gate with AUTH required but no AUTH hook registered: all-role task and
     * a plain cell are both rejected fail-closed, callback never invoked. */
    err = tr_gate_fx_init(&e, &missing, 0, 1);
    if (err == LV_OK) {
        err = tr_gate_bind_cell(&missing, task);
    }
    if (err == LV_OK) {
        err = tr_gate_bind_cell(&missing, plain);
    }
    m3l_check(&r, "gate.missing_auth_gate_ready", err == LV_OK,
              "err=%u", (unsigned)err);
    if (err == LV_OK) {
        called = -1;
        err = tr_gate_call(&missing, task, &called, &diag);
        m3l_check(&r, "gate.all_roles_with_missing_auth_denied",
                  err == LV_E_UNJUDGED && called == 0 &&
                      diag.reason == LV_REASON_AUTH_MISSING,
                  "err=%u (%s) reason=%d called=%d detail=%s",
                  (unsigned)err, lvmps_err_name(err), (int)diag.reason,
                  called, diag.detail != NULL ? diag.detail : "");
        called = -1;
        err = tr_gate_call(&missing, plain, &called, &diag);
        m3l_check(&r, "gate.plain_with_missing_auth_denied_same",
                  err == LV_E_UNJUDGED && called == 0 &&
                      diag.reason == LV_REASON_AUTH_MISSING,
                  "err=%u reason=%d called=%d", (unsigned)err,
                  (int)diag.reason, called);
    }

    /* Gate with a real AUTH hook controlled by test state. Before the task
     * has its own version binding the request is rejected; roles do not
     * stand in for a binding. After binding, the same hook verdict applies
     * to the all-role task and the plain business cell alike. */
    err = tr_gate_fx_init(&e, &gate, 1, 1);
    m3l_check(&r, "gate.hook_gate_ready", err == LV_OK, "err=%u",
              (unsigned)err);
    if (err == LV_OK) {
        err = tr_gate_bind_cell(&gate, plain);
    }
    gate.hook.allow = 1;
    if (err == LV_OK) {
        called = -1;
        err = tr_gate_call(&gate, task, &called, &diag);
        m3l_check(&r, "gate.all_roles_without_own_binding_denied",
                  err != LV_OK && called == 0,
                  "err=%u (%s) called=%d reason=%d", (unsigned)err,
                  lvmps_err_name(err), called, (int)diag.reason);
        err = tr_gate_bind_cell(&gate, task);
    }
    m3l_check(&r, "gate.bind_task", err == LV_OK, "err=%u",
              (unsigned)err);
    if (err == LV_OK) {
        gate.hook.allow = 1;
        called = -1;
        err = tr_gate_call(&gate, task, &called, &diag);
        m3l_check(&r, "gate.all_roles_with_allow_hook_and_binding_allowed",
                  err == LV_OK && called == 1,
                  "err=%u (%s) called=%d detail=%s", (unsigned)err,
                  lvmps_err_name(err), called,
                  diag.detail != NULL ? diag.detail : "");
        gate.hook.allow = 1;
        called = -1;
        err = tr_gate_call(&gate, plain, &called, &diag);
        m3l_check(&r, "gate.plain_with_allow_hook_and_binding_allowed",
                  err == LV_OK && called == 1,
                  "err=%u called=%d", (unsigned)err, called);
        gate.hook.allow = 0;
        called = -1;
        err = tr_gate_call(&gate, task, &called, &diag);
        m3l_check(&r, "gate.all_roles_with_deny_hook_denied",
                  err == LV_E_OUT_OF_SCOPE && called == 0 &&
                      diag.reason == LV_REASON_OUT_OF_SCOPE,
                  "err=%u (%s) reason=%d called=%d", (unsigned)err,
                  lvmps_err_name(err), (int)diag.reason, called);
        gate.hook.allow = 0;
        called = -1;
        err = tr_gate_call(&gate, plain, &called, &diag);
        m3l_check(&r, "gate.plain_with_deny_hook_denied_same",
                  err == LV_E_OUT_OF_SCOPE && called == 0 &&
                      diag.reason == LV_REASON_OUT_OF_SCOPE,
                  "err=%u called=%d reason=%d", (unsigned)err, called,
                  (int)diag.reason);
        m3l_check(&r, "gate.hook_was_actually_evaluated",
                  gate.hook.calls >= 4, "calls=%d", gate.hook.calls);
    }
    tr_stop(&e);
    g_failed += m3l_finish(&r, "m10_task_roles_test");
}

static void test_roles_keep_independent_stop_boundary(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_cell_id sibling;
    lv_task_spec spec;
    lv_task_info ti;
    lv_stop_report sr;
    lv_drain_state ds;
    lv_lifecycle_info li;
    lv_err err;

    memset(&r, 0, sizeof(r));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK) {
        m3l_check(&r, "setup.stop", 0, "start err=%u", (unsigned)err);
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    err = tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                      &parent);
    tr_spec_init(&spec, parent);
    spec.roles = (uint32_t)(LVMPS_ROLE_PROTOCOL_INSTANCE |
                            LVMPS_ROLE_META_PROTOCOL);
    if (err == LV_OK) {
        err = tr_create_task(&e, &spec, &task, &ti);
    }
    tr_spec_init(&spec, parent);
    if (err == LV_OK) {
        err = tr_create_task(&e, &spec, &sibling, &ti);
    }
    if (err == LV_OK) {
        err = m3l_activate(&e.lc, task, &li);
    }
    if (err == LV_OK) {
        err = m3l_activate(&e.lc, sibling, &li);
    }
    m3l_check(&r, "stop.setup_composed_task_and_sibling_running",
              err == LV_OK && li.state == (uint32_t)LV_CELL_RUNNING,
              "err=%u state=%u", (unsigned)err, li.state);
    if (err != LV_OK) {
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = m3l_stop_req(&e.lc, task, 0u, &sr);
    m3l_check(&r, "stop.composed_task_draining_only_itself",
              err == LV_OK && sr.state == (uint32_t)LV_CELL_DRAINING &&
                  tr_get_info(&e, sibling, &li) == LV_OK &&
                  li.state == (uint32_t)LV_CELL_RUNNING &&
                  tr_get_info(&e, parent, &li) == LV_OK &&
                  li.state == (uint32_t)LV_CELL_RUNNING,
              "err=%u task_state=%u sibling=%u parent=%u", (unsigned)err,
              sr.state, li.state, li.state);
    err = m3l_drain(&e.lc, task, &ds);
    m3l_check(&r, "stop.composed_task_drains",
              err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINED,
              "err=%u state=%u reasons=0x%x", (unsigned)err, ds.state,
              ds.reasons);
    err = m3l_destroy(&e.lc, task, &li);
    {
        uint32_t destroyed_state = li.state;
        lv_lifecycle_info sib_li;
        lv_lifecycle_info par_li;
        lv_err serr = tr_get_info(&e, sibling, &sib_li);
        lv_err perr = tr_get_info(&e, parent, &par_li);
        m3l_check(&r, "stop.composed_task_destroyed_parent_sibling_alive",
                  err == LV_OK &&
                      destroyed_state == (uint32_t)LV_CELL_DESTROYED &&
                      serr == LV_OK &&
                      sib_li.state == (uint32_t)LV_CELL_RUNNING &&
                      sib_li.roles == (uint32_t)LVMPS_ROLE_TASK &&
                      perr == LV_OK &&
                      par_li.state == (uint32_t)LV_CELL_RUNNING &&
                      par_li.roles == (uint32_t)LVMPS_ROLE_BUSINESS,
                  "err=%u destroyed_state=%u sibling_state=%u parent_state=%u",
                  (unsigned)err, destroyed_state, sib_li.state,
                  par_li.state);
    }
    tr_stop(&e);
    g_failed += m3l_finish(&r, "m10_task_roles_test");
}

typedef struct tr_worker {
    tr_env *e;
    lv_cell_id parent;
    int invalid;
    int fail;
    int created;
} tr_worker;

static void *tr_valid_worker(void *arg)
{
    tr_worker *w = (tr_worker *)arg;
    static const uint32_t role_choices[3] = {
        0u,
        (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE,
        (uint32_t)(LVMPS_ROLE_BUSINESS | LVMPS_ROLE_PROTOCOL_INSTANCE)
    };
    int i;
    for (i = 0; i < 3; ++i) {
        lv_task_spec spec;
        lv_task_info ti;
        lv_cell_id task = tr_zero();
        uint32_t want = role_choices[i] | (uint32_t)LVMPS_ROLE_TASK;
        tr_spec_init(&spec, w->parent);
        spec.roles = role_choices[i];
        if (tr_create_task(w->e, &spec, &task, &ti) != LV_OK ||
            ti.roles != want || !lvmps_cell_id_valid(task)) {
            w->fail = 1;
            return NULL;
        }
        w->created += 1;
    }
    return NULL;
}

static void *tr_invalid_worker(void *arg)
{
    tr_worker *w = (tr_worker *)arg;
    int i;
    for (i = 0; i < 5; ++i) {
        lv_task_spec spec;
        lv_task_info ti;
        lv_cell_id task = tr_zero();
        lv_err err;
        tr_spec_init(&spec, w->parent);
        spec.roles = (uint32_t)(LVMPS_ROLE_PROTOCOL_INSTANCE | (1u << 10));
        err = tr_create_task(w->e, &spec, &task, &ti);
        if (err != LV_E_INTERNAL || lvmps_cell_id_valid(task) ||
            w->e->lc.diag.reason != LV_REASON_INTERNAL) {
            w->fail = 1;
            return NULL;
        }
    }
    return NULL;
}

static void test_concurrent_role_creates(void)
{
    enum { VALID_THREADS = 8, INVALID_THREADS = 4 };
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    tr_worker vw[VALID_THREADS];
    tr_worker iw[INVALID_THREADS];
    pthread_t vt[VALID_THREADS];
    pthread_t it[INVALID_THREADS];
    lv_lifecycle_stats st;
    lv_err err;
    int i;
    int join_ok = 1;
    int all_ok = 1;
    int total_created = 0;

    memset(&r, 0, sizeof(r));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK) {
        m3l_check(&r, "setup.concurrent", 0, "start err=%u",
                  (unsigned)err);
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    err = tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                      &parent);
    if (err != LV_OK) {
        m3l_check(&r, "setup.concurrent_parent", 0, "err=%u",
                  (unsigned)err);
        tr_stop(&e);
        g_failed += m3l_finish(&r, "m10_task_roles_test");
        return;
    }
    memset(vw, 0, sizeof(vw));
    memset(iw, 0, sizeof(iw));
    for (i = 0; i < VALID_THREADS; ++i) {
        vw[i].e = &e;
        vw[i].parent = parent;
        if (pthread_create(&vt[i], NULL, tr_valid_worker, &vw[i]) != 0) {
            join_ok = 0;
        }
    }
    for (i = 0; i < INVALID_THREADS; ++i) {
        iw[i].e = &e;
        iw[i].parent = parent;
        iw[i].invalid = 1;
        if (pthread_create(&it[i], NULL, tr_invalid_worker, &iw[i]) != 0) {
            join_ok = 0;
        }
    }
    for (i = 0; i < VALID_THREADS; ++i) {
        (void)pthread_join(vt[i], NULL);
        if (vw[i].fail != 0) {
            all_ok = 0;
        }
        total_created += vw[i].created;
    }
    for (i = 0; i < INVALID_THREADS; ++i) {
        (void)pthread_join(it[i], NULL);
        if (iw[i].fail != 0) {
            all_ok = 0;
        }
    }
    m3l_check(&r, "concurrent.threads_all_created_expected_roles",
              join_ok && all_ok && total_created == VALID_THREADS * 3,
              "join_ok=%d all_ok=%d total_created=%d", join_ok, all_ok,
              total_created);
    m3l_check(&r, "concurrent.stats_exact_and_invalid_side_effect_free",
              tr_stats(&e, &st) == LV_OK &&
                  st.task_creates == (uint64_t)(VALID_THREADS * 3) &&
                  st.tasks == (uint32_t)(VALID_THREADS * 3) &&
                  tr_child_count(&e, parent) ==
                      (uint32_t)(VALID_THREADS * 3),
              "creates=%llu tasks=%u children=%u",
              (unsigned long long)st.task_creates, st.tasks,
              tr_child_count(&e, parent));
    tr_stop(&e);
    g_failed += m3l_finish(&r, "m10_task_roles_test");
}

int main(void)
{
    test_layout_and_defaults();
    test_explicit_protocol_instance_role();
    test_explicit_role_combinations();
    test_legacy_struct_size_and_bad_sizes();
    test_unknown_role_bits_rejected();
    test_roles_are_not_gate_permission();
    test_roles_keep_independent_stop_boundary();
    test_concurrent_role_creates();
    return g_failed == 0 ? 0 : 1;
}

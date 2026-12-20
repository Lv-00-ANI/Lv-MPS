/* M10 WP-11 task-role adversarial checks (G-28-1).
 *
 * Mutations probed: child tasks silently inheriting roles, legacy struct_size
 * tail bytes used as a role smuggling channel, partial application of an
 * invalid role mask, role bits standing in for gate authorization, and a
 * concurrent mix of valid/invalid role masks. Exit 0 = no counterexample.
 */
#define _POSIX_C_SOURCE 200809L

#include "unit/m10_task_roles_test_util.h"

#include <lvmps/kernel/protocol.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

static int g_failed = 0;

static int adv_detail_is(const lv_diag *d, const char *tok)
{
    return d->detail != NULL && strcmp(d->detail, tok) == 0;
}

static void adv_check(m3l_result *r, const char *name, int cond,
                      const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static void adv_check(m3l_result *r, const char *name, int cond,
                      const char *fmt, ...)
{
    va_list ap;
    if (cond) {
        r->passed += 1;
        printf("PASS %s\n", name);
        return;
    }
    r->failed += 1;
    printf("FAIL %s: ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static int adv_finish(const m3l_result *r, const char *name)
{
    printf("[%s] passed=%d failed=%d\n", name, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

static void adv_not_inherited(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    lv_cell_id ptask;
    lv_cell_id child;
    lv_cell_id child_explicit;
    lv_task_spec spec;
    lv_task_info ti;
    lv_lifecycle_info li;
    lv_protocol_instance_record rec;
    uint32_t parent_task_roles = (uint32_t)(LVMPS_ROLE_TASK |
                                            LVMPS_ROLE_BUSINESS |
                                            LVMPS_ROLE_PROTOCOL_INSTANCE |
                                            LVMPS_ROLE_META_PROTOCOL);
    lv_err err;

    memset(&r, 0, sizeof(r));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK ||
        tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                    &parent) != LV_OK) {
        adv_check(&r, "not_inherited.setup", 0, "start err=%u",
                  (unsigned)err);
        tr_stop(&e);
        g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
        return;
    }
    tr_spec_init(&spec, parent);
    spec.roles = (uint32_t)(LVMPS_ROLE_BUSINESS |
                            LVMPS_ROLE_PROTOCOL_INSTANCE |
                            LVMPS_ROLE_META_PROTOCOL);
    err = tr_create_task(&e, &spec, &ptask, &ti);
    if (err == LV_OK) {
        err = m3l_activate(&e.lc, ptask, &li);
    }
    adv_check(&r, "not_inherited.parent_task_has_explicit_roles",
              err == LV_OK && ti.roles == parent_task_roles,
              "err=%u roles=0x%x want=0x%x", (unsigned)err, ti.roles,
              parent_task_roles);
    if (err != LV_OK) {
        tr_stop(&e);
        g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
        return;
    }

    tr_spec_init(&spec, ptask);
    spec.roles = 0u;
    err = tr_create_task(&e, &spec, &child, &ti);
    adv_check(&r, "not_inherited.default_child_is_task_only",
              err == LV_OK && ti.roles == (uint32_t)LVMPS_ROLE_TASK,
              "err=%u roles=0x%x", (unsigned)err, ti.roles);
    if (err == LV_OK) {
        err = m3l_activate(&e.lc, child, &li);
    }
    if (err == LV_OK) {
        err = tr_create_instance(&e, child, &rec);
    }
    adv_check(&r, "not_inherited.child_cannot_be_protocol_instance",
              err == LV_E_OUT_OF_SCOPE &&
                  adv_detail_is(&e.lc.diag, "protocol.scope"),
              "err=%u (%s) detail=%s", (unsigned)err,
              lvmps_err_name(err),
              e.lc.diag.detail != NULL ? e.lc.diag.detail : "");

    tr_spec_init(&spec, ptask);
    spec.roles = (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE;
    err = tr_create_task(&e, &spec, &child_explicit, &ti);
    if (err == LV_OK) {
        err = m3l_activate(&e.lc, child_explicit, &li);
    }
    if (err == LV_OK) {
        err = tr_create_instance(&e, child_explicit, &rec);
    }
    if (err == LV_OK) {
        lv_protocol_instance_record rec2;
        err = tr_publish_instance(&e, rec.instance_id, &rec2);
        if (err == LV_OK) {
            adv_check(&r, "not_inherited.explicit_child_can_be_instance",
                      rec2.state ==
                              (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED &&
                          ti.roles ==
                              (uint32_t)(LVMPS_ROLE_TASK |
                                         LVMPS_ROLE_PROTOCOL_INSTANCE),
                      "state=%u roles=0x%x", rec2.state, ti.roles);
        }
    }
    if (err != LV_OK) {
        adv_check(&r, "not_inherited.explicit_child_can_be_instance", 0,
                  "err=%u (%s) detail=%s", (unsigned)err,
                  lvmps_err_name(err),
                  e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    }
    adv_check(&r, "not_inherited.parent_roles_unchanged",
              tr_get_task(&e, ptask, &ti) == LV_OK &&
                  ti.roles == parent_task_roles,
              "roles=0x%x want=0x%x", ti.roles, parent_task_roles);
    tr_stop(&e);
    g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
}

static void adv_legacy_tail_not_role(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_task_spec spec;
    lv_task_info ti;
    lv_lifecycle_info li;
    lv_protocol_instance_record rec;
    lv_protocol_system_stats ps;
    lv_err err;

    memset(&r, 0, sizeof(r));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK ||
        tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                    &parent) != LV_OK) {
        adv_check(&r, "legacy.setup", 0, "start err=%u", (unsigned)err);
        tr_stop(&e);
        g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
        return;
    }
    tr_spec_init(&spec, parent);
    spec.struct_size = LVMPS_TASK_SPEC_V1_SIZE;
    spec.roles = (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE;
    err = tr_create_task(&e, &spec, &task, &ti);
    adv_check(&r, "legacy.valid_tail_role_is_ignored",
              err == LV_OK && ti.roles == (uint32_t)LVMPS_ROLE_TASK,
              "err=%u roles=0x%x", (unsigned)err, ti.roles);
    if (err == LV_OK) {
        err = m3l_activate(&e.lc, task, &li);
    }
    if (err == LV_OK) {
        err = tr_create_instance(&e, task, &rec);
    }
    adv_check(&r, "legacy.old_caller_cannot_smuggle_instance_role",
              err == LV_E_OUT_OF_SCOPE &&
                  adv_detail_is(&e.lc.diag, "protocol.scope"),
              "err=%u (%s) detail=%s", (unsigned)err,
              lvmps_err_name(err),
              e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    adv_check(&r, "legacy.no_instance_side_effect",
              tr_proto_stats(&e, &ps) == LV_OK && ps.instances == 0u,
              "instances=%llu", (unsigned long long)ps.instances);
    tr_stop(&e);
    g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
}

static void adv_invalid_mask_no_partial_apply(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_task_spec spec;
    lv_task_info ti;
    lv_lifecycle_info li;
    lv_lifecycle_stats before;
    lv_lifecycle_stats after;
    lv_protocol_instance_record rec;
    uint32_t children_before;
    lv_err err;

    memset(&r, 0, sizeof(r));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK ||
        tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                    &parent) != LV_OK ||
        tr_stats(&e, &before) != LV_OK) {
        adv_check(&r, "partial.setup", 0, "start err=%u",
                  (unsigned)err);
        tr_stop(&e);
        g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
        return;
    }
    children_before = tr_child_count(&e, parent);
    tr_spec_init(&spec, parent);
    spec.roles = (uint32_t)(LVMPS_ROLE_PROTOCOL_INSTANCE |
                            LVMPS_ROLE_BUSINESS | (1u << 10));
    task = tr_zero();
    err = tr_create_task(&e, &spec, &task, &ti);
    adv_check(&r, "partial.invalid_mask_rejected_whole",
              err == LV_E_INTERNAL &&
                  e.lc.diag.reason == LV_REASON_INTERNAL &&
                  adv_detail_is(&e.lc.diag, LVMPS_DETAIL_LIFECYCLE_ARGS) &&
                  !lvmps_cell_id_valid(task),
              "err=%u (%s) detail=%s", (unsigned)err,
              lvmps_err_name(err),
              e.lc.diag.detail != NULL ? e.lc.diag.detail : "");
    adv_check(&r, "partial.no_cell_slot_or_child_leak",
              tr_stats(&e, &after) == LV_OK &&
                  after.task_creates == before.task_creates &&
                  after.tasks == before.tasks &&
                  tr_child_count(&e, parent) == children_before,
              "tasks=%u creates=%llu children=%u", after.tasks,
              (unsigned long long)after.task_creates,
              tr_child_count(&e, parent));
    tr_spec_init(&spec, parent);
    spec.struct_size = LVMPS_TASK_SPEC_V1_SIZE + 4u;
    spec.roles = (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE;
    task = tr_zero();
    err = tr_create_task(&e, &spec, &task, &ti);
    adv_check(&r, "partial.noncontiguous_size_rejected",
              err == LV_E_INTERNAL && !lvmps_cell_id_valid(task) &&
                  tr_stats(&e, &after) == LV_OK &&
                  after.task_creates == before.task_creates &&
                  after.tasks == before.tasks,
              "err=%u tasks=%u creates=%llu", (unsigned)err,
              after.tasks, (unsigned long long)after.task_creates);
    tr_spec_init(&spec, parent);
    spec.roles = (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE;
    err = tr_create_task(&e, &spec, &task, &ti);
    if (err == LV_OK) {
        err = m3l_activate(&e.lc, task, &li);
    }
    if (err == LV_OK) {
        err = tr_create_instance(&e, task, &rec);
    }
    adv_check(&r, "partial.valid_retry_gets_exact_roles_and_instance",
              err == LV_OK &&
                  ti.roles == (uint32_t)(LVMPS_ROLE_TASK |
                                         LVMPS_ROLE_PROTOCOL_INSTANCE) &&
                  rec.cell.instance == task.instance &&
                  tr_stats(&e, &after) == LV_OK &&
                  after.task_creates == before.task_creates + 1u &&
                  after.tasks == before.tasks + 1u &&
                  tr_child_count(&e, parent) == children_before + 1u,
              "err=%u roles=0x%x tasks=%u creates=%llu", (unsigned)err,
              ti.roles, after.tasks,
              (unsigned long long)after.task_creates);
    tr_stop(&e);
    g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
}

static void adv_all_roles_gate_fail_closed(void)
{
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    lv_cell_id task;
    lv_task_spec spec;
    lv_task_info ti;
    lv_lifecycle_info li;
    tr_gate_fx gate;
    lv_diag diag;
    int called = 0;
    lv_err err;

    memset(&r, 0, sizeof(r));
    memset(&diag, 0, sizeof(diag));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK ||
        tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                    &parent) != LV_OK) {
        adv_check(&r, "gate.setup", 0, "start err=%u", (unsigned)err);
        tr_stop(&e);
        g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
        return;
    }
    tr_spec_init(&spec, parent);
    spec.roles = (uint32_t)(LVMPS_ROLE_MASK & ~(uint32_t)LVMPS_ROLE_TASK);
    err = tr_create_task(&e, &spec, &task, &ti);
    if (err == LV_OK) {
        err = m3l_activate(&e.lc, task, &li);
    }
    if (err == LV_OK) {
        err = tr_gate_fx_init(&e, &gate, 0, 1);
    }
    if (err == LV_OK) {
        err = tr_gate_bind_cell(&gate, task);
    }
    if (err == LV_OK) {
        called = -1;
        err = tr_gate_call(&gate, task, &called, &diag);
    }
    adv_check(&r, "gate.all_role_task_without_auth_hook_denied",
              err == LV_E_UNJUDGED && called == 0 &&
                  ti.roles == (uint32_t)LVMPS_ROLE_MASK &&
                  diag.reason == LV_REASON_AUTH_MISSING,
              "err=%u roles=0x%x called=%d reason=%d", (unsigned)err,
              ti.roles, called, (int)diag.reason);
    tr_stop(&e);
    g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
}

typedef struct adv_worker {
    tr_env *e;
    lv_cell_id parent;
    int valid;
    int loops;
    int fail;
    int created;
    lv_cell_id tasks[8];
} adv_worker;

static void *adv_worker_fn(void *arg)
{
    adv_worker *w = (adv_worker *)arg;
    int i;
    for (i = 0; i < w->loops; ++i) {
        lv_task_spec spec;
        lv_task_info ti;
        lv_cell_id task = tr_zero();
        lv_err err;
        tr_spec_init(&spec, w->parent);
        if (w->valid != 0) {
            spec.roles = (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE;
            err = tr_create_task(w->e, &spec, &task, &ti);
            if (err != LV_OK ||
                ti.roles != (uint32_t)(LVMPS_ROLE_TASK |
                                       LVMPS_ROLE_PROTOCOL_INSTANCE) ||
                !lvmps_cell_id_valid(task)) {
                w->fail = 1;
                return NULL;
            }
            if (w->created < 8) {
                w->tasks[w->created] = task;
            }
            w->created += 1;
        } else {
            spec.roles = (uint32_t)(LVMPS_ROLE_PROTOCOL_INSTANCE |
                                    (1u << 10));
            err = tr_create_task(w->e, &spec, &task, &ti);
            if (err != LV_E_INTERNAL || lvmps_cell_id_valid(task) ||
                w->e->lc.diag.reason != LV_REASON_INTERNAL) {
                w->fail = 1;
                return NULL;
            }
        }
    }
    return NULL;
}

static void adv_concurrent_mix(void)
{
    enum { THREADS = 8, VALID_LOOPS = 3, INVALID_LOOPS = 5 };
    m3l_result r;
    tr_env e;
    lv_cell_id parent;
    adv_worker w[THREADS];
    pthread_t t[THREADS];
    lv_lifecycle_stats st;
    lv_err err;
    int i;
    int j;
    int join_ok = 1;
    int all_ok = 1;
    int valid_created = 0;
    int inst_ok = 1;
    int expected_valid = (THREADS / 2) * VALID_LOOPS;

    memset(&r, 0, sizeof(r));
    err = tr_start(&e, 1, 0);
    if (err != LV_OK ||
        tr_add_cell(&e, tr_zero(), (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                    &parent) != LV_OK) {
        adv_check(&r, "concurrent.setup", 0, "start err=%u",
                  (unsigned)err);
        tr_stop(&e);
        g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
        return;
    }
    memset(w, 0, sizeof(w));
    for (i = 0; i < THREADS; ++i) {
        w[i].e = &e;
        w[i].parent = parent;
        w[i].valid = (i % 2 == 0) ? 1 : 0;
        w[i].loops = w[i].valid != 0 ? VALID_LOOPS : INVALID_LOOPS;
        if (pthread_create(&t[i], NULL, adv_worker_fn, &w[i]) != 0) {
            join_ok = 0;
        }
    }
    for (i = 0; i < THREADS; ++i) {
        (void)pthread_join(t[i], NULL);
        if (w[i].fail != 0) {
            all_ok = 0;
        }
        valid_created += w[i].created;
    }
    adv_check(&r, "concurrent.valid_exact_invalid_no_create",
              join_ok && all_ok && valid_created == expected_valid,
              "join=%d all_ok=%d valid_created=%d expected=%d", join_ok,
              all_ok, valid_created, expected_valid);
    adv_check(&r, "concurrent.lifecycle_counters_no_invalid_leak",
              tr_stats(&e, &st) == LV_OK &&
                  st.task_creates == (uint64_t)expected_valid &&
                  st.tasks == (uint32_t)expected_valid &&
                  tr_child_count(&e, parent) ==
                      (uint32_t)expected_valid,
              "creates=%llu tasks=%u children=%u",
              (unsigned long long)st.task_creates, st.tasks,
              tr_child_count(&e, parent));
    /* Every concurrently created PI task actually becomes an instance. */
    for (i = 0; i < THREADS; ++i) {
        if (w[i].valid == 0) {
            continue;
        }
        for (j = 0; j < w[i].created; ++j) {
            lv_protocol_instance_record rec;
            lv_lifecycle_info li;
            if (m3l_activate(&e.lc, w[i].tasks[j], &li) != LV_OK ||
                li.roles != (uint32_t)(LVMPS_ROLE_TASK |
                                       LVMPS_ROLE_PROTOCOL_INSTANCE) ||
                tr_create_instance(&e, w[i].tasks[j], &rec) != LV_OK) {
                inst_ok = 0;
            }
        }
    }
    adv_check(&r, "concurrent.every_pi_task_becomes_protocol_instance",
              inst_ok, "all instances constructed=%d", inst_ok);
    tr_stop(&e);
    g_failed += adv_finish(&r, "adv_m10_task_roles_no_smuggle");
}

int main(void)
{
    adv_not_inherited();
    adv_legacy_tail_not_role();
    adv_invalid_mask_no_partial_apply();
    adv_all_roles_gate_fail_closed();
    adv_concurrent_mix();
    return g_failed == 0 ? 0 : 1;
}

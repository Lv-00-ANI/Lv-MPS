/* lv-MPS v1.11 unit test: invocation gate admission (gate.h, admit side).
 *
 * Covers: create/add_hook validation, version binding and revalidation at the
 * commit point, deadline/boot-generation, target handle resolve/type/mode
 * (no mode laundering), effect/disposal and required-hook presence, hook
 * verdict/status fail-closed matrix, hooks outside the gate lock (reentrant
 * gate calls and version/cell/handle changes made by a hook are caught at
 * commit), actor/ancestor state mapping, quota/in-flight/ticket capacity,
 * rejection fault facts and fault-log-full FAULT_UNRECORDED, strict-hot slow
 * hook rejection, and invoke callback-zero on rejection.
 */
#include "gate_test_common.h"

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>

#include <stdio.h>
#include <string.h>

static uint32_t fcount(test_env *e) {
    uint32_t c = 0u;
    (void)lvmps_fault_count(e->faults, &c);
    return c;
}

static lv_gate_stats gstats(test_env *e) {
    lv_gate_stats s;
    memset(&s, 0, sizeof(s));
    (void)lvmps_gate_stats(e->gate, &s);
    return s;
}

static lv_cell_info cinfo(test_env *e, const lv_cell_id *id) {
    lv_cell_info i;
    memset(&i, 0, sizeof(i));
    (void)lvmps_cell_core_get(e->cells, id, &i);
    return i;
}

static lv_fault_record flast(test_env *e) {
    lv_fault_record r;
    uint32_t c = fcount(e);
    memset(&r, 0, sizeof(r));
    if (c > 0u) {
        (void)lvmps_fault_get(e->faults, c - 1u, &r);
    }
    return r;
}

static void check_no_side_effect(test_env *e, const char *what) {
    lv_gate_stats s = gstats(e);
    lv_cell_info ci = cinfo(e, &e->child);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
            "%s: gate in_flight/reserved clean (%llu/%llu)", what,
            (unsigned long long)s.in_flight,
            (unsigned long long)s.reserved_units);
    T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
            "%s: cell in_flight/reserved clean (%u/%llu)", what,
            (unsigned)ci.in_flight, (unsigned long long)ci.reserved_units);
}

/* ------------------------------------------------- custom hook actions */

typedef struct custom_ctx {
    int calls;
    int mode; /* 0 allow, 1 sleep, 2 reentrant admit+finish, 3 set_versions,
                 4 transition cell, 5 retire handle, 6 problem */
    test_env *env;
    uint32_t sleep_ms;
    lv_cell_id cell;
    lv_gate_versions new_versions;
    lv_handle handle;
    uint32_t to_state;
    lv_err action_rc;
    int did_action;
    lv_err inner_rc;
    int inner_done;
    lv_reason problem_reason;
} custom_ctx;

static void custom_init(custom_ctx *c, test_env *e, int mode) {
    memset(c, 0, sizeof(*c));
    c->env = e;
    c->mode = mode;
    c->action_rc = LV_E_INTERNAL;
    c->inner_rc = LV_E_INTERNAL;
}

static lv_err custom_eval(void *ctx, const lv_gate_request *req,
                          lv_hook_decision *out) {
    custom_ctx *c = (custom_ctx *)ctx;
    (void)req;
    c->calls += 1;
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    switch (c->mode) {
    case 1:
        test_sleep_ms(c->sleep_ms);
        break;
    case 2:
        if (c->did_action == 0) {
            lv_gate_request inner;
            lv_ticket t;
            lv_finish_report rep;
            lv_err err;
            c->did_action = 1;
            err = test_env_req(c->env, &c->env->child, &inner);
            if (err != LV_OK) {
                c->inner_rc = err;
                break;
            }
            err = lvmps_gate_admit(c->env->gate, &inner, &t, NULL);
            if (err != LV_OK) {
                c->inner_rc = err;
                break;
            }
            memset(&rep, 0, sizeof(rep));
            rep.outcome = LV_FINISH_PERFORMED;
            rep.target_status = LV_OK;
            c->inner_rc = lvmps_gate_finish(c->env->gate, &t, &rep, NULL);
            c->inner_done = 1;
        }
        break;
    case 3:
        c->action_rc = lvmps_gate_set_versions(c->env->gate, &c->cell,
                                               &c->new_versions, NULL);
        c->did_action = 1;
        break;
    case 4:
        c->action_rc = lvmps_cell_core_transition(c->env->cells, &c->cell,
                                                  c->to_state);
        c->did_action = 1;
        break;
    case 5:
        c->action_rc = lvmps_handle_retire(c->env->handles, &c->handle);
        c->did_action = 1;
        break;
    case 6:
        out->verdict = LV_TRI_PROBLEM;
        out->reason = c->problem_reason;
        break;
    default:
        break;
    }
    return LV_OK;
}

static int g_target_calls = 0;

static lv_err count_target(void *ctx, const lv_ticket *t,
                           const lv_gate_request *req, lv_finish_report *rep) {
    (void)ctx;
    (void)t;
    (void)req;
    g_target_calls += 1;
    rep->outcome = LV_FINISH_PERFORMED;
    rep->target_status = LV_OK;
    return LV_OK;
}

/* --------------------------------------------------------------- tests */

static void test_create_validation(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate *g = NULL;
    lv_gate_config cfg;

    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    T_CHECK(e.gate != NULL, "env gate");
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = e.arena;
    cfg.handles = e.handles;
    cfg.cells = e.cells;
    cfg.faults = e.faults;
    cfg.issuance_domain = 5u;
    cfg.max_hooks = 2u;
    cfg.max_tickets = 2u;
    cfg.required_hook_kinds = 0u;
    cfg.flags = 0u;
    T_ERR(lvmps_gate_create(NULL, &g), LV_E_INTERNAL, "null cfg");
    T_ERR(lvmps_gate_create(&cfg, NULL), LV_E_INTERNAL, "null out");
    {
        lv_gate_config b = cfg;
        b.arena = NULL;
        T_ERR(lvmps_gate_create(&b, &g), LV_E_INTERNAL, "null arena");
        b = cfg;
        b.handles = NULL;
        T_ERR(lvmps_gate_create(&b, &g), LV_E_INTERNAL, "null handles");
        b = cfg;
        b.cells = NULL;
        T_ERR(lvmps_gate_create(&b, &g), LV_E_INTERNAL, "null cells");
        b = cfg;
        b.faults = NULL;
        T_ERR(lvmps_gate_create(&b, &g), LV_E_INTERNAL, "null faults");
        b = cfg;
        b.issuance_domain = 0u;
        T_ERR(lvmps_gate_create(&b, &g), LV_E_INTERNAL, "issuance 0");
        b = cfg;
        b.max_tickets = 0u;
        T_ERR(lvmps_gate_create(&b, &g), LV_E_INTERNAL, "max_tickets 0");
        b = cfg;
        b.required_hook_kinds = 8u;
        T_ERR(lvmps_gate_create(&b, &g), LV_E_INTERNAL, "bad required mask");
        b = cfg;
        b.flags = 2u;
        T_ERR(lvmps_gate_create(&b, &g), LV_E_INTERNAL, "bad flags");
    }
    T_ERR(lvmps_gate_create(&cfg, &g), LV_OK, "valid create");
    T_CHECK(g != NULL, "gate non-null");
    T_ERR(lvmps_gate_stats(NULL, NULL), LV_E_INTERNAL, "stats nulls");
    T_ERR(lvmps_gate_admit(NULL, NULL, NULL, NULL), LV_E_INTERNAL,
          "admit null gate");
}

static void test_add_hook_validation(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    hook_probe probes[3];
    lv_gate_hook h;
    lv_diag diag;
    lv_err err;

    o.max_hooks = 3u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    probes[0] = hook_probe_allow();
    T_ERR(lvmps_gate_add_hook(NULL, NULL, NULL), LV_E_INTERNAL, "null gate");
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.bad", 1u,
                       test_probe_eval, &probes[0]);
    T_ERR(lvmps_gate_add_hook(e.gate, NULL, NULL), LV_E_INTERNAL, "null hook");
    {
        lv_gate_hook b = h;
        b.api_version = 2u;
        T_ERR(lvmps_gate_add_hook(e.gate, &b, &diag), LV_E_TYPE_MISMATCH,
              "bad api version");
        T_CHECK(diag.status == LV_E_TYPE_MISMATCH, "diag bad api");
        b = h;
        b.kind = 0u;
        T_ERR(lvmps_gate_add_hook(e.gate, &b, NULL), LV_E_INTERNAL, "kind 0");
        b = h;
        b.kind = 9u;
        T_ERR(lvmps_gate_add_hook(e.gate, &b, NULL), LV_E_INTERNAL, "kind 9");
        b = h;
        b.path_class = 0u;
        T_ERR(lvmps_gate_add_hook(e.gate, &b, NULL), LV_E_INTERNAL,
              "path 0");
        b = h;
        b.path_class = 9u;
        T_ERR(lvmps_gate_add_hook(e.gate, &b, NULL), LV_E_INTERNAL,
              "path 9");
        b = h;
        b.flags = 1u;
        T_ERR(lvmps_gate_add_hook(e.gate, &b, NULL), LV_E_INTERNAL,
              "flags 1");
        b = h;
        b.id = NULL;
        T_ERR(lvmps_gate_add_hook(e.gate, &b, NULL), LV_E_INTERNAL,
              "id null");
        b = h;
        b.id = "";
        T_ERR(lvmps_gate_add_hook(e.gate, &b, NULL), LV_E_INTERNAL,
              "id empty");
        b = h;
        b.id_hash ^= 1u;
        T_ERR(lvmps_gate_add_hook(e.gate, &b, &diag), LV_E_TYPE_MISMATCH,
              "bad id hash");
        T_CHECK(diag.status == LV_E_TYPE_MISMATCH, "diag bad id hash");
        b = h;
        b.evaluate = NULL;
        T_ERR(lvmps_gate_add_hook(e.gate, &b, NULL), LV_E_INTERNAL,
              "null evaluate");
    }
    T_ERR(lvmps_gate_add_hook(e.gate, &h, &diag), LV_OK, "add hook 1");
    T_CHECK(diag.status == LV_OK, "diag ok");
    T_ERR(lvmps_gate_add_hook(e.gate, &h, &diag), LV_E_TYPE_MISMATCH,
          "duplicate id hash");
    h = test_make_hook(LV_GATE_HOOK_AUTH, LV_HOOK_PATH_FAST, "h.auth", 1u,
                       test_probe_eval, &probes[0]);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add hook 2");
    h = test_make_hook(LV_GATE_HOOK_DISPOSAL, LV_HOOK_PATH_SLOW, "h.disp", 1u,
                       test_probe_eval, &probes[0]);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add hook 3");
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.extra", 1u,
                       test_probe_eval, &probes[0]);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, &diag), LV_E_ARENA_FULL,
          "max_hooks exhausted");
    T_CHECK(diag.reason == LV_REASON_CAPACITY, "diag capacity");

    /* Hooks may not be added once admission has been attempted (even when
       the first attempt is rejected). */
    {
        test_env e2;
        test_env_opts o2 = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        custom_ctx cc;
        lv_gate_hook hh;
        o2.max_hooks = 4u;
        o2.fault_cap = 8u;
        T_ERR(test_env_init(&e2, &o2), LV_OK, "env2 init");
        custom_init(&cc, &e2, 6);
        cc.problem_reason = LV_REASON_AUTH_DENIED;
        hh = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.deny",
                            1u, custom_eval, &cc);
        T_ERR(lvmps_gate_add_hook(e2.gate, &hh, NULL), LV_OK, "add deny");
        T_ERR(test_env_req(&e2, &e2.child, &req), LV_OK, "req");
        err = lvmps_gate_admit(e2.gate, &req, &t, &d);
        T_ERR(err, LV_E_OUT_OF_SCOPE, "first attempt rejected");
        hh = test_make_hook(LV_GATE_HOOK_AUTH, LV_HOOK_PATH_FAST, "h.late",
                            1u, test_probe_eval, &probes[0]);
        T_ERR(lvmps_gate_add_hook(e2.gate, &hh, &d), LV_E_NOT_READY,
              "add after attempt");
        T_CHECK(d.reason == LV_REASON_NOT_READY, "diag late hook");
    }
}

static void expect_ver_reject(test_env *e, const lv_gate_request *req,
                              lv_err want_rc, lv_reason want_reason,
                              const char *what) {
    lv_ticket t;
    lv_diag d;
    lv_err err;
    memset(&t, 0, sizeof(t));
    err = lvmps_gate_admit(e->gate, req, &t, &d);
    T_ERR(err, want_rc, "%s", what);
    T_CHECK(d.status == want_rc, "%s: diag status", what);
    T_CHECK(d.reason == want_reason, "%s: diag reason got %s want %s", what,
            lvmps_reason_name(d.reason), lvmps_reason_name(want_reason));
    T_CHECK(t.ticket_id == 0u, "%s: no ticket issued", what);
    check_no_side_effect(e, what);
}

static void test_versions(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request base;
    lv_gate_versions got;
    lv_gate_versions v2;
    lv_gate_versions bad;
    lv_diag diag;
    lv_cell_id c;
    lv_cell_spec spec;
    lv_ticket t;
    uint32_t faults_before;

    o.fault_cap = 64u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    base = (lv_gate_request){0};
    T_ERR(lvmps_gate_get_versions(e.gate, &e.child, &got, &diag), LV_OK,
          "get installed");
    T_CHECK(memcmp(&got, &e.versions, sizeof(got)) == 0, "versions roundtrip");
    memset(&got, 0, sizeof(got));
    T_ERR(lvmps_gate_get_versions(e.gate, NULL, &got, NULL), LV_E_INTERNAL,
          "get null cell");
    T_ERR(lvmps_gate_get_versions(e.gate, &e.child, NULL, NULL), LV_E_INTERNAL,
          "get null out");
    T_ERR(lvmps_gate_get_versions(e.gate, &(lv_cell_id){21u, 999u, 1u}, &got,
                                  &diag),
          LV_E_NOT_READY, "get unset");
    T_CHECK(diag.reason == LV_REASON_NOT_READY, "get unset reason");

    /* set_versions validation. */
    v2 = e.versions;
    v2.view_epoch = 2u;
    T_ERR(lvmps_gate_set_versions(NULL, &e.child, &v2, NULL), LV_E_INTERNAL,
          "set null gate");
    T_ERR(lvmps_gate_set_versions(e.gate, NULL, &v2, NULL), LV_E_INTERNAL,
          "set null cell");
    T_ERR(lvmps_gate_set_versions(e.gate, &e.child, NULL, NULL), LV_E_INTERNAL,
          "set null versions");
    bad = v2;
    bad.view_epoch = 0u;
    T_ERR(lvmps_gate_set_versions(e.gate, &e.child, &bad, &diag),
          LV_E_INTERNAL, "set view_epoch 0");
    bad = v2;
    bad.service_gen = 0u;
    T_ERR(lvmps_gate_set_versions(e.gate, &e.child, &bad, NULL), LV_E_INTERNAL,
          "set service_gen 0");
    bad = v2;
    bad.binding_gen = 0u;
    T_ERR(lvmps_gate_set_versions(e.gate, &e.child, &bad, NULL), LV_E_INTERNAL,
          "set binding_gen 0");
    bad = v2;
    bad.task_gen = 0u;
    T_ERR(lvmps_gate_set_versions(e.gate, &e.child, &bad, NULL), LV_E_INTERNAL,
          "set task_gen 0");
    T_ERR(lvmps_gate_set_versions(e.gate, &(lv_cell_id){21u, 999u, 1u}, &v2,
                                   &diag),
          LV_E_STALE_HANDLE, "set unknown cell");
    T_CHECK(diag.reason == LV_REASON_HANDLE_STALE, "set unknown reason");
    T_ERR(lvmps_gate_set_versions(e.gate, &(lv_cell_id){0u, 0u, 0u}, &v2,
                                   NULL),
          LV_E_INTERNAL, "set invalid cell id");
    T_ERR(lvmps_gate_set_versions(e.gate, &e.child, &v2, &diag), LV_OK,
          "set replace");
    T_ERR(lvmps_gate_get_versions(e.gate, &e.child, &got, NULL), LV_OK,
          "get replaced");
    T_CHECK(got.view_epoch == 2u, "view_epoch replaced");
    T_ERR(lvmps_gate_set_versions(e.gate, &e.child, &e.versions, NULL), LV_OK,
          "restore versions");

    /* Incomplete request binding. */
    T_ERR(test_env_req(&e, &e.child, &base), LV_OK, "req");
    {
        lv_gate_request req = base;
        req.versions.view_epoch = 0u;
        expect_ver_reject(&e, &req, LV_E_NOT_READY, LV_REASON_VERSION_MISMATCH,
                          "incomplete view_epoch");
        req = base;
        req.versions.service_gen = 0u;
        expect_ver_reject(&e, &req, LV_E_NOT_READY, LV_REASON_VERSION_MISMATCH,
                          "incomplete service_gen");
        req = base;
        req.versions.binding_gen = 0u;
        expect_ver_reject(&e, &req, LV_E_NOT_READY, LV_REASON_VERSION_MISMATCH,
                          "incomplete binding_gen");
        req = base;
        req.versions.task_gen = 0u;
        expect_ver_reject(&e, &req, LV_E_NOT_READY, LV_REASON_VERSION_MISMATCH,
                          "incomplete task_gen");
    }

    /* Exact-match failures: generations are handle-stale, versions are
       constraint-changed. */
    {
        lv_gate_request req;
        req = base;
        req.versions.service_gen += 1u;
        expect_ver_reject(&e, &req, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                          "service_gen mismatch");
        req = base;
        req.versions.binding_gen += 1u;
        expect_ver_reject(&e, &req, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                          "binding_gen mismatch");
        req = base;
        req.versions.task_gen += 1u;
        expect_ver_reject(&e, &req, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                          "task_gen mismatch");
        req = base;
        req.versions.view_epoch += 1u;
        expect_ver_reject(&e, &req, LV_E_CONSTRAINT_CHANGED,
                          LV_REASON_VERSION_MISMATCH, "view_epoch mismatch");
        req = base;
        req.versions.type_version += 1u;
        expect_ver_reject(&e, &req, LV_E_CONSTRAINT_CHANGED,
                          LV_REASON_VERSION_MISMATCH, "type_version mismatch");
        req = base;
        req.versions.auth_version += 1u;
        expect_ver_reject(&e, &req, LV_E_CONSTRAINT_CHANGED,
                          LV_REASON_VERSION_MISMATCH, "auth_version mismatch");
        req = base;
        req.versions.constraint_version += 1u;
        expect_ver_reject(&e, &req, LV_E_CONSTRAINT_CHANGED,
                          LV_REASON_VERSION_MISMATCH,
                          "constraint_version mismatch");
        req = base;
        req.versions.disposal_version += 1u;
        expect_ver_reject(&e, &req, LV_E_CONSTRAINT_CHANGED,
                          LV_REASON_VERSION_MISMATCH,
                          "disposal_version mismatch");
    }

    /* Versions not installed for the actor cell -> E_NOT_READY. */
    memset(&spec, 0, sizeof(spec));
    spec.parent = e.root;
    spec.mode = LV_MODE_RESTRICTED;
    spec.max_inflight = 2u;
    spec.quota_units = 8u;
    T_ERR(lvmps_cell_core_add(e.cells, &spec, &c), LV_OK, "add c");
    T_ERR(test_cell_to_running(e.cells, &c), LV_OK, "c running");
    {
        lv_gate_request req;
        lv_err err;
        T_ERR(test_env_req(&e, &c, &req), LV_OK, "req c");
        err = lvmps_gate_admit(e.gate, &req, &t, &diag);
        T_ERR(err, LV_E_NOT_READY, "actor without versions");
        T_CHECK(diag.reason == LV_REASON_NOT_READY, "not installed reason");
        T_CHECK(t.ticket_id == 0u, "no ticket");
    }

    /* Replace installed versions: old tuple rejected at commit, new accepted. */
    T_ERR(lvmps_gate_set_versions(e.gate, &e.child, &v2, NULL), LV_OK,
          "install v2");
    faults_before = fcount(&e);
    {
        lv_gate_request req = base;
        lv_ticket t2;
        lv_err err;
        err = lvmps_gate_admit(e.gate, &req, &t2, &diag);
        T_ERR(err, LV_E_CONSTRAINT_CHANGED, "old tuple after replace");
        T_CHECK(diag.reason == LV_REASON_VERSION_MISMATCH, "replace reason");
        T_CHECK(fcount(&e) == faults_before + 1u, "replace rejection fault");
        req.versions = v2;
        err = lvmps_gate_admit(e.gate, &req, &t2, &diag);
        T_ERR(err, LV_OK, "new tuple accepted");
        if (err == LV_OK) {
            lv_finish_report rep;
            memset(&rep, 0, sizeof(rep));
            rep.outcome = LV_FINISH_PERFORMED;
            T_ERR(lvmps_gate_finish(e.gate, &t2, &rep, NULL), LV_OK,
                  "finish new tuple ticket");
        }
    }
}

static void test_deadline(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request base;
    lv_gate_request req;
    lv_mono_time now;
    lv_ticket t;
    lv_diag d;
    lv_err err;

    o.fault_cap = 32u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    T_ERR(test_env_req(&e, &e.child, &base), LV_OK, "req");
    T_ERR(lvmps_clock_mono(&now), LV_OK, "clock");

    req = base;
    req.deadline = now;
    expect_ver_reject(&e, &req, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                      "deadline == now (now >= deadline)");
    req = base;
    req.deadline.ns = now.ns > 1000u ? now.ns - 1000u : 0u;
    req.deadline.boot_generation = now.boot_generation;
    expect_ver_reject(&e, &req, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                      "deadline in the past");
    req = base;
    req.deadline.boot_generation = now.boot_generation + 1u;
    expect_ver_reject(&e, &req, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                      "deadline boot generation mismatch");
    req = base;
    memset(&req.deadline, 0, sizeof(req.deadline));
    expect_ver_reject(&e, &req, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                      "zero deadline");
    req = base;
    req.deadline.ns = now.ns + 50000000ULL; /* +50ms */
    req.deadline.boot_generation = now.boot_generation;
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_OK, "future deadline accepted");
    if (err == LV_OK) {
        lv_finish_report rep;
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK, "finish");
    }

    /* A deadline that expires while hooks run is rejected at commit. */
    {
        test_env e2;
        test_env_opts o2 = test_env_default_opts();
        custom_ctx cc;
        lv_gate_hook h;
        lv_gate_request r2;
        lv_mono_time n2;
        lv_ticket t2;
        lv_diag d2;
        o2.fault_cap = 8u;
        T_ERR(test_env_init(&e2, &o2), LV_OK, "env2");
        custom_init(&cc, &e2, 1);
        cc.sleep_ms = 30u;
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.sleep",
                           1u, custom_eval, &cc);
        T_ERR(lvmps_gate_add_hook(e2.gate, &h, NULL), LV_OK, "add sleep hook");
        T_ERR(test_env_req(&e2, &e2.child, &r2), LV_OK, "req2");
        T_ERR(lvmps_clock_mono(&n2), LV_OK, "clock2");
        r2.deadline.ns = n2.ns + 5000000ULL; /* +5ms, hook sleeps 30ms */
        r2.deadline.boot_generation = n2.boot_generation;
        err = lvmps_gate_admit(e2.gate, &r2, &t2, &d2);
        T_ERR(err, LV_E_LEASE_EXPIRED, "expired during hooks");
        T_CHECK(d2.reason == LV_REASON_LEASE_EXPIRED, "during-hook reason");
        T_CHECK(cc.calls == 1, "hook ran once before commit reject");
        T_CHECK(t2.ticket_id == 0u, "no ticket after commit expiry");
        check_no_side_effect(&e2, "during-hook expiry");
    }
}

static void test_structural_and_target(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    hook_probe probe = hook_probe_allow();
    lv_gate_hook h;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_err err;
    uint32_t f0;
    lv_handle mut;
    lv_handle hret;
    (void)t;
    (void)d;

    o.fault_cap = 64u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.check", 1u,
                       test_probe_eval, &probe);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add check hook");

    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    T_ERR(lvmps_gate_op_id(e.gate, &req.op), LV_OK, "fresh op");

    /* Argument-level structural validation. */
    T_ERR(lvmps_gate_admit(e.gate, NULL, &t, &d), LV_E_INTERNAL, "null req");
    T_ERR(lvmps_gate_admit(e.gate, &req, NULL, &d), LV_E_INTERNAL,
          "null ticket");
    T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK, "null diag ok");
    if (t.ticket_id != 0u) {
        lv_finish_report rep;
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK, "cleanup");
    }
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req again");

    f0 = fcount(&e);
    {
        lv_gate_request b;
        b = req;
        memset(&b.op, 0, sizeof(b.op));
        expect_ver_reject(&e, &b, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "zero op");
        T_CHECK(fcount(&e) == f0 + 1u, "zero op: fault fact recorded");
        b = req;
        b.op.sequence = 0u;
        expect_ver_reject(&e, &b, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "partial op");
        b = req;
        memset(&b.actor, 0, sizeof(b.actor));
        err = lvmps_gate_admit(e.gate, &b, &t, &d);
        T_ERR(err, LV_E_INTERNAL, "zero actor");
        T_CHECK(fcount(&e) == f0 + 2u, "zero actor: no fault fact");
        b = req;
        b.actor.generation = 0u;
        T_ERR(lvmps_gate_admit(e.gate, &b, &t, &d), LV_E_INTERNAL,
              "partial actor");
        T_CHECK(fcount(&e) == f0 + 2u, "partial actor: no fault fact");
        b = req;
        b.mode = 9u;
        expect_ver_reject(&e, &b, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "bad mode");
        T_CHECK(fcount(&e) == f0 + 3u, "bad mode: fault fact recorded");
        b = req;
        b.effect_kind = 9u;
        expect_ver_reject(&e, &b, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "bad effect_kind");
        b = req;
        b.flags = 1u;
        expect_ver_reject(&e, &b, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "flags nonzero");
        b = req;
        b.reserved = 1u;
        expect_ver_reject(&e, &b, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "reserved nonzero");
    }
    {
        lv_fault_record fr = flast(&e);
        T_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED,
                "structural fault phase BLOCKED");
        T_CHECK(fr.default_disposition ==
                    (uint32_t)LV_FAULT_DISPOSITION_BLOCK,
                "structural fault default disposition BLOCK");
        T_CHECK(fr.actual_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK,
                "structural fault actual disposition BLOCK");
        T_CHECK(fr.reason == (uint32_t)LV_REASON_INTERNAL,
                "structural fault reason INTERNAL");
        T_CHECK(fr.subject.instance == e.child.instance,
                "structural fault subject child");
        T_CHECK(fr.mode == (uint32_t)LV_MODE_RESTRICTED,
                "structural fault mode restricted");
    }

    /* Target handle validation. */
    {
        static const uint8_t dummy[2] = {1u, 2u};
        lv_handle_spec hs;
        lv_gate_request b;
        b = req;
        memset(&b.target, 0, sizeof(b.target));
        expect_ver_reject(&e, &b, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "zero target");
        b = req;
        mut = e.target;
        mut.type ^= 1u;
        b.target = mut;
        expect_ver_reject(&e, &b, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "mutated target type");
        b = req;
        mut = e.target;
        mut.resource_id ^= 0x100u;
        b.target = mut;
        expect_ver_reject(&e, &b, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "mutated target resource");
        b = req;
        b.target_type = 0x23u;
        expect_ver_reject(&e, &b, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH, "target type mismatch");
        b = req;
        b.target_type = e.target.type;
        err = lvmps_gate_admit(e.gate, &b, &t, &d);
        T_ERR(err, LV_OK, "explicit matching target_type");
        if (err == LV_OK) {
            lv_finish_report rep;
            memset(&rep, 0, sizeof(rep));
            rep.outcome = LV_FINISH_PERFORMED;
            T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK, "finish");
        }
        (void)dummy;

        /* Retired target. */
        memset(&hs, 0, sizeof(hs));
        hs.owner = e.child;
        hs.type = 0x22u;
        hs.mode = LV_MODE_RESTRICTED;
        T_ERR(lvmps_handle_issue(e.handles, &hs, &hret), LV_OK, "issue hret");
        T_ERR(lvmps_handle_retire(e.handles, &hret), LV_OK, "retire hret");
        b = req;
        b.target = hret;
        expect_ver_reject(&e, &b, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "retired target");

        /* Mode: request must equal handle mode; unrestricted handle in a
           restricted domain is rejected (no mode laundering). */
        b = req;
        b.mode = LV_MODE_UNRESTRICTED;
        expect_ver_reject(&e, &b, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          "request mode differs from restricted target");
        {
            lv_handle hun;
            memset(&hs, 0, sizeof(hs));
            hs.owner = e.child;
            hs.type = 0x22u;
            hs.mode = LV_MODE_UNRESTRICTED;
            T_ERR(lvmps_handle_issue(e.handles, &hs, &hun), LV_OK,
                  "issue unrestricted handle");
            b = req;
            b.target = hun;
            b.mode = LV_MODE_UNRESTRICTED;
            expect_ver_reject(&e, &b, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION,
                              "unrestricted handle in restricted domain");
            b = req;
            b.target = hun;
            b.mode = LV_MODE_RESTRICTED;
            expect_ver_reject(&e, &b, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION,
                              "unrestricted handle with restricted request");
        }
    }

    /* Successful admission leaves the expected reservation and ticket. */
    {
        lv_gate_stats s;
        lv_cell_info ci;
        lv_finish_report rep;
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req ok");
        req.reserved_units = 2u;
        err = lvmps_gate_admit(e.gate, &req, &t, &d);
        T_ERR(err, LV_OK, "admit ok");
        if (err == LV_OK) {
            T_CHECK(t.ticket_id != 0u, "ticket id");
            T_CHECK(t.nonce != 0u, "ticket nonce");
            T_CHECK(t.cell.instance == e.child.instance, "ticket cell");
            T_CHECK(t.op.sequence == req.op.sequence, "ticket op");
            T_CHECK(t.reserved_units == 2u, "ticket reserved_units");
            T_CHECK(t.mode == LV_MODE_RESTRICTED, "ticket mode");
            T_CHECK(t.effect_kind == LV_EFFECT_NONE, "ticket effect_kind");
            T_CHECK(t.flags == 0u, "ticket flags 0");
            T_CHECK(t.issued_at.boot_generation == e.boot_gen, "ticket issued_at");
            T_CHECK(t.deadline.ns == req.deadline.ns, "ticket deadline");
            s = gstats(&e);
            T_CHECK(s.in_flight == 1u && s.reserved_units == 2u,
                    "gate counters after admit");
            ci = cinfo(&e, &e.child);
            T_CHECK(ci.in_flight == 1u && ci.reserved_units == 2u,
                    "cell counters after admit");
            memset(&rep, 0, sizeof(rep));
            rep.outcome = LV_FINISH_PERFORMED;
            rep.target_status = LV_OK;
            T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK, "finish");
            s = gstats(&e);
            T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
                    "gate counters after finish");
            ci = cinfo(&e, &e.child);
            T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
                    "cell counters after finish");
        }
    }
}

static void test_effect_and_disposal(void) {
    /* Required hook kinds with no hooks. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
        T_ERR(test_env_init(&e, &o), LV_OK, "env req check");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_E_UNJUDGED,
              "missing CHECK hook");
        T_CHECK(d.reason == LV_REASON_CHECKER_UNAVAILABLE,
                "missing CHECK reason");
        T_CHECK(t.ticket_id == 0u, "no ticket missing CHECK");
        check_no_side_effect(&e, "missing CHECK");
    }
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        o.required_hook_kinds = LV_GATE_REQUIRE_AUTH;
        T_ERR(test_env_init(&e, &o), LV_OK, "env req auth");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_E_UNJUDGED,
              "missing AUTH hook");
        T_CHECK(d.reason == LV_REASON_AUTH_MISSING, "missing AUTH reason");
    }
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        o.required_hook_kinds = LV_GATE_REQUIRE_DISPOSAL;
        T_ERR(test_env_init(&e, &o), LV_OK, "env req disposal");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_E_UNJUDGED,
              "missing DISPOSAL hook");
        T_CHECK(d.reason == LV_REASON_DISPOSAL_UNAVAILABLE,
                "missing DISPOSAL reason");
    }
    /* All three required and present: allow. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        hook_probe probes[3];
        lv_gate_request req;
        lv_ticket t;
        lv_finish_report rep;
        lv_gate_stats s;
        o.required_hook_kinds =
            LV_GATE_REQUIRE_CHECK | LV_GATE_REQUIRE_AUTH |
            LV_GATE_REQUIRE_DISPOSAL;
        T_ERR(test_env_init(&e, &o), LV_OK, "env req all");
        T_ERR(test_env_add_allow_hooks(&e, o.required_hook_kinds, probes),
              LV_OK, "add all hooks");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK,
              "all required hooks allow");
        T_CHECK(probes[0].calls == 1 && probes[1].calls == 1 &&
                    probes[2].calls == 1,
                "all three hooks evaluated once");
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK, "finish");
        s = gstats(&e);
        T_CHECK(s.admitted == 1u && s.rejected == 0u, "stats all-allow");
    }

    /* STATE/EXTERNAL require disposal_ref, nonzero disposal_version and a
       registered DISPOSAL hook. Without a DISPOSAL hook both effect kinds
       are rejected before any hook runs; hooks may not be added after the
       first admission attempt, so a second env registers it up front. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        hook_probe check_probe = hook_probe_allow();
        lv_gate_hook h;
        lv_gate_request req;
        o.fault_cap = 32u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env disposal missing");
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.check",
                           1u, test_probe_eval, &check_probe);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add check");

        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.effect_kind = LV_EFFECT_STATE;
        req.disposal_ref = 0u;
        expect_ver_reject(&e, &req, LV_E_NOT_READY,
                          LV_REASON_DISPOSAL_UNAVAILABLE,
                          "STATE without disposal_ref");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.effect_kind = LV_EFFECT_STATE;
        req.disposal_ref = 9u;
        expect_ver_reject(&e, &req, LV_E_NOT_READY,
                          LV_REASON_DISPOSAL_UNAVAILABLE,
                          "STATE without DISPOSAL hook");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.effect_kind = LV_EFFECT_EXTERNAL;
        req.disposal_ref = 9u;
        expect_ver_reject(&e, &req, LV_E_NOT_READY,
                          LV_REASON_DISPOSAL_UNAVAILABLE,
                          "EXTERNAL without DISPOSAL hook");
        T_CHECK(check_probe.calls == 0,
                "effect/disposal presence checked before hooks");
    }
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        hook_probe check_probe = hook_probe_allow();
        hook_probe disp_probe = hook_probe_allow();
        lv_gate_hook h;
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        o.fault_cap = 32u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env disposal present");
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.check",
                           1u, test_probe_eval, &check_probe);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add check");
        h = test_make_hook(LV_GATE_HOOK_DISPOSAL, LV_HOOK_PATH_FAST,
                           "h.disposal", 1u, test_probe_eval, &disp_probe);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add disposal");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.effect_kind = LV_EFFECT_STATE;
        req.disposal_ref = 42u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_OK, "STATE admitted");
        T_CHECK(t.effect_kind == (uint32_t)LV_EFFECT_STATE, "ticket STATE");
        {
            lv_finish_report rep;
            memset(&rep, 0, sizeof(rep));
            rep.outcome = LV_FINISH_PERFORMED;
            rep.disposition_ref = 42u;
            T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK,
                  "finish STATE");
        }
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.effect_kind = LV_EFFECT_EXTERNAL;
        req.disposal_ref = 43u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_OK,
              "EXTERNAL admitted");
        T_CHECK(t.effect_kind == (uint32_t)LV_EFFECT_EXTERNAL,
                "ticket EXTERNAL");
        {
            lv_finish_report rep;
            memset(&rep, 0, sizeof(rep));
            rep.outcome = LV_FINISH_PERFORMED;
            rep.disposition_ref = 43u;
            T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK,
                  "finish EXTERNAL");
        }
        T_CHECK(disp_probe.calls == 2, "disposal hook called per admission");
    }

    /* disposal_version == 0 with matching installed tuple. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        hook_probe disp_probe = hook_probe_allow();
        lv_gate_hook h;
        lv_gate_versions v;
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env dv0");
        v = e.versions;
        v.disposal_version = 0u;
        T_ERR(lvmps_gate_set_versions(e.gate, &e.child, &v, NULL), LV_OK,
              "install dv0");
        e.versions = v;
        h = test_make_hook(LV_GATE_HOOK_DISPOSAL, LV_HOOK_PATH_FAST,
                           "h.disposal", 1u, test_probe_eval, &disp_probe);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add disposal");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.effect_kind = LV_EFFECT_STATE;
        req.disposal_ref = 7u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_E_NOT_READY,
              "STATE with zero disposal_version");
        T_CHECK(d.reason == LV_REASON_DISPOSAL_UNAVAILABLE, "dv0 reason");
        T_CHECK(t.ticket_id == 0u, "dv0 no ticket");
        T_CHECK(disp_probe.calls == 0, "dv0 hook not called");
    }
}

static void test_hook_decisions(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    hook_probe probe = hook_probe_allow();
    lv_gate_hook h;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_gate_stats s;
    uint32_t f;
    lv_err err;

    o.fault_cap = 64u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.check", 1u,
                       test_probe_eval, &probe);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add check");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    f = fcount(&e);

    /* PROBLEM (default reason). */
    probe = hook_probe_problem(LV_REASON_NONE);
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "hook PROBLEM");
    T_CHECK(d.reason == LV_REASON_OUT_OF_SCOPE, "hook PROBLEM default reason");
    T_CHECK(t.ticket_id == 0u, "PROBLEM no ticket");
    T_CHECK(probe.calls == 1, "PROBLEM hook calls");
    check_no_side_effect(&e, "hook PROBLEM");
    T_CHECK(fcount(&e) == f + 1u, "PROBLEM fault fact");
    {
        lv_fault_record fr = flast(&e);
        T_CHECK(fr.reason == (uint32_t)LV_REASON_OUT_OF_SCOPE,
                "PROBLEM fault reason");
        T_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED,
                "PROBLEM fault phase");
        T_CHECK(fr.op.sequence == req.op.sequence, "PROBLEM fault op");
    }
    f += 1u;

    /* PROBLEM with explicit reason. */
    probe = hook_probe_problem(LV_REASON_AUTH_DENIED);
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "hook PROBLEM explicit reason");
    T_CHECK(d.reason == LV_REASON_AUTH_DENIED, "PROBLEM explicit reason");
    check_no_side_effect(&e, "hook PROBLEM explicit");
    T_CHECK(fcount(&e) == f + 1u, "explicit problem fault");
    f += 1u;

    /* UNDECIDABLE. */
    probe = hook_probe_undecidable(LV_REASON_NONE);
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_E_UNJUDGED, "hook UNDECIDABLE");
    T_CHECK(d.reason == LV_REASON_UNDECIDABLE, "UNDECIDABLE default reason");
    check_no_side_effect(&e, "hook UNDECIDABLE");
    T_CHECK(fcount(&e) == f + 1u, "UNDECIDABLE fault");
    f += 1u;

    probe = hook_probe_undecidable(LV_REASON_MISSING_COVERAGE);
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_E_UNJUDGED, "hook UNDECIDABLE explicit reason");
    T_CHECK(d.reason == LV_REASON_MISSING_COVERAGE, "explicit undecidable");
    f += 1u;

    /* Invalid verdict value fails closed as UNDECIDABLE. */
    probe = hook_probe_allow();
    probe.verdict = (lv_tri)99;
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_E_UNJUDGED, "invalid verdict");
    T_CHECK(d.reason == LV_REASON_UNDECIDABLE, "invalid verdict reason");
    T_CHECK(probe.calls == 1, "invalid verdict hook called");
    check_no_side_effect(&e, "invalid verdict");
    f += 1u;

    /* Hook returns non-OK status: propagated. */
    probe = hook_probe_allow();
    probe.ret = LV_E_LEASE_EXPIRED;
    probe.dec_status = LV_E_LEASE_EXPIRED;
    probe.reason = LV_REASON_LEASE_EXPIRED;
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_E_LEASE_EXPIRED, "hook return status propagated");
    T_CHECK(d.reason == LV_REASON_LEASE_EXPIRED, "hook return reason");
    f += 1u;

    /* Hook returns OK but decision.status != OK: that status is propagated. */
    probe = hook_probe_allow();
    probe.dec_status = LV_E_TYPE_MISMATCH;
    probe.reason = LV_REASON_TYPE_MISMATCH;
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_E_TYPE_MISMATCH, "hook decision.status propagated");
    T_CHECK(d.reason == LV_REASON_TYPE_MISMATCH, "decision.status reason");
    f += 1u;

    /* Hook returns error with PROBLEM verdict: error wins. */
    probe = hook_probe_problem(LV_REASON_AUTH_DENIED);
    probe.ret = LV_E_OUT_OF_SCOPE;
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "hook error + problem");
    T_CHECK(d.reason == LV_REASON_AUTH_DENIED, "hook error + problem reason");
    f += 1u;

    s = gstats(&e);
    T_CHECK(s.admitted == 0u, "no admissions on rejects");
    T_CHECK(s.rejected == f, "rejected count matches attempts (%llu vs %u)",
            (unsigned long long)s.rejected, (unsigned)f);
    T_CHECK(fcount(&e) == f, "one fault fact per rejection");

    /* Finally allow: admitted once. */
    probe = hook_probe_allow();
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_OK, "hook allow");
    T_CHECK(t.ticket_id != 0u, "allow ticket");
    s = gstats(&e);
    T_CHECK(s.admitted == 1u && s.in_flight == 1u, "allow stats");
}

static void test_multi_hook(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    hook_probe pcheck = hook_probe_allow();
    hook_probe pauth = hook_probe_problem(LV_REASON_AUTH_DENIED);
    lv_gate_hook h;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;

    o.fault_cap = 16u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK | LV_GATE_REQUIRE_AUTH;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.check", 1u,
                       test_probe_eval, &pcheck);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add check");
    h = test_make_hook(LV_GATE_HOOK_AUTH, LV_HOOK_PATH_FAST, "h.auth", 1u,
                       test_probe_eval, &pauth);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add auth");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_E_OUT_OF_SCOPE,
          "second hook denies");
    T_CHECK(d.reason == LV_REASON_AUTH_DENIED, "auth deny reason");
    T_CHECK(pcheck.calls == 1, "check hook evaluated before auth deny");
    T_CHECK(pauth.calls == 1, "auth hook evaluated");
    T_CHECK(t.ticket_id == 0u, "multi-hook no ticket");
    check_no_side_effect(&e, "multi-hook deny");
}

static void test_reentrant_hooks(void) {
    /* Hook performs a full inner admit+finish on the same gate; the same hook
       is re-entered and must terminate. No lock is held during the hook. */
    test_env e;
    test_env_opts o = test_env_default_opts();
    custom_ctx cc;
    lv_gate_hook h;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_gate_stats s;
    lv_err err;

    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    custom_init(&cc, &e, 2);
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.reenter", 1u,
                       custom_eval, &cc);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add reenter hook");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    err = lvmps_gate_admit(e.gate, &req, &t, &d);
    T_ERR(err, LV_OK, "outer admit after reentrant hook");
    T_CHECK(cc.inner_rc == LV_OK, "inner admit+finish ok (%s)",
            lvmps_err_name(cc.inner_rc));
    T_CHECK(cc.inner_done == 1, "inner completed");
    T_CHECK(cc.calls == 2, "hook re-entered once, calls=%d", cc.calls);
    s = gstats(&e);
    T_CHECK(s.admitted == 2u && s.finished == 1u && s.in_flight == 1u,
            "stats after reentrant hook (%llu/%llu/%llu)",
            (unsigned long long)s.admitted, (unsigned long long)s.finished,
            (unsigned long long)s.in_flight);
    if (err == LV_OK && t.ticket_id != 0u) {
        lv_finish_report rep;
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK,
              "finish outer");
    }
    s = gstats(&e);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u, "clean after reentry");
}

static void test_hook_side_effects_rejected_at_commit(void) {
    /* Hook changes versions -> commit revalidation rejects. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        custom_ctx cc;
        lv_gate_hook h;
        lv_gate_request req;
        lv_diag d;
        lv_gate_stats s;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        custom_init(&cc, &e, 3);
        cc.cell = e.child;
        cc.new_versions = e.versions;
        cc.new_versions.view_epoch = 99u;
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.setver",
                           1u, custom_eval, &cc);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add setver hook");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        g_target_calls = 0;
        T_ERR(lvmps_gate_invoke(e.gate, &req, count_target, NULL, NULL, &d),
              LV_E_CONSTRAINT_CHANGED, "version changed in hook");
        T_CHECK(d.reason == LV_REASON_VERSION_MISMATCH, "setver commit reason");
        T_CHECK(cc.action_rc == LV_OK, "hook set_versions succeeded outside lock");
        T_CHECK(cc.calls == 1, "setver hook calls");
        T_CHECK(g_target_calls == 0, "target not invoked after commit reject");
        check_no_side_effect(&e, "hook set_versions");
        s = gstats(&e);
        T_CHECK(s.admitted == 0u && s.rejected == 1u,
                "stats after setver reject");
        T_CHECK(fcount(&e) == 1u, "fault after setver reject");
        {
            lv_fault_record fr = flast(&e);
            T_CHECK(fr.subject.instance == e.child.instance,
                    "setver fault subject");
            T_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED,
                    "setver fault phase");
        }
    }
    /* Hook stops the actor cell -> commit reservation rejected. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        custom_ctx cc;
        lv_gate_hook h;
        lv_gate_request req;
        lv_diag d;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        custom_init(&cc, &e, 4);
        cc.cell = e.child;
        cc.to_state = LV_CELL_DRAINING;
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.drain",
                           1u, custom_eval, &cc);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add drain hook");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        g_target_calls = 0;
        T_ERR(lvmps_gate_invoke(e.gate, &req, count_target, NULL, NULL, &d),
              LV_E_DRAINING, "cell drained in hook");
        T_CHECK(cc.action_rc == LV_OK, "hook transition succeeded");
        T_CHECK(g_target_calls == 0, "target not invoked after drain");
        check_no_side_effect(&e, "hook drain");
        T_CHECK(gstats(&e).admitted == 0u, "no admit after drain in hook");
        T_CHECK(fcount(&e) == 1u, "drain fault fact");
    }
    /* Hook retires the target handle -> commit target resolve rejects. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        custom_ctx cc;
        lv_gate_hook h;
        lv_gate_request req;
        lv_diag d;
        lv_handle hret;
        lv_handle_spec hs;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        memset(&hs, 0, sizeof(hs));
        hs.owner = e.child;
        hs.type = 0x22u;
        hs.mode = LV_MODE_RESTRICTED;
        T_ERR(lvmps_handle_issue(e.handles, &hs, &hret), LV_OK, "issue hret");
        custom_init(&cc, &e, 5);
        cc.handle = hret;
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.retire",
                           1u, custom_eval, &cc);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add retire hook");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.target = hret;
        g_target_calls = 0;
        T_ERR(lvmps_gate_invoke(e.gate, &req, count_target, NULL, NULL, &d),
              LV_E_STALE_HANDLE, "handle retired in hook");
        T_CHECK(d.reason == LV_REASON_HANDLE_STALE, "retire commit reason");
        T_CHECK(cc.action_rc == LV_OK, "hook retire succeeded");
        T_CHECK(g_target_calls == 0, "target not invoked after retire");
        check_no_side_effect(&e, "hook retire");
        T_CHECK(fcount(&e) == 1u, "retire fault fact");
    }
}

static void test_strict_hot(void) {
    /* STRICT_HOT + slow hook rejects before any hook is called. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        hook_probe slow_probe = hook_probe_allow();
        hook_probe fast_probe = hook_probe_allow();
        lv_gate_hook h;
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        lv_gate_stats s;
        o.gate_flags = LV_GATE_FLAG_STRICT_HOT;
        o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env strict");
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.fast",
                           1u, test_probe_eval, &fast_probe);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add fast");
        h = test_make_hook(LV_GATE_HOOK_AUTH, LV_HOOK_PATH_SLOW, "h.slow", 1u,
                           test_probe_eval, &slow_probe);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add slow");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_E_NOT_READY,
              "strict hot slow hook rejected");
        T_CHECK(d.reason == LV_REASON_SLOW_PATH_DISALLOWED, "strict hot reason");
        T_CHECK(fast_probe.calls == 0 && slow_probe.calls == 0,
                "strict hot calls no hooks");
        T_CHECK(t.ticket_id == 0u, "strict hot no ticket");
        check_no_side_effect(&e, "strict hot");
        s = gstats(&e);
        T_CHECK(s.slow_hook_calls == 0u, "strict hot slow_hook_calls 0");
        T_CHECK(s.admitted == 0u && s.rejected == 1u, "strict hot stats");
        T_CHECK(fcount(&e) == 1u, "strict hot fault fact");
    }
    /* STRICT_HOT with fast hooks only works; flags stay 0. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        hook_probe fast_probe = hook_probe_allow();
        lv_gate_hook h;
        lv_gate_request req;
        lv_ticket t;
        lv_finish_report rep;
        lv_gate_stats s;
        o.gate_flags = LV_GATE_FLAG_STRICT_HOT;
        o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
        T_ERR(test_env_init(&e, &o), LV_OK, "env strict fast");
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.fast",
                           1u, test_probe_eval, &fast_probe);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add fast");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK,
              "strict hot fast admit");
        T_CHECK(fast_probe.calls == 1, "fast hook called");
        T_CHECK(t.flags == 0u, "fast-only ticket flags 0");
        s = gstats(&e);
        T_CHECK(s.slow_hook_calls == 0u, "no slow calls");
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK, "finish");
    }
    /* Non-strict accepts slow hook, counts it and marks the ticket. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        hook_probe slow_probe = hook_probe_allow();
        lv_gate_hook h;
        lv_gate_request req;
        lv_ticket t;
        lv_finish_report rep;
        lv_gate_stats s;
        o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
        T_ERR(test_env_init(&e, &o), LV_OK, "env slow allowed");
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_SLOW, "h.slow",
                           1u, test_probe_eval, &slow_probe);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add slow");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK, "slow admit");
        T_CHECK(slow_probe.calls == 1, "slow hook called");
        T_CHECK((t.flags & LV_TICKET_FLAG_SLOW_HOOK_USED) != 0u,
                "ticket slow flag set");
        s = gstats(&e);
        T_CHECK(s.slow_hook_calls == 1u, "slow_hook_calls 1");
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK, "finish");
    }
}

static void test_actor_and_ancestor_states(void) {
    /* Actor state ladder. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_cell_spec spec;
        lv_cell_id c;
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        lv_err err;
        o.fault_cap = 32u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        memset(&spec, 0, sizeof(spec));
        spec.parent = e.root;
        spec.mode = LV_MODE_RESTRICTED;
        spec.max_inflight = 2u;
        spec.quota_units = 8u;
        T_ERR(lvmps_cell_core_add(e.cells, &spec, &c), LV_OK, "add c");

        T_ERR(test_env_req(&e, &c, &req), LV_OK, "req c");
        req.versions = e.versions;
        err = lvmps_gate_admit(e.gate, &req, &t, &d);
        T_ERR(err, LV_E_NOT_READY, "actor CREATED");
        T_CHECK(d.reason == LV_REASON_NOT_READY, "CREATED reason");
        T_ERR(lvmps_cell_core_transition(e.cells, &c, LV_CELL_LOADING), LV_OK,
              "loading");
        err = lvmps_gate_admit(e.gate, &req, &t, &d);
        T_ERR(err, LV_E_NOT_READY, "actor LOADING");
        T_ERR(lvmps_cell_core_transition(e.cells, &c, LV_CELL_READY), LV_OK,
              "ready");
        T_ERR(lvmps_gate_set_versions(e.gate, &c, &e.versions, NULL), LV_OK,
              "versions c");
        err = lvmps_gate_admit(e.gate, &req, &t, &d);
        T_ERR(err, LV_E_NOT_READY, "actor READY");
        T_CHECK(d.reason == LV_REASON_NOT_READY, "READY reason");
        T_ERR(lvmps_cell_core_transition(e.cells, &c, LV_CELL_RUNNING), LV_OK,
              "running");
        err = lvmps_gate_admit(e.gate, &req, &t, &d);
        T_ERR(err, LV_OK, "actor RUNNING");
        if (err == LV_OK) {
            lv_finish_report rep;
            memset(&rep, 0, sizeof(rep));
            rep.outcome = LV_FINISH_PERFORMED;
            T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK, "finish");
        }
        T_ERR(lvmps_cell_core_transition(e.cells, &c, LV_CELL_DRAINING), LV_OK,
              "draining");
        err = lvmps_gate_admit(e.gate, &req, &t, &d);
        T_ERR(err, LV_E_DRAINING, "actor DRAINING");
        T_CHECK(d.reason == LV_REASON_NOT_READY, "DRAINING reason");
        T_ERR(lvmps_cell_core_transition(e.cells, &c, LV_CELL_DRAINED), LV_OK,
              "drained");
        err = lvmps_gate_admit(e.gate, &req, &t, &d);
        T_ERR(err, LV_E_DRAINING, "actor DRAINED");
        T_ERR(lvmps_cell_core_transition(e.cells, &c, LV_CELL_FAILED), LV_OK,
              "failed");
        err = lvmps_gate_admit(e.gate, &req, &t, &d);
        T_ERR(err, LV_E_DESTROYED, "actor FAILED");
        T_ERR(lvmps_cell_core_transition(e.cells, &c, LV_CELL_DESTROYED), LV_OK,
              "destroyed");
        err = lvmps_gate_admit(e.gate, &req, &t, &d);
        T_ERR(err, LV_E_DESTROYED, "actor DESTROYED");
        check_no_side_effect(&e, "actor ladder");
    }
    /* Ancestor DRAINING rejects a RUNNING descendant. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        T_ERR(lvmps_cell_core_transition(e.cells, &e.root, LV_CELL_DRAINING),
              LV_OK, "root draining");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_E_DRAINING,
              "ancestor DRAINING");
        T_CHECK(d.reason == LV_REASON_NOT_READY, "ancestor draining reason");
        check_no_side_effect(&e, "ancestor draining");
    }
    /* Ancestor FAILED rejects a RUNNING descendant with E_DESTROYED. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        T_ERR(lvmps_cell_core_transition(e.cells, &e.root, LV_CELL_FAILED),
              LV_OK, "root failed");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_E_DESTROYED,
              "ancestor FAILED");
        check_no_side_effect(&e, "ancestor failed");
    }
    /* Unknown actor. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        lv_cell_id ghost = {21u, 9999u, 1u};
        lv_fault_record fr;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.actor = ghost;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_E_STALE_HANDLE,
              "unknown actor");
        T_CHECK(d.reason == LV_REASON_HANDLE_STALE, "unknown actor reason");
        T_CHECK(fcount(&e) == 1u, "unknown actor fault fact");
        fr = flast(&e);
        T_CHECK(fr.subject.instance == 9999u, "fault subject ghost");
        T_CHECK(fr.op.sequence == req.op.sequence, "fault op ghost");
    }
}

static void test_quota_and_inflight(void) {
    /* Quota: 3 units on the child, 1 on the root; counters independent. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t1;
        lv_ticket t2;
        lv_diag d;
        lv_gate_stats s;
        lv_cell_info ci;
        lv_finish_report rep;
        o.child_quota = 3u;
        o.root_quota = 1u;
        o.child_max_inflight = 4u;
        o.root_max_inflight = 4u;
        o.fault_cap = 16u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env quota");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.reserved_units = 2u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t1, &d), LV_OK, "admit 2/3");
        s = gstats(&e);
        ci = cinfo(&e, &e.child);
        T_CHECK(s.reserved_units == 2u && s.in_flight == 1u,
                "reserved 2 in_flight 1");
        T_CHECK(ci.reserved_units == 2u && ci.in_flight == 1u,
                "cell reserved 2 in_flight 1");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req2");
        req.reserved_units = 2u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t2, &d), LV_E_POOL_FULL,
              "quota exhaustion");
        T_CHECK(d.reason == LV_REASON_CAPACITY, "quota exhaustion reason");
        T_CHECK(t2.ticket_id == 0u, "quota reject no ticket");
        s = gstats(&e);
        ci = cinfo(&e, &e.child);
        T_CHECK(s.reserved_units == 2u && s.in_flight == 1u,
                "quota reject leaves reservation unchanged");
        T_CHECK(ci.reserved_units == 2u && ci.in_flight == 1u,
                "cell unchanged after quota reject");
        T_CHECK(s.admitted == 1u && s.rejected == 1u, "quota stats");
        /* Root quota is separate and smaller: 2 > 1. */
        T_ERR(test_env_req(&e, &e.root, &req), LV_OK, "req root");
        req.reserved_units = 2u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t2, &d), LV_E_POOL_FULL,
              "root quota exhaustion");
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        T_ERR(lvmps_gate_finish(e.gate, &t1, &rep, NULL), LV_OK, "finish t1");
        s = gstats(&e);
        ci = cinfo(&e, &e.child);
        T_CHECK(s.reserved_units == 0u && s.in_flight == 0u,
                "quota released");
        T_CHECK(ci.reserved_units == 0u && ci.in_flight == 0u,
                "cell quota released");
        /* Now full 2 units fit again. */
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req after finish");
        req.reserved_units = 2u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t2, &d), LV_OK,
              "admit after release");
        if (t2.ticket_id != 0u) {
            T_ERR(lvmps_gate_finish(e.gate, &t2, &rep, NULL), LV_OK,
                  "finish t2");
        }
    }
    /* max_inflight: 1, zero-unit reservations still count in-flight. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t1;
        lv_ticket t2;
        lv_diag d;
        lv_finish_report rep;
        o.child_max_inflight = 1u;
        o.child_quota = 8u;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env inflight");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.reserved_units = 0u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t1, &d), LV_OK, "first inflight");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req2");
        req.reserved_units = 0u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t2, &d), LV_E_POOL_FULL,
              "max_inflight exhaustion");
        T_CHECK(d.reason == LV_REASON_CAPACITY, "inflight reason");
        T_CHECK(cinfo(&e, &e.child).in_flight == 1u, "cell in_flight 1");
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        T_ERR(lvmps_gate_finish(e.gate, &t1, &rep, NULL), LV_OK, "finish");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t2, &d), LV_OK, "after finish");
    }
    /* Zero quota still allows zero-unit operations while in-flight allows. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t1;
        lv_ticket t2;
        lv_diag d;
        o.child_quota = 0u;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env zero quota");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.reserved_units = 0u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t1, &d), LV_OK,
              "zero-unit op with zero quota");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req2");
        req.reserved_units = 1u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t2, &d), LV_E_POOL_FULL,
              "unit op with zero quota");
    }
    /* Ticket capacity counts outstanding + tombstones. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t1;
        lv_ticket t2;
        lv_ticket t3;
        lv_diag d;
        lv_finish_report rep;
        lv_gate_stats s;
        o.max_tickets = 2u;
        o.fault_cap = 16u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env tickets");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.reserved_units = 0u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t1, &d), LV_OK, "t1");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req2");
        req.reserved_units = 0u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t2, &d), LV_OK, "t2");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req3");
        req.reserved_units = 0u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t3, &d), LV_E_POOL_FULL,
              "tickets full");
        T_CHECK(d.reason == LV_REASON_CAPACITY, "ticket full reason");
        T_CHECK(t3.ticket_id == 0u, "ticket full no ticket");
        s = gstats(&e);
        T_CHECK(s.in_flight == 2u, "in_flight 2 before finish");
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        T_ERR(lvmps_gate_finish(e.gate, &t1, &rep, NULL), LV_OK, "finish t1");
        s = gstats(&e);
        T_CHECK(s.in_flight == 1u, "in_flight 1 after finish t1");
        /* Tombstone keeps the slot occupied. */
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req4");
        req.reserved_units = 0u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t3, &d), LV_E_POOL_FULL,
              "tombstone counts toward max_tickets");
        T_CHECK(d.reason == LV_REASON_CAPACITY, "tombstone full reason");
        s = gstats(&e);
        T_CHECK(s.in_flight == 1u && s.reserved_units == 0u,
                "only t2 outstanding remains");
        T_ERR(lvmps_gate_finish(e.gate, &t2, &rep, NULL), LV_OK, "finish t2");
        T_ERR(lvmps_gate_admit(e.gate, &req, &t3, &d), LV_E_POOL_FULL,
              "tombstones keep capacity consumed");
        s = gstats(&e);
        T_CHECK(s.in_flight == 0u, "no in-flight after both settled");
        T_CHECK(s.admitted == 2u && s.finished == 2u,
                "two admissions/two finishes");
    }
}

static void test_fault_full_and_invoke(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    hook_probe probe = hook_probe_problem(LV_REASON_AUTH_DENIED);
    lv_gate_hook h;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_gate_stats s;
    lv_finish_report rep;
    lv_err err;

    o.fault_cap = 1u;
    o.fault_reserved = 0u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    T_ERR(test_env_init(&e, &o), LV_OK, "env fault full");
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.check", 1u,
                       test_probe_eval, &probe);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add check");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");

    /* First rejection records the single fact. */
    g_target_calls = 0;
    err = lvmps_gate_invoke(e.gate, &req, count_target, NULL, &rep, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "first deny");
    T_CHECK(d.reason == LV_REASON_AUTH_DENIED, "first deny reason");
    T_CHECK((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
            "first deny recorded");
    T_CHECK(g_target_calls == 0, "first deny zero callbacks");
    T_CHECK(rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED,
            "invoke reject: report zeroed");
    T_CHECK(fcount(&e) == 1u, "one fault fact");
    s = gstats(&e);
    T_CHECK(s.fault_emit_failures == 0u, "no emit failure yet");
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u, "deny clean");

    /* Second rejection: log full, still fails closed and flags unrecorded. */
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req2");
    g_target_calls = 0;
    err = lvmps_gate_invoke(e.gate, &req, count_target, NULL, &rep, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "second deny still fails closed");
    T_CHECK(d.reason == LV_REASON_AUTH_DENIED, "second deny reason unchanged");
    T_CHECK((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u,
            "second deny FAULT_UNRECORDED");
    T_CHECK(g_target_calls == 0, "second deny zero callbacks");
    T_CHECK(rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED,
            "second reject report zeroed");
    T_CHECK(fcount(&e) == 1u, "fault count still 1");
    s = gstats(&e);
    T_CHECK(s.fault_emit_failures == 1u, "fault_emit_failures 1");
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
            "fault-full reject reserves nothing");
    T_CHECK(s.rejected == 2u, "rejected 2");

    /* Structural rejection with full log: return code is still E_INTERNAL. */
    {
        lv_gate_request b;
        T_ERR(test_env_req(&e, &e.child, &b), LV_OK, "req3");
        memset(&b.op, 0, sizeof(b.op));
        err = lvmps_gate_admit(e.gate, &b, &t, &d);
        T_ERR(err, LV_E_INTERNAL, "structural reject with full log");
        T_CHECK((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u,
                "structural reject unrecorded flag");
        T_CHECK(t.ticket_id == 0u, "structural no ticket");
        s = gstats(&e);
        T_CHECK(s.fault_emit_failures == 2u, "fault_emit_failures 2");
    }

    /* Allow path does not need a fault slot and still succeeds. */
    probe = hook_probe_allow();
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req allow");
    g_target_calls = 0;
    err = lvmps_gate_invoke(e.gate, &req, count_target, NULL, &rep, &d);
    T_ERR(err, LV_OK, "allow with full fault log");
    T_CHECK(g_target_calls == 1, "allow invokes target once");
    T_CHECK(rep.outcome == (uint32_t)LV_FINISH_PERFORMED,
            "allow report performed");
    T_CHECK((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
            "allow does not claim unrecorded");
    s = gstats(&e);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u, "allow settled");
    T_CHECK(fcount(&e) == 1u, "allow adds no fault fact");
}

int main(void) {
    test_create_validation();
    test_add_hook_validation();
    test_versions();
    test_deadline();
    test_structural_and_target();
    test_effect_and_disposal();
    test_hook_decisions();
    test_multi_hook();
    test_reentrant_hooks();
    test_hook_side_effects_rejected_at_commit();
    test_strict_hot();
    test_actor_and_ancestor_states();
    test_quota_and_inflight();
    test_fault_full_and_invoke();
    return test_summary("gate_admit_test");
}

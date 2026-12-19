/* lv-MPS v1.11 adversarial test: gate commit revalidation and quota races.
 *
 * Counterexample search (exit 0 = none found):
 *   1. A hook mutates the Cell's installed versions after passing its own
 *      check; the commit point must revalidate and reject (no ticket, no
 *      reservation, no target callback), repeated over many rounds.
 *   2. A hook retires the target handle; commit must reject as stale.
 *   3. A hook stops the actor Cell; commit must reject as draining.
 *   4. Two threads pass the hook and race the commit with quota=1; exactly one
 *      may reserve, every round (repeat with a barrier).
 */
#include "../unit/gate_test_common.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static lv_gate_stats gstats(test_env *e) {
    lv_gate_stats s;
    memset(&s, 0, sizeof(s));
    (void)lvmps_gate_stats(e->gate, &s);
    return s;
}

static uint32_t fcount(test_env *e) {
    uint32_t c = 0u;
    (void)lvmps_fault_count(e->faults, &c);
    return c;
}

typedef struct mut_ctx {
    int calls;
    int mode; /* 3 set versions, 4 transition, 5 retire handle */
    test_env *env;
    lv_cell_id cell;
    lv_gate_versions newv;
    lv_handle handle;
    uint32_t to_state;
    lv_err action_rc;
} mut_ctx;

static lv_err mut_eval(void *ctx, const lv_gate_request *req,
                       lv_hook_decision *out) {
    mut_ctx *c = (mut_ctx *)ctx;
    (void)req;
    c->calls += 1;
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    if (c->mode == 3) {
        c->action_rc = lvmps_gate_set_versions(c->env->gate, &c->cell,
                                               &c->newv, NULL);
    } else if (c->mode == 4) {
        c->action_rc = lvmps_cell_core_transition(c->env->cells, &c->cell,
                                                  c->to_state);
    } else if (c->mode == 5) {
        c->action_rc = lvmps_handle_retire(c->env->handles, &c->handle);
    }
    return LV_OK;
}

static int g_target_calls = 0;

static lv_err adv_target(void *ctx, const lv_ticket *t,
                         const lv_gate_request *req, lv_finish_report *rep) {
    int *calls = (int *)ctx;
    (void)t;
    (void)req;
    *calls += 1;
    rep->outcome = LV_FINISH_PERFORMED;
    rep->target_status = LV_OK;
    return LV_OK;
}

typedef struct race_arg {
    test_env *env;
    lv_gate_request req;
    lv_err rc;
    lv_ticket ticket;
} race_arg;

typedef struct race_bar {
    pthread_mutex_t m;
    pthread_cond_t cv;
    int target;
    int arrived;
    int timeouts;
} race_bar;

static void race_bar_init(race_bar *b, int target) {
    memset(b, 0, sizeof(*b));
    pthread_mutex_init(&b->m, NULL);
    pthread_cond_init(&b->cv, NULL);
    b->target = target;
}

static void race_bar_destroy(race_bar *b) {
    pthread_mutex_destroy(&b->m);
    pthread_cond_destroy(&b->cv);
}

static lv_err race_hook_eval(void *ctx, const lv_gate_request *req,
                             lv_hook_decision *out) {
    race_bar *b = (race_bar *)ctx;
    struct timespec ts;
    (void)req;
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    pthread_mutex_lock(&b->m);
    b->arrived += 1;
    if (b->arrived >= b->target) {
        pthread_cond_broadcast(&b->cv);
    } else {
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 2;
        while (b->arrived < b->target) {
            if (pthread_cond_timedwait(&b->cv, &b->m, &ts) == ETIMEDOUT) {
                b->timeouts += 1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&b->m);
    return LV_OK;
}

static void *race_admit(void *p) {
    race_arg *a = (race_arg *)p;
    memset(&a->ticket, 0, sizeof(a->ticket));
    a->rc = lvmps_gate_admit(a->env->gate, &a->req, &a->ticket, NULL);
    return NULL;
}

static void test_version_mutation_rounds(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    mut_ctx mc;
    lv_gate_hook h;
    lv_gate_request req;
    lv_finish_report out;
    lv_diag d;
    lv_gate_stats s;
    int round;

    o.fault_cap = 60u;
    o.max_tickets = 8u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    T_ERR(test_env_init(&e, &o), LV_OK, "version race env");
    memset(&mc, 0, sizeof(mc));
    mc.env = &e;
    mc.mode = 3;
    mc.cell = e.child;
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.mutver", 1u,
                       mut_eval, &mc);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add mutver hook");
    g_target_calls = 0;
    for (round = 0; round < 40; ++round) {
        lv_err err;
        mc.calls = 0;
        mc.action_rc = LV_E_INTERNAL;
        mc.newv = e.versions;
        mc.newv.view_epoch = (uint64_t)round + 1000u;
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        memset(&out, 0, sizeof(out));
        err = lvmps_gate_invoke(e.gate, &req, adv_target, &g_target_calls,
                                &out, &d);
        T_ERR(err, LV_E_CONSTRAINT_CHANGED, "round: version race rejected");
        T_CHECK(d.reason == LV_REASON_VERSION_MISMATCH,
                "round %d: version race reason", round);
        T_CHECK(mc.action_rc == LV_OK, "round %d: hook set versions", round);
        T_CHECK(mc.calls == 1, "round %d: hook called once", round);
        T_CHECK(out.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED,
                "round %d: report not performed", round);
        s = gstats(&e);
        T_CHECK(s.admitted == 0u, "round %d: nothing admitted", round);
        T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
                "round %d: nothing reserved", round);
        T_CHECK(fcount(&e) == (uint32_t)round + 1u,
                "round %d: one fault per rejection", round);
        e.versions = mc.newv;
    }
    T_CHECK(g_target_calls == 0, "target never invoked across version races");
    s = gstats(&e);
    T_CHECK(s.rejected == 40u && s.fault_emit_failures == 0u,
            "40 rejects recorded");
}

static void test_target_retire_rounds(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    mut_ctx mc;
    lv_gate_hook h;
    lv_handle_spec hs;
    int round;

    o.fault_cap = 32u;
    o.max_tickets = 8u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    T_ERR(test_env_init(&e, &o), LV_OK, "retire race env");
    memset(&mc, 0, sizeof(mc));
    mc.env = &e;
    mc.mode = 5;
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.retire", 1u,
                       mut_eval, &mc);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add retire hook");
    g_target_calls = 0;
    for (round = 0; round < 20; ++round) {
        lv_handle fresh;
        lv_gate_request req;
        lv_finish_report out;
        lv_diag d;
        lv_err err;
        memset(&hs, 0, sizeof(hs));
        hs.owner = e.child;
        hs.type = 0x22u;
        hs.mode = LV_MODE_RESTRICTED;
        T_ERR(lvmps_handle_issue(e.handles, &hs, &fresh), LV_OK, "issue");
        mc.calls = 0;
        mc.action_rc = LV_E_INTERNAL;
        mc.handle = fresh;
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.target = fresh;
        memset(&out, 0, sizeof(out));
        err = lvmps_gate_invoke(e.gate, &req, adv_target, &g_target_calls,
                                &out, &d);
        T_ERR(err, LV_E_STALE_HANDLE, "round: retired target rejected");
        T_CHECK(d.reason == LV_REASON_HANDLE_STALE,
                "round %d: retired target reason", round);
        T_CHECK(mc.action_rc == LV_OK, "round %d: retire succeeded", round);
        T_CHECK(mc.calls == 1, "round %d: retire hook called", round);
        T_CHECK(fcount(&e) == (uint32_t)round + 1u,
                "round %d: retire fault recorded", round);
    }
    T_CHECK(g_target_calls == 0, "target never invoked after retire");
}

static void test_cell_stop_in_hook(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    mut_ctx mc;
    lv_gate_hook h;
    lv_gate_request req;
    lv_finish_report out;
    lv_diag d;
    lv_gate_stats s;

    o.fault_cap = 8u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    T_ERR(test_env_init(&e, &o), LV_OK, "drain env");
    memset(&mc, 0, sizeof(mc));
    mc.env = &e;
    mc.mode = 4;
    mc.cell = e.child;
    mc.to_state = LV_CELL_DRAINING;
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.drain", 1u,
                       mut_eval, &mc);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add drain hook");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    g_target_calls = 0;
    memset(&out, 0, sizeof(out));
    T_ERR(lvmps_gate_invoke(e.gate, &req, adv_target, &g_target_calls, &out,
                            &d),
          LV_E_DRAINING, "cell drained in hook rejected");
    T_CHECK(mc.action_rc == LV_OK, "hook drained cell");
    T_CHECK(g_target_calls == 0, "target not invoked for drained cell");
    s = gstats(&e);
    T_CHECK(s.admitted == 0u && s.in_flight == 0u && s.reserved_units == 0u,
            "drain rejects reserve nothing");
    T_CHECK(fcount(&e) == 1u, "drain fault recorded");
}

static void test_quota_race_rounds(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    race_bar bar;
    lv_gate_hook h;
    pthread_t th[2];
    race_arg args[2];
    lv_finish_report rep;
    int round;

    o.child_quota = 1u;
    o.child_max_inflight = 4u;
    o.max_tickets = 40u;
    o.fault_cap = 40u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    T_ERR(test_env_init(&e, &o), LV_OK, "quota race env");
    race_bar_init(&bar, 2);
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.bar", 1u,
                       race_hook_eval, &bar);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add bar hook");
    memset(&rep, 0, sizeof(rep));
    rep.outcome = LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    for (round = 0; round < 16; ++round) {
        int i;
        int wins = 0;
        int full = 0;
        lv_gate_stats s;
        bar.arrived = 0;
        bar.timeouts = 0;
        for (i = 0; i < 2; ++i) {
            memset(&args[i], 0, sizeof(args[i]));
            args[i].env = &e;
            args[i].rc = LV_E_INTERNAL;
            T_ERR(test_env_req(&e, &e.child, &args[i].req), LV_OK, "req");
            args[i].req.reserved_units = 1u;
            T_CHECK(pthread_create(&th[i], NULL, race_admit, &args[i]) == 0,
                    "round %d spawn %d", round, i);
        }
        for (i = 0; i < 2; ++i) {
            (void)pthread_join(th[i], NULL);
            if (args[i].rc == LV_OK) {
                wins += 1;
            } else if (args[i].rc == LV_E_POOL_FULL) {
                full += 1;
            }
        }
        T_CHECK(wins == 1 && full == 1,
                "round %d: exactly one winner (bc %s/%s)", round,
                lvmps_err_name(args[0].rc), lvmps_err_name(args[1].rc));
        T_CHECK(bar.arrived == 2 && bar.timeouts == 0,
                "round %d: both hooks reached barrier", round);
        s = gstats(&e);
        T_CHECK(s.in_flight == 1u && s.reserved_units == 1u,
                "round %d: exactly one unit reserved (%llu/%llu)", round,
                (unsigned long long)s.in_flight,
                (unsigned long long)s.reserved_units);
        for (i = 0; i < 2; ++i) {
            if (args[i].rc == LV_OK) {
                T_ERR(lvmps_gate_finish(e.gate, &args[i].ticket, &rep, NULL),
                      LV_OK, "finish winner");
            }
        }
        s = gstats(&e);
        T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
                "round %d: settled clean", round);
    }
    T_CHECK(fcount(&e) == 16u, "one fault per losing round, got %u",
            (unsigned)fcount(&e));
    race_bar_destroy(&bar);
}

int main(void) {
    test_version_mutation_rounds();
    test_target_retire_rounds();
    test_cell_stop_in_hook();
    test_quota_race_rounds();
    return test_summary("adv_gate_commit_revalidation");
}

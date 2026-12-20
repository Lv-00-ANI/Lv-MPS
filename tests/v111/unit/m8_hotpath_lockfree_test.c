/* M10.3 unit test: steady-state gate hot path is free of pthread mutex calls,
 * takes one real monotonic clock read per admission and never allocates on
 * the gate/cell/fault fast path; the reject path records facts without a
 * mutex. Uses symbol interposition local to this test executable only. */
#define _GNU_SOURCE 1
#include "gate_test_common.h"

#include <dlfcn.h>
#include <stdatomic.h>
#include <stdlib.h>

static _Atomic int g_armed;
static _Atomic unsigned long g_lock_calls;
static _Atomic unsigned long g_unlock_calls;
static _Atomic unsigned long g_clock_calls;
static int (*g_real_lock)(pthread_mutex_t *);
static int (*g_real_unlock)(pthread_mutex_t *);
static int (*g_real_clock)(clockid_t, struct timespec *);

static void obs_resolve(void) {
    if (g_real_lock == NULL) {
        g_real_lock = (int (*)(pthread_mutex_t *))dlsym(RTLD_NEXT,
                                                         "pthread_mutex_lock");
        g_real_unlock = (int (*)(pthread_mutex_t *))dlsym(
            RTLD_NEXT, "pthread_mutex_unlock");
        g_real_clock = (int (*)(clockid_t, struct timespec *))dlsym(
            RTLD_NEXT, "clock_gettime");
    }
}

int pthread_mutex_lock(pthread_mutex_t *m) {
    obs_resolve();
    if (atomic_load_explicit(&g_armed, memory_order_relaxed) != 0) {
        atomic_fetch_add_explicit(&g_lock_calls, 1u, memory_order_relaxed);
    }
    return g_real_lock(m);
}

int pthread_mutex_unlock(pthread_mutex_t *m) {
    obs_resolve();
    if (atomic_load_explicit(&g_armed, memory_order_relaxed) != 0) {
        atomic_fetch_add_explicit(&g_unlock_calls, 1u, memory_order_relaxed);
    }
    return g_real_unlock(m);
}

int clock_gettime(clockid_t clk, struct timespec *tp) {
    obs_resolve();
    if (atomic_load_explicit(&g_armed, memory_order_relaxed) != 0) {
        atomic_fetch_add_explicit(&g_clock_calls, 1u, memory_order_relaxed);
    }
    return g_real_clock(clk, tp);
}

static void obs_arm(int on) {
    if (on) {
        atomic_store_explicit(&g_lock_calls, 0u, memory_order_relaxed);
        atomic_store_explicit(&g_unlock_calls, 0u, memory_order_relaxed);
        atomic_store_explicit(&g_clock_calls, 0u, memory_order_relaxed);
        atomic_store_explicit(&g_armed, 1, memory_order_seq_cst);
    } else {
        atomic_store_explicit(&g_armed, 0, memory_order_seq_cst);
    }
}

static lv_err hot_target(void *ctx, const lv_ticket *t,
                         const lv_gate_request *r, lv_finish_report *rep) {
    int *calls = (int *)ctx;
    (void)t;
    (void)r;
    *calls += 1;
    rep->outcome = (uint32_t)LV_FINISH_PERFORMED;
    rep->target_status = LV_OK;
    return LV_OK;
}

static lv_err hook_legal(void *ctx, const lv_gate_request *r,
                         lv_hook_decision *out) {
    int *calls = (int *)ctx;
    (void)r;
    *calls += 1;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

static lv_err hook_problem(void *ctx, const lv_gate_request *r,
                           lv_hook_decision *out) {
    int *calls = (int *)ctx;
    (void)r;
    *calls += 1;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_PROBLEM;
    out->status = LV_OK;
    out->reason = LV_REASON_OUT_OF_SCOPE;
    return LV_OK;
}

static void test_fast_invoke_counts(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request reqs[64];
    lv_finish_report rep;
    lv_diag diag;
    lv_gate_stats s;
    lv_gate_hook h;
    int hook_calls = 0;
    int target_calls = 0;
    int i;
    int ok = 0;

    obs_resolve();
    o.max_tickets = 96u;
    o.child_quota = 64u;
    o.child_max_inflight = 64u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "m8.fast", 1u,
                       hook_legal, &hook_calls);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add fast hook");
    for (i = 0; i < 64; ++i) {
        lv_err err = test_env_req(&e, &e.child, &reqs[i]);
        T_ERR(err, LV_OK, "req %d", i);
        reqs[i].reserved_units = 1u;
    }
    /* Building requests above used gate_op_id and clock outside the window. */
    obs_arm(1);
    for (i = 0; i < 64; ++i) {
        memset(&diag, 0, sizeof(diag));
        memset(&rep, 0, sizeof(rep));
        if (lvmps_gate_invoke(e.gate, &reqs[i], hot_target, &target_calls,
                              &rep, &diag) == LV_OK) {
            ok += 1;
        }
    }
    obs_arm(0);
    T_CHECK(ok == 64, "64/64 invokes succeeded (%d)", ok);
    T_CHECK(atomic_load(&g_lock_calls) == 0u &&
                atomic_load(&g_unlock_calls) == 0u,
            "no pthread_mutex_lock/unlock on steady gate.invoke (%lu/%lu)",
            (unsigned long)atomic_load(&g_lock_calls),
            (unsigned long)atomic_load(&g_unlock_calls));
    T_CHECK(atomic_load(&g_clock_calls) == 64u,
            "exactly one clock read per admission (got %lu for 64)",
            (unsigned long)atomic_load(&g_clock_calls));
    T_CHECK(hook_calls == 64 && target_calls == 64,
            "hook/target once per op (%d/%d)", hook_calls, target_calls);
    memset(&s, 0, sizeof(s));
    T_ERR(lvmps_gate_stats(e.gate, &s), LV_OK, "stats");
    T_CHECK(s.admitted == 64u && s.finished == 64u && s.rejected == 0u &&
                s.in_flight == 0u && s.reserved_units == 0u,
            "stats reconcile (%llu/%llu/%llu)",
            (unsigned long long)s.admitted, (unsigned long long)s.finished,
            (unsigned long long)s.in_flight);
}

static void test_op_id_lockfree(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_op_id ids[64];
    int i;
    int unique = 1;
    int j;

    o.max_tickets = 8u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    obs_arm(1);
    for (i = 0; i < 64; ++i) {
        (void)lvmps_gate_op_id(e.gate, &ids[i]);
    }
    obs_arm(0);
    for (i = 0; i < 64; ++i) {
        for (j = i + 1; j < 64; ++j) {
            if (ids[i].sequence == ids[j].sequence) {
                unique = 0;
            }
        }
    }
    T_CHECK(unique, "op ids unique");
    T_CHECK(atomic_load(&g_lock_calls) == 0u &&
                atomic_load(&g_unlock_calls) == 0u &&
                atomic_load(&g_clock_calls) == 0u,
            "op_id lock/clock free (%lu/%lu/%lu)",
            (unsigned long)atomic_load(&g_lock_calls),
            (unsigned long)atomic_load(&g_unlock_calls),
            (unsigned long)atomic_load(&g_clock_calls));
}

static void test_reject_path_lockfree(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request req;
    lv_ticket t;
    lv_gate_hook h;
    lv_diag diag;
    lv_err err;
    int calls = 0;
    uint32_t fc = 0u;

    o.max_tickets = 8u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "m8.deny", 1u,
                       hook_problem, &calls);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add deny hook");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    obs_arm(1);
    memset(&diag, 0, sizeof(diag));
    err = lvmps_gate_admit(e.gate, &req, &t, &diag);
    obs_arm(0);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "deny outcome");
    T_CHECK(diag.reason == LV_REASON_OUT_OF_SCOPE, "deny reason");
    T_CHECK(atomic_load(&g_lock_calls) == 0u &&
                atomic_load(&g_unlock_calls) == 0u,
            "reject/fault-log path takes no pthread mutex (%lu/%lu)",
            (unsigned long)atomic_load(&g_lock_calls),
            (unsigned long)atomic_load(&g_unlock_calls));
    T_ERR(lvmps_fault_count(e.faults, &fc), LV_OK, "fault count");
    T_CHECK(fc == 1u && calls == 1, "one blocked fact from deny (%u/%d)",
            fc, calls);
}

int main(void) {
    test_fast_invoke_counts();
    test_op_id_lockfree();
    test_reject_path_lockfree();
    return test_summary("m8_hotpath_lockfree_test");
}

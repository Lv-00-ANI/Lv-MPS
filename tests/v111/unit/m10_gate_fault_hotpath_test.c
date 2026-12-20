/* M10 WP-06 unit test: gate-origin observer adds no cost to the success hot
 * path, and reads the clock at most once on failure paths (full-field fact
 * construction only). Uses symbol interposition local to this executable to
 * count pthread mutex calls, clock_gettime and heap allocation inside an
 * armed window. */
#define _GNU_SOURCE 1
#include "unit/m10_gate_fault_test_util.h"

#include <dlfcn.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>

extern void *__libc_malloc(size_t);
extern void *__libc_calloc(size_t, size_t);
extern void *__libc_realloc(void *, size_t);
extern void __libc_free(void *);

static _Atomic int g_armed;
static _Atomic unsigned long g_lock_calls;
static _Atomic unsigned long g_unlock_calls;
static _Atomic unsigned long g_clock_calls;
static _Atomic unsigned long g_alloc_calls;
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

void *malloc(size_t n) {
    void *p = __libc_malloc(n);
    if (atomic_load_explicit(&g_armed, memory_order_relaxed) != 0) {
        (void)atomic_fetch_add_explicit(&g_alloc_calls, 1u,
                                        memory_order_relaxed);
    }
    return p;
}

void *calloc(size_t n, size_t s) {
    void *p = __libc_calloc(n, s);
    if (atomic_load_explicit(&g_armed, memory_order_relaxed) != 0) {
        (void)atomic_fetch_add_explicit(&g_alloc_calls, 1u,
                                        memory_order_relaxed);
    }
    return p;
}

void *realloc(void *q, size_t n) {
    void *p = __libc_realloc(q, n);
    if (atomic_load_explicit(&g_armed, memory_order_relaxed) != 0) {
        (void)atomic_fetch_add_explicit(&g_alloc_calls, 1u,
                                        memory_order_relaxed);
    }
    return p;
}

void free(void *p) {
    if (p != NULL && atomic_load_explicit(&g_armed, memory_order_relaxed) != 0) {
        (void)atomic_fetch_add_explicit(&g_alloc_calls, 1u,
                                        memory_order_relaxed);
    }
    __libc_free(p);
}

int pthread_mutex_lock(pthread_mutex_t *m) {
    obs_resolve();
    if (atomic_load_explicit(&g_armed, memory_order_relaxed) != 0) {
        (void)atomic_fetch_add_explicit(&g_lock_calls, 1u,
                                        memory_order_relaxed);
    }
    return g_real_lock(m);
}

int pthread_mutex_unlock(pthread_mutex_t *m) {
    obs_resolve();
    if (atomic_load_explicit(&g_armed, memory_order_relaxed) != 0) {
        (void)atomic_fetch_add_explicit(&g_unlock_calls, 1u,
                                        memory_order_relaxed);
    }
    return g_real_unlock(m);
}

int clock_gettime(clockid_t clk, struct timespec *tp) {
    obs_resolve();
    if (atomic_load_explicit(&g_armed, memory_order_relaxed) != 0) {
        (void)atomic_fetch_add_explicit(&g_clock_calls, 1u,
                                        memory_order_relaxed);
    }
    return g_real_clock(clk, tp);
}

static void obs_reset(void) {
    atomic_store_explicit(&g_lock_calls, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_unlock_calls, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_clock_calls, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_alloc_calls, 0u, memory_order_relaxed);
}

static void obs_arm(void) {
    obs_reset();
    atomic_store_explicit(&g_armed, 1, memory_order_seq_cst);
}

static void obs_disarm(void) {
    atomic_store_explicit(&g_armed, 0, memory_order_seq_cst);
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

static void test_success_hotpath(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    gf_capture cap;
    lv_fault_observer obs;
    lv_gate *g = NULL;
    lv_gate_request base_reqs[64];
    lv_gate_request obs_reqs[64];
    lv_finish_report rep;
    lv_diag diag;
    lv_gate_stats s;
    int base_calls = 0;
    int obs_calls = 0;
    int ok = 0;
    int i;

    obs_resolve();
    o.max_tickets = 96u;
    o.child_quota = 64u;
    o.child_max_inflight = 64u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    gf_capture_init(&cap, LV_OK);
    obs = gf_make_observer(&cap);
    T_ERR(gf_gate_create_observed(&e, &obs, 0u, 96u, &g), LV_OK,
          "observed gate create");
    for (i = 0; i < 64; ++i) {
        T_ERR(gf_env_req(e.gate, &e, &e.child, &base_reqs[i]), LV_OK,
              "base req %d", i);
        T_ERR(gf_env_req(g, &e, &e.child, &obs_reqs[i]), LV_OK,
              "obs req %d", i);
    }
    /* baseline: same fast success path without an observer */
    obs_arm();
    ok = 0;
    for (i = 0; i < 64; ++i) {
        memset(&rep, 0, sizeof(rep));
        memset(&diag, 0, sizeof(diag));
        if (lvmps_gate_invoke(e.gate, &base_reqs[i], hot_target, &base_calls,
                              &rep, &diag) == LV_OK) {
            ok += 1;
        }
    }
    obs_disarm();
    T_CHECK(ok == 64 && base_calls == 64, "baseline 64/64 ok (%d/%d)", ok,
            base_calls);
    T_CHECK(atomic_load(&g_clock_calls) == 64u &&
                atomic_load(&g_lock_calls) == 0u &&
                atomic_load(&g_unlock_calls) == 0u &&
                atomic_load(&g_alloc_calls) == 0u,
            "baseline: 64 clocks, 0 locks, 0 allocs (%lu/%lu/%lu/%lu)",
            (unsigned long)atomic_load(&g_clock_calls),
            (unsigned long)atomic_load(&g_lock_calls),
            (unsigned long)atomic_load(&g_unlock_calls),
            (unsigned long)atomic_load(&g_alloc_calls));
    /* observer configured: identical hot-path cost, observer never read */
    obs_arm();
    ok = 0;
    for (i = 0; i < 64; ++i) {
        memset(&rep, 0, sizeof(rep));
        memset(&diag, 0, sizeof(diag));
        if (lvmps_gate_invoke(g, &obs_reqs[i], hot_target, &obs_calls,
                              &rep, &diag) == LV_OK) {
            ok += 1;
        }
    }
    obs_disarm();
    T_CHECK(ok == 64 && obs_calls == 64, "observed 64/64 ok (%d/%d)", ok,
            obs_calls);
    T_CHECK(atomic_load(&g_clock_calls) == 64u,
            "observed success: still exactly 1 clock/op (%lu for 64)",
            (unsigned long)atomic_load(&g_clock_calls));
    T_CHECK(atomic_load(&g_lock_calls) == 0u &&
                atomic_load(&g_unlock_calls) == 0u,
            "observed success: no mutex (%lu/%lu)",
            (unsigned long)atomic_load(&g_lock_calls),
            (unsigned long)atomic_load(&g_unlock_calls));
    T_CHECK(atomic_load(&g_alloc_calls) == 0u,
            "observed success: no heap allocation (%lu)",
            (unsigned long)atomic_load(&g_alloc_calls));
    T_CHECK(cap.calls == 0 && gf_fault_count(e.faults) == 0u,
            "success path never invokes observer or minimal log (%d/%u)",
            cap.calls, gf_fault_count(e.faults));
    s = gf_stats(g);
    T_CHECK(s.admitted == 64u && s.finished == 64u && s.rejected == 0u &&
                s.fault_full_emits == 0u && s.fault_minimal_fallbacks == 0u &&
                s.fault_observer_failures == 0u &&
                s.fault_minimal_emit_failures == 0u && s.in_flight == 0u &&
                s.reserved_units == 0u,
            "observed success stats reconcile");
}

static void test_failure_path_clock_once(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    gf_capture cap;
    lv_fault_observer obs;
    lv_gate *g = NULL;
    gf_hook h;
    lv_gate_hook hook;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_gate_stats s;
    lv_fault_record fr;
    lv_err err;

    obs_resolve();
    o.max_tickets = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    gf_capture_init(&cap, LV_OK);
    obs = gf_make_observer(&cap);
    T_ERR(gf_gate_create_observed(&e, &obs, 0u, 16u, &g), LV_OK, "gate");
    gf_hook_init(&h);
    h.verdict = LV_TRI_PROBLEM;
    h.reason = LV_REASON_CHECKER_FAILED;
    hook = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                        "m10.hot.deny", 1u, &h);
    T_ERR(lvmps_gate_add_hook(g, &hook, NULL), LV_OK, "deny hook");
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request");
    obs_arm();
    err = lvmps_gate_admit(g, &req, &t, &d);
    obs_disarm();
    T_ERR(err, LV_E_OUT_OF_SCOPE, "deny reject");
    T_CHECK(cap.calls == 1, "observer called on reject (%d)", cap.calls);
    T_CHECK(atomic_load(&g_clock_calls) == 1u,
            "reject with observer: exactly one clock read for the fact (%lu)",
            (unsigned long)atomic_load(&g_clock_calls));
    T_CHECK(atomic_load(&g_lock_calls) == 0u &&
                atomic_load(&g_unlock_calls) == 0u,
            "reject/observer path takes no gate mutex (%lu/%lu)",
            (unsigned long)atomic_load(&g_lock_calls),
            (unsigned long)atomic_load(&g_unlock_calls));
    T_CHECK(atomic_load(&g_alloc_calls) == 0u,
            "reject/observer path does not allocate (%lu)",
            (unsigned long)atomic_load(&g_alloc_calls));
    T_CHECK(gf_fault_count(e.faults) == 0u,
            "full observer success leaves minimal log empty");
    s = gf_stats(g);
    T_CHECK(s.rejected == 1u && s.fault_full_emits == 1u &&
                s.fault_minimal_fallbacks == 0u &&
                s.fault_observer_failures == 0u,
            "failure full-delivery stats");
    /* control: NULL observer reject takes the minimal-log clock only */
    {
        gf_hook hb;
        lv_gate_hook hookb;
        gf_hook_init(&hb);
        hb.verdict = LV_TRI_PROBLEM;
        hb.reason = LV_REASON_OUT_OF_SCOPE;
        hookb = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                             "m10.hot.nodeny", 1u, &hb);
        T_ERR(lvmps_gate_add_hook(e.gate, &hookb, NULL), LV_OK,
              "base gate deny hook");
        T_ERR(gf_env_req(e.gate, &e, &e.child, &req), LV_OK, "base req");
        obs_arm();
        err = lvmps_gate_admit(e.gate, &req, &t, &d);
        obs_disarm();
        T_ERR(err, LV_E_OUT_OF_SCOPE, "base deny reject");
        T_CHECK(atomic_load(&g_clock_calls) == 1u,
                "NULL observer reject: one clock inside minimal emit (%lu)",
                (unsigned long)atomic_load(&g_clock_calls));
        T_CHECK(atomic_load(&g_alloc_calls) == 0u &&
                    atomic_load(&g_lock_calls) == 0u,
                "NULL observer reject still alloc/lock free");
        T_CHECK(gf_fault_count(e.faults) == 1u,
                "NULL observer reject writes minimal record");
        memset(&fr, 0, sizeof(fr));
        T_ERR(lvmps_fault_get(e.faults, 0u, &fr), LV_OK, "get minimal");
        T_CHECK(fr.flags == (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION,
                "minimal record flagged");
        /* no extra gate clock on the NULL-observer rejection: the previous
         * observed rejection's full-fact clock accounted for 1, minimal emit
         * for 1; a hypothetical second gate clock would make it 2. */
    }
}

static void test_unknown_failure_path_clock(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    gf_capture cap;
    lv_fault_observer obs;
    lv_gate *g = NULL;
    lv_gate_request req;
    lv_ticket t;
    lv_finish_report rep;
    lv_diag d;
    lv_err err;

    obs_resolve();
    o.max_tickets = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    gf_capture_init(&cap, LV_OK);
    obs = gf_make_observer(&cap);
    T_ERR(gf_gate_create_observed(&e, &obs, 0u, 16u, &g), LV_OK, "gate");
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request");
    T_ERR(lvmps_gate_admit(g, &req, &t, &d), LV_OK, "admit");
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
    rep.target_status = LV_OK;
    obs_arm();
    err = lvmps_gate_finish(g, &t, &rep, &d);
    obs_disarm();
    T_ERR(err, LV_OK, "UNKNOWN finish");
    T_CHECK(cap.calls == 1, "UNKNOWN observer called once (%d)", cap.calls);
    T_CHECK(atomic_load(&g_clock_calls) == 1u,
            "UNKNOWN with observer: one failure clock read (%lu)",
            (unsigned long)atomic_load(&g_clock_calls));
    T_CHECK(atomic_load(&g_lock_calls) == 0u &&
                atomic_load(&g_unlock_calls) == 0u &&
                atomic_load(&g_alloc_calls) == 0u,
            "UNKNOWN finish path takes no mutex and no heap alloc (%lu/%lu)",
            (unsigned long)atomic_load(&g_lock_calls),
            (unsigned long)atomic_load(&g_alloc_calls));
    T_CHECK(gf_fault_count(e.faults) == 0u && cap.facts[0].phase ==
                (uint32_t)LV_FAULT_PHASE_UNKNOWN,
            "UNKNOWN full fact delivered, no minimal record");
}

int main(void) {
    test_success_hotpath();
    test_failure_path_clock_once();
    test_unknown_failure_path_clock();
    return test_summary("m10_gate_fault_hotpath_test");
}

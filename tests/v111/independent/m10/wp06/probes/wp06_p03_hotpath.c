/* WP-06 independent probe P03: success hot-path differential with linked
 * --wrap interceptors for malloc/calloc/realloc/free, clock_gettime and
 * pthread_mutex_lock/unlock. Compares N successful admit+finish with observer
 * configured vs observer absent: observer body is never called and all
 * measured costs are identical (zero extra cost), with no arena growth. */
#define _POSIX_C_SOURCE 200809L
#include "wp06_fixture.h"
#include "wp06_probe_common.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static volatile int g_counting = 0;
static uint64_t g_malloc_calls = 0;
static uint64_t g_calloc_calls = 0;
static uint64_t g_realloc_calls = 0;
static uint64_t g_free_calls = 0;
static uint64_t g_clock_calls = 0;
static uint64_t g_lock_calls = 0;
static uint64_t g_unlock_calls = 0;

extern void *__real_malloc(size_t size);
extern void *__real_calloc(size_t nmemb, size_t size);
extern void *__real_realloc(void *ptr, size_t size);
extern void __real_free(void *ptr);
extern int __real_clock_gettime(clockid_t clockid, struct timespec *tp);
extern int __real_pthread_mutex_lock(pthread_mutex_t *mutex);
extern int __real_pthread_mutex_unlock(pthread_mutex_t *mutex);

void *__wrap_malloc(size_t size) {
    if (g_counting != 0) {
        g_malloc_calls++;
    }
    return __real_malloc(size);
}

void *__wrap_calloc(size_t nmemb, size_t size) {
    if (g_counting != 0) {
        g_calloc_calls++;
    }
    return __real_calloc(nmemb, size);
}

void *__wrap_realloc(void *ptr, size_t size) {
    if (g_counting != 0) {
        g_realloc_calls++;
    }
    return __real_realloc(ptr, size);
}

void __wrap_free(void *ptr) {
    if (g_counting != 0) {
        g_free_calls++;
    }
    __real_free(ptr);
}

int __wrap_clock_gettime(clockid_t clockid, struct timespec *tp) {
    if (g_counting != 0) {
        g_clock_calls++;
    }
    return __real_clock_gettime(clockid, tp);
}

int __wrap_pthread_mutex_lock(pthread_mutex_t *mutex) {
    if (g_counting != 0) {
        g_lock_calls++;
    }
    return __real_pthread_mutex_lock(mutex);
}

int __wrap_pthread_mutex_unlock(pthread_mutex_t *mutex) {
    if (g_counting != 0) {
        g_unlock_calls++;
    }
    return __real_pthread_mutex_unlock(mutex);
}

typedef struct measure {
    uint64_t allocs;
    uint64_t clocks;
    uint64_t locks;
    uint64_t unlocks;
    uint64_t observer_calls;
    uint64_t arena_delta;
} measure;

#define WP06_HOT_N 128

static void reset_counters(void) {
    g_malloc_calls = 0u;
    g_calloc_calls = 0u;
    g_realloc_calls = 0u;
    g_free_calls = 0u;
    g_clock_calls = 0u;
    g_lock_calls = 0u;
    g_unlock_calls = 0u;
}

static void run_success_loop(wp06_fx *fx, lv_gate *gate, wp06_observer *obs,
                             measure *m) {
    lv_gate_request reqs[WP06_HOT_N];
    lv_ticket tickets[WP06_HOT_N];
    lv_finish_report rep;
    lv_diag diag;
    lv_err err;
    uint32_t i;
    size_t arena_before = lvmps_arena_used(fx->arena);

    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    for (i = 0u; i < WP06_HOT_N; i++) {
        wp06_request(fx, gate, fx->actor, fx->target, WP06_TARGET_TYPE,
                     (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &reqs[i]);
        memset(&tickets[i], 0, sizeof(tickets[i]));
    }
    reset_counters();
    g_counting = 1;
    for (i = 0u; i < WP06_HOT_N; i++) {
        err = lvmps_gate_admit(gate, &reqs[i], &tickets[i], &diag);
        if (err == LV_OK) {
            err = lvmps_gate_finish(gate, &tickets[i], &rep, &diag);
        }
        if (err != LV_OK) {
            m->allocs = UINT64_MAX;
            break;
        }
    }
    g_counting = 0;
    m->allocs = g_malloc_calls + g_calloc_calls + g_realloc_calls + g_free_calls;
    m->clocks = g_clock_calls;
    m->locks = g_lock_calls;
    m->unlocks = g_unlock_calls;
    m->observer_calls = obs != NULL ? (uint64_t)obs->calls : 0u;
    {
        size_t after = lvmps_arena_used(fx->arena);
        m->arena_delta = after >= arena_before ? (uint64_t)(after - arena_before) : UINT64_MAX;
    }
}

int main(void) {
    wp06_ctx ctx;
    wp06_fx fx;
    wp06_observer obs;
    lv_gate *gate_plain = NULL;
    lv_gate *gate_obs = NULL;
    lv_gate_stats st;
    measure plain, observed;
    lv_err err;

    wp06_init(&ctx, "M10-WP06-P03", "real-abi");
    wp06_check(&ctx, "HP.fx.init", wp06_fx_init(&fx, 64u, 4u) == LV_OK, "fixture");
    wp06_observer_init(&obs, (uint32_t)LV_OK);
    err = wp06_gate_new(&fx, NULL, 0u, 0u, 4u, 300u, &gate_plain);
    wp06_check(&ctx, "HP.gate.plain", err == LV_OK, "err=%u", (unsigned)err);
    err = wp06_gate_new(&fx, &obs.iface, 0u, 0u, 4u, 300u, &gate_obs);
    wp06_check(&ctx, "HP.gate.observer", err == LV_OK, "err=%u", (unsigned)err);

    memset(&plain, 0, sizeof(plain));
    memset(&observed, 0, sizeof(observed));
    run_success_loop(&fx, gate_plain, NULL, &plain);
    run_success_loop(&fx, gate_obs, &obs, &observed);

    wp06_check(&ctx, "HP.loop.all_ok", plain.allocs != UINT64_MAX && observed.allocs != UINT64_MAX,
               "both loops completed %d admit+finish", WP06_HOT_N);
    wp06_check(&ctx, "HP.observer.never_called", obs.calls == 0u && observed.observer_calls == 0u,
               "calls=%u", obs.calls);
    {
        uint32_t minimal_n = 0u;
        wp06_check(&ctx, "HP.minimal_log.untouched",
                   lvmps_fault_count(fx.minimal, &minimal_n) == LV_OK && minimal_n == 0u,
                   "minimal_count=%u", minimal_n);
    }
    lvmps_gate_stats(gate_obs, &st);
    wp06_check(&ctx, "HP.stats.observer_gate", 1 &&
               st.admitted == WP06_HOT_N && st.finished == WP06_HOT_N && st.rejected == 0u &&
               st.in_flight == 0u && st.reserved_units == 0u &&
               st.fault_full_emits == 0u && st.fault_minimal_fallbacks == 0u &&
               st.fault_observer_failures == 0u && st.fault_minimal_emit_failures == 0u &&
               st.fault_emit_failures == 0u,
               "admitted=%llu finished=%llu rejected=%llu full=%llu minfb=%llu obsfail=%llu",
               (unsigned long long)st.admitted, (unsigned long long)st.finished,
               (unsigned long long)st.rejected, (unsigned long long)st.fault_full_emits,
               (unsigned long long)st.fault_minimal_fallbacks,
               (unsigned long long)st.fault_observer_failures);
    lvmps_gate_stats(gate_plain, &st);
    wp06_check(&ctx, "HP.stats.plain_gate", 1 &&
               st.admitted == WP06_HOT_N && st.finished == WP06_HOT_N && st.rejected == 0u &&
               st.fault_full_emits == 0u && st.fault_minimal_fallbacks == 0u,
               "admitted=%llu finished=%llu rejected=%llu",
               (unsigned long long)st.admitted, (unsigned long long)st.finished,
               (unsigned long long)st.rejected);
    wp06_check(&ctx, "HP.clock.delta_zero", observed.clocks == plain.clocks,
               "observer_clocks=%llu plain_clocks=%llu", (unsigned long long)observed.clocks,
               (unsigned long long)plain.clocks);
    wp06_check(&ctx, "HP.lock.delta_zero", observed.locks == plain.locks &&
               observed.unlocks == plain.unlocks,
               "observer_lock/unlock=%llu/%llu plain=%llu/%llu",
               (unsigned long long)observed.locks, (unsigned long long)observed.unlocks,
               (unsigned long long)plain.locks, (unsigned long long)plain.unlocks);
    wp06_check(&ctx, "HP.alloc.delta_zero", observed.allocs == plain.allocs,
               "observer_allocs=%llu plain_allocs=%llu", (unsigned long long)observed.allocs,
               (unsigned long long)plain.allocs);
    wp06_check(&ctx, "HP.arena.delta_zero", observed.arena_delta == 0u && plain.arena_delta == 0u,
               "observer_arena_delta=%llu plain_arena_delta=%llu",
               (unsigned long long)observed.arena_delta, (unsigned long long)plain.arena_delta);
    wp06_check(&ctx, "HP.abs.no_alloc_no_lock_on_success", observed.allocs == 0u &&
               observed.locks == 0u && observed.unlocks == 0u && observed.clocks == WP06_HOT_N,
               "allocs=%llu locks=%llu unlocks=%llu clocks=%llu (N=%d)",
               (unsigned long long)observed.allocs, (unsigned long long)observed.locks,
               (unsigned long long)observed.unlocks, (unsigned long long)observed.clocks, WP06_HOT_N);
    wp06_fx_destroy(&fx);
    return wp06_finish(&ctx);
}

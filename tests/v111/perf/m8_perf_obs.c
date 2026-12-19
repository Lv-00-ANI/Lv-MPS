/* lv-MPS v1.11 M8.B observation wrappers (linked with -Wl,--wrap=...).
 *
 * Only active while the harness has armed the observation window. When armed,
 * allocation wrappers feed lvmps_perf_note_alloc(); lock wrappers feed
 * lvmps_perf_note_lock() and time their own acquisition with the real
 * clock_gettime (not counted); clock_gettime wrapper feeds
 * lvmps_perf_note_clock(). Free counts and lock-acquisition time live in this
 * module's local counters and are copied out by m8_obs_end().
 */
#include "internal/diag/perf_internal.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct bench_obs_local {
    uint64_t free_calls;
    uint64_t lock_acquire_ns;
    uint64_t lock_max_acquire_ns;
    uint64_t locked_wait_calls;
    uint64_t malloc_calls;
    uint64_t calloc_calls;
    uint64_t realloc_calls;
    uint64_t aligned_calls;
    uint64_t strdup_calls;
} bench_obs_local;

extern void *__real_malloc(size_t n);
extern void *__real_calloc(size_t n, size_t size);
extern void *__real_realloc(void *p, size_t n);
extern void __real_free(void *p);
extern void *__real_aligned_alloc(size_t align, size_t n);
extern int __real_posix_memalign(void **memptr, size_t align, size_t size);
extern char *__real_strdup(const char *s);
extern char *__real_strndup(const char *s, size_t n);
extern int __real_clock_gettime(clockid_t clk, struct timespec *ts);
extern int __real_pthread_mutex_lock(pthread_mutex_t *m);
extern int __real_pthread_mutex_unlock(pthread_mutex_t *m);

void m8_obs_begin(void);
void m8_obs_end(bench_obs_local *out);
void *__wrap_malloc(size_t n);
void *__wrap_calloc(size_t n, size_t size);
void *__wrap_realloc(void *ptr, size_t n);
void __wrap_free(void *ptr);
void *__wrap_aligned_alloc(size_t align, size_t n);
int __wrap_posix_memalign(void **memptr, size_t align, size_t size);
char *__wrap_strdup(const char *s);
char *__wrap_strndup(const char *s, size_t n);
int __wrap_clock_gettime(clockid_t clk, struct timespec *ts);
int __wrap_pthread_mutex_lock(pthread_mutex_t *m);
int __wrap_pthread_mutex_unlock(pthread_mutex_t *m);

static _Atomic(uint32_t) g_obs_arm = 0u;
static _Atomic(uint64_t) g_free_calls = 0u;
static _Atomic(uint64_t) g_lock_acquire_ns = 0u;
static _Atomic(uint64_t) g_lock_max_acquire_ns = 0u;
static _Atomic(uint64_t) g_locked_wait_calls = 0u;
static _Atomic(uint64_t) g_malloc_calls = 0u;
static _Atomic(uint64_t) g_calloc_calls = 0u;
static _Atomic(uint64_t) g_realloc_calls = 0u;
static _Atomic(uint64_t) g_aligned_calls = 0u;
static _Atomic(uint64_t) g_strdup_calls = 0u;

static inline int obs_armed(void)
{
    return atomic_load_explicit(&g_obs_arm, memory_order_relaxed) != 0u;
}

static uint64_t obs_ns(void)
{
    struct timespec ts;
    (void)__real_clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static void obs_max(_Atomic(uint64_t) *slot, uint64_t value)
{
    uint64_t prev = atomic_load_explicit(slot, memory_order_relaxed);
    while (value > prev &&
           !atomic_compare_exchange_weak_explicit(slot, &prev, value,
                                                  memory_order_relaxed,
                                                  memory_order_relaxed)) {
    }
}

void m8_obs_begin(void)
{
    atomic_store_explicit(&g_free_calls, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_lock_acquire_ns, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_lock_max_acquire_ns, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_locked_wait_calls, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_malloc_calls, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_calloc_calls, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_realloc_calls, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_aligned_calls, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_strdup_calls, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_obs_arm, 1u, memory_order_release);
}

void m8_obs_end(bench_obs_local *out)
{
    atomic_store_explicit(&g_obs_arm, 0u, memory_order_release);
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->free_calls = atomic_load_explicit(&g_free_calls, memory_order_relaxed);
    out->lock_acquire_ns = atomic_load_explicit(&g_lock_acquire_ns, memory_order_relaxed);
    out->lock_max_acquire_ns = atomic_load_explicit(&g_lock_max_acquire_ns, memory_order_relaxed);
    out->locked_wait_calls = atomic_load_explicit(&g_locked_wait_calls, memory_order_relaxed);
    out->malloc_calls = atomic_load_explicit(&g_malloc_calls, memory_order_relaxed);
    out->calloc_calls = atomic_load_explicit(&g_calloc_calls, memory_order_relaxed);
    out->realloc_calls = atomic_load_explicit(&g_realloc_calls, memory_order_relaxed);
    out->aligned_calls = atomic_load_explicit(&g_aligned_calls, memory_order_relaxed);
    out->strdup_calls = atomic_load_explicit(&g_strdup_calls, memory_order_relaxed);
}

void *__wrap_malloc(size_t n)
{
    void *p = __real_malloc(n);
    if (p != NULL && obs_armed()) {
        (void)atomic_fetch_add_explicit(&g_malloc_calls, 1u, memory_order_relaxed);
        lvmps_perf_note_alloc((uint64_t)n);
    }
    return p;
}

void *__wrap_calloc(size_t n, size_t size)
{
    void *p = __real_calloc(n, size);
    if (p != NULL && obs_armed()) {
        (void)atomic_fetch_add_explicit(&g_calloc_calls, 1u, memory_order_relaxed);
        lvmps_perf_note_alloc((uint64_t)n * (uint64_t)size);
    }
    return p;
}

void *__wrap_realloc(void *ptr, size_t n)
{
    void *p = __real_realloc(ptr, n);
    if (p != NULL && obs_armed()) {
        (void)atomic_fetch_add_explicit(&g_realloc_calls, 1u, memory_order_relaxed);
        lvmps_perf_note_alloc((uint64_t)n);
    }
    return p;
}

void __wrap_free(void *ptr)
{
    if (ptr != NULL && obs_armed()) {
        (void)atomic_fetch_add_explicit(&g_free_calls, 1u, memory_order_relaxed);
    }
    __real_free(ptr);
}

void *__wrap_aligned_alloc(size_t align, size_t n)
{
    void *p = __real_aligned_alloc(align, n);
    if (p != NULL && obs_armed()) {
        (void)atomic_fetch_add_explicit(&g_aligned_calls, 1u, memory_order_relaxed);
        lvmps_perf_note_alloc((uint64_t)n);
    }
    return p;
}

int __wrap_posix_memalign(void **memptr, size_t align, size_t size)
{
    int rc = __real_posix_memalign(memptr, align, size);
    if (rc == 0 && obs_armed()) {
        (void)atomic_fetch_add_explicit(&g_aligned_calls, 1u, memory_order_relaxed);
        lvmps_perf_note_alloc((uint64_t)size);
    }
    return rc;
}

char *__wrap_strdup(const char *s)
{
    char *p = __real_strdup(s);
    if (p != NULL && obs_armed()) {
        (void)atomic_fetch_add_explicit(&g_strdup_calls, 1u, memory_order_relaxed);
        lvmps_perf_note_alloc((uint64_t)strlen(p) + 1u);
    }
    return p;
}

char *__wrap_strndup(const char *s, size_t n)
{
    char *p = __real_strndup(s, n);
    if (p != NULL && obs_armed()) {
        (void)atomic_fetch_add_explicit(&g_strdup_calls, 1u, memory_order_relaxed);
        lvmps_perf_note_alloc((uint64_t)strlen(p) + 1u);
    }
    return p;
}

int __wrap_clock_gettime(clockid_t clk, struct timespec *ts)
{
    int rc = __real_clock_gettime(clk, ts);
    if (obs_armed()) {
        lvmps_perf_note_clock(1u);
    }
    return rc;
}

int __wrap_pthread_mutex_lock(pthread_mutex_t *m)
{
    if (!obs_armed()) {
        return __real_pthread_mutex_lock(m);
    }
    {
        uint64_t t0 = obs_ns();
        int rc = __real_pthread_mutex_lock(m);
        uint64_t t1 = obs_ns();
        uint64_t dt = t1 >= t0 ? t1 - t0 : 0u;
        lvmps_perf_note_lock(1u);
        (void)atomic_fetch_add_explicit(&g_lock_acquire_ns, dt, memory_order_relaxed);
        obs_max(&g_lock_max_acquire_ns, dt);
        if (dt > UINT64_C(2000)) {
            (void)atomic_fetch_add_explicit(&g_locked_wait_calls, 1u, memory_order_relaxed);
        }
        return rc;
    }
}

int __wrap_pthread_mutex_unlock(pthread_mutex_t *m)
{
    if (obs_armed()) {
        lvmps_perf_note_lock(1u);
    }
    return __real_pthread_mutex_unlock(m);
}

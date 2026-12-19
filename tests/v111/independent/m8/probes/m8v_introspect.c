#define _GNU_SOURCE 1
#include "m8v_introspect.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

extern void *__libc_malloc(size_t);
extern void *__libc_calloc(size_t, size_t);
extern void *__libc_realloc(void *, size_t);
extern void __libc_free(void *);
extern void *__libc_memalign(size_t, size_t);

static m8v_obs_stats g_stats;
static int g_armed = 0;
static int g_init = 0;
static int (*real_mutex_lock)(pthread_mutex_t *) = NULL;
static int (*real_mutex_unlock)(pthread_mutex_t *) = NULL;
static int (*real_clock_gettime)(clockid_t, struct timespec *) = NULL;
static time_t (*real_time)(time_t *) = NULL;
static int (*real_gettimeofday)(struct timeval *, void *) = NULL;
static int (*real_socket)(int, int, int) = NULL;
static int (*real_connect)(int, const struct sockaddr *, socklen_t) = NULL;

static inline uint64_t m8v_rdtsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

void m8v_obs_init(void)
{
    if (g_init) return;
    g_init = 1;
    real_mutex_lock = (int (*)(pthread_mutex_t *))dlsym(RTLD_NEXT, "pthread_mutex_lock");
    real_mutex_unlock = (int (*)(pthread_mutex_t *))dlsym(RTLD_NEXT, "pthread_mutex_unlock");
    real_clock_gettime = (int (*)(clockid_t, struct timespec *))dlsym(RTLD_NEXT, "clock_gettime");
    real_time = (time_t (*)(time_t *))dlsym(RTLD_NEXT, "time");
    real_gettimeofday = (int (*)(struct timeval *, void *))dlsym(RTLD_NEXT, "gettimeofday");
    real_socket = (int (*)(int, int, int))dlsym(RTLD_NEXT, "socket");
    real_connect = (int (*)(int, const struct sockaddr *, socklen_t))dlsym(RTLD_NEXT, "connect");
}

void m8v_obs_reset(void) { memset(&g_stats, 0, sizeof(g_stats)); }
void m8v_obs_arm(int on) { __atomic_store_n(&g_armed, on ? 1 : 0, __ATOMIC_SEQ_CST); }
int m8v_obs_armed(void) { return __atomic_load_n(&g_armed, __ATOMIC_RELAXED); }
void m8v_obs_read(m8v_obs_stats *out) { if (out != NULL) *out = g_stats; }

static inline int armed(void) { return __atomic_load_n(&g_armed, __ATOMIC_RELAXED); }

void *malloc(size_t n)
{
    void *p = __libc_malloc(n);
    if (armed()) g_stats.malloc_calls += 1u;
    return p;
}
void *calloc(size_t n, size_t s)
{
    void *p = __libc_calloc(n, s);
    if (armed()) g_stats.calloc_calls += 1u;
    return p;
}
void *realloc(void *q, size_t n)
{
    void *p = __libc_realloc(q, n);
    if (armed()) g_stats.realloc_calls += 1u;
    return p;
}
void free(void *p)
{
    if (armed() && p != NULL) g_stats.free_calls += 1u;
    __libc_free(p);
}
void *aligned_alloc(size_t a, size_t n)
{
    void *p = __libc_memalign(a, n);
    if (armed()) g_stats.aligned_calls += 1u;
    return p;
}
int posix_memalign(void **out, size_t a, size_t n)
{
    void *p = __libc_memalign(a, n);
    if (armed()) g_stats.aligned_calls += 1u;
    if (p == NULL) return 12;
    *out = p;
    return 0;
}

int pthread_mutex_lock(pthread_mutex_t *m)
{
    int rc; uint64_t t0 = 0;
    if (real_mutex_lock == NULL) m8v_obs_init();
    if (armed()) { g_stats.mutex_lock_calls += 1u; t0 = m8v_rdtsc(); }
    rc = real_mutex_lock(m);
    if (t0 != 0) g_stats.mutex_lock_cycles += m8v_rdtsc() - t0;
    return rc;
}
int pthread_mutex_unlock(pthread_mutex_t *m)
{
    if (real_mutex_unlock == NULL) m8v_obs_init();
    if (armed()) g_stats.mutex_unlock_calls += 1u;
    return real_mutex_unlock(m);
}
int clock_gettime(clockid_t clk, struct timespec *tp)
{
    if (real_clock_gettime == NULL) {
        m8v_obs_init();
        if (real_clock_gettime == NULL) return (int)syscall(228, clk, tp);
    }
    if (armed()) g_stats.clock_gettime_calls += 1u;
    return real_clock_gettime(clk, tp);
}
time_t time(time_t *t)
{
    if (real_time == NULL) m8v_obs_init();
    if (armed()) g_stats.time_calls += 1u;
    return real_time(t);
}
int gettimeofday(struct timeval *tv, void *tz)
{
    if (real_gettimeofday == NULL) m8v_obs_init();
    if (armed()) g_stats.gettimeofday_calls += 1u;
    return real_gettimeofday(tv, tz);
}
int socket(int d, int t, int p)
{
    if (real_socket == NULL) m8v_obs_init();
    if (armed()) g_stats.socket_calls += 1u;
    return real_socket(d, t, p);
}
int connect(int fd, const struct sockaddr *a, socklen_t l)
{
    if (real_connect == NULL) m8v_obs_init();
    if (armed()) g_stats.connect_calls += 1u;
    return real_connect(fd, a, l);
}

int m8v_introspect_selftest(void)
{
    m8v_obs_stats s;
    pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    struct timespec ts;
    time_t tt; struct timeval tv;
    m8v_obs_init();
    m8v_obs_reset(); m8v_obs_arm(1);
    { volatile int lrc, crc, trc, grc;
      void *(*volatile vmalloc_fn)(size_t) = malloc;
      void *(*volatile vcalloc_fn)(size_t, size_t) = calloc;
      void (*volatile vfree_fn)(void *) = free;
      void *vq;
      vq = vmalloc_fn(64); vfree_fn(vq);
      vq = vcalloc_fn(2, 8); vfree_fn(vq);
      lrc = pthread_mutex_lock(&mu); pthread_mutex_unlock(&mu); (void)lrc;
      crc = clock_gettime(CLOCK_MONOTONIC, &ts); (void)crc;
      tt = time(NULL); trc = (int)tt; (void)trc;
      grc = gettimeofday(&tv, NULL); (void)grc;
      __asm__ volatile("" ::: "memory");
    }
    m8v_obs_arm(0);
    m8v_obs_read(&s);
    return s.malloc_calls >= 1u && s.free_calls >= 1u && s.calloc_calls >= 1u &&
           s.mutex_lock_calls >= 1u && s.mutex_unlock_calls >= 1u &&
           s.clock_gettime_calls >= 1u && s.time_calls >= 1u && s.gettimeofday_calls >= 1u;
}
__attribute__((constructor)) static void m8v_obs_ctor(void) { m8v_obs_init(); }

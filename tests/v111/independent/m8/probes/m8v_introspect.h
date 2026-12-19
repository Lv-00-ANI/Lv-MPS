/* M8 independent hot-path observation shim: linked shared library that
 * interposes allocation, mutex and clock entry points and counts calls made
 * while armed. Independent of implementation-internal perf counters. */
#ifndef M8V_INTROSPECT_H
#define M8V_INTROSPECT_H
#include <stdint.h>
typedef struct m8v_obs_stats {
    uint64_t malloc_calls, calloc_calls, realloc_calls, free_calls, aligned_calls;
    uint64_t mutex_lock_calls, mutex_unlock_calls, mutex_lock_cycles;
    uint64_t clock_gettime_calls, time_calls, gettimeofday_calls;
    uint64_t socket_calls, connect_calls;
} m8v_obs_stats;
#ifdef M8V_NO_OBS
#include <string.h>
static inline void m8v_obs_init(void) {}
static inline void m8v_obs_reset(void) {}
static inline void m8v_obs_arm(int on) { (void)on; }
static inline int m8v_obs_armed(void) { return 0; }
static inline void m8v_obs_read(m8v_obs_stats *out) { if (out != NULL) memset(out, 0, sizeof(*out)); }
static inline int m8v_introspect_selftest(void) { return 1; }
#else
#ifdef __cplusplus
extern "C" {
#endif
void m8v_obs_init(void);
void m8v_obs_reset(void);
void m8v_obs_arm(int on);
int m8v_obs_armed(void);
void m8v_obs_read(m8v_obs_stats *out);
int m8v_introspect_selftest(void);
#ifdef __cplusplus
}
#endif
#endif
#endif

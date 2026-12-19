/* lv-MPS v1.11 fixed point: monotonic/wall clock and boot generation (M0.A1).
 *
 * Implements kernel/fixed_point.h clock contract:
 *   - lvmps_clock_mono() returns CLOCK_MONOTONIC nanoseconds tagged with the
 *     process boot generation; reads are lock-free, allocation-free and safe
 *     for concurrent use;
 *   - lvmps_clock_wall() returns CLOCK_REALTIME for display/audit only;
 *   - failure returns LV_E_INTERNAL and leaves *out unchanged;
 *   - the boot generation is non-zero, equals lvmps_boot_generation() and is
 *     derived from process-instance facts (realtime, monotonic, pid, address)
 *     so a restarted process (exec) obtains a different generation. A forked
 *     child inherits the parent generation because it shares the same
 *     monotonic clock basis and address space;
 *   - no heap allocation, no locks, no callbacks.
 */
#include "internal/fp/fp_internal.h"

#include <lvmps/kernel/fixed_point.h>

#include <stdatomic.h>
#include <time.h>
#include <unistd.h>

static _Atomic uint64_t fp_boot_generation_value = 0;

static uint64_t fp_boot_generation_init(void)
{
    struct timespec realtime;
    struct timespec monotonic;
    uint64_t fields[6];
    uint64_t candidate;
    uint64_t expected = 0;

    memset(&realtime, 0, sizeof(realtime));
    memset(&monotonic, 0, sizeof(monotonic));
    (void)clock_gettime(CLOCK_REALTIME, &realtime);
    (void)clock_gettime(CLOCK_MONOTONIC, &monotonic);

    fields[0] = (uint64_t)realtime.tv_sec;
    fields[1] = (uint64_t)realtime.tv_nsec;
    fields[2] = (uint64_t)monotonic.tv_sec;
    fields[3] = (uint64_t)monotonic.tv_nsec;
    fields[4] = (uint64_t)(uint32_t)getpid();
    fields[5] = (uint64_t)(uintptr_t)&fp_boot_generation_value;

    candidate = lvmps_fnv1a64(fields, sizeof(fields));
    if (candidate == 0) {
        candidate = 1;
    }
    if (atomic_compare_exchange_strong_explicit(&fp_boot_generation_value,
                                                &expected, candidate,
                                                memory_order_acq_rel,
                                                memory_order_acquire)) {
        return candidate;
    }
    return expected;
}

uint64_t lvmps_boot_generation(void)
{
    uint64_t value = atomic_load_explicit(&fp_boot_generation_value,
                                          memory_order_acquire);
    if (value != 0) {
        return value;
    }
    return fp_boot_generation_init();
}

lv_err lvmps_clock_mono(lv_mono_time *out)
{
    struct timespec ts;
    lv_mono_time result;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return LV_E_INTERNAL;
    }
    if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000L) {
        return LV_E_INTERNAL;
    }
    if ((uint64_t)ts.tv_sec >
        (UINT64_MAX - (uint64_t)ts.tv_nsec) / UINT64_C(1000000000)) {
        return LV_E_INTERNAL;
    }

    result.ns = (uint64_t)ts.tv_sec * UINT64_C(1000000000) +
                (uint64_t)ts.tv_nsec;
    result.boot_generation = lvmps_boot_generation();
    *out = result;
    return LV_OK;
}

lv_err lvmps_clock_wall(lv_wall_time *out)
{
    struct timespec ts;
    lv_wall_time result;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return LV_E_INTERNAL;
    }
    if (ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000L) {
        return LV_E_INTERNAL;
    }

    result.seconds = (int64_t)ts.tv_sec;
    result.nanos = (uint32_t)ts.tv_nsec;
    result.reserved = 0;
    *out = result;
    return LV_OK;
}

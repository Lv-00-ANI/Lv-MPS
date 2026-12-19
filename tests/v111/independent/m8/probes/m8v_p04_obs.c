/* M8-P04 independent probe (internal diagnostic surface, NOT public ABI):
 * observability default-off zero cost, counters, bounded trace, budget check,
 * snapshot no-allocation, disable again. Uses the independent LD_PRELOAD
 * interposer for allocation/lock/clock evidence. */
#define _GNU_SOURCE 1
#include "m8v_common.h"
#include "m8v_model.h"
#include "m8v_introspect.h"
#include "internal/diag/perf_internal.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int zero_obs(const m8v_obs_stats *s)
{
    return s->malloc_calls == 0u && s->calloc_calls == 0u && s->realloc_calls == 0u &&
           s->free_calls == 0u && s->aligned_calls == 0u &&
           s->mutex_lock_calls == 0u && s->mutex_unlock_calls == 0u &&
           s->clock_gettime_calls == 0u && s->time_calls == 0u && s->gettimeofday_calls == 0u;
}

static void note_all(uint64_t n)
{
    uint64_t i;
    for (i = 0; i < n; ++i) {
        lvmps_perf_note_admit();
        lvmps_perf_note_reject();
        lvmps_perf_note_fast_hook();
        lvmps_perf_note_slow(17u);
        lvmps_perf_note_meta(1u);
        lvmps_perf_note_task_record(1u);
        lvmps_perf_note_alloc(64u);
        lvmps_perf_note_syscall(1u);
        lvmps_perf_note_lock(1u);
        lvmps_perf_note_clock(1u);
        lvmps_perf_trace(LVMPS_PERF_EV_CUSTOM, 1u, i);
    }
}

int main(void)
{
    lvmps_perf_snapshot_t snap;
    lvmps_perf_budget bud;
    m8v_obs_stats obs;
    uint32_t viol = 0u;
    lv_err err;
    int i;

    m8v_probe = "M8-P04";
    m8v_case("P04.C00", "independent SHA-256 model self-check", m8v_sha256_self_check(), "FIPS vector matches", "self_check");
    if (!m8v_sha256_self_check()) return m8v_finish();
    m8v_case("P04.C01", "interposer self-test: explicit malloc/free/calloc/mutex/clock/time/gettimeofday are counted while armed (instrumentation effective)",
             m8v_introspect_selftest(), "all explicit calls counted", "m8v_introspect_selftest");
    if (!m8v_introspect_selftest()) return m8v_finish();

    memset(&snap, 0, sizeof(snap)); snap.struct_size = (uint32_t)sizeof(snap);
    err = lvmps_perf_configure(LVMPS_PERF_FLAG_NONE, NULL);
    m8v_case("P04.T01", "default configure(0) leaves flags=0, counters disabled, trace disabled",
             err == LV_OK && lvmps_perf_flags() == 0u && !lvmps_perf_counter_enabled() && !lvmps_perf_trace_enabled(),
             "LV_OK; flags=0; counter/trace disabled", "err=%s flags=%u", lvmps_err_name(err), lvmps_perf_flags());
    lvmps_perf_reset();
    note_all(100u);
    (void)lvmps_perf_snapshot(&snap);
    m8v_case("P04.T02", "with flags=0, 100 rounds of every note + trace record nothing (counters and trace all zero)",
             snap.counters.admits == 0u && snap.counters.rejects == 0u && snap.counters.fast_hooks == 0u &&
             snap.counters.meta_events == 0u && snap.counters.alloc_calls == 0u && snap.counters.alloc_bytes == 0u &&
             snap.counters.trace_events == 0u && snap.trace_count == 0u,
             "all snapshot counters zero", "admits=%llu meta=%llu alloc=%llu trace_events=%llu trace_count=%u",
             (unsigned long long)snap.counters.admits, (unsigned long long)snap.counters.meta_events,
             (unsigned long long)snap.counters.alloc_calls, (unsigned long long)snap.counters.trace_events, snap.trace_count);

    m8v_obs_reset(); m8v_obs_arm(1);
    note_all(1000u);
    (void)lvmps_perf_snapshot(&snap);
    (void)lvmps_perf_budget_get(&bud);
    (void)lvmps_perf_check(&viol);
    m8v_obs_arm(0); m8v_obs_read(&obs);
    m8v_case("P04.T03", "disabled note/trace/snapshot/budget calls make no malloc/calloc/realloc/free, no mutex lock/unlock and no clock_gettime call (1000 rounds)",
             zero_obs(&obs), "zero observed allocations/locks/clock calls",
             "malloc=%llu calloc=%llu realloc=%llu free=%llu lock=%llu unlock=%llu clock=%llu",
             (unsigned long long)obs.malloc_calls, (unsigned long long)obs.calloc_calls, (unsigned long long)obs.realloc_calls,
             (unsigned long long)obs.free_calls, (unsigned long long)obs.mutex_lock_calls, (unsigned long long)obs.mutex_unlock_calls,
             (unsigned long long)obs.clock_gettime_calls);

    /* enable counters */
    err = lvmps_perf_configure(LVMPS_PERF_FLAG_COUNTERS, NULL);
    lvmps_perf_reset();
    lvmps_perf_note_admit(); lvmps_perf_note_admit(); lvmps_perf_note_admit();
    lvmps_perf_note_reject(); lvmps_perf_note_reject();
    for (i = 0; i < 5; ++i) lvmps_perf_note_fast_hook();
    lvmps_perf_note_slow(100u); lvmps_perf_note_slow(300u);
    lvmps_perf_note_meta(7u); lvmps_perf_note_task_record(2u);
    lvmps_perf_note_alloc(128u); lvmps_perf_note_syscall(1u); lvmps_perf_note_lock(2u); lvmps_perf_note_clock(3u);
    lvmps_perf_trace(LVMPS_PERF_EV_ADMIT, 0u, 5u);
    memset(&snap, 0, sizeof(snap)); snap.struct_size = (uint32_t)sizeof(snap);
    (void)lvmps_perf_snapshot(&snap);
    m8v_case("P04.T04", "enabled COUNTERS: admits=3 rejects=2 fast_hooks=5 slow_calls=2 slow_ns=400 slow_max=300 meta=7 task_records=2 alloc_calls=1 alloc_bytes=128 syscalls=1 locks=2 clocks=3",
             err == LV_OK && snap.counters.admits == 3u && snap.counters.rejects == 2u &&
             snap.counters.fast_hooks == 5u && snap.counters.slow_calls == 2u && snap.counters.slow_ns == 400u &&
             snap.counters.slow_max_ns == 300u && snap.counters.meta_events == 7u &&
             snap.counters.task_records == 2u && snap.counters.alloc_calls == 1u && snap.counters.alloc_bytes == 128u &&
             snap.counters.syscalls == 1u && snap.counters.lock_calls == 2u && snap.counters.clock_calls == 3u,
             "exact counter values as noted", "admits=%llu rejects=%llu fast=%llu slow=%llu slow_ns=%llu max=%llu meta=%llu task=%llu alloc=%llu bytes=%llu sys=%llu lock=%llu clock=%llu",
             (unsigned long long)snap.counters.admits, (unsigned long long)snap.counters.rejects,
             (unsigned long long)snap.counters.fast_hooks, (unsigned long long)snap.counters.slow_calls,
             (unsigned long long)snap.counters.slow_ns, (unsigned long long)snap.counters.slow_max_ns,
             (unsigned long long)snap.counters.meta_events, (unsigned long long)snap.counters.task_records,
             (unsigned long long)snap.counters.alloc_calls, (unsigned long long)snap.counters.alloc_bytes,
             (unsigned long long)snap.counters.syscalls, (unsigned long long)snap.counters.lock_calls,
             (unsigned long long)snap.counters.clock_calls);
    m8v_case("P04.T05", "with only COUNTERS enabled (not TRACE), a trace call records no event and trace_count stays 0",
             snap.trace_count == 0u && snap.counters.trace_events == 0u, "trace_count=0", "trace_count=%u trace_events=%llu",
             snap.trace_count, (unsigned long long)snap.counters.trace_events);

    /* trace ring */
    err = lvmps_perf_configure((uint32_t)(LVMPS_PERF_FLAG_COUNTERS | LVMPS_PERF_FLAG_TRACE), NULL);
    lvmps_perf_reset();
    for (i = 0; i < 100; ++i) lvmps_perf_trace(LVMPS_PERF_EV_CUSTOM, (uint32_t)i, (uint64_t)i);
    memset(&snap, 0, sizeof(snap)); snap.struct_size = (uint32_t)sizeof(snap);
    (void)lvmps_perf_snapshot(&snap);
    m8v_case("P04.T06", "trace ring is bounded to LVMPS_PERF_TRACE_CAP=64: after 100 events trace_count=64, trace_dropped>=36, newest retained value=99, oldest retained value=36",
             snap.trace_count == LVMPS_PERF_TRACE_CAP && snap.counters.trace_dropped >= 36u &&
             snap.events[snap.trace_count - 1u].value == 99u && snap.events[0].value == 36u &&
             snap.events[0].seq < snap.events[snap.trace_count - 1u].seq,
             "64 retained, >=36 dropped, newest=99 oldest=36",
             "count=%u dropped=%llu first_value=%llu last_value=%llu", snap.trace_count,
             (unsigned long long)snap.counters.trace_dropped, (unsigned long long)snap.events[0].value,
             (unsigned long long)snap.events[snap.trace_count - 1u].value);

    /* snapshot no allocation */
    m8v_obs_reset(); m8v_obs_arm(1);
    for (i = 0; i < 500; ++i) { memset(&snap, 0, sizeof(snap)); snap.struct_size = (uint32_t)sizeof(snap); (void)lvmps_perf_snapshot(&snap); }
    m8v_obs_arm(0); m8v_obs_read(&obs);
    m8v_case("P04.T07", "500 snapshot calls with counters+trace enabled perform zero heap alloc/free, zero mutex lock/unlock and zero clock_gettime calls",
             zero_obs(&obs), "zero observed alloc/lock/clock calls",
             "malloc=%llu calloc=%llu free=%llu lock=%llu unlock=%llu clock=%llu",
             (unsigned long long)obs.malloc_calls, (unsigned long long)obs.calloc_calls, (unsigned long long)obs.free_calls,
             (unsigned long long)obs.mutex_lock_calls, (unsigned long long)obs.mutex_unlock_calls, (unsigned long long)obs.clock_gettime_calls);

    /* budget check */
    memset(&bud, 0, sizeof(bud)); bud.struct_size = (uint32_t)sizeof(bud);
    bud.max_alloc_calls = 0u; bud.max_alloc_bytes = 32u; bud.max_syscalls = 1u; bud.max_lock_calls = LVMPS_PERF_UNBOUNDED;
    bud.max_clock_calls = LVMPS_PERF_UNBOUNDED; bud.max_meta_events = 5u; bud.max_task_records = LVMPS_PERF_UNBOUNDED;
    bud.max_slow_calls = LVMPS_PERF_UNBOUNDED;
    err = lvmps_perf_configure(LVMPS_PERF_FLAG_COUNTERS, &bud);
    lvmps_perf_reset();
    lvmps_perf_note_alloc(64u); lvmps_perf_note_meta(6u); lvmps_perf_note_syscall(2u);
    memset(&snap, 0, sizeof(snap)); snap.struct_size = (uint32_t)sizeof(snap);
    (void)lvmps_perf_snapshot(&snap);
    viol = 0u; err = lvmps_perf_budget_check(&snap, &bud, &viol);
    m8v_case("P04.T08", "budget_check: alloc calls (1 > 0), alloc bytes (64 > 32), syscalls (2 > 1), meta events (6 > 5) set the corresponding violation bits; unbounded dimensions do not",
             err == LV_OK && (viol & LVMPS_PERF_VIOL_ALLOC_CALLS) != 0u && (viol & LVMPS_PERF_VIOL_ALLOC_BYTES) != 0u &&
             (viol & LVMPS_PERF_VIOL_SYSCALLS) != 0u && (viol & LVMPS_PERF_VIOL_META_EVENTS) != 0u &&
             (viol & (LVMPS_PERF_VIOL_LOCKS | LVMPS_PERF_VIOL_CLOCKS | LVMPS_PERF_VIOL_TASK_RECORDS | LVMPS_PERF_VIOL_SLOW_CALLS)) == 0u,
             "violations include ALLOC_CALLS|ALLOC_BYTES|SYSCALLS|META_EVENTS only", "err=%s violations=%#x", lvmps_err_name(err), viol);
    {
        lvmps_perf_snapshot_t snap2; uint32_t v2 = 0u;
        memset(&snap2, 0, sizeof(snap2)); snap2.struct_size = (uint32_t)sizeof(snap2);
        (void)lvmps_perf_snapshot(&snap2);
        m8v_case("P04.T09", "budget_check does not mutate counters or trace (snapshot before/after identical counters; check is pure observation)",
                 memcmp(&snap.counters, &snap2.counters, sizeof(snap.counters)) == 0 && memcmp(&snap.events, &snap2.events, sizeof(snap.events)) == 0,
                 "counters/events unchanged by budget_check", "admits=%llu meta=%llu",
                 (unsigned long long)snap2.counters.admits, (unsigned long long)snap2.counters.meta_events);
        bud.max_alloc_calls = LVMPS_PERF_UNBOUNDED; bud.max_alloc_bytes = LVMPS_PERF_UNBOUNDED;
        bud.max_syscalls = LVMPS_PERF_UNBOUNDED; bud.max_meta_events = LVMPS_PERF_UNBOUNDED;
        (void)lvmps_perf_budget_set(&bud);
        err = lvmps_perf_check(&v2);
        m8v_case("P04.T10", "with all-budget dimensions UNBOUNDED, lvmps_perf_check reports zero violations for the same counters",
                 err == LV_OK && v2 == 0u, "violations=0", "err=%s violations=%#x", lvmps_err_name(err), v2);
    }

    /* disable again: counters freeze, notes no longer recorded, obs still zero */
    err = lvmps_perf_configure(LVMPS_PERF_FLAG_NONE, NULL);
    {
        lvmps_perf_snapshot_t before, after;
        memset(&before, 0, sizeof(before)); before.struct_size = (uint32_t)sizeof(before);
        (void)lvmps_perf_snapshot(&before);
        m8v_obs_reset(); m8v_obs_arm(1);
        note_all(100u);
        memset(&after, 0, sizeof(after)); after.struct_size = (uint32_t)sizeof(after);
        (void)lvmps_perf_snapshot(&after);
        m8v_obs_arm(0); m8v_obs_read(&obs);
        m8v_case("P04.T11", "after configure(0): flags=0 and 100 more note/trace rounds leave all counters/trace identical (disable is effective)",
                 err == LV_OK && lvmps_perf_flags() == 0u && memcmp(&before.counters, &after.counters, sizeof(before.counters)) == 0 &&
                 before.trace_count == after.trace_count && memcmp(before.events, after.events, sizeof(before.events)) == 0,
                 "flags=0; counters/trace unchanged", "err=%s flags=%u trace %u->%u", lvmps_err_name(err), lvmps_perf_flags(), before.trace_count, after.trace_count);
        m8v_case("P04.T12", "while disabled, 100 more note rounds perform zero observed allocations/locks/clock_gettime calls",
                 zero_obs(&obs), "zero observed alloc/lock/clock calls",
                 "malloc=%llu lock=%llu clock=%llu", (unsigned long long)obs.malloc_calls,
                 (unsigned long long)obs.mutex_lock_calls, (unsigned long long)obs.clock_gettime_calls);
    }

    return m8v_finish();
}

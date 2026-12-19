/* lv-MPS v1.11 M8.B: optional hot-path/perf observation facility.
 *
 * Default state is disabled. Note functions are lock-free atomics over fixed
 * storage: no heap allocation, no mutex, no syscall, no queue. Trace uses a
 * bounded ring of LVMPS_PERF_TRACE_CAP slots with per-slot sequence numbers;
 * producing an event is optional and separately switchable. The facility
 * records only; it never changes a verdict, check, authorization or ticket.
 */
#include "internal/diag/perf_internal.h"

#include <stdatomic.h>
#include <string.h>

#ifndef LVMPS_PERF_DIAG_ENABLE
#define LVMPS_PERF_DIAG_ENABLE 1
#endif

#define LVMPS_PERF_COUNTER_BITS (LVMPS_PERF_FLAG_COUNTERS)
#define LVMPS_PERF_TRACE_BITS (LVMPS_PERF_FLAG_TRACE)

typedef struct lvmps_perf_counter_state {
    _Atomic(uint64_t) admits;
    _Atomic(uint64_t) rejects;
    _Atomic(uint64_t) fast_hooks;
    _Atomic(uint64_t) slow_calls;
    _Atomic(uint64_t) slow_ns;
    _Atomic(uint64_t) slow_max_ns;
    _Atomic(uint64_t) meta_events;
    _Atomic(uint64_t) task_records;
    _Atomic(uint64_t) alloc_calls;
    _Atomic(uint64_t) alloc_bytes;
    _Atomic(uint64_t) syscalls;
    _Atomic(uint64_t) lock_calls;
    _Atomic(uint64_t) clock_calls;
} lvmps_perf_counter_state;

typedef struct lvmps_perf_trace_slot {
    _Atomic(uint64_t) seq; /* 0 = empty; (seq<<1)|1 = writer busy; seq<<1 = valid */
    uint32_t kind;
    uint32_t detail;
    uint64_t value;
} lvmps_perf_trace_slot;

static _Atomic(uint32_t) g_perf_flags = 0u;
static lvmps_perf_counter_state g_perf_counters;
static lvmps_perf_trace_slot g_perf_trace[LVMPS_PERF_TRACE_CAP];
static _Atomic(uint64_t) g_perf_trace_next = 0u;
static _Atomic(uint64_t) g_perf_trace_failed = 0u;
/* Budget is configured at a quiescent phase boundary; check reads a copy. */
static lvmps_perf_budget g_perf_budget;

static bool perf_flags_valid(uint32_t flags)
{
    return (flags & ~(uint32_t)LVMPS_PERF_FLAG_MASK) == 0u;
}

static bool perf_budget_valid(const lvmps_perf_budget *budget)
{
    return budget != NULL &&
           budget->struct_size == (uint32_t)sizeof(*budget) &&
           budget->reserved == 0u;
}

static uint64_t perf_atomic_get(const _Atomic(uint64_t) *p)
{
    return atomic_load_explicit(p, memory_order_relaxed);
}

static void perf_atomic_clear(_Atomic(uint64_t) *p)
{
    atomic_store_explicit(p, 0u, memory_order_relaxed);
}

static inline bool perf_counters_on(void)
{
#if LVMPS_PERF_DIAG_ENABLE
    return (atomic_load_explicit(&g_perf_flags, memory_order_relaxed) &
            (uint32_t)LVMPS_PERF_COUNTER_BITS) != 0u;
#else
    return false;
#endif
}

static inline bool perf_trace_on(void)
{
#if LVMPS_PERF_DIAG_ENABLE
    return (atomic_load_explicit(&g_perf_flags, memory_order_relaxed) &
            (uint32_t)LVMPS_PERF_TRACE_BITS) != 0u;
#else
    return false;
#endif
}

static void perf_add(_Atomic(uint64_t) *p, uint64_t n)
{
    if (n == 0u) {
        return;
    }
    (void)atomic_fetch_add_explicit(p, n, memory_order_relaxed);
}

lv_err lvmps_perf_configure(uint32_t flags, const lvmps_perf_budget *budget)
{
    if (!perf_flags_valid(flags)) {
        return LV_E_INTERNAL;
    }
    if (budget != NULL) {
        if (!perf_budget_valid(budget)) {
            return LV_E_INTERNAL;
        }
        g_perf_budget = *budget;
    }
    atomic_store_explicit(&g_perf_flags, flags, memory_order_release);
    return LV_OK;
}

uint32_t lvmps_perf_flags(void)
{
    return atomic_load_explicit(&g_perf_flags, memory_order_acquire);
}

bool lvmps_perf_counter_enabled(void)
{
    return perf_counters_on();
}

bool lvmps_perf_trace_enabled(void)
{
    return perf_trace_on();
}

lv_err lvmps_perf_budget_set(const lvmps_perf_budget *budget)
{
    if (!perf_budget_valid(budget)) {
        return LV_E_INTERNAL;
    }
    g_perf_budget = *budget;
    return LV_OK;
}

lv_err lvmps_perf_budget_get(lvmps_perf_budget *out)
{
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    if (g_perf_budget.struct_size == 0u) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        return LV_E_NOT_READY;
    }
    *out = g_perf_budget;
    return LV_OK;
}

void lvmps_perf_reset(void)
{
    uint32_t i;

    perf_atomic_clear(&g_perf_counters.admits);
    perf_atomic_clear(&g_perf_counters.rejects);
    perf_atomic_clear(&g_perf_counters.fast_hooks);
    perf_atomic_clear(&g_perf_counters.slow_calls);
    perf_atomic_clear(&g_perf_counters.slow_ns);
    perf_atomic_clear(&g_perf_counters.slow_max_ns);
    perf_atomic_clear(&g_perf_counters.meta_events);
    perf_atomic_clear(&g_perf_counters.task_records);
    perf_atomic_clear(&g_perf_counters.alloc_calls);
    perf_atomic_clear(&g_perf_counters.alloc_bytes);
    perf_atomic_clear(&g_perf_counters.syscalls);
    perf_atomic_clear(&g_perf_counters.lock_calls);
    perf_atomic_clear(&g_perf_counters.clock_calls);
    atomic_store_explicit(&g_perf_trace_next, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_perf_trace_failed, 0u, memory_order_relaxed);
    for (i = 0u; i < (uint32_t)LVMPS_PERF_TRACE_CAP; ++i) {
        atomic_store_explicit(&g_perf_trace[i].seq, 0u, memory_order_relaxed);
        g_perf_trace[i].kind = 0u;
        g_perf_trace[i].detail = 0u;
        g_perf_trace[i].value = 0u;
    }
}

void lvmps_perf_note_admit(void)
{
    if (!perf_counters_on()) { return; }
    perf_add(&g_perf_counters.admits, 1u);
}

void lvmps_perf_note_reject(void)
{
    if (!perf_counters_on()) { return; }
    perf_add(&g_perf_counters.rejects, 1u);
}

void lvmps_perf_note_fast_hook(void)
{
    if (!perf_counters_on()) { return; }
    perf_add(&g_perf_counters.fast_hooks, 1u);
}

void lvmps_perf_note_slow(uint64_t elapsed_ns)
{
    uint64_t prev;
    if (!perf_counters_on()) { return; }
    perf_add(&g_perf_counters.slow_calls, 1u);
    perf_add(&g_perf_counters.slow_ns, elapsed_ns);
    prev = atomic_load_explicit(&g_perf_counters.slow_max_ns,
                                memory_order_relaxed);
    while (elapsed_ns > prev &&
           !atomic_compare_exchange_weak_explicit(
               &g_perf_counters.slow_max_ns, &prev, elapsed_ns,
               memory_order_relaxed, memory_order_relaxed)) {
        /* retry with updated prev */
    }
}

void lvmps_perf_note_meta(uint64_t count)
{
    if (!perf_counters_on()) { return; }
    perf_add(&g_perf_counters.meta_events, count);
}

void lvmps_perf_note_task_record(uint64_t count)
{
    if (!perf_counters_on()) { return; }
    perf_add(&g_perf_counters.task_records, count);
}

void lvmps_perf_note_alloc(uint64_t bytes)
{
    if (!perf_counters_on()) { return; }
    perf_add(&g_perf_counters.alloc_calls, 1u);
    perf_add(&g_perf_counters.alloc_bytes, bytes);
}

void lvmps_perf_note_syscall(uint64_t count)
{
    if (!perf_counters_on()) { return; }
    perf_add(&g_perf_counters.syscalls, count);
}

void lvmps_perf_note_lock(uint64_t count)
{
    if (!perf_counters_on()) { return; }
    perf_add(&g_perf_counters.lock_calls, count);
}

void lvmps_perf_note_clock(uint64_t count)
{
    if (!perf_counters_on()) { return; }
    perf_add(&g_perf_counters.clock_calls, count);
}

void lvmps_perf_trace(uint32_t kind, uint32_t detail, uint64_t value)
{
    uint64_t n;
    uint64_t seq;
    lvmps_perf_trace_slot *slot;
    uint32_t attempts;

    if (!perf_trace_on()) {
        return;
    }
    n = atomic_fetch_add_explicit(&g_perf_trace_next, 1u,
                                  memory_order_relaxed);
    seq = n + 1u;
    slot = &g_perf_trace[n % (uint64_t)LVMPS_PERF_TRACE_CAP];
    for (attempts = 0u; attempts < 8u; ++attempts) {
        uint64_t cur = atomic_load_explicit(&slot->seq, memory_order_acquire);
        uint64_t token;
        if ((cur & 1u) != 0u) {
            continue;
        }
        token = (seq << 1) | 1u;
        if (atomic_compare_exchange_weak_explicit(&slot->seq, &cur, token,
                                                  memory_order_acq_rel,
                                                  memory_order_acquire)) {
            slot->kind = kind;
            slot->detail = detail;
            slot->value = value;
            atomic_store_explicit(&slot->seq, seq << 1, memory_order_release);
            return;
        }
    }
    (void)atomic_fetch_add_explicit(&g_perf_trace_failed, 1u,
                                    memory_order_relaxed);
}

lv_err lvmps_perf_snapshot(lvmps_perf_snapshot_t *out)
{
    uint64_t total;
    uint64_t failed;
    uint32_t i;
    uint32_t count = 0u;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = atomic_load_explicit(&g_perf_flags, memory_order_acquire);
    out->counters.admits = perf_atomic_get(&g_perf_counters.admits);
    out->counters.rejects = perf_atomic_get(&g_perf_counters.rejects);
    out->counters.fast_hooks = perf_atomic_get(&g_perf_counters.fast_hooks);
    out->counters.slow_calls = perf_atomic_get(&g_perf_counters.slow_calls);
    out->counters.slow_ns = perf_atomic_get(&g_perf_counters.slow_ns);
    out->counters.slow_max_ns = perf_atomic_get(&g_perf_counters.slow_max_ns);
    out->counters.meta_events = perf_atomic_get(&g_perf_counters.meta_events);
    out->counters.task_records = perf_atomic_get(&g_perf_counters.task_records);
    out->counters.alloc_calls = perf_atomic_get(&g_perf_counters.alloc_calls);
    out->counters.alloc_bytes = perf_atomic_get(&g_perf_counters.alloc_bytes);
    out->counters.syscalls = perf_atomic_get(&g_perf_counters.syscalls);
    out->counters.lock_calls = perf_atomic_get(&g_perf_counters.lock_calls);
    out->counters.clock_calls = perf_atomic_get(&g_perf_counters.clock_calls);
    total = atomic_load_explicit(&g_perf_trace_next, memory_order_acquire);
    failed = atomic_load_explicit(&g_perf_trace_failed, memory_order_acquire);
    for (i = 0u; i < (uint32_t)LVMPS_PERF_TRACE_CAP; ++i) {
        uint64_t v1 = atomic_load_explicit(&g_perf_trace[i].seq,
                                           memory_order_acquire);
        uint64_t seq;
        uint32_t kind;
        uint32_t detail;
        uint64_t value;
        uint32_t pos;
        if (v1 == 0u || (v1 & 1u) != 0u) {
            continue;
        }
        seq = v1 >> 1;
        if (seq == 0u) {
            continue;
        }
        kind = g_perf_trace[i].kind;
        detail = g_perf_trace[i].detail;
        value = g_perf_trace[i].value;
        if (atomic_load_explicit(&g_perf_trace[i].seq,
                                 memory_order_acquire) != v1) {
            continue;
        }
        /* insertion by ascending sequence (fixed array, no allocation) */
        pos = count;
        while (pos > 0u && out->events[pos - 1u].seq > seq) {
            out->events[pos] = out->events[pos - 1u];
            pos--;
        }
        out->events[pos].seq = seq;
        out->events[pos].kind = kind;
        out->events[pos].detail = detail;
        out->events[pos].value = value;
        count++;
    }
    out->trace_count = count;
    out->trace_capacity = (uint32_t)LVMPS_PERF_TRACE_CAP;
    out->counters.trace_events = total;
    out->counters.trace_dropped =
        (total > (uint64_t)LVMPS_PERF_TRACE_CAP
             ? total - (uint64_t)LVMPS_PERF_TRACE_CAP
             : 0u) +
        failed;
    return LV_OK;
}

static uint32_t perf_violation(uint64_t value, uint64_t limit, uint32_t bit)
{
    if (limit == LVMPS_PERF_UNBOUNDED) {
        return 0u;
    }
    return value > limit ? bit : 0u;
}

lv_err lvmps_perf_budget_check(const lvmps_perf_snapshot_t *snap,
                               const lvmps_perf_budget *budget,
                               uint32_t *out_violations)
{
    uint32_t violations = 0u;

    if (snap == NULL || budget == NULL || out_violations == NULL) {
        return LV_E_INTERNAL;
    }
    if (snap->struct_size != (uint32_t)sizeof(*snap) ||
        !perf_budget_valid(budget)) {
        return LV_E_INTERNAL;
    }
    violations |= perf_violation(snap->counters.alloc_calls,
                                 budget->max_alloc_calls,
                                 LVMPS_PERF_VIOL_ALLOC_CALLS);
    violations |= perf_violation(snap->counters.alloc_bytes,
                                 budget->max_alloc_bytes,
                                 LVMPS_PERF_VIOL_ALLOC_BYTES);
    violations |= perf_violation(snap->counters.syscalls,
                                 budget->max_syscalls,
                                 LVMPS_PERF_VIOL_SYSCALLS);
    violations |= perf_violation(snap->counters.lock_calls,
                                 budget->max_lock_calls,
                                 LVMPS_PERF_VIOL_LOCKS);
    violations |= perf_violation(snap->counters.clock_calls,
                                 budget->max_clock_calls,
                                 LVMPS_PERF_VIOL_CLOCKS);
    violations |= perf_violation(snap->counters.meta_events,
                                 budget->max_meta_events,
                                 LVMPS_PERF_VIOL_META_EVENTS);
    violations |= perf_violation(snap->counters.task_records,
                                 budget->max_task_records,
                                 LVMPS_PERF_VIOL_TASK_RECORDS);
    violations |= perf_violation(snap->counters.slow_calls,
                                 budget->max_slow_calls,
                                 LVMPS_PERF_VIOL_SLOW_CALLS);
    *out_violations = violations;
    return LV_OK;
}

lv_err lvmps_perf_check(uint32_t *out_violations)
{
    lvmps_perf_snapshot_t snap;
    lv_err err;

    if (out_violations == NULL) {
        return LV_E_INTERNAL;
    }
    if (g_perf_budget.struct_size != (uint32_t)sizeof(g_perf_budget)) {
        return LV_E_NOT_READY;
    }
    memset(&snap, 0, sizeof(snap));
    snap.struct_size = (uint32_t)sizeof(snap);
    err = lvmps_perf_snapshot(&snap);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_perf_budget_check(&snap, &g_perf_budget, out_violations);
}

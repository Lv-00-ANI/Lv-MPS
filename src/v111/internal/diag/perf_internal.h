/* lv-MPS v1.11 internal header: optional hot-path budget observation (M8.B).
 *
 * INTERNAL surface only; not part of include/lvmps and not a frozen public
 * ABI. The facility is default-disabled. When disabled every note function
 * performs one relaxed atomic flag load and returns; no allocation, no lock,
 * no syscall, no queue operation. When enabled the note functions still use
 * only lock-free atomic updates over fixed storage. Trace is an optional
 * bounded ring (LVMPS_PERF_TRACE_CAP slots) and is separately switchable.
 *
 * The facility only records observations; it never changes a gate verdict,
 * type check or authorization decision. Binding is the caller's duty: the
 * perf harness feeds the counters from externally observed events.
 */
#ifndef LVMPS_INTERNAL_DIAG_PERF_H
#define LVMPS_INTERNAL_DIAG_PERF_H

#include <lvmps/common.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_PERF_DIAG_STRUCT_VERSION 1u
#define LVMPS_PERF_TRACE_CAP 64u
#define LVMPS_PERF_UNBOUNDED UINT64_C(0xFFFFFFFFFFFFFFFF)

/* configure() flags. 0 (the default) disables every observation. */
enum {
    LVMPS_PERF_FLAG_NONE = 0u,
    LVMPS_PERF_FLAG_COUNTERS = 1u << 0,
    LVMPS_PERF_FLAG_TRACE = 1u << 1,
    LVMPS_PERF_FLAG_MASK = 3u
};

/* Budget violation bits returned by lvmps_perf_budget_check(). */
enum {
    LVMPS_PERF_VIOL_ALLOC_CALLS = 1u << 0,
    LVMPS_PERF_VIOL_ALLOC_BYTES = 1u << 1,
    LVMPS_PERF_VIOL_SYSCALLS = 1u << 2,
    LVMPS_PERF_VIOL_LOCKS = 1u << 3,
    LVMPS_PERF_VIOL_CLOCKS = 1u << 4,
    LVMPS_PERF_VIOL_META_EVENTS = 1u << 5,
    LVMPS_PERF_VIOL_TASK_RECORDS = 1u << 6,
    LVMPS_PERF_VIOL_SLOW_CALLS = 1u << 7,
    LVMPS_PERF_VIOL_MASK = 0xFFu
};

/* Trace event kinds (diagnostic only; not part of any decision). */
enum {
    LVMPS_PERF_EV_NONE = 0u,
    LVMPS_PERF_EV_ADMIT = 1u,
    LVMPS_PERF_EV_REJECT = 2u,
    LVMPS_PERF_EV_FAST_HOOK = 3u,
    LVMPS_PERF_EV_SLOW = 4u,
    LVMPS_PERF_EV_META = 5u,
    LVMPS_PERF_EV_TASK_RECORD = 6u,
    LVMPS_PERF_EV_ALLOC = 7u,
    LVMPS_PERF_EV_SYSCALL = 8u,
    LVMPS_PERF_EV_LOCK = 9u,
    LVMPS_PERF_EV_CLOCK = 10u,
    LVMPS_PERF_EV_CUSTOM = 11u
};

typedef struct lvmps_perf_budget {
    uint32_t struct_size;
    uint32_t reserved;
    uint64_t max_alloc_calls;
    uint64_t max_alloc_bytes;
    uint64_t max_syscalls;
    uint64_t max_lock_calls;
    uint64_t max_clock_calls;
    uint64_t max_meta_events;
    uint64_t max_task_records;
    uint64_t max_slow_calls;
} lvmps_perf_budget;

typedef struct lvmps_perf_counters {
    uint64_t admits;
    uint64_t rejects;
    uint64_t fast_hooks;
    uint64_t slow_calls;
    uint64_t slow_ns;
    uint64_t slow_max_ns;
    uint64_t meta_events;
    uint64_t task_records;
    uint64_t alloc_calls;
    uint64_t alloc_bytes;
    uint64_t syscalls;
    uint64_t lock_calls;
    uint64_t clock_calls;
    uint64_t trace_events;
    uint64_t trace_dropped;
} lvmps_perf_counters;

typedef struct lvmps_perf_event {
    uint64_t seq;
    uint32_t kind;
    uint32_t detail;
    uint64_t value;
} lvmps_perf_event;

typedef struct lvmps_perf_snapshot_t {
    uint32_t struct_size;
    uint32_t flags;
    lvmps_perf_counters counters;
    uint32_t trace_count;
    uint32_t trace_capacity;
    lvmps_perf_event events[LVMPS_PERF_TRACE_CAP];
} lvmps_perf_snapshot_t;

/* Configure observation flags and (optional) budget. struct_size of budget
 * must be sizeof(lvmps_perf_budget); a NULL budget keeps the previous one.
 * Must be called with no concurrent note producers (phase boundary). */
lv_err lvmps_perf_configure(uint32_t flags, const lvmps_perf_budget *budget);
uint32_t lvmps_perf_flags(void);
bool lvmps_perf_counter_enabled(void);
bool lvmps_perf_trace_enabled(void);

/* Budget set/get. max_* == LVMPS_PERF_UNBOUNDED means unconstrained. */
lv_err lvmps_perf_budget_set(const lvmps_perf_budget *budget);
lv_err lvmps_perf_budget_get(lvmps_perf_budget *out);

/* Clear all counters and the trace ring (phase boundary; flags unchanged). */
void lvmps_perf_reset(void);

/* Note functions: safe to call with the facility disabled (no-op). */
void lvmps_perf_note_admit(void);
void lvmps_perf_note_reject(void);
void lvmps_perf_note_fast_hook(void);
void lvmps_perf_note_slow(uint64_t elapsed_ns);
void lvmps_perf_note_meta(uint64_t count);
void lvmps_perf_note_task_record(uint64_t count);
void lvmps_perf_note_alloc(uint64_t bytes);
void lvmps_perf_note_syscall(uint64_t count);
void lvmps_perf_note_lock(uint64_t count);
void lvmps_perf_note_clock(uint64_t count);

/* Append a trace event when LVMPS_PERF_FLAG_TRACE is active. Bounded ring:
 * the newest LVMPS_PERF_TRACE_CAP events are retained; older ones dropped. */
void lvmps_perf_trace(uint32_t kind, uint32_t detail, uint64_t value);

/* Copy a consistent-enough point-in-time snapshot (fixed storage, no alloc).
 * out->struct_size may be 0 or sizeof(*out). */
lv_err lvmps_perf_snapshot(lvmps_perf_snapshot_t *out);

/* Compare a snapshot against a budget; *out_violations is a bitmask of
 * LVMPS_PERF_VIOL_*. No state or verdict changes. */
lv_err lvmps_perf_budget_check(const lvmps_perf_snapshot_t *snap,
                               const lvmps_perf_budget *budget,
                               uint32_t *out_violations);

/* Snapshot + compare against the configured budget. */
lv_err lvmps_perf_check(uint32_t *out_violations);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_DIAG_PERF_H */

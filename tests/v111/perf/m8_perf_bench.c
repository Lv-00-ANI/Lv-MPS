/* lv-MPS v1.11 M8.B perf harness: gate / type / auth fast path, slow path,
 * N vs 10N meta-domain increment, and observation (alloc/lock/clock) runs.
 *
 * Latency binary: built without M8_OBSERVER / --wrap, measures per-op wall
 * latency via clock_gettime(CLOCK_MONOTONIC) around the real public API call.
 * Observation binary: built with -DM8_OBSERVER and --wrap malloc/... /
 * pthread_mutex_lock/unlock/clock_gettime; wrappers feed lvmps_perf_note_*
 * while the harness arms the observation window. The observation binary's
 * latency is not reported as the latency result.
 *
 * FROZEN GATE LIMIT (measured finding, not a harness choice): lvmps_gate_finish
 * turns a slot into a persistent tombstone (state 2) and gate admit never
 * reuses tombstones; max_tickets therefore bounds TOTAL admissions per gate
 * instance and the admitted ticket scan grows with used slots. To measure a
 * bounded steady state, each batch creates a fresh real gate/host instance
 * with max_tickets = BENCH_BATCH_OPS (64) and executes at most 64 admissions.
 * Batch setup/teardown is outside the measured window and outside observer
 * counters. A single-instance long-run scenario is provided separately to
 * expose the tombstone/scan growth.
 *
 * Real components: host fixed point, CellCore, fault log, gate, type system,
 * base checkers/types root, CIC decider + judge, kernel auth service, and a
 * real user fast checker registered through the frozen public ops.
 */
#include "unit/m1_type_test_util.h"
#include "internal/diag/perf_internal.h"
#include "internal/auth/auth_internal.h"

#include <fcntl.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#ifdef M8_OBSERVER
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
void m8_obs_begin(void);
void m8_obs_end(bench_obs_local *out);
#else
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
#endif

#define BENCH_REALM UINT64_C(0x4D384245)
#define BENCH_DOMAIN UINT64_C(0x4D384245)
#define BENCH_BASE_ARENA (8u * 1024u * 1024u)
#define BENCH_HANDLE_CAP 256u
#define BENCH_CELL_CAP 64u
#define BENCH_MAX_TICKETS 64u
#define BENCH_MAX_HOOKS 8u
#define BENCH_FAULT_SLOT_BYTES 400u
#define BENCH_BATCH_OPS 64u
static uint32_t g_batch_ops = BENCH_BATCH_OPS;

static uint64_t mono_ns(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static uint64_t read_rss_kb(void)
{
    int fd;
    char buf[128];
    ssize_t n;
    uint64_t resident = 0u;
    char *p;

    fd = open("/proc/self/statm", O_RDONLY);
    if (fd < 0) {
        return 0u;
    }
    n = read(fd, buf, sizeof(buf) - 1u);
    (void)close(fd);
    if (n <= 0) {
        return 0u;
    }
    buf[n] = '\0';
    p = buf;
    while (*p != '\0' && *p != ' ') { p++; }
    if (*p == ' ') { p++; }
    resident = strtoull(p, NULL, 10);
    return resident * 4u;
}

static uint64_t peak_rss_kb(void)
{
    struct rusage ru;
    memset(&ru, 0, sizeof(ru));
    if (getrusage(RUSAGE_SELF, &ru) != 0) {
        return 0u;
    }
    return (uint64_t)ru.ru_maxrss;
}

/* ------------------------------------------------------------ quantiles */

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static uint64_t quantile_ns(const uint64_t *sorted, size_t n, double p)
{
    double exact;
    size_t rank;
    if (n == 0u) { return 0u; }
    exact = p * (double)n;
    rank = (size_t)exact;
    if ((double)rank < exact) { rank++; }
    if (rank == 0u) { rank = 1u; }
    if (rank > n) { rank = n; }
    return sorted[rank - 1u];
}

typedef struct latency_stats {
    uint64_t p50, p90, p95, p99, p999, max, min;
    double mean;
    size_t samples;
} latency_stats;

static void compute_latency(uint64_t *samples, size_t n, latency_stats *out)
{
    size_t i;
    double sum = 0.0;
    memset(out, 0, sizeof(*out));
    out->samples = n;
    if (n == 0u) { return; }
    qsort(samples, n, sizeof(uint64_t), cmp_u64);
    for (i = 0u; i < n; ++i) { sum += (double)samples[i]; }
    out->p50 = quantile_ns(samples, n, 0.50);
    out->p90 = quantile_ns(samples, n, 0.90);
    out->p95 = quantile_ns(samples, n, 0.95);
    out->p99 = quantile_ns(samples, n, 0.99);
    out->p999 = quantile_ns(samples, n, 0.999);
    out->max = samples[n - 1u];
    out->min = samples[0];
    out->mean = sum / (double)n;
}

/* --------------------------------------------------------- shared ops */

typedef lv_err (*loop_op_fn)(void *ctx);

typedef struct loop_ctx {
    lv_gate *gate;
    lv_gate_request *req;
    uint64_t target_calls;
    uint64_t target_effects;
    lv_diag diag;
    lv_err last_err;
    lv_reason last_reason;
    lv_kernel_auth_ops *auth_ops;
    lv_cell_id change_task;
    lv_gate_versions *change_versions;
    uint64_t change_count;
} loop_ctx;

static lv_err bench_target(void *ctx, const lv_ticket *ticket,
                           const lv_gate_request *request,
                           lv_finish_report *report)
{
    uint64_t *calls = (uint64_t *)ctx;
    (void)ticket; (void)request;
    (*calls)++;
    report->outcome = (uint32_t)LV_FINISH_PERFORMED;
    report->target_status = LV_OK;
    return LV_OK;
}

static lv_err op_invoke(void *ctx)
{
    loop_ctx *x = (loop_ctx *)ctx;
    lv_finish_report rep;
    lv_err err;
    memset(&rep, 0, sizeof(rep));
    lvmps_diag_clear(&x->diag);
    err = lvmps_gate_op_id(x->gate, &x->req->op);
    if (err == LV_OK) {
        err = lvmps_gate_invoke(x->gate, x->req, bench_target,
                                &x->target_calls, &rep, &x->diag);
        if (rep.outcome == (uint32_t)LV_FINISH_PERFORMED) {
            x->target_effects++;
        }
    }
    x->last_err = err;
    x->last_reason = x->diag.reason;
    return err;
}

static lv_err op_change_rebind(void *ctx)
{
    loop_ctx *x = (loop_ctx *)ctx;
    lv_auth_binding_record in;
    lv_auth_binding_record out;
    lv_err err;
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    in.struct_size = (uint32_t)sizeof(in);
    in.kind = (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT;
    in.task = x->change_task;
    in.policy_version = 1u;
    in.binding_gen = x->change_versions->binding_gen;
    in.task_gen = x->change_versions->task_gen;
    lvmps_diag_clear(&x->diag);
    err = x->auth_ops->bind(x->auth_ops->ctx, &in, &out, &x->diag);
    if (err == LV_OK) {
        x->change_versions->auth_version = out.auth_version;
        err = lvmps_gate_set_versions(x->gate, &x->change_task,
                                      x->change_versions, &x->diag);
        if (err == LV_OK) {
            x->change_count++;
        }
    }
    x->last_err = err;
    x->last_reason = x->diag.reason;
    return err;
}

static lv_err op_timer_overhead(void *ctx)
{
    loop_ctx *x = (loop_ctx *)ctx;
    x->last_err = LV_OK;
    x->last_reason = LV_REASON_NONE;
    return LV_OK;
}

/* --------------------------------------------------------- case types */

typedef struct bench_case bench_case;
struct bench_case {
    loop_ctx loop;
    lv_err (*setup)(bench_case *c);
    void (*teardown)(bench_case *c);
    loop_op_fn op;
    lv_gate *gate;
    int gate_admissions;
};

typedef struct measurements {
    uint64_t ops;
    uint64_t ok_ops;
    uint64_t failed_ops;
    lv_err first_err;
    lv_reason first_reason;
    uint64_t first_fail_index;
    uint64_t wall_ns;
} measurements;

static void print_json_common(const char *name, uint64_t iters, uint32_t repeats,
                              int observe, int trace, uint64_t control_meta)
{
    printf("{\"tool\":\"m8_perf_bench\",\"scenario\":\"%s\",", name);
    printf("\"observer\":%s,", observe ? "true" : "false");
    printf("\"iters\":%" PRIu64 ",\"repeats\":%u,\"trace\":%s,",
           iters, repeats, trace ? "true" : "false");
    printf("\"control_meta\":%" PRIu64, control_meta);
}

static void print_gate_stats(const lv_gate_stats *st, int available)
{
    if (!available) {
        printf(",\"gate_stats\":null");
        return;
    }
    printf(",\"gate_stats\":{\"admitted\":%" PRIu64
           ",\"rejected\":%" PRIu64 ",\"finished\":%" PRIu64
           ",\"callbacks_invoked\":%" PRIu64 ",\"slow_hook_calls\":%" PRIu64
           ",\"fault_emit_failures\":%" PRIu64 ",\"in_flight\":%" PRIu64
           ",\"reserved_units\":%" PRIu64 "}",
           st->admitted, st->rejected, st->finished, st->callbacks_invoked,
           st->slow_hook_calls, st->fault_emit_failures, st->in_flight,
           st->reserved_units);
}

static int check_op(bench_case *c, loop_op_fn op, lv_err expect_err,
                    int expect_reason, measurements *m, uint64_t index,
                    int record_first)
{
    lv_err e = op(&c->loop);
    int good = (e == expect_err) &&
               (expect_reason < 0 || (int)c->loop.last_reason == expect_reason);
    m->ops++;
    if (good) {
        m->ok_ops++;
    } else {
        m->failed_ops++;
        if (record_first && m->failed_ops == 1u) {
            m->first_err = e;
            m->first_reason = c->loop.last_reason;
            m->first_fail_index = index;
        }
    }
    return good;
}

static int measure_batched(const char *name, uint64_t iters, uint32_t repeats,
                           int observe, int trace, uint64_t control_meta,
                           bench_case *c, lv_err expect_err, int expect_reason)
{
    uint64_t total_ops = observe ? iters : iters * (uint64_t)repeats;
    uint64_t done = 0u;
    measurements m;
    uint64_t rss_before = read_rss_kb();
    int warm_batches = 2;
    int b;
    lv_gate_stats agg;
    int have_gate = 0;
    memset(&m, 0, sizeof(m));
    memset(&agg, 0, sizeof(agg));
    m.first_err = LV_OK;
    m.first_reason = LV_REASON_NONE;

    lvmps_perf_configure(0u, NULL);

    /* Warmup batches (not measured, observer disarmed, diag disabled). */
    for (b = 0; b < warm_batches; ++b) {
        uint64_t i;
        uint64_t n = total_ops < (uint64_t)g_batch_ops ? total_ops : (uint64_t)g_batch_ops;
        lv_err err = c->setup(c);
        if (err != LV_OK) {
            fprintf(stderr, "[%s] warmup setup err=%s\n", name, lvmps_err_name(err));
            return 2;
        }
        for (i = 0u; i < n; ++i) {
            if (!check_op(c, c->op, expect_err, expect_reason, &m, 0u, 0)) {
                fprintf(stderr, "[%s] warmup unexpected err=%s reason=%d\n", name,
                        lvmps_err_name(c->loop.last_err), (int)c->loop.last_reason);
                c->teardown(c);
                return 2;
            }
        }
        c->teardown(c);
    }
    m.ops = 0u;
    m.ok_ops = 0u;
    m.failed_ops = 0u;
    m.first_err = LV_OK;
    m.first_reason = LV_REASON_NONE;
    m.first_fail_index = 0u;
    c->loop.target_calls = 0u;
    c->loop.target_effects = 0u;
    c->loop.change_count = 0u;

#ifdef M8_OBSERVER
    if (observe) {
        lvmps_perf_budget zero_budget;
        lvmps_perf_budget match_budget;
        lvmps_perf_snapshot_t snap;
        bench_obs_local tot_local;
        uint32_t zero_violations = 0u;
        uint32_t match_violations = 0u;
        uint64_t wall = 0u;
        uint32_t flags;
        lv_err err;

        memset(&tot_local, 0, sizeof(tot_local));
        memset(&zero_budget, 0, sizeof(zero_budget));
        zero_budget.struct_size = (uint32_t)sizeof(zero_budget);
        flags = (uint32_t)LVMPS_PERF_FLAG_COUNTERS |
                (trace ? (uint32_t)LVMPS_PERF_FLAG_TRACE : 0u);
        err = lvmps_perf_configure(flags, &zero_budget);
        if (err != LV_OK) { fprintf(stderr, "configure failed\n"); return 2; }
        lvmps_perf_reset();
        while (done < total_ops) {
            uint64_t n = total_ops - done;
            uint64_t i;
            uint64_t t0, t1;
            bench_obs_local loc;
            lv_gate_stats st;
            if (n > (uint64_t)g_batch_ops) { n = (uint64_t)g_batch_ops; }
            err = c->setup(c);
            if (err != LV_OK) {
                fprintf(stderr, "[%s] setup err=%s\n", name, lvmps_err_name(err));
                return 2;
            }
            t0 = mono_ns();
            m8_obs_begin();
            for (i = 0u; i < n; ++i) {
                lv_err e;
                int good;
                e = c->op(&c->loop);
                good = (e == expect_err) &&
                       (expect_reason < 0 ||
                        (int)c->loop.last_reason == expect_reason);
                m.ops++;
                if (good) { m.ok_ops++; }
                else {
                    m.failed_ops++;
                    if (m.failed_ops == 1u) {
                        m.first_err = e;
                        m.first_reason = c->loop.last_reason;
                        m.first_fail_index = done + i;
                    }
                }
                if (c->gate_admissions) {
                    if (e == LV_OK) { lvmps_perf_note_admit(); }
                    else { lvmps_perf_note_reject(); }
                } else if (!good) {
                    lvmps_perf_note_reject();
                }
                if (trace) {
                    lvmps_perf_trace((uint32_t)(e == LV_OK ? LVMPS_PERF_EV_ADMIT
                                                           : LVMPS_PERF_EV_REJECT),
                                     0u, (uint64_t)(uint32_t)e);
                }
            }
            m8_obs_end(&loc);
            t1 = mono_ns();
            wall += t1 - t0;
            tot_local.free_calls += loc.free_calls;
            tot_local.lock_acquire_ns += loc.lock_acquire_ns;
            if (loc.lock_max_acquire_ns > tot_local.lock_max_acquire_ns) {
                tot_local.lock_max_acquire_ns = loc.lock_max_acquire_ns;
            }
            tot_local.locked_wait_calls += loc.locked_wait_calls;
            tot_local.malloc_calls += loc.malloc_calls;
            tot_local.calloc_calls += loc.calloc_calls;
            tot_local.realloc_calls += loc.realloc_calls;
            tot_local.aligned_calls += loc.aligned_calls;
            tot_local.strdup_calls += loc.strdup_calls;
            if (c->gate != NULL && lvmps_gate_stats(c->gate, &st) == LV_OK) {
                agg.admitted += st.admitted;
                agg.rejected += st.rejected;
                agg.finished += st.finished;
                agg.callbacks_invoked += st.callbacks_invoked;
                agg.slow_hook_calls += st.slow_hook_calls;
                agg.fault_emit_failures += st.fault_emit_failures;
                agg.in_flight += st.in_flight;
                agg.reserved_units += st.reserved_units;
                have_gate = 1;
            }
            c->teardown(c);
            done += n;
        }
        if (control_meta != 0u) {
            lvmps_perf_note_meta(control_meta);
        }
        memset(&snap, 0, sizeof(snap));
        snap.struct_size = (uint32_t)sizeof(snap);
        err = lvmps_perf_snapshot(&snap);
        if (err != LV_OK) { fprintf(stderr, "snapshot failed\n"); return 2; }
        err = lvmps_perf_budget_check(&snap, &zero_budget, &zero_violations);
        if (err != LV_OK) { fprintf(stderr, "budget check failed\n"); return 2; }
        match_budget = zero_budget;
        match_budget.max_alloc_calls = snap.counters.alloc_calls;
        match_budget.max_alloc_bytes = snap.counters.alloc_bytes;
        match_budget.max_syscalls = snap.counters.syscalls;
        match_budget.max_lock_calls = snap.counters.lock_calls;
        match_budget.max_clock_calls = snap.counters.clock_calls;
        match_budget.max_meta_events = snap.counters.meta_events;
        match_budget.max_task_records = snap.counters.task_records;
        match_budget.max_slow_calls = snap.counters.slow_calls;
        err = lvmps_perf_budget_check(&snap, &match_budget, &match_violations);
        if (err != LV_OK) { fprintf(stderr, "match budget check failed\n"); return 2; }
        m.wall_ns = wall;
        print_json_common(name, iters, repeats, 1, trace, control_meta);
        printf(",\"ops\":%" PRIu64 ",\"ok_ops\":%" PRIu64
               ",\"failed_ops\":%" PRIu64 ",\"first_err\":\"%s\"",
               m.ops, m.ok_ops, m.failed_ops, lvmps_err_name(m.first_err));
        printf(",\"first_reason\":\"%s\"", lvmps_reason_name(m.first_reason));
        printf(",\"first_fail_index\":%" PRIu64, m.first_fail_index);
        printf(",\"wall_ns\":%" PRIu64 ",\"rss_before_kb\":%" PRIu64
               ",\"rss_after_kb\":%" PRIu64 ",\"peak_rss_kb\":%" PRIu64,
               m.wall_ns, rss_before, read_rss_kb(), peak_rss_kb());
        printf(",\"target_calls\":%" PRIu64 ",\"target_effects\":%" PRIu64,
               c->loop.target_calls, c->loop.target_effects);
        printf(",\"obs\":{\"alloc_calls\":%" PRIu64
               ",\"alloc_bytes\":%" PRIu64 ",\"free_calls\":%" PRIu64
               ",\"lock_calls\":%" PRIu64 ",\"lock_acquire_ns\":%" PRIu64
               ",\"lock_max_acquire_ns\":%" PRIu64
               ",\"clock_calls\":%" PRIu64 ",\"syscalls\":%" PRIu64
               ",\"fast_hooks\":%" PRIu64 ",\"slow_calls\":%" PRIu64
               ",\"slow_ns\":%" PRIu64 ",\"slow_max_ns\":%" PRIu64
               ",\"meta_events\":%" PRIu64 ",\"task_records\":%" PRIu64
               ",\"admits\":%" PRIu64 ",\"rejects\":%" PRIu64
               ",\"trace_events\":%" PRIu64 ",\"trace_dropped\":%" PRIu64,
               snap.counters.alloc_calls, snap.counters.alloc_bytes,
               tot_local.free_calls, snap.counters.lock_calls,
               tot_local.lock_acquire_ns, tot_local.lock_max_acquire_ns,
               snap.counters.clock_calls, snap.counters.syscalls,
               snap.counters.fast_hooks, snap.counters.slow_calls,
               snap.counters.slow_ns, snap.counters.slow_max_ns,
               snap.counters.meta_events, snap.counters.task_records,
               snap.counters.admits, snap.counters.rejects,
               snap.counters.trace_events, snap.counters.trace_dropped);
        printf(",\"trace_count\":%u,\"trace_capacity\":%u",
               snap.trace_count, snap.trace_capacity);
        printf(",\"zero_budget_violations\":%u,\"match_budget_violations\":%u",
               zero_violations, match_violations);
        printf(",\"locked_wait_calls\":%" PRIu64 "}",
               tot_local.locked_wait_calls);
        print_gate_stats(&agg, have_gate);
        printf("}\n");
        fflush(stdout);
        return m.failed_ops == 0u ? 0 : 1;
    }
#endif
    if (observe) {
        fprintf(stderr, "observe requires the M8_OBSERVER build\n");
        return 2;
    }

    if ((uint64_t)(size_t)total_ops != total_ops ||
        total_ops > (uint64_t)(SIZE_MAX / sizeof(uint64_t))) {
        fprintf(stderr, "sample count overflow\n");
        return 2;
    }
    {
        size_t total = (size_t)total_ops;
        uint64_t *samples = (uint64_t *)malloc(total * sizeof(uint64_t));
        latency_stats ls;
        size_t k = 0u;
        if (samples == NULL) {
            fprintf(stderr, "sample allocation failed\n");
            return 2;
        }
        while (done < total_ops) {
            uint64_t n = total_ops - done;
            uint64_t i;
            lv_err err;
            if (n > (uint64_t)g_batch_ops) { n = (uint64_t)g_batch_ops; }
            err = c->setup(c);
            if (err != LV_OK) {
                fprintf(stderr, "[%s] setup err=%s\n", name, lvmps_err_name(err));
                free(samples);
                return 2;
            }
            for (i = 0u; i < n; ++i) {
                uint64_t t0 = mono_ns();
                lv_err e = c->op(&c->loop);
                uint64_t t1 = mono_ns();
                int good = (e == expect_err) &&
                           (expect_reason < 0 ||
                            (int)c->loop.last_reason == expect_reason);
                samples[k++] = t1 - t0;
                m.ops++;
                if (good) { m.ok_ops++; }
                else {
                    m.failed_ops++;
                    if (m.failed_ops == 1u) {
                        m.first_err = e;
                        m.first_reason = c->loop.last_reason;
                        m.first_fail_index = done + i;
                    }
                }
            }
            {
                lv_gate_stats st;
                if (c->gate != NULL && lvmps_gate_stats(c->gate, &st) == LV_OK) {
                    agg.admitted += st.admitted;
                    agg.rejected += st.rejected;
                    agg.finished += st.finished;
                    agg.callbacks_invoked += st.callbacks_invoked;
                    agg.slow_hook_calls += st.slow_hook_calls;
                    agg.fault_emit_failures += st.fault_emit_failures;
                    agg.in_flight += st.in_flight;
                    agg.reserved_units += st.reserved_units;
                    have_gate = 1;
                }
            }
            c->teardown(c);
            done += n;
        }
        compute_latency(samples, total, &ls);
        print_json_common(name, iters, repeats, 0, 0, 0u);
        printf(",\"ops\":%" PRIu64 ",\"ok_ops\":%" PRIu64
               ",\"failed_ops\":%" PRIu64 ",\"first_err\":\"%s\"",
               m.ops, m.ok_ops, m.failed_ops, lvmps_err_name(m.first_err));
        printf(",\"first_reason\":\"%s\"", lvmps_reason_name(m.first_reason));
        printf(",\"first_fail_index\":%" PRIu64, m.first_fail_index);
        printf(",\"rss_before_kb\":%" PRIu64 ",\"rss_after_kb\":%" PRIu64
               ",\"peak_rss_kb\":%" PRIu64,
               rss_before, read_rss_kb(), peak_rss_kb());
        printf(",\"latency_ns\":{\"p50\":%" PRIu64 ",\"p90\":%" PRIu64
               ",\"p95\":%" PRIu64 ",\"p99\":%" PRIu64
               ",\"p999\":%" PRIu64 ",\"max\":%" PRIu64
               ",\"min\":%" PRIu64 ",\"mean\":%.3f,\"samples\":%zu}",
               ls.p50, ls.p90, ls.p95, ls.p99, ls.p999, ls.max, ls.min,
               ls.mean, ls.samples);
        printf(",\"target_calls\":%" PRIu64 ",\"target_effects\":%" PRIu64,
               c->loop.target_calls, c->loop.target_effects);
        if (c->loop.auth_ops != NULL) {
            printf(",\"change_count\":%" PRIu64, c->loop.change_count);
        }
        {
            lvmps_perf_snapshot_t snap;
            memset(&snap, 0, sizeof(snap));
            snap.struct_size = (uint32_t)sizeof(snap);
            (void)lvmps_perf_snapshot(&snap);
            printf(",\"diag_disabled_snapshot\":{\"admits\":%" PRIu64
                   ",\"fast_hooks\":%" PRIu64 ",\"alloc_calls\":%" PRIu64
                   ",\"slow_calls\":%" PRIu64 ",\"meta_events\":%" PRIu64
                   ",\"trace_events\":%" PRIu64 "}",
                   snap.counters.admits, snap.counters.fast_hooks,
                   snap.counters.alloc_calls, snap.counters.slow_calls,
                   snap.counters.meta_events, snap.counters.trace_events);
        }
        print_gate_stats(&agg, have_gate);
        printf("}\n");
        fflush(stdout);
        free(samples);
        return m.failed_ops == 0u ? 0 : 1;
    }
}

/* ----------------------------------------------------------- mini env */

typedef struct mini_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_kernel_plugin_env env;
    void *auth_state;
    lv_kernel_auth_ops *auth_ops;
} mini_env;

static void mini_stop(mini_env *e)
{
    if (e->auth_state != NULL) {
        (void)lvmps_auth_service_destroy(e->auth_state);
        e->auth_state = NULL;
        e->auth_ops = NULL;
    }
    if (e->arena_mem != NULL) {
        free(e->arena_mem);
        e->arena_mem = NULL;
    }
}

static lv_err mini_start(mini_env *e, uint32_t required_hooks, uint32_t gate_flags,
                         uint32_t fault_capacity, uint32_t max_tickets,
                         int create_auth)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    size_t arena_bytes;
    lv_err err;
    memset(e, 0, sizeof(*e));
    if (fault_capacity < 16u) { fault_capacity = 16u; }
    arena_bytes = BENCH_BASE_ARENA + (size_t)fault_capacity * BENCH_FAULT_SLOT_BYTES +
                  (size_t)max_tickets * 512u;
    e->arena_mem = aligned_alloc(64u, arena_bytes);
    if (e->arena_mem == NULL) { return LV_E_ARENA_FULL; }
    err = lvmps_arena_create(e->arena_mem, arena_bytes, &e->arena);
    if (err != LV_OK) { return err; }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = BENCH_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = BENCH_HANDLE_CAP;
    err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
    if (err != LV_OK) { return err; }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = BENCH_REALM;
    ccfg.max_cells = BENCH_CELL_CAP;
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) { return err; }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = fault_capacity;
    fcfg.reserved = fault_capacity >= 8u ? 4u : 0u;
    err = lvmps_fault_log_create(e->arena, &fcfg, &e->faults);
    if (err != LV_OK) { return err; }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = BENCH_DOMAIN;
    gcfg.max_hooks = BENCH_MAX_HOOKS;
    gcfg.max_tickets = max_tickets;
    gcfg.required_hook_kinds = required_hooks;
    gcfg.flags = gate_flags;
    err = lvmps_gate_create(&gcfg, &e->gate);
    if (err != LV_OK) { return err; }
    memset(&e->env, 0, sizeof(e->env));
    e->env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    e->env.struct_size = (uint32_t)sizeof(e->env);
    e->env.arena = e->arena;
    e->env.handles = e->handles;
    e->env.cells = e->cells;
    e->env.gate = e->gate;
    e->env.faults = e->faults;
    if (create_auth) {
        err = lvmps_auth_service_create(&e->env, &e->auth_state, &e->auth_ops);
        if (err != LV_OK) { return err; }
    }
    return LV_OK;
}

static lv_err bench_auth_bind(lv_kernel_auth_ops *ops, const lv_cell_id *task,
                              lv_gate_versions *vers, lv_diag *diag)
{
    lv_auth_binding_record in;
    lv_auth_binding_record out;
    lv_err err;
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    in.struct_size = (uint32_t)sizeof(in);
    in.kind = (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT;
    in.task = *task;
    in.policy_version = 1u;
    in.binding_gen = vers->binding_gen;
    in.task_gen = vers->task_gen;
    err = ops->bind(ops->ctx, &in, &out, diag);
    if (err == LV_OK) {
        vers->auth_version = out.auth_version;
    }
    return err;
}

static lv_err mini_prepare(mini_env *e, uint32_t tag, int bind_auth,
                           lv_cell_id *task, lv_gate_versions *vers,
                           lv_gate_request *req)
{
    lv_cell_spec spec;
    lv_handle_spec hspec;
    lv_handle target;
    lv_mono_time now;
    lv_diag diag;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.quota_units = UINT64_C(1000000000);
    spec.max_inflight = 8u;
    err = lvmps_cell_core_add(e->cells, &spec, task);
    if (err != LV_OK) { return err; }
    err = lvmps_cell_core_transition(e->cells, task, (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) { err = lvmps_cell_core_transition(e->cells, task, (uint32_t)LV_CELL_READY); }
    if (err == LV_OK) { err = lvmps_cell_core_transition(e->cells, task, (uint32_t)LV_CELL_RUNNING); }
    if (err != LV_OK) { return err; }
    memset(vers, 0, sizeof(*vers));
    vers->view_epoch = 1u;
    vers->service_gen = 1u;
    vers->binding_gen = 1u;
    vers->task_gen = 1u;
    vers->type_version = 1u;
    memset(&diag, 0, sizeof(diag));
    err = lvmps_gate_set_versions(e->gate, task, vers, &diag);
    if (err != LV_OK) { return err; }
    if (bind_auth) {
        if (e->auth_ops == NULL) { return LV_E_NOT_READY; }
        err = bench_auth_bind(e->auth_ops, task, vers, &diag);
        if (err != LV_OK) { return err; }
        err = lvmps_gate_set_versions(e->gate, task, vers, &diag);
        if (err != LV_OK) { return err; }
    }
    memset(&hspec, 0, sizeof(hspec));
    hspec.owner = *task;
    hspec.type = tag;
    hspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    err = lvmps_handle_issue(e->handles, &hspec, &target);
    if (err != LV_OK) { return err; }
    memset(req, 0, sizeof(*req));
    err = lvmps_gate_op_id(e->gate, &req->op);
    if (err != LV_OK) { return err; }
    err = lvmps_clock_mono(&now);
    if (err != LV_OK) { return err; }
    req->actor = *task;
    req->target = target;
    req->target_type = tag;
    req->mode = (uint32_t)LV_MODE_RESTRICTED;
    req->effect_kind = (uint32_t)LV_EFFECT_NONE;
    req->reserved_units = 0u;
    req->versions = *vers;
    req->deadline.ns = now.ns + UINT64_C(3600000000000);
    req->deadline.boot_generation = now.boot_generation;
    req->disposal_ref = 0u;
    req->flags = 0u;
    req->reserved = 0u;
    return LV_OK;
}

/* ---------------------------------------------------- checker / slow hook */

static lv_err bench_checker_legal(void *ctx, const lv_checker_query *q,
                                  lv_verdict *out)
{
    (void)ctx; (void)q;
    lvmps_perf_note_fast_hook();
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

typedef struct slow_ctx {
    uint64_t calls;
    uint64_t sleep_ns;
    int do_alloc;
} slow_ctx;

static lv_err bench_slow_hook(void *ctx, const lv_gate_request *request,
                              lv_hook_decision *out)
{
    slow_ctx *s = (slow_ctx *)ctx;
    struct timespec t0;
    struct timespec t1;
    struct timespec nap;
    uint64_t elapsed;
    (void)request;
    s->calls++;
    if (s->do_alloc != 0) {
        void *p = malloc(64u);
        if (p != NULL) {
            memset(p, 0x5a, 64u);
            free(p);
        }
    }
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
    nap.tv_sec = 0;
    nap.tv_nsec = (long)s->sleep_ns;
    (void)nanosleep(&nap, NULL);
    (void)clock_gettime(CLOCK_MONOTONIC, &t1);
    elapsed = (uint64_t)(t1.tv_sec - t0.tv_sec) * UINT64_C(1000000000) +
              (uint64_t)(t1.tv_nsec - t0.tv_nsec);
    lvmps_perf_note_slow(elapsed);
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

static lv_err mini_add_slow_hook(mini_env *e, slow_ctx *sctx)
{
    lv_gate_hook h;
    lv_diag diag;
    memset(&h, 0, sizeof(h));
    h.api_version = LVMPS_GATE_HOOK_API_VERSION;
    h.kind = (uint32_t)LV_GATE_HOOK_CHECK;
    h.path_class = (uint32_t)LV_HOOK_PATH_SLOW;
    h.flags = 0u;
    h.id = "m8.perf.slow";
    h.id_hash = lvmps_fnv1a64(h.id, strlen(h.id));
    h.version = 1u;
    h.ctx = sctx;
    h.evaluate = bench_slow_hook;
    lvmps_diag_clear(&diag);
    return lvmps_gate_add_hook(e->gate, &h, &diag);
}

/* ---------------------------------------------------------- mini cases */

typedef struct mini_case {
    bench_case base;
    mini_env env;
    lv_cell_id task;
    lv_gate_versions vers;
    lv_gate_request req;
    slow_ctx slow;
    uint32_t tag;
    int with_auth;
    int bind_auth;
    int slow_hook;
    int is_change;
    uint32_t required_hooks;
    uint32_t gate_flags;
    uint32_t fault_capacity;
    uint32_t max_tickets;
} mini_case;

static lv_err mini_case_setup(bench_case *b)
{
    mini_case *mc = (mini_case *)b;
    lv_err err;
    memset(&mc->slow, 0, sizeof(mc->slow));
    mc->slow.sleep_ns = UINT64_C(100000);
    mc->slow.do_alloc = 1;
    err = mini_start(&mc->env, mc->required_hooks, mc->gate_flags,
                     mc->fault_capacity, mc->max_tickets, mc->with_auth);
    if (err != LV_OK) { return err; }
    if (mc->slow_hook) {
        err = mini_add_slow_hook(&mc->env, &mc->slow);
        if (err != LV_OK) { return err; }
    }
    err = mini_prepare(&mc->env, mc->tag, mc->bind_auth, &mc->task,
                       &mc->vers, &mc->req);
    if (err != LV_OK) { return err; }
    b->loop.gate = mc->env.gate;
    b->loop.req = &mc->req;
    b->gate = mc->env.gate;
    b->gate_admissions = mc->is_change ? 0 : 1;
    if (mc->is_change) {
        b->loop.auth_ops = mc->env.auth_ops;
        b->loop.change_task = mc->task;
        b->loop.change_versions = &mc->vers;
        b->op = op_change_rebind;
    } else {
        b->op = op_invoke;
    }
    return LV_OK;
}

static void mini_case_teardown(bench_case *b)
{
    mini_case *mc = (mini_case *)b;
    mini_stop(&mc->env);
    b->gate = NULL;
}

static void mini_case_init(mini_case *mc, uint32_t tag, int with_auth,
                           int bind_auth, int slow_hook, uint32_t required_hooks,
                           uint32_t gate_flags, int is_change)
{
    memset(mc, 0, sizeof(*mc));
    mc->base.setup = mini_case_setup;
    mc->base.teardown = mini_case_teardown;
    mc->tag = tag;
    mc->with_auth = with_auth;
    mc->bind_auth = bind_auth;
    mc->slow_hook = slow_hook;
    mc->required_hooks = required_hooks;
    mc->gate_flags = gate_flags;
    mc->is_change = is_change;
    mc->fault_capacity = 256u;
    mc->max_tickets = g_batch_ops;
}

/* ---------------------------------------------------------- type case */

typedef struct type_case {
    bench_case base;
    m1ty_env env;
    void *auth_state;
    lv_kernel_auth_ops *auth_ops;
    lv_cell_id task_cell;
    lv_gate_versions vers;
    lv_gate_request req;
    int with_auth;
} type_case;

static lv_err type_case_setup(bench_case *b)
{
    type_case *tc = (type_case *)b;
    m1ty_obs checker_obs;
    m1ty_pair legal;
    m1ty_task task;
    lv_handle target;
    lv_handle_spec hspec;
    lv_mono_time now;
    lv_err err;
    memset(&checker_obs, 0, sizeof(checker_obs));
    tc->auth_state = NULL;
    tc->auth_ops = NULL;
    err = m1ty_env_start(&tc->env, 1, 1);
    if (err != LV_OK) { return err; }
    if (tc->with_auth) {
        err = lvmps_auth_service_create(&tc->env.env, &tc->auth_state, &tc->auth_ops);
        if (err != LV_OK) { return err; }
    }
    err = m1ty_add_pair(&tc->env, UINT64_C(0x3500), 0x3500u, "m8perf",
                        bench_checker_legal, &checker_obs, &legal);
    if (err == LV_OK) {
        err = m1ty_make_task(&tc->env, UINT64_C(1000000000), 8u, 1u, &task);
    }
    if (err != LV_OK) { return err; }
    tc->task_cell = task.cell;
    tc->vers = task.versions;
    if (tc->with_auth) {
        lv_diag d;
        memset(&d, 0, sizeof(d));
        err = bench_auth_bind(tc->auth_ops, &tc->task_cell, &tc->vers, &d);
        if (err == LV_OK) {
            err = lvmps_gate_set_versions(tc->env.gate, &tc->task_cell,
                                          &tc->vers, &d);
        }
        if (err != LV_OK) { return err; }
    }
    memset(&hspec, 0, sizeof(hspec));
    hspec.owner = tc->task_cell;
    hspec.type = 0x3500u;
    hspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    err = lvmps_handle_issue(tc->env.handles, &hspec, &target);
    if (err != LV_OK) { return err; }
    memset(&tc->req, 0, sizeof(tc->req));
    err = lvmps_gate_op_id(tc->env.gate, &tc->req.op);
    if (err == LV_OK) { err = lvmps_clock_mono(&now); }
    if (err != LV_OK) { return err; }
    tc->req.actor = tc->task_cell;
    tc->req.target = target;
    tc->req.target_type = 0x3500u;
    tc->req.mode = (uint32_t)LV_MODE_RESTRICTED;
    tc->req.effect_kind = (uint32_t)LV_EFFECT_NONE;
    tc->req.reserved_units = 0u;
    tc->req.versions = tc->vers;
    tc->req.deadline.ns = now.ns + UINT64_C(3600000000000);
    tc->req.deadline.boot_generation = now.boot_generation;
    tc->req.disposal_ref = 0u;
    tc->req.flags = 0u;
    tc->req.reserved = 0u;
    b->loop.gate = tc->env.gate;
    b->loop.req = &tc->req;
    b->gate = tc->env.gate;
    b->op = op_invoke;
    b->gate_admissions = 1;
    return LV_OK;
}

static void type_case_teardown(bench_case *b)
{
    type_case *tc = (type_case *)b;
    if (tc->auth_state != NULL) {
        (void)lvmps_auth_service_destroy(tc->auth_state);
        tc->auth_state = NULL;
        tc->auth_ops = NULL;
    }
    m1ty_env_stop(&tc->env);
    b->gate = NULL;
}

static void type_case_init(type_case *tc, int with_auth)
{
    memset(tc, 0, sizeof(*tc));
    tc->base.setup = type_case_setup;
    tc->base.teardown = type_case_teardown;
    tc->with_auth = with_auth;
}

/* ---------------------------------------------------------- timer case */

static lv_err timer_setup(bench_case *b)
{
    b->gate = NULL;
    b->op = op_timer_overhead;
    b->gate_admissions = 0;
    return LV_OK;
}

static void timer_teardown(bench_case *b)
{
    (void)b;
}

/* ------------------------------------------------------------- CLI */

static void usage(void)
{
    fprintf(stderr, "usage: m8_perf_bench --scenario NAME [--iters N] "
            "[--repeats R] [--observe] [--trace] [--control-meta K] "
            "[--batch-ops B]\n");
    fprintf(stderr, "scenarios: gate_only gate_type gate_auth gate_type_auth "
            "auth_missing slow strict_hot_slow change_rebind timer_overhead\n");
}

int main(int argc, char **argv)
{
    const char *scenario = NULL;
    uint64_t iters = 8192u;
    uint32_t repeats = 4u;
    int observe = 0;
    int trace = 0;
    uint64_t control_meta = 0u;
    int i;
    int rc;
    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--scenario") == 0 && i + 1 < argc) {
            scenario = argv[++i];
        } else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
            iters = strtoull(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--repeats") == 0 && i + 1 < argc) {
            repeats = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--observe") == 0) {
            observe = 1;
        } else if (strcmp(argv[i], "--trace") == 0) {
            trace = 1;
        } else if (strcmp(argv[i], "--control-meta") == 0 && i + 1 < argc) {
            control_meta = strtoull(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--batch-ops") == 0 && i + 1 < argc) {
            g_batch_ops = (uint32_t)strtoul(argv[++i], NULL, 10);
            if (g_batch_ops == 0u) { usage(); return 2; }
        } else {
            usage();
            return 2;
        }
    }
    if (scenario == NULL || iters == 0u || repeats == 0u) {
        usage();
        return 2;
    }
#ifdef M8_OBSERVER
    if (!(strcmp(scenario, "timer_overhead") == 0) && !observe) {
        fprintf(stderr, "the observer build must be run with --observe\n");
        return 2;
    }
#else
    if (observe) {
        fprintf(stderr, "--observe needs the M8_OBSERVER build\n");
        return 2;
    }
#endif
    if (strcmp(scenario, "timer_overhead") == 0) {
        bench_case b;
        memset(&b, 0, sizeof(b));
        b.setup = timer_setup;
        b.teardown = timer_teardown;
        b.op = op_timer_overhead;
        if (observe) {
            fprintf(stderr, "timer_overhead has no observation mode\n");
            return 2;
        }
        rc = measure_batched(scenario, iters, repeats, 0, 0, 0u, &b, LV_OK, -1);
    } else if (strcmp(scenario, "gate_only") == 0) {
        mini_case mc;
        mini_case_init(&mc, 0x4100u, 0, 0, 0, 0u, 0u, 0);
        rc = measure_batched(scenario, iters, repeats, observe, trace,
                             control_meta, &mc.base, LV_OK, -1);
    } else if (strcmp(scenario, "gate_auth") == 0) {
        mini_case mc;
        mini_case_init(&mc, 0x4100u, 1, 1, 0,
                       (uint32_t)LV_GATE_REQUIRE_AUTH, 0u, 0);
        rc = measure_batched(scenario, iters, repeats, observe, trace,
                             control_meta, &mc.base, LV_OK, -1);
    } else if (strcmp(scenario, "auth_missing") == 0) {
        mini_case mc;
        mini_case_init(&mc, 0x4100u, 1, 0, 0,
                       (uint32_t)LV_GATE_REQUIRE_AUTH, 0u, 0);
        rc = measure_batched(scenario, iters, repeats, observe, trace,
                             control_meta, &mc.base, LV_E_UNJUDGED,
                             (int)LV_REASON_AUTH_MISSING);
    } else if (strcmp(scenario, "slow") == 0) {
        mini_case mc;
        mini_case_init(&mc, 0x4100u, 0, 0, 1,
                       (uint32_t)LV_GATE_REQUIRE_CHECK, 0u, 0);
        rc = measure_batched(scenario, iters, repeats, observe, trace,
                             control_meta, &mc.base, LV_OK, -1);
    } else if (strcmp(scenario, "strict_hot_slow") == 0) {
        mini_case mc;
        mini_case_init(&mc, 0x4100u, 0, 0, 1,
                       (uint32_t)LV_GATE_REQUIRE_CHECK,
                       (uint32_t)LV_GATE_FLAG_STRICT_HOT, 0);
        rc = measure_batched(scenario, iters, repeats, observe, trace,
                             control_meta, &mc.base, LV_E_NOT_READY,
                             (int)LV_REASON_SLOW_PATH_DISALLOWED);
    } else if (strcmp(scenario, "change_rebind") == 0) {
        mini_case mc;
        mini_case_init(&mc, 0x4200u, 1, 0, 0, 0u, 0u, 1);
        rc = measure_batched(scenario, iters, repeats, observe, trace,
                             control_meta, &mc.base, LV_OK, -1);
    } else if (strcmp(scenario, "gate_type") == 0) {
        type_case tc;
        if (g_batch_ops > BENCH_MAX_TICKETS) { fprintf(stderr, "type scenarios need --batch-ops <= 64\n"); return 2; }
        type_case_init(&tc, 0);
        rc = measure_batched(scenario, iters, repeats, observe, trace,
                             control_meta, &tc.base, LV_OK, -1);
    } else if (strcmp(scenario, "gate_type_auth") == 0) {
        type_case tc;
        if (g_batch_ops > BENCH_MAX_TICKETS) { fprintf(stderr, "type scenarios need --batch-ops <= 64\n"); return 2; }
        type_case_init(&tc, 1);
        rc = measure_batched(scenario, iters, repeats, observe, trace,
                             control_meta, &tc.base, LV_OK, -1);
    } else {
        fprintf(stderr, "unknown scenario: %s\n", scenario);
        return 2;
    }
    return rc;
}

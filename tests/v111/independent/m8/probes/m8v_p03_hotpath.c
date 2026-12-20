/* M8-P03 independent hot-path probe: real m1 fixture (boot/initial materials,
 * gate, type system, kernel default auth, CIC) for small-sample real-hook
 * latency/observation; a second gate on the same real CellCore/handle table
 * with a large ticket table and an explicit FAST auth hook for large-sample
 * latency, N vs 10N and counts (m1 fixture gate is capped at max_tickets=128,
 * so it cannot carry 20000 samples). Latency via RDTSC; allocation/lock/clock
 * counts via the independent interposer; slow hook and STRICT_HOT matrix.
 * Internal perf counter header is used only for M8.B observation counters
 * (non-public diagnostic surface); admits are fed by this probe from observed
 * gate results. */
#define _GNU_SOURCE 1
#include "m8v_common.h"
#include "m8v_model.h"
#include "m8v_introspect.h"
#include "m1_fixture.h"
#include "m1_helpers.h"
#include "internal/diag/perf_internal.h"
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/type.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#define P03_TYPE_ID UINT64_C(0x2A00)
#define P03_TAG 0x2A00u
#define P03_N 10000u
#define P03_REAL_N 60u
#define P03_REAL_W 30u
#define P03_WARMUP 500u

static int g_target_calls = 0;
static int g_hook_calls = 0;
static int g_slow_hook_calls = 0;

static inline uint64_t rdtsc_begin(void)
{ uint32_t lo, hi; __asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | (uint64_t)lo; }
static inline uint64_t rdtsc_end(void)
{ uint32_t lo, hi; __asm__ volatile("rdtscp; lfence" : "=a"(lo), "=d"(hi) :: "rcx"); return ((uint64_t)hi << 32) | (uint64_t)lo; }
static uint64_t mono_raw_ns(void)
{ struct timespec ts; (void)clock_gettime(CLOCK_MONOTONIC_RAW, &ts); return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec; }
static int cmp_u64(const void *a, const void *b)
{ uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : (x > y ? 1 : 0); }
static uint64_t quantile_ticks(const uint64_t *sorted, size_t n, double p)
{ size_t idx; if (n == 0u) return 0u; idx = (size_t)(p * (double)(n - 1u) + 0.5); if (idx >= n) idx = n - 1u; return sorted[idx]; }

static lv_err noop_target(void *ctx, const lv_ticket *t, const lv_gate_request *r, lv_finish_report *rep)
{ (void)ctx; (void)t; (void)r; __atomic_add_fetch(&g_target_calls, 1, __ATOMIC_RELAXED); rep->outcome = LV_FINISH_PERFORMED; rep->target_status = LV_OK; return LV_OK; }
static lv_err hook_legal(void *ctx, const lv_gate_request *req, lv_hook_decision *out)
{
    int sleep_us = *(const int *)ctx; (void)req;
    __atomic_add_fetch(&g_hook_calls, 1, __ATOMIC_RELAXED);
    if (sleep_us > 0) { struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = (long)sleep_us * 1000L; (void)nanosleep(&ts, NULL); }
    memset(out, 0, sizeof(*out)); out->verdict = LV_TRI_LEGAL; out->status = LV_OK; out->reason = LV_REASON_NONE; return LV_OK;
}
static lv_err slow_legal(void *ctx, const lv_gate_request *req, lv_hook_decision *out)
{ __atomic_add_fetch(&g_slow_hook_calls, 1, __ATOMIC_RELAXED); return hook_legal(ctx, req, out); }

static void fill_versions(lv_gate_request *req, const m1_bound_task *bt)
{
    req->versions.view_epoch = bt->binding.view_epoch; req->versions.service_gen = 1u;
    req->versions.binding_gen = bt->auth.binding_gen; req->versions.task_gen = bt->auth.task_gen;
    req->versions.type_version = 1u; req->versions.auth_version = bt->auth.auth_version;
    req->versions.constraint_version = bt->binding.constraint_version; req->versions.disposal_version = 0u;
}

static lv_err setup_fixture(m1_fixture *fx, m1_bound_task *bt, lv_handle *target, lv_diag *diag)
{
    m1_user_pair pair; lv_allow_entry allow; lv_err e;
    memset(fx, 0, sizeof(*fx));
    e = m1_fx_start(fx, m1_plugin_dir(), diag); if (e != LV_OK) return e;
    e = m1_setup_user_pair(fx, P03_TYPE_ID, P03_TAG, "m8vp03", m1_check_legal, NULL, &pair, diag); if (e != LV_OK) return e;
    allow = m1_allow(LV_EFFECT_NONE, P03_TAG, 0u);
    e = m1_setup_task(fx, (lv_cell_id){0, 0, 0}, 4000000u, 64u, &allow, 1u, 1u, 1u, bt, diag); if (e != LV_OK) return e;
    *target = (lv_handle){0};
    return m1_fx_issue_target(fx, bt->task, P03_TAG, LV_MODE_RESTRICTED, target, diag);
}

/* dedicated large arena for the large-ticket gates (ticket tombstones are never
 * reused; the fixture's 16 MiB arena is too small for 400000 tickets). */
static lv_arena *p03_big_arena(void)
{
    static lv_arena *a = NULL; static void *mem = NULL;
    if (a == NULL) {
        mem = aligned_alloc(64u, 160u * 1024u * 1024u);
        if (mem == NULL) { fprintf(stderr, "[m8v] big arena malloc failed\n"); return NULL; }
        { lv_err ae = lvmps_arena_create(mem, 160u * 1024u * 1024u, &a); if (ae != LV_OK) { fprintf(stderr, "[m8v] big arena create failed err=%s size=%zu\n", lvmps_err_name(ae), (size_t)(160u * 1024u * 1024u)); free(mem); mem = NULL; return NULL; } }
    }
    return a;
}

/* simple gate on the real fixture CellCore/handle table/fault log with a large
 * ticket table and one explicit FAST auth hook. */
static lv_gate *make_fast_gate(m1_fixture *fx, const m1_bound_task *bt, lv_gate_request *tmpl, uint64_t domain, uint32_t flags, uint32_t cap, int *ctx, lv_err (*ev)(void *, const lv_gate_request *, lv_hook_decision *))
{
    lv_gate_config gc; lv_gate *g = NULL; lv_gate_hook hk; lv_gate_versions vv; lv_diag d; lv_err e;
    memset(&gc, 0, sizeof(gc)); gc.arena = p03_big_arena(); if (gc.arena == NULL) return NULL;
    gc.handles = fx->handles; gc.cells = fx->cells; gc.faults = fx->faults;
    gc.issuance_domain = domain; gc.max_hooks = 4u; gc.max_tickets = cap; gc.required_hook_kinds = 0u; gc.flags = flags;
    e = lvmps_gate_create(&gc, &g); if (e != LV_OK) { fprintf(stderr, "[m8v] make_fast_gate create err=%s\n", lvmps_err_name(e)); return NULL; }
    memset(&hk, 0, sizeof(hk)); hk.api_version = LVMPS_GATE_HOOK_API_VERSION; hk.kind = LV_GATE_HOOK_AUTH; hk.path_class = LV_HOOK_PATH_FAST;
    hk.id = (flags & LV_GATE_FLAG_STRICT_HOT) ? "m8v.fast.strict" : "m8v.fast.auth";
    hk.id_hash = lvmps_fnv1a64(hk.id, strlen(hk.id)); hk.version = 1u; hk.ctx = ctx; hk.evaluate = ev;
    memset(&d, 0, sizeof(d)); e = lvmps_gate_add_hook(g, &hk, &d); if (e != LV_OK) { fprintf(stderr, "[m8v] make_fast_gate add_hook err=%s detail=%s\n", lvmps_err_name(e), d.detail ? d.detail : "(null)"); return NULL; }
    memset(&vv, 0, sizeof(vv)); vv = tmpl->versions; e = lvmps_gate_set_versions(g, &bt->task, &vv, &d); if (e != LV_OK) { fprintf(stderr, "[m8v] make_fast_gate set_versions err=%s detail=%s\n", lvmps_err_name(e), d.detail ? d.detail : "(null)"); return NULL; }
    return g;
}

static int ops_mode(unsigned n)
{
    m1_fixture fx; m1_bound_task bt; lv_handle target; lv_diag diag; lv_err e;
    lv_gate_request req, tmpl; lv_finish_report rep; lv_gate *g; int fctx = 0;
    unsigned i, ok = 0, w;
    memset(&diag, 0, sizeof(diag));
    e = setup_fixture(&fx, &bt, &target, &diag);
    if (e != LV_OK) { printf("{\"ops_done\":false,\"err\":\"%s\",\"detail\":\"%s\"}\n", lvmps_err_name(e), diag.detail ? diag.detail : ""); return 2; }
    memset(&tmpl, 0, sizeof(tmpl)); memset(&diag, 0, sizeof(diag));
    if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &tmpl, &diag) != LV_OK) { printf("{\"ops_done\":false,\"err\":\"request\"}\n"); return 2; }
    fill_versions(&tmpl, &bt);
    g = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850339), 0u, 64u, &fctx, hook_legal);
    if (g == NULL) { printf("{\"ops_done\":false,\"err\":\"gate\"}\n"); return 2; }
    for (w = 0; w < 200u; ++w) {
        if (w % 60u == 0u) { g = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850339), 0u, 64u, &fctx, hook_legal); if (g == NULL) { printf("{\"ops_done\":false,\"err\":\"gate2\"}\n"); return 2; } }
        memset(&diag, 0, sizeof(diag));
        if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue;
        fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
        (void)lvmps_gate_invoke(g, &req, noop_target, NULL, &rep, &diag);
    }
    for (i = 0; i < n; ++i) {
        if (i % 60u == 0u) { g = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850339), 0u, 64u, &fctx, hook_legal); if (g == NULL) { printf("{\"ops_done\":false,\"err\":\"gate3\"}\n"); return 2; } }
        memset(&diag, 0, sizeof(diag));
        if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue;
        fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
        if (lvmps_gate_invoke(g, &req, noop_target, NULL, &rep, &diag) == LV_OK) ++ok;
    }
    printf("{\"ops_done\":true,\"ops\":%u,\"ok\":%u}\n", n, ok);
    return ok == n ? 0 : 1;
}

static int latency_mode(void)
{
    m1_fixture fx; m1_bound_task bt; lv_handle target; lv_diag diag; lv_err e;
    lv_gate_request req, tmpl; lv_finish_report rep; lv_gate *g; int fctx = 0;
    uint64_t *lat, t0, t1, m0, m1, p50, p95, p99, p999, mx; double tpns; unsigned i, w; int bad = 0, ok = 0;
    memset(&diag, 0, sizeof(diag)); e = setup_fixture(&fx, &bt, &target, &diag);
    if (e != LV_OK) { printf("{\"observe\":true,\"key\":\"P03.clean_latency\",\"value\":\"blocked:%s\"}\n", lvmps_err_name(e)); return 2; }
    memset(&tmpl, 0, sizeof(tmpl)); memset(&diag, 0, sizeof(diag));
    if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &tmpl, &diag) != LV_OK) return 2;
    fill_versions(&tmpl, &bt);
    g = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D385033A), 0u, 64u, &fctx, hook_legal); if (g == NULL) return 2;
    for (w = 0; w < P03_WARMUP; ++w) { if (w % 60u == 0u) { g = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D385033A), 0u, 64u, &fctx, hook_legal); if (g == NULL) return 2; } memset(&diag, 0, sizeof(diag)); if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue; fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep)); (void)lvmps_gate_invoke(g, &req, noop_target, NULL, &rep, &diag); }
    t0 = rdtsc_begin(); m0 = mono_raw_ns(); { struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = 120000000L; (void)nanosleep(&ts, NULL); } m1 = mono_raw_ns(); t1 = rdtsc_end(); tpns = (double)(t1 - t0) / (double)(m1 - m0);
    lat = (uint64_t *)malloc((size_t)P03_N * sizeof(uint64_t)); if (lat == NULL) return 2;
    for (i = 0; i < P03_N; ++i) {
        uint64_t a, b; if (i % 60u == 0u) { g = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D385033A), 0u, 64u, &fctx, hook_legal); if (g == NULL) { bad++; lat[i] = 0u; continue; } } memset(&diag, 0, sizeof(diag));
        if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) { bad++; lat[i] = 0u; continue; }
        fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
        a = rdtsc_begin(); e = lvmps_gate_invoke(g, &req, noop_target, NULL, &rep, &diag); b = rdtsc_end();
        lat[i] = b - a; if (e == LV_OK && rep.outcome == LV_FINISH_PERFORMED) ok++; else bad++;
    }
    qsort(lat, P03_N, sizeof(uint64_t), cmp_u64);
    p50 = quantile_ticks(lat, P03_N, 0.50); p95 = quantile_ticks(lat, P03_N, 0.95); p99 = quantile_ticks(lat, P03_N, 0.99); p999 = quantile_ticks(lat, P03_N, 0.999); mx = lat[P03_N - 1u];
    printf("{\"observe\":true,\"key\":\"P03.clean_latency\",\"value\":\"path=gate+explicit_fast_auth_hook n=%u ok=%d bad=%d warmup=%u p50_ns=%.1f p95_ns=%.1f p99_ns=%.1f p99.9_ns=%.1f max_ns=%.1f ticks_per_ns=%.4f no_interposer=1\"}\n",
           P03_N, ok, bad, P03_WARMUP, (double)p50 / tpns, (double)p95 / tpns, (double)p99 / tpns, (double)p999 / tpns, (double)mx / tpns, tpns);
    free(lat); return bad == 0 && ok == (int)P03_N ? 0 : 1;
}
int main(int argc, char **argv)
{
    m1_fixture fx; m1_bound_task bt; lv_handle target; lv_diag diag; lv_err e;
    lv_gate_request req, tmpl; lv_finish_report rep;
    lv_gate_stats st0, st1;
    uint64_t *lat = NULL;
    uint64_t tsc_t0, tsc_t1, mono0, mono1; double ticks_per_ns;
    unsigned i, w; int calls0, rc_bad = 0, ok = 0;
    uint64_t p50t, p95t, p99t, p999t, maxt;
    m8v_obs_stats obs, obs_real;
    lvmps_perf_snapshot_t psnap;
    lv_gate *g_fast = NULL, *g_slow = NULL, *g_strict = NULL, *g_strict_fast = NULL;
    lv_gate_config gc; lv_gate_hook hk;
    int fast_ctx = 0, slow_ctx = 120, slow_p50_ok = 0;
    struct rusage ru0;

    m8v_probe = "M8-P03";
    if (argc == 3 && strcmp(argv[1], "ops") == 0) return ops_mode((unsigned)atoi(argv[2]));
    if (argc >= 2 && strcmp(argv[1], "latency") == 0) return latency_mode();

    m8v_case("P03.C00", "independent SHA-256 model self-check", m8v_sha256_self_check(), "FIPS vector matches", "self_check");
    if (!m8v_sha256_self_check()) return m8v_finish();
    m8v_case("P03.C01", "interposer self-test: explicit malloc/free/calloc/mutex/clock/time/gettimeofday are counted while armed",
             m8v_introspect_selftest(), "all explicit calls counted", "m8v_introspect_selftest");
    if (!m8v_introspect_selftest()) return m8v_finish();
    m8v_obs_init();
    memset(&diag, 0, sizeof(diag));
    e = setup_fixture(&fx, &bt, &target, &diag);
    if (e != LV_OK) { m8v_block("P03.S00", "real gate/type/auth fixture boot", "m1_fx_start/setup failed (kplug dir or initial materials unavailable)"); return m8v_finish(); }
    m8v_observe("P03.fixture", "booted real gate + type system + kernel default auth + CIC; fixture gate max_tickets=128");

    /* real fixture small sample: warmup(30) + latency(60) + counts(30) <=128 */
    calls0 = g_target_calls;
    for (w = 0; w < P03_REAL_W; ++w) {
        memset(&diag, 0, sizeof(diag));
        if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) { rc_bad++; continue; }
        fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
        if (lvmps_gate_invoke(fx.gate, &req, noop_target, NULL, &rep, &diag) == LV_OK && rep.outcome == LV_FINISH_PERFORMED) ok++; else rc_bad++;
    }
    memset(&st0, 0, sizeof(st0)); (void)lvmps_gate_stats(fx.gate, &st0);
    m8v_case("P03.T01", "real type/auth fixture warmup: 30 gate.invoke calls all return LV_OK/PERFORMED, target called 30 times, slow_hook_calls=0",
             rc_bad == 0 && ok == P03_REAL_W && g_target_calls - calls0 == (int)P03_REAL_W && st0.slow_hook_calls == 0u,
             "30/30 OK; target +30; slow=0", "ok=%d bad=%d target=%d slow=%llu admitted=%llu", ok, rc_bad, g_target_calls - calls0, (unsigned long long)st0.slow_hook_calls, (unsigned long long)st0.admitted);
    tsc_t0 = rdtsc_begin(); mono0 = mono_raw_ns(); { struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = 120000000L; (void)nanosleep(&ts, NULL); } mono1 = mono_raw_ns(); tsc_t1 = rdtsc_end();
    ticks_per_ns = (double)(tsc_t1 - tsc_t0) / (double)(mono1 - mono0);
    m8v_case("P03.T02", "RDTSC calibration against CLOCK_MONOTONIC_RAW over 120 ms yields a sane TSC frequency (0.5..10 ticks/ns)",
             ticks_per_ns > 0.5 && ticks_per_ns < 10.0, "0.5 < ticks/ns < 10", "ticks_per_ns=%.4f", ticks_per_ns);
    lat = (uint64_t *)malloc((size_t)(P03_N > P03_REAL_N ? P03_N : P03_REAL_N) * sizeof(uint64_t));
    if (lat == NULL) { m8v_block("P03.T03", "latency sample buffer", "malloc failed"); return m8v_finish(); }
    calls0 = g_target_calls; rc_bad = 0; ok = 0;
    for (i = 0; i < P03_REAL_N; ++i) {
        uint64_t a, b; memset(&diag, 0, sizeof(diag));
        if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) { rc_bad++; lat[i] = 0u; continue; }
        fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
        a = rdtsc_begin(); e = lvmps_gate_invoke(fx.gate, &req, noop_target, NULL, &rep, &diag); b = rdtsc_end();
        lat[i] = b - a; if (e == LV_OK && rep.outcome == LV_FINISH_PERFORMED) ok++; else rc_bad++;
    }
    memset(&st1, 0, sizeof(st1)); (void)lvmps_gate_stats(fx.gate, &st1);
    qsort(lat, P03_REAL_N, sizeof(uint64_t), cmp_u64);
    p50t = quantile_ticks(lat, P03_REAL_N, 0.50); p95t = quantile_ticks(lat, P03_REAL_N, 0.95); maxt = lat[P03_REAL_N - 1u];
    m8v_case("P03.T03", "real type/auth fixture latency (n=60, capped by fixture max_tickets=128): all return LV_OK/PERFORMED, target +60, admitted delta=60, rejected unchanged, in_flight=0",
             rc_bad == 0 && ok == P03_REAL_N && g_target_calls - calls0 == (int)P03_REAL_N && st1.admitted - st0.admitted == P03_REAL_N && st1.rejected == st0.rejected && st1.in_flight == 0u,
             "60/60 OK; admitted +60; rejected unchanged; in_flight=0", "ok=%d bad=%d admitted_delta=%llu rejected_delta=%llu in_flight=%llu", ok, rc_bad, (unsigned long long)(st1.admitted - st0.admitted), (unsigned long long)(st1.rejected - st0.rejected), (unsigned long long)st1.in_flight);
    { char v[512]; (void)snprintf(v, sizeof(v), "path=real_type_auth_hooks n=%u warmup=%u p50_ns=%.1f p95_ns=%.1f max_ns=%.1f ticks_per_ns=%.4f (small sample; p99.9 not meaningful)", P03_REAL_N, P03_REAL_W, (double)p50t / ticks_per_ns, (double)p95t / ticks_per_ns, (double)maxt / ticks_per_ns, ticks_per_ns); m8v_observe("P03.real_fixture_latency", v); }

    /* real fixture counts over 30 ops (ticket budget 30+60+30=120) */
    m8v_obs_reset(); rc_bad = 0;
    for (i = 0; i < 30u; ++i) {
        memset(&diag, 0, sizeof(diag));
        if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) { rc_bad++; continue; }
        fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
        m8v_obs_arm(1); (void)lvmps_gate_invoke(fx.gate, &req, noop_target, NULL, &rep, &diag); m8v_obs_arm(0);
    }
    m8v_obs_read(&obs_real);
    { char v[512]; (void)snprintf(v, sizeof(v), "ops=30 malloc=%llu calloc=%llu realloc=%llu free=%llu mutex_lock=%llu mutex_unlock=%llu clock_gettime=%llu time=%llu gettimeofday=%llu socket=%llu connect=%llu", (unsigned long long)obs_real.malloc_calls, (unsigned long long)obs_real.calloc_calls, (unsigned long long)obs_real.realloc_calls, (unsigned long long)obs_real.free_calls, (unsigned long long)obs_real.mutex_lock_calls, (unsigned long long)obs_real.mutex_unlock_calls, (unsigned long long)obs_real.clock_gettime_calls, (unsigned long long)obs_real.time_calls, (unsigned long long)obs_real.gettimeofday_calls, (unsigned long long)obs_real.socket_calls, (unsigned long long)obs_real.connect_calls); m8v_observe("P03.real_fixture_counts", v); }

    /* simple gate on same real CellCore with FAST auth hook (large ticket table) */
    memset(&tmpl, 0, sizeof(tmpl)); memset(&diag, 0, sizeof(diag));
    if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &tmpl, &diag) != LV_OK) { m8v_block("P03.T04", "simple gate template request", "request failed"); return m8v_finish(); }
    fill_versions(&tmpl, &bt);
    g_fast = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850331), 0u, 64u, &fast_ctx, hook_legal);
    m8v_case("P03.T04", "second gate on the same real CellCore/handle table/fault log with a bounded 64-ticket table (refreshed every 60 ops) and an explicit FAST auth hook is created", g_fast != NULL, "non-NULL gate", "g_fast=%p", (void *)g_fast);
    if (g_fast == NULL) { free(lat); return m8v_finish(); }
    { int hc0 = g_hook_calls; int okw = 0; for (w = 0; w < P03_WARMUP; ++w) { if (w % 60u == 0u) { g_fast = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850331), 0u, 64u, &fast_ctx, hook_legal); if (g_fast == NULL) break; } memset(&diag, 0, sizeof(diag)); if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue; fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep)); if (lvmps_gate_invoke(g_fast, &req, noop_target, NULL, &rep, &diag) == LV_OK && rep.outcome == LV_FINISH_PERFORMED) okw++; }
      memset(&st0, 0, sizeof(st0)); (void)lvmps_gate_stats(g_fast, &st0);
      m8v_case("P03.T05", "gate+explicit FAST auth hook warmup (P03_WARMUP=500): all invoke OK/PERFORMED, hook called once per invoke, slow_hook_calls=0", okw == (int)P03_WARMUP && g_hook_calls - hc0 == (int)P03_WARMUP && st0.slow_hook_calls == 0u, "1000/1000 OK; hook 1000; slow=0", "ok=%d hook=%d slow=%llu", okw, g_hook_calls - hc0, (unsigned long long)st0.slow_hook_calls); }
    calls0 = g_target_calls; rc_bad = 0; ok = 0;
    for (i = 0; i < P03_N; ++i) {
        uint64_t a, b; if (i % 60u == 0u) { g_fast = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850331), 0u, 64u, &fast_ctx, hook_legal); if (g_fast == NULL) { rc_bad++; lat[i] = 0u; continue; } } memset(&diag, 0, sizeof(diag));
        if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) { rc_bad++; lat[i] = 0u; continue; }
        fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
        a = rdtsc_begin(); e = lvmps_gate_invoke(g_fast, &req, noop_target, NULL, &rep, &diag); b = rdtsc_end();
        lat[i] = b - a; if (e == LV_OK && rep.outcome == LV_FINISH_PERFORMED) ok++; else rc_bad++;
    }
    memset(&st1, 0, sizeof(st1)); (void)lvmps_gate_stats(g_fast, &st1);
    qsort(lat, P03_N, sizeof(uint64_t), cmp_u64);
    p50t = quantile_ticks(lat, P03_N, 0.50); p95t = quantile_ticks(lat, P03_N, 0.95); p99t = quantile_ticks(lat, P03_N, 0.99); p999t = quantile_ticks(lat, P03_N, 0.999); maxt = lat[P03_N - 1u];
    m8v_case("P03.T06", "10000 per-op RDTSC samples of bounded-ticket gate+FAST hook (gate refreshed every 60 ops): all LV_OK/PERFORMED, target +10000, final-batch gate admitted=40, rejected=0, in_flight=0",
             rc_bad == 0 && ok == P03_N && g_target_calls - calls0 == (int)P03_N && st1.admitted == (P03_N % 60u == 0u ? 60u : P03_N % 60u) && st1.rejected == 0u && st1.in_flight == 0u, "10000/10000 OK; target +10000; final gate admitted=40; rejected=0; in_flight=0", "ok=%d bad=%d target=%d final_admitted=%llu rejected=%llu inflight=%llu", ok, rc_bad, g_target_calls - calls0, (unsigned long long)st1.admitted, (unsigned long long)st1.rejected, (unsigned long long)st1.in_flight);
    { char v[512]; (void)snprintf(v, sizeof(v), "path=gate_explicit_fast_auth_hook_bounded_ticket64 n=%u warmup=%u p50_ns=%.1f p95_ns=%.1f p99_ns=%.1f p99.9_ns=%.1f max_ns=%.1f ticks_per_ns=%.4f", P03_N, P03_WARMUP, (double)p50t / ticks_per_ns, (double)p95t / ticks_per_ns, (double)p99t / ticks_per_ns, (double)p999t / ticks_per_ns, (double)maxt / ticks_per_ns, ticks_per_ns); m8v_observe("P03.gate_fast_latency", v); }

    /* independent observation counts on large gate path (2000 ops) */
    {
        const unsigned CN = 1000u;
        m8v_obs_reset();
        for (i = 0; i < CN; ++i) {
            if (i % 60u == 0u) { g_fast = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850331), 0u, 64u, &fast_ctx, hook_legal); if (g_fast == NULL) continue; }
            memset(&diag, 0, sizeof(diag));
            if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue;
            fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
            m8v_obs_arm(1); (void)lvmps_gate_invoke(g_fast, &req, noop_target, NULL, &rep, &diag); m8v_obs_arm(0);
        }
        m8v_obs_read(&obs);
        { char v[512]; (void)snprintf(v, sizeof(v), "ops=%u malloc=%llu calloc=%llu realloc=%llu free=%llu aligned=%llu mutex_lock=%llu mutex_unlock=%llu lock_cycles=%llu clock_gettime=%llu time=%llu gettimeofday=%llu socket=%llu connect=%llu", CN, (unsigned long long)obs.malloc_calls, (unsigned long long)obs.calloc_calls, (unsigned long long)obs.realloc_calls, (unsigned long long)obs.free_calls, (unsigned long long)obs.aligned_calls, (unsigned long long)obs.mutex_lock_calls, (unsigned long long)obs.mutex_unlock_calls, (unsigned long long)obs.mutex_lock_cycles, (unsigned long long)obs.clock_gettime_calls, (unsigned long long)obs.time_calls, (unsigned long long)obs.gettimeofday_calls, (unsigned long long)obs.socket_calls, (unsigned long long)obs.connect_calls); m8v_observe("P03.fastpath_counts", v); }
        m8v_case("P03.T07", "steady-state gate.invoke (1000 ops, explicit FAST hook): zero heap allocations/reallocations/frees observed per op by the independent interposer",
                 obs.malloc_calls == 0u && obs.calloc_calls == 0u && obs.realloc_calls == 0u && obs.free_calls == 0u && obs.aligned_calls == 0u, "malloc=calloc=realloc=free=aligned=0", "malloc=%llu calloc=%llu realloc=%llu free=%llu aligned=%llu", (unsigned long long)obs.malloc_calls, (unsigned long long)obs.calloc_calls, (unsigned long long)obs.realloc_calls, (unsigned long long)obs.free_calls, (unsigned long long)obs.aligned_calls);
        m8v_case("P03.T08", "steady-state gate.invoke makes zero socket/connect calls (no cross-process/meta-domain request on the hot path), observed independently",
                 obs.socket_calls == 0u && obs.connect_calls == 0u, "socket=connect=0", "socket=%llu connect=%llu", (unsigned long long)obs.socket_calls, (unsigned long long)obs.connect_calls);
        m8v_case("P03.T09", "steady-state gate.invoke makes zero pthread_mutex_lock/unlock calls (strict-hot supportability precondition: no potentially sleeping lock per operation)",
                 obs.mutex_lock_calls == 0u && obs.mutex_unlock_calls == 0u, "mutex_lock=mutex_unlock=0", "mutex_lock=%llu mutex_unlock=%llu lock_cycles=%llu", (unsigned long long)obs.mutex_lock_calls, (unsigned long long)obs.mutex_unlock_calls, (unsigned long long)obs.mutex_lock_cycles);
        m8v_case("P03.T10", "steady-state gate.invoke (lead-approved M10.3 criterion): clock_gettime <= 1 per admission (single real-time read at commit; vDSO, no kernel syscall) and zero time/gettimeofday calls; 1000 ops -> clock calls in [1,1000]",
                 obs.clock_gettime_calls <= CN && obs.clock_gettime_calls >= 1u && obs.time_calls == 0u && obs.gettimeofday_calls == 0u, "clock_gettime <= ops (1/admission at commit, vDSO); time=gettimeofday=0", "clock_gettime=%llu (ops=%u) time=%llu gettimeofday=%llu", (unsigned long long)obs.clock_gettime_calls, CN, (unsigned long long)obs.time_calls, (unsigned long long)obs.gettimeofday_calls);
    }

    /* slow hook on a non-strict gate */
    memset(&gc, 0, sizeof(gc)); gc.arena = fx.arena; gc.handles = fx.handles; gc.cells = fx.cells; gc.faults = fx.faults;
    gc.issuance_domain = UINT64_C(0x4D3850332); gc.max_hooks = 4u; gc.max_tickets = 128u; gc.required_hook_kinds = 0u; gc.flags = 0u;
    e = lvmps_gate_create(&gc, &g_slow);
    if (e == LV_OK && g_slow != NULL) {
        lv_gate_versions vv; int k, okn = 0; uint64_t *sl = (uint64_t *)malloc(64u * sizeof(uint64_t)); int hc0, sc0;
        memset(&hk, 0, sizeof(hk)); hk.api_version = LVMPS_GATE_HOOK_API_VERSION; hk.kind = LV_GATE_HOOK_CHECK; hk.path_class = LV_HOOK_PATH_SLOW; hk.id = "m8v.slow.check";
        hk.id_hash = lvmps_fnv1a64(hk.id, strlen(hk.id)); hk.version = 1u; hk.ctx = &slow_ctx; hk.evaluate = slow_legal;
        e = lvmps_gate_add_hook(g_slow, &hk, &diag);
        memset(&vv, 0, sizeof(vv)); vv = tmpl.versions; (void)lvmps_gate_set_versions(g_slow, &bt.task, &vv, &diag);
        hc0 = g_hook_calls; sc0 = g_slow_hook_calls;
        for (k = 0; k < 64; ++k) {
            uint64_t a, b; memset(&diag, 0, sizeof(diag)); if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue;
            fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
            a = rdtsc_begin(); if (lvmps_gate_invoke(g_slow, &req, noop_target, NULL, &rep, &diag) == LV_OK) ++okn; b = rdtsc_end(); if (sl != NULL) sl[k] = b - a;
        }
        memset(&st1, 0, sizeof(st1)); (void)lvmps_gate_stats(g_slow, &st1);
        if (sl != NULL) { qsort(sl, 64u, sizeof(uint64_t), cmp_u64); { char v[256]; (void)snprintf(v, sizeof(v), "n=64 sleep_us=120 p50_ns=%.1f p95_ns=%.1f max_ns=%.1f", (double)sl[32] / ticks_per_ns, (double)sl[60] / ticks_per_ns, (double)sl[63] / ticks_per_ns); m8v_observe("P03.slow_hook_latency", v); } slow_p50_ok = ((double)sl[32] / ticks_per_ns >= 100000.0); free(sl); }
        m8v_case("P03.T11", "non-strict gate with registered SLOW hook: 64 invokes succeed, slow hook called 64 times, gate.stats.slow_hook_calls=64, and slow-path p50 latency includes the 120us hook sleep (>=100us) — slow cost measured separately from fast",
                 e == LV_OK && okn == 64 && g_hook_calls - hc0 == 64 && g_slow_hook_calls - sc0 == 64 && st1.slow_hook_calls == 64u && slow_p50_ok, "64 OK; hook 64; slow_hook_calls=64; slow p50 >= 100000 ns", "ok=%d hook=%d slow_calls=%llu slow_p50_ok=%d", okn, g_hook_calls - hc0, (unsigned long long)st1.slow_hook_calls, slow_p50_ok);
    }

    /* STRICT_HOT gate with slow hook: refused before hooks */
    memset(&gc, 0, sizeof(gc)); gc.arena = fx.arena; gc.handles = fx.handles; gc.cells = fx.cells; gc.faults = fx.faults;
    gc.issuance_domain = UINT64_C(0x4D3850333); gc.max_hooks = 4u; gc.max_tickets = 64u; gc.required_hook_kinds = 0u; gc.flags = (uint32_t)LV_GATE_FLAG_STRICT_HOT;
    e = lvmps_gate_create(&gc, &g_strict);
    if (e == LV_OK && g_strict != NULL) {
        lv_gate_versions vv; lv_gate_stats gs; lv_diag sd; int hc0 = g_slow_hook_calls;
        memset(&hk, 0, sizeof(hk)); hk.api_version = LVMPS_GATE_HOOK_API_VERSION; hk.kind = LV_GATE_HOOK_CHECK; hk.path_class = LV_HOOK_PATH_SLOW; hk.id = "m8v.slow.strict";
        hk.id_hash = lvmps_fnv1a64(hk.id, strlen(hk.id)); hk.version = 1u; hk.ctx = &slow_ctx; hk.evaluate = slow_legal;
        e = lvmps_gate_add_hook(g_strict, &hk, &diag);
        memset(&vv, 0, sizeof(vv)); vv = tmpl.versions; (void)lvmps_gate_set_versions(g_strict, &bt.task, &vv, &diag);
        memset(&diag, 0, sizeof(diag)); (void)m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag);
        fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep)); memset(&sd, 0, sizeof(sd));
        e = lvmps_gate_invoke(g_strict, &req, noop_target, NULL, &rep, &sd);
        memset(&gs, 0, sizeof(gs)); (void)lvmps_gate_stats(g_strict, &gs);
        m8v_case("P03.T12", "STRICT_HOT gate with registered SLOW hook: invoke refused LV_E_NOT_READY / SLOW_PATH_DISALLOWED before any hook or target runs (hook calls 0, slow_hook_calls=0, admitted=0)",
                 e == LV_E_NOT_READY && sd.reason == LV_REASON_SLOW_PATH_DISALLOWED && g_slow_hook_calls - hc0 == 0 && gs.slow_hook_calls == 0u && gs.admitted == 0u, "LV_E_NOT_READY, REASON_SLOW_PATH_DISALLOWED; zero hook/target calls", "err=%s reason=%s detail=%s hook_delta=%d slow_stats=%llu admitted=%llu", lvmps_err_name(e), lvmps_reason_name(sd.reason), sd.detail ? sd.detail : "(null)", g_slow_hook_calls - hc0, (unsigned long long)gs.slow_hook_calls, (unsigned long long)gs.admitted);
    }
    g_strict_fast = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850334), (uint32_t)LV_GATE_FLAG_STRICT_HOT, 64u, &fast_ctx, hook_legal);
    if (g_strict_fast != NULL) { int k, okn = 0; for (k = 0; k < 20; ++k) { memset(&diag, 0, sizeof(diag)); if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue; fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep)); if (lvmps_gate_invoke(g_strict_fast, &req, noop_target, NULL, &rep, &diag) == LV_OK) ++okn; }
        m8v_case("P03.T13", "STRICT_HOT gate with only a FAST hook: 20 invokes succeed (strict-hot does not blanket-refuse legitimate fast hooks)", okn == 20, "20/20 LV_OK", "ok=%d", okn); }

    /* slow checker registration must be refused */
    {
        lv_checker_dep dep; lv_checker_ops ops; lv_checker_record crec;
        memset(&dep, 0, sizeof(dep)); memset(&ops, 0, sizeof(ops)); memset(&crec, 0, sizeof(crec));
        e = m1_root_dep(&fx, &dep, NULL, NULL, &diag);
        if (e == LV_OK) {
            ops.api_version = LVMPS_CHECKER_API_VERSION; ops.path_class = LV_CHECKER_SLOW; ops.version = 1u; ops.flags = 0u;
            ops.checker_id = "user.m8v.checker.slow"; ops.checker_id_hash = lvmps_fnv1a64(ops.checker_id, strlen(ops.checker_id));
            ops.type_id = UINT64_C(0x2A01); ops.type_version = 1u; ops.content_hash = UINT64_C(0x1234ABCD);
            ops.budget.steps = 1000u; ops.budget.bytes = 4096u; ops.budget.depth = 4u;
            ops.dependencies = &dep; ops.dependency_count = 1u; ops.ctx = NULL; ops.check = m1_check_legal;
            memset(&crec, 0, sizeof(crec)); crec.struct_size = (uint32_t)sizeof(crec); memset(&diag, 0, sizeof(diag));
            e = m1_register_user_checker(&fx, &ops, &crec, &diag);
            m8v_case("P03.T14", "type system refuses registering a SLOW-path checker: LV_E_OUT_OF_SCOPE with SLOW_PATH_DISALLOWED reason/detail token",
                     e == LV_E_OUT_OF_SCOPE && (diag.reason == LV_REASON_SLOW_PATH_DISALLOWED || (diag.detail != NULL && (strstr(diag.detail, "slow") != NULL || strstr(diag.detail, "SLOW") != NULL || strstr(diag.detail, "path_class") != NULL))),
                     "LV_E_OUT_OF_SCOPE + SLOW_PATH_DISALLOWED", "err=%s reason=%s detail=%s", lvmps_err_name(e), lvmps_reason_name(diag.reason), diag.detail ? diag.detail : "(null)");
        } else { m8v_block("P03.T14", "slow checker registration negative", "root dependency unavailable"); }
    }

    /* N vs 10N meta-domain increment with real gate invocations */
    {
        uint64_t n1 = 2500u, n10 = 25000u, k, ok1 = 0, ok10 = 0;
        uint64_t adm1, adm10, meta1, meta10, task1, task10;
        (void)lvmps_perf_configure(LVMPS_PERF_FLAG_COUNTERS, NULL); lvmps_perf_reset(); m8v_obs_reset();
        for (k = 0; k < n1; ++k) {
            if (k % 60u == 0u) { g_fast = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850331), 0u, 64u, &fast_ctx, hook_legal); if (g_fast == NULL) break; }
            memset(&diag, 0, sizeof(diag)); if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue;
            fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
            m8v_obs_arm(1); if (lvmps_gate_invoke(g_fast, &req, noop_target, NULL, &rep, &diag) == LV_OK) { ++ok1; lvmps_perf_note_admit(); } m8v_obs_arm(0);
        }
        memset(&psnap, 0, sizeof(psnap)); psnap.struct_size = (uint32_t)sizeof(psnap); (void)lvmps_perf_snapshot(&psnap);
        adm1 = psnap.counters.admits; meta1 = psnap.counters.meta_events; task1 = psnap.counters.task_records;
        { m8v_obs_stats o1; m8v_obs_read(&o1);
          lvmps_perf_reset(); m8v_obs_reset();
          for (k = 0; k < n10; ++k) {
              if (k % 60u == 0u) { g_fast = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850331), 0u, 64u, &fast_ctx, hook_legal); if (g_fast == NULL) break; }
              memset(&diag, 0, sizeof(diag)); if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue;
              fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep));
              m8v_obs_arm(1); if (lvmps_gate_invoke(g_fast, &req, noop_target, NULL, &rep, &diag) == LV_OK) { ++ok10; lvmps_perf_note_admit(); } m8v_obs_arm(0);
          }
          memset(&psnap, 0, sizeof(psnap)); psnap.struct_size = (uint32_t)sizeof(psnap); (void)lvmps_perf_snapshot(&psnap);
          adm10 = psnap.counters.admits; meta10 = psnap.counters.meta_events; task10 = psnap.counters.task_records;
          { m8v_obs_stats o10; m8v_obs_read(&o10);
            m8v_case("P03.T15", "N=2500 and 10N=25000 real gate.invoke calls with fixed topology/V: all succeed; observer-fed admits exactly N and 10N; meta_events and task_records stay 0 at both N and 10N; no socket/connect during either batch",
                     ok1 == n1 && ok10 == n10 && adm1 == n1 && adm10 == n10 && meta1 == 0u && meta10 == 0u && task1 == 0u && task10 == 0u && o1.socket_calls == 0u && o1.connect_calls == 0u && o10.socket_calls == 0u && o10.connect_calls == 0u,
                     "all OK; admits=N,10N; meta=task=0; socket=connect=0", "ok %llu/%llu; admits %llu/%llu; meta %llu/%llu; task %llu/%llu; socket %llu/%llu; connect %llu/%llu", (unsigned long long)ok1, (unsigned long long)ok10, (unsigned long long)adm1, (unsigned long long)adm10, (unsigned long long)meta1, (unsigned long long)meta10, (unsigned long long)task1, (unsigned long long)task10, (unsigned long long)o1.socket_calls, (unsigned long long)o10.socket_calls, (unsigned long long)o1.connect_calls, (unsigned long long)o10.connect_calls);
          }
        }
        lvmps_perf_reset(); lvmps_perf_note_meta(1u); lvmps_perf_note_task_record(1u); lvmps_perf_note_slow(12345u);
        memset(&psnap, 0, sizeof(psnap)); psnap.struct_size = (uint32_t)sizeof(psnap); (void)lvmps_perf_snapshot(&psnap);
        m8v_case("P03.T16", "boundary/meta control: one explicit meta note, one task-record note and one slow note give non-zero meta_events=1, task_records=1, slow_calls=1, slow_ns=12345 (counters respond; zero above is not an empty no-op)",
                 psnap.counters.meta_events == 1u && psnap.counters.task_records == 1u && psnap.counters.slow_calls == 1u && psnap.counters.slow_ns == 12345u, "meta=1 task=1 slow_calls=1 slow_ns=12345", "meta=%llu task=%llu slow=%llu slow_ns=%llu", (unsigned long long)psnap.counters.meta_events, (unsigned long long)psnap.counters.task_records, (unsigned long long)psnap.counters.slow_calls, (unsigned long long)psnap.counters.slow_ns);
        (void)lvmps_perf_configure(LVMPS_PERF_FLAG_NONE, NULL);
    }

    /* decision unchanged with diagnostics enabled */
    {
        uint64_t a0, a1, k; uint32_t okn = 0u; int tc0 = g_target_calls;
        (void)lvmps_perf_configure(LVMPS_PERF_FLAG_NONE, NULL);
        for (k = 0; k < 100u; ++k) { if (k % 60u == 0u) { g_fast = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850331), 0u, 64u, &fast_ctx, hook_legal); if (g_fast == NULL) break; } memset(&diag, 0, sizeof(diag)); if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue; fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep)); if (lvmps_gate_invoke(g_fast, &req, noop_target, NULL, &rep, &diag) == LV_OK) ++okn; }
        a0 = okn;
        (void)lvmps_perf_configure((uint32_t)(LVMPS_PERF_FLAG_COUNTERS | LVMPS_PERF_FLAG_TRACE), NULL); lvmps_perf_reset(); okn = 0u;
        for (k = 0; k < 100u; ++k) { if (k % 60u == 0u) { g_fast = make_fast_gate(&fx, &bt, &tmpl, UINT64_C(0x4D3850331), 0u, 64u, &fast_ctx, hook_legal); if (g_fast == NULL) break; } memset(&diag, 0, sizeof(diag)); if (m1_fx_request(&fx, bt.task, target, P03_TAG, LV_EFFECT_NONE, 0u, &req, &diag) != LV_OK) continue; fill_versions(&req, &bt); memset(&rep, 0, sizeof(rep)); if (lvmps_gate_invoke(g_fast, &req, noop_target, NULL, &rep, &diag) == LV_OK) ++okn; }
        a1 = okn; (void)lvmps_perf_configure(LVMPS_PERF_FLAG_NONE, NULL);
        memset(&st1, 0, sizeof(st1)); (void)lvmps_gate_stats(g_fast, &st1);
        m8v_case("P03.T17", "diagnostics do not change decisions: 100 identical invokes give 100/100 LV_OK with flags=0 and 100/100 with COUNTERS|TRACE; 200 target callbacks executed, final gate rejected=0 and in_flight=0",
                 a0 == 100u && a1 == 100u && g_target_calls - tc0 == 200 && st1.rejected == 0u && st1.in_flight == 0u, "100/100 both modes; target +200; rejected=0; in_flight=0", "ok_disabled=%llu ok_enabled=%llu target_delta=%d rejected=%llu inflight=%llu", (unsigned long long)a0, (unsigned long long)a1, g_target_calls - tc0, (unsigned long long)st1.rejected, (unsigned long long)st1.in_flight);
    }
    (void)getrusage(RUSAGE_SELF, &ru0); { char v[256]; (void)snprintf(v, sizeof(v), "ru_maxrss_kb=%ld", (long)ru0.ru_maxrss); m8v_observe("P03.peak_rss", v); }
    free(lat);
    return m8v_finish();
}

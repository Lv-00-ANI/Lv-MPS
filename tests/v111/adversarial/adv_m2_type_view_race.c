/* M2 adversarial test: gate admissions racing with explicit view invalidation
 * and revalidation. Every admission either executes once on a VALID view or is
 * rejected with E_CONSTRAINT_CHANGED / VERSION_MISMATCH with zero callback and
 * a BLOCKED fault fact; the compiled-view epoch/counters stay consistent and
 * snapshots remain independent of view state. */
#include <sched.h>
#include <stdatomic.h>
#include <time.h>

#include "unit/m2_type_test_util.h"

#define RACE_TAG_NAME "viewrace"
#define RACE_TYPE_ID UINT64_C(0x4901)
#define RACE_TAG 0x4901u
#define RACE_CK_HASH UINT64_C(0x5A5A5A5A5A5A5A5A)
/* Keep the original bounded admission budget (60 < gate ticket pool 64).
 * Worker runs until main sets stop after the last revalidation or the 60-call
 * budget is spent; pacing keeps a scheduled worker from burning its budget
 * in a single stale window while main is descheduled. */
#define RACE_INVOKES 60
#define RACE_WAIT_MS 5000

/* Wait (bounded) until an observed-outcome counter reaches target. Polling
 * sleeps so a starved worker thread can be scheduled on a loaded host; a
 * timeout returns 0 and is reported as a failed test assertion, never as
 * success. */
static int race_wait_at_least(atomic_int *counter, int target, int max_ms)
{
    struct timespec start;
    struct timespec now;
    struct timespec step;
    clock_gettime(CLOCK_MONOTONIC, &start);
    step.tv_sec = 0;
    step.tv_nsec = 100000L; /* 100 us */
    for (;;) {
        if (atomic_load(counter) >= target) {
            return 1;
        }
        clock_gettime(CLOCK_MONOTONIC, &now);
        if ((now.tv_sec - start.tv_sec) * 1000 +
                (now.tv_nsec - start.tv_nsec) / 1000000 >=
            max_ms) {
            return 0;
        }
        (void)nanosleep(&step, NULL);
    }
}

typedef struct race_shared {
    m1ty_env *e;
    m1ty_task task;
    _Atomic int success;
    _Atomic int stale;
    _Atomic int other;
    _Atomic int call_violations;
    _Atomic int bad_reason;
    _Atomic int stop;
} race_shared;

static void *race_worker(void *p)
{
    race_shared *s = (race_shared *)p;
    int n;
    for (n = 0; n < RACE_INVOKES && atomic_load(&s->stop) == 0; ++n) {
        lv_gate_request req;
        lv_finish_report rep;
        m1ty_target_obs tobs;
        lv_diag diag;
        lv_err err;
        memset(&req, 0, sizeof(req));
        memset(&rep, 0, sizeof(rep));
        memset(&tobs, 0, sizeof(tobs));
        memset(&diag, 0, sizeof(diag));
        err = m1ty_fill_request(s->e, &s->task, RACE_TAG, &req);
        if (err == LV_OK) {
            err = lvmps_gate_invoke(s->e->gate, &req, m1ty_target_count, &tobs,
                                    &rep, &diag);
        }
        if (err == LV_OK) {
            atomic_fetch_add(&s->success, 1);
            if (tobs.calls != 1 || tobs.effects != 1 ||
                rep.outcome != (uint32_t)LV_FINISH_PERFORMED) {
                atomic_fetch_add(&s->call_violations, 1);
            }
        } else if (err == LV_E_CONSTRAINT_CHANGED) {
            atomic_fetch_add(&s->stale, 1);
            if (tobs.calls != 0 || tobs.effects != 0 ||
                rep.outcome != (uint32_t)LV_FINISH_NOT_PERFORMED) {
                atomic_fetch_add(&s->call_violations, 1);
            }
            if (diag.reason != LV_REASON_VERSION_MISMATCH) {
                atomic_fetch_add(&s->bad_reason, 1);
            }
        } else {
            atomic_fetch_add(&s->other, 1);
        }
        {
            struct timespec pace;
            pace.tv_sec = 0;
            pace.tv_nsec = 5000000L; /* 5 ms: yield CPU between admissions */
            (void)nanosleep(&pace, NULL);
        }
    }
    return NULL;
}

int main(void)
{
    m1ty_result tc;
    m1ty_env e;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record t1;
    lv_check_view_filter f;
    lv_check_view_result vr;
    race_shared sh;
    pthread_t th;
    uint8_t *baseline = NULL;
    size_t baseline_len = 0u;
    lv_err err;
    int ok;

    memset(&tc, 0, sizeof(tc));
    memset(&e, 0, sizeof(e));
    memset(&t1, 0, sizeof(t1));
    memset(&sh, 0, sizeof(sh));

    err = m1ty_env_start(&e, 1, 1);
    if (err == LV_OK) {
        err = m2ty_model(RACE_TAG_NAME, model, sizeof(model), &mlen, &mhash);
    }
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e, RACE_TYPE_ID, RACE_TAG, RACE_TAG_NAME,
                                      1u, RACE_CK_HASH, NULL, model, mlen,
                                      mhash, m1ty_check_legal, NULL, &t1);
    }
    if (err == LV_OK) {
        err = m2ty_export(&e, &baseline, &baseline_len, NULL);
    }
    m1ty_check(&tc, "fixture_ready", err == LV_OK && baseline != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK || baseline == NULL) {
        free(baseline);
        m1ty_env_stop(&e);
        return m1ty_finish(&tc, "adv_m2_type_view_race");
    }

    sh.e = &e;
    err = m1ty_make_task(&e, 256u, 8u, 1u, &sh.task);
    m1ty_check(&tc, "task_ready", err == LV_OK, "err=%s", lvmps_err_name(err));
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.type_id = RACE_TYPE_ID;

    if (pthread_create(&th, NULL, race_worker, &sh) != 0) {
        m1ty_check(&tc, "worker_started", 0, "pthread_create failed");
        free(baseline);
        m1ty_env_stop(&e);
        return m1ty_finish(&tc, "adv_m2_type_view_race");
    }

    /* 40 invalidation/revalidation cycles. During the first two cycles main
     * waits (bounded) until the worker has actually observed the stale window
     * and then a fresh VALID window after revalidation. This makes the
     * existing liveness assertion (success >= 1 && stale >= 1) deterministic
     * under CPU contention without relaxing any outcome assertion; the
     * remaining cycles run unsynchronised so invalidation still races with
     * in-flight admissions. */
    {
        int cycles;
        int snapshot_ok = 1;
        int observed = 0;
        int windows_ok = 1;
        for (cycles = 0; cycles < 40; ++cycles) {
            int want_stale = atomic_load(&sh.stale) + 1;
            int want_success;
            memset(&vr, 0, sizeof(vr));
            vr.struct_size = (uint32_t)sizeof(vr);
            err = e.ts->invalidate_check_views(e.ts->ctx, &f,
                                               LV_REASON_VERSION_MISMATCH, &vr,
                                               &e.diag);
            if (err != LV_OK || vr.invalidated != 1u) {
                observed = -1;
                windows_ok = 0;
                break;
            }
            if (cycles < 2) {
                if (race_wait_at_least(&sh.stale, want_stale,
                                       RACE_WAIT_MS) == 0) {
                    observed = -1;
                    windows_ok = 0;
                    break;
                }
                observed = 1;
            }
            want_success = atomic_load(&sh.success) + 1;
            memset(&vr, 0, sizeof(vr));
            vr.struct_size = (uint32_t)sizeof(vr);
            err = e.ts->revalidate_check_views(e.ts->ctx, &f, &vr, &e.diag);
            if (err != LV_OK || vr.recompiled != 1u) {
                observed = -1;
                windows_ok = 0;
                break;
            }
            if (cycles < 2 &&
                race_wait_at_least(&sh.success, want_success,
                                   RACE_WAIT_MS) == 0) {
                observed = -1;
                windows_ok = 0;
                break;
            }
            if ((cycles % 8) == 0) {
                uint8_t *b = NULL;
                size_t bl = 0u;
                lv_err ee = m2ty_export(&e, &b, &bl, NULL);
                if (ee != LV_OK || bl != baseline_len ||
                    memcmp(b, baseline, baseline_len) != 0) {
                    snapshot_ok = 0;
                }
                free(b);
            }
            (void)sched_yield();
        }
        atomic_store(&sh.stop, 1);
        (void)pthread_join(th, NULL);
        m1ty_check(&tc, "race_cycles_completed", observed == 1,
                   "observed=%d cycles=%d", observed, cycles);
        m1ty_check(&tc, "race_stale_and_valid_windows_observed",
                   windows_ok == 1 && observed == 1,
                   "windows_ok=%d observed=%d cycles=%d", windows_ok,
                   observed, cycles);
        m1ty_check(&tc, "snapshot_independent_of_views", snapshot_ok,
                   "snapshot changed during view invalidation");
    }

    {
        int success = atomic_load(&sh.success);
        int stale = atomic_load(&sh.stale);
        int other = atomic_load(&sh.other);
        int viol = atomic_load(&sh.call_violations);
        int badr = atomic_load(&sh.bad_reason);
        m1ty_check(&tc, "race_outcomes_only_ok_or_stale",
                   other == 0 && badr == 0 && viol == 0 &&
                       success + stale > 0 && stale >= 1 && success >= 1,
                   "success=%d stale=%d other=%d badreason=%d violations=%d",
                   success, stale, other, badr, viol);
        /* Final view is VALID; one more admission executes exactly once. */
        memset(&vr, 0, sizeof(vr));
        vr.struct_size = (uint32_t)sizeof(vr);
        err = e.ts->invalidate_check_views(e.ts->ctx, &f,
                                           LV_REASON_VERSION_MISMATCH, &vr,
                                           &e.diag);
        if (err == LV_OK) {
            memset(&vr, 0, sizeof(vr));
            vr.struct_size = (uint32_t)sizeof(vr);
            err = e.ts->revalidate_check_views(e.ts->ctx, &f, &vr, &e.diag);
        }
        {
            lv_gate_request req;
            lv_finish_report rep;
            m1ty_target_obs tobs;
            lv_diag diag;
            memset(&req, 0, sizeof(req));
            memset(&rep, 0, sizeof(rep));
            memset(&tobs, 0, sizeof(tobs));
            memset(&diag, 0, sizeof(diag));
            if (err == LV_OK) {
                err = m1ty_fill_request(&e, &sh.task, RACE_TAG, &req);
            }
            if (err == LV_OK) {
                err = lvmps_gate_invoke(e.gate, &req, m1ty_target_count,
                                        &tobs, &rep, &diag);
            }
            m1ty_check(&tc, "final_gate_admission_after_race",
                       err == LV_OK && tobs.calls == 1 &&
                           rep.outcome == (uint32_t)LV_FINISH_PERFORMED,
                       "err=%s calls=%d", lvmps_err_name(err), tobs.calls);
        }
        {
            lv_check_view_stats vs;
            lv_check_view_info vi;
            memset(&vs, 0, sizeof(vs));
            vs.struct_size = (uint32_t)sizeof(vs);
            (void)e.ts->check_view_stats(e.ts->ctx, &vs, &e.diag);
            memset(&vi, 0, sizeof(vi));
            vi.struct_size = (uint32_t)sizeof(vi);
            ok = e.ts->get_check_view(e.ts->ctx, &f, &vi, &e.diag) == LV_OK &&
                 vi.state == (uint32_t)LV_CHECK_VIEW_VALID;
            m1ty_check(&tc, "final_view_valid_and_stats_consistent",
                       ok && vs.valid_views == 12u &&
                           vs.state_rejects == (uint64_t)stale &&
                           vs.compiles == 12u + 40u + 1u &&
                           vs.recompiled == 41u &&
                           vs.invalidations == 41u,
                       "ok=%d valid=%u state_rejects=%llu stale=%d compiles=%llu recompiled=%llu inv=%llu",
                       ok, vs.valid_views,
                       (unsigned long long)vs.state_rejects, stale,
                       (unsigned long long)vs.compiles,
                       (unsigned long long)vs.recompiled,
                       (unsigned long long)vs.invalidations);
        }
    }

    free(baseline);
    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "adv_m2_type_view_race");
}

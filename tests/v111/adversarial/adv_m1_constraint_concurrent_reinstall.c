/* M1.C adversarial: concurrent CHECK hook readers vs a writer that repeatedly
 * reinstalls allow/deny views (new view_epoch each install) and updates the
 * gate tuple. Invariants: an allowed request runs the target exactly once;
 * denied/version-changed/stale requests never run it and record a fault fact;
 * no request is allowed under the deny view; counters reconcile exactly.
 *
 * Coverage is deterministic: before the free-running churn, two bounded
 * phases (pthread barriers) hold the allow view and then the deny view so
 * every run observes both allow and deny outcomes and proves the deny view
 * never runs the target. The churn phase then races the writer against the
 * readers without any liveness expectation on a particular mix of outcomes.
 * A bounded-snapshot retry loss is a legal fail-closed outcome in two places:
 * the constraint hook (E_UNJUDGED / MISSING_COVERAGE, counted as undecidable
 * by the hook) and the gate's installed-version read (E_NOT_READY / NOT_READY,
 * hook not reached). Neither may run the target; both must be counted in the
 * gate's faults and reconciled with the hook statistics.
 */
#include "unit/m1_constraint_test_util.h"

#include <stdatomic.h>

#define ADV_WORKERS 4
#define ADV_ITERS 150
#define ADV_ALLOW_ITERS 16
#define ADV_DENY_ITERS 16

typedef struct adv_ctx {
    m1cu_env *e;
    lv_cell_id task;
    lv_allow_view_info allow_v;
    lv_allow_view_info deny_v;
    /* Bounded phase handshake (workers + main) and churn release (workers +
     * writer + main). No sleep or timeout is used anywhere. */
    pthread_barrier_t phase_bar;
    pthread_barrier_t churn_bar;
    _Atomic int stop;
    _Atomic int bad_outcome;
    _Atomic int writer_fail;
    _Atomic int main_fail;
    _Atomic int ok_count;
    _Atomic int deny_count;
    _Atomic int gate_changed;
    _Atomic int hook_version;
    _Atomic int missing_cov;
    _Atomic int gate_unstable;
    _Atomic int attempts;
    _Atomic int writer_ops;
} adv_ctx;

/* One writer installation: compile-install a view, then move the gate tuple
 * to the returned epoch. Returns 0 and records writer_fail on error. */
static int adv_writer_step(adv_ctx *c, int *use_deny) {
    lv_allow_binding b;
    lv_err err;
    memset(&b, 0, sizeof(b));
    err = m1cu_install(c->e, c->task,
                       *use_deny ? &c->deny_v : &c->allow_v, &b);
    if (err != LV_OK) {
        atomic_store_explicit(&c->writer_fail, 1, memory_order_relaxed);
        return 0;
    }
    err = m1cu_set_versions(c->e, c->task, b.view_epoch,
                            b.constraint_version);
    if (err != LV_OK) {
        atomic_store_explicit(&c->writer_fail, 2, memory_order_relaxed);
        return 0;
    }
    *use_deny = !*use_deny;
    atomic_fetch_add_explicit(&c->writer_ops, 1, memory_order_relaxed);
    return 1;
}

static void *writer_main(void *arg) {
    adv_ctx *c = (adv_ctx *)arg;
    int use_deny = 0;
    int ok;
    /* One bounded step before the churn release: it guarantees the writer
     * made progress (wops > 0) regardless of scheduling. Workers are parked
     * at churn_bar, so this only picks the initial churn view. */
    ok = adv_writer_step(c, &use_deny);
    pthread_barrier_wait(&c->churn_bar);
    if (!ok) {
        return NULL;
    }
    while (atomic_load_explicit(&c->stop, memory_order_acquire) == 0) {
        if (!adv_writer_step(c, &use_deny)) {
            break;
        }
    }
    return NULL;
}

/* One worker request. Classifies the outcome and checks the safety
 * invariants: an allowed result must have run the target exactly once under
 * the allow view; a denied result must not have run it and must come from the
 * deny view; stale/version-changed outcomes must not have run it either. */
static void adv_attempt(adv_ctx *c) {
    m1cu_env *e = c->e;
    lv_allow_binding snap;
    lv_handle target;
    lv_gate_request req;
    m1cu_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err;
    memset(&snap, 0, sizeof(snap));
    err = e->ops->get_binding(e->ops->ctx, &c->task, &snap, &e->diag);
    if (err != LV_OK) {
        atomic_store_explicit(&c->bad_outcome, 1, memory_order_relaxed);
        return;
    }
    err = m1cu_issue(e, c->task, 0x3C00u, &target);
    if (err != LV_OK) {
        atomic_store_explicit(&c->bad_outcome, 2, memory_order_relaxed);
        return;
    }
    err = m1cu_request(e, c->task, target, 0x3C00u,
                       (uint32_t)LV_EFFECT_NONE, 0u, &req);
    if (err != LV_OK) {
        atomic_store_explicit(&c->bad_outcome, 2, memory_order_relaxed);
        return;
    }
    m1cu_fill_versions(&req, snap.view_epoch, snap.constraint_version);
    atomic_fetch_add_explicit(&c->attempts, 1, memory_order_relaxed);
    err = m1cu_invoke(e, &req, &obs, &report, &diag);
    if (err == LV_OK) {
        if (obs.calls != 1 || obs.effects != 1 ||
            report.outcome != (uint32_t)LV_FINISH_PERFORMED ||
            snap.view_id != c->allow_v.view_id) {
            atomic_store_explicit(&c->bad_outcome, 3, memory_order_relaxed);
        }
        atomic_fetch_add_explicit(&c->ok_count, 1, memory_order_relaxed);
    } else if (err == LV_E_OUT_OF_SCOPE &&
               diag.reason == LV_REASON_OUT_OF_SCOPE) {
        if (obs.calls != 0 || obs.effects != 0 ||
            report.outcome != (uint32_t)LV_FINISH_NOT_PERFORMED ||
            snap.view_id != c->deny_v.view_id) {
            atomic_store_explicit(&c->bad_outcome, 4, memory_order_relaxed);
        }
        atomic_fetch_add_explicit(&c->deny_count, 1, memory_order_relaxed);
    } else if (err == LV_E_CONSTRAINT_CHANGED) {
        if (diag.reason != LV_REASON_VERSION_MISMATCH || obs.calls != 0 ||
            obs.effects != 0 ||
            report.outcome != (uint32_t)LV_FINISH_NOT_PERFORMED) {
            atomic_store_explicit(&c->bad_outcome, 5, memory_order_relaxed);
        }
        atomic_fetch_add_explicit(&c->gate_changed, 1, memory_order_relaxed);
    } else if (err == LV_E_UNJUDGED &&
               diag.reason == LV_REASON_VERSION_MISMATCH) {
        if (obs.calls != 0 || obs.effects != 0 ||
            report.outcome != (uint32_t)LV_FINISH_NOT_PERFORMED) {
            atomic_store_explicit(&c->bad_outcome, 6, memory_order_relaxed);
        }
        atomic_fetch_add_explicit(&c->hook_version, 1, memory_order_relaxed);
    } else if (err == LV_E_UNJUDGED &&
               diag.reason == LV_REASON_MISSING_COVERAGE) {
        /* Legal fail-closed outcome: the hook's bounded seqlock snapshot of
         * the binding could not be read consistently while the writer was
         * reinstalling. The target must not run; the hook counts it as
         * undecidable and the gate records a fault fact. */
        if (obs.calls != 0 || obs.effects != 0 ||
            report.outcome != (uint32_t)LV_FINISH_NOT_PERFORMED) {
            atomic_store_explicit(&c->bad_outcome, 8, memory_order_relaxed);
        }
        atomic_fetch_add_explicit(&c->missing_cov, 1, memory_order_relaxed);
    } else if (err == LV_E_NOT_READY &&
               diag.reason == LV_REASON_NOT_READY) {
        /* Legal fail-closed outcome: the gate's bounded seqlock snapshot of
         * the installed version tuple could not be read consistently while
         * set_versions was updating it. The hook was not reached and the
         * target must not run; the gate records a fault fact. */
        if (obs.calls != 0 || obs.effects != 0 ||
            report.outcome != (uint32_t)LV_FINISH_NOT_PERFORMED) {
            atomic_store_explicit(&c->bad_outcome, 9, memory_order_relaxed);
        }
        atomic_fetch_add_explicit(&c->gate_unstable, 1, memory_order_relaxed);
    } else {
        atomic_store_explicit(&c->bad_outcome, 7, memory_order_relaxed);
    }
}

static void *worker_main(void *arg) {
    adv_ctx *c = (adv_ctx *)arg;
    int i;

    /* Deterministic allow coverage phase: main has installed the allow view
     * and its gate tuple before releasing this barrier. */
    pthread_barrier_wait(&c->phase_bar);
    for (i = 0; i < ADV_ALLOW_ITERS; ++i) {
        adv_attempt(c);
    }
    pthread_barrier_wait(&c->phase_bar);

    /* Deterministic deny coverage phase: main installs deny between the two
     * barriers; every request here must be denied without running target. */
    pthread_barrier_wait(&c->phase_bar);
    for (i = 0; i < ADV_DENY_ITERS; ++i) {
        adv_attempt(c);
    }
    pthread_barrier_wait(&c->phase_bar);

    /* Free-running concurrent reinstall churn. Only safety/accounting is
     * asserted for this phase; outcome mix is scheduling-dependent. */
    pthread_barrier_wait(&c->churn_bar);
    for (i = 0; i < ADV_ITERS; ++i) {
        adv_attempt(c);
    }
    return NULL;
}

int main(void) {
    m1cu_result r;
    m1cu_env e;
    adv_ctx c;
    pthread_t workers[ADV_WORKERS];
    pthread_t writer;
    lv_allow_entry allow_e = m1cu_allow(LVMPS_ALLOW_ANY, 0u, 0u);
    lv_allow_entry deny_e = m1cu_deny(LVMPS_ALLOW_ANY, 0u, 0u);
    lv_allow_binding b0;
    lv_allow_binding b_end;
    lv_gate_versions gv_end;
    lv_constraint_stats s0, s1;
    lv_err err;
    int i;
    uint32_t f0, f1;
    int ok_a, denied_a, gch_a, hver_a, miss_a, gu_a;
    int ok_d, denied_d, gch_d, hver_d, miss_d, gu_d;
    memset(&r, 0, sizeof(r));
    memset(&c, 0, sizeof(c));
    memset(&b0, 0, sizeof(b0));
    memset(&b_end, 0, sizeof(b_end));
    memset(&gv_end, 0, sizeof(gv_end));
    memset(&s0, 0, sizeof(s0));
    memset(&s1, 0, sizeof(s1));

    err = m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 2048u);
    if (err == LV_OK) err = m1cu_make_task(&e, 16u, 8u, &c.task);
    if (err == LV_OK) err = m1cu_compile(&e, &allow_e, 1u, &c.allow_v);
    if (err == LV_OK) err = m1cu_compile(&e, &deny_e, 1u, &c.deny_v);
    if (err == LV_OK) err = m1cu_install(&e, c.task, &c.allow_v, &b0);
    if (err == LV_OK) {
        err = m1cu_set_versions(&e, c.task, b0.view_epoch,
                                b0.constraint_version);
    }
    m1cu_check(&r, "setup", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        (void)m1cu_stop(&e);
        return m1cu_finish(&r, "constraint_concurrent_reinstall");
    }
    c.e = &e;
    s0.struct_size = (uint32_t)sizeof(s0);
    s1.struct_size = (uint32_t)sizeof(s1);
    (void)e.ops->stats(e.ops->ctx, &s0, &e.diag);
    f0 = m1cu_fault_count(&e);

    if (pthread_barrier_init(&c.phase_bar, NULL, ADV_WORKERS + 1) != 0) {
        m1cu_check(&r, "barrier_init", 0, "phase failed");
        (void)m1cu_stop(&e);
        return m1cu_finish(&r, "constraint_concurrent_reinstall");
    }
    if (pthread_barrier_init(&c.churn_bar, NULL, ADV_WORKERS + 2) != 0) {
        m1cu_check(&r, "barrier_init", 0, "churn failed");
        (void)pthread_barrier_destroy(&c.phase_bar);
        (void)m1cu_stop(&e);
        return m1cu_finish(&r, "constraint_concurrent_reinstall");
    }
    for (i = 0; i < ADV_WORKERS; ++i) {
        (void)pthread_create(&workers[i], NULL, worker_main, &c);
    }

    /* Phase 1: allow view is already installed and bound to the gate tuple. */
    pthread_barrier_wait(&c.phase_bar);
    pthread_barrier_wait(&c.phase_bar);
    ok_a = atomic_load_explicit(&c.ok_count, memory_order_relaxed);
    denied_a = atomic_load_explicit(&c.deny_count, memory_order_relaxed);
    gch_a = atomic_load_explicit(&c.gate_changed, memory_order_relaxed);
    hver_a = atomic_load_explicit(&c.hook_version, memory_order_relaxed);
    miss_a = atomic_load_explicit(&c.missing_cov, memory_order_relaxed);
    gu_a = atomic_load_explicit(&c.gate_unstable, memory_order_relaxed);

    /* Switch to the deny view while workers are parked at the next barrier. */
    err = m1cu_install(&e, c.task, &c.deny_v, &b0);
    if (err == LV_OK) {
        err = m1cu_set_versions(&e, c.task, b0.view_epoch,
                                b0.constraint_version);
    }
    if (err != LV_OK) {
        atomic_store_explicit(&c.main_fail, 1, memory_order_relaxed);
    }

    /* Phase 2: deny view is installed and bound to the gate tuple. */
    pthread_barrier_wait(&c.phase_bar);
    pthread_barrier_wait(&c.phase_bar);
    ok_d = atomic_load_explicit(&c.ok_count, memory_order_relaxed);
    denied_d = atomic_load_explicit(&c.deny_count, memory_order_relaxed);
    gch_d = atomic_load_explicit(&c.gate_changed, memory_order_relaxed);
    hver_d = atomic_load_explicit(&c.hook_version, memory_order_relaxed);
    miss_d = atomic_load_explicit(&c.missing_cov, memory_order_relaxed);
    gu_d = atomic_load_explicit(&c.gate_unstable, memory_order_relaxed);

    /* Restore the allow view as the starting point of the churn phase. */
    err = m1cu_install(&e, c.task, &c.allow_v, &b0);
    if (err == LV_OK) {
        err = m1cu_set_versions(&e, c.task, b0.view_epoch,
                                b0.constraint_version);
    }
    if (err != LV_OK) {
        atomic_store_explicit(&c.main_fail, 2, memory_order_relaxed);
    }
    (void)pthread_create(&writer, NULL, writer_main, &c);
    pthread_barrier_wait(&c.churn_bar);
    for (i = 0; i < ADV_WORKERS; ++i) {
        (void)pthread_join(workers[i], NULL);
    }
    atomic_store_explicit(&c.stop, 1, memory_order_release);
    (void)pthread_join(writer, NULL);
    (void)pthread_barrier_destroy(&c.phase_bar);
    (void)pthread_barrier_destroy(&c.churn_bar);

    f1 = m1cu_fault_count(&e);
    (void)e.ops->stats(e.ops->ctx, &s1, &e.diag);
    int attempts = atomic_load(&c.attempts);
    int ok = atomic_load(&c.ok_count);
    int denied = atomic_load(&c.deny_count);
    int gch = atomic_load(&c.gate_changed);
    int hver = atomic_load(&c.hook_version);
    int miss = atomic_load(&c.missing_cov);
    int gu = atomic_load(&c.gate_unstable);
    int wops = atomic_load(&c.writer_ops);
    m1cu_check(&r, "no_bad_outcomes",
               atomic_load(&c.bad_outcome) == 0 &&
                   atomic_load(&c.writer_fail) == 0 &&
                   atomic_load(&c.main_fail) == 0,
               "bad=%d writer_fail=%d main_fail=%d",
               atomic_load(&c.bad_outcome), atomic_load(&c.writer_fail),
               atomic_load(&c.main_fail));
    m1cu_check(&r, "all_attempts_classified",
               attempts == ADV_WORKERS * (ADV_ALLOW_ITERS + ADV_DENY_ITERS +
                                          ADV_ITERS) &&
                   ok + denied + gch + hver + miss + gu == attempts,
               "attempts=%d ok=%d denied=%d gate_changed=%d hook_version=%d "
               "missing=%d gate_unstable=%d",
               attempts, ok, denied, gch, hver, miss, gu);
    /* Deterministic coverage: every allow-phase request succeeded under the
     * allow view; every deny-phase request was denied under the deny view and
     * never ran the target. The churn phase only needs the writer to have
     * made progress; its outcome mix is scheduling-dependent and is covered
     * by the safety/accounting checks above and below. */
    m1cu_check(&r, "allowed_never_under_deny_and_denied_observed",
               ok_a == ADV_WORKERS * ADV_ALLOW_ITERS && denied_a == 0 &&
                   gch_a == 0 && hver_a == 0 && miss_a == 0 && gu_a == 0 &&
                   ok_d - ok_a == 0 &&
                   denied_d - denied_a == ADV_WORKERS * ADV_DENY_ITERS &&
                   gch_d - gch_a == 0 && hver_d - hver_a == 0 &&
                   miss_d - miss_a == 0 && gu_d - gu_a == 0 && wops > 0,
               "allow_phase=%d/%d deny_phase=%d/%d churn_ok=%d "
               "churn_denied=%d stale=%d missing=%d gate_unstable=%d "
               "writes=%d",
               ok_a, ADV_WORKERS * ADV_ALLOW_ITERS,
               denied_d - denied_a, ADV_WORKERS * ADV_DENY_ITERS, ok - ok_d,
               denied - denied_d, gch + hver, miss, gu, wops);
    /* Hook counters count hook decisions, not admissions: a request whose hook
     * allowed may still fail commit with E_CONSTRAINT_CHANGED when the writer
     * moved the gate tuple between hook evaluation and commit. Hence
     * allowed_delta - ok is bounded by gate_changed; denied/undecidable are
     * exact hook outcomes (undecidable = hook version mismatch + fail-closed
     * missing-coverage snapshot loss); checks == allowed+denied+undecidable. */
    m1cu_check(&r, "stats_reconcile",
               (int)(s1.allowed - s0.allowed) >= ok &&
                   (int)(s1.allowed - s0.allowed) - ok <= gch &&
                   (int)(s1.denied - s0.denied) == denied &&
                   (int)(s1.undecidable - s0.undecidable) == hver + miss &&
                   (int)(s1.checks - s0.checks) ==
                       (int)(s1.allowed - s0.allowed) +
                           (int)(s1.denied - s0.denied) +
                           (int)(s1.undecidable - s0.undecidable) &&
                   (int)(s1.views_compiled - s0.views_compiled) == 0,
               "allowed=%llu/%d denied=%llu/%d undec=%llu/%d (hver=%d "
               "missing=%d) checks=%llu/%d gate_changed=%d",
               (unsigned long long)(s1.allowed - s0.allowed), ok,
               (unsigned long long)(s1.denied - s0.denied), denied,
               (unsigned long long)(s1.undecidable - s0.undecidable), hver + miss,
               hver, miss, (unsigned long long)(s1.checks - s0.checks),
               ok + denied + hver + miss, gch);
    m1cu_check(&r, "fault_facts_reconcile",
               (int)(f1 - f0) == attempts - ok &&
                   (int)(f1 - f0) == denied + gch + hver + miss + gu,
               "faults=%u expected=%d rejected=%d (gate_unstable=%d)",
               f1 - f0, attempts - ok, denied + gch + hver + miss + gu, gu);
    /* The version tuple was never removed during the run: after the writer
     * stopped, the gate's installed tuple must still equal the current
     * binding. This distinguishes bounded-snapshot retry loss from a lost
     * version node. */
    err = e.ops->get_binding(e.ops->ctx, &c.task, &b_end, &e.diag);
    if (err == LV_OK) {
        err = lvmps_gate_get_versions(e.gate, &c.task, &gv_end, &e.diag);
    }
    m1cu_check(&r, "final_binding_matches_gate_tuple",
               err == LV_OK && gv_end.view_epoch == b_end.view_epoch &&
                   gv_end.constraint_version == b_end.constraint_version,
               "err=%s binding_epoch=%llu gate_epoch=%llu",
               lvmps_err_name(err),
               (unsigned long long)b_end.view_epoch,
               (unsigned long long)gv_end.view_epoch);
    err = m1cu_stop(&e);
    m1cu_check(&r, "stop_clean", err == LV_OK, "err=%s", lvmps_err_name(err));
    return m1cu_finish(&r, "constraint_concurrent_reinstall");
}

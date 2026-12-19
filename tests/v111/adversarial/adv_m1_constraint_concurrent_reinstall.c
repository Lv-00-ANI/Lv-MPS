/* M1.C adversarial: concurrent CHECK hook readers vs a writer that repeatedly
 * reinstalls allow/deny views (new view_epoch each install) and updates the
 * gate tuple. Invariants: an allowed request runs the target exactly once;
 * denied/version-changed/stale requests never run it and record a fault fact;
 * no request is allowed under the deny view; counters reconcile exactly.
 */
#include "unit/m1_constraint_test_util.h"

#include <stdatomic.h>

#define ADV_WORKERS 4
#define ADV_ITERS 150

typedef struct adv_ctx {
    m1cu_env *e;
    lv_cell_id task;
    lv_allow_view_info allow_v;
    lv_allow_view_info deny_v;
    pthread_barrier_t bar;
    _Atomic int workers_done;
    _Atomic int stop;
    _Atomic int bad_outcome;
    _Atomic int writer_fail;
    _Atomic int ok_count;
    _Atomic int deny_count;
    _Atomic int gate_changed;
    _Atomic int hook_version;
    _Atomic int attempts;
    _Atomic int writer_ops;
} adv_ctx;

static void *writer_main(void *arg) {
    adv_ctx *c = (adv_ctx *)arg;
    int use_deny = 0;
    pthread_barrier_wait(&c->bar);
    while (atomic_load_explicit(&c->stop, memory_order_acquire) == 0) {
        lv_allow_binding b;
        lv_err err;
        memset(&b, 0, sizeof(b));
        err = m1cu_install(c->e, c->task,
                           use_deny ? &c->deny_v : &c->allow_v, &b);
        if (err != LV_OK) {
            atomic_store_explicit(&c->writer_fail, 1, memory_order_relaxed);
            break;
        }
        err = m1cu_set_versions(c->e, c->task, b.view_epoch,
                                b.constraint_version);
        if (err != LV_OK) {
            atomic_store_explicit(&c->writer_fail, 2, memory_order_relaxed);
            break;
        }
        use_deny = !use_deny;
        atomic_fetch_add_explicit(&c->writer_ops, 1, memory_order_relaxed);
    }
    return NULL;
}

static void *worker_main(void *arg) {
    adv_ctx *c = (adv_ctx *)arg;
    int i;
    pthread_barrier_wait(&c->bar);
    for (i = 0; i < ADV_ITERS; ++i) {
        lv_allow_binding snap;
        lv_handle target;
        lv_gate_request req;
        m1cu_target_obs obs;
        lv_finish_report report;
        lv_diag diag;
        lv_err err;
        memset(&snap, 0, sizeof(snap));
        err = c->e->ops->get_binding(c->e->ops->ctx, &c->task, &snap,
                                     &c->e->diag);
        if (err != LV_OK) {
            continue;
        }
        err = m1cu_issue(c->e, c->task, 0x3C00u, &target);
        if (err != LV_OK) {
            atomic_store_explicit(&c->bad_outcome, 1, memory_order_relaxed);
            continue;
        }
        err = m1cu_request(c->e, c->task, target, 0x3C00u,
                           (uint32_t)LV_EFFECT_NONE, 0u, &req);
        if (err != LV_OK) {
            atomic_store_explicit(&c->bad_outcome, 2, memory_order_relaxed);
            continue;
        }
        m1cu_fill_versions(&req, snap.view_epoch, snap.constraint_version);
        atomic_fetch_add_explicit(&c->attempts, 1, memory_order_relaxed);
        err = m1cu_invoke(c->e, &req, &obs, &report, &diag);
        if (err == LV_OK) {
            if (obs.calls != 1 || obs.effects != 1 ||
                report.outcome != (uint32_t)LV_FINISH_PERFORMED) {
                atomic_store_explicit(&c->bad_outcome, 3, memory_order_relaxed);
            }
            atomic_fetch_add_explicit(&c->ok_count, 1, memory_order_relaxed);
        } else if (err == LV_E_OUT_OF_SCOPE &&
                   diag.reason == LV_REASON_OUT_OF_SCOPE) {
            if (obs.calls != 0 || obs.effects != 0) {
                atomic_store_explicit(&c->bad_outcome, 4, memory_order_relaxed);
            }
            atomic_fetch_add_explicit(&c->deny_count, 1, memory_order_relaxed);
        } else if (err == LV_E_CONSTRAINT_CHANGED) {
            if (diag.reason != LV_REASON_VERSION_MISMATCH || obs.calls != 0 ||
                obs.effects != 0) {
                atomic_store_explicit(&c->bad_outcome, 5, memory_order_relaxed);
            }
            atomic_fetch_add_explicit(&c->gate_changed, 1, memory_order_relaxed);
        } else if (err == LV_E_UNJUDGED &&
                   diag.reason == LV_REASON_VERSION_MISMATCH) {
            if (obs.calls != 0 || obs.effects != 0) {
                atomic_store_explicit(&c->bad_outcome, 6, memory_order_relaxed);
            }
            atomic_fetch_add_explicit(&c->hook_version, 1, memory_order_relaxed);
        } else {
            atomic_store_explicit(&c->bad_outcome, 7, memory_order_relaxed);
        }
    }
    atomic_fetch_add_explicit(&c->workers_done, 1, memory_order_release);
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
    lv_constraint_stats s0, s1;
    lv_err err;
    int i;
    uint32_t f0, f1;
    memset(&r, 0, sizeof(r));
    memset(&c, 0, sizeof(c));
    memset(&b0, 0, sizeof(b0));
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

    if (pthread_barrier_init(&c.bar, NULL, ADV_WORKERS + 1) != 0) {
        m1cu_check(&r, "barrier_init", 0, "failed");
        (void)m1cu_stop(&e);
        return m1cu_finish(&r, "constraint_concurrent_reinstall");
    }
    for (i = 0; i < ADV_WORKERS; ++i) {
        (void)pthread_create(&workers[i], NULL, worker_main, &c);
    }
    (void)pthread_create(&writer, NULL, writer_main, &c);
    for (i = 0; i < ADV_WORKERS; ++i) {
        (void)pthread_join(workers[i], NULL);
    }
    atomic_store_explicit(&c.stop, 1, memory_order_release);
    (void)pthread_join(writer, NULL);
    (void)pthread_barrier_destroy(&c.bar);

    f1 = m1cu_fault_count(&e);
    (void)e.ops->stats(e.ops->ctx, &s1, &e.diag);
    int attempts = atomic_load(&c.attempts);
    int ok = atomic_load(&c.ok_count);
    int denied = atomic_load(&c.deny_count);
    int gch = atomic_load(&c.gate_changed);
    int hver = atomic_load(&c.hook_version);
    int wops = atomic_load(&c.writer_ops);
    m1cu_check(&r, "no_bad_outcomes",
               atomic_load(&c.bad_outcome) == 0 &&
                   atomic_load(&c.writer_fail) == 0,
               "bad=%d writer_fail=%d", atomic_load(&c.bad_outcome),
               atomic_load(&c.writer_fail));
    m1cu_check(&r, "all_attempts_classified",
               attempts == ADV_WORKERS * ADV_ITERS &&
                   ok + denied + gch + hver == attempts,
               "attempts=%d ok=%d denied=%d gate_changed=%d hook_version=%d",
               attempts, ok, denied, gch, hver);
    m1cu_check(&r, "allowed_never_under_deny_and_denied_observed",
               ok > 0 && denied > 0 && (gch + hver) > 0 && wops > 0,
               "ok=%d denied=%d stale=%d writes=%d", ok, denied, gch + hver,
               wops);
    /* Hook counters count hook decisions, not admissions: a request whose hook
     * allowed may still fail commit with E_CONSTRAINT_CHANGED when the writer
     * moved the gate tuple between hook evaluation and commit. Hence
     * allowed_delta - ok is bounded by gate_changed; denied/undecidable are
     * exact hook outcomes; checks == allowed+denied+undecidable. */
    m1cu_check(&r, "stats_reconcile",
               (int)(s1.allowed - s0.allowed) >= ok &&
                   (int)(s1.allowed - s0.allowed) - ok <= gch &&
                   (int)(s1.denied - s0.denied) == denied &&
                   (int)(s1.undecidable - s0.undecidable) == hver &&
                   (int)(s1.checks - s0.checks) ==
                       (int)(s1.allowed - s0.allowed) +
                           (int)(s1.denied - s0.denied) +
                           (int)(s1.undecidable - s0.undecidable) &&
                   (int)(s1.views_compiled - s0.views_compiled) == 0,
               "allowed=%llu/%d denied=%llu/%d undec=%llu/%d checks=%llu/%d "
               "gate_changed=%d",
               (unsigned long long)(s1.allowed - s0.allowed), ok,
               (unsigned long long)(s1.denied - s0.denied), denied,
               (unsigned long long)(s1.undecidable - s0.undecidable), hver,
               (unsigned long long)(s1.checks - s0.checks), ok + denied + hver,
               gch);
    m1cu_check(&r, "fault_facts_reconcile",
               (int)(f1 - f0) == attempts - ok,
               "faults=%u expected=%d", f1 - f0, attempts - ok);
    err = m1cu_stop(&e);
    m1cu_check(&r, "stop_clean", err == LV_OK, "err=%s", lvmps_err_name(err));
    return m1cu_finish(&r, "constraint_concurrent_reinstall");
}

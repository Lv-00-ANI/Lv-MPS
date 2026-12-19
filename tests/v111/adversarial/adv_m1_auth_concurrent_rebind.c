/* M1.C adversarial: concurrent AUTH hook readers vs a writer that repeatedly
 * rebinds (monotonic auth_version, binding_gen/task_gen fixed) and updates the
 * gate tuple. Invariants: no torn decision ever allows without a matching
 * binding; an allowed request executes the target exactly once; a rejected
 * request never runs the target; stats/fault counters reconcile exactly.
 */
#include "unit/m1_auth_test_util.h"

#include <stdatomic.h>

#define ADV_WORKERS 4
#define ADV_ITERS 150

typedef struct adv_ctx {
    m1au_env *e;
    lv_cell_id task;
    pthread_barrier_t bar;
    _Atomic int workers_done;
    _Atomic int stop;
    _Atomic int writer_fail;
    _Atomic int bad_outcome;
    _Atomic int ok_count;
    _Atomic int hook_reject;
    _Atomic int gate_changed;
    _Atomic int attempts;
    _Atomic int writer_ops;
} adv_ctx;

static void *writer_main(void *arg) {
    adv_ctx *c = (adv_ctx *)arg;
    uint64_t policy = 100u;
    pthread_barrier_wait(&c->bar);
    while (atomic_load_explicit(&c->stop, memory_order_acquire) == 0) {
        lv_auth_binding_record b;
        lv_err err;
        memset(&b, 0, sizeof(b));
        err = m1au_bind(c->e, c->task, policy++, 3u, 5u, &b);
        if (err != LV_OK) {
            atomic_store_explicit(&c->writer_fail, 1, memory_order_relaxed);
            break;
        }
        err = m1au_set_versions(c->e, c->task, 1u, 1u, 3u, 5u, b.auth_version);
        if (err != LV_OK) {
            atomic_store_explicit(&c->writer_fail, 2, memory_order_relaxed);
            break;
        }
        atomic_fetch_add_explicit(&c->writer_ops, 1, memory_order_relaxed);
    }
    return NULL;
}

static void *worker_main(void *arg) {
    adv_ctx *c = (adv_ctx *)arg;
    int i;
    pthread_barrier_wait(&c->bar);
    for (i = 0; i < ADV_ITERS; ++i) {
        lv_auth_binding_record snap;
        lv_handle target;
        lv_gate_request req;
        m1au_target_obs obs;
        lv_finish_report report;
        lv_diag diag;
        lv_err err;
        memset(&snap, 0, sizeof(snap));
        err = c->e->ops->get_binding(c->e->ops->ctx, &c->task, &snap,
                                     &c->e->diag);
        if (err != LV_OK) {
            continue;
        }
        err = m1au_issue(c->e, c->task, 0x3900u, &target);
        if (err != LV_OK) {
            atomic_store_explicit(&c->bad_outcome, 1, memory_order_relaxed);
            continue;
        }
        err = m1au_request(c->e, c->task, target, 0x3900u,
                           (uint32_t)LV_EFFECT_NONE, 0u, &req);
        if (err != LV_OK) {
            atomic_store_explicit(&c->bad_outcome, 2, memory_order_relaxed);
            continue;
        }
        m1au_fill_versions(&req, 1u, 1u, snap.binding_gen, snap.task_gen,
                           snap.auth_version);
        atomic_fetch_add_explicit(&c->attempts, 1, memory_order_relaxed);
        err = m1au_invoke(c->e, &req, &obs, &report, &diag);
        if (err == LV_OK) {
            if (obs.calls != 1 || obs.effects != 1 ||
                report.outcome != (uint32_t)LV_FINISH_PERFORMED) {
                atomic_store_explicit(&c->bad_outcome, 3, memory_order_relaxed);
            }
            atomic_fetch_add_explicit(&c->ok_count, 1, memory_order_relaxed);
        } else if (err == LV_E_UNJUDGED &&
                   diag.reason == LV_REASON_AUTH_MISSING) {
            if (obs.calls != 0 || obs.effects != 0) {
                atomic_store_explicit(&c->bad_outcome, 4, memory_order_relaxed);
            }
            atomic_fetch_add_explicit(&c->hook_reject, 1, memory_order_relaxed);
        } else if (err == LV_E_CONSTRAINT_CHANGED) {
            if (diag.reason != LV_REASON_VERSION_MISMATCH || obs.calls != 0 ||
                obs.effects != 0) {
                atomic_store_explicit(&c->bad_outcome, 5, memory_order_relaxed);
            }
            atomic_fetch_add_explicit(&c->gate_changed, 1, memory_order_relaxed);
        } else {
            atomic_store_explicit(&c->bad_outcome, 6, memory_order_relaxed);
        }
    }
    atomic_fetch_add_explicit(&c->workers_done, 1, memory_order_release);
    return NULL;
}

int main(void) {
    m1au_result r;
    m1au_env e;
    adv_ctx c;
    pthread_t workers[ADV_WORKERS];
    pthread_t writer;
    lv_auth_binding_record init_b;
    lv_kernel_auth_stats s0, s1;
    lv_err err;
    int i;
    uint32_t f0, f1;
    memset(&r, 0, sizeof(r));
    memset(&c, 0, sizeof(c));
    memset(&s0, 0, sizeof(s0));
    memset(&s1, 0, sizeof(s1));
    memset(&init_b, 0, sizeof(init_b));

    err = m1au_start(&e, LV_GATE_REQUIRE_AUTH, 1024u);
    m1au_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m1au_finish(&r, "auth_concurrent_rebind");
    }
    err = m1au_make_task(&e, 16u, 8u, &c.task);
    if (err == LV_OK) err = m1au_bind(&e, c.task, 1u, 3u, 5u, &init_b);
    if (err == LV_OK) {
        err = m1au_set_versions(&e, c.task, 1u, 1u, 3u, 5u, init_b.auth_version);
    }
    if (err != LV_OK) {
        m1au_check(&r, "setup", 0, "err=%s", lvmps_err_name(err));
        (void)m1au_stop(&e);
        return m1au_finish(&r, "auth_concurrent_rebind");
    }
    c.e = &e;
    s0.struct_size = (uint32_t)sizeof(s0);
    s1.struct_size = (uint32_t)sizeof(s1);
    (void)e.ops->stats(e.ops->ctx, &s0, &e.diag);
    f0 = m1au_fault_count(&e);

    if (pthread_barrier_init(&c.bar, NULL, ADV_WORKERS + 1) != 0) {
        m1au_check(&r, "barrier_init", 0, "failed");
        (void)m1au_stop(&e);
        return m1au_finish(&r, "auth_concurrent_rebind");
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

    f1 = m1au_fault_count(&e);
    (void)e.ops->stats(e.ops->ctx, &s1, &e.diag);
    int attempts = atomic_load(&c.attempts);
    int ok = atomic_load(&c.ok_count);
    int hook_rej = atomic_load(&c.hook_reject);
    int gate_ch = atomic_load(&c.gate_changed);
    int wops = atomic_load(&c.writer_ops);
    m1au_check(&r, "no_bad_outcomes",
               atomic_load(&c.bad_outcome) == 0 &&
                   atomic_load(&c.writer_fail) == 0,
               "bad=%d writer_fail=%d", atomic_load(&c.bad_outcome),
               atomic_load(&c.writer_fail));
    m1au_check(&r, "all_attempts_classified",
               attempts == ADV_WORKERS * ADV_ITERS &&
                   ok + hook_rej + gate_ch == attempts,
               "attempts=%d ok=%d hook_rej=%d gate_changed=%d", attempts, ok,
               hook_rej, gate_ch);
    /* Hook allows count AUTH hook decisions: an allowed request can still fail
     * gate commit with E_CONSTRAINT_CHANGED when the writer moved the gate
     * tuple between hook evaluation and commit, so allows_delta >= ok and the
     * excess is bounded by gate_changed. Undecidable hook outcomes are exact. */
    m1au_check(&r, "stats_reconcile",
               (int)(s1.allows - s0.allows) >= ok &&
                   (int)(s1.allows - s0.allows) - ok <= gate_ch &&
                   (int)(s1.undecidable - s0.undecidable) == hook_rej &&
                   (int)(s1.binds - s0.binds) == wops && wops > 0 &&
                   s1.denies == 0u,
               "allows=%llu/%d gate_changed=%d undec=%llu/%d binds=%llu/%d",
               (unsigned long long)(s1.allows - s0.allows), ok, gate_ch,
               (unsigned long long)(s1.undecidable - s0.undecidable), hook_rej,
               (unsigned long long)(s1.binds - s0.binds), wops);
    m1au_check(&r, "fault_facts_reconcile",
               (int)(f1 - f0) == attempts - ok,
               "faults=%u ok=%d attempts=%d", f1 - f0, ok, attempts);
    m1au_check(&r, "some_requests_allowed_and_rejected",
               ok > 0 && (hook_rej + gate_ch) > 0,
               "ok=%d rejected=%d", ok, hook_rej + gate_ch);
    err = m1au_stop(&e);
    m1au_check(&r, "stop_clean", err == LV_OK, "err=%s", lvmps_err_name(err));
    return m1au_finish(&r, "auth_concurrent_rebind");
}

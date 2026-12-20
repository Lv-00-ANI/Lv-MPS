/* M10 WP-06 adversarial test: concurrent gate-origin observer delivery and
 * bounded explicit minimal fallback under observer failure. Checks: every
 * rejection / UNKNOWN is delivered exactly once and intact; counters
 * reconcile; a full minimal log neither overwrites nor removes existing
 * facts; every rejection keeps its original error/reason/flags discipline. */
#define _POSIX_C_SOURCE 200809L
#include "unit/m10_gate_fault_test_util.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define ADV_THREADS 8
#define ADV_ROUNDS 32

typedef struct adv_obs {
    _Atomic uint64_t calls;
    _Atomic uint64_t blocks;
    _Atomic uint64_t unknowns;
    _Atomic uint64_t bad;
} adv_obs;

static void adv_obs_init(adv_obs *o) {
    memset(o, 0, sizeof(*o));
    atomic_init(&o->calls, 0u);
    atomic_init(&o->blocks, 0u);
    atomic_init(&o->unknowns, 0u);
    atomic_init(&o->bad, 0u);
}

static lv_err adv_observe(void *ctx, const lv_fault_fact *f, lv_diag *d) {
    adv_obs *o = (adv_obs *)ctx;
    static const uint8_t ev[] = {'u', 'n', 'k', '-', 'c'};
    (void)d;
    (void)atomic_fetch_add_explicit(&o->calls, 1u, memory_order_relaxed);
    if (f->struct_size != (uint32_t)sizeof(*f) ||
        f->record_version != LVMPS_FAULT_RECORD_VERSION_M6A ||
        f->flags != 0u ||
        (f->mode != (uint32_t)LV_MODE_RESTRICTED &&
         f->mode != (uint32_t)LV_MODE_UNRESTRICTED) ||
        !lvmps_cell_id_valid(f->subject) ||
        f->domain.realm != f->subject.realm ||
        f->domain.instance != f->subject.instance ||
        f->domain.generation != f->subject.generation ||
        f->execution_generation != f->subject.generation ||
        !lvmps_op_id_valid(f->op) || f->fallback_used != 0u ||
        f->affected_outbox != 0u || f->affected_pending != 0u ||
        f->component_id_hash !=
            lvmps_fnv1a64(LVMPS_GATE_COMPONENT_ID,
                          strlen(LVMPS_GATE_COMPONENT_ID)) ||
        f->component_version != LVMPS_GATE_COMPONENT_VERSION ||
        f->disposition_plugin_id_hash != 0u ||
        f->disposition_plugin_version != 0u ||
        f->disposition_plugin_path != 0u ||
        f->disposition_plugin_api != 0u) {
        (void)atomic_fetch_add_explicit(&o->bad, 1u, memory_order_relaxed);
    }
    if (f->phase == (uint32_t)LV_FAULT_PHASE_BLOCKED) {
        (void)atomic_fetch_add_explicit(&o->blocks, 1u, memory_order_relaxed);
        if (f->category != (uint32_t)LV_FAULT_CAT_MODE_VIOLATION ||
            f->reason != (uint32_t)LV_REASON_MODE_VIOLATION ||
            f->effect_state != (uint32_t)LV_FAULT_EFFECT_NO ||
            f->default_action != (uint32_t)LV_FAULT_ACTION_BLOCK ||
            f->actual_action != (uint32_t)LV_FAULT_ACTION_BLOCK ||
            f->commit_ref != 0u || f->evidence.len != 0u) {
            (void)atomic_fetch_add_explicit(&o->bad, 1u, memory_order_relaxed);
        }
    } else if (f->phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN) {
        (void)atomic_fetch_add_explicit(&o->unknowns, 1u, memory_order_relaxed);
        if (f->category != (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN ||
            f->reason != (uint32_t)LV_REASON_UNKNOWN_OUTCOME ||
            f->effect_state != (uint32_t)LV_FAULT_EFFECT_UNKNOWN ||
            f->default_action != (uint32_t)LV_FAULT_ACTION_PENDING ||
            f->actual_action != (uint32_t)LV_FAULT_ACTION_PENDING ||
            f->commit_ref == 0u ||
            f->evidence.kind != (uint32_t)LV_EVIDENCE_VERDICT ||
            f->evidence.version != 2u ||
            f->evidence.len != sizeof(ev) || f->evidence.data == NULL ||
            memcmp(f->evidence.data, ev, sizeof(ev)) != 0 ||
            f->evidence.digest != lvmps_fnv1a64(ev, sizeof(ev))) {
            (void)atomic_fetch_add_explicit(&o->bad, 1u, memory_order_relaxed);
        }
    } else {
        (void)atomic_fetch_add_explicit(&o->bad, 1u, memory_order_relaxed);
    }
    return LV_OK;
}

typedef struct adv_worker_arg {
    test_env *e;
    lv_gate *g;
    adv_obs *obs;
    int errors;
} adv_worker_arg;

static void *adv_worker(void *arg) {
    adv_worker_arg *w = (adv_worker_arg *)arg;
    static const uint8_t ev[] = {'u', 'n', 'k', '-', 'c'};
    int r;
    w->errors = 0;
    for (r = 0; r < ADV_ROUNDS; ++r) {
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        lv_finish_report rep;
        lv_err err;
        if (gf_env_req(w->g, w->e, &w->e->child, &req) != LV_OK) {
            w->errors += 1;
            continue;
        }
        req.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        err = lvmps_gate_admit(w->g, &req, &t, &d);
        if (err != LV_E_OUT_OF_SCOPE ||
            d.reason != LV_REASON_MODE_VIOLATION || d.flags != 0u ||
            t.ticket_id != 0u) {
            w->errors += 1;
        }
        if (gf_env_req(w->g, w->e, &w->e->child, &req) != LV_OK) {
            w->errors += 1;
            continue;
        }
        err = lvmps_gate_admit(w->g, &req, &t, &d);
        if (err != LV_OK) {
            w->errors += 1;
            continue;
        }
        memset(&rep, 0, sizeof(rep));
        rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
        rep.target_status = LV_OK;
        rep.evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
        rep.evidence.version = 2u;
        rep.evidence.data = ev;
        rep.evidence.len = sizeof(ev);
        err = lvmps_gate_finish(w->g, &t, &rep, &d);
        if (err != LV_OK || d.flags != 0u) {
            w->errors += 1;
        }
    }
    return NULL;
}

static void test_concurrent_delivery_exactly_once(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    adv_obs obs;
    lv_fault_observer ob;
    lv_gate *g = NULL;
    pthread_t th[ADV_THREADS];
    adv_worker_arg args[ADV_THREADS];
    int i;
    int errors = 0;
    lv_gate_stats s;
    uint64_t total = (uint64_t)ADV_THREADS * (uint64_t)ADV_ROUNDS;

    o.max_tickets = 16u;
    /* Each worker may hold one valid admission in flight until its UNKNOWN
     * finish. The Cell capacity must therefore cover all concurrent workers;
     * with the default child_max_inflight/quota of 8/4 some valid admits are
     * legitimately rejected at commit_reserve with E_POOL_FULL/CAPACITY and
     * produce real BLOCKED facts, which is a fixture capacity limit rather
     * than an observer/fault race. */
    o.child_quota = 64u;
    o.child_max_inflight = 64u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    adv_obs_init(&obs);
    memset(&ob, 0, sizeof(ob));
    ob.api_version = (uint32_t)LVMPS_FAULT_OBSERVER_API_VERSION;
    ob.struct_size = (uint32_t)sizeof(ob);
    ob.ctx = &obs;
    ob.observe = adv_observe;
    T_ERR(gf_gate_create_observed(&e, &ob, 0u, (uint32_t)(total + 16u), &g),
          LV_OK, "observed gate");
    for (i = 0; i < ADV_THREADS; ++i) {
        args[i].e = &e;
        args[i].g = g;
        args[i].obs = &obs;
        args[i].errors = 0;
        T_ERR(pthread_create(&th[i], NULL, adv_worker, &args[i]), 0,
              "pthread_create %d", i);
    }
    for (i = 0; i < ADV_THREADS; ++i) {
        (void)pthread_join(th[i], NULL);
        errors += args[i].errors;
    }
    T_CHECK(errors == 0, "all workers observed expected results (%d errors)",
            errors);
    T_CHECK(atomic_load(&obs.calls) == total * 2u,
            "one observer call per event (%llu want %llu)",
            (unsigned long long)atomic_load(&obs.calls),
            (unsigned long long)(total * 2u));
    T_CHECK(atomic_load(&obs.blocks) == total &&
                atomic_load(&obs.unknowns) == total,
            "blocks/unknowns exactly once (%llu/%llu want %llu)",
            (unsigned long long)atomic_load(&obs.blocks),
            (unsigned long long)atomic_load(&obs.unknowns),
            (unsigned long long)total);
    T_CHECK(atomic_load(&obs.bad) == 0u,
            "no torn/invalid fact ever observed (%llu)",
            (unsigned long long)atomic_load(&obs.bad));
    s = gf_stats(g);
    T_CHECK(s.rejected == total && s.admitted == total &&
                s.finished == total && s.in_flight == 0u &&
                s.reserved_units == 0u,
            "gate counters reconcile (%llu/%llu/%llu/%llu/%llu)",
            (unsigned long long)s.rejected, (unsigned long long)s.admitted,
            (unsigned long long)s.finished, (unsigned long long)s.in_flight,
            (unsigned long long)s.reserved_units);
    T_CHECK(s.fault_full_emits == total * 2u &&
                s.fault_minimal_fallbacks == 0u &&
                s.fault_observer_failures == 0u &&
                s.fault_minimal_emit_failures == 0u &&
                s.fault_emit_failures == 0u,
            "fault delivery counters reconcile (%llu)",
            (unsigned long long)s.fault_full_emits);
    T_CHECK(gf_fault_count(e.faults) == 0u,
            "no minimal fallback record on full-field success");
}

typedef struct adv_fail_obs {
    _Atomic uint64_t calls;
} adv_fail_obs;

static lv_err adv_fail_observe(void *ctx, const lv_fault_fact *f, lv_diag *d) {
    adv_fail_obs *o = (adv_fail_obs *)ctx;
    (void)f;
    (void)atomic_fetch_add_explicit(&o->calls, 1u, memory_order_relaxed);
    if (d != NULL) {
        d->status = LV_E_NOT_READY;
        d->reason = LV_REASON_NOT_READY;
    }
    return LV_E_NOT_READY;
}

typedef struct adv_fail_arg {
    test_env *e;
    lv_gate *g;
    adv_fail_obs *obs;
    int rounds;
    _Atomic int *recorded;
    _Atomic int *unrecorded;
    int errors;
} adv_fail_arg;

static void *adv_fail_worker(void *arg) {
    adv_fail_arg *w = (adv_fail_arg *)arg;
    int r;
    w->errors = 0;
    for (r = 0; r < w->rounds; ++r) {
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        lv_err err;
        if (gf_env_req(w->g, w->e, &w->e->child, &req) != LV_OK) {
            w->errors += 1;
            continue;
        }
        req.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        err = lvmps_gate_admit(w->g, &req, &t, &d);
        if (err != LV_E_OUT_OF_SCOPE ||
            d.reason != LV_REASON_MODE_VIOLATION ||
            (d.flags & LV_DIAG_FLAG_FALLBACK_USED) == 0u ||
            t.ticket_id != 0u) {
            w->errors += 1;
        }
        if ((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u) {
            (void)atomic_fetch_add_explicit(w->unrecorded, 1,
                                            memory_order_relaxed);
        } else {
            (void)atomic_fetch_add_explicit(w->recorded, 1,
                                            memory_order_relaxed);
        }
    }
    return NULL;
}

static void test_concurrent_fallback_full_log(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    adv_fail_obs obs;
    lv_fault_observer ob;
    lv_gate *g = NULL;
    pthread_t th[ADV_THREADS];
    adv_fail_arg args[ADV_THREADS];
    _Atomic int recorded;
    _Atomic int unrecorded;
    int i;
    int errors = 0;
    int total = ADV_THREADS * 8;
    int cap = 20;
    lv_gate_stats s;
    uint32_t n = 0u;
    lv_fault_record before[20];
    lv_fault_record after[20];
    lv_fault_record r;

    o.max_tickets = 16u;
    o.fault_cap = (uint32_t)cap;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    memset(&obs, 0, sizeof(obs));
    atomic_init(&obs.calls, 0u);
    memset(&ob, 0, sizeof(ob));
    ob.api_version = (uint32_t)LVMPS_FAULT_OBSERVER_API_VERSION;
    ob.struct_size = (uint32_t)sizeof(ob);
    ob.ctx = &obs;
    ob.observe = adv_fail_observe;
    T_ERR(gf_gate_create_observed(&e, &ob, 0u, 64u, &g), LV_OK, "gate");
    atomic_init(&recorded, 0);
    atomic_init(&unrecorded, 0);
    for (i = 0; i < ADV_THREADS; ++i) {
        args[i].e = &e;
        args[i].g = g;
        args[i].obs = &obs;
        args[i].rounds = 8;
        args[i].recorded = &recorded;
        args[i].unrecorded = &unrecorded;
        args[i].errors = 0;
        T_ERR(pthread_create(&th[i], NULL, adv_fail_worker, &args[i]), 0,
              "pthread_create %d", i);
    }
    for (i = 0; i < ADV_THREADS; ++i) {
        (void)pthread_join(th[i], NULL);
        errors += args[i].errors;
    }
    T_CHECK(errors == 0, "all fallback workers saw original verdict (%d)",
            errors);
    T_CHECK(atomic_load(&recorded) == cap &&
                atomic_load(&unrecorded) == total - cap,
            "bounded minimal fallback: recorded=%d unrecorded=%d (want %d/%d)",
            atomic_load(&recorded), atomic_load(&unrecorded), cap,
            total - cap);
    T_CHECK(atomic_load(&obs.calls) == (uint64_t)total,
            "observer attempted once per rejection (%llu)",
            (unsigned long long)atomic_load(&obs.calls));
    T_CHECK(gf_fault_count(e.faults) == (uint32_t)cap,
            "minimal log exactly full (%u)", gf_fault_count(e.faults));
    for (i = 0; i < cap; ++i) {
        memset(&r, 0, sizeof(r));
        T_ERR(lvmps_fault_get(e.faults, (uint32_t)i, &r), LV_OK, "get %d", i);
        before[i] = r;
        T_CHECK(r.flags == (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION &&
                    r.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                    r.reason == (uint32_t)LV_REASON_MODE_VIOLATION &&
                    r.fault_id == (uint64_t)i + 1u,
                "minimal record %d flagged, ordered, intact", i);
    }
    s = gf_stats(g);
    T_CHECK(s.rejected == (uint64_t)total && s.fault_full_emits == 0u &&
                s.fault_observer_failures == (uint64_t)total &&
                s.fault_minimal_fallbacks == (uint64_t)cap &&
                s.fault_minimal_emit_failures == (uint64_t)(total - cap) &&
                s.fault_emit_failures == (uint64_t)(total - cap) &&
                s.in_flight == 0u && s.reserved_units == 0u,
            "fallback stats reconcile (%llu/%llu/%llu/%llu)",
            (unsigned long long)s.fault_minimal_fallbacks,
            (unsigned long long)s.fault_minimal_emit_failures,
            (unsigned long long)s.fault_emit_failures,
            (unsigned long long)s.fault_observer_failures);
    /* further rejections on the full log never delete/overwrite a fact */
    for (i = 0; i < 16; ++i) {
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        lv_err err;
        T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "extra request");
        req.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        err = lvmps_gate_admit(g, &req, &t, &d);
        T_ERR(err, LV_E_OUT_OF_SCOPE, "extra reject");
        T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                    (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u,
                "extra reject reports unrecorded (0x%x)", (unsigned)d.flags);
    }
    T_ERR(lvmps_fault_count(e.faults, &n), LV_OK, "count");
    T_CHECK(n == (uint32_t)cap, "no fact deleted or appended after full (%u)",
            n);
    for (i = 0; i < cap; ++i) {
        memset(&r, 0, sizeof(r));
        T_ERR(lvmps_fault_get(e.faults, (uint32_t)i, &r), LV_OK, "get after");
        after[i] = r;
        T_CHECK(memcmp(&before[i], &after[i], sizeof(r)) == 0,
                "fact %d byte-for-byte unchanged after overflow", i);
    }
    s = gf_stats(g);
    T_CHECK(s.rejected == (uint64_t)(total + 16) &&
                s.fault_minimal_fallbacks == (uint64_t)cap &&
                s.fault_minimal_emit_failures == (uint64_t)(total - cap + 16) &&
                s.fault_emit_failures == (uint64_t)(total - cap + 16),
            "overflow attempts remain fail-closed and counted");
}

int main(void) {
    test_concurrent_delivery_exactly_once();
    test_concurrent_fallback_full_log();
    return test_summary("adv_m10_gate_fault_concurrency");
}

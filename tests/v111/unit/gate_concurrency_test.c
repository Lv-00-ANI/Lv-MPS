/* lv-MPS v1.11 unit test: gate concurrency and lock-freedom (gate.h).
 *
 * Covers: check+reserve atomic commit (quota=1 barrier -> exactly one winner),
 * concurrent admits with partial quota, concurrent finish of the same ticket
 * (idempotent, mixed conflict), concurrent UNKNOWN settlement (single fact),
 * concurrent rejections racing a full fault log, hooks and target callbacks
 * running without any gate lock held (helper thread completes while the
 * callback is blocked), and reentrant gate calls from callbacks.
 */
#include "gate_test_common.h"

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>

#include <stdio.h>
#include <string.h>

static uint32_t fcount(test_env *e) {
    uint32_t c = 0u;
    (void)lvmps_fault_count(e->faults, &c);
    return c;
}

static lv_gate_stats gstats(test_env *e) {
    lv_gate_stats s;
    memset(&s, 0, sizeof(s));
    (void)lvmps_gate_stats(e->gate, &s);
    return s;
}

static lv_cell_info cinfo(test_env *e, const lv_cell_id *id) {
    lv_cell_info i;
    memset(&i, 0, sizeof(i));
    (void)lvmps_cell_core_get(e->cells, id, &i);
    return i;
}

/* ------------------------------------------------------- barrier hook */

typedef struct bar_hook_ctx {
    pthread_mutex_t m;
    pthread_cond_t cv;
    int target;
    int arrived;
    int timeouts;
    uint32_t barrier_ms;
    int calls;
} bar_hook_ctx;

static void bar_hook_init(bar_hook_ctx *b, int target, uint32_t ms) {
    memset(b, 0, sizeof(*b));
    pthread_mutex_init(&b->m, NULL);
    pthread_cond_init(&b->cv, NULL);
    b->target = target;
    b->barrier_ms = ms;
}

static void bar_hook_destroy(bar_hook_ctx *b) {
    pthread_mutex_destroy(&b->m);
    pthread_cond_destroy(&b->cv);
}

static lv_err bar_hook_eval(void *ctx, const lv_gate_request *req,
                            lv_hook_decision *out) {
    bar_hook_ctx *b = (bar_hook_ctx *)ctx;
    struct timespec ts;
    (void)req;
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    pthread_mutex_lock(&b->m);
    b->calls += 1;
    b->arrived += 1;
    if (b->arrived >= b->target) {
        pthread_cond_broadcast(&b->cv);
    } else {
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += (time_t)(b->barrier_ms / 1000u);
        ts.tv_nsec += (long)(b->barrier_ms % 1000u) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        while (b->arrived < b->target) {
            if (pthread_cond_timedwait(&b->cv, &b->m, &ts) == ETIMEDOUT) {
                b->timeouts += 1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&b->m);
    return LV_OK;
}

/* ------------------------------------------- check+reserve at one commit */

typedef struct admit_arg {
    test_env *env;
    lv_gate_request req;
    lv_err rc;
    lv_ticket ticket;
    lv_diag diag;
} admit_arg;

static void *admit_thread(void *p) {
    admit_arg *a = (admit_arg *)p;
    memset(&a->ticket, 0, sizeof(a->ticket));
    a->rc = lvmps_gate_admit(a->env->gate, &a->req, &a->ticket, &a->diag);
    return NULL;
}

/* Quota=1, two threads both pass the hook and race the commit: exactly one
   reservation may be taken (admit only, so the winner keeps it outstanding). */
static void test_quota_one_barrier(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    bar_hook_ctx bar;
    lv_gate_hook h;
    admit_arg args[2];
    pthread_t th[2];
    int i;
    int wins = 0;
    int pool_full = 0;
    lv_gate_stats s;
    lv_cell_info ci;
    lv_finish_report rep;

    o.child_quota = 1u;
    o.child_max_inflight = 4u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    bar_hook_init(&bar, 2, 2000u);
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.bar", 1u,
                       bar_hook_eval, &bar);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add barrier hook");

    for (i = 0; i < 2; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].env = &e;
        args[i].rc = LV_E_INTERNAL;
        T_ERR(test_env_req(&e, &e.child, &args[i].req), LV_OK, "req");
        args[i].req.reserved_units = 1u;
        T_CHECK(pthread_create(&th[i], NULL, admit_thread, &args[i]) == 0,
                "spawn admit %d", i);
    }
    for (i = 0; i < 2; ++i) {
        (void)pthread_join(th[i], NULL);
        if (args[i].rc == LV_OK) {
            wins += 1;
        } else if (args[i].rc == LV_E_POOL_FULL) {
            pool_full += 1;
        }
    }
    T_CHECK(wins == 1, "exactly one winner, got %d (rc %s / %s)", wins,
            lvmps_err_name(args[0].rc), lvmps_err_name(args[1].rc));
    T_CHECK(pool_full == 1, "exactly one quota loser, got %d", pool_full);
    T_CHECK(bar.arrived == 2, "both hooks reached barrier before commit");
    T_CHECK(bar.timeouts == 0, "no barrier timeout");
    s = gstats(&e);
    ci = cinfo(&e, &e.child);
    T_CHECK(s.admitted == 1u && s.rejected == 1u,
            "stats admitted/rejected (%llu/%llu)",
            (unsigned long long)s.admitted, (unsigned long long)s.rejected);
    T_CHECK(s.in_flight == 1u && s.reserved_units == 1u,
            "winner reservation held (%llu/%llu)",
            (unsigned long long)s.in_flight,
            (unsigned long long)s.reserved_units);
    T_CHECK(ci.in_flight == 1u && ci.reserved_units == 1u,
            "cell holds winner reservation");
    T_CHECK(fcount(&e) == 1u, "loser wrote one fault fact");
    memset(&rep, 0, sizeof(rep));
    rep.outcome = LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    for (i = 0; i < 2; ++i) {
        if (args[i].rc == LV_OK) {
            T_ERR(lvmps_gate_finish(e.gate, &args[i].ticket, &rep, NULL),
                  LV_OK, "finish winner");
        }
    }
    s = gstats(&e);
    ci = cinfo(&e, &e.child);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u &&
                s.finished == 1u,
            "winner settled and released");
    T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
            "cell released after finish");
    bar_hook_destroy(&bar);
}

static void test_admit_race_partial_quota(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    bar_hook_ctx bar;
    lv_gate_hook h;
    admit_arg args[8];
    pthread_t th[8];
    int i;
    int wins = 0;
    int full = 0;
    lv_gate_stats s;
    lv_cell_info ci;
    lv_finish_report rep;

    o.child_quota = 4u;
    o.child_max_inflight = 8u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    o.max_tickets = 16u;
    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    bar_hook_init(&bar, 8, 2000u);
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.bar", 1u,
                       bar_hook_eval, &bar);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add barrier hook");
    for (i = 0; i < 8; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].env = &e;
        args[i].rc = LV_E_INTERNAL;
        T_ERR(test_env_req(&e, &e.child, &args[i].req), LV_OK, "req");
        args[i].req.reserved_units = 1u;
        T_CHECK(pthread_create(&th[i], NULL, admit_thread, &args[i]) == 0,
                "spawn admit %d", i);
    }
    for (i = 0; i < 8; ++i) {
        (void)pthread_join(th[i], NULL);
        if (args[i].rc == LV_OK) {
            wins += 1;
        } else if (args[i].rc == LV_E_POOL_FULL) {
            full += 1;
        }
    }
    T_CHECK(wins == 4, "exactly 4 admits win, got %d", wins);
    T_CHECK(full == 4, "exactly 4 quota rejects, got %d", full);
    T_CHECK(bar.arrived == 8 && bar.timeouts == 0,
            "all 8 hooks reached barrier without timeout");
    s = gstats(&e);
    ci = cinfo(&e, &e.child);
    T_CHECK(s.in_flight == 4u && s.reserved_units == 4u,
            "4 reserved (%llu/%llu)", (unsigned long long)s.in_flight,
            (unsigned long long)s.reserved_units);
    T_CHECK(ci.in_flight == 4u && ci.reserved_units == 4u,
            "cell 4 reserved (%u/%llu)", (unsigned)ci.in_flight,
            (unsigned long long)ci.reserved_units);
    T_CHECK(s.admitted == 4u && s.rejected == 4u, "stats 4/4");
    memset(&rep, 0, sizeof(rep));
    rep.outcome = LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    for (i = 0; i < 8; ++i) {
        if (args[i].rc == LV_OK) {
            T_ERR(lvmps_gate_finish(e.gate, &args[i].ticket, &rep, NULL),
                  LV_OK, "finish winner %d", i);
        }
    }
    s = gstats(&e);
    ci = cinfo(&e, &e.child);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u, "all released");
    T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
            "cell all released");
    T_CHECK(s.finished == 4u, "4 finished");
    bar_hook_destroy(&bar);
}

/* ------------------------------------------------- concurrent finish */

typedef struct fin_arg {
    test_env *env;
    lv_ticket ticket;
    lv_finish_report rep;
    lv_err rc;
    lv_diag diag;
} fin_arg;

static void *fin_thread(void *p) {
    fin_arg *a = (fin_arg *)p;
    a->rc = lvmps_gate_finish(a->env->gate, &a->ticket, &a->rep, &a->diag);
    return NULL;
}

static const uint8_t g_same_ev[] = {'s', 'a', 'm', 'e'};
static const uint8_t g_a_ev[] = {'A', 'A', 'A', 'A'};
static const uint8_t g_b_ev[] = {'B', 'B', 'B', 'B'};

static void test_concurrent_finish_idempotent(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request req;
    lv_ticket t;
    fin_arg args[8];
    pthread_t th[8];
    int i;
    int ok = 0;
    lv_gate_stats s;
    lv_cell_info ci;

    o.child_quota = 8u;
    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    req.reserved_units = 2u;
    T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK, "admit");
    for (i = 0; i < 8; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].env = &e;
        args[i].ticket = t;
        args[i].rep.outcome = LV_FINISH_PERFORMED;
        args[i].rep.target_status = LV_OK;
        args[i].rep.disposition_ref = 9u;
        args[i].rep.evidence.kind = LV_EVIDENCE_VERDICT;
        args[i].rep.evidence.data = g_same_ev;
        args[i].rep.evidence.len = sizeof(g_same_ev);
        T_CHECK(pthread_create(&th[i], NULL, fin_thread, &args[i]) == 0,
                "spawn finish %d", i);
    }
    for (i = 0; i < 8; ++i) {
        (void)pthread_join(th[i], NULL);
        if (args[i].rc == LV_OK) {
            ok += 1;
        } else {
            T_CHECK(0, "concurrent idempotent finish %d got %s", i,
                    lvmps_err_name(args[i].rc));
        }
    }
    T_CHECK(ok == 8, "all 8 identical finishes return OK, got %d", ok);
    s = gstats(&e);
    ci = cinfo(&e, &e.child);
    T_CHECK(s.finished == 1u, "finished counted once, got %llu",
            (unsigned long long)s.finished);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u, "released once");
    T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
            "cell released once (no double release)");
    T_CHECK(fcount(&e) == 0u, "no fault facts");
}

static void test_concurrent_finish_conflict(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request req;
    lv_ticket t;
    fin_arg args[8];
    pthread_t th[8];
    int i;
    int ok = 0;
    int conflict = 0;
    lv_gate_stats s;
    lv_cell_info ci;

    o.child_quota = 8u;
    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    req.reserved_units = 3u;
    T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK, "admit");
    for (i = 0; i < 8; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].env = &e;
        args[i].ticket = t;
        args[i].rep.target_status = LV_OK;
        args[i].rep.disposition_ref = 9u;
        args[i].rep.evidence.kind = LV_EVIDENCE_VERDICT;
        args[i].rep.evidence.len = sizeof(g_a_ev);
        if (i < 4) {
            args[i].rep.outcome = LV_FINISH_PERFORMED;
            args[i].rep.evidence.data = g_a_ev;
        } else {
            args[i].rep.outcome = LV_FINISH_PARTIAL;
            args[i].rep.evidence.data = g_b_ev;
        }
        T_CHECK(pthread_create(&th[i], NULL, fin_thread, &args[i]) == 0,
                "spawn finish %d", i);
    }
    for (i = 0; i < 8; ++i) {
        (void)pthread_join(th[i], NULL);
        if (args[i].rc == LV_OK) {
            ok += 1;
        } else if (args[i].rc == LV_E_TYPE_MISMATCH) {
            T_CHECK(args[i].diag.reason == LV_REASON_FINISH_CONFLICT,
                    "conflict reason on thread %d", i);
            conflict += 1;
        }
    }
    T_CHECK(ok == 4, "the 4 matching reports return OK, got %d", ok);
    T_CHECK(conflict == 4, "the 4 differing reports conflict, got %d",
            conflict);
    s = gstats(&e);
    ci = cinfo(&e, &e.child);
    T_CHECK(s.finished == 1u, "settled exactly once");
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u, "released once");
    T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
            "cell released once");
    T_CHECK(fcount(&e) == 0u, "conflict adds no fault fact");
}

static void test_concurrent_unknown_once(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request req;
    lv_ticket t;
    fin_arg args[8];
    pthread_t th[8];
    int i;
    int ok = 0;
    lv_gate_stats s;
    lv_fault_record fr;

    o.child_quota = 8u;
    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    req.reserved_units = 1u;
    T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK, "admit");
    for (i = 0; i < 8; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].env = &e;
        args[i].ticket = t;
        args[i].rep.outcome = LV_FINISH_UNKNOWN;
        args[i].rep.target_status = LV_E_INTERNAL;
        args[i].rep.evidence.kind = LV_EVIDENCE_VERDICT;
        args[i].rep.evidence.data = g_same_ev;
        args[i].rep.evidence.len = sizeof(g_same_ev);
        T_CHECK(pthread_create(&th[i], NULL, fin_thread, &args[i]) == 0,
                "spawn unknown finish %d", i);
    }
    for (i = 0; i < 8; ++i) {
        (void)pthread_join(th[i], NULL);
        if (args[i].rc == LV_OK) {
            ok += 1;
        } else {
            T_CHECK(0, "concurrent unknown finish %d got %s", i,
                    lvmps_err_name(args[i].rc));
        }
    }
    T_CHECK(ok == 8, "all 8 UNKNOWN finishes OK, got %d", ok);
    s = gstats(&e);
    T_CHECK(s.finished == 1u && s.in_flight == 0u && s.reserved_units == 0u,
            "UNKNOWN settled once and released");
    T_CHECK(fcount(&e) == 1u, "exactly one UNKNOWN fault fact, got %u",
            (unsigned)fcount(&e));
    T_ERR(lvmps_fault_get(e.faults, 0u, &fr), LV_OK, "get fault");
    T_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN, "fact phase UNKNOWN");
    T_CHECK(fr.commit_ref == t.ticket_id, "fact commit_ref ticket");
}

/* -------------------------------------- concurrent rejections, fault full */

typedef struct rej_arg {
    test_env *e;
    int unrecorded;
    int accepted;
    int other;
} rej_arg;

static void *rej_thread(void *p) {
    rej_arg *a = (rej_arg *)p;
    int i;
    for (i = 0; i < 20; ++i) {
        lv_gate_request req;
        lv_ticket t;
        lv_diag d;
        lv_err err;
        memset(&t, 0, sizeof(t));
        lvmps_diag_clear(&d);
        if (test_env_req(a->e, &a->e->child, &req) != LV_OK) {
            a->other += 1;
            continue;
        }
        req.reserved_units = 0u;
        err = lvmps_gate_admit(a->e->gate, &req, &t, &d);
        if (err == LV_E_OUT_OF_SCOPE) {
            if ((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u) {
                __atomic_fetch_add(&a->unrecorded, 1, __ATOMIC_RELAXED);
            }
        } else if (err == LV_OK) {
            __atomic_fetch_add(&a->accepted, 1, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_add(&a->other, 1, __ATOMIC_RELAXED);
        }
    }
    return NULL;
}

static void test_concurrent_rejections_fault_full(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    hook_probe probe = hook_probe_problem(LV_REASON_AUTH_DENIED);
    lv_gate_hook h;
    pthread_t th[8];
    rej_arg args[8];
    int i;
    int unrecorded = 0;
    int accepted = 0;
    int other = 0;
    lv_gate_stats s;
    uint8_t seen[101];
    uint32_t c;

    o.fault_cap = 100u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    o.child_quota = 8u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.deny", 1u,
                       test_probe_eval, &probe);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add deny hook");
    memset(seen, 0, sizeof(seen));
    for (i = 0; i < 8; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].e = &e;
        T_CHECK(pthread_create(&th[i], NULL, rej_thread, &args[i]) == 0,
                "spawn reject %d", i);
    }
    for (i = 0; i < 8; ++i) {
        (void)pthread_join(th[i], NULL);
        unrecorded += args[i].unrecorded;
        accepted += args[i].accepted;
        other += args[i].other;
    }
    T_CHECK(accepted == 0, "no rejection turned into admission, got %d",
            accepted);
    T_CHECK(other == 0, "no unexpected error codes, got %d", other);
    T_CHECK(unrecorded == 60, "60 rejections report FAULT_UNRECORDED, got %d",
            unrecorded);
    s = gstats(&e);
    T_CHECK(s.admitted == 0u && s.rejected == 160u,
            "rejected 160 (%llu)", (unsigned long long)s.rejected);
    T_CHECK(s.fault_emit_failures == 60u, "fault_emit_failures 60, got %llu",
            (unsigned long long)s.fault_emit_failures);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u, "nothing reserved");
    c = fcount(&e);
    T_CHECK(c == 100u, "fault log full at 100, got %u", (unsigned)c);
    for (i = 0; i < (int)c; ++i) {
        lv_fault_record fr;
        T_ERR(lvmps_fault_get(e.faults, (uint32_t)i, &fr), LV_OK,
              "get fact %d", i);
        T_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED,
                "fact %d phase BLOCKED", i);
        T_CHECK(fr.reason == (uint32_t)LV_REASON_AUTH_DENIED,
                "fact %d reason AUTH_DENIED", i);
        T_CHECK(fr.default_disposition ==
                    (uint32_t)LV_FAULT_DISPOSITION_BLOCK,
                "fact %d disposition BLOCK", i);
        T_CHECK(fr.subject.instance == e.child.instance,
                "fact %d subject child", i);
        T_CHECK(fr.fault_id >= 1u && fr.fault_id <= 100u,
                "fact %d id range", i);
        if (fr.fault_id >= 1u && fr.fault_id <= 100u) {
            seen[fr.fault_id] = 1u;
        }
    }
    for (i = 0; i < 100; ++i) {
        T_CHECK(seen[i + 1] == 1u, "fault id %d unique and present", i + 1);
    }
}

/* --------------------------------------------- lock-freedom of callbacks */

typedef struct block_hook_ctx {
    pthread_mutex_t m;
    pthread_cond_t cv;
    int entered;
    int release;
    int timed_out;
    int first_done;
} block_hook_ctx;

static void block_hook_init(block_hook_ctx *b) {
    memset(b, 0, sizeof(*b));
    pthread_mutex_init(&b->m, NULL);
    pthread_cond_init(&b->cv, NULL);
}

static void block_hook_destroy(block_hook_ctx *b) {
    pthread_mutex_destroy(&b->m);
    pthread_cond_destroy(&b->cv);
}

static lv_err block_hook_eval(void *ctx, const lv_gate_request *req,
                              lv_hook_decision *out) {
    block_hook_ctx *b = (block_hook_ctx *)ctx;
    struct timespec ts;
    (void)req;
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    pthread_mutex_lock(&b->m);
    if (b->first_done == 0) {
        b->first_done = 1;
        b->entered = 1;
        pthread_cond_broadcast(&b->cv);
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 2;
        while (b->release == 0) {
            if (pthread_cond_timedwait(&b->cv, &b->m, &ts) == ETIMEDOUT) {
                b->timed_out = 1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&b->m);
    return LV_OK;
}

typedef struct hook_block_thread_arg {
    test_env *env;
    lv_gate_request req;
    lv_err rc;
} hook_block_thread_arg;

static void *hook_block_thread(void *p) {
    hook_block_thread_arg *a = (hook_block_thread_arg *)p;
    lv_ticket t;
    lv_finish_report rep;
    a->rc = lvmps_gate_admit(a->env->gate, &a->req, &t, NULL);
    if (a->rc == LV_OK) {
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        a->rc = lvmps_gate_finish(a->env->gate, &t, &rep, NULL);
    }
    return NULL;
}

static void test_no_lock_during_hook(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    block_hook_ctx blk;
    lv_gate_hook h;
    hook_block_thread_arg arg;
    pthread_t th;
    struct timespec ts;
    int helper_ok = 0;
    lv_err helper_rc = LV_E_INTERNAL;
    lv_gate_stats s;

    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    o.child_quota = 8u;
    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    block_hook_init(&blk);
    h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.block", 1u,
                       block_hook_eval, &blk);
    T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add block hook");
    memset(&arg, 0, sizeof(arg));
    arg.env = &e;
    arg.rc = LV_E_INTERNAL;
    T_ERR(test_env_req(&e, &e.child, &arg.req), LV_OK, "req");
    T_CHECK(pthread_create(&th, NULL, hook_block_thread, &arg) == 0,
            "spawn blocked admit");

    /* Wait until the hook is executing, then use the gate from this thread.
       If the gate held its lock during the hook, these calls would block
       until the hook times out. */
    pthread_mutex_lock(&blk.m);
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 2;
    while (blk.entered == 0) {
        if (pthread_cond_timedwait(&blk.cv, &blk.m, &ts) == ETIMEDOUT) {
            break;
        }
    }
    pthread_mutex_unlock(&blk.m);
    {
        lv_gate_versions got;
        lv_gate_request req2;
        lv_ticket t2;
        lv_finish_report rep;
        lv_err err;
        err = lvmps_gate_get_versions(e.gate, &e.child, &got, NULL);
        if (err == LV_OK) {
            err = test_env_req(&e, &e.child, &req2);
        }
        if (err == LV_OK) {
            err = lvmps_gate_admit(e.gate, &req2, &t2, NULL);
        }
        if (err == LV_OK) {
            memset(&rep, 0, sizeof(rep));
            rep.outcome = LV_FINISH_PERFORMED;
            err = lvmps_gate_finish(e.gate, &t2, &rep, NULL);
        }
        helper_rc = err;
        helper_ok = (err == LV_OK);
    }
    pthread_mutex_lock(&blk.m);
    blk.release = 1;
    pthread_cond_broadcast(&blk.cv);
    pthread_mutex_unlock(&blk.m);
    (void)pthread_join(th, NULL);

    T_CHECK(helper_ok == 1, "helper gate calls completed during hook (%s)",
            lvmps_err_name(helper_rc));
    T_CHECK(blk.timed_out == 0, "hook did not hit its bounded wait");
    T_ERR(arg.rc, LV_OK, "blocked admission completed after release");
    s = gstats(&e);
    T_CHECK(s.admitted == 2u && s.finished == 2u,
            "both admissions settled (%llu/%llu)",
            (unsigned long long)s.admitted, (unsigned long long)s.finished);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u, "clean after hook test");
    block_hook_destroy(&blk);
}

typedef struct block_target_ctx {
    pthread_mutex_t m;
    pthread_cond_t cv;
    int entered;
    int helper_done;
    int timed_out;
    int first_done;
    test_env *env;
    int helper_ok;
} block_target_ctx;

static lv_err block_target_eval(void *ctx, const lv_ticket *t,
                                const lv_gate_request *req,
                                lv_finish_report *rep) {
    block_target_ctx *b = (block_target_ctx *)ctx;
    struct timespec ts;
    (void)t;
    (void)req;
    pthread_mutex_lock(&b->m);
    if (b->first_done == 0) {
        b->first_done = 1;
        b->entered = 1;
        pthread_cond_broadcast(&b->cv);
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 2;
        while (b->helper_done == 0) {
            if (pthread_cond_timedwait(&b->cv, &b->m, &ts) == ETIMEDOUT) {
                b->timed_out = 1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&b->m);
    rep->outcome = LV_FINISH_PERFORMED;
    rep->target_status = LV_OK;
    return LV_OK;
}

static void *target_helper_thread(void *p) {
    block_target_ctx *b = (block_target_ctx *)p;
    struct timespec ts;
    lv_gate_request req;
    lv_ticket t;
    lv_finish_report rep;
    lv_err err;

    pthread_mutex_lock(&b->m);
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 2;
    while (b->entered == 0) {
        if (pthread_cond_timedwait(&b->cv, &b->m, &ts) == ETIMEDOUT) {
            break;
        }
    }
    pthread_mutex_unlock(&b->m);

    err = test_env_req(b->env, &b->env->child, &req);
    if (err == LV_OK) {
        err = lvmps_gate_admit(b->env->gate, &req, &t, NULL);
    }
    if (err == LV_OK) {
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED;
        err = lvmps_gate_finish(b->env->gate, &t, &rep, NULL);
    }
    pthread_mutex_lock(&b->m);
    b->helper_ok = (err == LV_OK);
    b->helper_done = 1;
    pthread_cond_broadcast(&b->cv);
    pthread_mutex_unlock(&b->m);
    return NULL;
}

static void test_no_lock_during_target(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    block_target_ctx blk;
    lv_gate_request req;
    lv_finish_report out;
    pthread_t helper;
    lv_err err;
    lv_gate_stats s;

    o.child_quota = 8u;
    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    memset(&blk, 0, sizeof(blk));
    pthread_mutex_init(&blk.m, NULL);
    pthread_cond_init(&blk.cv, NULL);
    blk.env = &e;
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    T_CHECK(pthread_create(&helper, NULL, target_helper_thread, &blk) == 0,
            "spawn helper");
    err = lvmps_gate_invoke(e.gate, &req, block_target_eval, &blk, &out, NULL);
    (void)pthread_join(helper, NULL);
    T_ERR(err, LV_OK, "outer invoke with blocked target");
    T_CHECK(blk.helper_ok == 1, "helper admission completed during target");
    T_CHECK(blk.timed_out == 0, "target did not hit its bounded wait");
    T_CHECK(out.outcome == (uint32_t)LV_FINISH_PERFORMED,
            "outer report performed");
    s = gstats(&e);
    T_CHECK(s.admitted == 2u && s.finished == 2u &&
                s.callbacks_invoked == 1u,
            "outer+helper settled (%llu/%llu/%llu)",
            (unsigned long long)s.admitted,
            (unsigned long long)s.finished,
            (unsigned long long)s.callbacks_invoked);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
            "clean after target lock test");
    pthread_mutex_destroy(&blk.m);
    pthread_cond_destroy(&blk.cv);
}

int main(void) {
    test_quota_one_barrier();
    test_admit_race_partial_quota();
    test_concurrent_finish_idempotent();
    test_concurrent_finish_conflict();
    test_concurrent_unknown_once();
    test_concurrent_rejections_fault_full();
    test_no_lock_during_hook();
    test_no_lock_during_target();
    return test_summary("gate_concurrency_test");
}

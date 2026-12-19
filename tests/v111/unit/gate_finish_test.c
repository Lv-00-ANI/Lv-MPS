/* lv-MPS v1.11 unit test: invocation gate settlement and invoke (gate.h).
 *
 * Covers: finish idempotency/conflict/tombstone semantics, ticket one-time
 * token validation (all fields), invalid report rejection, settlement after
 * deadline, settlement after the actor was stopped/failed, UNKNOWN outcome
 * fault facts (bounded evidence, fault-full flag), invoke callback/report
 * contract and error precedence, reentrant invoke, and ticket capacity.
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

static lv_fault_record flast(test_env *e) {
    lv_fault_record r;
    uint32_t c = fcount(e);
    memset(&r, 0, sizeof(r));
    if (c > 0u) {
        (void)lvmps_fault_get(e->faults, c - 1u, &r);
    }
    return r;
}

static lv_finish_report rep_performed(void) {
    lv_finish_report r;
    memset(&r, 0, sizeof(r));
    r.outcome = LV_FINISH_PERFORMED;
    r.target_status = LV_OK;
    return r;
}

typedef struct target_ctx {
    int calls;
    int mode;
    int nested;
    test_env *env;
    lv_ticket seen_ticket;
    lv_gate_request seen_req;
    int preinit_ok;
    lv_err inner_rc;
} target_ctx;

static const uint8_t g_ok_ev[] = {'o', 'k'};
static const uint8_t g_inner_ev[] = {'i', 'n'};

static lv_err target_eval(void *ctx, const lv_ticket *t,
                          const lv_gate_request *r, lv_finish_report *rep) {
    target_ctx *c = (target_ctx *)ctx;
    c->calls += 1;
    c->seen_ticket = *t;
    c->seen_req = *r;
    c->preinit_ok = rep->outcome == (uint32_t)LV_FINISH_UNKNOWN &&
                    rep->target_status == LV_OK && rep->flags == 0u &&
                    rep->reserved == 0u && rep->disposition_ref == 0u &&
                    rep->evidence.data == NULL && rep->evidence.len == 0u;
    switch (c->mode) {
    case 0:
        rep->outcome = LV_FINISH_PERFORMED;
        rep->target_status = LV_OK;
        rep->disposition_ref = 5u;
        rep->evidence.kind = LV_EVIDENCE_VERDICT;
        rep->evidence.version = 2u;
        rep->evidence.data = g_ok_ev;
        rep->evidence.len = sizeof(g_ok_ev);
        return LV_OK;
    case 1:
        rep->outcome = LV_FINISH_NOT_PERFORMED;
        rep->target_status = LV_E_OUT_OF_SCOPE;
        return LV_E_OUT_OF_SCOPE;
    case 2:
        /* Returns an error but leaves outcome UNKNOWN (may have taken effect). */
        return LV_E_LEASE_EXPIRED;
    case 3:
        rep->outcome = 99u;
        return LV_OK;
    case 4:
        if (c->nested == 0) {
            lv_gate_request inner;
            lv_finish_report ir;
            lv_err err;
            c->nested = 1;
            err = test_env_req(c->env, &c->env->child, &inner);
            if (err == LV_OK) {
                err = lvmps_gate_invoke(c->env->gate, &inner, target_eval, c,
                                        &ir, NULL);
            }
            c->inner_rc = err;
        }
        rep->outcome = LV_FINISH_PERFORMED;
        rep->evidence.kind = LV_EVIDENCE_VERDICT;
        rep->evidence.data = g_inner_ev;
        rep->evidence.len = sizeof(g_inner_ev);
        return LV_OK;
    case 5:
        rep->outcome = 99u;
        return LV_E_LEASE_EXPIRED;
    default:
        /* Return OK without setting outcome: the report stays UNKNOWN. */
        return LV_OK;
    }
}

static void test_finish_idempotent_conflict(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request req;
    lv_ticket t;
    lv_finish_report rep;
    lv_finish_report alt;
    lv_diag d;
    lv_gate_stats s;
    lv_cell_info ci;

    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    req.reserved_units = 2u;
    T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_OK, "admit");
    T_CHECK(gstats(&e).in_flight == 1u, "in_flight 1 after admit");

    memset(&rep, 0, sizeof(rep));
    rep.outcome = LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    rep.disposition_ref = 77u;
    rep.evidence.kind = LV_EVIDENCE_VERDICT;
    rep.evidence.version = 4u;
    rep.evidence.data = g_ok_ev;
    rep.evidence.len = sizeof(g_ok_ev);
    rep.evidence.digest = 0u;
    lvmps_diag_clear(&d);
    T_ERR(lvmps_gate_finish(e.gate, &t, &rep, &d), LV_OK, "first finish");
    T_CHECK(d.status == LV_OK, "finish diag ok");
    s = gstats(&e);
    ci = cinfo(&e, &e.child);
    T_CHECK(s.finished == 1u && s.in_flight == 0u && s.reserved_units == 0u,
            "settled stats (%llu/%llu/%llu)", (unsigned long long)s.finished,
            (unsigned long long)s.in_flight,
            (unsigned long long)s.reserved_units);
    T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
            "settled cell counters");

    /* Idempotent repeat: same report (caller digest ignored, recomputed). */
    alt = rep;
    alt.evidence.digest = 0x12345678u;
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, &d), LV_OK, "idempotent finish");
    T_CHECK(d.status == LV_OK, "idempotent diag");
    T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK, "idempotent again");
    s = gstats(&e);
    T_CHECK(s.finished == 1u, "idempotent does not double count");
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
            "idempotent does not double release");
    ci = cinfo(&e, &e.child);
    T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
            "idempotent cell counters unchanged");

    /* Conflicting reports on the same ticket. */
    alt = rep;
    alt.outcome = LV_FINISH_PARTIAL;
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, &d), LV_E_TYPE_MISMATCH,
          "outcome conflict");
    T_CHECK(d.reason == LV_REASON_FINISH_CONFLICT, "outcome conflict reason");
    alt = rep;
    alt.target_status = LV_E_LEASE_EXPIRED;
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, &d), LV_E_TYPE_MISMATCH,
          "target_status conflict");
    T_CHECK(d.reason == LV_REASON_FINISH_CONFLICT, "target_status reason");
    alt = rep;
    alt.disposition_ref = 78u;
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, &d), LV_E_TYPE_MISMATCH,
          "disposition_ref conflict");
    alt = rep;
    alt.evidence.data = (const uint8_t *)"no";
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, &d), LV_E_TYPE_MISMATCH,
          "evidence bytes conflict");
    alt = rep;
    alt.evidence.len = 1u;
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, &d), LV_E_TYPE_MISMATCH,
          "evidence len conflict");
    alt = rep;
    alt.evidence.kind = LV_EVIDENCE_CIC;
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, &d), LV_E_TYPE_MISMATCH,
          "evidence kind conflict");
    alt = rep;
    alt.evidence.version = 5u;
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, &d), LV_E_TYPE_MISMATCH,
          "evidence version conflict");
    alt = rep;
    alt.evidence.data = NULL;
    alt.evidence.len = 0u;
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, &d), LV_E_TYPE_MISMATCH,
          "evidence removed conflict");
    s = gstats(&e);
    T_CHECK(s.finished == 1u && s.in_flight == 0u,
            "conflicts do not change settlement");
    T_CHECK(fcount(&e) == 0u, "no fault facts for performed settlement");
}

static void test_ticket_token_and_validation(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request req;
    lv_ticket t;
    lv_ticket bad;
    lv_finish_report rep;
    lv_diag d;
    lv_gate_stats s;
    lv_err err;

    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    req.reserved_units = 3u;
    T_ERR(lvmps_gate_admit(e.gate, &req, &t, &d), LV_OK, "admit");
    rep = rep_performed();

    /* Unknown / zero tickets. */
    bad = t;
    bad.ticket_id += 1000u;
    T_ERR(lvmps_gate_finish(e.gate, &bad, &rep, &d), LV_E_STALE_HANDLE,
          "unknown ticket id");
    T_CHECK(d.reason == LV_REASON_HANDLE_STALE, "unknown ticket reason");
    memset(&bad, 0, sizeof(bad));
    T_ERR(lvmps_gate_finish(e.gate, &bad, &rep, &d), LV_E_STALE_HANDLE,
          "zero ticket");

    /* Every ticket field participates in validation. */
    {
        static const size_t field_offsets[] = {
            offsetof(lv_ticket, ticket_id),   offsetof(lv_ticket, nonce),
            offsetof(lv_ticket, cell),        offsetof(lv_ticket, op),
            offsetof(lv_ticket, versions),    offsetof(lv_ticket, issued_at),
            offsetof(lv_ticket, deadline),    offsetof(lv_ticket, reserved_units),
            offsetof(lv_ticket, mode),        offsetof(lv_ticket, effect_kind),
            offsetof(lv_ticket, flags),       offsetof(lv_ticket, reserved),
        };
        size_t fi;
        for (fi = 0u; fi < sizeof(field_offsets) / sizeof(field_offsets[0]);
             ++fi) {
            bad = t;
            ((uint8_t *)&bad)[field_offsets[fi]] ^= 0x01u;
            err = lvmps_gate_finish(e.gate, &bad, &rep, &d);
            T_ERR(err, LV_E_STALE_HANDLE, "mutated ticket field rejected");
            T_CHECK(d.reason == LV_REASON_HANDLE_STALE,
                    "mutated field %u reason", (unsigned)fi);
        }
        bad = t;
        bad.nonce ^= 0x8000000000000000ULL;
        T_ERR(lvmps_gate_finish(e.gate, &bad, &rep, &d), LV_E_STALE_HANDLE,
              "mutated nonce");
        bad = t;
        bad.deadline.ns += 1u;
        T_ERR(lvmps_gate_finish(e.gate, &bad, &rep, &d), LV_E_STALE_HANDLE,
              "mutated deadline");
        bad = t;
        bad.reserved_units = 0u;
        T_ERR(lvmps_gate_finish(e.gate, &bad, &rep, &d), LV_E_STALE_HANDLE,
              "mutated reserved_units");
        bad = t;
        bad.ticket_id = t.ticket_id;
        bad.cell.realm = 1u;
        T_ERR(lvmps_gate_finish(e.gate, &bad, &rep, &d), LV_E_STALE_HANDLE,
              "different cell");
    }
    s = gstats(&e);
    T_CHECK(s.in_flight == 1u && s.reserved_units == 3u,
            "bad tickets change nothing");
    T_CHECK(s.finished == 0u, "no finish on bad tickets");

    /* Invalid reports are rejected without settling. */
    {
        lv_finish_report b;
        b = rep;
        b.outcome = 4u;
        T_ERR(lvmps_gate_finish(e.gate, &t, &b, &d), LV_E_INTERNAL,
              "outcome 4 invalid");
        b = rep;
        b.outcome = 0xFFFFFFFFu;
        T_ERR(lvmps_gate_finish(e.gate, &t, &b, &d), LV_E_INTERNAL,
              "outcome huge invalid");
        b = rep;
        b.flags = 1u;
        T_ERR(lvmps_gate_finish(e.gate, &t, &b, &d), LV_E_INTERNAL,
              "report flags nonzero");
        b = rep;
        b.reserved = 1u;
        T_ERR(lvmps_gate_finish(e.gate, &t, &b, &d), LV_E_INTERNAL,
              "report reserved nonzero");
        b = rep;
        b.evidence.kind = 99u;
        T_ERR(lvmps_gate_finish(e.gate, &t, &b, &d), LV_E_INTERNAL,
              "evidence kind invalid");
        b = rep;
        b.evidence.len = 2u;
        b.evidence.data = NULL;
        T_ERR(lvmps_gate_finish(e.gate, &t, &b, &d), LV_E_INTERNAL,
              "evidence null data");
        T_ERR(lvmps_gate_finish(NULL, &t, &rep, &d), LV_E_INTERNAL,
              "null gate");
        T_ERR(lvmps_gate_finish(e.gate, NULL, &rep, &d), LV_E_INTERNAL,
              "null ticket");
        T_ERR(lvmps_gate_finish(e.gate, &t, NULL, &d), LV_E_INTERNAL,
              "null report");
    }
    s = gstats(&e);
    T_CHECK(s.in_flight == 1u && s.reserved_units == 3u,
            "invalid reports change nothing");

    /* Correct report still settles the original ticket. */
    T_ERR(lvmps_gate_finish(e.gate, &t, &rep, &d), LV_OK, "valid finish");
    s = gstats(&e);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u, "released");
    T_CHECK(s.finished == 1u, "finished once");
    T_CHECK(cinfo(&e, &e.child).in_flight == 0u, "cell released");

    /* A mutated ticket after settlement is stale, not idempotent. */
    bad = t;
    bad.nonce ^= 1u;
    T_ERR(lvmps_gate_finish(e.gate, &bad, &rep, &d), LV_E_STALE_HANDLE,
          "mutated settled ticket");
    T_ERR(lvmps_gate_finish(e.gate, &t, &rep, &d), LV_OK,
          "unmutated settled ticket idempotent");
}

static void test_settle_after_expiry_and_stop(void) {
    /* Expiry never blocks settlement. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t;
        lv_finish_report rep = rep_performed();
        lv_gate_stats s;
        lv_mono_time now;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_clock_mono(&now), LV_OK, "clock");
        req.deadline.ns = now.ns + 10000000ULL; /* +10ms */
        req.deadline.boot_generation = now.boot_generation;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK, "admit");
        test_sleep_ms(30u);
        T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK,
              "expired ticket still settles");
        s = gstats(&e);
        T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
                "expired settlement releases");
    }
    /* Settlement while the actor is DRAINING/DESTROYED. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t;
        lv_finish_report rep = rep_performed();
        lv_gate_stats s;
        lv_cell_info ci;
        o.child_max_inflight = 4u;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.reserved_units = 2u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK, "admit");
        T_ERR(lvmps_cell_core_transition(e.cells, &e.child, LV_CELL_DRAINING),
              LV_OK, "child draining");
        /* Admission is closed while in-flight, but settlement must work. */
        {
            lv_gate_request r2;
            lv_ticket t2;
            lv_diag d2;
            T_ERR(test_env_req(&e, &e.child, &r2), LV_OK, "req2");
            T_ERR(lvmps_gate_admit(e.gate, &r2, &t2, &d2), LV_E_DRAINING,
                  "admit rejected while draining");
        }
        T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK,
              "settle while DRAINING");
        s = gstats(&e);
        ci = cinfo(&e, &e.child);
        T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
                "settle while draining stats");
        T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
                "settle while draining cell counters");
        T_ERR(lvmps_cell_core_transition(e.cells, &e.child, LV_CELL_DRAINED),
              LV_OK, "drained");
        T_ERR(lvmps_cell_core_transition(e.cells, &e.child, LV_CELL_DESTROYED),
              LV_OK, "destroy after settlement");
    }
    /* Settlement while the actor is FAILED (failed with in-flight ticket). */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        lv_ticket t;
        lv_finish_report rep = rep_performed();
        lv_gate_stats s;
        lv_cell_info ci;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.reserved_units = 1u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK, "admit");
        T_ERR(lvmps_cell_core_transition(e.cells, &e.child, LV_CELL_FAILED),
              LV_OK, "child failed");
        T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK,
              "settle while FAILED");
        s = gstats(&e);
        ci = cinfo(&e, &e.child);
        T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
                "settle while failed stats");
        T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
                "settle while failed cell counters");
        T_ERR(lvmps_cell_core_transition(e.cells, &e.child, LV_CELL_DESTROYED),
              LV_OK, "destroy after failed settlement");
    }
}

static void test_unknown_outcome(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request req;
    lv_ticket t;
    lv_finish_report rep;
    lv_finish_report alt;
    lv_diag d;
    lv_gate_stats s;
    lv_fault_record fr;
    const uint8_t ev[] = {'b', 'o', 'o', 'm'};

    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    req.reserved_units = 2u;
    T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK, "admit");

    memset(&rep, 0, sizeof(rep));
    rep.outcome = LV_FINISH_UNKNOWN;
    rep.target_status = LV_E_INTERNAL;
    rep.disposition_ref = 123u;
    rep.evidence.kind = LV_EVIDENCE_DISPOSAL;
    rep.evidence.version = 3u;
    rep.evidence.data = ev;
    rep.evidence.len = sizeof(ev);
    T_ERR(lvmps_gate_finish(e.gate, &t, &rep, &d), LV_OK, "UNKNOWN settles");
    T_CHECK(d.status == LV_OK, "unknown diag status ok");
    T_CHECK((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
            "unknown recorded without flag");
    s = gstats(&e);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
            "unknown releases reservation");
    T_CHECK(s.finished == 1u, "unknown counts as finished");
    T_CHECK(fcount(&e) == 1u, "unknown appends one fault fact");
    fr = flast(&e);
    T_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN, "fault phase UNKNOWN");
    T_CHECK(fr.reason == (uint32_t)LV_REASON_UNKNOWN_OUTCOME,
            "fault reason UNKNOWN_OUTCOME");
    T_CHECK(fr.subject.instance == e.child.instance, "fault subject child");
    T_CHECK(fr.op.sequence == t.op.sequence, "fault op is ticket op");
    T_CHECK(fr.commit_ref == t.ticket_id, "fault commit_ref ticket id");
    T_CHECK(fr.mode == (uint32_t)LV_MODE_RESTRICTED, "fault mode restricted");
    T_CHECK(fr.default_disposition == (uint32_t)LV_FAULT_DISPOSITION_REPORT &&
                fr.actual_disposition == (uint32_t)LV_FAULT_DISPOSITION_REPORT,
            "fault disposition REPORT");
    T_CHECK(fr.evidence.kind == LV_EVIDENCE_DISPOSAL &&
                fr.evidence.version == 3u && fr.evidence.len == sizeof(ev) &&
                fr.evidence.data != NULL &&
                memcmp(fr.evidence.data, ev, sizeof(ev)) == 0,
            "fault evidence copied from report");
    T_CHECK(fr.evidence.digest == lvmps_fnv1a64(ev, sizeof(ev)),
            "fault evidence digest");

    /* Idempotent repeat must not append another UNKNOWN fact. */
    T_ERR(lvmps_gate_finish(e.gate, &t, &rep, &d), LV_OK,
          "unknown idempotent repeat");
    T_CHECK(fcount(&e) == 1u, "idempotent unknown adds no fault");
    s = gstats(&e);
    T_CHECK(s.finished == 1u && s.in_flight == 0u, "idempotent unknown stats");

    /* Conflict on an UNKNOWN settlement adds no fault. */
    alt = rep;
    alt.outcome = LV_FINISH_PERFORMED;
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, &d), LV_E_TYPE_MISMATCH,
          "unknown settlement conflict");
    T_CHECK(d.reason == LV_REASON_FINISH_CONFLICT, "unknown conflict reason");
    T_CHECK(fcount(&e) == 1u, "conflict adds no fault");

    /* Evidence longer than the fault copy bound is truncated for the fact. */
    {
        test_env e2;
        test_env_opts o2 = test_env_default_opts();
        lv_gate_request r2;
        lv_ticket t2;
        lv_finish_report u;
        uint8_t big[300];
        uint32_t i;
        lv_fault_record f2;
        o2.fault_cap = 4u;
        T_ERR(test_env_init(&e2, &o2), LV_OK, "env2");
        for (i = 0u; i < sizeof(big); ++i) {
            big[i] = (uint8_t)(i + 1u);
        }
        T_ERR(test_env_req(&e2, &e2.child, &r2), LV_OK, "req2");
        T_ERR(lvmps_gate_admit(e2.gate, &r2, &t2, NULL), LV_OK, "admit2");
        memset(&u, 0, sizeof(u));
        u.outcome = LV_FINISH_UNKNOWN;
        u.evidence.kind = LV_EVIDENCE_VERDICT;
        u.evidence.data = big;
        u.evidence.len = sizeof(big);
        T_ERR(lvmps_gate_finish(e2.gate, &t2, &u, NULL), LV_OK,
              "unknown big evidence");
        T_CHECK(fcount(&e2) == 1u, "big evidence fault recorded");
        f2 = flast(&e2);
        T_CHECK(f2.evidence.len == LVMPS_FAULT_EVIDENCE_MAX,
                "big evidence truncated to 256");
        T_CHECK(f2.evidence.data != NULL &&
                    memcmp(f2.evidence.data, big, LVMPS_FAULT_EVIDENCE_MAX) == 0,
                "truncated evidence prefix");
    }

    /* UNKNOWN with empty evidence. */
    {
        test_env e3;
        test_env_opts o3 = test_env_default_opts();
        lv_gate_request r3;
        lv_ticket t3;
        lv_finish_report u;
        lv_fault_record f3;
        T_ERR(test_env_init(&e3, &o3), LV_OK, "env3");
        T_ERR(test_env_req(&e3, &e3.child, &r3), LV_OK, "req3");
        T_ERR(lvmps_gate_admit(e3.gate, &r3, &t3, NULL), LV_OK, "admit3");
        memset(&u, 0, sizeof(u));
        u.outcome = LV_FINISH_UNKNOWN;
        T_ERR(lvmps_gate_finish(e3.gate, &t3, &u, NULL), LV_OK,
              "unknown empty evidence");
        f3 = flast(&e3);
        T_CHECK(f3.evidence.len == 0u && f3.evidence.data == NULL,
                "empty evidence fact");
    }

    /* UNKNOWN when the fault log is full: settle, flag unrecorded. */
    {
        test_env e4;
        test_env_opts o4 = test_env_default_opts();
        lv_gate_request r4;
        lv_ticket t4;
        lv_finish_report u;
        lv_diag d4;
        lv_gate_stats s4;
        lv_fault_record seed;
        o4.fault_cap = 1u;
        T_ERR(test_env_init(&e4, &o4), LV_OK, "env4");
        memset(&seed, 0, sizeof(seed));
        seed.subject = e4.root;
        seed.mode = LV_MODE_RESTRICTED;
        seed.phase = LV_FAULT_PHASE_BLOCKED;
        seed.reason = LV_REASON_OUT_OF_SCOPE;
        seed.default_disposition = LV_FAULT_DISPOSITION_BLOCK;
        seed.actual_disposition = LV_FAULT_DISPOSITION_BLOCK;
        T_ERR(lvmps_fault_emit(e4.faults, &seed, NULL), LV_OK, "seed full");
        T_ERR(test_env_req(&e4, &e4.child, &r4), LV_OK, "req4");
        T_ERR(lvmps_gate_admit(e4.gate, &r4, &t4, NULL), LV_OK, "admit4");
        memset(&u, 0, sizeof(u));
        u.outcome = LV_FINISH_UNKNOWN;
        T_ERR(lvmps_gate_finish(e4.gate, &t4, &u, &d4), LV_OK,
              "unknown with full fault log still settles");
        T_CHECK((d4.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u,
                "unknown full log sets FAULT_UNRECORDED");
        s4 = gstats(&e4);
        T_CHECK(s4.fault_emit_failures == 1u, "unknown full log emit failure");
        T_CHECK(s4.in_flight == 0u && s4.reserved_units == 0u,
                "unknown full log releases");
        T_CHECK(fcount(&e4) == 1u, "fault count unchanged");
        T_ERR(lvmps_gate_finish(e4.gate, &t4, &u, &d4), LV_OK,
              "unknown full log idempotent");
        s4 = gstats(&e4);
        T_CHECK(s4.fault_emit_failures == 1u,
                "idempotent repeat does not retry emit");
    }
}

static void test_invoke(void) {
    /* Allow path + callback pre-initialization and ticket/request echo. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        target_ctx tc;
        lv_finish_report out;
        lv_diag d;
        lv_gate_stats s;
        lv_err err;
        o.fault_cap = 16u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        memset(&tc, 0, sizeof(tc));
        tc.env = &e;
        tc.mode = 0;
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.reserved_units = 2u;
        err = lvmps_gate_invoke(e.gate, &req, target_eval, &tc, &out, &d);
        T_ERR(err, LV_OK, "invoke allow");
        T_CHECK(tc.calls == 1, "target invoked once");
        T_CHECK(tc.preinit_ok == 1,
                "callback report pre-initialized UNKNOWN/OK/zero");
        T_CHECK(tc.seen_ticket.cell.instance == e.child.instance,
                "callback ticket cell");
        T_CHECK(tc.seen_ticket.op.sequence == req.op.sequence,
                "callback ticket op");
        T_CHECK(tc.seen_ticket.reserved_units == 2u,
                "callback ticket reserved");
        T_CHECK(tc.seen_req.op.sequence == req.op.sequence,
                "callback request echo");
        T_CHECK(out.outcome == (uint32_t)LV_FINISH_PERFORMED &&
                    out.target_status == LV_OK && out.disposition_ref == 5u &&
                    out.evidence.len == sizeof(g_ok_ev) &&
                    out.evidence.data == g_ok_ev,
                "out_report holds observed report");
        s = gstats(&e);
        T_CHECK(s.admitted == 1u && s.finished == 1u &&
                    s.callbacks_invoked == 1u,
                "invoke allow stats");
        T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
                "invoke allow settled");
        T_CHECK(fcount(&e) == 0u, "invoke allow no fault");
    }
    /* Reject path: target never invoked, out_report zeroed. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        hook_probe probe = hook_probe_problem(LV_REASON_AUTH_DENIED);
        lv_gate_hook h;
        lv_gate_request req;
        target_ctx tc;
        lv_finish_report out;
        lv_diag d;
        lv_gate_stats s;
        o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "h.check",
                           1u, test_probe_eval, &probe);
        T_ERR(lvmps_gate_add_hook(e.gate, &h, NULL), LV_OK, "add hook");
        memset(&tc, 0, sizeof(tc));
        tc.env = &e;
        memset(&out, 0xAA, sizeof(out));
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_invoke(e.gate, &req, target_eval, &tc, &out, &d),
              LV_E_OUT_OF_SCOPE, "invoke reject");
        T_CHECK(tc.calls == 0, "target not invoked on reject");
        T_CHECK(out.outcome == 0u && out.target_status == LV_OK &&
                    out.disposition_ref == 0u && out.evidence.data == NULL &&
                    out.evidence.len == 0u,
                "out_report zeroed on reject");
        s = gstats(&e);
        T_CHECK(s.callbacks_invoked == 0u && s.in_flight == 0u,
                "reject invoke stats");
        T_CHECK(fcount(&e) == 1u, "reject invoke fault");
        T_CHECK((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
                "reject invoke recorded");
    }
    /* Target error with known NOT_PERFORMED: returns target error, no fact. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        target_ctx tc;
        lv_finish_report out;
        lv_diag d;
        lv_gate_stats s;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        memset(&tc, 0, sizeof(tc));
        tc.env = &e;
        tc.mode = 1;
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_invoke(e.gate, &req, target_eval, &tc, &out, &d),
              LV_E_OUT_OF_SCOPE, "target error propagated");
        T_CHECK(out.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED &&
                    out.target_status == LV_E_OUT_OF_SCOPE,
                "known NOT_PERFORMED report");
        s = gstats(&e);
        T_CHECK(s.finished == 1u && s.in_flight == 0u,
                "target error still settles");
        T_CHECK(fcount(&e) == 0u, "known no-effect adds no UNKNOWN fact");
    }
    /* Target error leaving UNKNOWN: returns target error, records UNKNOWN. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        target_ctx tc;
        lv_finish_report out;
        lv_diag d;
        lv_gate_stats s;
        lv_fault_record fr;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        memset(&tc, 0, sizeof(tc));
        tc.env = &e;
        tc.mode = 2;
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_invoke(e.gate, &req, target_eval, &tc, &out, &d),
              LV_E_LEASE_EXPIRED, "target error returned");
        T_CHECK(out.outcome == (uint32_t)LV_FINISH_UNKNOWN,
                "report stays UNKNOWN");
        s = gstats(&e);
        T_CHECK(s.finished == 1u && s.in_flight == 0u,
                "unknown target error settles");
        T_CHECK(fcount(&e) == 1u, "UNKNOWN fact recorded");
        fr = flast(&e);
        T_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                "UNKNOWN fact phase");
    }
    /* Target returns OK but leaves outcome UNKNOWN: invoke returns OK and the
       UNKNOWN fact is recorded (responsibility retained, not zero effect). */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        target_ctx tc;
        lv_finish_report out;
        lv_diag d;
        lv_gate_stats s;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        memset(&tc, 0, sizeof(tc));
        tc.env = &e;
        tc.mode = 6; /* default: returns OK without setting outcome */
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_invoke(e.gate, &req, target_eval, &tc, &out, &d),
              LV_OK, "target ok with unknown outcome");
        T_CHECK(out.outcome == (uint32_t)LV_FINISH_UNKNOWN,
                "outcome UNKNOWN preserved");
        s = gstats(&e);
        T_CHECK(s.finished == 1u && s.in_flight == 0u,
                "released even though unknown");
        T_CHECK(fcount(&e) == 1u, "UNKNOWN fact recorded for silent callback");
    }
    /* Target leaves an invalid outcome: finish fails, invoke returns the
       finish error, out_report holds the observed report, ticket stays
       outstanding (no leaked release, no pretend completion). */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        target_ctx tc;
        lv_finish_report out;
        lv_diag d;
        lv_gate_stats s;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        memset(&tc, 0, sizeof(tc));
        tc.env = &e;
        tc.mode = 3;
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_invoke(e.gate, &req, target_eval, &tc, &out, &d),
              LV_E_INTERNAL, "finish error returned");
        T_CHECK(out.outcome == 99u, "out_report holds invalid observed outcome");
        s = gstats(&e);
        T_CHECK(s.finished == 0u && s.in_flight == 1u,
                "invalid report leaves ticket outstanding");
        T_CHECK(fcount(&e) == 0u, "invalid report adds no fact");
    }
    /* Target error + finish error: finish error wins. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        target_ctx tc;
        lv_finish_report out;
        lv_diag d;
        o.fault_cap = 8u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        memset(&tc, 0, sizeof(tc));
        tc.env = &e;
        tc.mode = 5;
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_invoke(e.gate, &req, target_eval, &tc, &out, &d),
              LV_E_INTERNAL, "finish error wins over target error");
    }
    /* Reentrant invoke from within the target callback. */
    {
        test_env e;
        test_env_opts o = test_env_default_opts();
        lv_gate_request req;
        target_ctx tc;
        lv_finish_report out;
        lv_gate_stats s;
        o.fault_cap = 16u;
        T_ERR(test_env_init(&e, &o), LV_OK, "env init");
        memset(&tc, 0, sizeof(tc));
        tc.env = &e;
        tc.mode = 4;
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        T_ERR(lvmps_gate_invoke(e.gate, &req, target_eval, &tc, &out, NULL),
              LV_OK, "outer invoke with nested invoke");
        T_CHECK(tc.inner_rc == LV_OK, "inner invoke ok (%s)",
                lvmps_err_name(tc.inner_rc));
        T_CHECK(tc.calls == 2, "target called twice (outer+inner)");
        s = gstats(&e);
        T_CHECK(s.admitted == 2u && s.finished == 2u &&
                    s.callbacks_invoked == 2u,
                "reentrant invoke stats (%llu/%llu/%llu)",
                (unsigned long long)s.admitted,
                (unsigned long long)s.finished,
                (unsigned long long)s.callbacks_invoked);
        T_CHECK(s.in_flight == 0u && s.reserved_units == 0u,
                "reentrant invoke clean");
    }
}

static void test_multi_ticket_order(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request req;
    lv_ticket t[3];
    lv_finish_report rep = rep_performed();
    lv_finish_report alt;
    lv_gate_stats s;
    lv_diag d;
    uint32_t i;

    o.max_tickets = 3u;
    o.fault_cap = 8u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    for (i = 0u; i < 3u; ++i) {
        T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
        req.reserved_units = i + 1u;
        T_ERR(lvmps_gate_admit(e.gate, &req, &t[i], &d), LV_OK, "admit");
    }
    s = gstats(&e);
    T_CHECK(s.in_flight == 3u && s.reserved_units == 6u,
            "3 outstanding, 6 units reserved");
    /* Out-of-order settlement. */
    T_ERR(lvmps_gate_finish(e.gate, &t[2], &rep, NULL), LV_OK, "finish t2");
    s = gstats(&e);
    T_CHECK(s.in_flight == 2u && s.reserved_units == 3u,
            "t2 release (2 left, 3 units)");
    T_ERR(lvmps_gate_finish(e.gate, &t[0], &rep, NULL), LV_OK, "finish t0");
    s = gstats(&e);
    T_CHECK(s.in_flight == 1u && s.reserved_units == 2u,
            "t0 release (1 left, 2 units)");
    T_ERR(lvmps_gate_finish(e.gate, &t[1], &rep, NULL), LV_OK, "finish t1");
    s = gstats(&e);
    T_CHECK(s.in_flight == 0u && s.reserved_units == 0u, "all settled");
    T_CHECK(s.finished == 3u && s.admitted == 3u, "3 finished");
    /* Re-settling each is idempotent; conflicts are detected individually. */
    for (i = 0u; i < 3u; ++i) {
        T_ERR(lvmps_gate_finish(e.gate, &t[i], &rep, NULL), LV_OK,
              "idempotent");
        alt = rep;
        alt.outcome = LV_FINISH_PARTIAL;
        T_ERR(lvmps_gate_finish(e.gate, &t[i], &alt, &d),
              LV_E_TYPE_MISMATCH, "conflict");
        T_CHECK(d.reason == LV_REASON_FINISH_CONFLICT, "conflict reason");
    }
    s = gstats(&e);
    T_CHECK(s.finished == 3u && s.in_flight == 0u, "no double settle");
}

int main(void) {
    test_finish_idempotent_conflict();
    test_ticket_token_and_validation();
    test_settle_after_expiry_and_stop();
    test_unknown_outcome();
    test_invoke();
    test_multi_ticket_order();
    return test_summary("gate_finish_test");
}

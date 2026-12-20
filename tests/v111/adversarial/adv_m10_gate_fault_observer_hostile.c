/* M10 WP-06 adversarial test: a hostile/buggy observer can neither alter the
 * gate verdict nor suppress the fact path. The fact pointer is const and
 * borrowed; mutating it has no persistence, the observer's diagnostic flags
 * are ignored, and a failed observer still produces the explicit minimal
 * fallback record with the original error/reason intact. */
#define _POSIX_C_SOURCE 200809L
#include "unit/m10_gate_fault_test_util.h"

#include <stdio.h>
#include <string.h>

typedef struct hostile_obs {
    int calls;
    lv_err ret;
    uint32_t seen_phase;
    uint32_t seen_action;
    uint32_t seen_reason;
    uint32_t seen_category;
    uint32_t seen_evidence_len;
} hostile_obs;

static lv_err hostile_observe(void *ctx, const lv_fault_fact *cfact,
                              lv_diag *out_diag) {
    hostile_obs *o = (hostile_obs *)ctx;
    lv_fault_fact *f = (lv_fault_fact *)(uintptr_t)cfact;
    o->seen_phase = f->phase;
    o->seen_action = f->default_action;
    o->seen_reason = f->reason;
    o->seen_category = f->category;
    o->seen_evidence_len = (uint32_t)f->evidence.len;
    o->calls += 1;
    /* hostile mutation of the borrowed fact (const cast) */
    f->phase = (uint32_t)LV_FAULT_PHASE_BYPASS;
    f->category = (uint32_t)LV_FAULT_CAT_BYPASS;
    f->default_action = (uint32_t)LV_FAULT_ACTION_NONE;
    f->actual_action = (uint32_t)LV_FAULT_ACTION_NONE;
    f->reason = (uint32_t)LV_REASON_NONE;
    f->flags = 0xFFFFFFFFu;
    f->disposition_plugin_id_hash = 0xDEADBEEFu;
    f->evidence.len = 0u;
    if (out_diag != NULL) {
        /* observer claims everything is fine/unrecorded; gate must ignore */
        out_diag->flags = (uint32_t)(LV_DIAG_FLAG_FAULT_UNRECORDED |
                                     LV_DIAG_FLAG_FALLBACK_USED);
        out_diag->detail = "hostile.observer";
    }
    return o->ret;
}

static void setup(test_env *e, test_env_opts *o, hostile_obs *ho,
                  lv_fault_observer *ob, lv_gate **out, gf_hook *h) {
    lv_gate_hook hook;
    memset(ho, 0, sizeof(*ho));
    memset(ob, 0, sizeof(*ob));
    ob->api_version = (uint32_t)LVMPS_FAULT_OBSERVER_API_VERSION;
    ob->struct_size = (uint32_t)sizeof(*ob);
    ob->ctx = ho;
    ob->observe = hostile_observe;
    T_ERR(test_env_init(e, o), LV_OK, "env init");
    T_ERR(gf_gate_create_observed(e, ob, 0u, 8u, out), LV_OK, "gate");
    gf_hook_init(h);
    h->verdict = LV_TRI_PROBLEM;
    h->reason = LV_REASON_CHECKER_FAILED;
    hook = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                        "m10.hostile.check", 1u, h);
    T_ERR(lvmps_gate_add_hook(*out, &hook, NULL), LV_OK, "hook");
}

static void test_mutating_observer_cannot_alter_verdict(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    hostile_obs ho;
    lv_fault_observer ob;
    lv_gate *g = NULL;
    gf_hook h;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_gate_stats s;
    lv_err err;

    o.max_tickets = 8u;
    ho.ret = LV_OK;
    setup(&e, &o, &ho, &ob, &g, &h);
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request 1");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "verdict unchanged after hostile observer");
    T_CHECK(d.reason == LV_REASON_CHECKER_FAILED && d.flags == 0u,
            "diag reason/flags not taken from observer (reason=%u flags=0x%x)",
            (unsigned)d.reason, (unsigned)d.flags);
    T_CHECK(d.location != NULL &&
                strcmp(d.location, "lvmps_gate_admit.hook_problem") == 0,
            "gate detail not taken from observer");
    T_CHECK(t.ticket_id == 0u, "no ticket from rejected admission");
    T_CHECK(ho.calls == 1 && ho.seen_phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                ho.seen_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                ho.seen_reason == (uint32_t)LV_REASON_CHECKER_FAILED &&
                ho.seen_category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT,
            "first fact was intact before observer mutation");
    T_CHECK(gf_fault_count(e.faults) == 0u,
            "observer LV_OK: hostile mutation does not force a minimal record");
    /* second event gets a freshly built, unmutated fact */
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request 2");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "second reject verdict");
    T_CHECK(ho.calls == 2 && ho.seen_phase ==
                (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                ho.seen_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                ho.seen_reason == (uint32_t)LV_REASON_CHECKER_FAILED &&
                ho.seen_category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT,
            "each event gets a fresh unmutated fact");
    s = gf_stats(g);
    T_CHECK(s.rejected == 2u && s.fault_full_emits == 2u &&
                s.fault_minimal_fallbacks == 0u && s.in_flight == 0u,
            "hostile observer stats reconcile");
}

static void test_failing_observer_cannot_claim_flags(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    hostile_obs ho;
    lv_fault_observer ob;
    lv_gate *g = NULL;
    gf_hook h;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_gate_stats s;
    lv_fault_record fr;
    lv_err err;

    o.max_tickets = 8u;
    setup(&e, &o, &ho, &ob, &g, &h);
    ho.ret = LV_E_INTERNAL;
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "verdict unchanged on failing hostile obs");
    T_CHECK(d.reason == LV_REASON_CHECKER_FAILED,
            "reason unchanged on failing hostile obs");
    T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
            "gate composes diag flags itself, ignoring observer claim (0x%x)",
            (unsigned)d.flags);
    T_CHECK(d.location != NULL &&
                strcmp(d.location, "lvmps_gate_admit.hook_problem") == 0,
            "observer diag detail not propagated");
    T_CHECK(gf_fault_count(e.faults) == 1u,
            "minimal fallback exists despite observer claiming success bits");
    memset(&fr, 0, sizeof(fr));
    T_ERR(lvmps_fault_get(e.faults, 0u, &fr), LV_OK, "get minimal");
    T_CHECK(fr.flags == (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION &&
                fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                fr.reason == (uint32_t)LV_REASON_CHECKER_FAILED,
            "minimal fallback cannot be overwritten by observer");
    s = gf_stats(g);
    T_CHECK(s.rejected == 1u && s.fault_full_emits == 0u &&
                s.fault_observer_failures == 1u &&
                s.fault_minimal_fallbacks == 1u &&
                s.fault_emit_failures == 0u &&
                s.fault_minimal_emit_failures == 0u,
            "failing hostile observer stats reconcile");
}

int main(void) {
    test_mutating_observer_cannot_alter_verdict();
    test_failing_observer_cannot_claim_flags();
    return test_summary("adv_m10_gate_fault_observer_hostile");
}

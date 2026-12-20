/* M10 WP-06 unit test: gate-origin full-field fault observer (C1).
 *
 * Real CellCore/handle/fault-log/gate fixture. Verifies: create-time observer
 * validation; rejection and UNKNOWN full facts (all gate-filled fields);
 * observer success writes no minimal record; NULL/failed observer takes the
 * explicit MINIMAL_PROJECTION fallback; minimal log full sets
 * FAULT_UNRECORDED while keeping the rejection semantics; stats reconcile;
 * no observer remove/set/suppress API exists; the observer cannot suppress or
 * change the original verdict. */
#define _POSIX_C_SOURCE 200809L
#include "unit/m10_gate_fault_test_util.h"

#include <stdio.h>
#include <stdlib.h>

static void mk_cfg(test_env *e, const lv_fault_observer *obs, lv_gate_config *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->arena = e->arena;
    cfg->handles = e->handles;
    cfg->cells = e->cells;
    cfg->faults = e->faults;
    cfg->issuance_domain = 11u;
    cfg->max_hooks = 8u;
    cfg->max_tickets = 8u;
    cfg->required_hook_kinds = 0u;
    cfg->flags = 0u;
    cfg->fault_observer = obs;
}

static void test_create_validation(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_config cfg;
    lv_gate *g = (lv_gate *)(uintptr_t)1;
    lv_fault_observer good;
    gf_capture cap;
    size_t before;

    o.max_tickets = 8u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    gf_capture_init(&cap, LV_OK);
    good = gf_make_observer(&cap);
    mk_cfg(&e, &good, &cfg);
    {
        lv_fault_observer b = good;
        b.api_version = 0u;
        cfg.fault_observer = &b;
        before = lvmps_arena_used(e.arena);
        g = (lv_gate *)(uintptr_t)1;
        T_ERR(lvmps_gate_create(&cfg, &g), LV_E_INTERNAL, "api_version 0");
        T_CHECK(g == NULL, "failed create clears out pointer");
        T_CHECK(lvmps_arena_used(e.arena) == before, "no arena alloc on bad api");
        b = good;
        b.api_version = 2u;
        cfg.fault_observer = &b;
        g = (lv_gate *)(uintptr_t)1;
        T_ERR(lvmps_gate_create(&cfg, &g), LV_E_INTERNAL, "api_version 2");
        T_CHECK(g == NULL, "failed create clears out pointer (api)");
        b = good;
        b.struct_size = (uint32_t)sizeof(b) - 1u;
        cfg.fault_observer = &b;
        g = (lv_gate *)(uintptr_t)1;
        T_ERR(lvmps_gate_create(&cfg, &g), LV_E_INTERNAL, "struct_size short");
        T_CHECK(g == NULL, "failed create clears out pointer (size)");
        b = good;
        b.struct_size = (uint32_t)sizeof(b) + 8u;
        cfg.fault_observer = &b;
        g = (lv_gate *)(uintptr_t)1;
        T_ERR(lvmps_gate_create(&cfg, &g), LV_E_INTERNAL, "struct_size long");
        b = good;
        b.observe = NULL;
        cfg.fault_observer = &b;
        g = (lv_gate *)(uintptr_t)1;
        T_ERR(lvmps_gate_create(&cfg, &g), LV_E_INTERNAL, "observe NULL");
        T_CHECK(lvmps_arena_used(e.arena) == before, "no arena alloc on bad callback");
    }
    cfg.fault_observer = &good;
    g = NULL;
    T_ERR(lvmps_gate_create(&cfg, &g), LV_OK, "valid observer create");
    T_CHECK(g != NULL, "valid observer gate non-null");
    cfg.fault_observer = NULL;
    g = NULL;
    T_ERR(lvmps_gate_create(&cfg, &g), LV_OK, "NULL observer create legal");
    T_CHECK(g != NULL, "NULL observer gate non-null");
    /* ctx may be NULL; only observe is required. */
    {
        lv_fault_observer b = good;
        b.ctx = NULL;
        cfg.fault_observer = &b;
        g = NULL;
        T_ERR(lvmps_gate_create(&cfg, &g), LV_OK, "NULL ctx observer create");
    }
}

static void test_reject_full_fields(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    gf_capture cap;
    lv_fault_observer obs;
    lv_gate *g = NULL;
    gf_hook h;
    lv_gate_hook hook;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_gate_stats s;
    const lv_fault_fact *f;
    static const uint8_t ev[] = {'h', 'o', 'o', 'k', '-', 'e', 'v', '-', '4', '2'};
    size_t used_before;
    lv_err err;

    o.max_tickets = 8u;
    o.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    gf_capture_init(&cap, LV_OK);
    obs = gf_make_observer(&cap);
    T_ERR(gf_gate_create_observed(&e, &obs, o.required_hook_kinds, 8u, &g),
          LV_OK, "observed gate create");
    gf_hook_init(&h);
    h.verdict = LV_TRI_PROBLEM;
    h.reason = LV_REASON_CHECKER_FAILED;
    gf_hook_set_evidence(&h, LV_EVIDENCE_VERDICT, 4u, 0x2u, ev, sizeof(ev));
    hook = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                        "m10.check.deny", 3u, &h);
    T_ERR(lvmps_gate_add_hook(g, &hook, NULL), LV_OK, "add deny hook");
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request");
    memset(&d, 0xAA, sizeof(d));
    memset(&t, 0x55, sizeof(t));
    used_before = lvmps_arena_used(e.arena);
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "deny verdict");
    T_CHECK(d.reason == LV_REASON_CHECKER_FAILED, "original reason preserved");
    T_CHECK(d.location != NULL &&
                strcmp(d.location, "lvmps_gate_admit.hook_problem") == 0,
            "location token preserved (%s)",
            d.location != NULL ? d.location : "");
    T_CHECK(d.flags == 0u, "observer success leaves diag flags 0 (0x%x)",
            (unsigned)d.flags);
    T_CHECK(t.ticket_id == 0u, "rejected admit leaves no ticket");
    T_CHECK(lvmps_arena_used(e.arena) == used_before,
            "reject/observer path does not allocate from the gate arena");
    T_CHECK(cap.calls == 1, "observer called exactly once (%d)", cap.calls);
    T_CHECK(h.calls == 1, "hook called once (%d)", h.calls);
    T_CHECK(gf_fault_count(e.faults) == 0u,
            "observer success writes no minimal record (%u)",
            gf_fault_count(e.faults));
    f = &cap.facts[0];
    T_CHECK(f->struct_size == (uint32_t)sizeof(*f) &&
                f->record_version == LVMPS_FAULT_RECORD_VERSION_M6A,
            "fact ABI/version (%u/%u)", (unsigned)f->struct_size,
            (unsigned)f->record_version);
    T_CHECK(f->flags == 0u, "full fact flags 0 (0x%x)", (unsigned)f->flags);
    T_CHECK(f->mode == (uint32_t)LV_MODE_RESTRICTED,
            "mode restricted (%u)", (unsigned)f->mode);
    T_CHECK(f->phase == (uint32_t)LV_FAULT_PHASE_BLOCKED,
            "phase BLOCKED (%u)", (unsigned)f->phase);
    T_CHECK(f->reason == (uint32_t)LV_REASON_CHECKER_FAILED,
            "reason CHECKER_FAILED (%u)", (unsigned)f->reason);
    T_CHECK(f->category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT,
            "category CHECK_REJECT (0x%x)", (unsigned)f->category);
    T_CHECK(f->effect_state == (uint32_t)LV_FAULT_EFFECT_NO,
            "effect NO (%u)", (unsigned)f->effect_state);
    T_CHECK(f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                f->actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                f->fallback_used == 0u,
            "default/actual BLOCK, fallback_used 0 (%u/%u/%u)",
            (unsigned)f->default_action, (unsigned)f->actual_action,
            (unsigned)f->fallback_used);
    T_CHECK(f->fault_id == 0u && f->related_fault_id == 0u,
            "observer input ids unassigned (%llu/%llu)",
            (unsigned long long)f->fault_id,
            (unsigned long long)f->related_fault_id);
    T_CHECK(f->boot_generation == lvmps_boot_generation() &&
                f->occurred_at.boot_generation == lvmps_boot_generation() &&
                f->occurred_at.ns != 0u,
            "failure-path clock read fills boot/time");
    T_CHECK(f->subject.realm == e.child.realm &&
                f->subject.instance == e.child.instance &&
                f->subject.generation == e.child.generation,
            "subject is actor cell");
    T_CHECK(f->domain.realm == e.child.realm &&
                f->domain.instance == e.child.instance &&
                f->domain.generation == e.child.generation,
            "domain is actor cell");
    T_CHECK(gf_cell_zero(&f->task), "task is zero");
    T_CHECK(f->execution_generation == e.child.generation,
            "execution generation is actor generation (%llu)",
            (unsigned long long)f->execution_generation);
    T_CHECK(f->op.issuance_domain == req.op.issuance_domain &&
                f->op.boot_generation == req.op.boot_generation &&
                f->op.sequence == req.op.sequence,
            "op copied from request");
    T_CHECK(f->commit_ref == 0u, "rejection commit_ref 0");
    T_CHECK(f->boundary_ref == 0u && f->rule_ref == 0u && f->type_id == 0u &&
                f->type_version == 0u && f->type_content_hash == 0u &&
                f->checker_id_hash == 0u && f->checker_version == 0u &&
                f->checker_flags == 0u && f->constraint_view_id == 0u &&
                f->constraint_version == 0u && f->auth_ref == 0u &&
                f->effect_ref == 0u && f->disposal_ref == 0u &&
                f->outbox_ref == 0u && f->pending_ref == 0u,
            "gate has no type/auth/constraint/effect refs (all zero)");
    T_CHECK(f->affected_inflight == 0u && f->affected_outbox == 0u &&
                f->affected_pending == 0u,
            "affected counts 0 after containment (%llu/%llu/%llu)",
            (unsigned long long)f->affected_inflight,
            (unsigned long long)f->affected_outbox,
            (unsigned long long)f->affected_pending);
    T_CHECK(f->evidence.kind == (uint32_t)LV_EVIDENCE_VERDICT &&
                f->evidence.version == 4u && f->evidence.flags == 0x2u &&
                f->evidence.len == sizeof(ev) && f->evidence.data != NULL &&
                memcmp(f->evidence.data, ev, sizeof(ev)) == 0 &&
                f->evidence.digest == lvmps_fnv1a64(ev, sizeof(ev)) &&
                f->evidence.reserved == 0u,
            "hook evidence copied with digest");
    T_CHECK(f->disposition_plugin_id_hash == hook.id_hash &&
                f->disposition_plugin_version == 3u &&
                f->disposition_plugin_path == (uint32_t)LV_HOOK_PATH_FAST &&
                f->disposition_plugin_api == LVMPS_GATE_HOOK_API_VERSION,
            "deciding hook identity/path/api (%llu/%u/%u/%u)",
            (unsigned long long)f->disposition_plugin_id_hash,
            (unsigned)f->disposition_plugin_version,
            (unsigned)f->disposition_plugin_path,
            (unsigned)f->disposition_plugin_api);
    T_CHECK(f->component_id_hash ==
                lvmps_fnv1a64(LVMPS_GATE_COMPONENT_ID,
                              strlen(LVMPS_GATE_COMPONENT_ID)) &&
                f->component_version == LVMPS_GATE_COMPONENT_VERSION,
            "component id hash/version");
    T_CHECK(f->detail != NULL &&
                strcmp(f->detail, "lvmps_gate_admit.hook_problem") == 0 &&
                f->detail_hash == lvmps_fnv1a64(f->detail, strlen(f->detail)),
            "detail token and hash");
    s = gf_stats(g);
    T_CHECK(s.rejected == 1u && s.admitted == 0u && s.finished == 0u &&
                s.in_flight == 0u && s.reserved_units == 0u,
            "reject stats reconcile");
    T_CHECK(s.fault_full_emits == 1u && s.fault_minimal_fallbacks == 0u &&
                s.fault_observer_failures == 0u &&
                s.fault_minimal_emit_failures == 0u &&
                s.fault_emit_failures == 0u,
            "full-emit counters reconcile (%llu/%llu/%llu/%llu/%llu)",
            (unsigned long long)s.fault_full_emits,
            (unsigned long long)s.fault_minimal_fallbacks,
            (unsigned long long)s.fault_observer_failures,
            (unsigned long long)s.fault_minimal_emit_failures,
            (unsigned long long)s.fault_emit_failures);
}

static void test_non_hook_mappings(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    gf_capture cap;
    lv_fault_observer obs;
    lv_gate *g = NULL;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_gate_stats s;
    lv_err err;

    o.max_tickets = 8u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    gf_capture_init(&cap, LV_OK);
    obs = gf_make_observer(&cap);
    T_ERR(gf_gate_create_observed(&e, &obs, 0u, 8u, &g), LV_OK, "gate");
    /* mode violation (target restricted, request unrestricted) */
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request 1");
    req.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "mode mismatch reject");
    T_CHECK(d.reason == LV_REASON_MODE_VIOLATION, "mode reason");
    T_CHECK(cap.calls == 1 &&
                cap.facts[0].category == (uint32_t)LV_FAULT_CAT_MODE_VIOLATION &&
                cap.facts[0].default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                cap.facts[0].disposition_plugin_id_hash == 0u &&
                cap.facts[0].evidence.len == 0u,
            "non-hook rejection: MODE_VIOLATION, BLOCK, no plugin/evidence");
    T_CHECK(cap.facts[0].detail != NULL &&
                strcmp(cap.facts[0].detail, "lvmps_gate_admit.target") == 0,
            "mode reject detail token");
    /* version mismatch */
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request 2");
    req.versions.type_version += 1u;
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_CONSTRAINT_CHANGED, "version mismatch reject");
    T_CHECK(d.reason == LV_REASON_VERSION_MISMATCH, "version reason");
    T_CHECK(cap.calls == 2 &&
                cap.facts[1].phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                cap.facts[1].reason == (uint32_t)LV_REASON_VERSION_MISMATCH &&
                cap.facts[1].category == (uint32_t)LV_FAULT_CAT_CONSTRAINT &&
                cap.facts[1].default_action == (uint32_t)LV_FAULT_ACTION_BLOCK,
            "version mismatch -> CONSTRAINT/BLOCK");
    /* structural reject with a valid subject still reaches the observer */
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request 3");
    req.flags = 1u;
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_INTERNAL, "struct reject");
    T_CHECK(d.reason == LV_REASON_INTERNAL && cap.calls == 3 &&
                cap.facts[2].category == (uint32_t)LV_FAULT_CAT_CONSTRAINT &&
                cap.facts[2].reason == (uint32_t)LV_REASON_INTERNAL &&
                cap.facts[2].detail != NULL &&
                strcmp(cap.facts[2].detail, "lvmps_gate_admit.struct") == 0,
            "struct reject fact fields");
    /* invalid subject: no valid fact can be built; no observer call */
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request 4");
    memset(&req.actor, 0, sizeof(req.actor));
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_INTERNAL, "invalid subject reject");
    T_CHECK(cap.calls == 3 && gf_fault_count(e.faults) == 0u,
            "invalid subject: no observer call, no minimal fact");
    s = gf_stats(g);
    T_CHECK(s.rejected == 4u && s.fault_full_emits == 3u &&
                s.fault_minimal_fallbacks == 0u &&
                s.fault_observer_failures == 0u,
            "mapping stats reconcile (%llu/%llu)",
            (unsigned long long)s.rejected,
            (unsigned long long)s.fault_full_emits);
    /* missing required checker hook -> CHECK_REJECT/BLOCK (pre-effect) */
    {
        gf_capture cap2;
        lv_fault_observer obs2;
        lv_gate *g2 = NULL;
        gf_capture_init(&cap2, LV_OK);
        obs2 = gf_make_observer(&cap2);
        T_ERR(gf_gate_create_observed(&e, &obs2, LV_GATE_REQUIRE_CHECK, 8u, &g2),
              LV_OK, "gate requiring check");
        T_ERR(gf_env_req(g2, &e, &e.child, &req), LV_OK, "request 5");
        err = lvmps_gate_admit(g2, &req, &t, &d);
        T_ERR(err, LV_E_UNJUDGED, "missing checker reject");
        T_CHECK(d.reason == LV_REASON_CHECKER_UNAVAILABLE, "missing checker reason");
        T_CHECK(cap2.calls == 1 &&
                    cap2.facts[0].reason == (uint32_t)LV_REASON_CHECKER_UNAVAILABLE &&
                    cap2.facts[0].category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT &&
                    cap2.facts[0].default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                    cap2.facts[0].disposition_plugin_id_hash == 0u,
                "missing checker -> CHECK_REJECT/BLOCK (table-consistent)");
        T_CHECK(d.location != NULL &&
                    strcmp(d.location, "lvmps_gate_admit.effect") == 0,
                "missing checker detail");
    }
}

static void test_observer_failure_fallback(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    gf_capture cap;
    lv_fault_observer obs;
    lv_gate *g = NULL;
    gf_hook h;
    lv_gate_hook hook;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_gate_stats s;
    lv_fault_record fr;
    static const uint8_t ev[] = {9, 8, 7, 6, 5};
    lv_err err;

    o.max_tickets = 8u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    gf_capture_init(&cap, LV_E_NOT_READY);
    obs = gf_make_observer(&cap);
    T_ERR(gf_gate_create_observed(&e, &obs, 0u, 8u, &g), LV_OK, "gate");
    gf_hook_init(&h);
    h.verdict = LV_TRI_PROBLEM;
    h.reason = LV_REASON_CHECKER_FAILED;
    gf_hook_set_evidence(&h, LV_EVIDENCE_CIC, 6u, 0x1u, ev, sizeof(ev));
    hook = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                        "m10.check.failobs", 2u, &h);
    T_ERR(lvmps_gate_add_hook(g, &hook, NULL), LV_OK, "hook");
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "original rejection unchanged");
    T_CHECK(d.reason == LV_REASON_CHECKER_FAILED,
            "original reason unchanged on observer failure");
    T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
            "fallback flag set, not unrecorded (0x%x)", (unsigned)d.flags);
    T_CHECK(cap.calls == 1, "observer attempted once");
    T_CHECK(gf_fault_count(e.faults) == 1u, "minimal record written");
    memset(&fr, 0, sizeof(fr));
    T_ERR(lvmps_fault_get(e.faults, 0u, &fr), LV_OK, "get minimal");
    T_CHECK(fr.flags == (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION,
            "minimal record carries MINIMAL_PROJECTION (0x%x)",
            (unsigned)fr.flags);
    T_CHECK(fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                fr.reason == (uint32_t)LV_REASON_CHECKER_FAILED &&
                fr.mode == (uint32_t)LV_MODE_RESTRICTED &&
                fr.default_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK &&
                fr.actual_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK &&
                fr.subject.instance == e.child.instance,
            "minimal record preserves M0 semantics");
    T_CHECK(fr.evidence.kind == (uint32_t)LV_EVIDENCE_CIC &&
                fr.evidence.version == 6u && fr.evidence.len == sizeof(ev) &&
                fr.evidence.data != NULL &&
                memcmp(fr.evidence.data, ev, sizeof(ev)) == 0,
            "minimal fallback preserves hook evidence");
    s = gf_stats(g);
    T_CHECK(s.rejected == 1u && s.fault_full_emits == 0u &&
                s.fault_minimal_fallbacks == 1u &&
                s.fault_observer_failures == 1u &&
                s.fault_minimal_emit_failures == 0u &&
                s.fault_emit_failures == 0u && s.in_flight == 0u,
            "failure fallback stats (%llu/%llu/%llu/%llu)",
            (unsigned long long)s.fault_full_emits,
            (unsigned long long)s.fault_minimal_fallbacks,
            (unsigned long long)s.fault_observer_failures,
            (unsigned long long)s.fault_minimal_emit_failures);
    /* NULL observer: legal explicit minimal fallback, not an observer failure */
    {
        lv_gate *gn = NULL;
        lv_gate_stats sn;
        gf_hook hn;
        lv_gate_hook hookn;
        gf_hook_init(&hn);
        hn.verdict = LV_TRI_PROBLEM;
        hn.reason = LV_REASON_OUT_OF_SCOPE;
        T_ERR(gf_gate_create_observed(&e, NULL, 0u, 8u, &gn), LV_OK,
              "NULL observer gate");
        hookn = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                             "m10.check.nullobs", 1u, &hn);
        T_ERR(lvmps_gate_add_hook(gn, &hookn, NULL), LV_OK, "hook n");
        T_ERR(gf_env_req(gn, &e, &e.child, &req), LV_OK, "request n");
        err = lvmps_gate_admit(gn, &req, &t, &d);
        T_ERR(err, LV_E_OUT_OF_SCOPE, "NULL observer rejection");
        T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                    (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
                "NULL observer diag fallback flag (0x%x)", (unsigned)d.flags);
        T_CHECK(gf_fault_count(e.faults) == 2u, "NULL observer minimal record");
        memset(&fr, 0, sizeof(fr));
        T_ERR(lvmps_fault_get(e.faults, 1u, &fr), LV_OK, "get n");
        T_CHECK(fr.flags == (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION,
                "NULL observer record flagged minimal");
        sn = gf_stats(gn);
        T_CHECK(sn.rejected == 1u && sn.fault_full_emits == 0u &&
                    sn.fault_minimal_fallbacks == 1u &&
                    sn.fault_observer_failures == 0u &&
                    sn.fault_minimal_emit_failures == 0u,
                "NULL observer stats: fallback counted, no observer failure");
    }
}

static void test_minimal_log_full(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    gf_capture cap;
    lv_fault_observer obs;
    lv_gate *g = NULL;
    gf_hook h;
    lv_gate_hook hook;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    lv_gate_stats s;
    lv_fault_record first;
    lv_fault_record after;
    lv_err err;

    o.max_tickets = 8u;
    o.fault_cap = 1u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    gf_capture_init(&cap, LV_E_INTERNAL);
    obs = gf_make_observer(&cap);
    T_ERR(gf_gate_create_observed(&e, &obs, 0u, 8u, &g), LV_OK, "gate");
    gf_hook_init(&h);
    h.verdict = LV_TRI_PROBLEM;
    h.reason = LV_REASON_CHECKER_FAILED;
    hook = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                        "m10.check.full", 1u, &h);
    T_ERR(lvmps_gate_add_hook(g, &hook, NULL), LV_OK, "hook");
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request 1");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "reject 1");
    T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
            "first fallback recorded (0x%x)", (unsigned)d.flags);
    memset(&first, 0, sizeof(first));
    T_ERR(lvmps_fault_get(e.faults, 0u, &first), LV_OK, "get first");
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request 2");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "reject 2 original semantics");
    T_CHECK(d.reason == LV_REASON_CHECKER_FAILED, "reason preserved on full log");
    T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u,
            "second fallback unrecorded (0x%x)", (unsigned)d.flags);
    s = gf_stats(g);
    T_CHECK(s.rejected == 2u && s.fault_full_emits == 0u &&
                s.fault_minimal_fallbacks == 1u &&
                s.fault_observer_failures == 2u &&
                s.fault_minimal_emit_failures == 1u &&
                s.fault_emit_failures == 1u,
            "full-log stats (fail=%llu/%llu fallbacks=%llu obs=%llu)",
            (unsigned long long)s.fault_emit_failures,
            (unsigned long long)s.fault_minimal_emit_failures,
            (unsigned long long)s.fault_minimal_fallbacks,
            (unsigned long long)s.fault_observer_failures);
    T_CHECK(gf_fault_count(e.faults) == 1u, "full log count unchanged");
    memset(&after, 0, sizeof(after));
    T_ERR(lvmps_fault_get(e.faults, 0u, &after), LV_OK, "get after");
    T_CHECK(memcmp(&first, &after, sizeof(first)) == 0,
            "full log never overwrites existing fact");
    /* NULL observer + already-full log: both fallback and unrecorded bits. */
    {
        test_env e2;
        test_env_opts o2 = test_env_default_opts();
        lv_gate *g2 = NULL;
        lv_gate_stats s2;
        gf_hook h2;
        lv_gate_hook hook2;
        o2.fault_cap = 1u;
        T_ERR(test_env_init(&e2, &o2), LV_OK, "env2 init");
        /* fill the single minimal slot with a raw emit */
        {
            lv_fault_record seed;
            lv_diag sd;
            memset(&seed, 0, sizeof(seed));
            seed.subject = e2.child;
            seed.mode = (uint32_t)LV_MODE_RESTRICTED;
            seed.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
            seed.reason = (uint32_t)LV_REASON_INTERNAL;
            seed.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
            seed.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
            T_ERR(lvmps_fault_emit(e2.faults, &seed, &sd), LV_OK, "seed emit");
        }
        T_ERR(gf_gate_create_observed(&e2, NULL, 0u, 8u, &g2), LV_OK, "gate2");
        gf_hook_init(&h2);
        h2.verdict = LV_TRI_PROBLEM;
        h2.reason = LV_REASON_OUT_OF_SCOPE;
        hook2 = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                             "m10.check.nullfull", 1u, &h2);
        T_ERR(lvmps_gate_add_hook(g2, &hook2, NULL), LV_OK, "hook2");
        T_ERR(gf_env_req(g2, &e2, &e2.child, &req), LV_OK, "request 3");
        err = lvmps_gate_admit(g2, &req, &t, &d);
        T_ERR(err, LV_E_OUT_OF_SCOPE, "null obs full log reject");
        T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                    (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u,
                "NULL observer full log both flags (0x%x)", (unsigned)d.flags);
        s2 = gf_stats(g2);
        T_CHECK(s2.fault_minimal_fallbacks == 0u &&
                    s2.fault_observer_failures == 0u &&
                    s2.fault_minimal_emit_failures == 1u &&
                    s2.fault_emit_failures == 1u,
                "NULL observer full log counters");
        T_CHECK(gf_fault_count(e2.faults) == 1u, "seed fact retained");
    }
}

static void test_unknown_full_and_fallback(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    gf_capture cap;
    lv_fault_observer obs;
    lv_gate *g = NULL;
    lv_gate_request req;
    lv_ticket t;
    lv_finish_report rep;
    lv_finish_report rep2;
    lv_diag d;
    lv_gate_stats s;
    const lv_fault_fact *f;
    static const uint8_t ev[] = {'u', 'n', 'k', '-', 'e', 'v'};
    lv_err err;

    o.max_tickets = 8u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    gf_capture_init(&cap, LV_OK);
    obs = gf_make_observer(&cap);
    T_ERR(gf_gate_create_observed(&e, &obs, 0u, 8u, &g), LV_OK, "gate");
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_OK, "admit");
    T_CHECK(t.ticket_id != 0u, "ticket issued");
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
    rep.target_status = LV_E_INTERNAL;
    rep.evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    rep.evidence.version = 9u;
    rep.evidence.data = ev;
    rep.evidence.len = sizeof(ev);
    err = lvmps_gate_finish(g, &t, &rep, &d);
    T_ERR(err, LV_OK, "UNKNOWN finish completes");
    T_CHECK(d.flags == 0u, "full observer success: diag flags 0 (0x%x)",
            (unsigned)d.flags);
    T_CHECK(cap.calls == 1, "observer called for UNKNOWN once (%d)", cap.calls);
    T_CHECK(gf_fault_count(e.faults) == 0u,
            "UNKNOWN full success writes no minimal record");
    f = &cap.facts[0];
    T_CHECK(f->phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN &&
                f->category == (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN &&
                f->effect_state == (uint32_t)LV_FAULT_EFFECT_UNKNOWN,
            "UNKNOWN phase/category/effect_state");
    T_CHECK(f->reason == (uint32_t)LV_REASON_UNKNOWN_OUTCOME,
            "UNKNOWN reason (%u)", (unsigned)f->reason);
    T_CHECK(f->default_action == (uint32_t)LV_FAULT_ACTION_PENDING &&
                f->actual_action == (uint32_t)LV_FAULT_ACTION_PENDING &&
                f->fallback_used == 0u,
            "UNKNOWN default/actual PENDING, fallback 0");
    T_CHECK(f->subject.instance == t.cell.instance &&
                f->domain.instance == t.cell.instance &&
                f->execution_generation == t.cell.generation,
            "UNKNOWN subject/domain/exec gen from ticket cell");
    T_CHECK(f->op.issuance_domain == t.op.issuance_domain &&
                f->op.boot_generation == t.op.boot_generation &&
                f->op.sequence == t.op.sequence,
            "UNKNOWN op from ticket");
    T_CHECK(f->commit_ref == t.ticket_id, "UNKNOWN commit_ref is ticket id");
    T_CHECK(f->affected_inflight == 0u && f->affected_outbox == 0u &&
                f->affected_pending == 0u,
            "UNKNOWN in-flight released before fact (%llu)",
            (unsigned long long)f->affected_inflight);
    T_CHECK(f->evidence.kind == (uint32_t)LV_EVIDENCE_VERDICT &&
                f->evidence.version == 9u && f->evidence.len == sizeof(ev) &&
                f->evidence.data != NULL &&
                memcmp(f->evidence.data, ev, sizeof(ev)) == 0 &&
                f->evidence.digest == lvmps_fnv1a64(ev, sizeof(ev)),
            "UNKNOWN report evidence copied");
    T_CHECK(f->disposition_plugin_id_hash == 0u &&
                f->disposition_plugin_version == 0u &&
                f->disposition_plugin_path == 0u &&
                f->disposition_plugin_api == 0u,
            "UNKNOWN no deciding plugin");
    T_CHECK(f->detail != NULL &&
                strcmp(f->detail, "lvmps_gate_finish") == 0,
            "UNKNOWN detail token");
    s = gf_stats(g);
    T_CHECK(s.admitted == 1u && s.finished == 1u && s.in_flight == 0u &&
                s.reserved_units == 0u && s.fault_full_emits == 1u &&
                s.fault_minimal_fallbacks == 0u,
            "UNKNOWN full stats reconcile");
    /* idempotent repeat: no second observer call, no second fact */
    err = lvmps_gate_finish(g, &t, &rep, &d);
    T_ERR(err, LV_OK, "idempotent finish");
    T_CHECK(cap.calls == 1 && gf_fault_count(e.faults) == 0u,
            "idempotent finish does not re-emit");
    T_CHECK(gf_stats(g).fault_full_emits == 1u,
            "idempotent finish does not recount full emit");
    rep2 = rep;
    rep2.outcome = (uint32_t)LV_FINISH_PERFORMED;
    err = lvmps_gate_finish(g, &t, &rep2, &d);
    T_ERR(err, LV_E_TYPE_MISMATCH, "finish conflict");
    T_CHECK(d.reason == LV_REASON_FINISH_CONFLICT, "finish conflict reason");
    T_CHECK(cap.calls == 1 && gf_stats(g).fault_full_emits == 1u,
            "conflicting finish does not re-emit");
    /* failing observer on UNKNOWN: fallback minimal record, settlement OK */
    {
        test_env e2;
        test_env_opts o2 = test_env_default_opts();
        gf_capture cap2;
        lv_fault_observer obs2;
        lv_gate *g2 = NULL;
        lv_ticket t2;
        lv_fault_record fr;
        lv_gate_stats s2;
        o2.max_tickets = 8u;
        T_ERR(test_env_init(&e2, &o2), LV_OK, "env2 init");
        gf_capture_init(&cap2, LV_E_NOT_READY);
        obs2 = gf_make_observer(&cap2);
        T_ERR(gf_gate_create_observed(&e2, &obs2, 0u, 8u, &g2), LV_OK, "gate2");
        T_ERR(gf_env_req(g2, &e2, &e2.child, &req), LV_OK, "request2");
        T_ERR(lvmps_gate_admit(g2, &req, &t2, &d), LV_OK, "admit2");
        memset(&d, 0, sizeof(d));
        err = lvmps_gate_finish(g2, &t2, &rep, &d);
        T_ERR(err, LV_OK, "UNKNOWN settlement completes despite observer failure");
        T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                    (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
                "UNKNOWN fallback diag flags (0x%x)", (unsigned)d.flags);
        T_CHECK(cap2.calls == 1, "UNKNOWN observer attempted");
        T_CHECK(gf_fault_count(e2.faults) == 1u, "UNKNOWN minimal record");
        memset(&fr, 0, sizeof(fr));
        T_ERR(lvmps_fault_get(e2.faults, 0u, &fr), LV_OK, "get unknown minimal");
        T_CHECK(fr.flags == (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION &&
                    fr.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN &&
                    fr.reason == (uint32_t)LV_REASON_UNKNOWN_OUTCOME &&
                    fr.default_disposition == (uint32_t)LV_FAULT_DISPOSITION_REPORT &&
                    fr.actual_disposition == (uint32_t)LV_FAULT_DISPOSITION_REPORT &&
                    fr.commit_ref == t2.ticket_id,
                "UNKNOWN minimal record fields (flags=0x%x)", (unsigned)fr.flags);
        T_CHECK(fr.evidence.len == sizeof(ev) && fr.evidence.data != NULL &&
                    memcmp(fr.evidence.data, ev, sizeof(ev)) == 0,
                "UNKNOWN minimal record keeps evidence");
        s2 = gf_stats(g2);
        T_CHECK(s2.finished == 1u && s2.in_flight == 0u &&
                    s2.fault_full_emits == 0u &&
                    s2.fault_minimal_fallbacks == 1u &&
                    s2.fault_observer_failures == 1u &&
                    s2.fault_minimal_emit_failures == 0u &&
                    s2.fault_emit_failures == 0u,
                "UNKNOWN failure fallback stats");
    }
    /* NULL observer on UNKNOWN */
    {
        test_env e3;
        test_env_opts o3 = test_env_default_opts();
        lv_gate *g3 = NULL;
        lv_ticket t3;
        lv_fault_record fr;
        lv_gate_stats s3;
        o3.max_tickets = 8u;
        T_ERR(test_env_init(&e3, &o3), LV_OK, "env3 init");
        T_ERR(gf_gate_create_observed(&e3, NULL, 0u, 8u, &g3), LV_OK, "gate3");
        T_ERR(gf_env_req(g3, &e3, &e3.child, &req), LV_OK, "request3");
        T_ERR(lvmps_gate_admit(g3, &req, &t3, &d), LV_OK, "admit3");
        err = lvmps_gate_finish(g3, &t3, &rep, &d);
        T_ERR(err, LV_OK, "UNKNOWN finish null observer");
        T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                    (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
                "NULL observer UNKNOWN flags (0x%x)", (unsigned)d.flags);
        memset(&fr, 0, sizeof(fr));
        T_ERR(lvmps_fault_get(e3.faults, 0u, &fr), LV_OK, "get n unknown");
        T_CHECK(fr.flags == (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION &&
                    fr.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                "NULL observer UNKNOWN minimal flagged");
        s3 = gf_stats(g3);
        T_CHECK(s3.fault_minimal_fallbacks == 1u &&
                    s3.fault_observer_failures == 0u &&
                    s3.fault_full_emits == 0u,
                "NULL observer UNKNOWN stats");
    }
    /* UNKNOWN settlement when minimal log is already full */
    {
        test_env e4;
        test_env_opts o4 = test_env_default_opts();
        lv_gate *g4 = NULL;
        lv_ticket t4;
        lv_gate_stats s4;
        o4.max_tickets = 8u;
        o4.fault_cap = 1u;
        T_ERR(test_env_init(&e4, &o4), LV_OK, "env4 init");
        T_ERR(gf_gate_create_observed(&e4, NULL, 0u, 8u, &g4), LV_OK, "gate4");
        T_ERR(gf_env_req(g4, &e4, &e4.child, &req), LV_OK, "request4");
        T_ERR(lvmps_gate_admit(g4, &req, &t4, &d), LV_OK, "admit4");
        {
            lv_fault_record seed;
            lv_diag sd;
            memset(&seed, 0, sizeof(seed));
            seed.subject = e4.child;
            seed.mode = (uint32_t)LV_MODE_RESTRICTED;
            seed.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
            seed.reason = (uint32_t)LV_REASON_INTERNAL;
            seed.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
            seed.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
            T_ERR(lvmps_fault_emit(e4.faults, &seed, &sd), LV_OK, "seed4");
        }
        err = lvmps_gate_finish(g4, &t4, &rep, &d);
        T_ERR(err, LV_OK, "UNKNOWN finish still completes on full minimal log");
        T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                    (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u,
                "UNKNOWN unrecorded flags (0x%x)", (unsigned)d.flags);
        s4 = gf_stats(g4);
        T_CHECK(s4.finished == 1u && s4.in_flight == 0u &&
                    s4.fault_minimal_fallbacks == 0u &&
                    s4.fault_minimal_emit_failures == 1u &&
                    s4.fault_emit_failures == 1u &&
                    s4.fault_observer_failures == 0u,
                "UNKNOWN full minimal log stats");
        T_CHECK(gf_fault_count(e4.faults) == 1u, "seed4 retained");
    }
}

static int file_contains(const char *rel, const char *needle) {
    char path[1024];
    const char *root = getenv("LVMPS_V111_ROOT");
    FILE *f;
    char buf[8192];
    size_t n;
    if (root == NULL || root[0] == '\0') {
        root = ".";
    }
    (void)snprintf(path, sizeof(path), "%s/%s", root, rel);
    f = fopen(path, "rb");
    if (f == NULL) {
        return -1;
    }
    n = fread(buf, 1u, sizeof(buf) - 1u, f);
    (void)fclose(f);
    buf[n] = '\0';
    return strstr(buf, needle) != NULL ? 1 : 0;
}

static void test_no_suppression_surface(void) {
    static const char *const forbidden[] = {
        "lvmps_gate_set_fault_observer", "lvmps_gate_remove_fault_observer",
        "lvmps_gate_clear_fault_observer", "lvmps_fault_delete",
        "lvmps_fault_clear", "lvmps_fault_suppress", "lvmps_fault_remove",
        "lvmps_fault_reset"
    };
    test_env e;
    test_env_opts o = test_env_default_opts();
    gf_capture cap;
    lv_fault_observer obs;
    lv_gate *g = NULL;
    gf_hook h;
    lv_gate_hook hook;
    lv_gate_request req;
    lv_ticket t;
    lv_diag d;
    size_t i;
    int found = 0;
    int scanned = 0;
    lv_err err;

    for (i = 0u; i < sizeof(forbidden) / sizeof(forbidden[0]); ++i) {
        int r1 = file_contains("include/lvmps/kernel/gate.h", forbidden[i]);
        int r2 = file_contains("include/lvmps/kernel/fault.h", forbidden[i]);
        if (r1 > 0 || r2 > 0) {
            found += 1;
        }
        if (r1 >= 0 && r2 >= 0) {
            scanned += 1;
        }
    }
    T_CHECK(scanned == 0 || found == 0,
            "no set/remove/clear/suppress observer or fault API in headers");
    /* A hook cannot suppress the configured observer, and hooks added after
     * admission started are refused without affecting the observer. */
    o.max_tickets = 8u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    gf_capture_init(&cap, LV_OK);
    obs = gf_make_observer(&cap);
    T_ERR(gf_gate_create_observed(&e, &obs, 0u, 8u, &g), LV_OK, "gate");
    /* the gate copied the observer at create: mutating the caller's copy later
     * cannot remove/replace/suppress the configured observer */
    memset(&obs, 0, sizeof(obs));
    gf_hook_init(&h);
    h.verdict = LV_TRI_PROBLEM;
    h.reason = LV_REASON_OUT_OF_SCOPE;
    hook = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                        "m10.check.suppress", 1u, &h);
    T_ERR(lvmps_gate_add_hook(g, &hook, NULL), LV_OK, "add hook");
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request 1");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "reject 1");
    T_CHECK(cap.calls == 1, "observer called for reject 1");
    /* adding another hook after admission started must fail closed */
    {
        gf_hook h2;
        lv_gate_hook hook2;
        gf_hook_init(&h2);
        hook2 = gf_make_hook(LV_GATE_HOOK_AUTH, LV_HOOK_PATH_FAST,
                             "m10.auth.late", 1u, &h2);
        T_ERR(lvmps_gate_add_hook(g, &hook2, &d), LV_E_NOT_READY,
              "late hook rejected");
        T_CHECK(d.reason == LV_REASON_NOT_READY, "late hook reason");
    }
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request 2");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "reject 2");
    T_CHECK(cap.calls == 2 && gf_fault_count(e.faults) == 0u,
            "observer still invoked; no minimal record");
    T_CHECK(cap.facts[1].disposition_plugin_id_hash == hook.id_hash &&
                cap.facts[1].disposition_plugin_version == 1u,
            "observer still sees the deciding hook");
}

int main(void) {
    test_create_validation();
    test_reject_full_fields();
    test_non_hook_mappings();
    test_observer_failure_fallback();
    test_minimal_log_full();
    test_unknown_full_and_fallback();
    test_no_suppression_surface();
    return test_summary("m10_gate_fault_test");
}

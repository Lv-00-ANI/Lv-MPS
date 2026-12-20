/* WP-06 independent probe P01 (public headers only): gate-origin full-field
 * observer, explicit minimal fallback, stats, hostile observer and lock-outside
 * callback concurrency. Oracle: D13 v1.11 8.7/12.5; C1 frozen headers; L0-M10-02. */
#define _POSIX_C_SOURCE 200809L
#include "wp06_fixture.h"
#include "wp06_probe_common.h"

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef struct hook_ctl {
    lv_tri verdict;
    lv_err dec_status;
    lv_reason reason;
    lv_err ret;
    lv_evidence ev;
} hook_ctl;

static lv_err hook_eval(void *ctx, const lv_gate_request *req, lv_hook_decision *dec) {
    hook_ctl *c = (hook_ctl *)ctx;
    (void)req;
    memset(dec, 0, sizeof(*dec));
    dec->verdict = c->verdict;
    dec->flags = 0u;
    dec->status = c->dec_status;
    dec->reason = c->reason;
    dec->evidence = c->ev;
    lvmps_diag_clear(&dec->diag);
    return c->ret;
}

static int cell_is_zero(lv_cell_id c) {
    return c.realm == 0u && c.instance == 0u && c.generation == 0u;
}

static int op_is_zero(lv_op_id o) {
    return o.issuance_domain == 0u && o.boot_generation == 0u && o.sequence == 0u;
}

static uint32_t minimal_count(wp06_fx *fx) {
    uint32_t n = 0u;
    if (fx->minimal != NULL && lvmps_fault_count(fx->minimal, &n) == LV_OK) {
        return n;
    }
    return 0u;
}

static int obs_field_defaults(const lv_gate_stats *st) {
    return st->fault_full_emits == 0u && st->fault_minimal_fallbacks == 0u &&
           st->fault_observer_failures == 0u && st->fault_minimal_emit_failures == 0u;
}

static void test_create_and_observer_immutability(wp06_ctx *ctx) {
    wp06_fx fx;
    wp06_observer obs;
    lv_gate *gate = NULL;
    lv_gate_config cfg;
    lv_gate_stats st;
    lv_fault_observer bad;
    hook_ctl ctlA;
    lv_gate_hook hookA;
    lv_diag diag;
    lv_gate_request req;
    lv_ticket ticket;
    lv_err err;
    size_t mark;

    wp06_check(ctx, "A.fx.init", wp06_fx_init(&fx, 32u, 4u) == LV_OK, "fixture arena/handle/cells/fault log");
    wp06_observer_init(&obs, (uint32_t)LV_OK);
    wp06_cfg(&fx, &obs.iface, 0u, 0u, 4u, 16u, &cfg);

    mark = lvmps_arena_used(fx.arena);
    bad = obs.iface;
    bad.api_version = 99u;
    cfg.fault_observer = &bad;
    gate = (lv_gate *)(uintptr_t)0x1;
    err = lvmps_gate_create(&cfg, &gate);
    wp06_check(ctx, "A.invalid.api.rc", err == LV_E_INTERNAL && gate == NULL,
               "err=%u out=%p", (unsigned)err, (void *)gate);
    wp06_check(ctx, "A.invalid.api.no_arena", lvmps_arena_used(fx.arena) == mark,
               "used %zu == %zu", lvmps_arena_used(fx.arena), mark);

    bad = obs.iface;
    bad.struct_size = (uint32_t)sizeof(lv_fault_observer) - 1u;
    cfg.fault_observer = &bad;
    gate = (lv_gate *)(uintptr_t)0x1;
    err = lvmps_gate_create(&cfg, &gate);
    wp06_check(ctx, "A.invalid.size.rc", err == LV_E_INTERNAL && gate == NULL,
               "err=%u out=%p", (unsigned)err, (void *)gate);
    wp06_check(ctx, "A.invalid.size.no_arena", lvmps_arena_used(fx.arena) == mark,
               "used %zu == %zu", lvmps_arena_used(fx.arena), mark);

    bad = obs.iface;
    bad.observe = NULL;
    cfg.fault_observer = &bad;
    gate = (lv_gate *)(uintptr_t)0x1;
    err = lvmps_gate_create(&cfg, &gate);
    wp06_check(ctx, "A.invalid.observe.rc", err == LV_E_INTERNAL && gate == NULL,
               "err=%u out=%p", (unsigned)err, (void *)gate);
    wp06_check(ctx, "A.invalid.observe.no_arena", lvmps_arena_used(fx.arena) == mark,
               "used %zu == %zu", lvmps_arena_used(fx.arena), mark);

    /* A valid observer is copied at create; mutating the caller's struct after
     * create (including clearing observe/ctx) cannot suppress delivery. */
    cfg.fault_observer = &obs.iface;
    err = wp06_gate_new(&fx, &obs.iface, 0u, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "A.create.valid", err == LV_OK && gate != NULL, "err=%u", (unsigned)err);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "A.stats.initial", 1 &&
               st.admitted == 0u && st.rejected == 0u && st.finished == 0u &&
               st.in_flight == 0u && obs_field_defaults(&st), "all counters zero");

    /* Hooks may only be added before the first admission attempt, so add the
     * user hook up front; it must not be able to replace/suppress the
     * immutable kernel observer. */
    memset(&ctlA, 0, sizeof(ctlA));
    ctlA.verdict = LV_TRI_PROBLEM;
    ctlA.dec_status = LV_OK;
    ctlA.reason = LV_REASON_OUT_OF_SCOPE;
    ctlA.ret = LV_OK;
    wp06_hook_init(&hookA, (uint32_t)LV_GATE_HOOK_CHECK, (uint32_t)LV_HOOK_PATH_FAST,
                   "probe.check.immutable", 2u, &ctlA, hook_eval);
    err = lvmps_gate_add_hook(gate, &hookA, &diag);
    wp06_check(ctx, "A.hook.add", err == LV_OK, "err=%u", (unsigned)err);

    {
        lv_fault_observer saved = obs.iface;
        obs.iface.observe = NULL;
        obs.iface.ctx = NULL;
        wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                     (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
        req.mode = 99u;
        memset(&ticket, 0xAA, sizeof(ticket));
        lvmps_diag_clear(&diag);
        err = lvmps_gate_admit(gate, &req, &ticket, &diag);
        wp06_check(ctx, "A.copy.caller_mutation_no_effect", err == LV_E_INTERNAL &&
                   obs.calls == 1u && obs.last.valid == 1,
                   "err=%u calls=%u", (unsigned)err, obs.calls);
        obs.iface = saved;
    }

    {
        wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                     (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
        err = lvmps_gate_admit(gate, &req, &ticket, &diag);
        wp06_check(ctx, "A.hook.cannot_replace_observer", err == LV_E_OUT_OF_SCOPE &&
                   obs.calls == 2u && obs.last.fact.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED,
                   "err=%u calls=%u", (unsigned)err, obs.calls);
    }

    wp06_check(ctx, "A.null_observer_legal", 1, "covered in group F");
    wp06_fx_destroy(&fx);
}

static void test_hook_rejections(wp06_ctx *ctx) {
    wp06_fx fx;
    wp06_observer obs;
    lv_gate *gate = NULL;
    hook_ctl ctl[3];
    lv_gate_hook hooks[3];
    lv_gate_request req;
    lv_ticket ticket;
    lv_diag diag;
    lv_gate_stats st;
    lv_err err;
    static const uint8_t evbytes[6] = {1u, 2u, 3u, 4u, 5u, 6u};
    uint64_t comp_hash;
    lv_fault_fact *f;
    int i;

    wp06_check(ctx, "B.fx.init", wp06_fx_init(&fx, 64u, 4u) == LV_OK, "fixture");
    wp06_observer_init(&obs, (uint32_t)LV_OK);
    err = wp06_gate_new(&fx, &obs.iface, 0u, 0u, 8u, 32u, &gate);
    wp06_check(ctx, "B.gate.new", err == LV_OK, "err=%u", (unsigned)err);

    /* Hooks may only be added before the first admission attempt, so register
     * all three deciding hooks up front and toggle their decisions per case. */
    memset(ctl, 0, sizeof(ctl));
    for (i = 0; i < 3; i++) {
        ctl[i].verdict = LV_TRI_LEGAL;
        ctl[i].dec_status = LV_OK;
        ctl[i].reason = LV_REASON_NONE;
        ctl[i].ret = LV_OK;
    }
    ctl[0].verdict = LV_TRI_PROBLEM;
    ctl[0].reason = LV_REASON_OUT_OF_SCOPE;
    ctl[0].ev.kind = (uint32_t)LV_EVIDENCE_POLICY;
    ctl[0].ev.version = 9u;
    ctl[0].ev.data = evbytes;
    ctl[0].ev.len = sizeof(evbytes);
    ctl[0].ev.digest = UINT64_C(0xDEADBEEF); /* gate must recompute, not trust */
    ctl[0].ev.flags = 0u;
    ctl[0].ev.reserved = 0x55u; /* gate sanitizes to 0 */
    wp06_hook_init(&hooks[0], (uint32_t)LV_GATE_HOOK_CHECK, (uint32_t)LV_HOOK_PATH_FAST,
                   "probe.check.deny", 7u, &ctl[0], hook_eval);
    wp06_hook_init(&hooks[1], (uint32_t)LV_GATE_HOOK_AUTH, (uint32_t)LV_HOOK_PATH_SLOW,
                   "probe.auth.deny", 11u, &ctl[1], hook_eval);
    wp06_hook_init(&hooks[2], (uint32_t)LV_GATE_HOOK_DISPOSAL, (uint32_t)LV_HOOK_PATH_FAST,
                   "probe.disposal.fail", 5u, &ctl[2], hook_eval);
    wp06_check(ctx, "B.hook.add.check", lvmps_gate_add_hook(gate, &hooks[0], &diag) == LV_OK, "add CHECK");
    wp06_check(ctx, "B.hook.add.auth", lvmps_gate_add_hook(gate, &hooks[1], &diag) == LV_OK, "add AUTH");
    wp06_check(ctx, "B.hook.add.disposal", lvmps_gate_add_hook(gate, &hooks[2], &diag) == LV_OK, "add DISPOSAL");

    /* B1: CHECK PROBLEM -> full-field BLOCKED fact. */
    obs.stats_gate = gate;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    memset(&ticket, 0x5A, sizeof(ticket));
    lvmps_diag_clear(&diag);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    comp_hash = wp06_fnv(diag.component, strlen(diag.component));
    wp06_check(ctx, "B1.check.err", err == LV_E_OUT_OF_SCOPE && diag.status == LV_E_OUT_OF_SCOPE,
               "err=%u diag.status=%u", (unsigned)err, (unsigned)diag.status);
    wp06_check(ctx, "B1.check.reason", diag.reason == LV_REASON_OUT_OF_SCOPE &&
               f->reason == (uint32_t)LV_REASON_OUT_OF_SCOPE,
               "diag.reason=%u fact.reason=%u", (unsigned)diag.reason, f->reason);
    wp06_check(ctx, "B1.no_ticket", ticket.ticket_id == 0u && ticket.nonce == 0u,
               "ticket_id=%llu", (unsigned long long)ticket.ticket_id);
    wp06_check(ctx, "B1.obs.called_once", obs.calls == 1u && obs.last.valid == 1,
               "calls=%u", obs.calls);
    wp06_check(ctx, "B1.fact.header", f->struct_size == (uint32_t)sizeof(lv_fault_fact) &&
               f->record_version == (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A,
               "size=%u ver=%u", f->struct_size, f->record_version);
    wp06_check(ctx, "B1.fact.phase_effect", f->phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
               f->effect_state == (uint32_t)LV_FAULT_EFFECT_NO,
               "phase=%u effect_state=%u", f->phase, f->effect_state);
    wp06_check(ctx, "B1.fact.category_check_reject", f->category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT,
               "category=0x%x", f->category);
    wp06_check(ctx, "B1.fact.action_block", f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK && f->fallback_used == 0u,
               "default=%u actual=%u fallback=%u", f->default_action, f->actual_action, f->fallback_used);
    wp06_check(ctx, "B1.fact.mode_reserved", f->mode == (uint32_t)LV_MODE_RESTRICTED,
               "mode=%u", f->mode);
    wp06_check(ctx, "B1.fact.flags_zero_reserved", f->flags == 0u && f->reserved_effect == 0u &&
               f->reserved0 == 0u && f->reserved1 == 0u && f->reserved2 == 0u,
               "flags=0x%x reserved zero", f->flags);
    wp06_check(ctx, "B1.fact.ids_unassigned", f->fault_id == 0u && f->related_fault_id == 0u,
               "fault_id=%llu related=%llu", (unsigned long long)f->fault_id,
               (unsigned long long)f->related_fault_id);
    wp06_check(ctx, "B1.fact.boot_time", f->boot_generation == fx.boot_gen &&
               f->occurred_at.boot_generation == fx.boot_gen && f->occurred_at.ns > 0u,
               "boot=%llu occ.boot=%llu occ.ns=%llu", (unsigned long long)f->boot_generation,
               (unsigned long long)f->occurred_at.boot_generation, (unsigned long long)f->occurred_at.ns);
    wp06_check(ctx, "B1.fact.subject_domain_task", f->subject.realm == fx.actor.realm &&
               f->subject.instance == fx.actor.instance && f->subject.generation == fx.actor.generation &&
               f->domain.realm == fx.actor.realm && f->domain.instance == fx.actor.instance &&
               f->domain.generation == fx.actor.generation && cell_is_zero(f->task) &&
               f->execution_generation == fx.actor.generation,
               "subject/domain=actor task=0 exec_gen=%llu", (unsigned long long)f->execution_generation);
    wp06_check(ctx, "B1.fact.op_commit", f->op.issuance_domain == req.op.issuance_domain &&
               f->op.boot_generation == req.op.boot_generation && f->op.sequence == req.op.sequence &&
               f->commit_ref == 0u,
               "op.seq=%llu commit_ref=%llu", (unsigned long long)f->op.sequence,
               (unsigned long long)f->commit_ref);
    wp06_check(ctx, "B1.fact.plugin_identity", f->disposition_plugin_id_hash == hooks[0].id_hash &&
               f->disposition_plugin_id_hash == wp06_fnv("probe.check.deny", strlen("probe.check.deny")) &&
               f->disposition_plugin_version == 7u &&
               f->disposition_plugin_path == (uint32_t)LV_HOOK_PATH_FAST &&
               f->disposition_plugin_api == LVMPS_GATE_HOOK_API_VERSION,
               "hash=0x%llx ver=%u path=%u api=%u", (unsigned long long)f->disposition_plugin_id_hash,
               f->disposition_plugin_version, f->disposition_plugin_path, f->disposition_plugin_api);
    wp06_check(ctx, "B1.fact.evidence_copied", f->evidence.kind == (uint32_t)LV_EVIDENCE_POLICY &&
               f->evidence.version == 9u && f->evidence.flags == 0u && f->evidence.reserved == 0u &&
               f->evidence.len == sizeof(evbytes) && obs.last.evidence[0] == 1u &&
               obs.last.evidence[5] == 6u && f->evidence.digest == wp06_fnv(evbytes, sizeof(evbytes)) &&
               obs.last.ev_ptr_seen != evbytes,
               "kind=%u len=%zu digest=0x%llx copied_ptr=%p", f->evidence.kind, f->evidence.len,
               (unsigned long long)f->evidence.digest, (const void *)obs.last.ev_ptr_seen);
    wp06_check(ctx, "B1.fact.component", f->component_id_hash == comp_hash &&
               f->component_version == diag.component_version && diag.component != NULL &&
               strcmp(diag.component, WP06_GATE_COMPONENT_ID) == 0 && f->component_version == 1u,
               "component=%s hash_match=%d ver=%u", diag.component ? diag.component : "NULL",
               f->component_id_hash == comp_hash, f->component_version);
    wp06_check(ctx, "B1.fact.detail", obs.last.has_detail == 1 && diag.location != NULL &&
               strcmp(obs.last.detail, diag.location) == 0 && f->detail_hash == wp06_fnv(f->detail, strlen(f->detail)) &&
               strcmp(f->detail, "lvmps_gate_admit.hook_problem") == 0,
               "detail=%s diag.location=%s", obs.last.detail, diag.location ? diag.location : "NULL");
    wp06_check(ctx, "B1.fact.affected", f->affected_inflight == 0u && f->affected_outbox == 0u &&
               f->affected_pending == 0u, "inflight=%llu outbox=%llu pending=%llu",
               (unsigned long long)f->affected_inflight, (unsigned long long)f->affected_outbox,
               (unsigned long long)f->affected_pending);
    wp06_check(ctx, "B1.fact.refs_zero", f->boundary_ref == 0u && f->rule_ref == 0u &&
               f->type_id == 0u && f->type_version == 0u && f->type_content_hash == 0u &&
               f->checker_id_hash == 0u && f->checker_version == 0u && f->checker_flags == 0u &&
               f->constraint_view_id == 0u && f->constraint_version == 0u && f->auth_ref == 0u &&
               f->effect_ref == 0u && f->disposal_ref == 0u && f->outbox_ref == 0u && f->pending_ref == 0u,
               "all optional refs zero");
    wp06_check(ctx, "B1.diag.flags_zero", diag.flags == 0u && diag.detail == NULL,
               "flags=0x%x detail=%p", diag.flags, (const void *)diag.detail);
    wp06_check(ctx, "B1.stats.containment_at_call", obs.have_stats == 1 &&
               obs.stats_at_call.rejected == 1u && obs.stats_at_call.admitted == 0u &&
               obs.stats_at_call.in_flight == 0u, "rejected=%llu admitted=%llu inflight=%llu",
               (unsigned long long)obs.stats_at_call.rejected,
               (unsigned long long)obs.stats_at_call.admitted,
               (unsigned long long)obs.stats_at_call.in_flight);
    wp06_check(ctx, "B1.obs_ok_no_minimal_log", minimal_count(&fx) == 0u,
               "minimal_count=%u", minimal_count(&fx));
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "B1.stats.full", 1 && st.rejected == 1u &&
               st.fault_full_emits == 1u && st.fault_minimal_fallbacks == 0u &&
               st.fault_observer_failures == 0u && st.fault_minimal_emit_failures == 0u &&
               st.fault_emit_failures == 0u,
               "rejected=%llu full=%llu minfb=%llu obsfail=%llu minfail=%llu emitfail=%llu",
               (unsigned long long)st.rejected, (unsigned long long)st.fault_full_emits,
               (unsigned long long)st.fault_minimal_fallbacks, (unsigned long long)st.fault_observer_failures,
               (unsigned long long)st.fault_minimal_emit_failures, (unsigned long long)st.fault_emit_failures);
    obs.stats_gate = NULL;

    /* B2: AUTH hook PROBLEM -> category AUTH_DENY, plugin identity is this hook. */
    ctl[0].verdict = LV_TRI_LEGAL;
    ctl[0].reason = LV_REASON_NONE;
    memset(&ctl[0].ev, 0, sizeof(ctl[0].ev));
    ctl[1].verdict = LV_TRI_PROBLEM;
    ctl[1].reason = LV_REASON_AUTH_DENIED;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "B2.auth.err_reason", err == LV_E_OUT_OF_SCOPE &&
               diag.reason == LV_REASON_AUTH_DENIED && f->reason == (uint32_t)LV_REASON_AUTH_DENIED,
               "err=%u diag.reason=%u fact.reason=%u", (unsigned)err, (unsigned)diag.reason, f->reason);
    wp06_check(ctx, "B2.auth.category", f->category == (uint32_t)LV_FAULT_CAT_AUTH_DENY &&
               f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK && f->phase == (uint32_t)LV_FAULT_PHASE_BLOCKED,
               "category=0x%x default=%u actual=%u phase=%u", f->category, f->default_action,
               f->actual_action, f->phase);
    wp06_check(ctx, "B2.auth.plugin", f->disposition_plugin_id_hash == hooks[1].id_hash &&
               f->disposition_plugin_version == 11u &&
               f->disposition_plugin_path == (uint32_t)LV_HOOK_PATH_SLOW &&
               f->disposition_plugin_api == LVMPS_GATE_HOOK_API_VERSION,
               "hash=0x%llx ver=%u path=%u api=%u", (unsigned long long)f->disposition_plugin_id_hash,
               f->disposition_plugin_version, f->disposition_plugin_path, f->disposition_plugin_api);
    wp06_check(ctx, "B2.auth.evidence_empty", f->evidence.kind == 0u && f->evidence.len == 0u &&
               f->evidence.data == NULL, "kind=%u len=%zu", f->evidence.kind, f->evidence.len);

    /* B3: DISPOSAL hook PROBLEM -> DISPOSAL_PLUGIN_FAILED/BLOCK. */
    ctl[1].verdict = LV_TRI_LEGAL;
    ctl[1].reason = LV_REASON_NONE;
    memset(&ctl[1].ev, 0, sizeof(ctl[1].ev));
    ctl[2].verdict = LV_TRI_PROBLEM;
    ctl[2].reason = LV_REASON_DISPOSAL_FAILED;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "B3.disposal.category", err == LV_E_OUT_OF_SCOPE &&
               f->category == (uint32_t)LV_FAULT_CAT_DISPOSAL_PLUGIN_FAILED &&
               f->reason == (uint32_t)LV_REASON_DISPOSAL_FAILED &&
               f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK,
               "err=%u category=0x%x reason=%u default=%u actual=%u", (unsigned)err,
               f->category, f->reason, f->default_action, f->actual_action);
    wp06_check(ctx, "B3.disposal.plugin", f->disposition_plugin_id_hash == hooks[2].id_hash &&
               f->disposition_plugin_version == 5u, "hash=0x%llx ver=%u",
               (unsigned long long)f->disposition_plugin_id_hash, f->disposition_plugin_version);

    wp06_fx_destroy(&fx);
}

static void test_hook_status_and_categories(wp06_ctx *ctx) {
    wp06_fx fx;
    wp06_observer obs;
    lv_gate *gate = NULL;
    hook_ctl ctl;
    lv_gate_hook hook;
    lv_gate_request req;
    lv_ticket ticket;
    lv_diag diag;
    lv_gate_stats st;
    lv_err err;
    lv_fault_fact *f;

    wp06_check(ctx, "C.fx.init", wp06_fx_init(&fx, 64u, 4u) == LV_OK, "fixture");
    wp06_observer_init(&obs, (uint32_t)LV_OK);
    err = wp06_gate_new(&fx, &obs.iface, 0u, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "C.gate.new", err == LV_OK, "err=%u", (unsigned)err);

    /* C1: check hook returns non-OK status -> reason CHECKER_UNAVAILABLE kept,
     * category per L0-M10-02 is CHECK_REJECT (table default BLOCK). */
    memset(&ctl, 0, sizeof(ctl));
    ctl.verdict = LV_TRI_LEGAL;
    ctl.dec_status = LV_E_NOT_READY;
    ctl.reason = LV_REASON_CHECKER_UNAVAILABLE;
    ctl.ret = LV_E_NOT_READY;
    wp06_hook_init(&hook, (uint32_t)LV_GATE_HOOK_CHECK, (uint32_t)LV_HOOK_PATH_FAST,
                   "probe.check.unavailable", 3u, &ctl, hook_eval);
    wp06_check(ctx, "C1.hook.add", lvmps_gate_add_hook(gate, &hook, &diag) == LV_OK, "add");
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "C1.checker_unavail.err", err == LV_E_NOT_READY && diag.reason == LV_REASON_CHECKER_UNAVAILABLE,
               "err=%u reason=%u", (unsigned)err, (unsigned)diag.reason);
    wp06_check(ctx, "C1.checker_unavail.category", f->category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT &&
               f->reason == (uint32_t)LV_REASON_CHECKER_UNAVAILABLE &&
               f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK,
               "category=0x%x reason=%u default=%u", f->category, f->reason, f->default_action);
    wp06_check(ctx, "C1.checker_unavail.detail", obs.last.has_detail == 1 &&
               strcmp(obs.last.detail, "lvmps_gate_admit.hook") == 0 && diag.location != NULL &&
               strcmp(diag.location, obs.last.detail) == 0,
               "detail=%s diag.location=%s", obs.last.detail, diag.location ? diag.location : "NULL");

    /* C2: UNDECIDABLE tri-state. */
    ctl.verdict = LV_TRI_UNDECIDABLE;
    ctl.dec_status = LV_OK;
    ctl.reason = LV_REASON_UNDECIDABLE;
    ctl.ret = LV_OK;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "C2.undecidable", err == LV_E_UNJUDGED && diag.reason == LV_REASON_UNDECIDABLE &&
               f->reason == (uint32_t)LV_REASON_UNDECIDABLE &&
               f->category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT &&
               strcmp(obs.last.detail, "lvmps_gate_admit.hook_undecidable") == 0,
               "err=%u reason=%u category=0x%x detail=%s", (unsigned)err, (unsigned)diag.reason,
               f->category, obs.last.detail);

    /* C3: invalid verdict fails closed as UNDECIDABLE. */
    ctl.verdict = (lv_tri)99;
    ctl.dec_status = LV_OK;
    ctl.reason = LV_REASON_NONE;
    ctl.ret = LV_OK;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "C3.invalid_verdict", err == LV_E_UNJUDGED && diag.reason == LV_REASON_UNDECIDABLE &&
               f->reason == (uint32_t)LV_REASON_UNDECIDABLE &&
               strcmp(obs.last.detail, "lvmps_gate_admit.hook_invalid") == 0 &&
               f->disposition_plugin_id_hash == hook.id_hash,
               "err=%u reason=%u detail=%s", (unsigned)err, (unsigned)diag.reason, obs.last.detail);

    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "C.stats.reconcile", 1 &&
               st.rejected == 3u && st.fault_full_emits == 3u && st.fault_minimal_fallbacks == 0u &&
               st.fault_observer_failures == 0u && st.fault_minimal_emit_failures == 0u &&
               obs.calls == 3u && minimal_count(&fx) == 0u,
               "rejected=%llu full=%llu calls=%u minimal=%u", (unsigned long long)st.rejected,
               (unsigned long long)st.fault_full_emits, obs.calls, minimal_count(&fx));
    wp06_fx_destroy(&fx);
}

static void test_missing_required_and_non_hook(wp06_ctx *ctx) {
    wp06_fx fx;
    wp06_observer obs;
    lv_gate *gate = NULL;
    lv_gate_request req;
    lv_ticket ticket;
    lv_diag diag;
    lv_fault_fact *f;
    uint64_t comp_hash;
    lv_err err;

    wp06_check(ctx, "D.fx.init", wp06_fx_init(&fx, 64u, 4u) == LV_OK, "fixture");
    wp06_observer_init(&obs, (uint32_t)LV_OK);

    /* D1: missing required checker -> CHECK_REJECT category with precise
     * CHECKER_UNAVAILABLE reason/detail retained (L0-M10-02). */
    err = wp06_gate_new(&fx, &obs.iface, (uint32_t)LV_GATE_REQUIRE_CHECK, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "D1.gate.new", err == LV_OK, "err=%u", (unsigned)err);
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    comp_hash = wp06_fnv(diag.component, strlen(diag.component));
    wp06_check(ctx, "D1.missing_check.err", err == LV_E_UNJUDGED &&
               diag.reason == LV_REASON_CHECKER_UNAVAILABLE && f->reason == (uint32_t)LV_REASON_CHECKER_UNAVAILABLE,
               "err=%u reason=%u fact.reason=%u", (unsigned)err, (unsigned)diag.reason, f->reason);
    wp06_check(ctx, "D1.missing_check.category", f->category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT &&
               f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK,
               "category=0x%x default=%u actual=%u", f->category, f->default_action, f->actual_action);
    wp06_check(ctx, "D1.missing_check.identity_empty", f->disposition_plugin_id_hash == 0u &&
               f->disposition_plugin_version == 0u && f->disposition_plugin_path == 0u &&
               f->disposition_plugin_api == 0u && f->evidence.kind == 0u && f->evidence.len == 0u,
               "no hook identity/evidence");
    wp06_check(ctx, "D1.missing_check.detail_component", obs.last.has_detail == 1 &&
               strcmp(obs.last.detail, diag.location) == 0 &&
               strcmp(obs.last.detail, "lvmps_gate_admit.effect") == 0 &&
               f->component_id_hash == comp_hash && f->component_version == diag.component_version,
               "detail=%s component=%s", obs.last.detail, diag.component ? diag.component : "NULL");

    /* D2: missing required auth -> AUTH_DENY + AUTH_MISSING. */
    err = wp06_gate_new(&fx, &obs.iface, (uint32_t)LV_GATE_REQUIRE_AUTH, 0u, 4u, 16u, &gate);
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "D2.missing_auth", err == LV_E_UNJUDGED && diag.reason == LV_REASON_AUTH_MISSING &&
               f->reason == (uint32_t)LV_REASON_AUTH_MISSING &&
               f->category == (uint32_t)LV_FAULT_CAT_AUTH_DENY &&
               f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK,
               "err=%u reason=%u category=0x%x", (unsigned)err, (unsigned)diag.reason, f->category);

    /* D3: missing required disposal -> DISPOSAL_PLUGIN_FAILED + DISPOSAL_UNAVAILABLE. */
    err = wp06_gate_new(&fx, &obs.iface, (uint32_t)LV_GATE_REQUIRE_DISPOSAL, 0u, 4u, 16u, &gate);
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "D3.missing_disposal", err == LV_E_UNJUDGED &&
               diag.reason == LV_REASON_DISPOSAL_UNAVAILABLE &&
               f->reason == (uint32_t)LV_REASON_DISPOSAL_UNAVAILABLE &&
               f->category == (uint32_t)LV_FAULT_CAT_DISPOSAL_PLUGIN_FAILED &&
               f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK,
               "err=%u reason=%u category=0x%x", (unsigned)err, (unsigned)diag.reason, f->category);

    /* D4: mode violation (restricted actor, unrestricted target) -> MODE_VIOLATION. */
    err = wp06_gate_new(&fx, &obs.iface, 0u, 0u, 4u, 16u, &gate);
    wp06_request(&fx, gate, fx.actor, fx.target_unrestricted, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_UNRESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "D4.mode_violation", err == LV_E_OUT_OF_SCOPE &&
               diag.reason == LV_REASON_MODE_VIOLATION && f->reason == (uint32_t)LV_REASON_MODE_VIOLATION &&
               f->category == (uint32_t)LV_FAULT_CAT_MODE_VIOLATION &&
               f->mode == (uint32_t)LV_MODE_UNRESTRICTED && f->effect_state == (uint32_t)LV_FAULT_EFFECT_NO &&
               f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK && f->fallback_used == 0u &&
               f->disposition_plugin_id_hash == 0u && f->evidence.kind == 0u &&
               obs.last.has_detail == 1 && strcmp(obs.last.detail, "lvmps_gate_admit.target") == 0,
               "err=%u reason=%u cat=0x%x mode=%u default=%u actual=%u detail=%s", (unsigned)err,
               (unsigned)diag.reason, f->category, f->mode, f->default_action, f->actual_action,
               obs.last.detail);

    /* D5: structural invalid mode -> mode normalized to RESTRICTED, subject/op
     * valid, category has table default BLOCK. */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    req.mode = 99u;
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "D5.struct_invalid_mode", err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL &&
               f->reason == (uint32_t)LV_REASON_INTERNAL &&
               f->mode == (uint32_t)LV_MODE_RESTRICTED && f->phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
               f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->subject.generation == fx.actor.generation &&
               f->op.sequence == req.op.sequence &&
               strcmp(obs.last.detail, "lvmps_gate_admit.struct") == 0,
               "err=%u reason=%u mode=%u detail=%s", (unsigned)err, (unsigned)diag.reason,
               f->mode, obs.last.detail);

    /* D6: invalid op id is zeroed in fact.op; valid mode kept. */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    memset(&req.op, 0, sizeof(req.op));
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "D6.invalid_op_zeroed", err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL &&
               op_is_zero(f->op) && f->mode == (uint32_t)LV_MODE_RESTRICTED &&
               f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK,
               "err=%u opzero=%d mode=%u", (unsigned)err, op_is_zero(f->op), f->mode);

    /* D7: version mismatch -> reason VERSION_MISMATCH, table-default BLOCK. */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    req.versions.type_version += 1u;
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    f = &obs.last.fact;
    wp06_check(ctx, "D7.version_mismatch", err == LV_E_CONSTRAINT_CHANGED &&
               diag.reason == LV_REASON_VERSION_MISMATCH &&
               f->reason == (uint32_t)LV_REASON_VERSION_MISMATCH &&
               f->default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               f->category != 0u &&
               strcmp(obs.last.detail, "lvmps_gate_admit.versions") == 0,
               "err=%u reason=%u cat=0x%x detail=%s", (unsigned)err, (unsigned)diag.reason,
               f->category, obs.last.detail);

    /* D8: invalid subject (zero actor) produces no fault fact at all. */
    {
        uint32_t before = obs.calls;
        wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                     (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
        memset(&req.actor, 0, sizeof(req.actor));
        err = lvmps_gate_admit(gate, &req, &ticket, &diag);
        wp06_check(ctx, "D8.invalid_subject_no_fact", err == LV_E_INTERNAL &&
                   obs.calls == before && diag.flags == 0u,
                   "err=%u calls_delta=%u diag.flags=0x%x", (unsigned)err, obs.calls - before, diag.flags);
    }

    wp06_fx_destroy(&fx);
}

static void test_affected_inflight_and_hostile(wp06_ctx *ctx) {
    wp06_fx fx;
    wp06_observer obs;
    lv_gate *gate = NULL;
    hook_ctl ctl;
    lv_gate_hook hook;
    lv_gate_request req1, req2;
    lv_ticket t1, t2;
    lv_diag diag;
    lv_finish_report rep;
    lv_gate_stats st;
    lv_err err;
    uint32_t calls;

    wp06_check(ctx, "E.fx.init", wp06_fx_init(&fx, 32u, 4u) == LV_OK, "fixture");
    wp06_observer_init(&obs, (uint32_t)LV_OK);
    err = wp06_gate_new(&fx, &obs.iface, 0u, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "E.gate.new", err == LV_OK, "err=%u", (unsigned)err);

    memset(&ctl, 0, sizeof(ctl));
    ctl.verdict = LV_TRI_LEGAL;
    ctl.dec_status = LV_OK;
    ctl.reason = LV_REASON_NONE;
    ctl.ret = LV_OK;
    wp06_hook_init(&hook, (uint32_t)LV_GATE_HOOK_CHECK, (uint32_t)LV_HOOK_PATH_FAST,
                   "probe.toggle", 1u, &ctl, hook_eval);
    wp06_check(ctx, "E.hook.add", lvmps_gate_add_hook(gate, &hook, &diag) == LV_OK, "add");

    /* E1: one admitted op outstanding; next admission denied; fact reports the
     * current in-flight count (1), and the denied call reserves nothing. */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 3u, &req1);
    err = lvmps_gate_admit(gate, &req1, &t1, &diag);
    wp06_check(ctx, "E1.admit.first", err == LV_OK && t1.ticket_id == 1u && obs.calls == 0u,
               "err=%u ticket=%llu calls=%u", (unsigned)err, (unsigned long long)t1.ticket_id, obs.calls);
    ctl.verdict = LV_TRI_PROBLEM;
    ctl.reason = LV_REASON_OUT_OF_SCOPE;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 2u, &req2);
    err = lvmps_gate_admit(gate, &req2, &t2, &diag);
    wp06_check(ctx, "E1.reject.affected_inflight", err == LV_E_OUT_OF_SCOPE && obs.calls == 1u &&
               obs.last.fact.affected_inflight == 1u && obs.last.fact.commit_ref == 0u &&
               obs.last.fact.op.sequence == req2.op.sequence,
               "err=%u inflight=%llu", (unsigned)err, (unsigned long long)obs.last.fact.affected_inflight);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "E1.reject.reserves_nothing", t2.ticket_id == 0u &&
               1 && st.admitted == 1u && st.in_flight == 1u &&
               st.reserved_units == 3u && st.rejected == 1u && st.fault_full_emits == 1u,
               "admitted=%llu inflight=%llu res=%llu rejected=%llu",
               (unsigned long long)st.admitted, (unsigned long long)st.in_flight,
               (unsigned long long)st.reserved_units, (unsigned long long)st.rejected);

    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    err = lvmps_gate_finish(gate, &t1, &rep, &diag);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "E1.finish.performed_no_fault", err == LV_OK && diag.flags == 0u &&
               obs.calls == 1u && minimal_count(&fx) == 0u &&
               1 && st.in_flight == 0u && st.finished == 1u,
               "err=%u calls=%u inflight=%llu finished=%llu", (unsigned)err, obs.calls,
               (unsigned long long)st.in_flight, (unsigned long long)st.finished);

    /* E2: hostile observer mutates its borrowed fact + lies in out_diag while
     * returning LV_OK. Verdict/diag must be unchanged; next event is fresh. */
    obs.hostile_mutate = 1;
    obs.hostile_diag = 1;
    calls = obs.calls;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req2);
    err = lvmps_gate_admit(gate, &req2, &t2, &diag);
    wp06_check(ctx, "E2.hostile.verdict_unchanged", err == LV_E_OUT_OF_SCOPE &&
               diag.status == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
               diag.flags == 0u && diag.component != NULL &&
               strcmp(diag.component, WP06_GATE_COMPONENT_ID) == 0 &&
               diag.location != NULL && strcmp(diag.location, "lvmps_gate_admit.hook_problem") == 0 &&
               diag.detail == NULL,
               "err=%u diag.reason=%u flags=0x%x component=%s location=%s", (unsigned)err,
               (unsigned)diag.reason, diag.flags, diag.component ? diag.component : "NULL",
               diag.location ? diag.location : "NULL");
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "E2.hostile.obs_ok_counts_full_only", obs.calls == calls + 1u &&
               1 && st.fault_full_emits == 2u &&
               st.fault_minimal_fallbacks == 0u && st.fault_observer_failures == 0u &&
               minimal_count(&fx) == 0u,
               "full=%llu minfb=%llu obs_fail=%llu minimal_count=%u",
               (unsigned long long)st.fault_full_emits,
               (unsigned long long)st.fault_minimal_fallbacks,
               (unsigned long long)st.fault_observer_failures, minimal_count(&fx));
    obs.hostile_mutate = 0;
    obs.hostile_diag = 0;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req2);
    err = lvmps_gate_admit(gate, &req2, &t2, &diag);
    wp06_check(ctx, "E2.hostile.next_fact_fresh", err == LV_E_OUT_OF_SCOPE &&
               obs.last.fact.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
               obs.last.fact.category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT &&
               obs.last.fact.reason == (uint32_t)LV_REASON_OUT_OF_SCOPE &&
               obs.last.fact.subject.generation == fx.actor.generation &&
               obs.last.fact.fault_id == 0u &&
               strcmp(obs.last.detail, "lvmps_gate_admit.hook_problem") == 0 &&
               obs.last.fact.detail_hash == wp06_fnv("lvmps_gate_admit.hook_problem",
                                                     strlen("lvmps_gate_admit.hook_problem")),
               "phase=%u category=0x%x detail=%s", obs.last.fact.phase, obs.last.fact.category,
               obs.last.detail);

    /* E3: observer returns non-OK but lies that it succeeded in its own diag.
     * Gate must still perform the explicit minimal fallback. */
    obs.return_code = (uint32_t)LV_E_ARENA_FULL;
    obs.hostile_diag = 1;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req2);
    err = lvmps_gate_admit(gate, &req2, &t2, &diag);
    wp06_check(ctx, "E3.failing_lie.diag", err == LV_E_OUT_OF_SCOPE &&
               diag.status == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
               (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
               (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u &&
               diag.component != NULL && strcmp(diag.component, WP06_GATE_COMPONENT_ID) == 0 &&
               diag.location != NULL && strcmp(diag.location, "lvmps_gate_admit.hook_problem") == 0,
               "err=%u diag.reason=%u flags=0x%x location=%s", (unsigned)err, (unsigned)diag.reason,
               diag.flags, diag.location ? diag.location : "NULL");
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "E3.failing_lie.minimal", minimal_count(&fx) == 1u &&
               1 && st.fault_full_emits == 3u &&
               st.fault_minimal_fallbacks == 1u && st.fault_observer_failures == 1u,
               "minimal=%u full=%llu minfb=%llu obs_fail=%llu", minimal_count(&fx),
               (unsigned long long)st.fault_full_emits,
               (unsigned long long)st.fault_minimal_fallbacks,
               (unsigned long long)st.fault_observer_failures);

    wp06_fx_destroy(&fx);
}

static void test_unknown(wp06_ctx *ctx) {
    wp06_fx fx;
    wp06_observer obs;
    lv_gate *gate = NULL;
    lv_gate_request req, req2;
    lv_ticket t, t2;
    lv_diag diag;
    lv_finish_report rep, rep2;
    lv_gate_stats st;
    lv_err err;
    static const uint8_t evbytes[9] = {9u, 8u, 7u, 6u, 5u, 4u, 3u, 2u, 1u};
    lv_mono_time before, after;
    lv_fault_fact *f;
    uint64_t comp_hash;

    wp06_check(ctx, "G.fx.init", wp06_fx_init(&fx, 64u, 4u) == LV_OK, "fixture");
    wp06_observer_init(&obs, (uint32_t)LV_OK);
    err = wp06_gate_new(&fx, &obs.iface, 0u, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "G.gate.new", err == LV_OK, "err=%u", (unsigned)err);
    obs.stats_gate = gate;

    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 4u, &req);
    err = lvmps_gate_admit(gate, &req, &t, &diag);
    wp06_check(ctx, "G.admit", err == LV_OK && t.ticket_id == 1u && obs.calls == 0u &&
               minimal_count(&fx) == 0u, "err=%u ticket=%llu calls=%u", (unsigned)err,
               (unsigned long long)t.ticket_id, obs.calls);
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
    rep.target_status = LV_E_NOT_READY;
    rep.disposition_ref = UINT64_C(0x1234567890);
    rep.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    rep.evidence.version = 3u;
    rep.evidence.data = evbytes;
    rep.evidence.len = sizeof(evbytes);
    rep.evidence.flags = 0u;
    rep.evidence.digest = UINT64_C(0xF00D);
    memset(&before, 0, sizeof(before));
    (void)lvmps_clock_mono(&before);
    lvmps_diag_clear(&diag);
    err = lvmps_gate_finish(gate, &t, &rep, &diag);
    (void)lvmps_clock_mono(&after);
    f = &obs.last.fact;
    comp_hash = wp06_fnv(diag.component, strlen(diag.component));
    wp06_check(ctx, "G.finish.rc_diag", err == LV_OK && diag.status == LV_OK &&
               diag.reason == LV_REASON_NONE && diag.flags == 0u && diag.detail == NULL,
               "err=%u diag.status=%u flags=0x%x", (unsigned)err, (unsigned)diag.status, diag.flags);
    wp06_check(ctx, "G.obs.called", obs.calls == 1u && obs.last.valid == 1 &&
               obs.history_count == 1u, "calls=%u", obs.calls);
    wp06_check(ctx, "G.fact.phase_category", f->phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN &&
               f->reason == (uint32_t)LV_REASON_UNKNOWN_OUTCOME &&
               f->category == (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN &&
               f->effect_state == (uint32_t)LV_FAULT_EFFECT_UNKNOWN,
               "phase=%u reason=%u category=0x%x effect=%u", f->phase, f->reason,
               f->category, f->effect_state);
    wp06_check(ctx, "G.fact.action_pending", f->default_action == (uint32_t)LV_FAULT_ACTION_PENDING &&
               f->actual_action == (uint32_t)LV_FAULT_ACTION_PENDING && f->fallback_used == 0u &&
               f->flags == 0u && f->fallback_used <= 1u,
               "default=%u actual=%u fallback=%u flags=0x%x", f->default_action,
               f->actual_action, f->fallback_used, f->flags);
    wp06_check(ctx, "G.fact.mode_header", f->mode == (uint32_t)LV_MODE_RESTRICTED &&
               f->struct_size == (uint32_t)sizeof(lv_fault_fact) &&
               f->record_version == (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A &&
               f->fault_id == 0u && f->related_fault_id == 0u &&
               f->reserved_effect == 0u && f->reserved0 == 0u && f->reserved1 == 0u && f->reserved2 == 0u,
               "mode=%u version=%u fault_id=%llu", f->mode, f->record_version,
               (unsigned long long)f->fault_id);
    wp06_check(ctx, "G.fact.subject_refs", f->subject.realm == fx.actor.realm &&
               f->subject.instance == fx.actor.instance && f->subject.generation == fx.actor.generation &&
               f->domain.realm == fx.actor.realm && f->domain.instance == fx.actor.instance &&
               f->domain.generation == fx.actor.generation && cell_is_zero(f->task) &&
               f->execution_generation == fx.actor.generation &&
               f->op.sequence == t.op.sequence && f->commit_ref == t.ticket_id &&
               f->disposal_ref == 0u && f->effect_ref == 0u,
               "commit_ref=%llu ticket=%llu", (unsigned long long)f->commit_ref,
               (unsigned long long)t.ticket_id);
    wp06_check(ctx, "G.fact.boot_time", f->boot_generation == fx.boot_gen &&
               f->occurred_at.boot_generation == fx.boot_gen &&
               f->occurred_at.ns >= before.ns && f->occurred_at.ns <= after.ns,
               "boot=%llu occ.boot=%llu occ.ns=%llu range=[%llu,%llu]",
               (unsigned long long)f->boot_generation,
               (unsigned long long)f->occurred_at.boot_generation,
               (unsigned long long)f->occurred_at.ns,
               (unsigned long long)before.ns, (unsigned long long)after.ns);
    wp06_check(ctx, "G.fact.evidence", f->evidence.kind == (uint32_t)LV_EVIDENCE_POLICY &&
               f->evidence.version == 3u && f->evidence.flags == 0u && f->evidence.reserved == 0u &&
               f->evidence.len == sizeof(evbytes) && obs.last.evidence[0] == 9u &&
               obs.last.evidence[8] == 1u &&
               f->evidence.digest == wp06_fnv(evbytes, sizeof(evbytes)) &&
               obs.last.ev_ptr_seen != evbytes,
               "kind=%u len=%zu digest=0x%llx ptr_copied=%d", f->evidence.kind, f->evidence.len,
               (unsigned long long)f->evidence.digest, obs.last.ev_ptr_seen != evbytes);
    wp06_check(ctx, "G.fact.component_detail", f->component_id_hash == comp_hash &&
               f->component_version == 1u && diag.component != NULL &&
               strcmp(diag.component, WP06_GATE_COMPONENT_ID) == 0 &&
               obs.last.has_detail == 1 && diag.location != NULL &&
               strcmp(obs.last.detail, diag.location) == 0 &&
               strcmp(obs.last.detail, "lvmps_gate_finish") == 0 &&
               f->detail_hash == wp06_fnv(f->detail, strlen(f->detail)),
               "detail=%s component=%s", obs.last.detail, diag.component ? diag.component : "NULL");
    wp06_check(ctx, "G.fact.affected_after_release", f->affected_inflight == 0u &&
               f->affected_outbox == 0u && f->affected_pending == 0u &&
               f->disposition_plugin_id_hash == 0u && f->disposition_plugin_version == 0u &&
               f->disposition_plugin_path == 0u && f->disposition_plugin_api == 0u &&
               f->report_state == 0u && f->report_op == 0u &&
               f->response_deadline.ns == 0u && f->report_deadline.ns == 0u,
               "inflight=%llu outbox=%llu pending=%llu plugin_hash=0x%llx",
               (unsigned long long)f->affected_inflight, (unsigned long long)f->affected_outbox,
               (unsigned long long)f->affected_pending, (unsigned long long)f->disposition_plugin_id_hash);
    wp06_check(ctx, "G.fact.refs_zero", f->boundary_ref == 0u && f->rule_ref == 0u &&
               f->type_id == 0u && f->type_version == 0u && f->type_content_hash == 0u &&
               f->checker_id_hash == 0u && f->checker_version == 0u && f->checker_flags == 0u &&
               f->constraint_view_id == 0u && f->constraint_version == 0u && f->auth_ref == 0u &&
               f->outbox_ref == 0u && f->pending_ref == 0u, "all optional refs zero");
    wp06_check(ctx, "G.stats_at_observer_settled", obs.have_stats == 1 &&
               obs.stats_at_call.finished == 1u && obs.stats_at_call.in_flight == 0u &&
               obs.stats_at_call.reserved_units == 0u,
               "finished=%llu inflight=%llu reserved=%llu",
               (unsigned long long)obs.stats_at_call.finished,
               (unsigned long long)obs.stats_at_call.in_flight,
               (unsigned long long)obs.stats_at_call.reserved_units);
    wp06_check(ctx, "G.obs_ok_no_minimal_log", minimal_count(&fx) == 0u, "minimal=%u", minimal_count(&fx));
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "G.stats.full", 1 && st.admitted == 1u &&
               st.finished == 1u && st.in_flight == 0u && st.fault_full_emits == 1u &&
               st.fault_minimal_fallbacks == 0u && st.fault_observer_failures == 0u &&
               st.fault_minimal_emit_failures == 0u && st.fault_emit_failures == 0u,
               "admitted=%llu finished=%llu full=%llu minfb=%llu obsfail=%llu",
               (unsigned long long)st.admitted, (unsigned long long)st.finished,
               (unsigned long long)st.fault_full_emits,
               (unsigned long long)st.fault_minimal_fallbacks,
               (unsigned long long)st.fault_observer_failures);

    /* G2: same ticket + same report is idempotent: no second observer call. */
    lvmps_diag_clear(&diag);
    err = lvmps_gate_finish(gate, &t, &rep, &diag);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "G2.idempotent_no_second_observe", err == LV_OK && diag.flags == 0u &&
               obs.calls == 1u && 1 &&
               st.fault_full_emits == 1u && st.finished == 1u,
               "err=%u calls=%u full=%llu finished=%llu", (unsigned)err, obs.calls,
               (unsigned long long)st.fault_full_emits, (unsigned long long)st.finished);

    /* G3: different report on the same settled ticket is a conflict; no fact. */
    memset(&rep2, 0, sizeof(rep2));
    rep2.outcome = (uint32_t)LV_FINISH_NOT_PERFORMED;
    rep2.target_status = LV_OK;
    lvmps_diag_clear(&diag);
    err = lvmps_gate_finish(gate, &t, &rep2, &diag);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "G3.conflict_no_observe", err == LV_E_TYPE_MISMATCH &&
               diag.reason == LV_REASON_FINISH_CONFLICT && obs.calls == 1u &&
               1 && st.fault_full_emits == 1u,
               "err=%u reason=%u calls=%u", (unsigned)err, (unsigned)diag.reason, obs.calls);

    /* G4: two outstanding tickets; UNKNOWN for t2 while t1 remains in flight:
     * affected_inflight is 1 and only t2's reservation is released. */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 5u, &req);
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 6u, &req2);
    err = lvmps_gate_admit(gate, &req, &t, &diag);
    if (err == LV_OK) {
        err = lvmps_gate_admit(gate, &req2, &t2, &diag);
    }
    wp06_check(ctx, "G4.admit.two", err == LV_OK && t.ticket_id == 2u && t2.ticket_id == 3u,
               "err=%u tickets=%llu,%llu", (unsigned)err, (unsigned long long)t.ticket_id,
               (unsigned long long)t2.ticket_id);
    obs.stats_gate = gate;
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
    rep.target_status = LV_OK;
    err = lvmps_gate_finish(gate, &t2, &rep, &diag);
    wp06_check(ctx, "G4.unknown.inflight", err == LV_OK && diag.flags == 0u && obs.calls == 2u &&
               obs.last.fact.affected_inflight == 1u && obs.last.fact.commit_ref == t2.ticket_id &&
               obs.stats_at_call.finished == 2u && obs.stats_at_call.in_flight == 1u &&
               obs.stats_at_call.reserved_units == 5u,
               "inflight=%llu stats.inflight=%llu reserved=%llu calls=%u",
               (unsigned long long)obs.last.fact.affected_inflight,
               (unsigned long long)obs.stats_at_call.in_flight,
               (unsigned long long)obs.stats_at_call.reserved_units, obs.calls);
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    err = lvmps_gate_finish(gate, &t, &rep, &diag);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "G4.finish.first_no_fact", err == LV_OK && diag.flags == 0u && obs.calls == 2u &&
               1 && st.in_flight == 0u &&
               st.reserved_units == 0u && st.fault_full_emits == 2u && minimal_count(&fx) == 0u,
               "err=%u calls=%u inflight=%llu full=%llu", (unsigned)err, obs.calls,
               (unsigned long long)st.in_flight, (unsigned long long)st.fault_full_emits);

    /* G5: another UNKNOWN event gets a fresh fact with new commit_ref/op. */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &t2, &diag);
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
    rep.target_status = LV_OK;
    if (err == LV_OK) {
        err = lvmps_gate_finish(gate, &t2, &rep, &diag);
    }
    wp06_check(ctx, "G5.unknown.fresh_fact", err == LV_OK && diag.flags == 0u && obs.calls == 3u &&
               obs.last.fact.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN &&
               obs.last.fact.commit_ref == t2.ticket_id &&
               obs.last.fact.op.sequence == req.op.sequence &&
               obs.last.fact.evidence.len == 0u && obs.last.fact.evidence.kind == 0u &&
               obs.last.fact.category == (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN &&
               minimal_count(&fx) == 0u,
               "err=%u calls=%u commit_ref=%llu ev.len=%zu", (unsigned)err, obs.calls,
               (unsigned long long)obs.last.fact.commit_ref, obs.last.fact.evidence.len);

    wp06_fx_destroy(&fx);
}

static void test_minimal_fallbacks(wp06_ctx *ctx) {
    wp06_fx fx;
    wp06_observer obs;
    lv_gate *gate = NULL;
    hook_ctl ctl;
    lv_gate_hook hook;
    lv_gate_request req;
    lv_ticket ticket;
    lv_diag diag;
    lv_gate_stats st;
    lv_fault_record rec1, rec2;
    lv_finish_report rep;
    lv_err err;
    uint32_t n;

    wp06_check(ctx, "F.fx.init", wp06_fx_init(&fx, 8u, 0u) == LV_OK, "fixture");
    wp06_observer_init(&obs, (uint32_t)LV_E_ARENA_FULL);
    err = wp06_gate_new(&fx, &obs.iface, 0u, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "F.gate.new", err == LV_OK, "err=%u", (unsigned)err);

    memset(&ctl, 0, sizeof(ctl));
    ctl.verdict = LV_TRI_PROBLEM;
    ctl.dec_status = LV_OK;
    ctl.reason = LV_REASON_OUT_OF_SCOPE;
    ctl.ret = LV_OK;
    wp06_hook_init(&hook, (uint32_t)LV_GATE_HOOK_CHECK, (uint32_t)LV_HOOK_PATH_FAST,
                   "probe.fallback", 4u, &ctl, hook_eval);
    wp06_check(ctx, "F.hook.add", lvmps_gate_add_hook(gate, &hook, &diag) == LV_OK, "add");

    /* F1: non-NULL observer fails -> minimal record + MINIMAL_PROJECTION(bit3)
     * + diag FALLBACK_USED + stats; original err/reason/location unchanged. */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    wp06_check(ctx, "F1.observer_fail.err_preserved", err == LV_E_OUT_OF_SCOPE &&
               diag.status == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
               diag.location != NULL && strcmp(diag.location, "lvmps_gate_admit.hook_problem") == 0,
               "err=%u diag.reason=%u location=%s", (unsigned)err, (unsigned)diag.reason,
               diag.location ? diag.location : "NULL");
    wp06_check(ctx, "F1.observer_fail.diag_flags", (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
               (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
               "flags=0x%x", diag.flags);
    n = 0u;
    memset(&rec1, 0, sizeof(rec1));
    wp06_check(ctx, "F1.observer_fail.minimal_written", lvmps_fault_count(fx.minimal, &n) == LV_OK &&
               n == 1u && lvmps_fault_get(fx.minimal, 0u, &rec1) == LV_OK,
               "count=%u", n);
    wp06_check(ctx, "F1.observer_fail.bit3", (rec1.flags & (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION) != 0u &&
               (rec1.flags & ~(uint32_t)0xFu) == 0u &&
               rec1.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
               rec1.reason == (uint32_t)LV_REASON_OUT_OF_SCOPE &&
               rec1.default_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK &&
               rec1.actual_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK &&
               rec1.subject.generation == fx.actor.generation && rec1.op.sequence == req.op.sequence &&
               rec1.mode == (uint32_t)LV_MODE_RESTRICTED && rec1.commit_ref == 0u,
               "flags=0x%x phase=%u reason=%u mode=%u subject_gen=%llu",
               rec1.flags, rec1.phase, rec1.reason, rec1.mode,
               (unsigned long long)rec1.subject.generation);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "F1.observer_fail.stats", 1 &&
               st.rejected == 1u && st.fault_full_emits == 0u && st.fault_minimal_fallbacks == 1u &&
               st.fault_observer_failures == 1u && st.fault_minimal_emit_failures == 0u &&
               st.fault_emit_failures == 0u && obs.calls == 1u,
               "rejected=%llu full=%llu minfb=%llu obsfail=%llu minfail=%llu emitfail=%llu calls=%u",
               (unsigned long long)st.rejected, (unsigned long long)st.fault_full_emits,
               (unsigned long long)st.fault_minimal_fallbacks,
               (unsigned long long)st.fault_observer_failures,
               (unsigned long long)st.fault_minimal_emit_failures,
               (unsigned long long)st.fault_emit_failures, obs.calls);

    /* F2: observer recovers -> next event is full-field only; no new minimal. */
    obs.return_code = (uint32_t)LV_OK;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "F2.recover.full_only", err == LV_E_OUT_OF_SCOPE && diag.flags == 0u &&
               obs.calls == 2u && obs.last.fact.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
               obs.last.fact.category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT &&
               minimal_count(&fx) == 1u && 1 &&
               st.fault_full_emits == 1u && st.fault_minimal_fallbacks == 1u &&
               st.fault_observer_failures == 1u,
               "diag.flags=0x%x calls=%u minimal=%u full=%llu minfb=%llu obsfail=%llu",
               diag.flags, obs.calls, minimal_count(&fx),
               (unsigned long long)st.fault_full_emits,
               (unsigned long long)st.fault_minimal_fallbacks,
               (unsigned long long)st.fault_observer_failures);

    /* F3: UNKNOWN settlement with failing observer -> UNKNOWN minimal record. */
    ctl.verdict = LV_TRI_LEGAL;
    ctl.reason = LV_REASON_NONE;
    obs.return_code = (uint32_t)LV_E_NOT_READY;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 2u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
    rep.target_status = LV_OK;
    if (err == LV_OK) {
        err = lvmps_gate_finish(gate, &ticket, &rep, &diag);
    }
    n = 0u;
    memset(&rec2, 0, sizeof(rec2));
    wp06_check(ctx, "F3.unknown_fail.rc_diag", err == LV_OK && diag.status == LV_OK &&
               diag.reason == LV_REASON_NONE &&
               (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
               (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
               "err=%u diag.flags=0x%x", (unsigned)err, diag.flags);
    wp06_check(ctx, "F3.unknown_fail.minimal_unknown", lvmps_fault_count(fx.minimal, &n) == LV_OK &&
               n == 2u && lvmps_fault_get(fx.minimal, 1u, &rec2) == LV_OK &&
               (rec2.flags & (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION) != 0u &&
               rec2.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN &&
               rec2.reason == (uint32_t)LV_REASON_UNKNOWN_OUTCOME &&
               rec2.commit_ref == ticket.ticket_id &&
               rec2.subject.generation == fx.actor.generation &&
               rec2.default_disposition == (uint32_t)LV_FAULT_DISPOSITION_REPORT &&
               rec2.actual_disposition == (uint32_t)LV_FAULT_DISPOSITION_REPORT,
               "count=%u flags=0x%x phase=%u reason=%u commit_ref=%llu", n, rec2.flags,
               rec2.phase, rec2.reason, (unsigned long long)rec2.commit_ref);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "F3.unknown_fail.stats", 1 &&
               st.admitted == 1u && st.rejected == 2u &&
               st.finished == 1u && st.in_flight == 0u && st.reserved_units == 0u &&
               st.fault_full_emits == 1u && st.fault_minimal_fallbacks == 2u &&
               st.fault_observer_failures == 2u && st.fault_minimal_emit_failures == 0u &&
               st.fault_emit_failures == 0u,
               "finished=%llu inflight=%llu minfb=%llu obsfail=%llu full=%llu",
               (unsigned long long)st.finished, (unsigned long long)st.in_flight,
               (unsigned long long)st.fault_minimal_fallbacks,
               (unsigned long long)st.fault_observer_failures,
               (unsigned long long)st.fault_full_emits);

    wp06_fx_destroy(&fx);

    /* F4: NULL observer is legal explicit fallback: minimal record bit3,
     * diag FALLBACK_USED, minimal_fallbacks++ and observer_failures stays 0
     * (observer_failures = "observer returned non-LV_OK"; header field comment). */
    {
        wp06_fx fx2;
        lv_gate *g2 = NULL;
        wp06_check(ctx, "F4.fx.init", wp06_fx_init(&fx2, 8u, 0u) == LV_OK, "fixture");
        err = wp06_gate_new(&fx2, NULL, 0u, 0u, 4u, 16u, &g2);
        wp06_check(ctx, "F4.gate.new", err == LV_OK, "err=%u", (unsigned)err);
        wp06_request(&fx2, g2, fx2.actor, fx2.target_unrestricted, WP06_TARGET_TYPE,
                     (uint32_t)LV_MODE_UNRESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
        err = lvmps_gate_admit(g2, &req, &ticket, &diag);
        memset(&rec1, 0, sizeof(rec1));
        n = 0u;
        wp06_check(ctx, "F4.null.reject_diag", err == LV_E_OUT_OF_SCOPE &&
                   diag.reason == LV_REASON_MODE_VIOLATION &&
                   (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                   (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
                   "err=%u flags=0x%x", (unsigned)err, diag.flags);
        wp06_check(ctx, "F4.null.minimal_bit3", lvmps_fault_count(fx2.minimal, &n) == LV_OK &&
                   n == 1u && lvmps_fault_get(fx2.minimal, 0u, &rec1) == LV_OK &&
                   (rec1.flags & (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION) != 0u &&
                   rec1.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                   rec1.mode == (uint32_t)LV_MODE_UNRESTRICTED &&
                   rec1.subject.generation == fx2.actor.generation,
                   "count=%u flags=0x%x phase=%u", n, rec1.flags, rec1.phase);
        /* UNKNOWN with NULL observer. */
        wp06_request(&fx2, g2, fx2.actor, fx2.target, WP06_TARGET_TYPE,
                     (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 1u, &req);
        err = lvmps_gate_admit(g2, &req, &ticket, &diag);
        memset(&rep, 0, sizeof(rep));
        rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
        rep.target_status = LV_OK;
        if (err == LV_OK) {
            err = lvmps_gate_finish(g2, &ticket, &rep, &diag);
        }
        n = 0u;
        memset(&rec2, 0, sizeof(rec2));
        wp06_check(ctx, "F4.null.unknown_fallback", err == LV_OK &&
                   (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                   (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u &&
                   lvmps_fault_count(fx2.minimal, &n) == LV_OK && n == 2u &&
                   lvmps_fault_get(fx2.minimal, 1u, &rec2) == LV_OK &&
                   (rec2.flags & (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION) != 0u &&
                   rec2.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN &&
                   rec2.commit_ref == ticket.ticket_id,
                   "err=%u diag.flags=0x%x count=%u rec.flags=0x%x", (unsigned)err,
                   diag.flags, n, rec2.flags);
        lvmps_gate_stats(g2, &st);
        wp06_check(ctx, "F4.null.stats", 1 &&
                   st.rejected == 1u && st.admitted == 1u && st.finished == 1u &&
                   st.in_flight == 0u && st.fault_full_emits == 0u &&
                   st.fault_minimal_fallbacks == 2u && st.fault_observer_failures == 0u &&
                   st.fault_minimal_emit_failures == 0u && st.fault_emit_failures == 0u,
                   "rejected=%llu admitted=%llu finished=%llu minfb=%llu obsfail=%llu",
                   (unsigned long long)st.rejected, (unsigned long long)st.admitted,
                   (unsigned long long)st.finished,
                   (unsigned long long)st.fault_minimal_fallbacks,
                   (unsigned long long)st.fault_observer_failures);
        wp06_fx_destroy(&fx2);
    }

    /* F5: minimal emit also fails (M0 log full) -> FAULT_UNRECORDED; first
     * record unchanged; stats minimal_emit_failures/fault_emit_failures++;
     * minimal_fallbacks counts only written minimal records. */
    {
        wp06_fx fx3;
        lv_gate *g3 = NULL;
        hook_ctl ctl3;
        lv_gate_hook hook3;
        wp06_observer obs3;
        lv_fault_record first, after;
        wp06_check(ctx, "F5.fx.init", wp06_fx_init(&fx3, 1u, 0u) == LV_OK, "fixture");
        wp06_observer_init(&obs3, (uint32_t)LV_E_ARENA_FULL);
        err = wp06_gate_new(&fx3, &obs3.iface, 0u, 0u, 4u, 16u, &g3);
        wp06_check(ctx, "F5.gate.new", err == LV_OK, "err=%u", (unsigned)err);
        memset(&ctl3, 0, sizeof(ctl3));
        ctl3.verdict = LV_TRI_PROBLEM;
        ctl3.dec_status = LV_OK;
        ctl3.reason = LV_REASON_OUT_OF_SCOPE;
        ctl3.ret = LV_OK;
        wp06_hook_init(&hook3, (uint32_t)LV_GATE_HOOK_CHECK, (uint32_t)LV_HOOK_PATH_FAST,
                       "probe.full.minimal", 1u, &ctl3, hook_eval);
        wp06_check(ctx, "F5.hook.add", lvmps_gate_add_hook(g3, &hook3, &diag) == LV_OK, "add");
        wp06_request(&fx3, g3, fx3.actor, fx3.target, WP06_TARGET_TYPE,
                     (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
        err = lvmps_gate_admit(g3, &req, &ticket, &diag);
        memset(&first, 0, sizeof(first));
        n = 0u;
        wp06_check(ctx, "F5.first.written", err == LV_E_OUT_OF_SCOPE &&
                   (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                   (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u &&
                   lvmps_fault_count(fx3.minimal, &n) == LV_OK && n == 1u &&
                   lvmps_fault_get(fx3.minimal, 0u, &first) == LV_OK &&
                   (first.flags & (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION) != 0u,
                   "err=%u flags=0x%x count=%u", (unsigned)err, diag.flags, n);
        wp06_request(&fx3, g3, fx3.actor, fx3.target, WP06_TARGET_TYPE,
                     (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
        err = lvmps_gate_admit(g3, &req, &ticket, &diag);
        memset(&after, 0, sizeof(after));
        n = 0u;
        wp06_check(ctx, "F5.second.unrecorded_diag", err == LV_E_OUT_OF_SCOPE &&
                   diag.status == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
                   (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                   (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u &&
                   diag.location != NULL && strcmp(diag.location, "lvmps_gate_admit.hook_problem") == 0,
                   "err=%u diag.reason=%u flags=0x%x", (unsigned)err, (unsigned)diag.reason, diag.flags);
        wp06_check(ctx, "F5.second.first_record_unchanged", lvmps_fault_count(fx3.minimal, &n) == LV_OK &&
                   n == 1u && lvmps_fault_get(fx3.minimal, 0u, &after) == LV_OK &&
                   memcmp(&first, &after, sizeof(first)) == 0,
                   "count=%u unchanged=%d", n, memcmp(&first, &after, sizeof(first)) == 0);
        lvmps_gate_stats(g3, &st);
        wp06_check(ctx, "F5.second.stats", 1 &&
                   st.rejected == 2u && st.fault_full_emits == 0u &&
                   st.fault_minimal_fallbacks == 1u && st.fault_observer_failures == 2u &&
                   st.fault_minimal_emit_failures == 1u && st.fault_emit_failures == 1u &&
                   obs3.calls == 2u,
                   "rejected=%llu full=%llu minfb=%llu obsfail=%llu minfail=%llu emitfail=%llu",
                   (unsigned long long)st.rejected, (unsigned long long)st.fault_full_emits,
                   (unsigned long long)st.fault_minimal_fallbacks,
                   (unsigned long long)st.fault_observer_failures,
                   (unsigned long long)st.fault_minimal_emit_failures,
                   (unsigned long long)st.fault_emit_failures);
        wp06_fx_destroy(&fx3);
    }

    /* F6: NULL observer + full minimal log on UNKNOWN: finish still LV_OK,
     * FAULT_UNRECORDED is reported. */
    {
        wp06_fx fx4;
        lv_gate *g4 = NULL;
        lv_fault_record first, after;
        wp06_check(ctx, "F6.fx.init", wp06_fx_init(&fx4, 1u, 0u) == LV_OK, "fixture");
        err = wp06_gate_new(&fx4, NULL, 0u, 0u, 4u, 16u, &g4);
        wp06_check(ctx, "F6.gate.new", err == LV_OK, "err=%u", (unsigned)err);
        wp06_request(&fx4, g4, fx4.actor, fx4.target, WP06_TARGET_TYPE,
                     (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
        err = lvmps_gate_admit(g4, &req, &ticket, &diag);
        memset(&rep, 0, sizeof(rep));
        rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
        rep.target_status = LV_OK;
        if (err == LV_OK) {
            err = lvmps_gate_finish(g4, &ticket, &rep, &diag);
        }
        memset(&first, 0, sizeof(first));
        n = 0u;
        wp06_check(ctx, "F6.first.unknown_minimal", err == LV_OK &&
                   (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                   (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u &&
                   lvmps_fault_count(fx4.minimal, &n) == LV_OK && n == 1u &&
                   lvmps_fault_get(fx4.minimal, 0u, &first) == LV_OK &&
                   (first.flags & (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION) != 0u,
                   "err=%u flags=0x%x count=%u", (unsigned)err, diag.flags, n);
        wp06_request(&fx4, g4, fx4.actor, fx4.target, WP06_TARGET_TYPE,
                     (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
        err = lvmps_gate_admit(g4, &req, &ticket, &diag);
        if (err == LV_OK) {
            err = lvmps_gate_finish(g4, &ticket, &rep, &diag);
        }
        memset(&after, 0, sizeof(after));
        n = 0u;
        wp06_check(ctx, "F6.second.unknown_unrecorded", err == LV_OK &&
                   diag.status == LV_OK &&
                   (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                   (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u &&
                   lvmps_fault_count(fx4.minimal, &n) == LV_OK && n == 1u &&
                   lvmps_fault_get(fx4.minimal, 0u, &after) == LV_OK &&
                   memcmp(&first, &after, sizeof(first)) == 0,
                   "err=%u flags=0x%x count=%u unchanged=%d", (unsigned)err, diag.flags, n,
                   memcmp(&first, &after, sizeof(first)) == 0);
        lvmps_gate_stats(g4, &st);
        wp06_check(ctx, "F6.stats", 1 &&
                   st.admitted == 2u && st.finished == 2u && st.in_flight == 0u &&
                   st.fault_full_emits == 0u && st.fault_minimal_fallbacks == 1u &&
                   st.fault_observer_failures == 0u && st.fault_minimal_emit_failures == 1u &&
                   st.fault_emit_failures == 1u,
                   "admitted=%llu finished=%llu minfb=%llu emitfail=%llu minfail=%llu",
                   (unsigned long long)st.admitted, (unsigned long long)st.finished,
                   (unsigned long long)st.fault_minimal_fallbacks,
                   (unsigned long long)st.fault_emit_failures,
                   (unsigned long long)st.fault_minimal_emit_failures);
        wp06_fx_destroy(&fx4);
    }
}

/* ---------------- lock-outside concurrency ---------------- */
typedef struct block_state {
    _Atomic int entered;
    _Atomic int other_done;
    _Atomic int other_done_at_observe;
    _Atomic int timed_out;
} block_state;

static block_state g_block;

static void block_on_call(wp06_observer *obs, const lv_fault_fact *fact) {
    (void)obs;
    (void)fact;
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 1000000L;
    atomic_store(&g_block.entered, 1);
    for (int i = 0; i < 1500; i++) {
        if (atomic_load(&g_block.other_done) != 0) {
            atomic_store(&g_block.other_done_at_observe, 1);
            return;
        }
        (void)nanosleep(&ts, NULL);
    }
    atomic_store(&g_block.timed_out, 1);
    atomic_store(&g_block.other_done_at_observe, atomic_load(&g_block.other_done));
}

typedef struct other_thread_arg {
    wp06_fx *fx;
    lv_gate *gate;
    lv_err err;
} other_thread_arg;

static void *other_thread(void *p) {
    other_thread_arg *a = (other_thread_arg *)p;
    lv_gate_request req;
    lv_ticket t;
    lv_finish_report rep;
    lv_diag diag;
    while (atomic_load(&g_block.entered) == 0) {
        sched_yield();
    }
    wp06_request(a->fx, a->gate, a->fx->actor2, a->fx->target2, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    a->err = lvmps_gate_admit(a->gate, &req, &t, &diag);
    if (a->err == LV_OK) {
        memset(&rep, 0, sizeof(rep));
        rep.outcome = (uint32_t)LV_FINISH_PERFORMED;
        rep.target_status = LV_OK;
        a->err = lvmps_gate_finish(a->gate, &t, &rep, &diag);
    }
    atomic_store(&g_block.other_done, 1);
    return NULL;
}

static void test_observer_outside_gate_lock(wp06_ctx *ctx) {
    wp06_fx fx;
    wp06_observer obs;
    lv_gate *gate = NULL;
    lv_gate_request req;
    lv_ticket ticket;
    lv_diag diag;
    lv_finish_report rep;
    pthread_t th;
    other_thread_arg arg;
    lv_err err;

    /* H1: observer blocks during rejection; another thread completes a full
     * admit+finish on the same gate while observer is still inside. Rejection
     * is a mode violation (no hooks), so the other actor's valid request can
     * succeed concurrently. */
    wp06_check(ctx, "H.fx.init", wp06_fx_init(&fx, 32u, 4u) == LV_OK, "fixture");
    wp06_observer_init(&obs, (uint32_t)LV_OK);
    err = wp06_gate_new(&fx, &obs.iface, 0u, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "H1.gate.new", err == LV_OK, "err=%u", (unsigned)err);
    memset((void *)&g_block, 0, sizeof(g_block));
    obs.on_call = block_on_call;
    arg.fx = &fx;
    arg.gate = gate;
    arg.err = LV_E_INTERNAL;
    wp06_request(&fx, gate, fx.actor, fx.target_unrestricted, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_UNRESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    wp06_check(ctx, "H1.thread.create", pthread_create(&th, NULL, other_thread, &arg) == 0, "pthread");
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    (void)pthread_join(th, NULL);
    wp06_check(ctx, "H1.reject.observer_outside_lock", err == LV_E_OUT_OF_SCOPE &&
               obs.calls == 1u && atomic_load(&g_block.other_done) == 1 &&
               atomic_load(&g_block.other_done_at_observe) == 1 &&
               atomic_load(&g_block.timed_out) == 0 && arg.err == LV_OK,
               "reject_err=%u calls=%u other_done_at_observe=%d timed_out=%d other_err=%u",
               (unsigned)err, obs.calls, atomic_load(&g_block.other_done_at_observe),
               atomic_load(&g_block.timed_out), (unsigned)arg.err);
    wp06_fx_destroy(&fx);

    /* H2: observer blocks during UNKNOWN settlement; another thread completes
     * admit+finish on the same gate while observer is still inside. */
    wp06_check(ctx, "H2.fx.init", wp06_fx_init(&fx, 32u, 4u) == LV_OK, "fixture");
    wp06_observer_init(&obs, (uint32_t)LV_OK);
    err = wp06_gate_new(&fx, &obs.iface, 0u, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "H2.gate.new", err == LV_OK, "err=%u", (unsigned)err);
    obs.stats_gate = gate;
    memset((void *)&g_block, 0, sizeof(g_block));
    obs.on_call = block_on_call;
    arg.fx = &fx;
    arg.gate = gate;
    arg.err = LV_E_INTERNAL;
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
    rep.target_status = LV_OK;
    wp06_check(ctx, "H2.thread.create", pthread_create(&th, NULL, other_thread, &arg) == 0, "pthread");
    if (err == LV_OK) {
        err = lvmps_gate_finish(gate, &ticket, &rep, &diag);
    }
    (void)pthread_join(th, NULL);
    wp06_check(ctx, "H2.unknown.observer_outside_lock", err == LV_OK &&
               diag.flags == 0u && obs.calls == 1u &&
               atomic_load(&g_block.other_done) == 1 &&
               atomic_load(&g_block.other_done_at_observe) == 1 &&
               atomic_load(&g_block.timed_out) == 0 && arg.err == LV_OK &&
               obs.stats_at_call.finished == 1u && obs.stats_at_call.in_flight == 0u,
               "finish_err=%u calls=%u other_done_at_observe=%d timed_out=%d other_err=%u stats.finished=%llu stats.inflight=%llu",
               (unsigned)err, obs.calls, atomic_load(&g_block.other_done_at_observe),
               atomic_load(&g_block.timed_out), (unsigned)arg.err,
               (unsigned long long)obs.stats_at_call.finished,
               (unsigned long long)obs.stats_at_call.in_flight);
    wp06_fx_destroy(&fx);
}

int main(void) {
    wp06_ctx ctx;
    wp06_init(&ctx, "M10-WP06-P01", "real-abi");
    test_create_and_observer_immutability(&ctx);
    test_hook_rejections(&ctx);
    test_hook_status_and_categories(&ctx);
    test_missing_required_and_non_hook(&ctx);
    test_affected_inflight_and_hostile(&ctx);
    test_unknown(&ctx);
    test_minimal_fallbacks(&ctx);
    test_observer_outside_gate_lock(&ctx);
    return wp06_finish(&ctx);
}

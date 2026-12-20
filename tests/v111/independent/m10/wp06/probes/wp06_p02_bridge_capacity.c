/* WP-06 independent probe P02: real gate/fault bridge, capacity reservation
 * (facts + 2 audits), ordinary emit occupancy, late-config fail closed and an
 * independent public-ops observer injection. Includes the documented internal
 * host adapter header only to drive the real bridge under test; all fault
 * facts, ops calls and assertions use the public fault/gate contract. */
#define _POSIX_C_SOURCE 200809L
#include "wp06_fixture.h"
#include "wp06_probe_common.h"
#include "internal/fault/fault_internal.h"
#include "internal/fault/gate_fault_bridge.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef struct hook_ctl {
    lv_tri verdict;
    lv_reason reason;
    lv_evidence ev;
} hook_ctl;

static lv_err hook_problem(void *ctx, const lv_gate_request *req, lv_hook_decision *dec) {
    hook_ctl *c = (hook_ctl *)ctx;
    (void)req;
    memset(dec, 0, sizeof(*dec));
    dec->verdict = c->verdict;
    dec->status = LV_OK;
    dec->reason = c->reason;
    dec->evidence = c->ev;
    return LV_OK;
}

static void make_ordinary_fact(wp06_fx *fx, lv_fault_fact *f) {
    memset(f, 0, sizeof(*f));
    f->struct_size = (uint32_t)sizeof(*f);
    f->record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
    f->flags = 0u;
    f->mode = (uint32_t)LV_MODE_RESTRICTED;
    f->phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
    f->reason = (uint32_t)LV_REASON_OUT_OF_SCOPE;
    f->category = (uint32_t)LV_FAULT_CAT_CONSTRAINT;
    f->effect_state = (uint32_t)LV_FAULT_EFFECT_NO;
    f->default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    f->actual_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    f->fallback_used = 0u;
    f->subject = fx->actor;
    f->domain = fx->actor;
    f->execution_generation = fx->actor.generation;
    f->detail = "probe.ordinary.fact";
}

static uint32_t minimal_count(wp06_fx *fx) {
    uint32_t n = 0u;
    if (fx->minimal != NULL && lvmps_fault_count(fx->minimal, &n) == LV_OK) {
        return n;
    }
    return 0u;
}

static lv_err p02_gate_with_bridge(wp06_fx *fx, lvmps_gate_fault_bridge *br,
                                   uint32_t required, uint32_t max_hooks,
                                   uint32_t max_tickets, lv_gate **out) {
    lv_gate_config cfg;
    lv_gate_versions v = wp06_versions();
    lv_err err;
    wp06_cfg(fx, NULL, required, 0u, max_hooks, max_tickets, &cfg);
    lvmps_gate_fault_bridge_inject(&cfg, br);
    err = lvmps_gate_create(&cfg, out);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_gate_set_versions(*out, &fx->actor, &v, NULL);
    if (err == LV_OK) {
        err = lvmps_gate_set_versions(*out, &fx->actor2, &v, NULL);
    }
    return err;
}

static void set_diag_ok(lv_diag *d) {
    lvmps_diag_clear(d);
}

/* ---------------- independent public-ops observer injection ---------------- */
typedef struct emit_obs {
    lv_fault_observer iface;
    const lv_faults_ops *ops;
    lv_faults *faults;
    uint32_t calls;
    uint32_t failures;
    lv_err last_rc;
} emit_obs;

static lv_err emit_obs_cb(void *ctx, const lv_fault_fact *fact, lv_diag *out_diag) {
    emit_obs *o = (emit_obs *)ctx;
    lv_fault_fact out;
    lv_err err;
    o->calls++;
    memset(&out, 0, sizeof(out));
    err = o->ops->emit(o->faults, fact, &out, out_diag);
    o->last_rc = err;
    if (err != LV_OK) {
        o->failures++;
    }
    return err;
}

static void test_public_ops_injection(wp06_ctx *ctx) {
    wp06_fx fx;
    lv_faults *faults = NULL;
    emit_obs eo;
    lv_gate *gate = NULL;
    lv_gate_request req;
    lv_ticket ticket;
    lv_diag diag;
    lv_gate_stats st;
    lv_fault_fact got;
    uint32_t n = 0u;
    lv_err err;

    wp06_check(ctx, "I.fx.init", wp06_fx_init(&fx, 16u, 0u) == LV_OK, "fixture");
    err = wp06_faults_open(&fx, 1u, 2u, &faults);
    wp06_check(ctx, "I.faults.open", err == LV_OK && faults != NULL, "err=%u", (unsigned)err);
    memset(&eo, 0, sizeof(eo));
    eo.iface.api_version = LVMPS_FAULT_OBSERVER_API_VERSION;
    eo.iface.struct_size = (uint32_t)sizeof(lv_fault_observer);
    eo.iface.ctx = &eo;
    eo.iface.observe = emit_obs_cb;
    eo.ops = wp06_builtin_faults_ops();
    eo.faults = faults;

    err = wp06_gate_new(&fx, &eo.iface, 0u, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "I.gate.new", err == LV_OK, "err=%u", (unsigned)err);
    /* first rejection: public ops->emit succeeds -> full fact, no minimal. */
    wp06_request(&fx, gate, fx.actor, fx.target_unrestricted, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_UNRESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    wp06_check(ctx, "I.first.emit_ok", err == LV_E_OUT_OF_SCOPE && diag.flags == 0u &&
               eo.calls == 1u && eo.failures == 0u && eo.last_rc == LV_OK &&
               minimal_count(&fx) == 0u,
               "err=%u flags=0x%x calls=%u minimal=%u", (unsigned)err, diag.flags,
               eo.calls, minimal_count(&fx));
    memset(&got, 0, sizeof(got));
    err = eo.ops->count_facts(faults, &n);
    wp06_check(ctx, "I.first.stored_full", err == LV_OK && n == 1u &&
               eo.ops->get_fact(faults, 0u, &got, &diag) == LV_OK &&
               got.fault_id != 0u && got.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
               got.category == (uint32_t)LV_FAULT_CAT_MODE_VIOLATION &&
               got.reason == (uint32_t)LV_REASON_MODE_VIOLATION &&
               (got.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u &&
               got.detail != NULL && strcmp(got.detail, "lvmps_gate_admit.target") == 0,
               "count=%u fault_id=%llu flags=0x%x detail=%s", n, (unsigned long long)got.fault_id,
               got.flags, got.detail ? got.detail : "NULL");
    /* second rejection: ops->emit full (max_facts=1) -> gate explicit minimal. */
    wp06_request(&fx, gate, fx.actor, fx.target_unrestricted, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_UNRESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "I.second.emit_full_fallback", err == LV_E_OUT_OF_SCOPE &&
               diag.reason == LV_REASON_MODE_VIOLATION &&
               (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
               (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u &&
               eo.calls == 2u && eo.failures == 1u && eo.last_rc == LV_E_ARENA_FULL &&
               minimal_count(&fx) == 1u &&
               1 && st.fault_full_emits == 1u &&
               st.fault_minimal_fallbacks == 1u && st.fault_observer_failures == 1u,
               "err=%u flags=0x%x calls=%u/fail=%u rc=%u minimal=%u full=%llu minfb=%llu obsfail=%llu",
               (unsigned)err, diag.flags, eo.calls, eo.failures, (unsigned)eo.last_rc,
               minimal_count(&fx), (unsigned long long)st.fault_full_emits,
               (unsigned long long)st.fault_minimal_fallbacks,
               (unsigned long long)st.fault_observer_failures);
    wp06_check(ctx, "I.no_delete_api_integration", eo.ops->count_facts(faults, &n) == LV_OK && n == 1u,
               "full fact count stays %u (append-only)", n);
    wp06_fx_destroy(&fx);
}

/* ---------------- fake ops for bridge validation ---------------- */
static uint32_t g_fake_calls = 0u;
static lv_err g_fake_rc = LV_OK;
static lv_fault_fact g_fake_last;
static uint8_t g_fake_ev[LVMPS_FAULT_EVIDENCE_MAX];
static int g_fake_has_ev = 0;

static lv_err fake_emit(lv_faults *faults, const lv_fault_fact *fact,
                        lv_fault_fact *out, lv_diag *diag) {
    (void)faults;
    (void)out;
    (void)diag;
    g_fake_calls++;
    memset(&g_fake_last, 0, sizeof(g_fake_last));
    g_fake_last = *fact;
    if (fact->evidence.data != NULL && fact->evidence.len > 0u &&
        fact->evidence.len <= sizeof(g_fake_ev)) {
        memcpy(g_fake_ev, fact->evidence.data, fact->evidence.len);
        g_fake_last.evidence.data = g_fake_ev;
        g_fake_has_ev = 1;
    } else {
        g_fake_has_ev = 0;
    }
    return g_fake_rc;
}

static void test_bridge_main_capacity(wp06_ctx *ctx) {
    wp06_fx fx;
    lvmps_gate_fault_bridge br;
    const lv_faults_ops *ops;
    lv_faults_config fcfg;
    lv_faults *faults = NULL;
    lv_diag diag;
    lv_fault_fact ord, out, got;
    lv_fault_audit_record audit, audits[4];
    uint32_t n = 0u, ac = 0u, ingested = 0u;
    lv_fault_fact_stats fst;
    lv_err err;
    lv_gate *gate = NULL;
    lv_gate_request req;
    lv_ticket ticket;
    lv_gate_stats st;
    hook_ctl ctl;
    lv_gate_hook hook;
    lv_gate_stats gate_st;
    static const uint8_t evbytes[4] = {0x11u, 0x22u, 0x33u, 0x44u};
    uint64_t first_ord_id = 0u;
    lv_op_id first_gate_op;

    wp06_check(ctx, "B.fx.init", wp06_fx_init(&fx, 64u, 0u) == LV_OK, "fixture");
    ops = wp06_builtin_faults_ops();
    wp06_check(ctx, "B.ops.builtin", ops != NULL && ops->api_version == LVMPS_FAULTS_API_VERSION &&
               ops->struct_size == (uint32_t)sizeof(lv_faults_ops) && ops->emit != NULL &&
               ops->open != NULL && ops->close != NULL, "built-in faults ops table");
    wp06_faults_cfg(&fx, 4u, 8u, &fcfg);
    memset(&br, 0, sizeof(br));
    set_diag_ok(&diag);
    err = lvmps_gate_fault_bridge_open(&br, ops, &fcfg, 2u, &faults, &diag);
    wp06_check(ctx, "B.bridge.open_reserve2", err == LV_OK && faults != NULL &&
               br.observer.api_version == LVMPS_FAULT_OBSERVER_API_VERSION &&
               br.observer.struct_size == (uint32_t)sizeof(lv_fault_observer) &&
               br.observer.observe != NULL && br.observer.ctx == &br &&
               br.reserved_facts == 2u && br.reserved_audits == 4u &&
               br.observe_calls == 0u && br.observe_failures == 0u,
               "err=%u reserved facts/audits=%u/%u", (unsigned)err, br.reserved_facts, br.reserved_audits);

    /* ordinary emits can use only max_facts - reserved = 2 facts and
     * max_audits - 2*reserved = 4 audits. Each emit writes 2 audits. */
    make_ordinary_fact(&fx, &ord);
    memset(&out, 0, sizeof(out));
    err = ops->emit(faults, &ord, &out, &diag);
    first_ord_id = out.fault_id;
    wp06_check(ctx, "B.ordinary.first", err == LV_OK && out.fault_id != 0u,
               "err=%u fault_id=%llu", (unsigned)err, (unsigned long long)out.fault_id);
    memset(&out, 0, sizeof(out));
    err = ops->emit(faults, &ord, &out, &diag);
    wp06_check(ctx, "B.ordinary.second", err == LV_OK && out.fault_id != 0u,
               "err=%u fault_id=%llu", (unsigned)err, (unsigned long long)out.fault_id);
    memset(&out, 0, sizeof(out));
    err = ops->emit(faults, &ord, &out, &diag);
    wp06_check(ctx, "B.ordinary.third_rejected_fact_capacity", err == LV_E_ARENA_FULL &&
               diag.reason == LV_REASON_FAULT_LOG_FULL &&
               diag.detail != NULL && strcmp(diag.detail, LVMPS_FAULT_DETAIL_CAPACITY) == 0 &&
               out.fault_id == 0u,
               "err=%u reason=%u detail=%s", (unsigned)err, (unsigned)diag.reason,
               diag.detail ? diag.detail : "NULL");
    wp06_check(ctx, "B.ordinary.facts_audits_used", ops->count_facts(faults, &n) == LV_OK && n == 2u &&
               ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 4u,
               "facts=%u audits=%u (ordinary caps 2/4)", n, ac);
    /* ordinary append_audit cannot consume reserved audit slots either. */
    memset(&audit, 0, sizeof(audit));
    audit.struct_size = (uint32_t)sizeof(audit);
    audit.kind = (uint32_t)LV_FAULT_AUDIT_EVIDENCE_ADDED;
    audit.fault_id = first_ord_id;
    audit.action = (uint32_t)LV_FAULT_ACTION_NONE;
    err = ops->append_audit(faults, &audit, NULL, &diag);
    wp06_check(ctx, "B.ordinary.append_audit_rejected", err == LV_E_ARENA_FULL &&
               diag.reason == LV_REASON_CAPACITY &&
               diag.detail != NULL && strcmp(diag.detail, LVMPS_FAULT_DETAIL_CAPACITY) == 0,
               "err=%u reason=%u detail=%s", (unsigned)err, (unsigned)diag.reason,
               diag.detail ? diag.detail : "NULL");
    wp06_check(ctx, "B.ordinary.counts_after_append_reject", ops->count_facts(faults, &n) == LV_OK &&
               n == 2u && ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 4u,
               "facts=%u audits=%u", n, ac);

    /* real bridge injected into a real gate */
    err = p02_gate_with_bridge(&fx, &br, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "B.gate.bridge_injected", err == LV_OK, "err=%u", (unsigned)err);
    memset(&ctl, 0, sizeof(ctl));
    ctl.verdict = LV_TRI_PROBLEM;
    ctl.reason = LV_REASON_OUT_OF_SCOPE;
    ctl.ev.kind = (uint32_t)LV_EVIDENCE_POLICY;
    ctl.ev.version = 2u;
    ctl.ev.data = evbytes;
    ctl.ev.len = sizeof(evbytes);
    wp06_hook_init(&hook, (uint32_t)LV_GATE_HOOK_CHECK, (uint32_t)LV_HOOK_PATH_FAST,
                   "probe.bridge.hook", 6u, &ctl, hook_problem);
    wp06_check(ctx, "B.gate.hook_add", lvmps_gate_add_hook(gate, &hook, &diag) == LV_OK, "add");

    /* two gate rejections consume the two reserved facts / four reserved audits */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    first_gate_op = req.op;
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    wp06_check(ctx, "B.gate.reject1.full", err == LV_E_OUT_OF_SCOPE && diag.flags == 0u &&
               br.observe_calls == 1u && br.observe_failures == 0u &&
               ops->count_facts(faults, &n) == LV_OK && n == 3u &&
               ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 6u,
               "err=%u flags=0x%x bridge calls/fail=%llu/%llu facts=%u audits=%u", (unsigned)err,
               diag.flags, (unsigned long long)br.observe_calls,
               (unsigned long long)br.observe_failures, n, ac);
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    wp06_check(ctx, "B.gate.reject2.full", err == LV_E_OUT_OF_SCOPE && diag.flags == 0u &&
               br.observe_calls == 2u && br.observe_failures == 0u &&
               ops->count_facts(faults, &n) == LV_OK && n == 4u &&
               ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 8u,
               "err=%u flags=0x%x bridge calls/fail=%llu/%llu facts=%u audits=%u", (unsigned)err,
               diag.flags, (unsigned long long)br.observe_calls,
               (unsigned long long)br.observe_failures, n, ac);

    /* inspect the first gate-origin full fact persisted through the bridge */
    memset(&got, 0, sizeof(got));
    err = ops->get_fact(faults, 2u, &got, &diag);
    wp06_check(ctx, "B.stored.gate_fact.fetch", err == LV_OK && got.fault_id != 0u &&
               got.record_version == (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A,
               "err=%u fault_id=%llu", (unsigned)err, (unsigned long long)got.fault_id);
    wp06_check(ctx, "B.stored.gate_fact.fields", got.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
               got.effect_state == (uint32_t)LV_FAULT_EFFECT_NO &&
               got.reason == (uint32_t)LV_REASON_OUT_OF_SCOPE &&
               got.category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT &&
               got.mode == (uint32_t)LV_MODE_RESTRICTED &&
               got.default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               got.actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               got.fallback_used == 0u && got.boot_generation == fx.boot_gen &&
               got.occurred_at.ns > 0u && got.occurred_at.boot_generation == fx.boot_gen &&
               got.subject.generation == fx.actor.generation &&
               got.domain.generation == fx.actor.generation &&
               got.execution_generation == fx.actor.generation &&
               got.task.realm == 0u && got.commit_ref == 0u &&
               got.affected_inflight == 0u && got.affected_outbox == 0u && got.affected_pending == 0u,
               "phase=%u effect=%u reason=%u cat=0x%x mode=%u default=%u actual=%u boot=%llu occ=%llu",
               got.phase, got.effect_state, got.reason, got.category, got.mode,
               got.default_action, got.actual_action,
               (unsigned long long)got.boot_generation, (unsigned long long)got.occurred_at.ns);
    wp06_check(ctx, "B.stored.gate_fact.identity_detail",
               got.op.issuance_domain == first_gate_op.issuance_domain &&
               got.op.boot_generation == first_gate_op.boot_generation &&
               got.op.sequence == first_gate_op.sequence &&
               got.disposition_plugin_id_hash == hook.id_hash && got.disposition_plugin_version == 6u &&
               got.disposition_plugin_path == (uint32_t)LV_HOOK_PATH_FAST &&
               got.disposition_plugin_api == LVMPS_GATE_HOOK_API_VERSION &&
               got.component_id_hash == wp06_fnv(WP06_GATE_COMPONENT_ID, strlen(WP06_GATE_COMPONENT_ID)) &&
               got.component_version == 1u && got.detail != NULL &&
               strcmp(got.detail, "lvmps_gate_admit.hook_problem") == 0 &&
               got.detail_hash == wp06_fnv("lvmps_gate_admit.hook_problem", strlen("lvmps_gate_admit.hook_problem")),
               "op=%llu expected=%llu plugin=0x%llx/%u detail=%s", (unsigned long long)got.op.sequence,
               (unsigned long long)first_gate_op.sequence,
               (unsigned long long)got.disposition_plugin_id_hash, got.disposition_plugin_version,
               got.detail ? got.detail : "NULL");
    wp06_check(ctx, "B.stored.gate_fact.evidence", got.evidence.kind == (uint32_t)LV_EVIDENCE_POLICY &&
               got.evidence.version == 2u && got.evidence.len == sizeof(evbytes) &&
               got.evidence.data != NULL && got.evidence.data[0] == 0x11u &&
               got.evidence.data[3] == 0x44u && got.evidence.digest == wp06_fnv(evbytes, sizeof(evbytes)),
               "kind=%u len=%zu digest=0x%llx", got.evidence.kind, got.evidence.len,
               (unsigned long long)got.evidence.digest);
    wp06_check(ctx, "B.stored.gate_fact.flags_report", (got.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u &&
               (got.flags & (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED) != 0u &&
               got.report_required == (uint32_t)LV_AT1_ATOMIC_REPLACE &&
               got.report_state == (uint32_t)LV_FAULT_REPORT_UNRECORDED &&
               got.report_durability == 0u && got.report_op == 0u,
               "flags=0x%x report_state=%u required=%u", got.flags, got.report_state, got.report_required);
    {
        lv_fault_report_status rs;
        memset(&rs, 0, sizeof(rs));
        wp06_check(ctx, "B.stored.gate_fact.report_status", ops->report_status(faults, got.fault_id, &rs, &diag) == LV_OK &&
                   rs.state == (uint32_t)LV_FAULT_REPORT_UNRECORDED && rs.persisted == 0u &&
                   rs.required_durability == (uint32_t)LV_AT1_ATOMIC_REPLACE && rs.fault_id == got.fault_id,
                   "state=%u persisted=%u", rs.state, rs.persisted);
    }
    memset(audits, 0, sizeof(audits));
    wp06_check(ctx, "B.stored.gate_fact.audits", ops->count_audit(faults, got.fault_id, &ac) == LV_OK && ac == 2u &&
               ops->list_audit(faults, got.fault_id, audits, 4u, &ac, &diag) == LV_OK && ac == 2u &&
               audits[0].kind == (uint32_t)LV_FAULT_AUDIT_DETECTED && audits[0].sequence == 1u &&
               audits[0].fault_id == got.fault_id &&
               audits[1].kind == (uint32_t)LV_FAULT_AUDIT_REPORT_UNRECORDED &&
               audits[1].sequence == 2u && audits[1].fault_id == got.fault_id,
               "audits=%u kinds=%u,%u seq=%llu,%llu", ac, audits[0].kind, audits[1].kind,
               (unsigned long long)audits[0].sequence, (unsigned long long)audits[1].sequence);
    wp06_check(ctx, "B.minimal.not_written_on_full", minimal_count(&fx) == 0u, "minimal=%u", minimal_count(&fx));
    err = ops->ingest_minimal(faults, fx.minimal, &ingested, &diag);
    wp06_check(ctx, "B.ingest.empty_minimal_noop", err == LV_OK && ingested == 0u &&
               ops->count_facts(faults, &n) == LV_OK && n == 4u,
               "err=%u ingested=%u facts=%u", (unsigned)err, ingested, n);

    /* third gate rejection: full service is full -> bridge emit fails ->
     * explicit minimal fallback, no silent downgrade. */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "B.gate.reject3.emit_full_fallback", err == LV_E_OUT_OF_SCOPE &&
               diag.status == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
               (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
               (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u &&
               br.observe_calls == 3u && br.observe_failures == 1u &&
               1 && st.rejected == 3u &&
               st.fault_full_emits == 2u && st.fault_minimal_fallbacks == 1u &&
               st.fault_observer_failures == 1u && st.fault_minimal_emit_failures == 0u &&
               st.fault_emit_failures == 0u && minimal_count(&fx) == 1u,
               "err=%u flags=0x%x bridge calls/fail=%llu/%llu gate full/minfb/obsfail=%llu/%llu/%llu minimal=%u",
               (unsigned)err, diag.flags, (unsigned long long)br.observe_calls,
               (unsigned long long)br.observe_failures,
               (unsigned long long)st.fault_full_emits,
               (unsigned long long)st.fault_minimal_fallbacks,
               (unsigned long long)st.fault_observer_failures, minimal_count(&fx));
    wp06_check(ctx, "B.gate.reject3.no_service_append", ops->count_facts(faults, &n) == LV_OK &&
               n == 4u && ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 8u,
               "facts=%u audits=%u unchanged", n, ac);
    {
        lv_fault_record mr;
        memset(&mr, 0, sizeof(mr));
        wp06_check(ctx, "B.gate.reject3.minimal_bit3", lvmps_fault_get(fx.minimal, 0u, &mr) == LV_OK &&
                   (mr.flags & (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION) != 0u &&
                   mr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                   mr.reason == (uint32_t)LV_REASON_OUT_OF_SCOPE,
                   "flags=0x%x phase=%u reason=%u", mr.flags, mr.phase, mr.reason);
    }
    /* ingest_minimal after fallback must never overwrite an existing full fact;
     * because M0 ids are independent of service ids this may skip by id. */
    {
        lv_fault_fact before_first;
        memset(&before_first, 0, sizeof(before_first));
        err = ops->get_fact(faults, 0u, &before_first, &diag);
        ingested = 999u;
        {
            lv_err ierr = ops->ingest_minimal(faults, fx.minimal, &ingested, &diag);
            memset(&got, 0, sizeof(got));
            wp06_check(ctx, "B.ingest.never_overwrites_full", ierr == LV_OK &&
                       ops->count_facts(faults, &n) == LV_OK && n == 4u &&
                       ops->get_fact(faults, 0u, &got, &diag) == LV_OK &&
                       got.fault_id == before_first.fault_id &&
                       (got.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u,
                       "ingested=%u facts=%u first_id=%llu flags=0x%x", ingested, n,
                       (unsigned long long)got.fault_id, got.flags);
        }
    }
    wp06_check(ctx, "B.service.stats", ops->stats(faults, &fst, &diag) == LV_OK &&
               fst.emitted == 4u && fst.audits == 8u && fst.by_phase[LV_FAULT_PHASE_BLOCKED] == 4u,
               "emitted=%llu audits=%llu blocked=%llu", (unsigned long long)fst.emitted,
               (unsigned long long)fst.audits, (unsigned long long)fst.by_phase[LV_FAULT_PHASE_BLOCKED]);

    /* silence unused warning in this TU for gate_st on some compilers */
    memset(&gate_st, 0, sizeof(gate_st));
    (void)gate_st;
}

static void test_bridge_narrow_budgets(wp06_ctx *ctx) {
    wp06_fx fx;
    lvmps_gate_fault_bridge br;
    const lv_faults_ops *ops = wp06_builtin_faults_ops();
    lv_faults_config fcfg;
    lv_faults *faults = NULL;
    lv_diag diag;
    lv_gate *gate = NULL;
    lv_gate_request req;
    lv_ticket ticket;
    lv_gate_stats st;
    lv_fault_fact ord, got;
    uint32_t n = 0u, ac = 0u;
    lv_err err;

    /* B2: max_facts=1, max_audits=2, reserved_facts=1 -> ordinary emit
     * immediately fails (ordinary fact limit 0), while one gate-origin full
     * fact reserves 1 fact + 2 audits. */
    wp06_check(ctx, "N1.fx.init", wp06_fx_init(&fx, 16u, 0u) == LV_OK, "fixture");
    wp06_faults_cfg(&fx, 1u, 2u, &fcfg);
    memset(&br, 0, sizeof(br));
    set_diag_ok(&diag);
    err = lvmps_gate_fault_bridge_open(&br, ops, &fcfg, 1u, &faults, &diag);
    wp06_check(ctx, "N1.bridge.open", err == LV_OK && faults != NULL &&
               br.reserved_facts == 1u && br.reserved_audits == 2u, "err=%u", (unsigned)err);
    make_ordinary_fact(&fx, &ord);
    err = ops->emit(faults, &ord, NULL, &diag);
    wp06_check(ctx, "N1.ordinary.blocked_by_reserved_fact", err == LV_E_ARENA_FULL &&
               diag.reason == LV_REASON_FAULT_LOG_FULL &&
               ops->count_facts(faults, &n) == LV_OK && n == 0u,
               "err=%u reason=%u facts=%u", (unsigned)err, (unsigned)diag.reason, n);
    err = p02_gate_with_bridge(&fx, &br, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "N1.gate.with_bridge", err == LV_OK, "err=%u", (unsigned)err);
    wp06_request(&fx, gate, fx.actor, fx.target_unrestricted, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_UNRESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    memset(&got, 0, sizeof(got));
    wp06_check(ctx, "N1.gate.first_full_in_reserve", err == LV_E_OUT_OF_SCOPE && diag.flags == 0u &&
               ops->count_facts(faults, &n) == LV_OK && n == 1u &&
               ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 2u &&
               ops->get_fact(faults, 0u, &got, &diag) == LV_OK &&
               (got.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u &&
               got.category == (uint32_t)LV_FAULT_CAT_MODE_VIOLATION,
               "err=%u flags=0x%x facts=%u audits=%u stored.flags=0x%x", (unsigned)err,
               diag.flags, n, ac, got.flags);
    wp06_request(&fx, gate, fx.actor, fx.target_unrestricted, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_UNRESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "N1.gate.second_fallback", err == LV_E_OUT_OF_SCOPE &&
               (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
               (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u &&
               br.observe_calls == 2u && br.observe_failures == 1u &&
               minimal_count(&fx) == 1u &&
               1 && st.fault_full_emits == 1u &&
               st.fault_minimal_fallbacks == 1u && st.fault_observer_failures == 1u &&
               ops->count_facts(faults, &n) == LV_OK && n == 1u,
               "err=%u flags=0x%x bridge calls/fail=%llu/%llu facts=%u minimal=%u", (unsigned)err,
               diag.flags, (unsigned long long)br.observe_calls,
               (unsigned long long)br.observe_failures, n, minimal_count(&fx));
    wp06_fx_destroy(&fx);

    /* N2: max_facts=4, max_audits=2, reserved_facts=1 -> 2 reserved audits.
     * Ordinary emit cannot write even one DETECTED audit (ordinary audit cap 0)
     * so it fails CAPACITY. One gate fact still fits (1 fact + 2 audits); the
     * next gate fact fails on audit capacity and falls back. */
    wp06_check(ctx, "N2.fx.init", wp06_fx_init(&fx, 16u, 0u) == LV_OK, "fixture");
    wp06_faults_cfg(&fx, 4u, 2u, &fcfg);
    memset(&br, 0, sizeof(br));
    err = lvmps_gate_fault_bridge_open(&br, ops, &fcfg, 1u, &faults, &diag);
    wp06_check(ctx, "N2.bridge.open", err == LV_OK && faults != NULL &&
               br.reserved_facts == 1u && br.reserved_audits == 2u, "err=%u", (unsigned)err);
    err = ops->emit(faults, &ord, NULL, &diag);
    wp06_check(ctx, "N2.ordinary.blocked_by_reserved_audits", err == LV_E_ARENA_FULL &&
               diag.reason == LV_REASON_CAPACITY &&
               diag.detail != NULL && strcmp(diag.detail, LVMPS_FAULT_DETAIL_CAPACITY) == 0 &&
               ops->count_facts(faults, &n) == LV_OK && n == 0u &&
               ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 0u,
               "err=%u reason=%u detail=%s facts=%u audits=%u", (unsigned)err,
               (unsigned)diag.reason, diag.detail ? diag.detail : "NULL", n, ac);
    err = p02_gate_with_bridge(&fx, &br, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "N2.gate.with_bridge", err == LV_OK, "err=%u", (unsigned)err);
    wp06_request(&fx, gate, fx.actor, fx.target_unrestricted, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_UNRESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    wp06_check(ctx, "N2.gate.first_full_in_reserve", err == LV_E_OUT_OF_SCOPE && diag.flags == 0u &&
               ops->count_facts(faults, &n) == LV_OK && n == 1u &&
               ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 2u,
               "err=%u flags=0x%x facts=%u audits=%u", (unsigned)err, diag.flags, n, ac);
    wp06_request(&fx, gate, fx.actor, fx.target_unrestricted, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_UNRESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &ticket, &diag);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "N2.gate.second_fails_audit_capacity_fallback", err == LV_E_OUT_OF_SCOPE &&
               (diag.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
               (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u &&
               br.observe_calls == 2u && br.observe_failures == 1u &&
               minimal_count(&fx) == 1u &&
               1 && st.fault_full_emits == 1u &&
               st.fault_minimal_fallbacks == 1u && st.fault_observer_failures == 1u &&
               ops->count_facts(faults, &n) == LV_OK && n == 1u &&
               ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 2u,
               "err=%u flags=0x%x bridge calls/fail=%llu/%llu facts=%u audits=%u minimal=%u",
               (unsigned)err, diag.flags, (unsigned long long)br.observe_calls,
               (unsigned long long)br.observe_failures, n, ac, minimal_count(&fx));
    wp06_fx_destroy(&fx);
}

static void test_bridge_config_fail_closed(wp06_ctx *ctx) {
    wp06_fx fx;
    const lv_faults_ops *ops = wp06_builtin_faults_ops();
    lv_faults_config fcfg;
    lv_faults *faults = NULL;
    lvmps_gate_fault_bridge br;
    lv_diag diag;
    lv_err err;
    lv_fault_fact ord, out;
    uint32_t n = 0u, ac = 0u;

    wp06_check(ctx, "K.fx.init", wp06_fx_init(&fx, 16u, 0u) == LV_OK, "fixture");

    /* over-reservation of facts: reserved_facts=3 > max_facts=2 */
    wp06_faults_cfg(&fx, 2u, 4u, &fcfg);
    memset(&br, 0, sizeof(br));
    faults = (lv_faults *)(uintptr_t)0x1;
    err = lvmps_gate_fault_bridge_open(&br, ops, &fcfg, 3u, &faults, &diag);
    wp06_check(ctx, "K.open.over_facts", err == LV_E_ARENA_FULL && faults == NULL &&
               diag.reason == LV_REASON_CAPACITY && diag.detail != NULL &&
               strcmp(diag.detail, LVMPS_FAULT_DETAIL_CAPACITY) == 0 &&
               br.observer.observe == NULL && br.ops == NULL && br.faults == NULL,
               "err=%u reason=%u detail=%s out=%p", (unsigned)err, (unsigned)diag.reason,
               diag.detail ? diag.detail : "NULL", (void *)faults);

    /* over-reservation of audits: reserved_facts=2 needs 4 audits > max_audits=2 */
    wp06_faults_cfg(&fx, 4u, 2u, &fcfg);
    memset(&br, 0, sizeof(br));
    faults = (lv_faults *)(uintptr_t)0x1;
    err = lvmps_gate_fault_bridge_open(&br, ops, &fcfg, 2u, &faults, &diag);
    wp06_check(ctx, "K.open.over_audits", err == LV_E_ARENA_FULL && faults == NULL &&
               diag.reason == LV_REASON_CAPACITY && diag.detail != NULL &&
               strcmp(diag.detail, LVMPS_FAULT_DETAIL_CAPACITY) == 0 &&
               br.observer.observe == NULL,
               "err=%u reason=%u detail=%s out=%p", (unsigned)err, (unsigned)diag.reason,
               diag.detail ? diag.detail : "NULL", (void *)faults);

    /* invalid counts on the internal reserve entry (input validation) */
    err = wp06_faults_open(&fx, 4u, 4u, &faults);
    wp06_check(ctx, "K.service.open", err == LV_OK && faults != NULL, "err=%u", (unsigned)err);
    err = lvmps_faults_internal_reserve_gate(faults, 2u, 1u, &diag);
    wp06_check(ctx, "K.reserve.audits_lt_facts", err == LV_E_INTERNAL &&
               diag.reason == LV_REASON_INTERNAL && diag.detail != NULL &&
               strcmp(diag.detail, LVMPS_FAULT_DETAIL_ARGS) == 0,
               "err=%u reason=%u detail=%s", (unsigned)err, (unsigned)diag.reason,
               diag.detail ? diag.detail : "NULL");
    err = lvmps_faults_internal_reserve_gate(faults, 0u, 5u, &diag);
    wp06_check(ctx, "K.reserve.audits_over_max", err == LV_E_ARENA_FULL &&
               diag.reason == LV_REASON_CAPACITY && diag.detail != NULL &&
               strcmp(diag.detail, LVMPS_FAULT_DETAIL_CAPACITY) == 0,
               "err=%u reason=%u detail=%s", (unsigned)err, (unsigned)diag.reason,
               diag.detail ? diag.detail : "NULL");
    err = lvmps_faults_internal_reserve_gate(faults, 5u, 5u, &diag);
    wp06_check(ctx, "K.reserve.facts_over_max", err == LV_E_ARENA_FULL &&
               diag.reason == LV_REASON_CAPACITY, "err=%u reason=%u", (unsigned)err,
               (unsigned)diag.reason);
    wp06_check(ctx, "K.reserve.failed_calls_no_state", ops->count_facts(faults, &n) == LV_OK && n == 0u &&
               ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 0u,
               "facts=%u audits=%u", n, ac);
    /* zero/zero reserve is a no-op; ordinary emit works afterwards. */
    err = lvmps_faults_internal_reserve_gate(faults, 0u, 0u, &diag);
    make_ordinary_fact(&fx, &ord);
    wp06_check(ctx, "K.reserve.zero_noop", err == LV_OK, "err=%u", (unsigned)err);
    err = ops->emit(faults, &ord, &out, &diag);
    wp06_check(ctx, "K.ordinary_after_zero_reserve", err == LV_OK && out.fault_id != 0u,
               "err=%u fault_id=%llu", (unsigned)err, (unsigned long long)out.fault_id);

    /* late reservation after any fact/audit: E_NOT_READY/fault.not_ready; no
     * counts change. Both direct reserve and bridge_init fail closed. */
    n = 0u;
    (void)ops->count_facts(faults, &n);
    (void)ops->count_audit(faults, 0u, &ac);
    err = lvmps_faults_internal_reserve_gate(faults, 1u, 2u, &diag);
    wp06_check(ctx, "K.reserve.late_not_ready", err == LV_E_NOT_READY &&
               diag.reason == LV_REASON_NOT_READY && diag.detail != NULL &&
               strcmp(diag.detail, LVMPS_FAULT_DETAIL_NOT_READY) == 0 &&
               ops->count_facts(faults, &n) == LV_OK && n == 1u &&
               ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 2u,
               "err=%u reason=%u detail=%s facts=%u audits=%u", (unsigned)err,
               (unsigned)diag.reason, diag.detail ? diag.detail : "NULL", n, ac);
    memset(&br, 0, sizeof(br));
    err = lvmps_gate_fault_bridge_init(&br, ops, faults, 1u, &diag);
    wp06_check(ctx, "K.bridge_init.late_not_ready", err == LV_E_NOT_READY &&
               diag.reason == LV_REASON_NOT_READY && diag.detail != NULL &&
               strcmp(diag.detail, LVMPS_FAULT_DETAIL_NOT_READY) == 0 &&
               br.observer.observe == NULL && br.ops == NULL && br.faults == NULL &&
               ops->count_facts(faults, &n) == LV_OK && n == 1u &&
               ops->count_audit(faults, 0u, &ac) == LV_OK && ac == 2u,
               "err=%u reason=%u detail=%s facts=%u audits=%u", (unsigned)err,
               (unsigned)diag.reason, diag.detail ? diag.detail : "NULL", n, ac);
    ops->close(faults, &diag);
    faults = NULL;

    /* foreign ops table: reserved_facts>0 rejected E_INTERNAL/fault.args;
     * reserved 0 accepted and forwards observer to fake emit. */
    {
        lv_faults_ops fake;
        lv_fault_fact fact, out_fact;
        memset(&fake, 0, sizeof(fake));
        fake.api_version = LVMPS_FAULTS_API_VERSION;
        fake.struct_size = (uint32_t)sizeof(fake);
        fake.emit = fake_emit;
        memset(&br, 0, sizeof(br));
        err = lvmps_gate_fault_bridge_init(&br, &fake, (lv_faults *)(uintptr_t)0x2, 1u, &diag);
        wp06_check(ctx, "K.foreign_ops.reserved_rejected", err == LV_E_INTERNAL &&
                   diag.reason == LV_REASON_INTERNAL && diag.detail != NULL &&
                   strcmp(diag.detail, LVMPS_FAULT_DETAIL_ARGS) == 0 &&
                   br.observer.observe == NULL, "err=%u reason=%u detail=%s", (unsigned)err,
                   (unsigned)diag.reason, diag.detail ? diag.detail : "NULL");
        g_fake_calls = 0u;
        g_fake_rc = LV_OK;
        err = lvmps_gate_fault_bridge_init(&br, &fake, (lv_faults *)(uintptr_t)0x2, 0u, &diag);
        wp06_check(ctx, "K.foreign_ops.zero_reserved_ok", err == LV_OK &&
                   br.observer.observe != NULL && br.ops == &fake &&
                   br.reserved_facts == 0u && br.reserved_audits == 0u,
                   "err=%u", (unsigned)err);
        make_ordinary_fact(&fx, &fact);
        memset(&out_fact, 0, sizeof(out_fact));
        memset(&diag, 0, sizeof(diag));
        err = br.observer.observe(br.observer.ctx, &fact, &diag);
        wp06_check(ctx, "K.foreign_ops.forward_ok", err == LV_OK && g_fake_calls == 1u &&
                   g_fake_last.phase == fact.phase && g_fake_last.category == fact.category &&
                   g_fake_last.subject.generation == fact.subject.generation &&
                   g_fake_last.detail != NULL && strcmp(g_fake_last.detail, "probe.ordinary.fact") == 0 &&
                   br.observe_calls == 1u && br.observe_failures == 0u,
                   "err=%u fake_calls=%u bridge calls/fail=%llu/%llu", (unsigned)err, g_fake_calls,
                   (unsigned long long)br.observe_calls, (unsigned long long)br.observe_failures);
        g_fake_rc = LV_E_NOT_READY;
        err = br.observer.observe(br.observer.ctx, &fact, &diag);
        wp06_check(ctx, "K.foreign_ops.forward_failure_counted", err == LV_E_NOT_READY &&
                   g_fake_calls == 2u && br.observe_calls == 2u && br.observe_failures == 1u,
                   "err=%u fake_calls=%u bridge calls/fail=%llu/%llu", (unsigned)err, g_fake_calls,
                   (unsigned long long)br.observe_calls, (unsigned long long)br.observe_failures);
        /* NULL fact is rejected before touching ops. */
        err = br.observer.observe(br.observer.ctx, NULL, &diag);
        wp06_check(ctx, "K.bridge.null_fact_rejected", err == LV_E_INTERNAL &&
                   diag.reason == LV_REASON_INTERNAL && g_fake_calls == 2u,
                   "err=%u fake_calls=%u", (unsigned)err, g_fake_calls);
        /* NULL observer ctx plus invalid arguments fail closed. */
        err = lvmps_gate_fault_bridge_init(NULL, &fake, (lv_faults *)(uintptr_t)0x2, 0u, &diag);
        wp06_check(ctx, "K.bridge.null_bridge_rejected", err == LV_E_INTERNAL &&
                   diag.reason == LV_REASON_INTERNAL, "err=%u", (unsigned)err);
        memset(&br, 0, sizeof(br));
        err = lvmps_gate_fault_bridge_init(&br, NULL, (lv_faults *)(uintptr_t)0x2, 0u, &diag);
        wp06_check(ctx, "K.bridge.null_ops_rejected", err == LV_E_INTERNAL &&
                   diag.reason == LV_REASON_INTERNAL, "err=%u", (unsigned)err);
    }
    wp06_fx_destroy(&fx);
}

static void test_bridge_unknown_and_success_path(wp06_ctx *ctx) {
    wp06_fx fx;
    const lv_faults_ops *ops = wp06_builtin_faults_ops();
    lv_faults_config fcfg;
    lv_faults *faults = NULL;
    lvmps_gate_fault_bridge br;
    lv_gate *gate = NULL;
    lv_gate_request req;
    lv_ticket t;
    lv_finish_report rep;
    lv_diag diag;
    lv_gate_stats st;
    lv_fault_fact got;
    lv_fault_audit_record audits[4];
    lv_fault_report_status rs;
    uint32_t n = 0u, ac = 0u, ingested = 77u;
    lv_err err;
    static const uint8_t evbytes[7] = {7u, 6u, 5u, 4u, 3u, 2u, 1u};

    wp06_check(ctx, "U.fx.init", wp06_fx_init(&fx, 16u, 0u) == LV_OK, "fixture");
    wp06_faults_cfg(&fx, 4u, 8u, &fcfg);
    memset(&br, 0, sizeof(br));
    err = lvmps_gate_fault_bridge_open(&br, ops, &fcfg, 2u, &faults, &diag);
    wp06_check(ctx, "U.bridge.open", err == LV_OK && faults != NULL, "err=%u", (unsigned)err);
    err = p02_gate_with_bridge(&fx, &br, 0u, 4u, 16u, &gate);
    wp06_check(ctx, "U.gate.bridge", err == LV_OK, "err=%u", (unsigned)err);

    /* success admit+finish does not call the bridge observer or write facts. */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 2u, &req);
    err = lvmps_gate_admit(gate, &req, &t, &diag);
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    if (err == LV_OK) {
        err = lvmps_gate_finish(gate, &t, &rep, &diag);
    }
    wp06_check(ctx, "U.success.no_observer_no_fact", err == LV_OK && diag.flags == 0u &&
               br.observe_calls == 0u && ops->count_facts(faults, &n) == LV_OK && n == 0u &&
               minimal_count(&fx) == 0u,
               "err=%u calls=%llu facts=%u", (unsigned)err,
               (unsigned long long)br.observe_calls, n);

    /* UNKNOWN settlement -> full fact through real bridge */
    wp06_request(&fx, gate, fx.actor, fx.target, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_EFFECT_NONE, 3u, &req);
    err = lvmps_gate_admit(gate, &req, &t, &diag);
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
    rep.target_status = LV_E_NOT_READY;
    rep.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    rep.evidence.version = 5u;
    rep.evidence.data = evbytes;
    rep.evidence.len = sizeof(evbytes);
    if (err == LV_OK) {
        err = lvmps_gate_finish(gate, &t, &rep, &diag);
    }
    memset(&got, 0, sizeof(got));
    wp06_check(ctx, "U.unknown.bridge_emit", err == LV_OK && diag.flags == 0u &&
               br.observe_calls == 1u && br.observe_failures == 0u &&
               ops->count_facts(faults, &n) == LV_OK && n == 1u &&
               ops->get_fact(faults, 0u, &got, &diag) == LV_OK,
               "err=%u flags=0x%x calls/fail=%llu/%llu facts=%u", (unsigned)err, diag.flags,
               (unsigned long long)br.observe_calls, (unsigned long long)br.observe_failures, n);
    wp06_check(ctx, "U.unknown.stored_fields", got.fault_id != 0u &&
               got.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN &&
               got.reason == (uint32_t)LV_REASON_UNKNOWN_OUTCOME &&
               got.category == (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN &&
               got.effect_state == (uint32_t)LV_FAULT_EFFECT_UNKNOWN &&
               got.default_action == (uint32_t)LV_FAULT_ACTION_PENDING &&
               got.actual_action == (uint32_t)LV_FAULT_ACTION_PENDING &&
               got.fallback_used == 0u && got.mode == (uint32_t)LV_MODE_RESTRICTED &&
               got.boot_generation == fx.boot_gen && got.occurred_at.boot_generation == fx.boot_gen &&
               got.occurred_at.ns > 0u && got.subject.generation == fx.actor.generation &&
               got.domain.generation == fx.actor.generation && got.execution_generation == fx.actor.generation &&
               got.task.realm == 0u && got.op.sequence == t.op.sequence &&
               got.commit_ref == t.ticket_id && got.affected_inflight == 0u &&
               got.affected_outbox == 0u && got.affected_pending == 0u &&
               got.disposition_plugin_id_hash == 0u &&
               got.component_id_hash == wp06_fnv(WP06_GATE_COMPONENT_ID, strlen(WP06_GATE_COMPONENT_ID)) &&
               got.component_version == 1u && got.detail != NULL &&
               strcmp(got.detail, "lvmps_gate_finish") == 0,
               "phase=%u cat=0x%x effect=%u default=%u actual=%u commit_ref=%llu op=%llu detail=%s",
               got.phase, got.category, got.effect_state, got.default_action, got.actual_action,
               (unsigned long long)got.commit_ref, (unsigned long long)got.op.sequence,
               got.detail ? got.detail : "NULL");
    wp06_check(ctx, "U.unknown.evidence_flags", got.evidence.kind == (uint32_t)LV_EVIDENCE_DISPOSAL &&
               got.evidence.version == 5u && got.evidence.len == sizeof(evbytes) &&
               got.evidence.data != NULL && got.evidence.data[0] == 7u && got.evidence.data[6] == 1u &&
               got.evidence.digest == wp06_fnv(evbytes, sizeof(evbytes)) &&
               (got.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u &&
               (got.flags & (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED) != 0u &&
               got.report_state == (uint32_t)LV_FAULT_REPORT_UNRECORDED &&
               got.report_required == (uint32_t)LV_AT1_ATOMIC_REPLACE,
               "kind=%u len=%zu digest=0x%llx flags=0x%x report_state=%u", got.evidence.kind,
               got.evidence.len, (unsigned long long)got.evidence.digest, got.flags, got.report_state);
    memset(&rs, 0, sizeof(rs));
    memset(audits, 0, sizeof(audits));
    wp06_check(ctx, "U.unknown.audit_report_status", ops->count_audit(faults, got.fault_id, &ac) == LV_OK &&
               ac == 2u && ops->list_audit(faults, got.fault_id, audits, 4u, &ac, &diag) == LV_OK &&
               audits[0].kind == (uint32_t)LV_FAULT_AUDIT_DETECTED &&
               audits[1].kind == (uint32_t)LV_FAULT_AUDIT_REPORT_UNRECORDED &&
               ops->report_status(faults, got.fault_id, &rs, &diag) == LV_OK &&
               rs.state == (uint32_t)LV_FAULT_REPORT_UNRECORDED && rs.persisted == 0u &&
               rs.fault_id == got.fault_id,
               "audits=%u kinds=%u,%u report_state=%u persisted=%u", ac, audits[0].kind,
               audits[1].kind, rs.state, rs.persisted);
    wp06_check(ctx, "U.unknown.no_minimal_log", minimal_count(&fx) == 0u, "minimal=%u", minimal_count(&fx));
    err = ops->ingest_minimal(faults, fx.minimal, &ingested, &diag);
    wp06_check(ctx, "U.unknown.ingest_empty_noop", err == LV_OK && ingested == 0u &&
               ops->count_facts(faults, &n) == LV_OK && n == 1u,
               "err=%u ingested=%u facts=%u", (unsigned)err, ingested, n);
    lvmps_gate_stats(gate, &st);
    wp06_check(ctx, "U.gate.stats", 1 && st.admitted == 2u &&
               st.finished == 2u && st.rejected == 0u && st.in_flight == 0u &&
               st.fault_full_emits == 1u && st.fault_minimal_fallbacks == 0u &&
               st.fault_observer_failures == 0u,
               "admitted=%llu finished=%llu full=%llu minfb=%llu", (unsigned long long)st.admitted,
               (unsigned long long)st.finished, (unsigned long long)st.fault_full_emits,
               (unsigned long long)st.fault_minimal_fallbacks);

    /* mode-violation rejection on the same bridge/gate -> full BLOCKED fact */
    wp06_request(&fx, gate, fx.actor, fx.target_unrestricted, WP06_TARGET_TYPE,
                 (uint32_t)LV_MODE_UNRESTRICTED, (uint32_t)LV_EFFECT_NONE, 0u, &req);
    err = lvmps_gate_admit(gate, &req, &t, &diag);
    memset(&got, 0, sizeof(got));
    wp06_check(ctx, "U.reject.stored_blocked", err == LV_E_OUT_OF_SCOPE && diag.flags == 0u &&
               br.observe_calls == 2u && br.observe_failures == 0u &&
               ops->count_facts(faults, &n) == LV_OK && n == 2u &&
               ops->get_fact(faults, 1u, &got, &diag) == LV_OK &&
               got.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
               got.reason == (uint32_t)LV_REASON_MODE_VIOLATION &&
               got.category == (uint32_t)LV_FAULT_CAT_MODE_VIOLATION &&
               got.effect_state == (uint32_t)LV_FAULT_EFFECT_NO &&
               got.default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               got.actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
               got.commit_ref == 0u &&
               got.detail != NULL && strcmp(got.detail, "lvmps_gate_admit.target") == 0,
               "err=%u flags=0x%x facts=%u phase=%u cat=0x%x detail=%s", (unsigned)err,
               diag.flags, n, got.phase, got.category, got.detail ? got.detail : "NULL");
    wp06_fx_destroy(&fx);
}

int main(void) {
    wp06_ctx ctx;
    wp06_init(&ctx, "M10-WP06-P02", "real-abi");
    test_public_ops_injection(&ctx);
    test_bridge_main_capacity(&ctx);
    test_bridge_narrow_budgets(&ctx);
    test_bridge_config_fail_closed(&ctx);
    test_bridge_unknown_and_success_path(&ctx);
    return wp06_finish(&ctx);
}

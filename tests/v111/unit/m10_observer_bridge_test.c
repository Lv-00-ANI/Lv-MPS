/* M10 WP-06 unit test: M6a full-field faults adapter for gate-origin facts.
 *
 * Exercises the real lvmps_faults_ops_v1 service through the host bridge:
 * observer.observe -> ops.emit, complete field persistence in the v2 fact,
 * gate-origin capacity reservation (ordinary emitters cannot consume it),
 * emit-failure -> explicit MINIMAL_PROJECTION fallback, ingest_minimal never
 * overwrites a full-field fact, and bridge startup/validation errors. */
#define _POSIX_C_SOURCE 200809L
#include "unit/m10_gate_fault_test_util.h"

#include "internal/fault/fault_internal.h"
#include "internal/fault/gate_fault_bridge.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_err m10_clock(void *ctx, lv_mono_time *out) {
    (void)ctx;
    return lvmps_clock_mono(out);
}

static lv_faults_config mk_faults_cfg(lv_arena *arena, uint32_t max_facts,
                                      uint32_t max_audits) {
    lv_faults_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = arena;
    cfg.writer_id = 77u;
    cfg.max_facts = max_facts;
    cfg.max_audits = max_audits;
    cfg.max_pending_reports = 8u;
    cfg.report_policy.struct_size = (uint32_t)sizeof(cfg.report_policy);
    cfg.report_policy.required_durability = 0u;
    cfg.report_policy.batch_limit = 8u;
    cfg.report_policy.max_pending = 8u;
    cfg.report_policy.max_retries = 0u;
    cfg.clock = m10_clock;
    cfg.clock_ctx = NULL;
    return cfg;
}

static lv_err mk_bridge_gate(test_env *e, lvmps_gate_fault_bridge *bridge,
                             uint32_t required_kinds, lv_gate **out) {
    lv_gate_config cfg;
    lv_err err;
    *out = NULL;
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = e->arena;
    cfg.handles = e->handles;
    cfg.cells = e->cells;
    cfg.faults = e->faults;
    cfg.issuance_domain = 11u;
    cfg.max_hooks = 8u;
    cfg.max_tickets = 16u;
    cfg.required_hook_kinds = required_kinds;
    cfg.flags = 0u;
    lvmps_gate_fault_bridge_inject(&cfg, bridge);
    err = lvmps_gate_create(&cfg, out);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_gate_set_versions(*out, &e->root, &e->versions, NULL);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_gate_set_versions(*out, &e->child, &e->versions, NULL);
}

static void test_bridge_reject_full_fields(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lvmps_gate_fault_bridge bridge;
    const lv_faults_ops *ops = lvmps_faults_ops_v1();
    lv_faults_config fcfg;
    lv_faults *fs = NULL;
    lv_diag d;
    lv_gate *g = NULL;
    gf_hook h;
    lv_gate_hook hook;
    lv_gate_request req;
    lv_ticket t;
    lv_gate_stats gs;
    lv_fault_fact f;
    lv_fault_fact f2;
    lv_fault_fact_stats fsst;
    lv_fault_audit_record audits[8];
    uint32_t n = 0u;
    uint32_t na = 0u;
    uint32_t ingested = 99u;
    static const uint8_t ev[] = {'b', 'r', 'i', 'd', 'g', 'e', '-', 'e', 'v'};
    lv_err err;

    o.max_tickets = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    T_CHECK(ops != NULL && ops->api_version == LVMPS_FAULTS_API_VERSION,
            "built-in faults ops available");
    fcfg = mk_faults_cfg(e.arena, 8u, 32u);
    memset(&d, 0, sizeof(d));
    err = lvmps_gate_fault_bridge_open(&bridge, ops, &fcfg, 2u, &fs, &d);
    T_ERR(err, LV_OK, "bridge open");
    T_CHECK(fs != NULL && bridge.observer.api_version ==
                                       LVMPS_FAULT_OBSERVER_API_VERSION &&
                bridge.observer.struct_size == sizeof(lv_fault_observer) &&
                bridge.observer.observe != NULL &&
                bridge.observer.ctx == &bridge &&
                bridge.reserved_facts == 2u && bridge.reserved_audits == 4u,
            "bridge observer initialized, capacity reserved");
    T_ERR(mk_bridge_gate(&e, &bridge, 0u, &g), LV_OK, "gate created");
    gf_hook_init(&h);
    h.verdict = LV_TRI_PROBLEM;
    h.reason = LV_REASON_CHECKER_FAILED;
    gf_hook_set_evidence(&h, LV_EVIDENCE_VERDICT, 5u, 0x1u, ev, sizeof(ev));
    hook = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                        "m10.bridge.check", 5u, &h);
    T_ERR(lvmps_gate_add_hook(g, &hook, NULL), LV_OK, "add hook");
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "reject via hook");
    T_CHECK(d.reason == LV_REASON_CHECKER_FAILED && d.flags == 0u,
            "diag reason/flags after full delivery");
    T_CHECK(gf_fault_count(e.faults) == 0u,
            "full-field success does not write the minimal log");
    T_ERR(ops->count_facts(fs, &n), LV_OK, "count facts");
    T_CHECK(n == 1u, "one full fact in kplug.faults (%u)", n);
    memset(&f, 0, sizeof(f));
    T_ERR(ops->get_fact(fs, 0u, &f, &d), LV_OK, "get fact");
    T_CHECK(f.struct_size == (uint32_t)sizeof(f) &&
                f.record_version == LVMPS_FAULT_RECORD_VERSION_M6A,
            "fact v2 ABI");
    T_CHECK((f.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u,
            "gate-origin fact is not MINIMAL_PROJECTION (flags=0x%x)",
            (unsigned)f.flags);
    T_CHECK(f.mode == (uint32_t)LV_MODE_RESTRICTED &&
                f.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                f.reason == (uint32_t)LV_REASON_CHECKER_FAILED &&
                f.category == (uint32_t)LV_FAULT_CAT_CHECK_REJECT &&
                f.effect_state == (uint32_t)LV_FAULT_EFFECT_NO &&
                f.default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                f.actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                f.fallback_used == 0u,
            "fact phase/reason/category/actions");
    T_CHECK(f.fault_id != 0u && f.related_fault_id == 0u,
            "service assigned fault id (%llu)",
            (unsigned long long)f.fault_id);
    T_CHECK(f.boot_generation == lvmps_boot_generation() &&
                f.occurred_at.boot_generation != 0u && f.occurred_at.ns != 0u,
            "service assigned boot/time");
    T_CHECK(f.subject.instance == e.child.instance &&
                f.domain.instance == e.child.instance && gf_cell_zero(&f.task) &&
                f.execution_generation == e.child.generation,
            "subject/domain/task/exec generation persisted");
    T_CHECK(f.op.sequence == req.op.sequence &&
                f.op.issuance_domain == req.op.issuance_domain &&
                f.op.boot_generation == req.op.boot_generation &&
                f.commit_ref == 0u,
            "op persisted, rejection commit_ref 0");
    T_CHECK(f.boundary_ref == 0u && f.rule_ref == 0u && f.type_id == 0u &&
                f.type_version == 0u && f.type_content_hash == 0u &&
                f.checker_id_hash == 0u && f.checker_version == 0u &&
                f.checker_flags == 0u && f.constraint_view_id == 0u &&
                f.constraint_version == 0u && f.auth_ref == 0u &&
                f.effect_ref == 0u && f.disposal_ref == 0u &&
                f.outbox_ref == 0u && f.pending_ref == 0u,
            "no fabricated refs persisted");
    T_CHECK(f.affected_inflight == 0u && f.affected_outbox == 0u &&
                f.affected_pending == 0u,
            "affected counts persisted");
    T_CHECK(f.evidence.kind == (uint32_t)LV_EVIDENCE_VERDICT &&
                f.evidence.version == 5u && f.evidence.flags == 0x1u &&
                f.evidence.len == sizeof(ev) && f.evidence.data != NULL &&
                memcmp(f.evidence.data, ev, sizeof(ev)) == 0 &&
                f.evidence.digest == lvmps_fnv1a64(ev, sizeof(ev)),
            "evidence copied and hashed by service");
    T_CHECK(f.disposition_plugin_id_hash == hook.id_hash &&
                f.disposition_plugin_version == 5u &&
                f.disposition_plugin_path == (uint32_t)LV_HOOK_PATH_FAST &&
                f.disposition_plugin_api == LVMPS_GATE_HOOK_API_VERSION,
            "deciding hook identity/path/api persisted");
    T_CHECK(f.component_id_hash ==
                lvmps_fnv1a64(LVMPS_GATE_COMPONENT_ID,
                              strlen(LVMPS_GATE_COMPONENT_ID)) &&
                f.component_version == LVMPS_GATE_COMPONENT_VERSION,
            "component hash/version persisted");
    T_CHECK(f.detail != NULL &&
                strcmp(f.detail, "lvmps_gate_admit.hook_problem") == 0 &&
                f.detail_hash == lvmps_fnv1a64(f.detail, strlen(f.detail)),
            "detail token persisted with hash");
    memset(&f2, 0, sizeof(f2));
    T_ERR(ops->find_fact(fs, f.fault_id, &f2, &d), LV_OK, "find by id");
    T_CHECK(f2.fault_id == f.fault_id && f2.phase == f.phase &&
                f2.category == f.category && f2.detail != NULL &&
                strcmp(f2.detail, f.detail) == 0,
            "find_fact returns the same fact");
    T_ERR(ops->count_audit(fs, f.fault_id, &na), LV_OK, "count audit");
    T_CHECK(na >= 1u, "DETECTED audit present (%u)", na);
    memset(audits, 0, sizeof(audits));
    T_ERR(ops->list_audit(fs, f.fault_id, audits, 8u, &na, &d), LV_OK,
          "list audit");
    T_CHECK(na >= 1u && audits[0].kind == (uint32_t)LV_FAULT_AUDIT_DETECTED &&
                audits[0].fault_id == f.fault_id &&
                audits[0].action == (uint32_t)LV_FAULT_ACTION_BLOCK,
            "first audit is DETECTED with default action");
    T_ERR(ops->ingest_minimal(fs, e.faults, &ingested, &d), LV_OK,
          "ingest empty minimal");
    T_CHECK(ingested == 0u && ops->count_facts(fs, &n) == LV_OK && n == 1u,
            "ingest_minimal adds no duplicate of full fact");
    gs = gf_stats(g);
    T_CHECK(gs.rejected == 1u && gs.fault_full_emits == 1u &&
                gs.fault_observer_failures == 0u &&
                gs.fault_minimal_fallbacks == 0u &&
                gs.fault_minimal_emit_failures == 0u,
            "gate stats: full delivery counted");
    T_CHECK(atomic_load(&bridge.observe_calls) == 1u &&
                atomic_load(&bridge.observe_failures) == 0u,
            "bridge counters: one call, no failure");
    T_ERR(ops->stats(fs, &fsst, &d), LV_OK, "fault stats");
    T_CHECK(fsst.emitted == 1u && fsst.emit_rejected_full == 0u,
            "service stats emitted=1");
    T_ERR(ops->close(fs, &d), LV_OK, "close service");
}

static void test_bridge_unknown_full_fields(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lvmps_gate_fault_bridge bridge;
    const lv_faults_ops *ops = lvmps_faults_ops_v1();
    lv_faults_config fcfg;
    lv_faults *fs = NULL;
    lv_diag d;
    lv_gate *g = NULL;
    lv_gate_request req;
    lv_ticket t;
    lv_finish_report rep;
    lv_fault_fact f;
    lv_gate_stats gs;
    uint32_t n = 0u;
    static const uint8_t ev[] = {'u', 'n', 'k', 'n', 'o', 'w', 'n'};
    lv_err err;

    o.max_tickets = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    fcfg = mk_faults_cfg(e.arena, 8u, 32u);
    T_ERR(lvmps_gate_fault_bridge_open(&bridge, ops, &fcfg, 2u, &fs, &d),
          LV_OK, "bridge open");
    T_ERR(mk_bridge_gate(&e, &bridge, 0u, &g), LV_OK, "gate");
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request");
    T_ERR(lvmps_gate_admit(g, &req, &t, &d), LV_OK, "admit");
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_UNKNOWN;
    rep.target_status = LV_E_NOT_READY;
    rep.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    rep.evidence.version = 3u;
    rep.evidence.data = ev;
    rep.evidence.len = sizeof(ev);
    err = lvmps_gate_finish(g, &t, &rep, &d);
    T_ERR(err, LV_OK, "UNKNOWN finish");
    T_CHECK(d.flags == 0u && gf_fault_count(e.faults) == 0u,
            "UNKNOWN full delivery: no minimal record");
    T_ERR(ops->count_facts(fs, &n), LV_OK, "count");
    T_CHECK(n == 1u, "one UNKNOWN full fact (%u)", n);
    memset(&f, 0, sizeof(f));
    T_ERR(ops->get_fact(fs, 0u, &f, &d), LV_OK, "get unknown fact");
    T_CHECK(f.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN &&
                f.category == (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN &&
                f.effect_state == (uint32_t)LV_FAULT_EFFECT_UNKNOWN &&
                f.reason == (uint32_t)LV_REASON_UNKNOWN_OUTCOME &&
                f.default_action == (uint32_t)LV_FAULT_ACTION_PENDING &&
                f.actual_action == (uint32_t)LV_FAULT_ACTION_PENDING &&
                f.fallback_used == 0u,
            "UNKNOWN fact fields");
    T_CHECK(f.commit_ref == t.ticket_id && f.op.sequence == t.op.sequence &&
                f.subject.instance == t.cell.instance &&
                f.domain.instance == t.cell.instance &&
                f.execution_generation == t.cell.generation &&
                f.affected_inflight == 0u,
            "UNKNOWN commit ref/op/cell/inflight persisted");
    T_CHECK(f.evidence.len == sizeof(ev) && f.evidence.data != NULL &&
                memcmp(f.evidence.data, ev, sizeof(ev)) == 0 &&
                f.evidence.kind == (uint32_t)LV_EVIDENCE_POLICY &&
                f.detail != NULL &&
                strcmp(f.detail, "lvmps_gate_finish") == 0,
            "UNKNOWN evidence/detail persisted");
    T_CHECK((f.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u,
            "UNKNOWN fact is not a minimal projection");
    gs = gf_stats(g);
    T_CHECK(gs.finished == 1u && gs.in_flight == 0u &&
                gs.fault_full_emits == 1u &&
                gs.fault_minimal_fallbacks == 0u,
            "UNKNOWN gate stats");
    T_ERR(ops->close(fs, &d), LV_OK, "close");
}

static void test_capacity_reservation_and_fallback(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lvmps_gate_fault_bridge bridge;
    const lv_faults_ops *ops = lvmps_faults_ops_v1();
    lv_faults_config fcfg;
    lv_faults *fs = NULL;
    lv_diag d;
    lv_gate *g = NULL;
    gf_hook h;
    lv_gate_hook hook;
    lv_gate_request req;
    lv_ticket t;
    lv_gate_stats gs;
    lv_fault_fact direct;
    lv_fault_fact before;
    lv_fault_fact after;
    lv_fault_fact_stats fsst;
    lv_fault_record mrec;
    uint32_t n = 0u;
    uint32_t ingested = 99u;
    lv_err err;
    int i;

    o.max_tickets = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    fcfg = mk_faults_cfg(e.arena, 4u, 16u);
    T_ERR(lvmps_gate_fault_bridge_open(&bridge, ops, &fcfg, 2u, &fs, &d),
          LV_OK, "bridge open with 2 reserved facts");
    T_CHECK(bridge.reserved_facts == 2u && bridge.reserved_audits == 4u,
            "bridge reservation recorded");
    /* ordinary emitters can use only max_facts - reserved = 2 slots */
    for (i = 0; i < 2; ++i) {
        gf_valid_fact(&direct, e.child);
        T_ERR(ops->emit(fs, &direct, NULL, &d), LV_OK, "ordinary emit %d", i);
    }
    T_ERR(ops->count_facts(fs, &n), LV_OK, "count after ordinary");
    T_CHECK(n == 2u, "two ordinary facts recorded (%u)", n);
    gf_valid_fact(&direct, e.child);
    err = ops->emit(fs, &direct, NULL, &d);
    T_ERR(err, LV_E_ARENA_FULL, "ordinary emit cannot use reserved slots");
    T_CHECK(d.reason == LV_REASON_FAULT_LOG_FULL && d.detail != NULL &&
                strcmp(d.detail, LVMPS_FAULT_DETAIL_CAPACITY) == 0,
            "ordinary full reason/detail (%s)",
            d.detail != NULL ? d.detail : "");
    T_ERR(ops->count_facts(fs, &n), LV_OK, "count after rejected ordinary");
    T_CHECK(n == 2u, "rejected ordinary emit appended nothing");
    /* gate-origin full facts still get the two reserved slots */
    T_ERR(mk_bridge_gate(&e, &bridge, 0u, &g), LV_OK, "observed gate");
    gf_hook_init(&h);
    h.verdict = LV_TRI_PROBLEM;
    h.reason = LV_REASON_CHECKER_FAILED;
    hook = gf_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST,
                        "m10.bridge.cap", 1u, &h);
    T_ERR(lvmps_gate_add_hook(g, &hook, NULL), LV_OK, "add hook");
    for (i = 0; i < 2; ++i) {
        T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request %d", i);
        err = lvmps_gate_admit(g, &req, &t, &d);
        T_ERR(err, LV_E_OUT_OF_SCOPE, "reserved gate reject %d", i);
        T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) == 0u,
                "reserved gate reject %d delivered full-field", i);
    }
    T_ERR(ops->count_facts(fs, &n), LV_OK, "count after gate full");
    T_CHECK(n == 4u, "two gate facts used reserved slots (%u)", n);
    T_CHECK(gf_fault_count(e.faults) == 0u, "no minimal record yet");
    /* reserved slots exhausted: emit fails -> explicit minimal fallback */
    T_ERR(gf_env_req(g, &e, &e.child, &req), LV_OK, "request overflow");
    err = lvmps_gate_admit(g, &req, &t, &d);
    T_ERR(err, LV_E_OUT_OF_SCOPE, "reject semantics unchanged on emit failure");
    T_CHECK(d.reason == LV_REASON_CHECKER_FAILED,
            "reason unchanged on emit failure");
    T_CHECK((d.flags & LV_DIAG_FLAG_FALLBACK_USED) != 0u &&
                (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) == 0u,
            "emit failure -> explicit minimal fallback (0x%x)",
            (unsigned)d.flags);
    gs = gf_stats(g);
    T_CHECK(gs.rejected == 3u && gs.fault_full_emits == 2u &&
                gs.fault_observer_failures == 1u &&
                gs.fault_minimal_fallbacks == 1u &&
                gs.fault_minimal_emit_failures == 0u &&
                gs.fault_emit_failures == 0u,
            "reservation/fallback stats (%llu/%llu/%llu/%llu)",
            (unsigned long long)gs.fault_full_emits,
            (unsigned long long)gs.fault_observer_failures,
            (unsigned long long)gs.fault_minimal_fallbacks,
            (unsigned long long)gs.fault_minimal_emit_failures);
    T_CHECK(atomic_load(&bridge.observe_calls) == 3u &&
                atomic_load(&bridge.observe_failures) == 1u,
            "bridge counters reconcile (%llu/%llu)",
            (unsigned long long)atomic_load(&bridge.observe_calls),
            (unsigned long long)atomic_load(&bridge.observe_failures));
    T_CHECK(gf_fault_count(e.faults) == 1u,
            "minimal fallback record written (%u)", gf_fault_count(e.faults));
    memset(&mrec, 0, sizeof(mrec));
    T_ERR(lvmps_fault_get(e.faults, 0u, &mrec), LV_OK, "get minimal fallback");
    T_CHECK(mrec.flags == (uint32_t)LV_FAULT_FLAG_MINIMAL_PROJECTION &&
                mrec.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                mrec.reason == (uint32_t)LV_REASON_CHECKER_FAILED,
            "minimal fallback flag/phase/reason (flags=0x%x)",
            (unsigned)mrec.flags);
    T_ERR(ops->count_facts(fs, &n), LV_OK, "count after fallback");
    T_CHECK(n == 4u, "full service count unchanged by fallback (%u)", n);
    T_ERR(ops->stats(fs, &fsst, &d), LV_OK, "service stats");
    T_CHECK(fsst.emitted == 4u && fsst.emit_rejected_full >= 2u,
            "service stats emitted=4 rejected_full=%llu",
            (unsigned long long)fsst.emit_rejected_full);
    /* ingest_minimal must not overwrite a full-field fact; minimal fallback
     * fault_id collides with an existing full fact id and is skipped. */
    T_ERR(ops->get_fact(fs, 0u, &before, &d), LV_OK, "get fact 0 before");
    T_ERR(ops->ingest_minimal(fs, e.faults, &ingested, &d), LV_OK,
          "ingest minimal after fallback");
    T_ERR(ops->count_facts(fs, &n), LV_OK, "count after ingest");
    T_ERR(ops->get_fact(fs, 0u, &after, &d), LV_OK, "get fact 0 after");
    T_CHECK(ingested == 0u && n == 4u &&
                (after.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) ==
                    0u &&
                after.fault_id == before.fault_id &&
                after.category == before.category &&
                after.detail != NULL && before.detail != NULL &&
                strcmp(after.detail, before.detail) == 0,
            "ingest_minimal never overwrites a full-field fact");
    T_ERR(ops->close(fs, &d), LV_OK, "close");
}

/* ---- fake ops for adapter-only validation ----------------------------- */
typedef struct fake_emit_ctx {
    int calls;
    lv_err ret;
    lv_fault_fact last;
    uint8_t ev[LVMPS_FAULT_EVIDENCE_MAX];
} fake_emit_ctx;
static fake_emit_ctx g_fake;

static lv_err fake_emit(lv_faults *faults, const lv_fault_fact *fact,
                        lv_fault_fact *out, lv_diag *diag) {
    (void)faults;
    (void)out;
    (void)diag;
    g_fake.calls += 1;
    g_fake.last = *fact;
    if (fact->evidence.data != NULL && fact->evidence.len > 0u) {
        memcpy(g_fake.ev, fact->evidence.data, fact->evidence.len);
        g_fake.last.evidence.data = g_fake.ev;
    }
    return g_fake.ret;
}

static lv_err fake_open(void *ctx, const lv_faults_config *cfg,
                        lv_faults **out, lv_diag *diag) {
    (void)ctx; (void)cfg; (void)diag;
    *out = (lv_faults *)&g_fake;
    return LV_OK;
}

static lv_err fake_close(lv_faults *faults, lv_diag *diag) {
    (void)faults; (void)diag;
    return LV_OK;
}

static const lv_faults_ops g_fake_ops = {
    .api_version = LVMPS_FAULTS_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_faults_ops),
    .ctx = NULL,
    .open = fake_open,
    .close = fake_close,
    .emit = fake_emit
};

static void test_bridge_validation(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    const lv_faults_ops *ops = lvmps_faults_ops_v1();
    lvmps_gate_fault_bridge bridge;
    lv_faults_config fcfg;
    lv_faults_config bad;
    lv_faults *fs = NULL;
    lv_faults *fs2 = NULL;
    lv_diag d;
    lv_fault_fact fact;
    lv_faults_ops bops;
    lv_err err;

    o.max_tickets = 8u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    fcfg = mk_faults_cfg(e.arena, 4u, 16u);
    memset(&d, 0, sizeof(d));
    T_ERR(lvmps_gate_fault_bridge_init(NULL, ops, (lv_faults *)&g_fake, 0u, &d),
          LV_E_INTERNAL, "init NULL bridge");
    T_ERR(lvmps_gate_fault_bridge_open(&bridge, NULL, &fcfg, 1u, &fs, &d),
          LV_E_INTERNAL, "open NULL ops");
    T_CHECK(fs == NULL, "failed open clears out faults");
    bops = g_fake_ops;
    bops.api_version = 2u;
    T_ERR(lvmps_gate_fault_bridge_open(&bridge, &bops, &fcfg, 0u, &fs, &d),
          LV_E_INTERNAL, "open bad ops api");
    T_CHECK(fs == NULL, "failed open (api) clears out faults");
    bops = g_fake_ops;
    bops.emit = NULL;
    T_ERR(lvmps_gate_fault_bridge_open(&bridge, &bops, &fcfg, 0u, &fs, &d),
          LV_E_INTERNAL, "open bad ops emit");
    /* foreign ops cannot reserve built-in capacity */
    T_ERR(lvmps_gate_fault_bridge_init(&bridge, &g_fake_ops,
                                       (lv_faults *)&g_fake, 1u, &d),
          LV_E_INTERNAL, "foreign ops reservation rejected");
    /* reservation beyond configured capacity: open closes the service */
    err = lvmps_gate_fault_bridge_open(&bridge, ops, &fcfg, 5u, &fs, &d);
    T_ERR(err, LV_E_ARENA_FULL, "over-reservation rejected");
    T_CHECK(fs == NULL && d.reason == LV_REASON_CAPACITY && d.detail != NULL &&
                strcmp(d.detail, LVMPS_FAULT_DETAIL_CAPACITY) == 0,
            "over-reservation diagnostic (%s)",
            d.detail != NULL ? d.detail : "");
    /* reservation after the service already holds a fact is refused */
    bad = fcfg;
    T_ERR(lvmps_gate_fault_bridge_open(&bridge, ops, &bad, 0u, &fs2, &d),
          LV_OK, "open unreserved service");
    gf_valid_fact(&fact, e.child);
    T_ERR(ops->emit(fs2, &fact, NULL, &d), LV_OK, "emit before reserve");
    T_ERR(lvmps_gate_fault_bridge_init(&bridge, ops, fs2, 1u, &d),
          LV_E_NOT_READY, "late reservation refused");
    T_CHECK(d.reason == LV_REASON_NOT_READY && d.detail != NULL &&
                strcmp(d.detail, LVMPS_FAULT_DETAIL_NOT_READY) == 0,
            "late reservation diagnostic");
    T_ERR(ops->close(fs2, &d), LV_OK, "close unreserved");
    /* adapter-only path with foreign ops (reserved_facts == 0) */
    memset(&g_fake, 0, sizeof(g_fake));
    T_ERR(lvmps_gate_fault_bridge_init(&bridge, &g_fake_ops,
                                       (lv_faults *)&g_fake, 0u, &d),
          LV_OK, "foreign ops observer init");
    gf_valid_fact(&fact, e.child);
    err = bridge.observer.observe(bridge.observer.ctx, &fact, &d);
    T_ERR(err, LV_OK, "foreign ops forward");
    T_CHECK(g_fake.calls == 1 && atomic_load(&bridge.observe_calls) == 1u &&
                atomic_load(&bridge.observe_failures) == 0u,
            "foreign emit called through observer");
    g_fake.ret = LV_E_ARENA_FULL;
    err = bridge.observer.observe(bridge.observer.ctx, &fact, &d);
    T_ERR(err, LV_E_ARENA_FULL, "foreign emit failure propagated");
    T_CHECK(g_fake.calls == 2 && atomic_load(&bridge.observe_calls) == 2u &&
                atomic_load(&bridge.observe_failures) == 1u,
            "foreign failure counted, no suppression");
}

int main(void) {
    test_bridge_reject_full_fields();
    test_bridge_unknown_full_fields();
    test_capacity_reservation_and_fallback();
    test_bridge_validation();
    return test_summary("m10_observer_bridge_test");
}

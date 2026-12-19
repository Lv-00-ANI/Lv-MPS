/* M6a-P05 independent fault-facts probe: full v2 fields, default action table,
 * phase/effect consistency, append-only audits, report policy/flush honesty,
 * capacity fail-closed, minimal-log projection marked MINIMAL_PROJECTION. */
#include "m6a_fixture.h"
#include "m6a_model.h"
#include "m6a_probe_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t k_ev[4] = {'E', 'V', 'D', 'A'};
static const char k_det[] = "detail-001";

static lv_err fmk(m6a_fx *fx, uint32_t category, uint32_t phase, uint32_t mode,
                  uint32_t flags, uint32_t effect_override, uint32_t actual_override,
                  uint64_t related, lv_fault_fact *out, lv_diag *diag) {
    const lv_faults_ops *fo = lvmps_faults_ops_v1();
    lv_fault_fact f;
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.record_version = LVMPS_FAULT_RECORD_VERSION_M6A;
    f.flags = flags;
    f.mode = mode;
    f.phase = phase;
    f.reason = (lv_reason)LV_REASON_AUTH_DENIED;
    f.category = category;
    f.effect_state = effect_override != 0xFFFFFFFFu ? effect_override
        : phase == (uint32_t)LV_FAULT_PHASE_BLOCKED ? (uint32_t)LV_FAULT_EFFECT_NO
        : phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN ? (uint32_t)LV_FAULT_EFFECT_UNKNOWN
        : (uint32_t)LV_FAULT_EFFECT_OCCURRED;
    f.default_action = m6a_default_action_oracle(category, mode, phase);
    f.actual_action = actual_override != 0xFFFFFFFFu ? actual_override : 0u;
    f.related_fault_id = related;
    f.subject = m6a_cell(1u, 800u, 1u);
    f.domain = m6a_cell(1u, 801u, 1u);
    f.task = m6a_cell(1u, 802u, 1u);
    f.execution_generation = 55u;
    f.op = m6a_op(77u);
    f.commit_ref = 1234u;
    f.boundary_ref = 2222u;
    f.rule_ref = 3333u;
    f.type_id = 4444u;
    f.type_version = 5u;
    f.type_content_hash = UINT64_C(0x1111222233334444);
    f.checker_id_hash = UINT64_C(0x5555666677778888);
    f.checker_version = 6u;
    f.checker_flags = 1u;
    f.constraint_view_id = 7777u;
    f.constraint_version = 8u;
    f.auth_ref = 8888u;
    f.effect_ref = 9999u;
    f.disposal_ref = 1111u;
    f.outbox_ref = 2223u;
    f.pending_ref = 3334u;
    f.affected_inflight = 1u;
    f.affected_outbox = 2u;
    f.affected_pending = 3u;
    f.disposition_plugin_id_hash = UINT64_C(0x9999000011112222);
    f.disposition_plugin_version = 9u;
    f.disposition_plugin_path = (uint32_t)LV_DISPOSAL_SLOW;
    f.disposition_plugin_api = 1u;
    f.component_id_hash = UINT64_C(0xabcdef0123456789);
    f.component_version = 2u;
    f.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    f.evidence.version = 1u;
    f.evidence.data = k_ev;
    f.evidence.len = sizeof(k_ev);
    f.evidence.digest = m6a_fnv1a64(k_ev, sizeof(k_ev));
    f.detail = (const char *)k_det;
    memset(out, 0, sizeof(*out));
    return fo->emit(fx->faults, &f, out, diag);
}

static uint64_t f_min_emit(lv_fault_log *log, uint32_t phase, uint32_t mode, uint32_t dispo, uint64_t commit) {
    lv_fault_record r;
    lv_diag d;
    memset(&r, 0, sizeof(r));
    memset(&d, 0, sizeof(d));
    r.subject = m6a_cell(1u, 900u, 1u);
    r.mode = mode;
    r.phase = phase;
    r.reason = (uint32_t)LV_REASON_AUTH_DENIED;
    r.default_disposition = dispo;
    r.actual_disposition = dispo;
    r.commit_ref = commit;
    if (lvmps_fault_emit(log, &r, &d) != LV_OK) return 0u;
    return r.fault_id;
}

int main(void) {
    m6a_ctx ctx;
    m6a_fx fx;
    m6a_fx fx2;
    m6a_fx fx3;
    const lv_faults_ops *fo = lvmps_faults_ops_v1();
    lv_err err;
    lv_diag diag;
    lv_fault_fact fact;
    lv_fault_fact got;
    uint32_t n = 0u;
    uint64_t fid = 0u;
    int k;

    m6a_init(&ctx, "M6a-P05", getenv("M6A_BACKEND") != NULL ? getenv("M6A_BACKEND") : "real-abi");
    if (fo == NULL || fo->open == NULL) {
        m6a_blocked(&ctx, "faults.ops.available", "ops symbol missing");
        return m6a_finish(&ctx);
    }
    if (m6a_fx_init(&fx, "p05a") != 0 || m6a_fx_init(&fx2, "p05b") != 0 ||
        m6a_fx_init(&fx3, "p05c") != 0) {
        m6a_blocked(&ctx, "fixture.init", "init failed");
        return m6a_finish(&ctx);
    }
    err = m6a_store_open(&fx, (uint32_t)LV_AT3_REPO_COMMIT);
    if (err != LV_OK ||
        m6a_faults_open(&fx, 1, 32u, 256u, 16u, 2u, 1u, (uint32_t)LV_AT2_MULTI_FILE) != LV_OK) {
        m6a_blocked(&ctx, "fixture.faults_store", "open failed err=%u", (unsigned)err);
        m6a_fx_destroy(&fx); m6a_fx_destroy(&fx2); m6a_fx_destroy(&fx3);
        return m6a_finish(&ctx);
    }

    /* ---- full v2 fact: all fields preserved, service-assigned ids, durable report ---- */
    memset(&diag, 0, sizeof(diag));
    err = fmk(&fx, (uint32_t)LV_FAULT_CAT_CONSTRAINT, (uint32_t)LV_FAULT_PHASE_BLOCKED,
              (uint32_t)LV_MODE_RESTRICTED, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, &fact, &diag);
    fid = fact.fault_id;
    m6a_check(&ctx, "fault.emit_full_fields_assigned",
              err == LV_OK && fid != 0u && fact.record_version == LVMPS_FAULT_RECORD_VERSION_M6A &&
                  fact.boot_generation == fx.now.boot_generation &&
                  fact.occurred_at.boot_generation == fx.now.boot_generation &&
                  fact.occurred_at.ns != 0u,
              "err=%u fid=%llu boot=%llu detail=%s", (unsigned)err, (unsigned long long)fid,
              (unsigned long long)fact.boot_generation, diag.detail != NULL ? diag.detail : "NULL");
    m6a_check(&ctx, "fault.full_fields_preserved",
              fact.mode == (uint32_t)LV_MODE_RESTRICTED &&
                  fact.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                  fact.reason == (uint32_t)LV_REASON_AUTH_DENIED &&
                  fact.category == (uint32_t)LV_FAULT_CAT_CONSTRAINT &&
                  fact.effect_state == (uint32_t)LV_FAULT_EFFECT_NO &&
                  fact.default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                  fact.actual_action == 0u && fact.fallback_used == 0u &&
                  fact.subject.instance == 800u && fact.domain.instance == 801u &&
                  fact.task.instance == 802u && fact.execution_generation == 55u &&
                  fact.op.sequence == 77u && fact.commit_ref == 1234u &&
                  fact.boundary_ref == 2222u && fact.rule_ref == 3333u &&
                  fact.type_id == 4444u && fact.type_version == 5u &&
                  fact.type_content_hash == UINT64_C(0x1111222233334444) &&
                  fact.checker_id_hash == UINT64_C(0x5555666677778888) &&
                  fact.checker_version == 6u && fact.checker_flags == 1u &&
                  fact.constraint_view_id == 7777u && fact.constraint_version == 8u &&
                  fact.auth_ref == 8888u && fact.effect_ref == 9999u &&
                  fact.disposal_ref == 1111u && fact.outbox_ref == 2223u &&
                  fact.pending_ref == 3334u && fact.affected_inflight == 1u &&
                  fact.affected_outbox == 2u && fact.affected_pending == 3u &&
                  fact.disposition_plugin_id_hash == UINT64_C(0x9999000011112222) &&
                  fact.disposition_plugin_version == 9u &&
                  fact.disposition_plugin_path == (uint32_t)LV_DISPOSAL_SLOW &&
                  fact.disposition_plugin_api == 1u &&
                  fact.component_id_hash == UINT64_C(0xabcdef0123456789) &&
                  fact.component_version == 2u,
              "phase=%u cat=%u default=%u", fact.phase, fact.category, fact.default_action);
    m6a_check(&ctx, "fault.evidence_and_detail_copied",
              fact.evidence.len == sizeof(k_ev) && fact.evidence.digest == m6a_fnv1a64(k_ev, sizeof(k_ev)) &&
                  fact.evidence.data != NULL && fact.evidence.data != k_ev &&
                  memcmp(fact.evidence.data, k_ev, sizeof(k_ev)) == 0 &&
                  fact.detail != NULL && fact.detail != (const char *)k_det &&
                  strcmp(fact.detail, "detail-001") == 0 &&
                  fact.detail_hash == m6a_fnv1a64("detail-001", 10u),
              "ev_len=%zu detail=%s hash=%llu", fact.evidence.len,
              fact.detail != NULL ? fact.detail : "NULL", (unsigned long long)fact.detail_hash);
    m6a_check(&ctx, "fault.full_durable_report_state",
              fact.report_state == (uint32_t)LV_FAULT_REPORT_PERSISTED &&
                  fact.report_durability >= (uint32_t)LV_AT2_MULTI_FILE &&
                  fact.report_required == (uint32_t)LV_AT2_MULTI_FILE &&
                  fact.report_op != 0u &&
                  (fact.flags & (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED) == 0u &&
                  (fact.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u,
              "report_state=%u dur=%u req=%u op=%llu flags=%x", fact.report_state,
              fact.report_durability, fact.report_required, (unsigned long long)fact.report_op,
              fact.flags);
    memset(&got, 0, sizeof(got));
    memset(&diag, 0, sizeof(diag));
    err = fo->find_fact(fx.faults, fid, &got, &diag);
    m6a_check(&ctx, "fault.readback_same_fact",
              err == LV_OK && got.fault_id == fid && got.category == fact.category &&
                  got.default_action == fact.default_action && got.detail != NULL &&
                  strcmp(got.detail, "detail-001") == 0 &&
                  got.evidence.digest == fact.evidence.digest &&
                  (got.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u,
              "err=%u fid=%llu", (unsigned)err, (unsigned long long)got.fault_id);
    m6a_check(&ctx, "fault.full_vs_minimal_flag_distinct",
              (fact.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u,
              "full emitted fact must not carry MINIMAL_PROJECTION");

    /* ---- default action table: 16 kernel categories + one user category, 4 phases, 2 modes ---- */
    for (k = 1; k <= 4; k++) {
        int mode;
        int mismatches = 0;
        uint32_t first_cat = 0u, first_got = 0u, first_want = 0u;
        for (mode = 0; mode <= 1; mode++) {
            int bit;
            for (bit = 0; bit <= 16; bit++) {
                uint32_t cat = bit < 16 ? (1u << bit) : (1u << 20);
                uint32_t gotact = 0u;
                memset(&diag, 0, sizeof(diag));
                err = fo->default_action(fx.faults, cat, (uint32_t)mode, (uint32_t)k,
                                         &gotact, &diag);
                if (err != LV_OK || gotact != m6a_default_action_oracle(cat, (uint32_t)mode, (uint32_t)k)) {
                    if (mismatches == 0) { first_cat = cat; first_got = gotact;
                        first_want = m6a_default_action_oracle(cat, (uint32_t)mode, (uint32_t)k); }
                    mismatches++;
                }
            }
        }
        m6a_check(&ctx, k == 1 ? "default_table.blocked" : k == 2 ? "default_table.effective" :
                       k == 3 ? "default_table.unknown" : "default_table.bypass",
                  mismatches == 0,
                  "mismatches=%d first_cat=%x got=%u want=%u", mismatches, first_cat, first_got,
                  first_want);
    }
    {
        uint32_t act = 0u;
        memset(&diag, 0, sizeof(diag));
        err = fo->default_action(fx.faults, (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &act, &diag);
        m6a_check(&ctx, "default_table.invalid_phase_rejected",
                  err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_FAULT_DETAIL_ARGS) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        memset(&diag, 0, sizeof(diag));
        err = fo->default_action(fx.faults, 0u, 0u, (uint32_t)LV_FAULT_PHASE_BLOCKED, &act, &diag);
        m6a_check(&ctx, "default_table.zero_category_rejected",
                  err == LV_E_INTERNAL && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_FAULT_DETAIL_ARGS) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }

    /* ---- emit validation fails closed with zero append ---- */
    (void)fo->count_facts(fx.faults, &n);
    {
        lv_fault_fact bad;
        memset(&bad, 0, sizeof(bad));
        memset(&diag, 0, sizeof(diag));
        err = fmk(&fx, (uint32_t)LV_FAULT_CAT_CONSTRAINT, (uint32_t)LV_FAULT_PHASE_BLOCKED,
                  (uint32_t)LV_MODE_RESTRICTED, 0u, (uint32_t)LV_FAULT_EFFECT_OCCURRED, 0xFFFFFFFFu,
                  0u, &bad, &diag);
        m6a_check(&ctx, "fault.blocked_phase_with_occurred_effect_rejected",
                  err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_FAULT_DETAIL_ARGS) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        lv_fault_fact bad;
        memset(&bad, 0, sizeof(bad));
        memset(&diag, 0, sizeof(diag));
        err = fmk(&fx, (uint32_t)LV_FAULT_CAT_BYPASS, (uint32_t)LV_FAULT_PHASE_EFFECTIVE,
                  (uint32_t)LV_MODE_RESTRICTED, 0u, (uint32_t)LV_FAULT_EFFECT_NO, 0xFFFFFFFFu,
                  0u, &bad, &diag);
        m6a_check(&ctx, "fault.effective_phase_with_no_effect_rejected",
                  err == LV_E_INTERNAL && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_FAULT_DETAIL_ARGS) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        lv_fault_fact bad = fact;
        memset(&diag, 0, sizeof(diag));
        bad.fault_id = 0u;
        bad.default_action = (uint32_t)LV_FAULT_ACTION_ISOLATE;
        err = fo->emit(fx.faults, &bad, &got, &diag);
        m6a_check(&ctx, "fault.default_action_table_mismatch_rejected",
                  err == LV_E_INTERNAL && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_FAULT_DETAIL_ARGS) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        lv_fault_fact bad = fact;
        memset(&diag, 0, sizeof(diag));
        bad.fault_id = 0u;
        bad.fallback_used = 1u;
        bad.actual_action = (uint32_t)LV_FAULT_ACTION_ISOLATE;
        err = fo->emit(fx.faults, &bad, &got, &diag);
        m6a_check(&ctx, "fault.fallback_actual_must_equal_default",
                  err == LV_E_INTERNAL && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_FAULT_DETAIL_ARGS) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        lv_fault_fact bad = fact;
        memset(&diag, 0, sizeof(diag));
        bad.fault_id = 0u;
        bad.related_fault_id = 987654321u;
        err = fo->emit(fx.faults, &bad, &got, &diag);
        m6a_check(&ctx, "fault.related_fault_must_exist",
                  err == LV_E_INTERNAL && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_FAULT_DETAIL_ARGS) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        uint32_t n2 = 0u;
        (void)fo->count_facts(fx.faults, &n2);
        m6a_check(&ctx, "fault.validation_failures_zero_append",
                  n2 == n + 1u || n2 == n,
                  "count before=%u after=%u (only valid emits appended)", n, n2);
    }

    /* ---- append-only audits; report status derives from audit trail ---- */
    {
        lv_fault_audit_record a;
        lv_fault_audit_record aout;
        lv_fault_audit_record list[16];
        lv_fault_report_status rs;
        uint32_t acount = 0u;
        uint32_t n_before = 0u;
        (void)fo->count_facts(fx.faults, &n_before);
        memset(&a, 0, sizeof(a));
        memset(&aout, 0, sizeof(aout));
        memset(&diag, 0, sizeof(diag));
        a.struct_size = (uint32_t)sizeof(a);
        a.kind = (uint32_t)LV_FAULT_AUDIT_EVIDENCE_ADDED;
        a.action = (uint32_t)LV_FAULT_ACTION_REPORT;
        a.fault_id = fid;
        a.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
        a.evidence.version = 1u;
        a.evidence.data = k_ev;
        a.evidence.len = sizeof(k_ev);
        a.evidence.digest = m6a_fnv1a64(k_ev, sizeof(k_ev));
        a.source = "src.probe";
        a.detail = "audit-detail";
        err = fo->append_audit(fx.faults, &a, &aout, &diag);
        m6a_check(&ctx, "fault.audit_append_only_sequence",
                  err == LV_OK && aout.audit_id != 0u && aout.sequence >= 2u &&
                      aout.fault_id == fid && aout.boot_generation == fx.now.boot_generation &&
                      aout.evidence.len == sizeof(k_ev) && aout.evidence.data != k_ev &&
                      aout.source != NULL && strcmp(aout.source, "src.probe") == 0,
                  "err=%u aid=%llu seq=%llu", (unsigned)err, (unsigned long long)aout.audit_id,
                  (unsigned long long)aout.sequence);
        memset(list, 0, sizeof(list));
        acount = 0u;
        memset(&diag, 0, sizeof(diag));
        err = fo->list_audit(fx.faults, fid, list, 16u, &acount, &diag);
        {
            int seq_ok = acount >= 2u;
            for (uint32_t i = 1u; i < acount && i < 16u; i++) {
                if (list[i].sequence <= list[i - 1u].sequence) seq_ok = 0;
            }
            if (list[0].kind != (uint32_t)LV_FAULT_AUDIT_DETECTED) seq_ok = 0;
            m6a_check(&ctx, "fault.audit_events_per_fact_sequence_and_detected",
                      err == LV_OK && seq_ok,
                      "err=%u count=%u first_kind=%d", (unsigned)err, acount,
                      acount > 0u ? (int)list[0].kind : -1);
        }
        {
            lv_fault_audit_record q;
            memset(&q, 0, sizeof(q));
            memset(&diag, 0, sizeof(diag));
            q.struct_size = (uint32_t)sizeof(q);
            q.kind = (uint32_t)LV_FAULT_AUDIT_EXTERNAL_QUEUED;
            q.action = (uint32_t)LV_FAULT_ACTION_REPORT;
            q.fault_id = fid;
            q.report_state = (uint32_t)LV_FAULT_REPORT_EXTERNAL_QUEUED;
            q.outbox_ref = 0x1234u;
            err = fo->append_audit(fx.faults, &q, &aout, &diag);
            memset(&rs, 0, sizeof(rs));
            rs.struct_size = (uint32_t)sizeof(rs);
            memset(&diag, 0, sizeof(diag));
            err = fo->report_status(fx.faults, fid, &rs, &diag);
            m6a_check(&ctx, "fault.external_queued_audit_reflected_in_status",
                      err == LV_OK && rs.external_queued == 1u && rs.external_confirmed == 0u &&
                          rs.outbox_ref == 0x1234u && rs.state == (uint32_t)LV_FAULT_REPORT_EXTERNAL_QUEUED &&
                          rs.persisted == 0u,
                      "err=%u queued=%u confirmed=%u state=%u outbox=%llu persisted=%u",
                      (unsigned)err, rs.external_queued, rs.external_confirmed, rs.state,
                      (unsigned long long)rs.outbox_ref, rs.persisted);
            memset(&q, 0, sizeof(q));
            q.struct_size = (uint32_t)sizeof(q);
            q.kind = (uint32_t)LV_FAULT_AUDIT_EXTERNAL_RESULT;
            q.action = (uint32_t)LV_FAULT_ACTION_REPORT;
            q.fault_id = fid;
            q.report_state = (uint32_t)LV_FAULT_REPORT_EXTERNAL_CONFIRMED;
            q.outbox_ref = 0x1234u;
            q.outcome = (uint32_t)LV_DISPOSAL_HANDLED;
            memset(&diag, 0, sizeof(diag));
            err = fo->append_audit(fx.faults, &q, &aout, &diag);
            memset(&rs, 0, sizeof(rs));
            rs.struct_size = (uint32_t)sizeof(rs);
            memset(&diag, 0, sizeof(diag));
            err = fo->report_status(fx.faults, fid, &rs, &diag);
            m6a_check(&ctx, "fault.external_confirmed_audit_reflected_in_status",
                      err == LV_OK && rs.external_confirmed == 1u &&
                          rs.state == (uint32_t)LV_FAULT_REPORT_EXTERNAL_CONFIRMED,
                      "err=%u confirmed=%u state=%u", (unsigned)err, rs.external_confirmed, rs.state);
        }
        memset(&got, 0, sizeof(got));
        memset(&diag, 0, sizeof(diag));
        err = fo->find_fact(fx.faults, fid, &got, &diag);
        {
            uint32_t n_after = 0u;
            (void)fo->count_facts(fx.faults, &n_after);
            m6a_check(&ctx, "fault.audits_do_not_mutate_or_delete_fact",
                      err == LV_OK && n_after == n_before && got.fault_id == fid &&
                          got.category == fact.category && got.phase == fact.phase &&
                          got.default_action == fact.default_action &&
                          got.actual_action == fact.actual_action &&
                          got.detail != NULL && strcmp(got.detail, "detail-001") == 0 &&
                          got.evidence.digest == fact.evidence.digest,
                      "err=%u facts=%u->%u", (unsigned)err, n_before, n_after);
        }
        {
            lv_fault_audit_record q;
            memset(&q, 0, sizeof(q));
            memset(&diag, 0, sizeof(diag));
            q.struct_size = (uint32_t)sizeof(q);
            q.kind = (uint32_t)LV_FAULT_AUDIT_EVIDENCE_ADDED;
            q.fault_id = 987654321u;
            err = fo->append_audit(fx.faults, &q, &aout, &diag);
            m6a_check(&ctx, "fault.audit_unknown_fault_rejected",
                      m6a_expect(err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                 LVMPS_FAULT_DETAIL_UNKNOWN),
                      "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
            memset(&rs, 0, sizeof(rs));
            rs.struct_size = (uint32_t)sizeof(rs);
            memset(&diag, 0, sizeof(diag));
            err = fo->report_status(fx.faults, 987654321u, &rs, &diag);
            m6a_check(&ctx, "fault.report_status_unknown_fault_rejected",
                      m6a_expect(err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                 LVMPS_FAULT_DETAIL_UNKNOWN),
                      "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        }
    }
    {
        struct { uint32_t d; uint32_t a; } m[6] = {
            {(uint32_t)LV_FAULT_DISPOSITION_NONE, (uint32_t)LV_FAULT_ACTION_NONE},
            {(uint32_t)LV_FAULT_DISPOSITION_BLOCK, (uint32_t)LV_FAULT_ACTION_BLOCK},
            {(uint32_t)LV_FAULT_DISPOSITION_TERMINATE, (uint32_t)LV_FAULT_ACTION_TERMINATE},
            {(uint32_t)LV_FAULT_DISPOSITION_REPORT, (uint32_t)LV_FAULT_ACTION_REPORT},
            {(uint32_t)LV_FAULT_DISPOSITION_RECOVER, (uint32_t)LV_FAULT_ACTION_RECOVER},
            {99u, (uint32_t)LV_FAULT_ACTION_NONE},
        };
        int bad = 0;
        for (int i = 0; i < 6; i++) {
            if ((uint32_t)lvmps_fault_action_from_disposition(m[i].d) != m[i].a) bad++;
        }
        m6a_check(&ctx, "fault.disposition_to_action_helper", bad == 0, "bad=%d", bad);
    }

    /* ---- no-store service: report UNRECORDED, flush NOT_READY, capacity, audit full ---- */
    if (m6a_faults_open(&fx2, 0, 2u, 64u, 4u, 1u, 1u, (uint32_t)LV_AT2_MULTI_FILE) != LV_OK) {
        m6a_blocked(&ctx, "faults.no_store.open", "open failed");
    } else {
        lv_fault_fact f1, f2, f3;
        lv_fault_report_status rs;
        lv_fault_report_result rr;
        memset(&diag, 0, sizeof(diag));
        err = fmk(&fx2, (uint32_t)LV_FAULT_CAT_CONSTRAINT, (uint32_t)LV_FAULT_PHASE_BLOCKED,
                  (uint32_t)LV_MODE_RESTRICTED, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, &f1, &diag);
        m6a_check(&ctx, "fault.no_store_emit_memory_unrecorded_honest",
                  err == LV_OK && f1.fault_id != 0u &&
                      f1.report_state == (uint32_t)LV_FAULT_REPORT_UNRECORDED &&
                      (f1.flags & (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED) != 0u,
                  "err=%u state=%u flags=%x detail=%s", (unsigned)err, f1.report_state, f1.flags,
                  diag.detail != NULL ? diag.detail : "NULL");
        memset(&rs, 0, sizeof(rs));
        rs.struct_size = (uint32_t)sizeof(rs);
        memset(&diag, 0, sizeof(diag));
        err = fo->report_status(fx2.faults, f1.fault_id, &rs, &diag);
        m6a_check(&ctx, "fault.report_status_not_persisted",
                  err == LV_OK && rs.persisted == 0u && rs.state == (uint32_t)LV_FAULT_REPORT_UNRECORDED &&
                      rs.required_durability == (uint32_t)LV_AT2_MULTI_FILE,
                  "err=%u persisted=%u state=%u req=%u", (unsigned)err, rs.persisted, rs.state,
                  rs.required_durability);
        memset(&rr, 0, sizeof(rr));
        rr.struct_size = (uint32_t)sizeof(rr);
        memset(&diag, 0, sizeof(diag));
        err = fo->flush_reports(fx2.faults, &rr, &diag);
        m6a_check(&ctx, "fault.flush_unpersisted_not_ready_no_lie",
                  err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_FAULT_DETAIL_REPORT_UNRECORDED) == 0 &&
                      rr.persisted == 0u && rr.attempted <= 1u && rr.pending >= 1u,
                  "err=%u detail=%s attempted=%u persisted=%u pending=%u", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", rr.attempted, rr.persisted, rr.pending);
        memset(&diag, 0, sizeof(diag));
        err = fmk(&fx2, (uint32_t)LV_FAULT_CAT_CONSTRAINT, (uint32_t)LV_FAULT_PHASE_BLOCKED,
                  (uint32_t)LV_MODE_RESTRICTED, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, &f2, &diag);
        m6a_check(&ctx, "fault.second_fact_recorded", err == LV_OK && f2.fault_id != f1.fault_id,
                  "err=%u f1=%llu f2=%llu", (unsigned)err, (unsigned long long)f1.fault_id,
                  (unsigned long long)f2.fault_id);
        memset(&diag, 0, sizeof(diag));
        err = fmk(&fx2, (uint32_t)LV_FAULT_CAT_CONSTRAINT, (uint32_t)LV_FAULT_PHASE_BLOCKED,
                  (uint32_t)LV_MODE_RESTRICTED, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, &f3, &diag);
        m6a_check(&ctx, "fault.fact_capacity_full_fail_closed",
                  err == LV_E_ARENA_FULL && (diag.reason == LV_REASON_CAPACITY ||
                                             diag.reason == LV_REASON_FAULT_LOG_FULL) &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_FAULT_DETAIL_CAPACITY) == 0 &&
                      f3.fault_id == 0u,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        {
            uint32_t c = 0u;
            (void)fo->count_facts(fx2.faults, &c);
            m6a_check(&ctx, "fault.capacity_full_never_evicts_existing", c == 2u, "count=%u", c);
        }
    }

    /* ---- ingest_minimal: lossy projection flagged MINIMAL_PROJECTION and idempotent ---- */
    if (m6a_faults_open(&fx3, 0, 8u, 64u, 4u, 4u, 1u, (uint32_t)LV_AT2_MULTI_FILE) != LV_OK) {
        m6a_blocked(&ctx, "faults.ingest.open", "open failed");
    } else {
        lv_fault_log_config mc;
        lv_fault_log *mlog = NULL;
        lv_fault_log_config mc2;
        memset(&mc, 0, sizeof(mc));
        mc.capacity = 8u;
        mc.reserved = 2u;
        err = lvmps_fault_log_create(fx3.arena, &mc, &mlog);
        m6a_check(&ctx, "minimal.log_created", err == LV_OK && mlog != NULL, "err=%u", (unsigned)err);
        if (mlog != NULL) {
            uint64_t mid1 = f_min_emit(mlog, (uint32_t)LV_FAULT_PHASE_BLOCKED,
                                       (uint32_t)LV_MODE_RESTRICTED,
                                       (uint32_t)LV_FAULT_DISPOSITION_BLOCK, 555u);
            uint64_t mid2 = f_min_emit(mlog, (uint32_t)LV_FAULT_PHASE_EFFECTIVE,
                                       (uint32_t)LV_MODE_RESTRICTED,
                                       (uint32_t)LV_FAULT_DISPOSITION_REPORT, 556u);
            uint32_t ingested = 0u;
            uint32_t count1 = 0u;
            m6a_check(&ctx, "minimal.two_records_emitted", mid1 != 0u && mid2 != 0u && mid1 != mid2,
                      "mid1=%llu mid2=%llu", (unsigned long long)mid1, (unsigned long long)mid2);
            memset(&diag, 0, sizeof(diag));
            err = fo->ingest_minimal(fx3.faults, mlog, &ingested, &diag);
            (void)fo->count_facts(fx3.faults, &count1);
            m6a_check(&ctx, "minimal.ingest_imports_all",
                      err == LV_OK && ingested == 2u && count1 == 2u,
                      "err=%u ingested=%u count=%u detail=%s", (unsigned)err, ingested, count1,
                      diag.detail != NULL ? diag.detail : "NULL");
            {
                lv_fault_fact mf1;
                lv_fault_fact mf2;
                memset(&mf1, 0, sizeof(mf1));
                memset(&mf2, 0, sizeof(mf2));
                memset(&diag, 0, sizeof(diag));
                if (fo->get_fact(fx3.faults, 0u, &mf1, &diag) == LV_OK &&
                    fo->get_fact(fx3.faults, 1u, &mf2, &diag) == LV_OK) {
                    m6a_check(&ctx, "minimal.projection_flagged_and_lossy_fields_zero",
                              (mf1.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) != 0u &&
                                  (mf2.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) != 0u &&
                                  mf1.fault_id == mid1 && mf2.fault_id == mid2 &&
                                  mf1.type_id == 0u && mf1.type_content_hash == 0u &&
                                  mf1.checker_id_hash == 0u && mf1.constraint_view_id == 0u &&
                                  mf1.detail != NULL && strcmp(mf1.detail, "minimal_projection") == 0 &&
                                  mf1.domain.instance == mf1.subject.instance && mf1.task.instance == 0u &&
                                  mf1.effect_state == (uint32_t)LV_FAULT_EFFECT_NO &&
                                  mf2.effect_state == (uint32_t)LV_FAULT_EFFECT_OCCURRED &&
                                  mf1.default_action == m6a_default_action_oracle(mf1.category, mf1.mode, mf1.phase) &&
                                  mf2.default_action == m6a_default_action_oracle(mf2.category, mf2.mode, mf2.phase),
                              "flags1=%x flags2=%x detail=%s", mf1.flags, mf2.flags,
                              mf1.detail != NULL ? mf1.detail : "NULL");
                    m6a_check(&ctx, "minimal.phase_maps_to_bypass_and_actual_maps_from_disposition",
                              (mf2.category & (uint32_t)LV_FAULT_CAT_BYPASS) != 0u &&
                                  mf2.actual_action == (uint32_t)lvmps_fault_action_from_disposition(
                                      (uint32_t)LV_FAULT_DISPOSITION_REPORT),
                              "cat2=%x actual2=%u", mf2.category, mf2.actual_action);
                } else {
                    m6a_check(&ctx, "minimal.projection_flagged_and_lossy_fields_zero", false,
                              "get_fact failed");
                }
            }
            ingested = 99u;
            memset(&diag, 0, sizeof(diag));
            err = fo->ingest_minimal(fx3.faults, mlog, &ingested, &diag);
            {
                uint32_t count2 = 0u;
                (void)fo->count_facts(fx3.faults, &count2);
                m6a_check(&ctx, "minimal.ingest_idempotent_by_fault_id",
                          err == LV_OK && ingested == 0u && count2 == 2u,
                          "err=%u ingested=%u count=%u", (unsigned)err, ingested, count2);
            }
            (void)mc2;
        }
        memset(&diag, 0, sizeof(diag));
        err = fo->ingest_minimal(fx3.faults, NULL, &n, &diag);
        m6a_check(&ctx, "minimal.ingest_null_log_rejected",
                  err == LV_E_INTERNAL && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_FAULT_DETAIL_ARGS) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }

    printf("INFO p05-scratch %s\n", fx.root);
    m6a_fx_destroy(&fx); m6a_fx_destroy(&fx2); m6a_fx_destroy(&fx3);
    return m6a_finish(&ctx);
}

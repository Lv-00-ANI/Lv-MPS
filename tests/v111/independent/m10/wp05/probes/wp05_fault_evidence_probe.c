/* WP-05 MPS-16 independent fault-fact / evidence-integrity / report-projection
 * probe. Public headers + local headers only (wp05_probe_common.h, wp05_ops.h).
 * Oracle: D13 section 13, kernel/fault.h contract, common.h lv_evidence.
 * Intentionally independent of M6a implementation-test expectation tables. */
#include "wp05_probe_common.h"
#include "wp05_ops.h"

#include <lvmps/common.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_err fixed_clock(void *ctx, lv_mono_time *out) {
    if (ctx == NULL || out == NULL) return LV_E_INTERNAL;
    *out = *(const lv_mono_time *)ctx;
    return LV_OK;
}

static lv_cell_id cell(uint64_t realm, uint64_t inst, uint64_t gen) {
    lv_cell_id c;
    c.realm = realm; c.instance = inst; c.generation = gen;
    return c;
}

static lv_op_id opid(uint64_t seq) {
    lv_op_id o;
    o.issuance_domain = UINT64_C(0x57503035);
    o.boot_generation = lvmps_boot_generation();
    o.sequence = seq;
    return o;
}

static void fact_init(lv_fault_fact *f, const uint8_t *ev, size_t evlen,
                      const char *detail, uint64_t digest) {
    memset(f, 0, sizeof(*f));
    f->struct_size = (uint32_t)sizeof(*f);
    f->record_version = LVMPS_FAULT_RECORD_VERSION_M6A;
    f->flags = 0u;
    f->mode = (uint32_t)LV_MODE_RESTRICTED;
    f->phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
    f->reason = (uint32_t)LV_REASON_CHECKER_UNAVAILABLE;
    f->category = (uint32_t)LV_FAULT_CAT_CHECKER_UNAVAILABLE;
    f->effect_state = (uint32_t)LV_FAULT_EFFECT_NO;
    f->default_action = (uint32_t)LV_FAULT_ACTION_FAIL_CLOSED;
    f->actual_action = (uint32_t)LV_FAULT_ACTION_NONE;
    f->fallback_used = 0u;
    f->subject = cell(1u, 900u, 1u);
    f->domain = cell(1u, 901u, 1u);
    f->task = cell(1u, 902u, 1u);
    f->execution_generation = 5u;
    f->op = opid(77u);
    f->commit_ref = 1234u;
    f->type_id = 4444u;
    f->type_version = 5u;
    f->type_content_hash = UINT64_C(0x1111222233334444);
    f->checker_id_hash = UINT64_C(0x5555666677778888);
    f->checker_version = 6u;
    f->constraint_view_id = 7777u;
    f->constraint_version = 8u;
    f->affected_inflight = 1u;
    f->affected_outbox = 2u;
    f->affected_pending = 3u;
    f->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    f->evidence.version = 1u;
    f->evidence.data = ev;
    f->evidence.len = evlen;
    f->evidence.digest = digest;
    f->detail = detail;
}

/* Compare the immutable core of two facts (including evidence bytes). */
static int fact_same_core(const lv_fault_fact *a, const lv_fault_fact *b) {
    if (a->fault_id != b->fault_id || a->flags != b->flags ||
        a->mode != b->mode || a->phase != b->phase || a->reason != b->reason ||
        a->category != b->category || a->effect_state != b->effect_state ||
        a->default_action != b->default_action || a->actual_action != b->actual_action ||
        a->fallback_used != b->fallback_used || a->report_state != b->report_state ||
        a->report_durability != b->report_durability || a->report_required != b->report_required ||
        a->commit_ref != b->commit_ref || a->related_fault_id != b->related_fault_id ||
        a->detail_hash != b->detail_hash || a->evidence.len != b->evidence.len ||
        a->evidence.digest != b->evidence.digest ||
        a->evidence.kind != b->evidence.kind || a->evidence.version != b->evidence.version) {
        return 0;
    }
    if (a->evidence.len != 0u) {
        if (a->evidence.data == NULL || b->evidence.data == NULL) return 0;
        if (memcmp(a->evidence.data, b->evidence.data, a->evidence.len) != 0) return 0;
    }
    return 1;
}

static int open_faults(lv_faults_ops const *fo, lv_arena *arena, lv_mono_time *now,
                       uint32_t max_facts, lv_faults **out, lv_diag *dg) {
    lv_faults_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    memset(dg, 0, sizeof(*dg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = arena;
    cfg.writer_id = UINT64_C(0x77703035);
    cfg.max_facts = max_facts;
    cfg.max_audits = 256u;
    cfg.max_pending_reports = 8u;
    cfg.report_policy.struct_size = (uint32_t)sizeof(cfg.report_policy);
    cfg.report_policy.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    cfg.report_policy.batch_limit = 4u;
    cfg.report_policy.max_pending = 8u;
    cfg.report_policy.max_retries = 1u;
    cfg.clock = fixed_clock;
    cfg.clock_ctx = now;
    return fo->open(fo->ctx, &cfg, out, dg);
}

static uint64_t min_emit(lv_fault_log *log, uint32_t phase, uint32_t mode,
                         uint32_t dispo, uint64_t commit) {
    lv_fault_record r;
    lv_diag dg;
    memset(&r, 0, sizeof(r));
    memset(&dg, 0, sizeof(dg));
    r.subject = cell(1u, 950u, 1u);
    r.mode = mode;
    r.phase = phase;
    r.reason = (uint32_t)LV_REASON_AUTH_DENIED;
    r.default_disposition = dispo;
    r.actual_disposition = dispo;
    r.commit_ref = commit;
    if (lvmps_fault_emit(log, &r, &dg) != LV_OK) return 0u;
    return r.fault_id;
}

int main(void) {
    wp05_ctx c;
    const lv_faults_ops *fo = lvmps_faults_ops_v1();
    const size_t arena_bytes = 64u * 1024u * 1024u;
    uint8_t *mem;
    lv_arena *arena = NULL;
    lv_faults *fx = NULL;
    lv_faults *fcap = NULL;
    lv_mono_time now;
    lv_diag dg;
    lv_err err;
    lv_fault_fact f, out, got, snap;
    uint32_t cnt = 0u, cnt2 = 0u;
    uint64_t id1 = 0u, id2 = 0u, id3 = 0u;

    wp05_init(&c, "wp05-fault", "fault-evidence");
    mem = aligned_alloc(64u, arena_bytes);
    now.ns = UINT64_C(1000000000);
    now.boot_generation = lvmps_boot_generation();
    if (fo == NULL || fo->open == NULL || mem == NULL ||
        lvmps_arena_create(mem, arena_bytes, &arena) != LV_OK) {
        wp05_block(&c, "fault.fixture", "D13-13:result-envelope", "faults.ops",
                   "fixture_error", "arena/ops init failed");
        free(mem);
        return wp05_finish(&c);
    }
    memset(&dg, 0, sizeof(dg));
    err = open_faults(fo, arena, &now, 16u, &fx, &dg);
    if (err != LV_OK || fx == NULL) {
        wp05_block(&c, "fault.fixture", "D13-13:result-envelope", "lvmps_faults_ops_v1.open",
                   "fixture_error", "fault service open failed");
        free(mem);
        return wp05_finish(&c);
    }

    /* ---- 1. full-fact emit + service-assigned fields + evidence copy ---- */
    {
        static const uint8_t ev1[] = {'E', 'V', '-', 'A', '-', '1', '2', '3', '4'};
        const char *det1 = "wp05.fault.detail.0001";
        uint64_t dn = lvmps_fnv1a64(ev1, sizeof(ev1));
        fact_init(&f, ev1, sizeof(ev1), det1, dn);
        memset(&out, 0, sizeof(out));
        memset(&dg, 0, sizeof(dg));
        err = fo->emit(fx, &f, &out, &dg);
        id1 = out.fault_id;
        (void)fo->count_facts(fx, &cnt);
        {
            int ok = err == LV_OK && id1 != 0u &&
                     out.record_version == LVMPS_FAULT_RECORD_VERSION_M6A &&
                     out.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                     out.effect_state == (uint32_t)LV_FAULT_EFFECT_NO &&
                     out.default_action == (uint32_t)LV_FAULT_ACTION_FAIL_CLOSED &&
                     out.actual_action == (uint32_t)LV_FAULT_ACTION_NONE &&
                     out.evidence.len == sizeof(ev1) && out.evidence.data != NULL &&
                     memcmp(out.evidence.data, ev1, sizeof(ev1)) == 0 &&
                     out.evidence.digest == dn && out.detail_hash == lvmps_fnv1a64(det1, strlen(det1)) &&
                     out.report_state != (uint32_t)LV_FAULT_REPORT_PERSISTED &&
                     (out.flags & (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED) != 0u &&
                     cnt == 1u;
            wp05_check(&c, "fault.full_fact_success_and_evidence_copied", ok,
                       "D13-12.5:fault-record", "lv_fault_fact",
                       "full_fact_fields_or_evidence_missing",
                       "err=%u id=%llu count=%u rstate=%u flags=%x len=%zu digest=%llu",
                       (unsigned)err, (unsigned long long)id1, cnt,
                       (unsigned)out.report_state, (unsigned)out.flags,
                       out.evidence.len, (unsigned long long)out.evidence.digest);
        }
        snap = out;
    }

    /* ---- 2. digest is service-derived: a bogus caller digest is normalized ---- */
    {
        static const uint8_t ev1[] = {'E', 'V', '-', 'A', '-', '1', '2', '3', '4'};
        uint64_t dn = lvmps_fnv1a64(ev1, sizeof(ev1));
        memset(&f, 0, sizeof(f));
        fact_init(&f, ev1, sizeof(ev1), "wp05.fault.detail.0001", UINT64_C(0xDEADBEEF));
        memset(&out, 0, sizeof(out));
        memset(&dg, 0, sizeof(dg));
        err = fo->emit(fx, &f, &out, &dg);
        id2 = out.fault_id;
        {
            int ok = err == LV_OK && id2 != 0u && id2 != id1 &&
                     out.evidence.digest == dn && out.evidence.digest != UINT64_C(0xDEADBEEF) &&
                     out.evidence.len == sizeof(ev1) && out.evidence.data != NULL &&
                     memcmp(out.evidence.data, ev1, sizeof(ev1)) == 0;
            wp05_check(&c, "fault.evidence_service_digest", ok,
                       "D13-13:evidence-integrity", "lv_fault_fact.evidence",
                       "evidence_digest_forged_or_not_computed",
                       "err=%u id=%llu digest=%llu want=%llu",
                       (unsigned)err, (unsigned long long)id2,
                       (unsigned long long)out.evidence.digest, (unsigned long long)dn);
        }
        /* duplicate evidence: second fact must not be lost / deduped */
        (void)fo->count_facts(fx, &cnt);
        {
            lv_fault_fact g1, g2;
            lv_diag gd;
            memset(&g1, 0, sizeof(g1)); memset(&g2, 0, sizeof(g2));
            memset(&gd, 0, sizeof(gd));
            int ok = cnt == 2u &&
                     fo->find_fact(fx, id1, &g1, &gd) == LV_OK &&
                     fo->find_fact(fx, id2, &g2, &gd) == LV_OK &&
                     g1.evidence.len == g2.evidence.len &&
                     g1.evidence.digest == g2.evidence.digest &&
                     g1.fault_id != g2.fault_id;
            wp05_check(&c, "fault.duplicate_evidence_not_lost", ok,
                       "D13-12.5:append-only-fact-log", "faults.find_fact",
                       "duplicate_evidence_deduplicated_or_lost",
                       "count=%u id1=%llu id2=%llu", cnt,
                       (unsigned long long)g1.fault_id, (unsigned long long)g2.fault_id);
        }
    }

    /* ---- 3. caller buffer mutation after emit does not alter stored evidence ---- */
    {
        uint8_t evbuf[6];
        static const uint8_t orig[6] = {'E', 'V', '-', 'B', '1', '2'};
        uint64_t dn = lvmps_fnv1a64(orig, sizeof(orig));
        memcpy(evbuf, orig, sizeof(orig));
        fact_init(&f, evbuf, sizeof(evbuf), "wp05.fault.detail.0003", dn);
        memset(&out, 0, sizeof(out));
        memset(&dg, 0, sizeof(dg));
        err = fo->emit(fx, &f, &out, &dg);
        id3 = out.fault_id;
        memset(evbuf, 'X', sizeof(evbuf)); /* tamper caller copy */
        memset(&got, 0, sizeof(got));
        memset(&dg, 0, sizeof(dg));
        err = fo->find_fact(fx, id3, &got, &dg);
        {
            int ok = err == LV_OK && got.evidence.len == sizeof(orig) &&
                     got.evidence.data != NULL &&
                     memcmp(got.evidence.data, orig, sizeof(orig)) == 0 &&
                     got.evidence.digest == dn;
            wp05_check(&c, "fault.evidence_copy_not_alias", ok,
                       "D13-13:evidence-integrity", "lv_fault_fact.evidence",
                       "stored_evidence_changed_by_caller_tamper",
                       "err=%u len=%zu digest=%llu want=%llu", (unsigned)err,
                       got.evidence.len, (unsigned long long)got.evidence.digest,
                       (unsigned long long)dn);
        }
    }

    /* ---- 4. append-only audit: duplicates are distinct; fact unchanged ---- */
    {
        static const uint8_t aev[] = {'A', 'U', 'D', '1'};
        lv_fault_audit_record a, ao1, ao2;
        uint32_t before = 0u, after = 0u;
        memset(&a, 0, sizeof(a));
        a.struct_size = (uint32_t)sizeof(a);
        a.kind = (uint32_t)LV_FAULT_AUDIT_EVIDENCE_ADDED;
        a.fault_id = id1;
        a.action = (uint32_t)LV_FAULT_ACTION_NONE;
        a.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
        a.evidence.version = 2u;
        a.evidence.data = aev;
        a.evidence.len = sizeof(aev);
        a.evidence.digest = lvmps_fnv1a64(aev, sizeof(aev));
        a.source = "wp05.audit.source";
        a.detail = "wp05.audit.detail";
        memset(&ao1, 0, sizeof(ao1)); memset(&ao2, 0, sizeof(ao2));
        memset(&dg, 0, sizeof(dg));
        (void)fo->count_audit(fx, id1, &before);
        err = fo->append_audit(fx, &a, &ao1, &dg);
        {
            lv_err err2 = fo->append_audit(fx, &a, &ao2, &dg);
            (void)fo->count_audit(fx, id1, &after);
            int ok = err == LV_OK && err2 == LV_OK &&
                     ao1.audit_id != 0u && ao2.audit_id > ao1.audit_id &&
                     ao2.sequence == ao1.sequence + 1u && after == before + 2u &&
                     ao1.fault_id == id1 && ao2.fault_id == id1;
            wp05_check(&c, "fault.audit_duplicate_distinct_ids", ok,
                       "D13-12.5:audit-append-only", "faults.append_audit",
                       "duplicate_audit_overwrites_or_collides",
                       "err=%u err2=%u ids=%llu/%llu seq=%llu/%llu audits=%u->%u",
                       (unsigned)err, (unsigned)err2,
                       (unsigned long long)ao1.audit_id, (unsigned long long)ao2.audit_id,
                       (unsigned long long)ao1.sequence, (unsigned long long)ao2.sequence,
                       before, after);
        }
        memset(&got, 0, sizeof(got));
        memset(&dg, 0, sizeof(dg));
        err = fo->find_fact(fx, id1, &got, &dg);
        {
            int ok = err == LV_OK && fact_same_core(&snap, &got);
            wp05_check(&c, "fault.audit_does_not_mutate_fact", ok,
                       "D13-12.5:facts-immutable", "faults.append_audit",
                       "audit_changed_fact", "err=%u fact_id=%llu", (unsigned)err,
                       (unsigned long long)got.fault_id);
        }
    }

    /* ---- 5. missing ids are named rejections with zero appended facts ---- */
    {
        lv_fault_fact tmp;
        lv_fault_audit_record a, ao;
        lv_fault_report_status rs;
        lv_diag d1, d2, d3, d4, d5;
        lv_err e1, e2, e3, e4, e5;
        memset(&tmp, 0, sizeof(tmp));
        memset(&d1, 0, sizeof(d1)); memset(&d2, 0, sizeof(d2));
        memset(&d3, 0, sizeof(d3)); memset(&d4, 0, sizeof(d4));
        memset(&d5, 0, sizeof(d5));
        e1 = fo->find_fact(fx, UINT64_C(0x123456789), &tmp, &d1);
        e2 = fo->get_fact(fx, 999u, &tmp, &d2);
        memset(&a, 0, sizeof(a));
        memset(&ao, 0, sizeof(ao));
        a.struct_size = (uint32_t)sizeof(a);
        a.kind = (uint32_t)LV_FAULT_AUDIT_EVIDENCE_ADDED;
        a.fault_id = UINT64_C(0x123456789);
        e3 = fo->append_audit(fx, &a, &ao, &d3);
        memset(&rs, 0, sizeof(rs));
        rs.struct_size = (uint32_t)sizeof(rs);
        e4 = fo->report_status(fx, UINT64_C(0x123456789), &rs, &d4);
        (void)fo->count_facts(fx, &cnt2);
        e5 = fo->count_facts(fx, &cnt);
        {
            int ok = e1 == LV_E_STALE_HANDLE && d1.reason == LV_REASON_HANDLE_STALE &&
                     d1.detail != NULL && strcmp(d1.detail, LVMPS_FAULT_DETAIL_UNKNOWN) == 0 &&
                     e2 == LV_E_OUT_OF_SCOPE &&
                     e3 == LV_E_STALE_HANDLE && d3.detail != NULL &&
                     strcmp(d3.detail, LVMPS_FAULT_DETAIL_UNKNOWN) == 0 &&
                     e4 == LV_E_STALE_HANDLE && d4.detail != NULL &&
                     strcmp(d4.detail, LVMPS_FAULT_DETAIL_UNKNOWN) == 0 &&
                     e5 == LV_OK && cnt2 == 3u && cnt == 3u;
            wp05_check(&c, "fault.missing_id_named_reject", ok,
                       "D13-13:named-reason", "faults.find_fact/get_fact/append_audit/report_status",
                       "missing_id_not_named_or_side_effect",
                       "e1=%u d1=%s e2=%u e3=%u d3=%s e4=%u d4=%s count=%u",
                       (unsigned)e1, d1.detail != NULL ? d1.detail : "NULL",
                       (unsigned)e2, (unsigned)e3,
                       d3.detail != NULL ? d3.detail : "NULL", (unsigned)e4,
                       d4.detail != NULL ? d4.detail : "NULL", cnt2);
        }
    }

    /* ---- 6. invalid evidence bound / inconsistent phase: fail closed, zero append ---- */
    {
        static uint8_t big[300];
        lv_fault_fact bad;
        lv_diag dg1, dg2;
        lv_err e1, e2;
        uint32_t c_before = 0u, c_after = 0u;
        memset(big, 'Q', sizeof(big));
        memset(&dg1, 0, sizeof(dg1)); memset(&dg2, 0, sizeof(dg2));
        (void)fo->count_facts(fx, &c_before);
        fact_init(&bad, big, 257u, "wp05.invalid.evidence", lvmps_fnv1a64(big, 257u));
        memset(&out, 0, sizeof(out));
        e1 = fo->emit(fx, &bad, &out, &dg1);
        fact_init(&bad, big, 8u, "wp05.invalid.phase", lvmps_fnv1a64(big, 8u));
        bad.effect_state = (uint32_t)LV_FAULT_EFFECT_OCCURRED; /* BLOCKED + occurred is inconsistent */
        memset(&out, 0, sizeof(out));
        e2 = fo->emit(fx, &bad, &out, &dg2);
        (void)fo->count_facts(fx, &c_after);
        {
            int ok = e1 == LV_E_INTERNAL && dg1.reason == LV_REASON_INTERNAL &&
                     dg1.detail != NULL && strcmp(dg1.detail, LVMPS_FAULT_DETAIL_ARGS) == 0 &&
                     e2 == LV_E_INTERNAL && dg2.detail != NULL &&
                     strcmp(dg2.detail, LVMPS_FAULT_DETAIL_ARGS) == 0 &&
                     c_before == c_after;
            wp05_check(&c, "fault.invalid_input_zero_append", ok,
                       "D13-13:invalid-never-legal", "faults.emit",
                       "invalid_input_appended_or_unnamed",
                       "e1=%u d1=%s e2=%u d2=%s count=%u->%u", (unsigned)e1,
                       dg1.detail != NULL ? dg1.detail : "NULL", (unsigned)e2,
                       dg2.detail != NULL ? dg2.detail : "NULL", c_before, c_after);
        }
    }

    /* ---- 7. report projection honesty without a store ---- */
    {
        lv_fault_report_status rs;
        lv_fault_report_result rr;
        lv_diag d1, d2, d3;
        lv_err e1, e2, e3;
        memset(&rs, 0, sizeof(rs));
        memset(&d1, 0, sizeof(d1));
        rs.struct_size = (uint32_t)sizeof(rs);
        e1 = fo->report_status(fx, id1, &rs, &d1);
        memset(&rr, 0, sizeof(rr));
        memset(&d2, 0, sizeof(d2));
        rr.struct_size = (uint32_t)sizeof(rr);
        e2 = fo->flush_reports(fx, &rr, &d2);
        memset(&rs, 0, sizeof(rs));
        memset(&d3, 0, sizeof(d3));
        rs.struct_size = (uint32_t)sizeof(rs);
        e3 = fo->report_status(fx, id1, &rs, &d3);
        {
            int ok = e1 == LV_OK && rs.persisted == 0u &&
                     rs.state == (uint32_t)LV_FAULT_REPORT_UNRECORDED &&
                     rs.required_durability == (uint32_t)LV_AT2_MULTI_FILE &&
                     e3 == LV_OK && rs.persisted == 0u &&
                     rs.state != (uint32_t)LV_FAULT_REPORT_PERSISTED;
            wp05_check(&c, "fault.report_status_honest_no_store", ok,
                       "D13-12.5:report-honesty", "faults.report_status",
                       "report_claims_persisted_without_store",
                       "e1=%u persisted=%u state=%u req=%u e3=%u",
                       (unsigned)e1, rs.persisted, rs.state, rs.required_durability,
                       (unsigned)e3);
        }
        {
            int ok = e2 == LV_E_NOT_READY && d2.reason == LV_REASON_NOT_READY &&
                     d2.detail != NULL &&
                     strcmp(d2.detail, LVMPS_FAULT_DETAIL_REPORT_UNRECORDED) == 0 &&
                     rr.persisted == 0u && rr.pending >= 1u;
            wp05_check(&c, "fault.flush_not_ready_no_lie", ok,
                       "D13-12.5:report-honesty", "faults.flush_reports",
                       "flush_lies_about_persisted",
                       "err=%u detail=%s attempted=%u persisted=%u pending=%u",
                       (unsigned)e2, d2.detail != NULL ? d2.detail : "NULL",
                       rr.attempted, rr.persisted, rr.pending);
        }
    }

    /* ---- 8. minimal-log projection marked MINIMAL_PROJECTION and lossy/idempotent ----
     * A fresh faults service is used because ingest is idempotent by fault_id:
     * full facts 1..3 in fx would otherwise mask minimal ids 1..2. */
    {
        lv_fault_log *mlog = NULL;
        lv_fault_log_config mc;
        lv_faults *fmin = NULL;
        uint32_t ingested = 0u, before = 0u, after = 0u, after2 = 0u;
        uint64_t mid1, mid2;
        lv_err e1, e2, e3, eo2;
        lv_diag d1, d2, d3;
        memset(&mc, 0, sizeof(mc));
        mc.capacity = 8u;
        mc.reserved = 2u;
        memset(&d1, 0, sizeof(d1));
        e1 = lvmps_fault_log_create(arena, &mc, &mlog);
        eo2 = open_faults(fo, arena, &now, 8u, &fmin, &d1);
        (void)fo->count_facts(fmin, &before);
        mid1 = min_emit(mlog, (uint32_t)LV_FAULT_PHASE_BLOCKED,
                        (uint32_t)LV_MODE_RESTRICTED,
                        (uint32_t)LV_FAULT_DISPOSITION_BLOCK, 555u);
        mid2 = min_emit(mlog, (uint32_t)LV_FAULT_PHASE_EFFECTIVE,
                        (uint32_t)LV_MODE_RESTRICTED,
                        (uint32_t)LV_FAULT_DISPOSITION_REPORT, 556u);
        memset(&d2, 0, sizeof(d2));
        e2 = fo->ingest_minimal(fmin, mlog, &ingested, &d2);
        (void)fo->count_facts(fmin, &after);
        {
            lv_fault_fact m1, m2, full;
            lv_diag gd;
            memset(&m1, 0, sizeof(m1)); memset(&m2, 0, sizeof(m2));
            memset(&full, 0, sizeof(full)); memset(&gd, 0, sizeof(gd));
            int ok = e1 == LV_OK && eo2 == LV_OK && fmin != NULL && mlog != NULL &&
                     mid1 != 0u && mid2 != 0u && mid1 != mid2 &&
                     e2 == LV_OK && ingested == 2u && before == 0u && after == 2u &&
                     fo->get_fact(fmin, before, &m1, &gd) == LV_OK &&
                     fo->get_fact(fmin, before + 1u, &m2, &gd) == LV_OK &&
                     fo->find_fact(fx, id1, &full, &gd) == LV_OK &&
                     (m1.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) != 0u &&
                     (m2.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) != 0u &&
                     (full.flags & (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) == 0u &&
                     m1.fault_id == mid1 && m2.fault_id == mid2 &&
                     m1.type_id == 0u && m1.type_content_hash == 0u &&
                     m1.checker_id_hash == 0u && m1.constraint_view_id == 0u &&
                     m1.detail != NULL && strcmp(m1.detail, "minimal_projection") == 0;
            wp05_check(&c, "fault.minimal_projection_flagged_lossy", ok,
                       "D13-13:minimal-projection-marked", "faults.ingest_minimal",
                       "minimal_projection_unmarked_or_fabricated_fields",
                       "e1=%u eo2=%u e2=%u ingested=%u count=%u->%u flags1=%x flags2=%x detail=%s mid1=%llu mid2=%llu",
                       (unsigned)e1, (unsigned)eo2, (unsigned)e2, ingested, before, after,
                       m1.flags, m2.flags, m1.detail != NULL ? m1.detail : "NULL",
                       (unsigned long long)mid1, (unsigned long long)mid2);
        }
        ingested = 99u;
        memset(&d3, 0, sizeof(d3));
        e3 = fo->ingest_minimal(fmin, mlog, &ingested, &d3);
        (void)fo->count_facts(fmin, &after2);
        {
            int ok = e3 == LV_OK && ingested == 0u && after2 == after;
            wp05_check(&c, "fault.minimal_ingest_idempotent", ok,
                       "D13-12.5:idempotent-ingest", "faults.ingest_minimal",
                       "minimal_ingest_duplicated",
                       "err=%u ingested=%u count=%u->%u", (unsigned)e3,
                       ingested, after, after2);
        }
        {
            lv_fault_fact_stats fs;
            lv_diag dgs;
            memset(&fs, 0, sizeof(fs)); memset(&dgs, 0, sizeof(dgs));
            err = fo->stats(fmin, &fs, &dgs);
            {
                int ok = err == LV_OK && fs.minimal_ingested == 2u;
                wp05_check(&c, "fault.minimal_stats_counted", ok,
                           "D13-13:counts-visible", "faults.stats",
                           "minimal_ingest_not_counted",
                           "err=%u minimal_ingested=%llu", (unsigned)err,
                           (unsigned long long)fs.minimal_ingested);
            }
        }
        if (fmin != NULL && fo->close != NULL) {
            memset(&d1, 0, sizeof(d1));
            (void)fo->close(fmin, &d1);
        }
    }

    /* ---- 9. observations do not change facts / verdict projection / stats ---- */
    {
        lv_fault_fact f0, fa, fb;
        lv_fault_fact_stats s0, s1;
        lv_diag dgx;
        lv_fault_audit_record list[64];
        uint32_t n0 = 0u, ac0 = 0u, ac1 = 0u, c0 = 0u, c1 = 0u;
        uint32_t act = 0u;
        int i, ok = 1;
        memset(&dgx, 0, sizeof(dgx));
        memset(&s0, 0, sizeof(s0)); memset(&s1, 0, sizeof(s1));
        memset(&f0, 0, sizeof(f0)); memset(&fa, 0, sizeof(fa)); memset(&fb, 0, sizeof(fb));
        (void)fo->get_fact(fx, 0u, &f0, &dgx);
        (void)fo->count_facts(fx, &c0);
        (void)fo->count_audit(fx, 0u, &ac0);
        (void)fo->stats(fx, &s0, &dgx);
        for (i = 0; i < 3; i++) {
            (void)fo->get_fact(fx, 0u, &fa, &dgx);
            (void)fo->find_fact(fx, id1, &fa, &dgx);
            (void)fo->list_audit(fx, 0u, list, 64u, &n0, &dgx);
            {
                lv_fault_report_status rs;
                memset(&rs, 0, sizeof(rs));
                rs.struct_size = (uint32_t)sizeof(rs);
                (void)fo->report_status(fx, id1, &rs, &dgx);
            }
            {
                int cat;
                for (cat = 0; cat < 16; cat++) {
                    uint32_t catbit = 1u << (unsigned)cat;
                    uint32_t mode, phase;
                    for (mode = 0u; mode <= 1u; mode++) {
                        for (phase = 1u; phase <= 4u; phase++) {
                            err = fo->default_action(fx, catbit, mode, phase, &act, &dgx);
                            if (err != LV_OK || act == (uint32_t)LV_FAULT_ACTION_NONE ||
                                act > (uint32_t)LV_FAULT_ACTION_FAIL_CLOSED) {
                                ok = 0;
                            }
                        }
                    }
                }
                /* user category bit 16: default is not an allow */
                err = fo->default_action(fx, LV_FAULT_CAT_USER_BASE,
                                         (uint32_t)LV_MODE_RESTRICTED,
                                         (uint32_t)LV_FAULT_PHASE_BLOCKED, &act, &dgx);
                if (err != LV_OK || act != (uint32_t)LV_FAULT_ACTION_BLOCK) ok = 0;
            }
        }
        (void)fo->find_fact(fx, id1, &fb, &dgx);
        (void)fo->count_facts(fx, &c1);
        (void)fo->count_audit(fx, 0u, &ac1);
        (void)fo->stats(fx, &s1, &dgx);
        ok = ok && fact_same_core(&f0, &fb) && c0 == c1 && ac0 == ac1 &&
             s0.emitted == s1.emitted && s0.audits == s1.audits &&
             s0.reports_unrecorded == s1.reports_unrecorded &&
             s0.reports_persisted == s1.reports_persisted &&
             s0.minimal_ingested == s1.minimal_ingested &&
             s0.emit_rejected_full == s1.emit_rejected_full &&
             s0.plugin_invocations == s1.plugin_invocations &&
             s0.plugin_failures == s1.plugin_failures;
        wp05_check(&c, "fault.observation_invariant", ok,
                   "D13-13:observation-readonly", "faults.get_fact/find_fact/list_audit/stats/default_action",
                   "observation_changed_fact_or_state",
                   "fact_same=%d count=%u->%u audits=%u->%u emitted=%llu->%llu",
                   fact_same_core(&f0, &fb), c0, c1, ac0, ac1,
                   (unsigned long long)s0.emitted, (unsigned long long)s1.emitted);
        wp05_check(&c, "fault.default_action_never_allow", ok,
                   "D13-13:default-action-no-allow", "faults.default_action",
                   "default_action_allows_or_invalid",
                   "all kernel categories/modes/phases in {BLOCK..FAIL_CLOSED}, no NONE");

        /* stats projection must not mask failures */
        {
            int sok = s1.emitted == c1 && s1.minimal_ingested == 0u &&
                      s1.reports_persisted == 0u && s1.reports_unrecorded >= 1u &&
                      s1.audits >= 4u && s1.emit_rejected_full == 0u;
            wp05_check(&c, "fault.stats_projection_honest", sok,
                       "D13-13:counts-must-not-mask", "faults.stats",
                       "stats_mask_failures",
                       "emitted=%llu count=%u minimal=%llu persisted=%llu unrecorded=%llu audits=%llu",
                       (unsigned long long)s1.emitted, c1,
                       (unsigned long long)s1.minimal_ingested,
                       (unsigned long long)s1.reports_persisted,
                       (unsigned long long)s1.reports_unrecorded,
                       (unsigned long long)s1.audits);
        }
    }

    /* ---- 10. capacity full: fail closed with named reason, no eviction ---- */
    {
        lv_faults_config capcfg;
        lv_diag dg0, d1;
        static const uint8_t evc[] = {'C', 'A', 'P'};
        uint32_t cc = 0u, cc2 = 0u;
        lv_err e0, e1, e2;
        uint64_t keep_id;
        memset(&capcfg, 0, sizeof(capcfg));
        memset(&dg0, 0, sizeof(dg0));
        capcfg.struct_size = (uint32_t)sizeof(capcfg);
        capcfg.arena = arena;
        capcfg.writer_id = UINT64_C(0x77703036);
        capcfg.max_facts = 1u;
        capcfg.max_audits = 32u;
        capcfg.max_pending_reports = 4u;
        capcfg.report_policy.struct_size = (uint32_t)sizeof(capcfg.report_policy);
        capcfg.report_policy.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        capcfg.report_policy.batch_limit = 2u;
        capcfg.report_policy.max_pending = 4u;
        capcfg.report_policy.max_retries = 1u;
        capcfg.clock = fixed_clock;
        capcfg.clock_ctx = &now;
        e0 = fo->open(fo->ctx, &capcfg, &fcap, &dg0);
        if (e0 != LV_OK || fcap == NULL) {
            wp05_block(&c, "fault.capacity_full_fail_closed", "D13-12.5:bounded-fault-facts",
                       "faults.open", "fixture_error", "capacity service open failed");
        } else {
            memset(&dg, 0, sizeof(dg));
            fact_init(&f, evc, sizeof(evc), "wp05.cap.first", lvmps_fnv1a64(evc, sizeof(evc)));
            e1 = fo->emit(fcap, &f, &out, &dg);
            keep_id = out.fault_id;
            memset(&dg, 0, sizeof(dg));
            memset(&out, 0, sizeof(out));
            fact_init(&f, evc, sizeof(evc), "wp05.cap.second", lvmps_fnv1a64(evc, sizeof(evc)));
            e2 = fo->emit(fcap, &f, &out, &dg);
            (void)fo->count_facts(fcap, &cc);
            {
                lv_fault_fact kept;
                memset(&kept, 0, sizeof(kept));
                memset(&d1, 0, sizeof(d1));
                (void)fo->find_fact(fcap, keep_id, &kept, &d1);
                cc2 = kept.fault_id;
            }
            {
                int ok = e1 == LV_OK && keep_id != 0u && e2 == LV_E_ARENA_FULL &&
                         dg.reason == LV_REASON_FAULT_LOG_FULL &&
                         dg.detail != NULL && strcmp(dg.detail, LVMPS_FAULT_DETAIL_CAPACITY) == 0 &&
                         cc == 1u && cc2 == keep_id;
                wp05_check(&c, "fault.capacity_full_fail_closed", ok,
                           "D13-12.5:bounded-fault-facts", "faults.emit",
                           "capacity_overflow_not_named_or_evicts",
                           "e1=%u e2=%u reason=%u detail=%s count=%u kept=%llu->%llu",
                           (unsigned)e1, (unsigned)e2, (unsigned)dg.reason,
                           dg.detail != NULL ? dg.detail : "NULL", cc,
                           (unsigned long long)keep_id, (unsigned long long)cc2);
            }
        }
    }

    free(mem);
    return wp05_finish(&c);
}

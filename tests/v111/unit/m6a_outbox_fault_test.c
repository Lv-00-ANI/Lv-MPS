/* M6a outbox unit: adapter outcome mapping (fail closed), timeout, fault
 * facts via the real kplug.faults service, blocked attempts never enter the
 * outbox, external fault-report submit/audit, and forward compensation
 * (verified -> RESOLVED ROLLED_BACK; unknown/failed -> PENDING with COMPENSATION
 * flag; non-applied refused; deadline expired). Real /var/tmp store/adapter. */
#include "unit/m6a_outbox_test_util.h"

static lv_err fs_send(m6ao_env *e, m6ao_adapter *a, uint64_t seq,
                      uint32_t idem, uint32_t queryable,
                      lv_mono_time deadline, lv_mono_time resp_deadline,
                      uint64_t exec_gen, lv_outbox_record *out,
                      lv_outbox_send_result *sres_out, lv_diag *diag_out)
{
    lv_outbox_submit_request sr0;
    lv_outbox_record r0;
    lv_outbox_record r1;
    lv_outbox_arm_request ar;
    lv_outbox_send_request sr;
    lv_outbox_send_result sres;
    lv_diag d;
    lv_err err;

    memset(&d, 0, sizeof(d));
    memset(&sres, 0, sizeof(sres));
    m6ao_submit_init(e, a, &sr0, seq);
    sr0.idempotent = idem;
    sr0.queryable = queryable;
    if (idem == 0u) {
        sr0.idempotency_scope = NULL;
        sr0.dedup_key = NULL;
    }
    sr0.deadline = deadline;
    sr0.response_deadline = resp_deadline;
    memset(&r0, 0, sizeof(r0));
    err = lvmps_outbox_ops_v1()->submit(e->ob, &sr0, &r0, &d);
    if (err != LV_OK) {
        if (diag_out != NULL) {
            *diag_out = d;
        }
        return err;
    }
    m6ao_arm_req(e, &r0, exec_gen, seq, &ar);
    memset(&r1, 0, sizeof(r1));
    err = lvmps_outbox_ops_v1()->arm(e->ob, &ar, &r1, &d);
    if (err != LV_OK) {
        if (diag_out != NULL) {
            *diag_out = d;
        }
        return err;
    }
    m6ao_send_req(e, &r1, exec_gen, r1.send_claim_id, &sr);
    sr.expected_record_generation = r1.record_generation;
    sres.struct_size = (uint32_t)sizeof(sres);
    err = lvmps_outbox_ops_v1()->send(e->ob, &sr, &sres, &d);
    *out = sres.record;
    if (sres_out != NULL) {
        *sres_out = sres;
    }
    if (diag_out != NULL) {
        *diag_out = d;
    }
    return err;
}

static lv_err fs_comp(m6ao_env *e, const lv_outbox_record *rec,
                      const char *requester, lv_outbox_compensate_result *cres,
                      lv_diag *diag)
{
    lv_outbox_compensate_request cr;
    memset(&cr, 0, sizeof(cr));
    memset(diag, 0, sizeof(*diag));
    memset(cres, 0, sizeof(*cres));
    m6ao_comp_req(e, rec, 88u, 0xA070000000000900u + rec->op.sequence,
                  requester, &cr);
    cres->struct_size = (uint32_t)sizeof(*cres);
    return lvmps_outbox_ops_v1()->compensate(e->ob, &cr, cres, diag);
}

static lv_err fs_emit_helper(m6ao_env *e, uint64_t *out_id)
{
    lv_fault_fact ff;
    lv_fault_fact out;
    lv_diag d;
    lv_err err;
    memset(&ff, 0, sizeof(ff));
    memset(&out, 0, sizeof(out));
    memset(&d, 0, sizeof(d));
    ff.struct_size = (uint32_t)sizeof(ff);
    ff.record_version = LVMPS_FAULT_RECORD_VERSION_M6A;
    ff.flags = 0u;
    ff.mode = (uint32_t)LV_MODE_RESTRICTED;
    ff.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
    ff.reason = (uint32_t)LV_REASON_OUT_OF_SCOPE;
    ff.category = (uint32_t)LV_FAULT_CAT_CONSTRAINT;
    ff.effect_state = (uint32_t)LV_FAULT_EFFECT_NO;
    ff.default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    ff.actual_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    ff.fallback_used = 0u;
    ff.subject = e->domain;
    ff.domain = e->domain;
    ff.task = e->task;
    err = e->fops->emit(e->faults, &ff, &out, &d);
    if (err != LV_OK) {
        printf("fault emit helper failed err=%u detail=%s\n", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
        return err;
    }
    *out_id = out.fault_id;
    return LV_OK;
}

int main(void)
{
    m6ao_env e;
    m6ao_result *R;
    m6ao_adapter a;
    m6ao_adapter a2;
    lv_outbox_record rec;
    lv_outbox_record out;
    lv_outbox_send_result sres;
    lv_outbox_compensate_result cres;
    lv_outbox_submit_request sr;
    lv_outbox_stats st;
    lv_outbox_adapter_info info;
    lv_fault_fact ff;
    lv_diag d;
    lv_err err;
    uint64_t fcount;
    uint64_t fid = 0u;
    uint64_t rid;
    uint64_t before;

    if (!m6ao_start(&e, "fault")) {
        printf("env start failed\n");
        return 2;
    }
    R = &e.res;
    m6ao_adapter_init(&a, &e.clk, "test.adapter.fault", 1u);
    a.send_status = LV_OK;
    a.query_status = LV_OK;
    a.comp_status = LV_OK;
    m6ao_check(R, "register adapter", m6ao_register(&e, &a, 1, NULL) == LV_OK,
               "register failed");

    /* ---- blocked attempts: zero record, fault fact only ---- */
    memset(&st, 0, sizeof(st));
    lvmps_outbox_ops_v1()->stats(e.ob, &st, &d);
    before = st.records;
    memset(&sr, 0, sizeof(sr));
    m6ao_submit_init(&e, &a, &sr, 400u);
    sr.flags = (uint32_t)LV_OUTBOX_SUBMIT_FLAG_BLOCKED_ATTEMPT;
    memset(&out, 0, sizeof(out));
    memset(&d, 0, sizeof(d));
    fcount = m6ao_fact_count(&e);
    err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &out, &d);
    m6ao_check(R, "blocked attempt rejected with zero record + fault fact",
               err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
               d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_BLOCKED_NOT_ALLOWED) == 0 &&
               out.record_id == 0u && m6ao_fact_count(&e) == fcount + 1u,
               "err=%u detail=%s facts=%llu", (unsigned)err,
               d.detail == NULL ? "" : d.detail,
               (unsigned long long)m6ao_fact_count(&e));
    m6ao_check(R, "blocked fault fact phase/action/outbox_ref",
               m6ao_last_fact(&e, &ff) == LV_OK &&
               ff.phase == LV_FAULT_PHASE_BLOCKED &&
               ff.effect_state == LV_FAULT_EFFECT_NO &&
               ff.category == LV_FAULT_CAT_CONSTRAINT &&
               ff.default_action == LV_FAULT_ACTION_BLOCK &&
               ff.actual_action == LV_FAULT_ACTION_BLOCK &&
               ff.fallback_used == 0u && ff.outbox_ref == 0u &&
               ff.op.sequence == 400u && ff.subject.instance == e.domain.instance,
               "last fact mismatch phase=%u cat=%u default=%u actual=%u ref=%llu",
               ff.phase, ff.category, ff.default_action, ff.actual_action,
               (unsigned long long)ff.outbox_ref);
    /* missing allowed effect */
    m6ao_submit_init(&e, &a, &sr, 401u);
    sr.flags = 0u;
    memset(&out, 0, sizeof(out));
    err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &out, &d);
    m6ao_check(R, "submit without ALLOWED_EFFECT rejected (outbox.not_allowed)",
               err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
               d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_NOT_ALLOWED) == 0 &&
               out.record_id == 0u, "err=%u detail=%s", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
    /* missing authorization */
    m6ao_submit_init(&e, &a, &sr, 402u);
    sr.auth_ref = 0u;
    memset(&out, 0, sizeof(out));
    err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &out, &d);
    m6ao_check(R, "submit without auth_ref rejected (outbox.not_authorized)",
               err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
               d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_NOT_AUTHORIZED) == 0 &&
               out.record_id == 0u, "err=%u detail=%s", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
    m6ao_check(R, "blocked attempts produced no records",
               lvmps_outbox_ops_v1()->stats(e.ob, &st, &d) == LV_OK &&
               st.records == before, "records changed");

    /* ---- external fault report via outbox + fault audit ---- */
    m6ao_check(R, "emit real fault fact", fs_emit_helper(&e, &fid) == LV_OK &&
               fid != 0u, "emit failed");
    m6ao_submit_init(&e, &a, &sr, 410u);
    sr.flags = (uint32_t)LV_OUTBOX_SUBMIT_FLAG_FAULT_REPORT;
    sr.contribution_id = 0u;
    sr.fault_id = fid;
    sr.idempotent = 1u;
    sr.queryable = 0u;
    sr.dedup_key = "dedup:fault";
    memset(&out, 0, sizeof(out));
    memset(&d, 0, sizeof(d));
    err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &out, &d);
    m6ao_check(R, "FAULT_REPORT submit accepted with fault_id",
               err == LV_OK && out.state == LV_OUTBOX_INTENT &&
               out.fault_id == fid && out.contribution_id == 0u &&
               (out.flags & LV_OUTBOX_FLAG_FAULT_REPORT) != 0u &&
               out.persisted == 1u, "err=%u state=%u fid=%llu detail=%s",
               (unsigned)err, out.state, (unsigned long long)out.fault_id,
               d.detail == NULL ? "" : d.detail);
    rec = out;
    rid = out.record_id;
    {
        lv_fault_audit_record audit[32];
        uint32_t n = 0u;
        lv_diag ad;
        memset(&ad, 0, sizeof(ad));
        memset(audit, 0, sizeof(audit));
        err = e.fops->list_audit(e.faults, fid, audit, 32u, &n, &ad);
        m6ao_check(R, "fault audit records EXTERNAL_QUEUED with outbox_ref",
                   err == LV_OK && n >= 2u &&
                   audit[n - 1u].kind == LV_FAULT_AUDIT_EXTERNAL_QUEUED &&
                   audit[n - 1u].outbox_ref == rid &&
                   audit[n - 1u].report_state == LV_FAULT_REPORT_EXTERNAL_QUEUED,
                   "err=%u n=%u kind=%u ref=%llu", (unsigned)err, n,
                   n > 0 ? audit[n - 1u].kind : 0u,
                   (unsigned long long)(n > 0 ? audit[n - 1u].outbox_ref : 0u));
    }
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 1;
    err = m6ao_arm(&e, &rec, 90u, &out);
    rec = out;
    err = m6ao_send(&e, &rec, 90u, rec.send_claim_id, &sres);
    m6ao_check(R, "fault-report record sends to CONFIRMED", err == LV_OK &&
               sres.record.state == LV_OUTBOX_CONFIRMED, "err=%u state=%u",
               (unsigned)err, sres.record.state);
    rec = sres.record;
    {
        lv_fault_audit_record audit[32];
        uint32_t n = 0u;
        lv_diag ad;
        memset(&ad, 0, sizeof(ad));
        memset(audit, 0, sizeof(audit));
        err = e.fops->list_audit(e.faults, fid, audit, 32u, &n, &ad);
        m6ao_check(R, "fault audit records EXTERNAL_RESULT confirmed",
                   err == LV_OK && n >= 3u &&
                   audit[n - 1u].kind == LV_FAULT_AUDIT_EXTERNAL_RESULT &&
                   audit[n - 1u].report_state ==
                   LV_FAULT_REPORT_EXTERNAL_CONFIRMED &&
                   audit[n - 1u].outbox_ref == rid,
                   "err=%u n=%u kind=%u rstate=%u", (unsigned)err, n,
                   n > 0 ? audit[n - 1u].kind : 0u,
                   n > 0 ? audit[n - 1u].report_state : 0u);
    }
    /* unknown fault id is rejected with zero record */
    m6ao_submit_init(&e, &a, &sr, 411u);
    sr.flags = (uint32_t)LV_OUTBOX_SUBMIT_FLAG_FAULT_REPORT;
    sr.contribution_id = 0u;
    sr.fault_id = 99999999u;
    sr.idempotent = 0u;
    sr.idempotency_scope = NULL;
    sr.dedup_key = NULL;
    memset(&out, 0, sizeof(out));
    err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &out, &d);
    m6ao_check(R, "FAULT_REPORT unknown fault_id rejected",
               err == LV_E_STALE_HANDLE && d.reason == LV_REASON_HANDLE_STALE &&
               d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_FAULT_UNKNOWN) == 0 &&
               out.record_id == 0u, "err=%u detail=%s", (unsigned)err,
               d.detail == NULL ? "" : d.detail);

    /* ---- adapter outcome mapping is fail-closed ---- */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    a.send_receipt = 0;
    before = m6ao_fact_count(&e);
    err = fs_send(&e, &a, 420u, 1u, 0u, (lv_mono_time){0, 0},
                  (lv_mono_time){0, 0}, 91u, &rec, &sres, &d);
    m6ao_check(R, "adapter UNKNOWN -> UNKNOWN state + OUTBOX_UNAVAILABLE fault",
               err == LV_E_NOT_READY && d.reason == LV_REASON_UNKNOWN_OUTCOME &&
               d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED) == 0 &&
               rec.state == LV_OUTBOX_UNKNOWN &&
               rec.pending_reason == LV_OUTBOX_PENDING_EXTERNAL_UNKNOWN &&
               rec.persisted == 1u &&
               (sres.flags & LV_OUTBOX_SEND_FLAG_UNKNOWN) != 0u &&
               m6ao_fact_count(&e) == before + 1u &&
               m6ao_last_fact(&e, &ff) == LV_OK &&
               ff.category == LV_FAULT_CAT_OUTBOX_UNAVAILABLE &&
               ff.phase == LV_FAULT_PHASE_UNKNOWN &&
               ff.effect_state == LV_FAULT_EFFECT_UNKNOWN &&
               ff.default_action == LV_FAULT_ACTION_PENDING &&
               ff.actual_action == LV_FAULT_ACTION_PENDING &&
               ff.fallback_used == 1u &&
               (ff.flags & LV_FAULT_FACT_FLAG_FALLBACK_USED) != 0u &&
               ff.outbox_ref == rec.record_id,
               "err=%u state=%u facts=%llu cat=%u phase=%u detail=%s",
               (unsigned)err, rec.state,
               (unsigned long long)m6ao_fact_count(&e), ff.category, ff.phase,
               d.detail == NULL ? "" : d.detail);

    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 1;
    a.bad_receipt = 1;
    err = fs_send(&e, &a, 421u, 1u, 0u, (lv_mono_time){0, 0},
                  (lv_mono_time){0, 0}, 92u, &rec, &sres, &d);
    m6ao_check(R, "EXECUTED with malformed receipt evidence -> UNKNOWN",
               err == LV_E_NOT_READY && rec.state == LV_OUTBOX_UNKNOWN &&
               (sres.flags & LV_OUTBOX_SEND_FLAG_CONFIRMED) == 0u &&
               d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED) == 0,
               "err=%u state=%u detail=%s", (unsigned)err, rec.state,
               d.detail == NULL ? "" : d.detail);
    a.bad_receipt = 0;
    a.bad_struct = 1;
    err = fs_send(&e, &a, 422u, 1u, 0u, (lv_mono_time){0, 0},
                  (lv_mono_time){0, 0}, 93u, &rec, &sres, &d);
    m6ao_check(R, "adapter bad struct_size -> UNKNOWN (fail closed)",
               err == LV_E_NOT_READY && rec.state == LV_OUTBOX_UNKNOWN,
               "err=%u state=%u", (unsigned)err, rec.state);
    a.bad_struct = 0;
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_FAILED;
    a.send_flags = 0u;
    err = fs_send(&e, &a, 423u, 1u, 0u, (lv_mono_time){0, 0},
                  (lv_mono_time){0, 0}, 94u, &rec, &sres, &d);
    m6ao_check(R, "FAILED without NO_EFFECT_GUARANTEED -> UNKNOWN",
               err == LV_E_NOT_READY && rec.state == LV_OUTBOX_UNKNOWN,
               "err=%u state=%u", (unsigned)err, rec.state);
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_FAILED;
    a.send_flags = (uint32_t)LV_OUTBOX_SEND_RESULT_FLAG_NO_EFFECT_GUARANTEED;
    err = fs_send(&e, &a, 424u, 1u, 0u, (lv_mono_time){0, 0},
                  (lv_mono_time){0, 0}, 95u, &rec, &sres, &d);
    m6ao_check(R, "FAILED + NO_EFFECT_GUARANTEED -> NOT_SENT",
               err == LV_OK && rec.state == LV_OUTBOX_NOT_SENT &&
               (sres.flags & LV_OUTBOX_SEND_FLAG_NOT_SENT) != 0u,
               "err=%u state=%u flags=%u", (unsigned)err, rec.state,
               sres.flags);
    a.send_flags = 0u;

    /* response deadline missed after adapter return -> UNKNOWN timeout */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 1;
    a.advance_on_send_ns = 1000;
    {
        lv_mono_time rd = {e.clk.ns + 500u, e.clk.boot};
        err = fs_send(&e, &a, 425u, 1u, 0u, (lv_mono_time){0, 0}, rd, 96u, &rec,
                      &sres, &d);
        m6ao_check(R, "adapter over response deadline -> UNKNOWN timeout",
                   err == LV_E_NOT_READY && rec.state == LV_OUTBOX_UNKNOWN &&
                   (rec.flags & LV_OUTBOX_FLAG_DEADLINE_EXCEEDED) != 0u &&
                   (sres.flags & LV_OUTBOX_SEND_FLAG_DEADLINE_EXPIRED) != 0u &&
                   d.reason == LV_REASON_UNKNOWN_OUTCOME && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_ADAPTER_TIMEOUT) == 0 &&
                   (sres.flags & LV_OUTBOX_SEND_FLAG_CONFIRMED) == 0u,
                   "err=%u state=%u flags=%u detail=%s", (unsigned)err,
                   rec.state, sres.flags,
                   d.detail == NULL ? "" : d.detail);
    }
    a.advance_on_send_ns = 0;

    /* ---- compensation ---- */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 1;
    a.comp_outcome = (uint32_t)LV_OUTBOX_COMPENSATE_COMPENSATED;
    a.comp_flags = (uint32_t)LV_OUTBOX_COMPENSATE_RESULT_FLAG_VERIFIED;
    a.comp_evidence = 1;
    a.comp_status = LV_OK;
    err = fs_send(&e, &a, 430u, 1u, 0u, (lv_mono_time){0, 0},
                  (lv_mono_time){0, 0}, 97u, &rec, &sres, &d);
    m6ao_check(R, "confirmed record for compensation", err == LV_OK &&
               rec.state == LV_OUTBOX_CONFIRMED, "err=%u state=%u",
               (unsigned)err, rec.state);
    {
        int cb = a.comp_calls;
        err = fs_comp(&e, &rec, M6AO_OWNER, &cres, &d);
        m6ao_check(R, "verified compensation -> RESOLVED(ROLLED_BACK)",
                   err == LV_OK &&
                   (cres.flags & LV_OUTBOX_COMPENSATE_FLAG_COMPENSATED) != 0u &&
                   cres.record.state == LV_OUTBOX_RESOLVED &&
                   cres.record.resolution == LV_RESOLUTION_ROLLED_BACK &&
                   (cres.record.flags & LV_OUTBOX_FLAG_RESOLVED_BY_COMPENSATION) != 0u &&
                   (cres.record.flags & LV_OUTBOX_FLAG_COMPENSATION) != 0u &&
                   a.comp_calls == cb + 1,
                   "err=%u flags=%u state=%u res=%u calls=%d detail=%s",
                   (unsigned)err, cres.flags, cres.record.state,
                   cres.record.resolution, a.comp_calls,
                   d.detail == NULL ? "" : d.detail);
    }
    /* compensation on a non-applied (SENT) record refused, no adapter call */
    {
        lv_outbox_record sent;
        lv_outbox_compensate_result xres;
        lv_diag xd;
        int cb;
        a.send_outcome = (uint32_t)LV_OUTBOX_SEND_ACCEPTED;
        a.send_receipt = 0;
        err = fs_send(&e, &a, 431u, 1u, 0u, (lv_mono_time){0, 0},
                      (lv_mono_time){0, 0}, 98u, &sent, &sres, &d);
        m6ao_check(R, "SENT record for non-applied compensation check",
                   err == LV_OK && sent.state == LV_OUTBOX_SENT,
                   "err=%u state=%u", (unsigned)err, sent.state);
        cb = a.comp_calls;
        memset(&xd, 0, sizeof(xd));
        memset(&xres, 0, sizeof(xres));
        err = fs_comp(&e, &sent, M6AO_OWNER, &xres, &xd);
        m6ao_check(R, "compensate on non-applied record refused",
                   err == LV_E_NOT_READY && xd.reason == LV_REASON_NOT_READY &&
                   xd.detail != NULL &&
                   strcmp(xd.detail, LVMPS_OUTBOX_DETAIL_COMPENSATE_NOT_APPLIED) == 0 &&
                   (xres.flags & LV_OUTBOX_COMPENSATE_FLAG_NOT_APPLIED) != 0u &&
                   xres.record.state == LV_OUTBOX_SENT &&
                   a.comp_calls == cb,
                   "err=%u flags=%u detail=%s", (unsigned)err, xres.flags,
                   xd.detail == NULL ? "" : xd.detail);
    }
    /* compensation unknown -> PENDING with resolution COMMITTED; second
     * compensate is blind-retry refused; backfill ROLLED_BACK resolves. */
    {
        lv_outbox_record c2;
        lv_outbox_compensate_result xres;
        lv_diag xd;
        int cb;
        a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
        a.send_receipt = 1;
        err = fs_send(&e, &a, 432u, 1u, 0u, (lv_mono_time){0, 0},
                      (lv_mono_time){0, 0}, 99u, &c2, &sres, &d);
        m6ao_check(R, "confirmed record 2", err == LV_OK &&
                   c2.state == LV_OUTBOX_CONFIRMED, "err=%u", (unsigned)err);
        a.comp_outcome = (uint32_t)LV_OUTBOX_COMPENSATE_UNKNOWN;
        a.comp_flags = 0u;
        a.comp_evidence = 0;
        cb = a.comp_calls;
        err = fs_comp(&e, &c2, M6AO_OWNER, &xres, &xd);
        m6ao_check(R, "compensation UNKNOWN -> PENDING, not resolved",
                   err == LV_E_NOT_READY && xd.reason ==
                   LV_REASON_UNKNOWN_OUTCOME && xd.detail != NULL &&
                   strcmp(xd.detail, LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED) == 0 &&
                   (xres.flags & LV_OUTBOX_COMPENSATE_FLAG_UNKNOWN) != 0u &&
                   xres.record.state == LV_OUTBOX_PENDING &&
                   xres.record.pending_reason ==
                   LV_OUTBOX_PENDING_EXTERNAL_UNKNOWN &&
                   xres.record.resolution == LV_RESOLUTION_COMMITTED &&
                   (xres.record.flags & LV_OUTBOX_FLAG_COMPENSATION) != 0u &&
                   a.comp_calls == cb + 1,
                   "err=%u flags=%u state=%u res=%u rsn=%u detail=%s",
                   (unsigned)err, xres.flags, xres.record.state,
                   xres.record.resolution, xres.record.pending_reason,
                   xd.detail == NULL ? "" : xd.detail);
        c2 = xres.record;
        cb = a.comp_calls;
        memset(&xd, 0, sizeof(xd));
        memset(&xres, 0, sizeof(xres));
        err = fs_comp(&e, &c2, M6AO_OWNER, &xres, &xd);
        m6ao_check(R, "second compensate is blind-retry refused",
                   err == LV_E_OUT_OF_SCOPE && xd.reason ==
                   LV_REASON_OUT_OF_SCOPE && xd.detail != NULL &&
                   strcmp(xd.detail, LVMPS_OUTBOX_DETAIL_BLIND_RETRY) == 0 &&
                   a.comp_calls == cb,
                   "err=%u detail=%s calls=%d", (unsigned)err,
                   xd.detail == NULL ? "" : xd.detail, a.comp_calls);
        {
            static uint8_t evd[10] = "rollback!";
            lv_outbox_backfill bf;
            lv_outbox_backfill_result br;
            lv_diag bd;
            memset(&bf, 0, sizeof(bf));
            memset(&br, 0, sizeof(br));
            memset(&bd, 0, sizeof(bd));
            bf.struct_size = (uint32_t)sizeof(bf);
            bf.record_id = c2.record_id;
            bf.op = c2.op;
            bf.target_ref = M6AO_TARGET;
            bf.expected_version = 3u;
            bf.resolution = (uint32_t)LV_RESOLUTION_ROLLED_BACK;
            bf.source = "ext.comp.rollback";
            bf.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
            bf.evidence.version = 1u;
            bf.evidence.data = evd;
            bf.evidence.len = sizeof(evd) - 1u;
            bf.evidence.digest = lvmps_fnv1a64(evd, sizeof(evd) - 1u);
            err = lvmps_outbox_ops_v1()->backfill(e.ob, &bf, 1u, &br, &bd);
            m6ao_check(R, "backfill ROLLED_BACK resolves compensation-pending",
                       err == LV_OK && br.accepted == 1u &&
                       m6ao_get(&e, c2.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
                       out.state == LV_OUTBOX_RESOLVED &&
                       out.resolution == LV_RESOLUTION_ROLLED_BACK,
                       "err=%u accepted=%u state=%u res=%u", (unsigned)err,
                       br.accepted, out.state, out.resolution);
        }
    }
    /* compensation adapter unavailable -> PENDING(ADAPTER_UNAVAILABLE) */
    {
        lv_outbox_record c3;
        lv_outbox_compensate_result xres;
        lv_diag xd;
        m6ao_adapter_init(&a2, &e.clk, "test.adapter.comp2", 1u);
        a2.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
        a2.send_receipt = 1;
        a2.comp_outcome = (uint32_t)LV_OUTBOX_COMPENSATE_COMPENSATED;
        a2.comp_flags = (uint32_t)LV_OUTBOX_COMPENSATE_RESULT_FLAG_VERIFIED;
        a2.comp_status = LV_OK;
        m6ao_check(R, "register adapter a2", m6ao_register(&e, &a2, 1, NULL) == LV_OK,
                   "register a2 failed");
        err = fs_send(&e, &a2, 433u, 1u, 0u, (lv_mono_time){0, 0},
                      (lv_mono_time){0, 0}, 100u, &c3, &sres, &d);
        m6ao_check(R, "confirmed record 3 via a2", err == LV_OK &&
                   c3.state == LV_OUTBOX_CONFIRMED, "err=%u", (unsigned)err);
        m6ao_unregister(&e, &a2);
        memset(&xd, 0, sizeof(xd));
        memset(&xres, 0, sizeof(xres));
        err = fs_comp(&e, &c3, M6AO_OWNER, &xres, &xd);
        m6ao_check(R, "compensation adapter missing -> PENDING(ADAPTER_UNAVAILABLE)",
                   err == LV_E_NOT_READY && xd.reason == LV_REASON_NOT_READY &&
                   xd.detail != NULL &&
                   strcmp(xd.detail, LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE) == 0 &&
                   (xres.flags & LV_OUTBOX_COMPENSATE_FLAG_UNKNOWN) != 0u &&
                   xres.record.state == LV_OUTBOX_PENDING &&
                   xres.record.pending_reason ==
                   LV_OUTBOX_PENDING_ADAPTER_UNAVAILABLE &&
                   xres.record.resolution == LV_RESOLUTION_COMMITTED &&
                   (xres.record.flags & LV_OUTBOX_FLAG_COMPENSATION) != 0u,
                   "err=%u flags=%u state=%u rsn=%u detail=%s", (unsigned)err,
                   xres.flags, xres.record.state, xres.record.pending_reason,
                   xd.detail == NULL ? "" : xd.detail);
        m6ao_check(R, "re-register a2", m6ao_register(&e, &a2, 1, &info) == LV_OK,
                   "re-register failed");
    }
    /* compensation response deadline expired before call -> PENDING(DEADLINE) */
    {
        lv_outbox_record c4;
        lv_outbox_compensate_result xres;
        lv_diag xd;
        lv_mono_time rd = {e.clk.ns + 400u, e.clk.boot};
        int cb = a.comp_calls;
        a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
        a.send_receipt = 1;
        err = fs_send(&e, &a, 434u, 1u, 0u, (lv_mono_time){0, 0}, rd, 101u, &c4,
                      &sres, &d);
        m6ao_check(R, "confirmed record 4 with response deadline",
                   err == LV_OK && c4.state == LV_OUTBOX_CONFIRMED,
                   "err=%u state=%u", (unsigned)err, c4.state);
        e.clk.ns += 1000u;
        memset(&xd, 0, sizeof(xd));
        memset(&xres, 0, sizeof(xres));
        err = fs_comp(&e, &c4, M6AO_OWNER, &xres, &xd);
        m6ao_check(R, "compensation deadline expired -> PENDING(DEADLINE_EXCEEDED)",
                   err == LV_E_LEASE_EXPIRED && xd.reason ==
                   LV_REASON_LEASE_EXPIRED && xd.detail != NULL &&
                   strcmp(xd.detail, LVMPS_OUTBOX_DETAIL_DEADLINE_EXPIRED) == 0 &&
                   xres.record.state == LV_OUTBOX_PENDING &&
                   xres.record.pending_reason ==
                   LV_OUTBOX_PENDING_DEADLINE_EXCEEDED &&
                   xres.record.resolution == LV_RESOLUTION_COMMITTED &&
                   (xres.record.flags & LV_OUTBOX_FLAG_DEADLINE_EXCEEDED) != 0u &&
                   a.comp_calls == cb,
                   "err=%u state=%u rsn=%u calls=%d detail=%s", (unsigned)err,
                   xres.record.state, xres.record.pending_reason, a.comp_calls,
                   xd.detail == NULL ? "" : xd.detail);
    }

    /* unrecorded fault capacity is explicit: fill a 1-fact fault service,
     * then a blocked submit still rejects and flags FAULT_UNRECORDED. */
    {
        lv_faults_config fc;
        lv_fault_report_policy fp;
        lv_faults *small = NULL;
        lv_diag fd;
        uint64_t fid0 = 0u;
        memset(&fc, 0, sizeof(fc));
        memset(&fp, 0, sizeof(fp));
        memset(&fd, 0, sizeof(fd));
        fp.struct_size = (uint32_t)sizeof(fp);
        fp.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
        fp.batch_limit = 8u;
        fp.max_pending = 16u;
        fp.max_retries = 0u;
        fp.reserved_slots = 0u;
        fc.struct_size = (uint32_t)sizeof(fc);
        fc.arena = e.arena;
        fc.writer_id = UINT64_C(0xFA1700000000BEEF);
        fc.max_facts = 1u;
        fc.max_audits = 16u;
        fc.max_pending_reports = 8u;
        fc.report_policy = fp;
        fc.clock = m6ao_clock_fn;
        fc.clock_ctx = &e.clk;
        m6ao_close_outbox(&e);
        m6ao_close_faults(&e);
        err = e.fops->open(e.fops->ctx, &fc, &small, &fd);
        m6ao_check(R, "open 1-fact faults service for capacity test",
                   err == LV_OK && small != NULL, "err=%u detail=%s",
                   (unsigned)err, fd.detail == NULL ? "" : fd.detail);
        e.faults = small;
        err = m6ao_open_outbox(&e);
        m6ao_check(R, "reopen outbox over 1-fact faults service", err == LV_OK,
                   "err=%u", (unsigned)err);
        if (err == LV_OK) {
            /* fill the single fact slot with a real emitted fact */
            lv_fault_fact f1;
            lv_fault_fact fo;
            memset(&f1, 0, sizeof(f1));
            memset(&fo, 0, sizeof(fo));
            f1.struct_size = (uint32_t)sizeof(f1);
            f1.record_version = LVMPS_FAULT_RECORD_VERSION_M6A;
            f1.mode = (uint32_t)LV_MODE_RESTRICTED;
            f1.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
            f1.reason = (uint32_t)LV_REASON_OUT_OF_SCOPE;
            f1.category = (uint32_t)LV_FAULT_CAT_CONSTRAINT;
            f1.effect_state = (uint32_t)LV_FAULT_EFFECT_NO;
            f1.default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
            f1.actual_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
            f1.subject = e.domain;
            f1.domain = e.domain;
            f1.task = e.task;
            err = e.fops->emit(e.faults, &f1, &fo, &fd);
            fid0 = fo.fault_id;
            m6ao_check(R, "fill one-fact service", err == LV_OK && fid0 != 0u,
                       "err=%u", (unsigned)err);
        }
        memset(&sr, 0, sizeof(sr));
        m6ao_submit_init(&e, &a, &sr, 440u);
        sr.flags = (uint32_t)LV_OUTBOX_SUBMIT_FLAG_BLOCKED_ATTEMPT;
        memset(&out, 0, sizeof(out));
        memset(&d, 0, sizeof(d));
        err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &out, &d);
        m6ao_check(R, "full fault table: blocked still rejected, fact unrecorded explicit",
                   err == LV_E_OUT_OF_SCOPE && out.record_id == 0u &&
                   (d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u &&
                   lvmps_outbox_ops_v1()->stats(e.ob, &st, &d) == LV_OK &&
                   st.fault_unrecorded >= 1u,
                   "err=%u flags=%u fault_unrecorded=%llu", (unsigned)err,
                   d.flags, (unsigned long long)st.fault_unrecorded);
    }

    m6ao_stop(&e);
    return m6ao_finish(R, "m6a-outbox-fault");
}

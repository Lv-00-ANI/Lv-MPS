/* M6a outbox unit: D13 12.3 retry table (2x2 queryable/idempotent), query
 * evidence decides, partial/indeterminate/unavailable never blind-replays,
 * deadline/exhaustion refusals, new authorization required, terminal no-op,
 * pre-send adapter-unavailable PENDING replay. Real store/faults/adapter. */
#include "unit/m6a_outbox_test_util.h"

static lv_err t_submit(m6ao_env *e, m6ao_adapter *a, uint64_t seq,
                       uint32_t idem, uint32_t queryable, uint32_t max_attempts,
                       lv_mono_time deadline, lv_outbox_record *out)
{
    lv_outbox_submit_request r;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    m6ao_submit_init(e, a, &r, seq);
    r.idempotent = idem;
    r.queryable = queryable;
    if (idem == 0u) {
        r.idempotency_scope = NULL;
        r.dedup_key = NULL;
    }
    r.max_attempts = max_attempts;
    r.deadline = deadline;
    memset(out, 0, sizeof(*out));
    return lvmps_outbox_ops_v1()->submit(e->ob, &r, out, &d);
}

/* Submit + arm + send; returns final sent/unknown record. */
static lv_err t_send_once(m6ao_env *e, m6ao_adapter *a, uint64_t seq,
                          uint32_t idem, uint32_t queryable,
                          uint32_t max_attempts, lv_mono_time deadline,
                          uint64_t exec_gen, lv_outbox_record *out)
{
    lv_outbox_record r0;
    lv_outbox_record r1;
    lv_outbox_send_result sres;
    lv_err err;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    err = t_submit(e, a, seq, idem, queryable, max_attempts, deadline, &r0);
    if (err != LV_OK) {
        printf("t_send_once submit seq=%llu err=%u\n",
               (unsigned long long)seq, (unsigned)err);
        return err;
    }
    {
        lv_outbox_arm_request ar;
        m6ao_arm_req(e, &r0, exec_gen, seq, &ar);
        memset(&r1, 0, sizeof(r1));
        err = lvmps_outbox_ops_v1()->arm(e->ob, &ar, &r1, &d);
        if (err != LV_OK) {
            printf("t_send_once arm seq=%llu err=%u detail=%s\n",
                   (unsigned long long)seq, (unsigned)err,
                   d.detail == NULL ? "" : d.detail);
            return err;
        }
    }
    {
        lv_outbox_send_request sr;
        m6ao_send_req(e, &r1, exec_gen, r1.send_claim_id, &sr);
        memset(&sres, 0, sizeof(sres));
        sres.struct_size = (uint32_t)sizeof(sres);
        err = lvmps_outbox_ops_v1()->send(e->ob, &sr, &sres, &d);
        *out = sres.record;
    }
    return err;
}

static lv_err t_retry(m6ao_env *e, const lv_outbox_record *rec,
                      uint64_t exec_gen, uint64_t auth_ref,
                      const char *requester, lv_outbox_retry_result *rres,
                      lv_diag *diag)
{
    lv_outbox_retry_request rr;
    memset(rres, 0, sizeof(*rres));
    memset(diag, 0, sizeof(*diag));
    m6ao_retry_req(e, rec, exec_gen, auth_ref, requester, &rr);
    return lvmps_outbox_ops_v1()->retry(e->ob, &rr, rres, diag);
}

int main(void)
{
    m6ao_env e;
    m6ao_result *R;
    m6ao_adapter a;
    m6ao_adapter a2;
    lv_outbox_record rec;
    lv_outbox_retry_result rres;
    lv_diag d;
    lv_err err;
    uint32_t calls;

    if (!m6ao_start(&e, "retry")) {
        printf("env start failed\n");
        return 2;
    }
    R = &e.res;
    m6ao_adapter_init(&a, &e.clk, "test.adapter.retry", 1u);
    a.send_status = LV_OK;
    a.send_receipt = 0;
    m6ao_check(R, "register adapter", m6ao_register(&e, &a, 1, NULL) == LV_OK,
               "register failed");

    /* 1. queryable+idempotent: query COMPLETED resolves; no replay */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 0; /* EXECUTED without verified receipt => SENT */
    err = t_send_once(&e, &a, 200u, 1u, 1u, 3u, (lv_mono_time){0, 0}, 21u, &rec);
    m6ao_check(R, "EXECUTED without receipt stays SENT (not confirmed)",
               err == LV_OK && rec.state == LV_OUTBOX_SENT &&
               a.send_calls == 1, "err=%u state=%u sends=%d", (unsigned)err,
               rec.state, a.send_calls);
    a.query_outcome = (uint32_t)LV_OUTBOX_QUERY_COMPLETED;
    a.query_evidence = 1;
    a.query_status = LV_OK;
    calls = (uint32_t)a.query_calls;
    err = t_retry(&e, &rec, 22u, 0xA070000000000201u, M6AO_OWNER, &rres, &d);
    m6ao_check(R, "retry queryable+idempotent: COMPLETED resolves without replay",
               err == LV_OK &&
               (rres.flags & LV_OUTBOX_RETRY_FLAG_QUERYED) != 0u &&
               (rres.flags & LV_OUTBOX_RETRY_FLAG_RESOLVED) != 0u &&
               (rres.flags & LV_OUTBOX_RETRY_FLAG_REPLAYED) == 0u &&
               rres.record.state == LV_OUTBOX_CONFIRMED &&
               rres.record.resolution == LV_RESOLUTION_COMMITTED &&
               rres.query_outcome == LV_OUTBOX_QUERY_COMPLETED &&
               a.send_calls == 1 && a.query_calls == (int)calls + 1,
               "err=%u flags=%u state=%u sends=%d q=%d detail=%s",
               (unsigned)err, rres.flags, rres.record.state, a.send_calls,
               a.query_calls, d.detail == NULL ? "" : d.detail);

    /* 2. queryable+idempotent: send UNKNOWN -> query NOT_HAPPENED -> replay */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    a.send_receipt = 0;
    err = t_send_once(&e, &a, 202u, 1u, 1u, 3u, (lv_mono_time){0, 0}, 23u, &rec);
    m6ao_check(R, "send UNKNOWN -> UNKNOWN state, no completion",
               err == LV_E_NOT_READY && rec.state == LV_OUTBOX_UNKNOWN &&
               rec.attempts == 1u && rec.pending_reason ==
               LV_OUTBOX_PENDING_EXTERNAL_UNKNOWN,
               "err=%u state=%u rsn=%u", (unsigned)err, rec.state,
               rec.pending_reason);
    a.query_outcome = (uint32_t)LV_OUTBOX_QUERY_NOT_HAPPENED;
    a.query_evidence = 1;
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 1;
    err = t_retry(&e, &rec, 24u, 0xA070000000000203u, M6AO_OWNER, &rres, &d);
    m6ao_check(R, "retry query NOT_HAPPENED -> NOT_SENT -> replay -> CONFIRMED",
               err == LV_OK &&
               (rres.flags & LV_OUTBOX_RETRY_FLAG_QUERYED) != 0u &&
               (rres.flags & LV_OUTBOX_RETRY_FLAG_REPLAYED) != 0u &&
               rres.record.state == LV_OUTBOX_CONFIRMED &&
               rres.record.attempts == 2u &&
               rres.record.auth_ref == 0xA070000000000203u &&
               a.send_calls == 3,
               "err=%u flags=%u state=%u attempts=%u sends=%d detail=%s",
               (unsigned)err, rres.flags, rres.record.state,
               rres.record.attempts, a.send_calls,
               d.detail == NULL ? "" : d.detail);

    /* 3. queryable + non-idempotent: PARTIAL keeps pending, no replay;
     * later COMPLETED+evidence resolves. */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    a.send_receipt = 0;
    err = t_send_once(&e, &a, 204u, 0u, 1u, 3u, (lv_mono_time){0, 0}, 25u, &rec);
    m6ao_check(R, "send non-idempotent queryable UNKNOWN",
               err == LV_E_NOT_READY && rec.state == LV_OUTBOX_UNKNOWN,
               "err=%u state=%u", (unsigned)err, rec.state);
    {
        int before = a.send_calls;
        a.query_outcome = (uint32_t)LV_OUTBOX_QUERY_PARTIAL;
        a.query_evidence = 0;
        err = t_retry(&e, &rec, 26u, 0xA070000000000205u, M6AO_OWNER, &rres, &d);
        m6ao_check(R, "query PARTIAL: refused pending, no replay",
                   err == LV_E_NOT_READY && d.reason == LV_REASON_UNKNOWN_OUTCOME &&
                   d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_QUERY_UNRESOLVED) == 0 &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_REFUSED) != 0u &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_REPLAYED) == 0u &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_QUERYED) != 0u &&
                   rres.record.state == LV_OUTBOX_PENDING &&
                   rres.record.pending_reason ==
                   LV_OUTBOX_PENDING_QUERY_UNRESOLVED &&
                   a.send_calls == before,
                   "err=%u flags=%u state=%u rsn=%u sends=%d detail=%s",
                   (unsigned)err, rres.flags, rres.record.state,
                   rres.record.pending_reason, a.send_calls,
                   d.detail == NULL ? "" : d.detail);
        rec = rres.record;
        a.query_outcome = (uint32_t)LV_OUTBOX_QUERY_COMPLETED;
        a.query_evidence = 1;
        err = t_retry(&e, &rec, 27u, 0xA070000000000206u, M6AO_OWNER, &rres, &d);
        m6ao_check(R, "later query COMPLETED resolves pending non-idempotent",
                   err == LV_OK &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_RESOLVED) != 0u &&
                   rres.record.state == LV_OUTBOX_CONFIRMED &&
                   a.send_calls == before,
                   "err=%u flags=%u state=%u sends=%d", (unsigned)err,
                   rres.flags, rres.record.state, a.send_calls);
    }

    /* 4. queryable + non-idempotent: NOT_HAPPENED -> explicit replay */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    a.send_receipt = 0;
    err = t_send_once(&e, &a, 206u, 0u, 1u, 3u, (lv_mono_time){0, 0}, 28u, &rec);
    m6ao_check(R, "send q+nonidem UNKNOWN again", err == LV_E_NOT_READY &&
               rec.state == LV_OUTBOX_UNKNOWN, "err=%u", (unsigned)err);
    {
        int before = a.send_calls;
        a.query_outcome = (uint32_t)LV_OUTBOX_QUERY_NOT_HAPPENED;
        a.query_evidence = 1;
        a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
        a.send_receipt = 1;
        err = t_retry(&e, &rec, 29u, 0xA070000000000207u, M6AO_OWNER, &rres, &d);
        m6ao_check(R, "non-idempotent queryable NOT_HAPPENED replays with new auth",
                   err == LV_OK &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_QUERYED) != 0u &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_REPLAYED) != 0u &&
                   rres.record.state == LV_OUTBOX_CONFIRMED &&
                   a.send_calls == before + 1,
                   "err=%u flags=%u state=%u sends=%d detail=%s", (unsigned)err,
                   rres.flags, rres.record.state, a.send_calls,
                   d.detail == NULL ? "" : d.detail);
    }

    /* 5. not queryable + non-idempotent: blind retry refused, stays pending */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    a.send_receipt = 0;
    err = t_send_once(&e, &a, 208u, 0u, 0u, 3u, (lv_mono_time){0, 0}, 30u, &rec);
    {
        int before = a.send_calls;
        int qbefore = a.query_calls;
        err = t_retry(&e, &rec, 31u, 0xA070000000000209u, M6AO_OWNER, &rres, &d);
        m6ao_check(R, "not queryable + non-idempotent -> blind_retry_disallowed",
                   err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
                   d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_BLIND_RETRY) == 0 &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_REFUSED) != 0u &&
                   rres.record.state == LV_OUTBOX_PENDING &&
                   rres.record.pending_reason ==
                   LV_OUTBOX_PENDING_NON_IDEMPOTENT &&
                   a.send_calls == before && a.query_calls == qbefore,
                   "err=%u state=%u rsn=%u sends=%d q=%d detail=%s",
                   (unsigned)err, rres.record.state,
                   rres.record.pending_reason, a.send_calls, a.query_calls,
                   d.detail == NULL ? "" : d.detail);
    }

    /* 6. not queryable + idempotent: scoped replay with new auth */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    a.send_receipt = 0;
    err = t_send_once(&e, &a, 210u, 1u, 0u, 3u, (lv_mono_time){0, 0}, 32u, &rec);
    {
        int before = a.send_calls;
        int qbefore = a.query_calls;
        a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
        a.send_receipt = 1;
        err = t_retry(&e, &rec, 33u, 0xA07000000000020Bu, M6AO_OWNER, &rres, &d);
        m6ao_check(R, "not queryable + idempotent scoped replay -> CONFIRMED",
                   err == LV_OK &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_REPLAYED) != 0u &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_QUERYED) == 0u &&
                   rres.record.state == LV_OUTBOX_CONFIRMED &&
                   rres.record.attempts == 2u &&
                   a.send_calls == before + 1 && a.query_calls == qbefore,
                   "err=%u flags=%u state=%u sends=%d q=%d detail=%s",
                   (unsigned)err, rres.flags, rres.record.state, a.send_calls,
                   a.query_calls, d.detail == NULL ? "" : d.detail);
    }

    /* 7. queryable record whose adapter lacks QUERY cap: temporarily
     * unqueryable, evidence unavailable, never blind-replayed. */
    m6ao_adapter_init(&a2, &e.clk, "test.adapter.sendonly", 1u);
    a2.ops.caps = (uint32_t)(LV_OUTBOX_ADAPTER_CAP_SEND |
                             LV_OUTBOX_ADAPTER_CAP_EXTERNAL_REF);
    a2.ops.query = NULL;
    a2.ops.compensate = NULL;
    m6ao_check(R, "register send-only adapter",
               m6ao_register(&e, &a2, 1, NULL) == LV_OK, "register failed");
    a2.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    err = t_send_once(&e, &a2, 212u, 1u, 1u, 3u, (lv_mono_time){0, 0}, 34u, &rec);
    m6ao_check(R, "send via send-only adapter UNKNOWN",
               err == LV_E_NOT_READY && rec.state == LV_OUTBOX_UNKNOWN,
               "err=%u state=%u", (unsigned)err, rec.state);
    {
        int before = a2.send_calls;
        err = t_retry(&e, &rec, 35u, 0xA07000000000020Du, M6AO_OWNER, &rres, &d);
        m6ao_check(R, "query cap absent -> query_unavailable, no replay",
                   err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
                   d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_QUERY_UNAVAILABLE) == 0 &&
                   rres.record.state == LV_OUTBOX_PENDING &&
                   rres.record.pending_reason ==
                   LV_OUTBOX_PENDING_QUERY_UNRESOLVED &&
                   a2.send_calls == before && a2.query_calls == 0,
                   "err=%u state=%u rsn=%u sends=%d detail=%s", (unsigned)err,
                   rres.record.state, rres.record.pending_reason,
                   a2.send_calls, d.detail == NULL ? "" : d.detail);
    }

    /* 8. deadline expiry: refused, PENDING(DEADLINE_EXCEEDED), no send */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    a.send_receipt = 0;
    err = t_send_once(&e, &a, 214u, 1u, 0u, 3u,
                      (lv_mono_time){e.clk.ns + 1000u, e.clk.boot}, 36u, &rec);
    m6ao_check(R, "record with near deadline reaches UNKNOWN",
               err == LV_E_NOT_READY && rec.state == LV_OUTBOX_UNKNOWN &&
               rec.deadline.ns == e.clk.ns + 1000u, "err=%u", (unsigned)err);
    {
        int before = a.send_calls;
        e.clk.ns += 5000u;
        err = t_retry(&e, &rec, 37u, 0xA07000000000020Fu, M6AO_OWNER, &rres, &d);
        m6ao_check(R, "retry after deadline -> lease expired, no send",
                   err == LV_E_LEASE_EXPIRED &&
                   d.reason == LV_REASON_LEASE_EXPIRED && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_DEADLINE_EXPIRED) == 0 &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_DEADLINE_EXPIRED) != 0u &&
                   rres.record.state == LV_OUTBOX_PENDING &&
                   rres.record.pending_reason ==
                   LV_OUTBOX_PENDING_DEADLINE_EXCEEDED &&
                   (rres.record.flags & LV_OUTBOX_FLAG_DEADLINE_EXCEEDED) != 0u &&
                   a.send_calls == before,
                   "err=%u flags=%u state=%u rsn=%u sends=%d detail=%s",
                   (unsigned)err, rres.flags, rres.record.state,
                   rres.record.pending_reason, a.send_calls,
                   d.detail == NULL ? "" : d.detail);
        e.clk.ns -= 5000u;
    }

    /* 9. attempts exhausted: refused, no send */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    a.send_receipt = 0;
    err = t_send_once(&e, &a, 216u, 1u, 0u, 1u, (lv_mono_time){0, 0}, 38u, &rec);
    {
        int before = a.send_calls;
        err = t_retry(&e, &rec, 39u, 0xA070000000000211u, M6AO_OWNER, &rres, &d);
        m6ao_check(R, "retry attempts exhausted -> retry_exhausted, no send",
                   err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
                   d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_RETRY_EXHAUSTED) == 0 &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_ATTEMPTS_EXHAUSTED) != 0u &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_REPLAYED) == 0u &&
                   rres.record.state == LV_OUTBOX_UNKNOWN &&
                   a.send_calls == before,
                   "err=%u flags=%u state=%u sends=%d detail=%s", (unsigned)err,
                   rres.flags, rres.record.state, a.send_calls,
                   d.detail == NULL ? "" : d.detail);
    }

    /* 10. missing new authorization is refused */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    a.send_receipt = 0;
    err = t_send_once(&e, &a, 218u, 1u, 0u, 3u, (lv_mono_time){0, 0}, 40u, &rec);
    {
        int before = a.send_calls;
        err = t_retry(&e, &rec, 41u, 0u, M6AO_OWNER, &rres, &d);
        m6ao_check(R, "retry without new auth_ref -> not_authorized",
                   err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
                   d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_NOT_AUTHORIZED) == 0 &&
                   a.send_calls == before,
                   "err=%u detail=%s", (unsigned)err,
                   d.detail == NULL ? "" : d.detail);
    }

    /* 11. pre-send adapter unavailable -> PENDING(ADAPTER_UNAVAILABLE) with
     * send_attempted=0; retry after adapter becomes available replays. */
    {
        m6ao_adapter a3;
        lv_outbox_record r0;
        lv_outbox_record r1;
        lv_outbox_send_result sres;
        lv_outbox_send_request sr;
        lv_diag sd;
        lv_outbox_arm_request ar;
        memset(&sd, 0, sizeof(sd));
        m6ao_adapter_init(&a3, &e.clk, "test.adapter.late", 1u);
        err = t_submit(&e, &a3, 220u, 1u, 1u, 3u, (lv_mono_time){0, 0}, &r0);
        m6ao_check(R, "submit record for unregistered adapter",
                   err == LV_OK && r0.state == LV_OUTBOX_INTENT,
                   "err=%u", (unsigned)err);
        m6ao_arm_req(&e, &r0, 42u, 220u, &ar);
        memset(&r1, 0, sizeof(r1));
        err = lvmps_outbox_ops_v1()->arm(e.ob, &ar, &r1, &sd);
        m6ao_check(R, "arm record for unregistered adapter",
                   err == LV_OK && r1.state == LV_OUTBOX_ARMED,
                   "err=%u", (unsigned)err);
        memset(&sres, 0, sizeof(sres));
        sres.struct_size = (uint32_t)sizeof(sres);
        m6ao_send_req(&e, &r1, 42u, r1.send_claim_id, &sr);
        err = lvmps_outbox_ops_v1()->send(e.ob, &sr, &sres, &sd);
        m6ao_check(R, "send with missing adapter -> PENDING(ADAPTER_UNAVAILABLE)",
                   err == LV_E_NOT_READY && sd.reason == LV_REASON_NOT_READY &&
                   sd.detail != NULL &&
                   strcmp(sd.detail, LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE) == 0 &&
                   sres.record.state == LV_OUTBOX_PENDING &&
                   sres.record.pending_reason ==
                   LV_OUTBOX_PENDING_ADAPTER_UNAVAILABLE &&
                   sres.record.send_attempted == 0u &&
                   sres.record.attempts == 0u &&
                   sres.record.send_claim_id == 0u &&
                   (sres.flags & LV_OUTBOX_SEND_FLAG_ADAPTER_UNAVAILABLE) != 0u &&
                   (sres.flags & LV_OUTBOX_SEND_FLAG_PENDING) != 0u &&
                   a3.send_calls == 0,
                   "err=%u state=%u rsn=%u attempt=%u detail=%s",
                   (unsigned)err, sres.record.state,
                   sres.record.pending_reason, sres.record.send_attempted,
                   sd.detail == NULL ? "" : sd.detail);
        rec = sres.record;
        a3.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
        a3.send_receipt = 1;
        m6ao_check(R, "register late adapter",
                   m6ao_register(&e, &a3, 1, NULL) == LV_OK,
                   "late register failed");
        err = t_retry(&e, &rec, 43u, 0xA070000000000221u, M6AO_OWNER, &rres, &d);
        m6ao_check(R, "retry pre-send PENDING(ADAPTER_UNAVAILABLE) replays",
                   err == LV_OK &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_REPLAYED) != 0u &&
                   rres.record.state == LV_OUTBOX_CONFIRMED &&
                   rres.record.attempts == 1u && a3.send_calls == 1,
                   "err=%u flags=%u state=%u attempts=%u sends=%d detail=%s",
                   (unsigned)err, rres.flags, rres.record.state,
                   rres.record.attempts, a3.send_calls,
                   d.detail == NULL ? "" : d.detail);
    }

    m6ao_stop(&e);
    return m6ao_finish(R, "m6a-outbox-retry");
}

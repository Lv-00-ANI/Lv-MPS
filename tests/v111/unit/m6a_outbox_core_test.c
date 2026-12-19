/* M6a outbox unit: durable intent, idempotent submit / op conflict, single
 * send right, ACCEPTED/SENT -> query COMPLETED -> CONFIRMED, NOT_SENT replay
 * with new authorization, withdraw, record queries/stats and journal recovery
 * after close/reopen. Real /var/tmp store + real faults service + real
 * outbox ops + a test user adapter. */
#include "unit/m6a_outbox_test_util.h"

int main(void)
{
    m6ao_env e;
    m6ao_result *R;
    m6ao_adapter a;
    lv_outbox_record rec;
    lv_outbox_record rec2;
    lv_outbox_send_result sres;
    lv_outbox_query_result qres;
    lv_outbox_retry_result rres;
    lv_outbox_withdraw_request wreq;
    lv_outbox_record out;
    lv_outbox_record list[8];
    lv_outbox_stats stats;
    lv_outbox_submit_request sreq;
    lv_outbox_adapter_info info;
    lv_outbox_filter filter;
    lv_diag diag;
    lv_err err;
    uint64_t rid;
    uint64_t ev_err;

    if (!m6ao_start(&e, "core")) {
        printf("env start failed\n");
        return 2;
    }
    R = &e.res;
    m6ao_adapter_init(&a, &e.clk, "test.adapter.core", 1u);
    ev_err = m6ao_register(&e, &a, 1, &info);
    m6ao_check(R, "register builtin adapter", ev_err == LV_OK &&
               info.id_hash == a.ops.id_hash && info.builtin == 1u &&
               info.hold_id == 0u, "err=%u", (unsigned)ev_err);

    /* submit: durable intent */
    err = m6ao_submit(&e, &a, 100u, &rec);
    m6ao_check(R, "submit allowed effect -> INTENT", err == LV_OK &&
               rec.state == LV_OUTBOX_INTENT && rec.persisted == 1u &&
               rec.record_id != 0u && rec.record_generation == 1u &&
               rec.idempotent == 1u && rec.queryable == 1u &&
               rec.send_attempted == 0u && rec.send_claim_owner == 0u &&
               rec.attempts == 0u && rec.max_attempts == 3u &&
               rec.target_ref != NULL && strcmp(rec.target_ref, M6AO_TARGET) == 0 &&
               rec.payload_len == 12u && rec.payload.ptr != NULL &&
               memcmp(rec.payload.ptr, "payload:test", 12u) == 0 &&
               rec.payload_digest == lvmps_fnv1a64("payload:test", 12u) &&
               rec.required_durability == LV_AT1_ATOMIC_REPLACE &&
               rec.achieved_durability == LV_AT1_ATOMIC_REPLACE &&
               (rec.flags & LV_OUTBOX_FLAG_IDEMPOTENT) != 0u &&
               (rec.flags & LV_OUTBOX_FLAG_QUERYABLE) != 0u &&
               rec.resolution == LV_RESOLUTION_UNKNOWN,
               "err=%u state=%u persisted=%u", (unsigned)err, rec.state,
               rec.persisted);
    rid = rec.record_id;
    m6ao_check(R, "record digest non-zero", rec.record_digest != 0u, "digest 0");

    /* same op + same content is idempotent */
    memset(&diag, 0, sizeof(diag));
    m6ao_submit_init(&e, &a, &sreq, 100u);
    memset(&out, 0, sizeof(out));
    err = lvmps_outbox_ops_v1()->submit(e.ob, &sreq, &out, &diag);
    {
        lv_outbox_stats st;
        lv_diag sj;
        memset(&st, 0, sizeof(st));
        memset(&sj, 0, sizeof(sj));
        (void)lvmps_outbox_ops_v1()->stats(e.ob, &st, &sj);
        m6ao_check(R, "same op same content idempotent", err == LV_OK &&
                   out.record_id == rid && out.state == LV_OUTBOX_INTENT &&
                   st.idempotent_submits == 1u && st.submitted == 1u &&
                   diag.status == LV_OK && diag.detail != NULL &&
                   strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_IDEMPOTENT) == 0,
                   "err=%u st.idem=%llu submitted=%llu detail=%s",
                   (unsigned)err, (unsigned long long)st.idempotent_submits,
                   (unsigned long long)st.submitted,
                   diag.detail == NULL ? "" : diag.detail);
    }
    /* same op + different content is an op conflict, never overwrite */
    m6ao_submit_init(&e, &a, &sreq, 100u);
    sreq.payload.ptr = (const uint8_t *)"payload:OTHER";
    sreq.payload.len = 13u;
    memset(&out, 0, sizeof(out));
    memset(&diag, 0, sizeof(diag));
    err = lvmps_outbox_ops_v1()->submit(e.ob, &sreq, &out, &diag);
    m6ao_check(R, "same op different content conflict", err == LV_E_TYPE_MISMATCH &&
               diag.reason == LV_REASON_OUT_OF_SCOPE && diag.detail != NULL &&
               strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_OP_CONFLICT) == 0 &&
               m6ao_get(&e, rid, (lv_op_id){0, 0, 0}, &rec2) == LV_OK &&
               rec2.payload_len == 12u &&
               memcmp(rec2.payload.ptr, "payload:test", 12u) == 0,
               "err=%u rsn=%u detail=%s", (unsigned)err, (unsigned)diag.reason,
               diag.detail == NULL ? "" : diag.detail);

    /* arm claims the single send right */
    err = m6ao_arm(&e, &rec, 11u, &out);
    m6ao_check(R, "arm -> ARMED with claim", err == LV_OK &&
               out.state == LV_OUTBOX_ARMED && out.send_claim_owner == 11u &&
               out.send_claim_id != 0u && out.persisted == 1u,
               "err=%u state=%u owner=%llu claim=%llu", (unsigned)err,
               out.state, (unsigned long long)out.send_claim_owner,
               (unsigned long long)out.send_claim_id);
    rec = out;
    /* another generation cannot arm an ARMED record whose claim is held */
    {
        lv_outbox_record out2;
        lv_err err2 = m6ao_arm(&e, &rec, 12u, &out2);
        m6ao_check(R, "other generation arm on held claim -> send_claimed",
                   err2 == LV_E_OWNER_MISMATCH &&
                   e.diag.reason == LV_REASON_OWNER_MISMATCH &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_OUTBOX_DETAIL_SEND_CLAIMED) == 0 &&
                   out2.state == LV_OUTBOX_ARMED &&
                   out2.send_claim_owner == 11u &&
                   out2.send_claim_id == rec.send_claim_id,
                   "err=%u detail=%s owner=%llu", (unsigned)err2,
                   e.diag.detail == NULL ? "" : e.diag.detail,
                   (unsigned long long)out2.send_claim_owner);
    }
    /* wrong claim cannot send and does not call adapter */
    {
        lv_outbox_send_result bad;
        lv_diag sd;
        lv_outbox_send_request sr;
        memset(&sd, 0, sizeof(sd));
        m6ao_send_req(&e, &rec, 12u, rec.send_claim_id, &sr);
        memset(&bad, 0, sizeof(bad));
        bad.struct_size = (uint32_t)sizeof(bad);
        err = lvmps_outbox_ops_v1()->send(e.ob, &sr, &bad, &sd);
        m6ao_check(R, "other generation cannot send claimed record",
                   err == LV_E_OWNER_MISMATCH &&
                   sd.reason == LV_REASON_OWNER_MISMATCH && sd.detail != NULL &&
                   strcmp(sd.detail, LVMPS_OUTBOX_DETAIL_SEND_CLAIMED) == 0 &&
                   a.send_calls == 0,
                   "err=%u detail=%s calls=%d", (unsigned)err,
                   sd.detail == NULL ? "" : sd.detail, a.send_calls);
    }

    /* normal send: ACCEPTED -> SENT */
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_ACCEPTED;
    a.send_flags = 0u;
    a.send_status = LV_OK;
    a.send_receipt = 0;
    err = m6ao_send(&e, &rec, 11u, rec.send_claim_id, &sres);
    m6ao_check(R, "send ACCEPTED -> SENT (claim released)", err == LV_OK &&
               sres.record.state == LV_OUTBOX_SENT &&
               (sres.flags & LV_OUTBOX_SEND_FLAG_SENT) != 0u &&
               (sres.flags & LV_OUTBOX_SEND_FLAG_ACCEPTED) != 0u &&
               sres.record.attempts == 1u && sres.record.send_attempted == 1u &&
               sres.record.send_claim_id == 0u &&
               sres.record.send_claim_owner == 0u &&
               sres.record.external_ref != NULL &&
               strcmp(sres.record.external_ref, "ext-ref-1") == 0 &&
               a.send_calls == 1,
               "err=%u state=%u flags=%u attempts=%u", (unsigned)err,
               sres.record.state, sres.flags, sres.record.attempts);
    rec = sres.record;

    /* query COMPLETED + evidence -> CONFIRMED */
    a.query_outcome = (uint32_t)LV_OUTBOX_QUERY_COMPLETED;
    a.query_evidence = 1;
    a.query_status = LV_OK;
    a.query_flags = 0u;
    err = m6ao_query(&e, &rec, &qres);
    m6ao_check(R, "query COMPLETED+evidence -> CONFIRMED",
               err == LV_OK &&
               (qres.flags & LV_OUTBOX_QUERY_FLAG_QUERYED) != 0u &&
               (qres.flags & LV_OUTBOX_QUERY_FLAG_CONFIRMED) != 0u &&
               qres.record.state == LV_OUTBOX_CONFIRMED &&
               qres.record.resolution == LV_RESOLUTION_COMMITTED &&
               (qres.record.flags & LV_OUTBOX_FLAG_RESOLVED_BY_QUERY) != 0u &&
               (qres.record.flags & LV_OUTBOX_FLAG_EXTERNAL_EXECUTED) != 0u &&
               qres.record.pending_reason == LV_OUTBOX_PENDING_NONE &&
               qres.record.evidence.len > 0u && a.query_calls == 1,
               "err=%u state=%u flags=%u rsn=%u", (unsigned)err,
               qres.record.state, qres.flags, (unsigned)qres.diag.reason);
    rec = qres.record;

    /* terminal retry is an idempotent no-op (never sends) */
    {
        lv_outbox_retry_request rr;
        memset(&rres, 0, sizeof(rres));
        m6ao_retry_req(&e, &rec, 13u, 0xA070000000000099u, M6AO_OWNER, &rr);
        err = lvmps_outbox_ops_v1()->retry(e.ob, &rr, &rres, &e.diag);
        m6ao_check(R, "retry on CONFIRMED is ALREADY_SETTLED no-op",
                   err == LV_OK &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_ALREADY_SETTLED) != 0u &&
                   rres.record.state == LV_OUTBOX_CONFIRMED &&
                   a.send_calls == 1,
                   "err=%u flags=%u calls=%d", (unsigned)err, rres.flags,
                   a.send_calls);
    }

    /* withdraw after send is refused and leaves the record unchanged */
    memset(&wreq, 0, sizeof(wreq));
    wreq.struct_size = (uint32_t)sizeof(wreq);
    wreq.record_id = rec.record_id;
    wreq.op = rec.op;
    wreq.expected_record_generation = rec.record_generation;
    wreq.requester_id_hash = lvmps_fnv1a64(M6AO_OWNER, strlen(M6AO_OWNER));
    wreq.now = (lv_mono_time){e.clk.ns, e.clk.boot};
    wreq.required_durability = e.dur;
    memset(&out, 0, sizeof(out));
    memset(&diag, 0, sizeof(diag));
    err = lvmps_outbox_ops_v1()->withdraw(e.ob, &wreq, &out, &diag);
    m6ao_check(R, "withdraw after SENT refused", err == LV_E_NOT_READY &&
               diag.reason == LV_REASON_NOT_READY && diag.detail != NULL &&
               strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_WITHDRAW_AFTER_SEND) == 0 &&
               out.state == LV_OUTBOX_CONFIRMED,
               "err=%u detail=%s", (unsigned)err,
               diag.detail == NULL ? "" : diag.detail);

    /* withdraw before send */
    err = m6ao_submit(&e, &a, 101u, &rec2);
    m6ao_check(R, "submit second record", err == LV_OK &&
               rec2.state == LV_OUTBOX_INTENT, "err=%u", (unsigned)err);
    wreq.record_id = rec2.record_id;
    wreq.op = rec2.op;
    wreq.expected_record_generation = rec2.record_generation;
    memset(&out, 0, sizeof(out));
    err = lvmps_outbox_ops_v1()->withdraw(e.ob, &wreq, &out, &diag);
    m6ao_check(R, "withdraw INTENT -> WITHDRAWN", err == LV_OK &&
               out.state == LV_OUTBOX_WITHDRAWN && out.persisted == 1u &&
               out.send_claim_id == 0u, "err=%u state=%u", (unsigned)err,
               out.state);
    rec2 = out;
    wreq.expected_record_generation = rec2.record_generation;
    memset(&out, 0, sizeof(out));
    err = lvmps_outbox_ops_v1()->withdraw(e.ob, &wreq, &out, &diag);
    m6ao_check(R, "repeat withdraw idempotent", err == LV_OK &&
               out.state == LV_OUTBOX_WITHDRAWN && out.record_generation ==
               rec2.record_generation, "err=%u gen=%llu", (unsigned)err,
               (unsigned long long)out.record_generation);
    err = m6ao_arm(&e, &rec2, 12u, &out);
    m6ao_check(R, "arm on WITHDRAWN refused", err == LV_E_NOT_READY &&
               e.diag.detail != NULL &&
               strcmp(e.diag.detail, LVMPS_OUTBOX_DETAIL_STATE) == 0,
               "err=%u detail=%s", (unsigned)err,
               e.diag.detail == NULL ? "" : e.diag.detail);

    /* NOT_SENT (adapter NOT_CONNECTED) then idempotent replay after new auth */
    err = m6ao_submit(&e, &a, 102u, &rec2);
    m6ao_check(R, "submit third record", err == LV_OK, "err=%u", (unsigned)err);
    err = m6ao_arm(&e, &rec2, 14u, &out);
    m6ao_check(R, "arm third record", err == LV_OK &&
               out.state == LV_OUTBOX_ARMED, "err=%u", (unsigned)err);
    rec2 = out;
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_NOT_CONNECTED;
    a.send_status = LV_OK;
    a.send_receipt = 0;
    err = m6ao_send(&e, &rec2, 14u, rec2.send_claim_id, &sres);
    m6ao_check(R, "send NOT_CONNECTED -> NOT_SENT", err == LV_OK &&
               sres.record.state == LV_OUTBOX_NOT_SENT &&
               (sres.flags & LV_OUTBOX_SEND_FLAG_NOT_SENT) != 0u &&
               sres.record.persisted == 1u && a.send_calls == 2,
               "err=%u state=%u flags=%u", (unsigned)err, sres.record.state,
               sres.flags);
    rec2 = sres.record;
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 1;
    a.send_ext_ref = "ext-ref-replay";
    {
        lv_outbox_retry_request rr;
        memset(&rres, 0, sizeof(rres));
        m6ao_retry_req(&e, &rec2, 15u, 0xA0700000000000AAu, M6AO_OWNER, &rr);
        err = lvmps_outbox_ops_v1()->retry(e.ob, &rr, &rres, &e.diag);
        m6ao_check(R, "retry NOT_SENT replays with new auth -> CONFIRMED",
                   err == LV_OK &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_REPLAYED) != 0u &&
                   rres.record.state == LV_OUTBOX_CONFIRMED &&
                   rres.record.attempts == 2u &&
                   rres.record.auth_ref == 0xA0700000000000AAu &&
                   rres.record.record_generation > rec2.record_generation &&
                   a.send_calls == 3,
                   "err=%u flags=%u state=%u attempts=%u calls=%d detail=%s",
                   (unsigned)err, rres.flags, rres.record.state,
                   rres.record.attempts, a.send_calls,
                   e.diag.detail == NULL ? "" : e.diag.detail);
        rec2 = rres.record;
    }

    /* list/get/stats */
    memset(&filter, 0, sizeof(filter));
    filter.struct_size = (uint32_t)sizeof(filter);
    {
        uint32_t count = 0u;
        memset(list, 0, sizeof(list));
        err = lvmps_outbox_ops_v1()->list_records(e.ob, &filter, list, 8u,
                                                  &count, &e.diag);
        m6ao_check(R, "list_records all", err == LV_OK && count == 3u &&
                   list[0].record_id == rid &&
                   list[1].state == LV_OUTBOX_WITHDRAWN &&
                   list[2].state == LV_OUTBOX_CONFIRMED,
                   "err=%u count=%u", (unsigned)err, count);
    }
    memset(&filter, 0, sizeof(filter));
    filter.struct_size = (uint32_t)sizeof(filter);
    filter.state_mask = 1u << LV_OUTBOX_CONFIRMED;
    {
        uint32_t count = 0u;
        memset(list, 0, sizeof(list));
        err = lvmps_outbox_ops_v1()->list_records(e.ob, &filter, list, 1u,
                                                  &count, &e.diag);
        m6ao_check(R, "list_records filter/cap semantics", err == LV_E_ARENA_FULL &&
                   count == 2u && list[0].state == LV_OUTBOX_CONFIRMED,
                   "err=%u count=%u", (unsigned)err, count);
    }
    memset(&stats, 0, sizeof(stats));
    err = lvmps_outbox_ops_v1()->stats(e.ob, &stats, &e.diag);
    m6ao_check(R, "stats reflect records and counters", err == LV_OK &&
               stats.records == 3u && stats.by_state[LV_OUTBOX_CONFIRMED] == 2u &&
               stats.by_state[LV_OUTBOX_WITHDRAWN] == 1u &&
               stats.submitted == 3u && stats.armed == 2u &&
               stats.sends == 3u && stats.confirmed == 2u &&
               stats.withdrawn == 1u && stats.adapters == 1u,
               "err=%u records=%llu conf=%llu with=%llu submits=%llu sends=%llu",
               (unsigned)err, (unsigned long long)stats.records,
               (unsigned long long)stats.by_state[LV_OUTBOX_CONFIRMED],
               (unsigned long long)stats.by_state[LV_OUTBOX_WITHDRAWN],
               (unsigned long long)stats.submitted,
               (unsigned long long)stats.sends);
    err = m6ao_get(&e, 0u, m6ao_op(&e, 424242u), &out);
    m6ao_check(R, "unknown op -> outbox.unknown", err == LV_E_STALE_HANDLE &&
               e.diag.reason == LV_REASON_HANDLE_STALE && e.diag.detail != NULL &&
               strcmp(e.diag.detail, LVMPS_OUTBOX_DETAIL_UNKNOWN) == 0,
               "err=%u detail=%s", (unsigned)err,
               e.diag.detail == NULL ? "" : e.diag.detail);

    /* reopen: journal replay restores records, payloads and metadata */
    m6ao_check(R, "close/reopen store", m6ao_reopen(&e), "reopen failed");
    m6ao_check(R, "reopen restores records", m6ao_get(&e, rid, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_CONFIRMED && out.persisted == 1u &&
               out.payload_len == 12u &&
               memcmp(out.payload.ptr, "payload:test", 12u) == 0 &&
               m6ao_get(&e, rec2.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_CONFIRMED && out.attempts == 2u &&
               out.auth_ref == 0xA0700000000000AAu,
               "reopen record mismatch");
    /* same-op idempotency survives reopen */
    memset(&diag, 0, sizeof(diag));
    m6ao_submit_init(&e, &a, &sreq, 100u);
    memset(&out, 0, sizeof(out));
    err = lvmps_outbox_ops_v1()->submit(e.ob, &sreq, &out, &diag);
    m6ao_check(R, "idempotent submit survives reopen", err == LV_OK &&
               out.record_id == rid && out.state == LV_OUTBOX_CONFIRMED &&
               diag.detail != NULL &&
               strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_IDEMPOTENT) == 0,
               "err=%u id=%llu detail=%s", (unsigned)err,
               (unsigned long long)out.record_id,
               diag.detail == NULL ? "" : diag.detail);

    m6ao_stop(&e);
    return m6ao_finish(R, "m6a-outbox-core");
}

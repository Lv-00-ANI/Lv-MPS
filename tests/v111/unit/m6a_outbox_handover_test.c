/* M6a outbox unit: responsibility handover (confirmed acceptance, newer
 * control generation, old party loses write rights, old owner stays on
 * unrelated records), backfill (whole-batch validation, consistent idempotent,
 * conflict isolation without overwrite, atomic persistence) and export_pending
 * (read-only lv_pending_item export with filters/INCLUDE_UNSENT). Real store,
 * real faults service, real adapter. */
#include "unit/m6a_outbox_test_util.h"

enum { ST_INTENT = 0, ST_SENT, ST_UNKNOWN, ST_PENDING, ST_CONFIRMED,
       ST_NOT_SENT, ST_WITHDRAWN };

static lv_err mk_state(m6ao_env *e, m6ao_adapter *a, uint64_t seq,
                       uint64_t exec_gen, int st, lv_outbox_record *out)
{
    lv_outbox_record r0;
    lv_outbox_record r1;
    lv_outbox_send_result sres;
    lv_outbox_send_request sr;
    lv_outbox_arm_request ar;
    lv_outbox_query_result qres;
    lv_outbox_withdraw_request wr;
    lv_diag d;
    lv_err err;
    memset(&d, 0, sizeof(d));
    memset(out, 0, sizeof(*out));
    err = m6ao_submit(e, a, seq, &r0);
    if (err != LV_OK) {
        return err;
    }
    if (st == ST_INTENT) {
        *out = r0;
        return LV_OK;
    }
    if (st == ST_WITHDRAWN) {
        memset(&wr, 0, sizeof(wr));
        wr.struct_size = (uint32_t)sizeof(wr);
        wr.record_id = r0.record_id;
        wr.op = r0.op;
        wr.expected_record_generation = r0.record_generation;
        wr.requester_id_hash = lvmps_fnv1a64(M6AO_OWNER, strlen(M6AO_OWNER));
        wr.now = (lv_mono_time){e->clk.ns, e->clk.boot};
        wr.required_durability = e->dur;
        return lvmps_outbox_ops_v1()->withdraw(e->ob, &wr, out, &d);
    }
    m6ao_arm_req(e, &r0, exec_gen, seq, &ar);
    err = lvmps_outbox_ops_v1()->arm(e->ob, &ar, &r1, &d);
    if (err != LV_OK) {
        return err;
    }
    if (st == ST_NOT_SENT) {
        a->send_outcome = (uint32_t)LV_OUTBOX_SEND_NOT_CONNECTED;
        a->send_receipt = 0;
        a->send_status = LV_OK;
        memset(&sres, 0, sizeof(sres));
        m6ao_send_req(e, &r1, exec_gen, r1.send_claim_id, &sr);
        sres.struct_size = (uint32_t)sizeof(sres);
        err = lvmps_outbox_ops_v1()->send(e->ob, &sr, &sres, &d);
        *out = sres.record;
        return err;
    }
    if (st == ST_UNKNOWN || st == ST_PENDING) {
        a->send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
        a->send_receipt = 0;
        a->send_status = LV_OK;
        memset(&sres, 0, sizeof(sres));
        m6ao_send_req(e, &r1, exec_gen, r1.send_claim_id, &sr);
        sres.struct_size = (uint32_t)sizeof(sres);
        err = lvmps_outbox_ops_v1()->send(e->ob, &sr, &sres, &d);
        *out = sres.record;
        if (err != LV_E_NOT_READY || st == ST_UNKNOWN) {
            return err;
        }
        a->query_outcome = (uint32_t)LV_OUTBOX_QUERY_PARTIAL;
        a->query_evidence = 0;
        a->query_status = LV_OK;
        memset(&qres, 0, sizeof(qres));
        err = m6ao_query(e, out, &qres);
        *out = qres.record;
        return err;
    }
    if (st == ST_CONFIRMED) {
        a->send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
        a->send_receipt = 1;
        a->send_status = LV_OK;
    } else {
        a->send_outcome = (uint32_t)LV_OUTBOX_SEND_ACCEPTED;
        a->send_receipt = 0;
        a->send_status = LV_OK;
    }
    memset(&sres, 0, sizeof(sres));
    m6ao_send_req(e, &r1, exec_gen, r1.send_claim_id, &sr);
    sres.struct_size = (uint32_t)sizeof(sres);
    err = lvmps_outbox_ops_v1()->send(e->ob, &sr, &sres, &d);
    *out = sres.record;
    return err;
}

static void handover_init(m6ao_env *e, lv_outbox_handover_request *r,
                          lv_cell_id scope, const char *oldr, const char *newr,
                          uint64_t exec_gen, uint64_t oldctl, uint64_t newctl,
                          const char *accept)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->scope = scope;
    r->domain_id = 0u;
    r->execution_generation = exec_gen;
    r->old_responsible = oldr;
    r->new_responsible = newr;
    r->old_control_generation = oldctl;
    r->new_control_generation = newctl;
    r->ops = NULL;
    r->op_count = 0u;
    r->required_durability = e->dur;
    r->acceptance_ref = accept;
    r->now = (lv_mono_time){e->clk.ns, e->clk.boot};
}

static void backfill_entry(m6ao_env *e, const lv_outbox_record *rec,
                           uint32_t resolution, const char *source,
                           lv_outbox_backfill *b)
{
    static uint8_t evdata[16] = "backfill:ev";
    memset(b, 0, sizeof(*b));
    b->struct_size = (uint32_t)sizeof(*b);
    b->record_id = rec != NULL ? rec->record_id : 0u;
    b->op = rec != NULL ? rec->op : m6ao_op(e, 999999u);
    b->target_ref = M6AO_TARGET;
    b->expected_version = 3u;
    b->resolution = resolution;
    b->source = source;
    b->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    b->evidence.version = 1u;
    b->evidence.data = evdata;
    b->evidence.len = sizeof(evdata) - 1u;
    b->evidence.digest = lvmps_fnv1a64(evdata, sizeof(evdata) - 1u);
}

int main(void)
{
    m6ao_env e;
    m6ao_result *R;
    m6ao_adapter a;
    lv_outbox_record r_intent;
    lv_outbox_record r_sent;
    lv_outbox_record r_unknown;
    lv_outbox_record r_pending;
    lv_outbox_record r_confirmed;
    lv_outbox_record r_not_sent;
    lv_outbox_record r_withdrawn;
    lv_outbox_record out;
    lv_outbox_record b_sent;
    lv_outbox_record b_unknown;
    lv_outbox_record b_pending;
    lv_outbox_record b_confirmed;
    lv_outbox_record b_not_sent;
    lv_outbox_record b_unknown2;
    lv_outbox_record b_unknown3;
    lv_outbox_handover_request hr;
    lv_outbox_handover_result hres;
    lv_outbox_pending_filter pf;
    lv_pending_item items[8];
    lv_outbox_backfill bf[4];
    lv_outbox_backfill_result bres;
    lv_diag d;
    lv_err err;
    uint32_t count;
    uint64_t href1;

    if (!m6ao_start(&e, "handover")) {
        printf("env start failed\n");
        return 2;
    }
    R = &e.res;
    m6ao_adapter_init(&a, &e.clk, "test.adapter.handover", 1u);
    a.send_status = LV_OK;
    a.query_status = LV_OK;
    m6ao_check(R, "register adapter", m6ao_register(&e, &a, 1, NULL) == LV_OK,
               "register failed");

    /* Build records in every relevant state. */
    {
        lv_err e0 = mk_state(&e, &a, 300u, 50u, ST_INTENT, &r_intent);
        lv_err e1 = mk_state(&e, &a, 301u, 50u, ST_SENT, &r_sent);
        lv_err e2 = mk_state(&e, &a, 302u, 51u, ST_UNKNOWN, &r_unknown);
        lv_err e3 = mk_state(&e, &a, 303u, 52u, ST_PENDING, &r_pending);
        lv_err e4 = mk_state(&e, &a, 304u, 53u, ST_CONFIRMED, &r_confirmed);
        lv_err e5 = mk_state(&e, &a, 305u, 54u, ST_NOT_SENT, &r_not_sent);
        lv_err e6 = mk_state(&e, &a, 306u, 55u, ST_WITHDRAWN, &r_withdrawn);
        m6ao_check(R, "build INTENT/SENT/UNKNOWN/PENDING/CONFIRMED/NOT_SENT/WITHDRAWN",
                   e0 == LV_OK && e1 == LV_OK && e2 == LV_E_NOT_READY &&
                   e3 == LV_E_NOT_READY && e4 == LV_OK && e5 == LV_OK &&
                   e6 == LV_OK && r_sent.state == LV_OUTBOX_SENT &&
                   r_unknown.state == LV_OUTBOX_UNKNOWN &&
                   r_pending.state == LV_OUTBOX_PENDING &&
                   r_pending.pending_reason == LV_OUTBOX_PENDING_QUERY_UNRESOLVED &&
                   r_confirmed.state == LV_OUTBOX_CONFIRMED &&
                   r_not_sent.state == LV_OUTBOX_NOT_SENT &&
                   r_withdrawn.state == LV_OUTBOX_WITHDRAWN,
                   "state construction mismatch states=%u/%u/%u/%u/%u/%u/%u",
                   r_sent.state, r_unknown.state, r_pending.state,
                   r_confirmed.state, r_not_sent.state, r_withdrawn.state,
                   r_intent.state);
    }

    /* export_pending defaults: SENT/UNKNOWN/PENDING only, read-only. */
    memset(&pf, 0, sizeof(pf));
    pf.struct_size = (uint32_t)sizeof(pf);
    memset(items, 0, sizeof(items));
    memset(&d, 0, sizeof(d));
    err = lvmps_outbox_ops_v1()->export_pending(e.ob, &pf, items, 8u, &count, &d);
    m6ao_check(R, "export_pending default = SENT/UNKNOWN/PENDING",
               err == LV_OK && count == 3u &&
               items[0].op.sequence == 301u && items[1].op.sequence == 302u &&
               items[2].op.sequence == 303u &&
               items[0].action == 0u && items[0].next_responsible == NULL &&
               items[0].target_ref != NULL &&
               strcmp(items[0].target_ref, M6AO_TARGET) == 0 &&
               items[0].expected_version == 3u &&
               items[0].responsible != NULL &&
               strcmp(items[0].responsible, M6AO_OWNER) == 0 &&
               items[0].disposition_ref != NULL &&
               strncmp(items[0].disposition_ref, "disposal:", 9u) == 0 &&
               items[0].evidence.len > 0u && items[0].handover_ref == 0u &&
               items[0].block_reason == LV_REASON_UNKNOWN_OUTCOME &&
               items[2].block_reason == LV_REASON_UNKNOWN_OUTCOME,
               "err=%u count=%u", (unsigned)err, count);
    /* INCLUDE_UNSENT adds INTENT/ARMED responsibility, not NOT_SENT. */
    pf.flags = (uint32_t)LV_OUTBOX_PENDING_FILTER_FLAG_INCLUDE_UNSENT;
    memset(items, 0, sizeof(items));
    err = lvmps_outbox_ops_v1()->export_pending(e.ob, &pf, items, 8u, &count, &d);
    m6ao_check(R, "export_pending INCLUDE_UNSENT adds INTENT/ARMED only",
               err == LV_OK && count == 4u &&
               items[0].op.sequence == 300u,
               "err=%u count=%u", (unsigned)err, count);
    /* explicit mask and op/task/domain filters + cap semantics */
    memset(&pf, 0, sizeof(pf));
    pf.struct_size = (uint32_t)sizeof(pf);
    pf.state_mask = 1u << LV_OUTBOX_INTENT;
    err = lvmps_outbox_ops_v1()->export_pending(e.ob, &pf, items, 8u, &count, &d);
    m6ao_check(R, "export_pending explicit state mask",
               err == LV_OK && count == 1u && items[0].op.sequence == 300u,
               "err=%u count=%u", (unsigned)err, count);
    memset(&pf, 0, sizeof(pf));
    pf.struct_size = (uint32_t)sizeof(pf);
    pf.op = r_sent.op;
    err = lvmps_outbox_ops_v1()->export_pending(e.ob, &pf, items, 8u, &count, &d);
    m6ao_check(R, "export_pending op filter",
               err == LV_OK && count == 1u && items[0].op.sequence == 301u,
               "err=%u count=%u", (unsigned)err, count);
    memset(&pf, 0, sizeof(pf));
    pf.struct_size = (uint32_t)sizeof(pf);
    memset(items, 0, sizeof(items));
    err = lvmps_outbox_ops_v1()->export_pending(e.ob, &pf, items, 1u, &count, &d);
    m6ao_check(R, "export_pending cap semantics",
               err == LV_E_ARENA_FULL && count == 3u &&
               items[0].op.sequence == 301u,
               "err=%u count=%u", (unsigned)err, count);
    m6ao_check(R, "export_pending did not mutate states",
               m6ao_get(&e, r_sent.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_SENT, "state changed");
    /* --- handover validation / negative cases (zero change) --- */
    handover_init(&e, &hr, e.domain, M6AO_OWNER, M6AO_OWNER_NEW, 60u, 1u, 2u,
                  NULL);
    memset(&hres, 0, sizeof(hres));
    memset(&d, 0, sizeof(d));
    err = lvmps_outbox_ops_v1()->handover(e.ob, &hr, &hres, &d);
    m6ao_check(R, "handover without confirmed acceptance refused",
               err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
               d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_HANDOVER_UNCONFIRMED) == 0 &&
               hres.transferred == 0u, "err=%u detail=%s", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
    handover_init(&e, &hr, e.domain, M6AO_OWNER, M6AO_OWNER_NEW, 60u, 2u, 2u,
                  "accept:badctl");
    memset(&hres, 0, sizeof(hres));
    err = lvmps_outbox_ops_v1()->handover(e.ob, &hr, &hres, &d);
    m6ao_check(R, "handover control generation must be strictly newer",
               err == LV_E_CONSTRAINT_CHANGED && d.reason ==
               LV_REASON_CONSTRAINT_CHANGED && d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_HANDOVER_CONTROL) == 0 &&
               hres.transferred == 0u, "err=%u detail=%s", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
    {
        lv_op_id unknown = m6ao_op(&e, 888888u);
        handover_init(&e, &hr, e.domain, M6AO_OWNER, M6AO_OWNER_NEW, 60u, 1u, 2u,
                      "accept:unknownop");
        hr.ops = &unknown;
        hr.op_count = 1u;
        memset(&hres, 0, sizeof(hres));
        err = lvmps_outbox_ops_v1()->handover(e.ob, &hr, &hres, &d);
        m6ao_check(R, "handover unknown explicit op rejected whole batch",
                   err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
                   d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_HANDOVER_UNKNOWN_OP) == 0 &&
                   hres.transferred == 0u, "err=%u detail=%s", (unsigned)err,
                   d.detail == NULL ? "" : d.detail);
    }
    {
        lv_op_id settled = r_confirmed.op;
        handover_init(&e, &hr, e.domain, M6AO_OWNER, M6AO_OWNER_NEW, 60u, 1u, 2u,
                      "accept:badstate");
        hr.ops = &settled;
        hr.op_count = 1u;
        memset(&hres, 0, sizeof(hres));
        err = lvmps_outbox_ops_v1()->handover(e.ob, &hr, &hres, &d);
        m6ao_check(R, "handover on settled record refused (handover_state)",
                   err == LV_E_NOT_READY && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_HANDOVER_STATE) == 0 &&
                   hres.transferred == 0u, "err=%u detail=%s", (unsigned)err,
                   d.detail == NULL ? "" : d.detail);
    }
    {
        lv_op_id sel = r_sent.op;
        handover_init(&e, &hr, e.domain, "owner.wrong", M6AO_OWNER_NEW, 60u,
                      1u, 2u, "accept:wrongowner");
        hr.ops = &sel;
        hr.op_count = 1u;
        memset(&hres, 0, sizeof(hres));
        err = lvmps_outbox_ops_v1()->handover(e.ob, &hr, &hres, &d);
        m6ao_check(R, "handover old responsible mismatch refused",
                   err == LV_E_OWNER_MISMATCH && d.reason ==
                   LV_REASON_OWNER_MISMATCH && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_RESPONSIBILITY) == 0 &&
                   hres.transferred == 0u, "err=%u detail=%s", (unsigned)err,
                   d.detail == NULL ? "" : d.detail);
    }
    handover_init(&e, &hr, e.adapter_cell, M6AO_OWNER, M6AO_OWNER_NEW, 60u,
                  1u, 2u, "accept:empty");
    memset(&hres, 0, sizeof(hres));
    err = lvmps_outbox_ops_v1()->handover(e.ob, &hr, &hres, &d);
    m6ao_check(R, "handover empty selection refused",
               err == LV_E_NOT_READY && d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_HANDOVER_STATE) == 0 &&
               hres.transferred == 0u, "err=%u detail=%s", (unsigned)err,
               d.detail == NULL ? "" : d.detail);

    /* --- successful handover: all unresolved owner.old records in scope --- */
    handover_init(&e, &hr, e.domain, M6AO_OWNER, M6AO_OWNER_NEW, 60u, 1u, 2u,
                  "accept:handover-1");
    memset(&hres, 0, sizeof(hres));
    err = lvmps_outbox_ops_v1()->handover(e.ob, &hr, &hres, &d);
    m6ao_check(R, "handover succeeds for unresolved records",
               err == LV_OK &&
               (hres.flags & LV_OUTBOX_HANDOVER_FLAG_ACCEPTED) != 0u &&
               (hres.flags & LV_OUTBOX_HANDOVER_FLAG_OLD_LOST_WRITE) != 0u &&
               hres.transferred == 3u && hres.remaining == 0u &&
               hres.handover_ref != 0u && hres.ledger_sequence != 0u &&
               hres.evidence.len > 0u,
               "err=%u flags=%u transferred=%u remaining=%u ref=%llu detail=%s",
               (unsigned)err, hres.flags, hres.transferred, hres.remaining,
               (unsigned long long)hres.handover_ref,
               d.detail == NULL ? "" : d.detail);
    href1 = hres.handover_ref;
    m6ao_check(R, "handover updated responsibility/execution gen, kept states",
               m6ao_get(&e, r_sent.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_SENT &&
               strcmp(out.responsible, M6AO_OWNER_NEW) == 0 &&
               out.responsible_hash == lvmps_fnv1a64(M6AO_OWNER_NEW,
                                                       strlen(M6AO_OWNER_NEW)) &&
               out.handover_ref == href1 && out.execution_generation == 60u &&
               (out.flags & LV_OUTBOX_FLAG_RESPONSIBILITY_TRANSFERRED) != 0u &&
               (out.flags & LV_OUTBOX_FLAG_HANDOVER_RECORDED) != 0u &&
               m6ao_get(&e, r_unknown.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_UNKNOWN && out.handover_ref == href1 &&
               m6ao_get(&e, r_pending.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_PENDING && out.handover_ref == href1 &&
               m6ao_get(&e, r_confirmed.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.handover_ref == 0u && out.execution_generation == 7u &&
               strcmp(out.responsible, M6AO_OWNER) == 0,
               "post-handover record mismatch");

    /* refresh snapshots (handover advanced record_generation) */
    m6ao_check(R, "refresh handed-over snapshots",
               m6ao_get(&e, r_unknown.record_id, (lv_op_id){0, 0, 0}, &r_unknown) == LV_OK &&
               m6ao_get(&e, r_pending.record_id, (lv_op_id){0, 0, 0}, &r_pending) == LV_OK,
               "refresh failed");

    /* old party loses retry rights; new party with matching requester works */
    {
        lv_outbox_retry_request rr;
        lv_outbox_retry_result rres;
        int before = a.send_calls;
        memset(&rres, 0, sizeof(rres));
        memset(&d, 0, sizeof(d));
        m6ao_retry_req(&e, &r_unknown, 51u, 0xA0700000000003A1u, M6AO_OWNER, &rr);
        err = lvmps_outbox_ops_v1()->retry(e.ob, &rr, &rres, &d);
        m6ao_check(R, "old party retry after handover -> not_responsible",
                   err == LV_E_OWNER_MISMATCH && d.reason ==
                   LV_REASON_OWNER_MISMATCH && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_NOT_RESPONSIBLE) == 0 &&
                   a.send_calls == before,
                   "err=%u detail=%s sends=%d", (unsigned)err,
                   d.detail == NULL ? "" : d.detail, a.send_calls);
        m6ao_retry_req(&e, &r_unknown, 60u, 0xA0700000000003A2u, M6AO_OWNER, &rr);
        memset(&rres, 0, sizeof(rres));
        err = lvmps_outbox_ops_v1()->retry(e.ob, &rr, &rres, &d);
        m6ao_check(R, "new gen with old requester still refused",
                   err == LV_E_OWNER_MISMATCH && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_NOT_RESPONSIBLE) == 0,
                   "err=%u detail=%s", (unsigned)err,
                   d.detail == NULL ? "" : d.detail);
        a.query_outcome = (uint32_t)LV_OUTBOX_QUERY_COMPLETED;
        a.query_evidence = 1;
        m6ao_retry_req(&e, &r_unknown, 60u, 0xA0700000000003A3u,
                       M6AO_OWNER_NEW, &rr);
        memset(&rres, 0, sizeof(rres));
        err = lvmps_outbox_ops_v1()->retry(e.ob, &rr, &rres, &d);
        m6ao_check(R, "new responsible queries and resolves handed-over record",
                   err == LV_OK &&
                   (rres.flags & LV_OUTBOX_RETRY_FLAG_RESOLVED) != 0u &&
                   rres.record.state == LV_OUTBOX_CONFIRMED &&
                   rres.record.responsible != NULL &&
                   strcmp(rres.record.responsible, M6AO_OWNER_NEW) == 0,
                   "err=%u flags=%u state=%u detail=%s", (unsigned)err,
                   rres.flags, rres.record.state,
                   d.detail == NULL ? "" : d.detail);
    }
    /* export now carries new responsible + handover evidence ref */
    memset(&pf, 0, sizeof(pf));
    pf.struct_size = (uint32_t)sizeof(pf);
    memset(items, 0, sizeof(items));
    err = lvmps_outbox_ops_v1()->export_pending(e.ob, &pf, items, 8u, &count, &d);
    m6ao_check(R, "export_pending after handover shows new responsible/ref",
               err == LV_OK && count == 2u &&
               strcmp(items[0].responsible, M6AO_OWNER_NEW) == 0 &&
               items[0].handover_ref == href1 && items[1].handover_ref == href1,
               "err=%u count=%u resp=%s ref=%llu", (unsigned)err, count,
               count > 0 && items[0].responsible != NULL
                   ? items[0].responsible : "",
               (unsigned long long)(count > 0 ? items[0].handover_ref : 0u));

    /* explicit subset handover: remaining stays with old owner */
    {
        lv_op_id sel = r_pending.op;
        handover_init(&e, &hr, e.domain, M6AO_OWNER_NEW, "owner.third", 61u,
                      2u, 5u, "accept:handover-2");
        hr.ops = &sel;
        hr.op_count = 1u;
        memset(&hres, 0, sizeof(hres));
        err = lvmps_outbox_ops_v1()->handover(e.ob, &hr, &hres, &d);
        m6ao_check(R, "explicit subset handover transfers 1, remaining 1",
                   err == LV_OK && hres.transferred == 1u &&
                   hres.remaining == 1u && hres.handover_ref > href1,
                   "err=%u transferred=%u remaining=%u ref=%llu detail=%s",
                   (unsigned)err, hres.transferred, hres.remaining,
                   (unsigned long long)hres.handover_ref,
                   d.detail == NULL ? "" : d.detail);
        m6ao_check(R, "unselected record kept previous responsible",
                   m6ao_get(&e, r_sent.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
                   strcmp(out.responsible, M6AO_OWNER_NEW) == 0 &&
                   out.handover_ref == href1,
                   "unselected changed");
        m6ao_check(R, "selected record moved to owner.third",
                   m6ao_get(&e, r_pending.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
                   strcmp(out.responsible, "owner.third") == 0 &&
                   out.execution_generation == 61u &&
                   out.handover_ref == hres.handover_ref,
                   "selected mismatch");
    }

    /* --- backfill --- */
    m6ao_check(R, "build backfill records",
               mk_state(&e, &a, 320u, 70u, ST_SENT, &b_sent) == LV_OK &&
               mk_state(&e, &a, 321u, 71u, ST_UNKNOWN, &b_unknown) == LV_E_NOT_READY &&
               mk_state(&e, &a, 322u, 72u, ST_PENDING, &b_pending) == LV_E_NOT_READY &&
               mk_state(&e, &a, 323u, 73u, ST_CONFIRMED, &b_confirmed) == LV_OK &&
               mk_state(&e, &a, 324u, 74u, ST_NOT_SENT, &b_not_sent) == LV_OK &&
               mk_state(&e, &a, 325u, 75u, ST_UNKNOWN, &b_unknown2) == LV_E_NOT_READY &&
               mk_state(&e, &a, 326u, 76u, ST_UNKNOWN, &b_unknown3) == LV_E_NOT_READY,
               "backfill record construction failed");

    backfill_entry(&e, &b_sent, LV_RESOLUTION_COMMITTED, "ext.receipt.a", &bf[0]);
    backfill_entry(&e, &b_unknown, LV_RESOLUTION_ROLLED_BACK, "ext.receipt.b", &bf[1]);
    backfill_entry(&e, &b_pending, LV_RESOLUTION_COMMITTED, "ext.receipt.c", &bf[2]);
    memset(&bres, 0, sizeof(bres));
    memset(&d, 0, sizeof(d));
    err = lvmps_outbox_ops_v1()->backfill(e.ob, bf, 3u, &bres, &d);
    m6ao_check(R, "backfill applies COMMITTED/ROLLED_BACK batch",
               err == LV_OK && bres.accepted == 3u && bres.idempotent == 0u &&
               bres.conflicted == 0u &&
               m6ao_get(&e, b_sent.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_RESOLVED &&
               out.resolution == LV_RESOLUTION_COMMITTED &&
               (out.flags & LV_OUTBOX_FLAG_RESOLVED_BY_BACKFILL) != 0u &&
               out.evidence.len > 0u &&
               m6ao_get(&e, b_unknown.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_RESOLVED &&
               out.resolution == LV_RESOLUTION_ROLLED_BACK &&
               m6ao_get(&e, b_pending.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_RESOLVED &&
               out.resolution == LV_RESOLUTION_COMMITTED,
               "err=%u accepted=%u idem=%u conf=%u detail=%s", (unsigned)err,
               bres.accepted, bres.idempotent, bres.conflicted,
               d.detail == NULL ? "" : d.detail);
    /* consistent duplicates are idempotent */
    memset(&bres, 0, sizeof(bres));
    err = lvmps_outbox_ops_v1()->backfill(e.ob, bf, 3u, &bres, &d);
    m6ao_check(R, "backfill consistent duplicates idempotent",
               err == LV_OK && bres.accepted == 0u && bres.idempotent == 3u &&
               bres.conflicted == 0u,
               "err=%u accepted=%u idem=%u conf=%u", (unsigned)err,
               bres.accepted, bres.idempotent, bres.conflicted);

    /* conflict isolation + consistent record in the same batch applies */
    backfill_entry(&e, &b_confirmed, LV_RESOLUTION_ROLLED_BACK, "ext.conflict.a",
                   &bf[0]);
    backfill_entry(&e, &b_not_sent, LV_RESOLUTION_COMMITTED, "ext.conflict.b",
                   &bf[1]);
    backfill_entry(&e, &b_unknown2, LV_RESOLUTION_COMMITTED, "ext.ok.c", &bf[2]);
    memset(&bres, 0, sizeof(bres));
    err = lvmps_outbox_ops_v1()->backfill(e.ob, bf, 3u, &bres, &d);
    m6ao_check(R, "backfill conflict isolated, consistent record applied",
               err == LV_E_TYPE_MISMATCH &&
               d.reason == LV_REASON_VERSION_MISMATCH && d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_BACKFILL_CONFLICT) == 0 &&
               bres.accepted == 1u && bres.conflicted == 2u &&
               bres.idempotent == 0u &&
               bres.first_conflict_op.sequence == 323u &&
               (bres.flags & LV_OUTBOX_BACKFILL_FLAG_CONFLICT_ISOLATED) != 0u &&
               m6ao_get(&e, b_confirmed.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_CONFIRMED &&
               out.resolution == LV_RESOLUTION_COMMITTED &&
               out.conflict_isolated == 1u &&
               (out.flags & LV_OUTBOX_FLAG_CONFLICT_ISOLATED) != 0u &&
               out.pending_reason == LV_OUTBOX_PENDING_CONFLICT &&
               m6ao_get(&e, b_not_sent.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_NOT_SENT &&
               out.conflict_isolated == 1u &&
               m6ao_get(&e, b_unknown2.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
               out.state == LV_OUTBOX_RESOLVED &&
               out.resolution == LV_RESOLUTION_COMMITTED,
               "err=%u accepted=%u idem=%u conf=%u first=%llu detail=%s",
               (unsigned)err, bres.accepted, bres.idempotent, bres.conflicted,
               (unsigned long long)bres.first_conflict_op.sequence,
               d.detail == NULL ? "" : d.detail);

    /* whole-batch validation: unknown op / target mismatch / version mismatch
     * / UNKNOWN resolution -> zero change. */
    {
        lv_outbox_record before;
        lv_outbox_backfill bad[2];
        memset(&before, 0, sizeof(before));
        m6ao_get(&e, b_unknown3.record_id, (lv_op_id){0, 0, 0}, &before);
        backfill_entry(&e, &b_unknown3, LV_RESOLUTION_COMMITTED, "ext.bad.valid",
                       &bad[0]);
        backfill_entry(&e, NULL, LV_RESOLUTION_COMMITTED, "ext.bad.unknown",
                       &bad[1]);
        bad[1].op = m6ao_op(&e, 999999u);
        memset(&bres, 0, sizeof(bres));
        err = lvmps_outbox_ops_v1()->backfill(e.ob, bad, 2u, &bres, &d);
        m6ao_check(R, "backfill unknown op rejects whole batch (zero change)",
                   err == LV_E_STALE_HANDLE && d.reason ==
                   LV_REASON_HANDLE_STALE && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN) == 0 &&
                   bres.accepted == 0u && bres.conflicted == 0u &&
                   m6ao_get(&e, b_unknown3.record_id, (lv_op_id){0, 0, 0}, &out) == LV_OK &&
                   out.state == LV_OUTBOX_UNKNOWN &&
                   out.record_generation == before.record_generation,
                   "err=%u accepted=%u state=%u detail=%s", (unsigned)err,
                   bres.accepted, out.state,
                   d.detail == NULL ? "" : d.detail);
        backfill_entry(&e, &b_unknown3, LV_RESOLUTION_COMMITTED, "ext.bad.target",
                       &bad[0]);
        bad[0].target_ref = "target:wrong";
        memset(&bres, 0, sizeof(bres));
        err = lvmps_outbox_ops_v1()->backfill(e.ob, bad, 1u, &bres, &d);
        m6ao_check(R, "backfill target mismatch rejects whole batch",
                   err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
                   d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN) == 0 &&
                   bres.accepted == 0u,
                   "err=%u detail=%s", (unsigned)err,
                   d.detail == NULL ? "" : d.detail);
        backfill_entry(&e, &b_unknown3, LV_RESOLUTION_COMMITTED, "ext.bad.ver",
                       &bad[0]);
        bad[0].expected_version = 99u;
        memset(&bres, 0, sizeof(bres));
        err = lvmps_outbox_ops_v1()->backfill(e.ob, bad, 1u, &bres, &d);
        m6ao_check(R, "backfill expected_version mismatch rejects whole batch",
                   err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN) == 0 &&
                   bres.accepted == 0u, "err=%u detail=%s", (unsigned)err,
                   d.detail == NULL ? "" : d.detail);
        backfill_entry(&e, &b_unknown3, LV_RESOLUTION_UNKNOWN, "ext.bad.unknownres",
                       &bad[0]);
        memset(&bres, 0, sizeof(bres));
        err = lvmps_outbox_ops_v1()->backfill(e.ob, bad, 1u, &bres, &d);
        m6ao_check(R, "backfill UNKNOWN resolution rejected",
                   err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN) == 0 &&
                   bres.accepted == 0u, "err=%u detail=%s", (unsigned)err,
                   d.detail == NULL ? "" : d.detail);
    }

    m6ao_stop(&e);
    return m6ao_finish(R, "m6a-outbox-handover");
}

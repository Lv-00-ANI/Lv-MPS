/* M6a-P04 independent outbox probe: 9 states, blocked-not-enter, at-least-once,
 * unknown-not-completion, no-blind-retry, durable intent, SENT-before-adapter,
 * single send right, pending export, handover, query/backfill/compensation,
 * adapter failure/unavailability fail-closed. */
#include "m6a_fixture.h"
#include "m6a_model.h"
#include "m6a_probe_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define P4_ADAPTER_ID "probe.adapter.outbox"
#define P4_ADAPTER_VER 3u

typedef struct RGH4 { int holds; int releases; uint64_t next_id; } RGH4;
static lv_err rg4_hold(void *ctx, const lv_retire_hold *spec, lv_retire_hold *out,
                       lv_diag *diag) {
    RGH4 *r = (RGH4 *)ctx;
    (void)diag;
    if (spec == NULL || out == NULL || spec->target.kind == 0u || spec->count == 0u) {
        return LV_E_INTERNAL;
    }
    r->holds++;
    r->next_id++;
    out->struct_size = (uint32_t)sizeof(*out);
    out->hold_id = r->next_id;
    return LV_OK;
}
static lv_err rg4_release(void *ctx, uint64_t hold_id, lv_diag *diag) {
    RGH4 *r = (RGH4 *)ctx;
    (void)hold_id; (void)diag;
    r->releases++;
    return LV_OK;
}

typedef struct AD4 {
    const lv_outbox_ops *ops;
    lv_outbox *ob;
    lv_mono_time *now;
    int send_calls;
    int query_calls;
    int comp_calls;
    uint32_t send_outcome;
    uint32_t send_flags;
    uint32_t query_outcome;
    uint32_t query_flags;
    uint32_t comp_outcome;
    uint32_t comp_flags;
    int send_return_error;
    uint32_t observed_state_in_send;
    int observed_state_ok;
    uint32_t observed_persisted;
    uint64_t advance_ns;
    int reentrant_send;
    int reentrant_rejected;
    int query_requests;
} AD4;

static const uint8_t k_receipt[4] = {'R', 'C', 'P', 'T'};
static const uint8_t k_query_ev[4] = {'Q', 'E', 'V', '1'};
static const uint8_t k_comp_ev[4] = {'C', 'E', 'V', '1'};

static void ev_set(lv_evidence *ev, const uint8_t *data, size_t len) {
    memset(ev, 0, sizeof(*ev));
    ev->kind = (uint32_t)LV_EVIDENCE_POLICY;
    ev->version = 1u;
    ev->data = data;
    ev->len = len;
    ev->digest = m6a_fnv1a64(data, len);
}

static lv_err ad4_send(void *ctx, const lv_outbox_adapter_send_request *req,
                       lv_outbox_adapter_send_result *out) {
    AD4 *a = (AD4 *)ctx;
    a->send_calls++;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (a->ops != NULL && a->ob != NULL) {
        lv_outbox_record r;
        lv_diag rd;
        memset(&r, 0, sizeof(r));
        memset(&rd, 0, sizeof(rd));
        if (a->ops->get_record(a->ob, req->outbox_record_id, req->op, &r, &rd) == LV_OK) {
            a->observed_state_ok = 1;
            a->observed_state_in_send = r.state;
            a->observed_persisted = r.persisted;
        }
    }
    if (a->reentrant_send != 0) {
        lv_outbox_arm_request rq;
        lv_outbox_record rr;
        lv_diag rd;
        memset(&rq, 0, sizeof(rq));
        memset(&rr, 0, sizeof(rr));
        memset(&rd, 0, sizeof(rd));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.record_id = req->outbox_record_id;
        rq.op = req->op;
        rq.execution_generation = req->execution_generation + 1u;
        rq.now = *a->now;
        rq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        if (a->ops->arm(a->ob, &rq, &rr, &rd) != LV_OK) a->reentrant_rejected = 1;
    }
    if (a->advance_ns != 0u && a->now != NULL) a->now->ns += a->advance_ns;
    out->outcome = a->send_outcome;
    out->flags = a->send_flags;
    if (a->send_return_error != 0) {
        out->status = LV_E_NOT_READY;
        out->reason = LV_REASON_UNKNOWN_OUTCOME;
        return LV_E_NOT_READY;
    }
    out->status = LV_OK;
    if ((a->send_flags & (uint32_t)LV_OUTBOX_SEND_RESULT_FLAG_RECEIPT_VERIFIED) != 0u) {
        ev_set(&out->receipt, k_receipt, sizeof(k_receipt));
    }
    if ((a->send_flags & (uint32_t)LV_OUTBOX_SEND_RESULT_FLAG_EXTERNAL_REF) != 0u) {
        out->external_ref = "ext-ref-1";
    }
    return LV_OK;
}

static lv_err ad4_query(void *ctx, const lv_outbox_adapter_query_request *req,
                        lv_outbox_adapter_query_result *out) {
    AD4 *a = (AD4 *)ctx;
    (void)req;
    a->query_calls++;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->status = LV_OK;
    out->outcome = a->query_outcome;
    out->flags = a->query_flags;
    if ((a->query_flags & (uint32_t)LV_OUTBOX_QUERY_RESULT_FLAG_EVIDENCE) != 0u) {
        ev_set(&out->evidence, k_query_ev, sizeof(k_query_ev));
    }
    out->source = "probe.adapter.query";
    out->external_ref = "ext-query-ref";
    return LV_OK;
}

static lv_err ad4_comp(void *ctx, const lv_outbox_adapter_compensate_request *req,
                       lv_outbox_adapter_compensate_result *out) {
    AD4 *a = (AD4 *)ctx;
    (void)req;
    a->comp_calls++;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->status = LV_OK;
    out->outcome = a->comp_outcome;
    out->flags = a->comp_flags;
    if ((a->comp_flags & (uint32_t)LV_OUTBOX_COMPENSATE_RESULT_FLAG_VERIFIED) != 0u) {
        ev_set(&out->evidence, k_comp_ev, sizeof(k_comp_ev));
    }
    return LV_OK;
}

static void fill_op4(lv_op_id *o, uint64_t seq) { *o = m6a_op(seq); }

static lv_err o4_arm(m6a_fx *fx, const lv_outbox_record *rec, uint64_t exec_gen,
                     lv_outbox_record *out, lv_diag *diag) {
    const lv_outbox_ops *oo = lvmps_outbox_ops_v1();
    lv_outbox_arm_request q;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.record_id = rec->record_id;
    q.op = rec->op;
    q.execution_generation = exec_gen;
    q.now = fx->now;
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(out, 0, sizeof(*out));
    return oo->arm(fx->outbox, &q, out, diag);
}

static lv_err o4_send(m6a_fx *fx, const lv_outbox_record *rec, uint64_t claim_id,
                      lv_outbox_send_result *out, lv_diag *diag) {
    const lv_outbox_ops *oo = lvmps_outbox_ops_v1();
    lv_outbox_send_request q;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.record_id = rec->record_id;
    q.op = rec->op;
    q.execution_generation = rec->send_claim_owner;
    q.send_claim_id = claim_id;
    q.now = fx->now;
    q.budget_steps = 16u;
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(out, 0, sizeof(*out));
    return oo->send(fx->outbox, &q, out, diag);
}

static lv_err o4_query(m6a_fx *fx, const lv_outbox_record *rec, lv_outbox_query_result *out,
                       lv_diag *diag) {
    const lv_outbox_ops *oo = lvmps_outbox_ops_v1();
    lv_outbox_query_request q;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.record_id = rec->record_id;
    q.op = rec->op;
    q.requester_id_hash = m6a_fnv1a64("alice", 5u);
    q.now = fx->now;
    q.budget_steps = 16u;
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(out, 0, sizeof(*out));
    return oo->query(fx->outbox, &q, out, diag);
}

static lv_err o4_retry(m6a_fx *fx, const lv_outbox_record *rec, uint64_t exec_gen,
                       uint64_t auth_ref, uint64_t requester_hash, lv_outbox_retry_result *out,
                       lv_diag *diag) {
    const lv_outbox_ops *oo = lvmps_outbox_ops_v1();
    lv_outbox_retry_request q;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.record_id = rec->record_id;
    q.op = rec->op;
    q.execution_generation = exec_gen;
    q.auth_ref = auth_ref;
    q.requester_id_hash = requester_hash;
    q.now = fx->now;
    q.budget_steps = 16u;
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(out, 0, sizeof(*out));
    return oo->retry(fx->outbox, &q, out, diag);
}

static lv_err o4_comp(m6a_fx *fx, const lv_outbox_record *rec, uint64_t exec_gen,
                      uint64_t requester_hash, lv_outbox_compensate_result *out, lv_diag *diag) {
    const lv_outbox_ops *oo = lvmps_outbox_ops_v1();
    lv_outbox_compensate_request q;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.record_id = rec->record_id;
    q.op = rec->op;
    q.execution_generation = exec_gen;
    q.auth_ref = 8800u;
    q.requester_id_hash = requester_hash;
    q.now = fx->now;
    q.budget_steps = 16u;
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(out, 0, sizeof(*out));
    return oo->compensate(fx->outbox, &q, out, diag);
}

static lv_err o4_withdraw(m6a_fx *fx, const lv_outbox_record *rec, uint64_t requester_hash,
                          lv_outbox_record *out, lv_diag *diag) {
    const lv_outbox_ops *oo = lvmps_outbox_ops_v1();
    lv_outbox_withdraw_request q;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.record_id = rec->record_id;
    q.op = rec->op;
    q.requester_id_hash = requester_hash;
    q.now = fx->now;
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(out, 0, sizeof(*out));
    return oo->withdraw(fx->outbox, &q, out, diag);
}

static int o4_fact_category_seen(m6a_fx *fx, uint32_t category) {
    uint32_t n = 0u;
    lv_fault_fact f;
    lv_diag d;
    if (lvmps_faults_ops_v1()->count_facts(fx->faults, &n) != LV_OK) return 0;
    for (uint32_t i = 0; i < n; i++) {
        memset(&f, 0, sizeof(f));
        memset(&d, 0, sizeof(d));
        if (lvmps_faults_ops_v1()->get_fact(fx->faults, i, &f, &d) == LV_OK &&
            (f.category & category) != 0u) return 1;
    }
    return 0;
}

static void o4_fill(m6a_fx *fx, lv_outbox_submit_request *q, uint64_t seq, int idem, int queryable,
                     const char *payload) {
    memset(q, 0, sizeof(*q));
    q->struct_size = (uint32_t)sizeof(*q);
    fill_op4(&q->op, seq);
    q->contribution_id = 9000u + seq;
    q->domain = m6a_cell(1u, 500u, 1u);
    q->instance = m6a_cell(1u, 501u, 1u);
    q->execution_generation = 9u;
    q->target_ref = "ext.target";
    q->target_generation = 2u;
    q->expected_version = 5u;
    q->payload.ptr = (const uint8_t *)payload;
    q->payload.len = payload != NULL ? strlen(payload) : 0u;
    q->payload_codec = 1u;
    q->input_version = 1u;
    if (idem != 0) { q->idempotency_scope = "idem.scope"; q->dedup_key = "dedup.key"; }
    q->idempotent = idem != 0 ? 1u : 0u;
    q->queryable = queryable != 0 ? 1u : 0u;
    q->auth_ref = 7000u + seq;
    q->responsible = "alice";
    q->adapter_id = P4_ADAPTER_ID;
    q->adapter_id_hash = m6a_fnv1a64(P4_ADAPTER_ID, strlen(P4_ADAPTER_ID));
    q->adapter_version = P4_ADAPTER_VER;
    q->max_attempts = 3u;
    q->now = fx->now;
    q->required_durability = (uint32_t)LV_AT2_MULTI_FILE;
}

static lv_err o4_submit_g(m6a_fx *fx, uint64_t seq, uint32_t flags, int idem, int queryable,
                          const char *payload, uint64_t auth_ref, uint64_t contribution_id,
                          uint64_t fault_id, uint32_t durability, lv_outbox_record *out,
                          lv_diag *diag) {
    const lv_outbox_ops *oo = lvmps_outbox_ops_v1();
    lv_outbox_submit_request q;
    o4_fill(fx, &q, seq, idem, queryable, payload);
    q.flags = flags;
    q.auth_ref = auth_ref;
    q.contribution_id = contribution_id;
    q.fault_id = fault_id;
    q.required_durability = durability;
    memset(out, 0, sizeof(*out));
    return oo->submit(fx->outbox, &q, out, diag);
}

static lv_err o4_submit_ok(m6a_fx *fx, uint64_t seq, int idem, int queryable, const char *payload,
                           lv_outbox_record *out, lv_diag *diag) {
    return o4_submit_g(fx, seq, (uint32_t)LV_OUTBOX_SUBMIT_FLAG_ALLOWED_EFFECT, idem, queryable,
                       payload, 7000u + seq, 9000u + seq, 0u, (uint32_t)LV_AT2_MULTI_FILE, out, diag);
}

static lv_err o4_arm_send(m6a_fx *fx, lv_outbox_record *rec, lv_outbox_record *armed,
                          lv_outbox_send_result *sr, lv_diag *diag) {
    lv_err e = o4_arm(fx, rec, 9u, armed, diag);
    if (e != LV_OK) return e;
    return o4_send(fx, armed, armed->send_claim_id, sr, diag);
}

static void o4_backfill_one(lv_outbox_backfill *b, const lv_outbox_record *rec, uint32_t resolution,
                            const char *source) {
    static const uint8_t ev[4] = {'B', 'F', 'E', 'V'};
    memset(b, 0, sizeof(*b));
    b->struct_size = (uint32_t)sizeof(*b);
    b->record_id = rec != NULL ? rec->record_id : 0u;
    if (rec != NULL) b->op = rec->op;
    b->target_ref = "ext.target";
    b->expected_version = 5u;
    b->resolution = resolution;
    b->source = source;
    b->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    b->evidence.version = 1u;
    b->evidence.data = ev;
    b->evidence.len = sizeof(ev);
    b->evidence.digest = m6a_fnv1a64(ev, sizeof(ev));
}

int main(void) {
    m6a_ctx ctx;
    m6a_fx fx;
    const lv_outbox_ops *oo = lvmps_outbox_ops_v1();
    const lv_faults_ops *fo = lvmps_faults_ops_v1();
    lv_err err;
    lv_diag diag;
    RGH4 rgh;
    lv_retire_guard_ops rgops;
    AD4 ad;
    lv_outbox_adapter_ops aops;
    lv_outbox_adapter_reg areg;
    lv_outbox_adapter_info ainfo;
    lv_outbox_record ra, rb, rb2, rc, rc2, rc4, rd1, rd2, rd3, rd4, rd5;
    lv_outbox_record rg1, rg2, rh, rj, rk, rl, rm, rx;
    lv_outbox_send_result sres;
    lv_outbox_retry_result rtry;
    lv_outbox_query_result qres;
    lv_outbox_compensate_result cres;
    lv_outbox_stats st;
    lv_outbox_pending_filter pf;
    lv_pending_item items[32];
    uint32_t count = 0u;
    uint64_t adhash;
    lv_cell_id adcell;
    uint64_t stats_records;
    int sends_before;

    m6a_init(&ctx, "M6a-P04", getenv("M6A_BACKEND") != NULL ? getenv("M6A_BACKEND") : "real-abi");
    if (oo == NULL || oo->open == NULL || fo == NULL || fo->open == NULL) {
        m6a_blocked(&ctx, "outbox.ops.available", "ops symbol missing");
        return m6a_finish(&ctx);
    }
    if (m6a_fx_init(&fx, "p04") != 0) {
        m6a_blocked(&ctx, "fixture.init", "init failed");
        return m6a_finish(&ctx);
    }
    err = m6a_store_open(&fx, (uint32_t)LV_AT3_REPO_COMMIT);
    if (err != LV_OK) {
        m6a_blocked(&ctx, "fixture.store", "store open failed err=%u", (unsigned)err);
        m6a_fx_destroy(&fx);
        return m6a_finish(&ctx);
    }
    if (m6a_faults_open(&fx, 1, 128u, 1024u, 64u, 8u, 2u, (uint32_t)LV_AT2_MULTI_FILE) != LV_OK) {
        m6a_blocked(&ctx, "fixture.faults", "faults open failed");
        m6a_fx_destroy(&fx);
        return m6a_finish(&ctx);
    }
    memset(&rgh, 0, sizeof(rgh));
    memset(&rgops, 0, sizeof(rgops));
    rgops.api_version = LVMPS_RETIRE_API_VERSION;
    rgops.struct_size = (uint32_t)sizeof(rgops);
    rgops.ctx = &rgh;
    rgops.hold = rg4_hold;
    rgops.release = rg4_release;
    {
        lv_outbox_config ocfg;
        lv_diag od;
        memset(&ocfg, 0, sizeof(ocfg));
        memset(&od, 0, sizeof(od));
        ocfg.struct_size = (uint32_t)sizeof(ocfg);
        ocfg.arena = fx.arena;
        ocfg.store = lvmps_store_ops_v1();
        ocfg.store_handle = fx.store;
        ocfg.faults = fo;
        ocfg.faults_handle = fx.faults;
        ocfg.retire = &rgops;
        ocfg.writer_id = UINT64_C(0x6f7574626f78);
        ocfg.max_records = 64u;
        ocfg.max_adapters = 8u;
        ocfg.default_required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        ocfg.clock = m6a_fx_clock;
        ocfg.clock_ctx = &fx;
        err = oo->open(oo->ctx, &ocfg, &fx.outbox, &od);
        if (err != LV_OK) {
            m6a_blocked(&ctx, "fixture.outbox", "outbox open failed err=%u", (unsigned)err);
            m6a_fx_destroy(&fx);
            return m6a_finish(&ctx);
        }
    }
    memset(&ad, 0, sizeof(ad));
    ad.ops = oo;
    ad.ob = fx.outbox;
    ad.now = &fx.now;
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    ad.query_outcome = (uint32_t)LV_OUTBOX_QUERY_EVIDENCE_UNAVAILABLE;
    ad.comp_outcome = (uint32_t)LV_OUTBOX_COMPENSATE_UNKNOWN;
    adhash = m6a_fnv1a64(P4_ADAPTER_ID, strlen(P4_ADAPTER_ID));
    adcell = m6a_cell(1u, 200u, 1u);
    memset(&aops, 0, sizeof(aops));
    aops.api_version = LVMPS_OUTBOX_ADAPTER_API_VERSION;
    aops.struct_size = (uint32_t)sizeof(aops);
    aops.path_class = (uint32_t)LV_DISPOSAL_SLOW;
    aops.version = P4_ADAPTER_VER;
    aops.caps = (uint32_t)(LV_OUTBOX_ADAPTER_CAP_SEND | LV_OUTBOX_ADAPTER_CAP_QUERY |
                           LV_OUTBOX_ADAPTER_CAP_COMPENSATE |
                           LV_OUTBOX_ADAPTER_CAP_IDEMPOTENT_SCOPE |
                           LV_OUTBOX_ADAPTER_CAP_DEDUP_KEY |
                           LV_OUTBOX_ADAPTER_CAP_RECEIPT_EVIDENCE |
                           LV_OUTBOX_ADAPTER_CAP_EXTERNAL_REF);
    aops.id = P4_ADAPTER_ID;
    aops.id_hash = adhash;
    aops.ctx = &ad;
    aops.send = ad4_send;
    aops.query = ad4_query;
    aops.compensate = ad4_comp;
    memset(&areg, 0, sizeof(areg));
    areg.struct_size = (uint32_t)sizeof(areg);
    areg.load_id = UINT64_C(0x1c04);
    areg.cell = adcell;
    areg.ops = &aops;
    memset(&diag, 0, sizeof(diag));
    err = oo->register_adapter(fx.outbox, &areg, &ainfo, &diag);
    m6a_check(&ctx, "outbox.register_adapter_hold",
              err == LV_OK && ainfo.id_hash == adhash && ainfo.version == P4_ADAPTER_VER &&
                  ainfo.hold_id != 0u && rgh.holds == 1 && ainfo.builtin == 0u,
              "err=%u hash=%llu hold=%llu holds=%d detail=%s", (unsigned)err,
              (unsigned long long)ainfo.id_hash, (unsigned long long)ainfo.hold_id, rgh.holds,
              diag.detail != NULL ? diag.detail : "NULL");

    /* ---- submit rejections: blocked attempts never enter outbox ---- */
    (void)oo->stats(fx.outbox, &st, &diag);
    stats_records = st.records;
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_g(&fx, 1u, (uint32_t)(LV_OUTBOX_SUBMIT_FLAG_ALLOWED_EFFECT |
                                           LV_OUTBOX_SUBMIT_FLAG_BLOCKED_ATTEMPT),
                      0, 0, "blocked", 777u, 9001u, 0u, (uint32_t)LV_AT2_MULTI_FILE, &ra, &diag);
    { lv_diag sd; memset(&sd, 0, sizeof(sd)); (void)oo->stats(fx.outbox, &st, &sd); }
    m6a_check(&ctx, "outbox.blocked_attempt_rejected_zero_record",
              err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
                  diag.detail != NULL && strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_BLOCKED_NOT_ALLOWED) == 0 &&
                  st.records == stats_records && ra.record_id == 0u,
              "err=%u detail=%s records=%llu->%llu", (unsigned)err,
              diag.detail != NULL ? diag.detail : "NULL", (unsigned long long)stats_records,
              (unsigned long long)st.records);
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_g(&fx, 2u, 0u, 0, 0, "noflag", 777u, 9002u, 0u,
                      (uint32_t)LV_AT2_MULTI_FILE, &ra, &diag);
    m6a_check(&ctx, "outbox.submit_without_allowed_reference_rejected",
              err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
                  strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_NOT_ALLOWED) == 0,
              "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_g(&fx, 3u, (uint32_t)LV_OUTBOX_SUBMIT_FLAG_ALLOWED_EFFECT, 0, 0,
                      "noauth", 0u, 9003u, 0u, (uint32_t)LV_AT2_MULTI_FILE, &ra, &diag);
    m6a_check(&ctx, "outbox.submit_without_auth_ref_rejected",
              err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
                  strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_NOT_AUTHORIZED) == 0,
              "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_g(&fx, 4u, (uint32_t)LV_OUTBOX_SUBMIT_FLAG_ALLOWED_EFFECT, 0, 0,
                      "at3", 777u, 9004u, 0u, (uint32_t)LV_AT3_REPO_COMMIT, &ra, &diag);
    m6a_check(&ctx, "outbox.submit_durability_above_at2_rejected",
              err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_MISSING_COVERAGE &&
                  diag.detail != NULL && strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_DURABILITY) == 0,
              "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_g(&fx, 5u, (uint32_t)LV_OUTBOX_SUBMIT_FLAG_FAULT_REPORT, 0, 0,
                      "faultreport", 777u, 0u, 0u, (uint32_t)LV_AT2_MULTI_FILE, &ra, &diag);
    m6a_check(&ctx, "outbox.fault_report_requires_fault_id",
              err != LV_OK && ra.record_id == 0u,
              "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    {
        lv_fault_fact ff;
        memset(&ff, 0, sizeof(ff));
        memset(&diag, 0, sizeof(diag));
        err = m6a_emit_fault(&fx, (uint32_t)LV_FAULT_CAT_CONSTRAINT, (uint32_t)LV_FAULT_PHASE_BLOCKED,
                             (uint32_t)LV_MODE_RESTRICTED, m6a_cell(1u, 700u, 1u),
                             m6a_cell(1u, 701u, 1u), &ff);
        if (err == LV_OK) {
            err = o4_submit_g(&fx, 6u, (uint32_t)LV_OUTBOX_SUBMIT_FLAG_FAULT_REPORT, 0, 0,
                              "faultreport", 777u, 0u, ff.fault_id,
                              (uint32_t)LV_AT2_MULTI_FILE, &ra, &diag);
            m6a_check(&ctx, "outbox.fault_report_allowed_with_fault_and_auth",
                      err == LV_OK && ra.state == (uint32_t)LV_OUTBOX_INTENT &&
                          ra.fault_id == ff.fault_id && ra.contribution_id == 0u &&
                          ra.persisted == 1u,
                      "err=%u state=%u fault=%llu detail=%s", (unsigned)err, ra.state,
                      (unsigned long long)ra.fault_id, diag.detail != NULL ? diag.detail : "NULL");
            memset(&diag, 0, sizeof(diag));
            err = o4_withdraw(&fx, &ra, m6a_fnv1a64("alice", 5u), &rx, &diag);
            m6a_check(&ctx, "outbox.fault_report_intent_withdrawn",
                      err == LV_OK && rx.state == (uint32_t)LV_OUTBOX_WITHDRAWN,
                      "err=%u state=%u", (unsigned)err, rx.state);
        } else {
            m6a_blocked(&ctx, "outbox.fault_report_allowed_with_fault_and_auth", "emit failed");
        }
    }

    /* ---- A: normal allowed external effect -> INTENT -> ARMED -> SENT -> CONFIRMED -> RESOLVED ---- */
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 10u, 1, 0, "payload-A", &ra, &diag);
    m6a_check(&ctx, "outbox.submit_intent_persisted",
              err == LV_OK && ra.state == (uint32_t)LV_OUTBOX_INTENT && ra.persisted == 1u &&
                  ra.record_id != 0u && ra.op.sequence == 10u && ra.idempotent == 1u &&
                  ra.queryable == 0u && ra.auth_ref == 7010u && ra.responsible_hash == m6a_fnv1a64("alice", 5u) &&
                  ra.payload_len == 9u && ra.payload_digest == m6a_fnv1a64("payload-A", 9u) &&
                  ra.adapter_id_hash == adhash && ra.adapter_version == P4_ADAPTER_VER &&
                  ra.record_digest != 0u && ra.record_generation == 1u && ra.attempts == 0u &&
                  ra.payload.ptr != NULL && memcmp(ra.payload.ptr, "payload-A", 9u) == 0,
              "err=%u state=%u persisted=%u cid=%llu payload_digest=%llu gen=%llu", (unsigned)err,
              ra.state, ra.persisted, (unsigned long long)ra.record_id,
              (unsigned long long)ra.payload_digest, (unsigned long long)ra.record_generation);
    {
        lv_outbox_record dup;
        memset(&dup, 0, sizeof(dup));
        memset(&diag, 0, sizeof(diag));
        err = o4_submit_ok(&fx, 10u, 1, 0, "payload-A", &dup, &diag);
        m6a_check(&ctx, "outbox.submit_same_op_same_content_idempotent",
                  err == LV_OK && dup.record_id == ra.record_id && dup.op.sequence == 10u,
                  "err=%u rid=%llu want=%llu", (unsigned)err, (unsigned long long)dup.record_id,
                  (unsigned long long)ra.record_id);
    }
    {
        lv_outbox_record bad;
        memset(&bad, 0, sizeof(bad));
        memset(&diag, 0, sizeof(diag));
        err = o4_submit_ok(&fx, 10u, 1, 0, "payload-DIFF", &bad, &diag);
        m6a_check(&ctx, "outbox.submit_same_op_diff_content_conflict",
                  err != LV_OK && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_OP_CONFLICT) == 0 &&
                      bad.record_id == 0u,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    memset(&diag, 0, sizeof(diag));
    err = o4_arm(&fx, &ra, 9u, &ra, &diag);
    m6a_check(&ctx, "outbox.arm_claims_single_send_right",
              err == LV_OK && ra.state == (uint32_t)LV_OUTBOX_ARMED && ra.send_claim_owner == 9u &&
                  ra.send_claim_id != 0u && ra.record_generation == 2u && ra.persisted == 1u,
              "err=%u state=%u owner=%llu claim=%llu gen=%llu detail=%s", (unsigned)err, ra.state,
              (unsigned long long)ra.send_claim_owner, (unsigned long long)ra.send_claim_id,
              (unsigned long long)ra.record_generation, diag.detail != NULL ? diag.detail : "NULL");
    {
        lv_outbox_record other;
        memset(&other, 0, sizeof(other));
        memset(&diag, 0, sizeof(diag));
        err = o4_arm(&fx, &ra, 10u, &other, &diag);
        m6a_check(&ctx, "outbox.second_execution_cannot_arm_while_claimed",
                  m6a_expect(err, &diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                             LVMPS_OUTBOX_DETAIL_SEND_CLAIMED),
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        lv_outbox_send_result bad;
        sends_before = ad.send_calls;
        memset(&bad, 0, sizeof(bad));
        memset(&diag, 0, sizeof(diag));
        err = o4_send(&fx, &ra, ra.send_claim_id + 1000u, &bad, &diag);
        m6a_check(&ctx, "outbox.send_with_wrong_claim_rejected_no_adapter_call",
                  err != LV_OK && ad.send_calls == sends_before,
                  "err=%u detail=%s calls=%d->%d", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", sends_before, ad.send_calls);
    }
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    ad.send_flags = (uint32_t)(LV_OUTBOX_SEND_RESULT_FLAG_RECEIPT_VERIFIED |
                               LV_OUTBOX_SEND_RESULT_FLAG_EXTERNAL_REF);
    ad.observed_state_ok = 0;
    ad.observed_state_in_send = 0u;
    ad.observed_persisted = 0u;
    sends_before = ad.send_calls;
    memset(&sres, 0, sizeof(sres));
    memset(&diag, 0, sizeof(diag));
    err = o4_send(&fx, &ra, ra.send_claim_id, &sres, &diag);
    m6a_check(&ctx, "outbox.send_confirmed_with_verified_receipt",
              err == LV_OK && ad.send_calls == sends_before + 1 &&
                  sres.record.state == (uint32_t)LV_OUTBOX_CONFIRMED &&
                  (sres.flags & (uint32_t)LV_OUTBOX_SEND_FLAG_CONFIRMED) != 0u &&
                  sres.adapter_outcome == (uint32_t)LV_OUTBOX_SEND_EXECUTED &&
                  sres.record.attempts == 1u && sres.record.receipt.len == 4u &&
                  sres.record.external_ref != NULL && strcmp(sres.record.external_ref, "ext-ref-1") == 0 &&
                  (sres.record.flags & (uint32_t)LV_OUTBOX_FLAG_RECEIPT_VERIFIED) != 0u,
              "err=%u state=%u flags=%x adapter_outcome=%u receipt_len=%zu ext=%s detail=%s",
              (unsigned)err, sres.record.state, sres.flags, sres.adapter_outcome,
              sres.record.receipt.len,
              sres.record.external_ref != NULL ? sres.record.external_ref : "NULL",
              diag.detail != NULL ? diag.detail : "NULL");
    m6a_check(&ctx, "outbox.sent_persisted_before_adapter_callback",
              ad.observed_state_ok == 1 && ad.observed_state_in_send == (uint32_t)LV_OUTBOX_SENT &&
                  ad.observed_persisted == 1u,
              "seen=%d state=%u persisted=%u", ad.observed_state_ok, ad.observed_state_in_send,
              ad.observed_persisted);
    {
        lv_outbox_record got;
        memset(&got, 0, sizeof(got));
        memset(&diag, 0, sizeof(diag));
        err = oo->get_record(fx.outbox, ra.record_id, ra.op, &got, &diag);
        m6a_check(&ctx, "outbox.confirmed_record_readback",
                  err == LV_OK && got.state == (uint32_t)LV_OUTBOX_CONFIRMED &&
                      got.send_attempted == 1u && got.attempts == 1u && got.persisted == 1u,
                  "err=%u state=%u attempted=%u attempts=%u persisted=%u", (unsigned)err, got.state,
                  got.send_attempted, got.attempts, got.persisted);
    }
    {
        sends_before = ad.send_calls;
        memset(&rtry, 0, sizeof(rtry));
        memset(&diag, 0, sizeof(diag));
        err = o4_retry(&fx, &sres.record, 11u, 9900u, 0u, &rtry, &diag);
        m6a_check(&ctx, "outbox.retry_terminal_already_settled_no_send",
                  ad.send_calls == sends_before && rtry.record.state == (uint32_t)LV_OUTBOX_CONFIRMED &&
                      (rtry.flags & (uint32_t)LV_OUTBOX_RETRY_FLAG_ALREADY_SETTLED) != 0u,
                  "calls=%d->%d state=%u flags=%x err=%u", sends_before, ad.send_calls,
                  rtry.record.state, rtry.flags, (unsigned)err);
    }
    ad.comp_outcome = (uint32_t)LV_OUTBOX_COMPENSATE_COMPENSATED;
    ad.comp_flags = (uint32_t)LV_OUTBOX_COMPENSATE_RESULT_FLAG_VERIFIED;
    memset(&cres, 0, sizeof(cres));
    memset(&diag, 0, sizeof(diag));
    err = o4_comp(&fx, &sres.record, 11u, m6a_fnv1a64("alice", 5u), &cres, &diag);
    m6a_check(&ctx, "outbox.compensate_verified_resolved_rolled_back",
              err == LV_OK && ad.comp_calls == 1 &&
                  (cres.flags & (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_COMPENSATED) != 0u &&
                  cres.record.state == (uint32_t)LV_OUTBOX_RESOLVED &&
                  cres.record.resolution == (uint32_t)LV_RESOLUTION_ROLLED_BACK &&
                  (cres.record.flags & (uint32_t)LV_OUTBOX_FLAG_RESOLVED_BY_COMPENSATION) != 0u &&
                  cres.record.state != (uint32_t)LV_OUTBOX_WITHDRAWN,
              "err=%u state=%u resolution=%u flags=%x detail=%s", (unsigned)err,
              cres.record.state, cres.record.resolution, cres.record.flags,
              diag.detail != NULL ? diag.detail : "NULL");

    /* ---- B: UNKNOWN never completion; no blind retry; backfill COMMITTED/ROLLED_BACK ---- */
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 20u, 0, 0, "payload-B", &rb, &diag);
    if (err != LV_OK || o4_arm(&fx, &rb, 9u, &rb, &diag) != LV_OK) {
        m6a_check(&ctx, "outbox.unknown_setup", false, "submit/arm failed");
    }
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    ad.send_flags = 0u;
    sends_before = ad.send_calls;
    memset(&sres, 0, sizeof(sres));
    memset(&diag, 0, sizeof(diag));
    err = o4_send(&fx, &rb, rb.send_claim_id, &sres, &diag);
    m6a_check(&ctx, "outbox.unknown_not_confirmed",
              err == LV_E_NOT_READY && ad.send_calls == sends_before + 1 &&
                  sres.record.state == (uint32_t)LV_OUTBOX_UNKNOWN &&
                  (sres.flags & (uint32_t)LV_OUTBOX_SEND_FLAG_UNKNOWN) != 0u &&
                  sres.record.state != (uint32_t)LV_OUTBOX_CONFIRMED &&
                  sres.record.state != (uint32_t)LV_OUTBOX_RESOLVED &&
                  sres.record.persisted == 1u &&
                  sres.record.pending_reason == (uint32_t)LV_OUTBOX_PENDING_EXTERNAL_UNKNOWN,
              "err=%u state=%u flags=%x persisted=%u reason=%u detail=%s", (unsigned)err,
              sres.record.state, sres.flags, sres.record.persisted, sres.record.pending_reason,
              diag.detail != NULL ? diag.detail : "NULL");
    rb = sres.record;
    {
        sends_before = ad.send_calls;
        memset(&rtry, 0, sizeof(rtry));
        memset(&diag, 0, sizeof(diag));
        err = o4_retry(&fx, &rb, 11u, 9901u, m6a_fnv1a64("alice", 5u), &rtry, &diag);
        m6a_check(&ctx, "outbox.unknown_nonidempotent_unqueryable_no_blind_retry",
                  err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_BLIND_RETRY) == 0 &&
                      ad.send_calls == sends_before &&
                      (rtry.flags & (uint32_t)LV_OUTBOX_RETRY_FLAG_REFUSED) != 0u,
                  "err=%u detail=%s calls=%d->%d", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", sends_before, ad.send_calls);
    }
    {
        memset(&qres, 0, sizeof(qres));
        memset(&diag, 0, sizeof(diag));
        err = o4_query(&fx, &rb, &qres, &diag);
        m6a_check(&ctx, "outbox.query_unavailable_is_not_not_happened",
                  err == LV_E_NOT_READY && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_QUERY_UNAVAILABLE) == 0 &&
                      (qres.record.state == (uint32_t)LV_OUTBOX_UNKNOWN ||
                       qres.record.state == (uint32_t)LV_OUTBOX_PENDING) &&
                      qres.record.state != (uint32_t)LV_OUTBOX_NOT_SENT,
                  "err=%u detail=%s state=%u", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", qres.record.state);
    }
    {
        lv_outbox_backfill bl[2];
        lv_outbox_backfill_result brr;
        memset(&brr, 0, sizeof(brr));
        o4_backfill_one(&bl[0], &rb, (uint32_t)LV_RESOLUTION_COMMITTED, "ext.source.b");
        o4_backfill_one(&bl[1], NULL, (uint32_t)LV_RESOLUTION_COMMITTED, "ext.source.b2");
        bl[1].op = m6a_op(9999u);
        memset(&diag, 0, sizeof(diag));
        err = oo->backfill(fx.outbox, bl, 2u, &brr, &diag);
        memset(&qres.record, 0, sizeof(qres.record));
        (void)oo->get_record(fx.outbox, rb.record_id, rb.op, &qres.record, &diag);
        m6a_check(&ctx, "outbox.backfill_batch_invalid_zero_change",
                  err != LV_OK && (qres.record.state == (uint32_t)LV_OUTBOX_UNKNOWN ||
                                   qres.record.state == (uint32_t)LV_OUTBOX_PENDING) &&
                      qres.record.resolution == (uint32_t)LV_RESOLUTION_UNKNOWN,
                  "err=%u state=%u resolution=%u detail=%s", (unsigned)err, qres.record.state,
                  qres.record.resolution, diag.detail != NULL ? diag.detail : "NULL");
        memset(&brr, 0, sizeof(brr));
        memset(&diag, 0, sizeof(diag));
        err = oo->backfill(fx.outbox, bl, 1u, &brr, &diag);
        memset(&qres.record, 0, sizeof(qres.record));
        memset(&diag, 0, sizeof(diag));
        (void)oo->get_record(fx.outbox, rb.record_id, rb.op, &qres.record, &diag);
        m6a_check(&ctx, "outbox.backfill_committed_resolved",
                  err == LV_OK && brr.accepted >= 1u &&
                      qres.record.state == (uint32_t)LV_OUTBOX_RESOLVED &&
                      qres.record.resolution == (uint32_t)LV_RESOLUTION_COMMITTED &&
                      (qres.record.flags & (uint32_t)LV_OUTBOX_FLAG_RESOLVED_BY_BACKFILL) != 0u,
                  "err=%u state=%u resolution=%u flags=%x detail=%s", (unsigned)err,
                  qres.record.state, qres.record.resolution, qres.record.flags,
                  diag.detail != NULL ? diag.detail : "NULL");
    }
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 21u, 0, 0, "payload-B2", &rb2, &diag);
    (void)o4_arm_send(&fx, &rb2, &rb2, &sres, &diag);
    {
        lv_outbox_backfill bl;
        lv_outbox_backfill_result brr;
        o4_backfill_one(&bl, &rb2, (uint32_t)LV_RESOLUTION_ROLLED_BACK, "ext.source.b2");
        memset(&brr, 0, sizeof(brr));
        memset(&diag, 0, sizeof(diag));
        err = oo->backfill(fx.outbox, &bl, 1u, &brr, &diag);
        memset(&qres.record, 0, sizeof(qres.record));
        memset(&diag, 0, sizeof(diag));
        (void)oo->get_record(fx.outbox, rb2.record_id, rb2.op, &qres.record, &diag);
        m6a_check(&ctx, "outbox.backfill_rolled_back_happened_and_compensated",
                  err == LV_OK && qres.record.state == (uint32_t)LV_OUTBOX_RESOLVED &&
                      qres.record.resolution == (uint32_t)LV_RESOLUTION_ROLLED_BACK,
                  "err=%u state=%u resolution=%u", (unsigned)err, qres.record.state,
                  qres.record.resolution);
    }

    /* ---- C: queryable idempotent: query first, evidence decides ---- */
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 30u, 1, 1, "payload-C", &rc, &diag);
    if (o4_arm_send(&fx, &rc, &rc, &sres, &diag) != LV_E_NOT_READY) {
        m6a_check(&ctx, "outbox.queryable_unknown_setup", false, "expected unknown send");
    }
    rc = sres.record;
    ad.query_outcome = (uint32_t)LV_OUTBOX_QUERY_COMPLETED;
    ad.query_flags = (uint32_t)LV_OUTBOX_QUERY_RESULT_FLAG_EVIDENCE;
    sends_before = ad.send_calls;
    memset(&qres, 0, sizeof(qres));
    memset(&diag, 0, sizeof(diag));
    err = o4_query(&fx, &rc, &qres, &diag);
    m6a_check(&ctx, "outbox.query_completed_evidence_confirms_no_send",
              err == LV_OK && qres.record.state == (uint32_t)LV_OUTBOX_CONFIRMED &&
                  (qres.flags & (uint32_t)LV_OUTBOX_QUERY_FLAG_CONFIRMED) != 0u &&
                  qres.outcome == (uint32_t)LV_OUTBOX_QUERY_COMPLETED &&
                  ad.send_calls == sends_before && ad.query_calls >= 1,
              "err=%u state=%u flags=%x outcome=%u sends=%d->%d detail=%s", (unsigned)err,
              qres.record.state, qres.flags, qres.outcome, sends_before, ad.send_calls,
              diag.detail != NULL ? diag.detail : "NULL");
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 31u, 1, 1, "payload-C2", &rc2, &diag);
    (void)o4_arm_send(&fx, &rc2, &rc2, &sres, &diag);
    rc2 = sres.record;
    ad.query_outcome = (uint32_t)LV_OUTBOX_QUERY_EVIDENCE_UNAVAILABLE;
    ad.query_flags = 0u;
    memset(&qres, 0, sizeof(qres));
    memset(&diag, 0, sizeof(diag));
    err = o4_query(&fx, &rc2, &qres, &diag);
    m6a_check(&ctx, "outbox.query_timeout_unresolved_not_not_happened",
              err == LV_E_NOT_READY && diag.detail != NULL &&
                  strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_QUERY_UNRESOLVED) == 0 &&
                  (qres.record.state == (uint32_t)LV_OUTBOX_UNKNOWN ||
                   qres.record.state == (uint32_t)LV_OUTBOX_PENDING) &&
                  qres.record.state != (uint32_t)LV_OUTBOX_NOT_SENT,
              "err=%u detail=%s state=%u", (unsigned)err,
              diag.detail != NULL ? diag.detail : "NULL", qres.record.state);
    ad.query_outcome = (uint32_t)LV_OUTBOX_QUERY_NOT_HAPPENED;
    ad.query_flags = (uint32_t)LV_OUTBOX_QUERY_RESULT_FLAG_EVIDENCE;
    memset(&qres, 0, sizeof(qres));
    memset(&diag, 0, sizeof(diag));
    err = o4_query(&fx, &rc2, &qres, &diag);
    m6a_check(&ctx, "outbox.query_not_happened_with_evidence_not_sent",
              err == LV_OK && qres.record.state == (uint32_t)LV_OUTBOX_NOT_SENT &&
                  (qres.flags & (uint32_t)LV_OUTBOX_QUERY_FLAG_PROVEN_NOT_HAPPENED) != 0u &&
                  (qres.record.flags & (uint32_t)LV_OUTBOX_FLAG_QUERY_PROVEN_NOT_HAPPENED) != 0u,
              "err=%u state=%u flags=%x recflags=%x", (unsigned)err, qres.record.state,
              qres.flags, qres.record.flags);
    rc2 = qres.record;
    {
        sends_before = ad.send_calls;
        memset(&rtry, 0, sizeof(rtry));
        memset(&diag, 0, sizeof(diag));
        err = o4_retry(&fx, &rc2, 12u, 0u, m6a_fnv1a64("alice", 5u), &rtry, &diag);
        m6a_check(&ctx, "outbox.retry_requires_new_authorization",
                  err != LV_OK && ad.send_calls == sends_before,
                  "err=%u detail=%s calls=%d->%d", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", sends_before, ad.send_calls);
    }
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    ad.send_flags = (uint32_t)(LV_OUTBOX_SEND_RESULT_FLAG_RECEIPT_VERIFIED |
                               LV_OUTBOX_SEND_RESULT_FLAG_EXTERNAL_REF);
    ad.query_outcome = (uint32_t)LV_OUTBOX_QUERY_NOT_HAPPENED;
    ad.query_flags = (uint32_t)LV_OUTBOX_QUERY_RESULT_FLAG_EVIDENCE;
    sends_before = ad.send_calls;
    memset(&rtry, 0, sizeof(rtry));
    memset(&diag, 0, sizeof(diag));
    err = o4_retry(&fx, &rc2, 12u, 9902u, m6a_fnv1a64("alice", 5u), &rtry, &diag);
    m6a_check(&ctx, "outbox.retry_queryable_idempotent_query_then_replay_with_new_auth",
              err == LV_OK && (rtry.flags & (uint32_t)LV_OUTBOX_RETRY_FLAG_REPLAYED) != 0u &&
                  ad.send_calls == sends_before + 1 &&
                  rtry.record.state == (uint32_t)LV_OUTBOX_CONFIRMED &&
                  rtry.adapter_outcome == (uint32_t)LV_OUTBOX_SEND_EXECUTED,
              "err=%u flags=%x sends=%d->%d state=%u adapter=%u detail=%s", (unsigned)err,
              rtry.flags, sends_before, ad.send_calls, rtry.record.state, rtry.adapter_outcome,
              diag.detail != NULL ? diag.detail : "NULL");

    /* ---- C4: not queryable + idempotent: replay only within scope+dedup and NEW auth ---- */
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 33u, 1, 0, "payload-C4", &rc4, &diag);
    (void)o4_arm(&fx, &rc4, 9u, &rc4, &diag);
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_NOT_SENT;
    ad.send_flags = 0u;
    memset(&sres, 0, sizeof(sres));
    memset(&diag, 0, sizeof(diag));
    err = o4_send(&fx, &rc4, rc4.send_claim_id, &sres, &diag);
    m6a_check(&ctx, "outbox.send_not_sent_known_no_effect",
              err == LV_OK && sres.record.state == (uint32_t)LV_OUTBOX_NOT_SENT &&
                  sres.record.state != (uint32_t)LV_OUTBOX_CONFIRMED,
              "err=%u state=%u flags=%x detail=%s", (unsigned)err, sres.record.state,
              sres.flags, diag.detail != NULL ? diag.detail : "NULL");
    rc4 = sres.record;
    {
        sends_before = ad.send_calls;
        memset(&rtry, 0, sizeof(rtry));
        memset(&diag, 0, sizeof(diag));
        err = o4_retry(&fx, &rc4, 13u, 0u, m6a_fnv1a64("alice", 5u), &rtry, &diag);
        m6a_check(&ctx, "outbox.idempotent_retry_without_auth_rejected",
                  err != LV_OK && ad.send_calls == sends_before,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    ad.send_flags = (uint32_t)(LV_OUTBOX_SEND_RESULT_FLAG_RECEIPT_VERIFIED |
                               LV_OUTBOX_SEND_RESULT_FLAG_EXTERNAL_REF);
    sends_before = ad.send_calls;
    memset(&rtry, 0, sizeof(rtry));
    memset(&diag, 0, sizeof(diag));
    err = o4_retry(&fx, &rc4, 13u, 9903u, m6a_fnv1a64("alice", 5u), &rtry, &diag);
    m6a_check(&ctx, "outbox.idempotent_replay_within_scope_new_auth",
              err == LV_OK && (rtry.flags & (uint32_t)LV_OUTBOX_RETRY_FLAG_REPLAYED) != 0u &&
                  ad.send_calls == sends_before + 1 &&
                  rtry.record.state == (uint32_t)LV_OUTBOX_CONFIRMED,
              "err=%u flags=%x sends=%d->%d state=%u detail=%s", (unsigned)err, rtry.flags,
              sends_before, ad.send_calls, rtry.record.state,
              diag.detail != NULL ? diag.detail : "NULL");

    /* ---- D: adapter failures fail closed; no silent drop ---- */
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 40u, 0, 0, "payload-D1", &rd1, &diag);
    (void)o4_arm(&fx, &rd1, 9u, &rd1, &diag);
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_FAILED;
    ad.send_flags = 0u;
    memset(&sres, 0, sizeof(sres));
    memset(&diag, 0, sizeof(diag));
    err = o4_send(&fx, &rd1, rd1.send_claim_id, &sres, &diag);
    m6a_check(&ctx, "outbox.send_failed_without_guarantee_is_unknown",
              err == LV_E_NOT_READY && sres.record.state == (uint32_t)LV_OUTBOX_UNKNOWN &&
                  sres.record.state != (uint32_t)LV_OUTBOX_NOT_SENT &&
                  sres.record.state != (uint32_t)LV_OUTBOX_CONFIRMED,
              "err=%u state=%u flags=%x detail=%s", (unsigned)err, sres.record.state,
              sres.flags, diag.detail != NULL ? diag.detail : "NULL");
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 41u, 0, 0, "payload-D2", &rd2, &diag);
    (void)o4_arm(&fx, &rd2, 9u, &rd2, &diag);
    ad.send_flags = (uint32_t)LV_OUTBOX_SEND_RESULT_FLAG_NO_EFFECT_GUARANTEED;
    memset(&sres, 0, sizeof(sres));
    memset(&diag, 0, sizeof(diag));
    err = o4_send(&fx, &rd2, rd2.send_claim_id, &sres, &diag);
    m6a_check(&ctx, "outbox.send_failed_no_effect_guaranteed_not_sent",
              err == LV_OK && sres.record.state == (uint32_t)LV_OUTBOX_NOT_SENT,
              "err=%u state=%u detail=%s", (unsigned)err, sres.record.state,
              diag.detail != NULL ? diag.detail : "NULL");
    {
        lv_outbox_record w;
        memset(&w, 0, sizeof(w));
        memset(&diag, 0, sizeof(diag));
        err = o4_withdraw(&fx, &sres.record, m6a_fnv1a64("alice", 5u), &w, &diag);
        m6a_check(&ctx, "outbox.withdraw_not_sent_terminal",
                  err == LV_OK && w.state == (uint32_t)LV_OUTBOX_WITHDRAWN,
                  "err=%u state=%u detail=%s", (unsigned)err, w.state,
                  diag.detail != NULL ? diag.detail : "NULL");
    }
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 42u, 0, 0, "payload-D3", &rd3, &diag);
    (void)o4_arm(&fx, &rd3, 9u, &rd3, &diag);
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_NOT_CONNECTED;
    ad.send_flags = 0u;
    memset(&sres, 0, sizeof(sres));
    memset(&diag, 0, sizeof(diag));
    err = o4_send(&fx, &rd3, rd3.send_claim_id, &sres, &diag);
    m6a_check(&ctx, "outbox.send_not_connected_known_not_sent",
              err == LV_OK && sres.record.state == (uint32_t)LV_OUTBOX_NOT_SENT,
              "err=%u state=%u detail=%s", (unsigned)err, sres.record.state,
              diag.detail != NULL ? diag.detail : "NULL");
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 43u, 0, 0, "payload-D4", &rd4, &diag);
    (void)o4_arm(&fx, &rd4, 9u, &rd4, &diag);
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    ad.send_flags = 0u;
    memset(&sres, 0, sizeof(sres));
    memset(&diag, 0, sizeof(diag));
    err = o4_send(&fx, &rd4, rd4.send_claim_id, &sres, &diag);
    m6a_check(&ctx, "outbox.executed_without_verified_receipt_not_confirmed",
              err == LV_OK && sres.record.state == (uint32_t)LV_OUTBOX_SENT &&
                  sres.record.state != (uint32_t)LV_OUTBOX_CONFIRMED &&
                  sres.record.state != (uint32_t)LV_OUTBOX_RESOLVED &&
                  (sres.record.flags & (uint32_t)LV_OUTBOX_FLAG_EXTERNAL_EXECUTED) != 0u,
              "err=%u state=%u flags=%x detail=%s", (unsigned)err, sres.record.state,
              sres.record.flags, diag.detail != NULL ? diag.detail : "NULL");
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 44u, 0, 0, "payload-D5", &rd5, &diag);
    (void)o4_arm(&fx, &rd5, 9u, &rd5, &diag);
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    ad.send_flags = 0u;
    ad.send_return_error = 1;
    memset(&sres, 0, sizeof(sres));
    memset(&diag, 0, sizeof(diag));
    err = o4_send(&fx, &rd5, rd5.send_claim_id, &sres, &diag);
    ad.send_return_error = 0;
    m6a_check(&ctx, "outbox.adapter_error_keeps_unknown_not_dropped",
              err != LV_OK && sres.record.state == (uint32_t)LV_OUTBOX_UNKNOWN &&
                  sres.record.state != (uint32_t)LV_OUTBOX_CONFIRMED,
              "err=%u state=%u detail=%s", (unsigned)err, sres.record.state,
              diag.detail != NULL ? diag.detail : "NULL");

    /* ---- E: withdraw / arm / send state rules ---- */
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 50u, 0, 0, "payload-E1", &rg1, &diag);
    memset(&diag, 0, sizeof(diag));
    err = o4_withdraw(&fx, &rg1, m6a_fnv1a64("alice", 5u), &rx, &diag);
    m6a_check(&ctx, "outbox.withdraw_intent_terminal",
              err == LV_OK && rx.state == (uint32_t)LV_OUTBOX_WITHDRAWN, "err=%u state=%u",
              (unsigned)err, rx.state);
    memset(&diag, 0, sizeof(diag));
    err = o4_arm(&fx, &rx, 9u, &rx, &diag);
    m6a_check(&ctx, "outbox.arm_after_withdrawn_rejected", err != LV_OK,
              "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 51u, 0, 0, "payload-E2", &rg2, &diag);
    (void)o4_arm(&fx, &rg2, 9u, &rg2, &diag);
    memset(&diag, 0, sizeof(diag));
    err = o4_withdraw(&fx, &rg2, m6a_fnv1a64("alice", 5u), &rx, &diag);
    m6a_check(&ctx, "outbox.withdraw_armed_terminal",
              err == LV_OK && rx.state == (uint32_t)LV_OUTBOX_WITHDRAWN, "err=%u state=%u",
              (unsigned)err, rx.state);
    {
        lv_outbox_send_result sr;
        sends_before = ad.send_calls;
        memset(&sr, 0, sizeof(sr));
        memset(&diag, 0, sizeof(diag));
        err = o4_send(&fx, &rg1, 0u, &sr, &diag);
        m6a_check(&ctx, "outbox.send_from_intent_rejected_no_adapter_call",
                  err != LV_OK && ad.send_calls == sends_before,
                  "err=%u detail=%s calls=%d->%d", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", sends_before, ad.send_calls);
    }
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 52u, 0, 0, "payload-E3", &rh, &diag);
    (void)o4_arm(&fx, &rh, 9u, &rh, &diag);
    {
        lv_outbox_send_request sq;
        lv_outbox_send_result sr;
        sends_before = ad.send_calls;
        memset(&sq, 0, sizeof(sq));
        memset(&sr, 0, sizeof(sr));
        sq.struct_size = (uint32_t)sizeof(sq);
        sq.record_id = rh.record_id;
        sq.op = rh.op;
        sq.execution_generation = rh.send_claim_owner;
        sq.send_claim_id = rh.send_claim_id;
        sq.now = fx.now;
        sq.deadline = fx.now;
        sq.budget_steps = 16u;
        sq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&diag, 0, sizeof(diag));
        err = oo->send(fx.outbox, &sq, &sr, &diag);
        m6a_check(&ctx, "outbox.send_deadline_expired_no_adapter_call",
                  err == LV_E_LEASE_EXPIRED && diag.reason == LV_REASON_LEASE_EXPIRED &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_DEADLINE_EXPIRED) == 0 &&
                      ad.send_calls == sends_before,
                  "err=%u detail=%s calls=%d->%d", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", sends_before, ad.send_calls);
    }
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 53u, 0, 0, "payload-E4", &rj, &diag);
    (void)o4_arm_send(&fx, &rj, &rj, &sres, &diag);
    {
        lv_outbox_record w;
        memset(&w, 0, sizeof(w));
        memset(&diag, 0, sizeof(diag));
        err = o4_withdraw(&fx, &sres.record, m6a_fnv1a64("alice", 5u), &w, &diag);
        m6a_check(&ctx, "outbox.withdraw_after_send_rejected_state_unchanged",
                  err == LV_E_NOT_READY && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_WITHDRAW_AFTER_SEND) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }

    /* ---- F: single send right held during callback; reentrant arm rejected ---- */
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 60u, 0, 0, "payload-F", &rk, &diag);
    (void)o4_arm(&fx, &rk, 9u, &rk, &diag);
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    ad.send_flags = (uint32_t)(LV_OUTBOX_SEND_RESULT_FLAG_RECEIPT_VERIFIED |
                               LV_OUTBOX_SEND_RESULT_FLAG_EXTERNAL_REF);
    ad.reentrant_send = 1;
    ad.reentrant_rejected = 0;
    memset(&sres, 0, sizeof(sres));
    memset(&diag, 0, sizeof(diag));
    err = o4_send(&fx, &rk, rk.send_claim_id, &sres, &diag);
    ad.reentrant_send = 0;
    m6a_check(&ctx, "outbox.single_send_right_blocks_other_generation_inside_callback",
              ad.reentrant_rejected == 1 && err == LV_OK &&
                  sres.record.state == (uint32_t)LV_OUTBOX_CONFIRMED,
              "rejected=%d err=%u state=%u detail=%s", ad.reentrant_rejected, (unsigned)err,
              sres.record.state, diag.detail != NULL ? diag.detail : "NULL");

    /* ---- G: handover: confirmation, control generation, old party loses rights ---- */
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 70u, 0, 0, "payload-G", &rl, &diag);
    ad.send_outcome = (uint32_t)LV_OUTBOX_SEND_UNKNOWN;
    ad.send_flags = 0u;
    (void)o4_arm_send(&fx, &rl, &rl, &sres, &diag);
    if (sres.record.state != (uint32_t)LV_OUTBOX_UNKNOWN) {
        m6a_check(&ctx, "outbox.handover_setup_unknown", false, "state=%u", sres.record.state);
    }
    rl = sres.record;
    {
        lv_outbox_handover_request hq;
        lv_outbox_handover_result hr;
        memset(&hq, 0, sizeof(hq));
        hq.struct_size = (uint32_t)sizeof(hq);
        hq.scope = m6a_cell(1u, 500u, 1u);
        hq.execution_generation = 9u;
        hq.old_responsible = "alice";
        hq.new_responsible = "bob";
        hq.old_control_generation = 1u;
        hq.new_control_generation = 2u;
        hq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        hq.now = fx.now;
        memset(&hr, 0, sizeof(hr));
        memset(&diag, 0, sizeof(diag));
        err = oo->handover(fx.outbox, &hq, &hr, &diag);
        m6a_check(&ctx, "outbox.handover_requires_confirmed_acceptance",
                  err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_HANDOVER_UNCONFIRMED) == 0 &&
                      hr.transferred == 0u,
                  "err=%u detail=%s transferred=%u", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", hr.transferred);
        hq.acceptance_ref = "accept.bob";
        hq.old_control_generation = 2u;
        hq.new_control_generation = 2u;
        memset(&hr, 0, sizeof(hr));
        memset(&diag, 0, sizeof(diag));
        err = oo->handover(fx.outbox, &hq, &hr, &diag);
        m6a_check(&ctx, "outbox.handover_requires_newer_control_generation",
                  err == LV_E_CONSTRAINT_CHANGED && diag.reason == LV_REASON_CONSTRAINT_CHANGED &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_HANDOVER_CONTROL) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        hq.old_control_generation = 1u;
        hq.new_control_generation = 2u;
        memset(&hr, 0, sizeof(hr));
        memset(&diag, 0, sizeof(diag));
        err = oo->handover(fx.outbox, &hq, &hr, &diag);
        m6a_check(&ctx, "outbox.handover_transfers_pending_with_takeover_evidence",
                  err == LV_OK && hr.transferred >= 1u && hr.handover_ref != 0u &&
                      (hr.flags & (uint32_t)LV_OUTBOX_HANDOVER_FLAG_ACCEPTED) != 0u &&
                      (hr.flags & (uint32_t)LV_OUTBOX_HANDOVER_FLAG_OLD_LOST_WRITE) != 0u,
                  "err=%u transferred=%u ref=%llu flags=%x detail=%s", (unsigned)err,
                  hr.transferred, (unsigned long long)hr.handover_ref, hr.flags,
                  diag.detail != NULL ? diag.detail : "NULL");
        {
            lv_outbox_record got;
            memset(&got, 0, sizeof(got));
            memset(&diag, 0, sizeof(diag));
            (void)oo->get_record(fx.outbox, rl.record_id, rl.op, &got, &diag);
            m6a_check(&ctx, "outbox.handover_record_responsible_and_evidence",
                      got.responsible != NULL && strcmp(got.responsible, "bob") == 0 &&
                          got.handover_ref == hr.handover_ref &&
                          (got.flags & (uint32_t)LV_OUTBOX_FLAG_RESPONSIBILITY_TRANSFERRED) != 0u &&
                          got.state == (uint32_t)LV_OUTBOX_UNKNOWN,
                      "resp=%s handover=%llu want=%llu flags=%x state=%u",
                      got.responsible != NULL ? got.responsible : "NULL",
                      (unsigned long long)got.handover_ref, (unsigned long long)hr.handover_ref,
                      got.flags, got.state);
            {
                sends_before = ad.send_calls;
                memset(&rtry, 0, sizeof(rtry));
                memset(&diag, 0, sizeof(diag));
                err = o4_retry(&fx, &got, 9u, 9910u, m6a_fnv1a64("alice", 5u), &rtry, &diag);
                m6a_check(&ctx, "outbox.handover_old_party_loses_retry_right",
                          m6a_expect(err, &diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                                     LVMPS_OUTBOX_DETAIL_NOT_RESPONSIBLE) &&
                              ad.send_calls == sends_before,
                          "err=%u detail=%s", (unsigned)err,
                          diag.detail != NULL ? diag.detail : "NULL");
                memset(&rtry, 0, sizeof(rtry));
                memset(&diag, 0, sizeof(diag));
                err = o4_retry(&fx, &got, 9u, 9911u, m6a_fnv1a64("bob", 3u), &rtry, &diag);
                m6a_check(&ctx, "outbox.handover_new_party_bound_by_retry_policy",
                          err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
                              strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_BLIND_RETRY) == 0 &&
                              ad.send_calls == sends_before,
                          "err=%u detail=%s", (unsigned)err,
                          diag.detail != NULL ? diag.detail : "NULL");
            }
        }
    }

    /* ---- H: adapter unavailable -> no completion, fault fact emitted, record kept ---- */
    memset(&diag, 0, sizeof(diag));
    err = o4_submit_ok(&fx, 80u, 0, 0, "payload-H", &rm, &diag);
    (void)o4_arm(&fx, &rm, 9u, &rm, &diag);
    {
        int rel0 = rgh.releases;
        memset(&diag, 0, sizeof(diag));
        err = oo->unregister_adapter(fx.outbox, adhash, P4_ADAPTER_VER, &diag);
        m6a_check(&ctx, "outbox.unregister_adapter_releases_hold",
                  err == LV_OK && rgh.releases == rel0 + 1,
                  "err=%u releases=%d->%d", (unsigned)err, rel0, rgh.releases);
    }
    {
        sends_before = ad.send_calls;
        memset(&sres, 0, sizeof(sres));
        memset(&diag, 0, sizeof(diag));
        err = o4_send(&fx, &rm, rm.send_claim_id, &sres, &diag);
        m6a_check(&ctx, "outbox.adapter_unavailable_not_completed_record_kept",
                  err == LV_E_NOT_READY && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE) == 0 &&
                      (sres.flags & (uint32_t)LV_OUTBOX_SEND_FLAG_ADAPTER_UNAVAILABLE) != 0u &&
                      sres.record.state != (uint32_t)LV_OUTBOX_CONFIRMED &&
                      sres.record.state != (uint32_t)LV_OUTBOX_RESOLVED &&
                      ad.send_calls == sends_before,
                  "err=%u detail=%s state=%u flags=%x", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", sres.record.state, sres.flags);
        m6a_check(&ctx, "outbox.adapter_unavailable_emits_fault_fact",
                  o4_fact_category_seen(&fx, (uint32_t)LV_FAULT_CAT_OUTBOX_UNAVAILABLE),
                  "OUTBOX_UNAVAILABLE fact not found");
    }

    /* ---- I: pending export never marks done; unresolved only ---- */
    memset(&pf, 0, sizeof(pf));
    memset(items, 0, sizeof(items));
    pf.struct_size = (uint32_t)sizeof(pf);
    count = 0u;
    memset(&diag, 0, sizeof(diag));
    err = oo->export_pending(fx.outbox, &pf, items, 32u, &count, &diag);
    {
        int bad = 0;
        int saw_rl = 0;
        int saw_confirmed_op = 0;
        for (uint32_t i = 0; i < count && i < 32u; i++) {
            if (items[i].action != 0u || items[i].next_responsible != NULL ||
                items[i].resolution != (uint32_t)LV_RESOLUTION_UNKNOWN) bad++;
            if (items[i].op.sequence == 70u) saw_rl = 1;
            if (items[i].op.sequence == 10u || items[i].op.sequence == 30u) saw_confirmed_op = 1;
        }
        m6a_check(&ctx, "outbox.export_pending_unresolved_not_done",
                  err == LV_OK && count >= 1u && bad == 0 && saw_rl == 1 && saw_confirmed_op == 0,
                  "err=%u count=%u bad=%d saw_rl=%d saw_confirmed=%d", (unsigned)err, count, bad,
                  saw_rl, saw_confirmed_op);
    }
    {
        uint32_t total = count;
        count = 0u;
        memset(&diag, 0, sizeof(diag));
        err = oo->export_pending(fx.outbox, &pf, items, 0u, &count, &diag);
        m6a_check(&ctx, "outbox.export_pending_cap_zero_not_success",
                  err == LV_E_ARENA_FULL && count == total,
                  "err=%u count=%u total=%u", (unsigned)err, count, total);
    }

    printf("INFO p04-scratch %s\n", fx.root);
    m6a_outbox_close(&fx);
    m6a_fx_destroy(&fx);
    return m6a_finish(&ctx);
}

/* M6a outbox unit: durability failures via a test store proxy that fails the
 * real APPEND_LOG call at the ABI boundary (intent failure -> persisted=0 and
 * no send; SENT pre-persist failure -> adapter not called; result persist
 * failure -> UNKNOWN/persisted=0 never CONFIRMED; reopen replays only durable
 * journal records), large payload offload to ARTIFACT_DEV, and AT0/volatile
 * store refusal (outbox.durability_insufficient). Real /var/tmp store. */
#include "unit/m6a_outbox_test_util.h"

static const lv_store_ops *g_base_ops;
static lv_store *g_real_store;
static lv_store_ops g_proxy_ops;
static int g_skip;
static int g_fail_next;

static lv_err proxy_append_log(lv_store *store, const lv_store_log_append *spec,
                               lv_store_log_append_result *out, lv_diag *diag)
{
    (void)store;
    if (g_skip > 0) {
        g_skip -= 1;
    } else if (g_fail_next != 0) {
        g_fail_next = 0;
        if (out != NULL) {
            memset(out, 0, sizeof(*out));
            out->struct_size = (uint32_t)sizeof(*out);
            out->outcome = (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED;
            out->persisted = 0u;
        }
        if (diag != NULL) {
            lvmps_diag_clear(diag);
            diag->status = LV_E_NOT_READY;
            diag->reason = LV_REASON_UNKNOWN_OUTCOME;
            diag->detail = "test.proxy.injected";
            diag->component = "test.proxy";
            diag->location = "proxy_append_log";
        }
        return LV_E_NOT_READY;
    }
    return g_base_ops->append_log(g_real_store, spec, out, diag);
}

static lv_err sf_persist(m6ao_env *e, const lv_outbox_record *rec,
                         lv_outbox_record *out)
{
    lv_outbox_persist_request pr;
    lv_diag d;
    memset(&pr, 0, sizeof(pr));
    memset(&d, 0, sizeof(d));
    pr.struct_size = (uint32_t)sizeof(pr);
    pr.record_id = rec->record_id;
    pr.op = rec->op;
    pr.expected_record_generation = rec->record_generation;
    pr.now = (lv_mono_time){e->clk.ns, e->clk.boot};
    pr.required_durability = e->dur;
    memset(out, 0, sizeof(*out));
    return lvmps_outbox_ops_v1()->persist(e->ob, &pr, out, &d);
}

int main(void)
{
    m6ao_env e;
    m6ao_env e2;
    m6ao_result *R;
    m6ao_adapter a;
    lv_outbox_record out;
    lv_outbox_record r0;
    lv_outbox_send_result sres;
    lv_outbox_query_result qres;
    lv_outbox_stats st;
    lv_diag d;
    lv_err err;
    int sends0;

    if (!m6ao_rel_start(&e)) {
        printf("env base failed\n");
        return 2;
    }
    g_base_ops = lvmps_store_ops_v1();
    g_proxy_ops = *g_base_ops;
    g_proxy_ops.append_log = proxy_append_log;
    e.sops = &g_proxy_ops;
    (void)snprintf(e.root, sizeof(e.root), "/var/tmp/lv-mps-m6ao-%ld-storefail",
                   (long)getpid());
    err = m6ao_store_open(&e);
    g_real_store = e.store;
    if (err != LV_OK || m6ao_open_faults(&e) != LV_OK ||
        m6ao_open_outbox(&e) != LV_OK) {
        printf("proxy env start failed err=%u\n", (unsigned)err);
        return 2;
    }
    R = &e.res;
    m6ao_adapter_init(&a, &e.clk, "test.adapter.storefail", 1u);
    a.send_status = LV_OK;
    a.query_status = LV_OK;
    m6ao_check(R, "register adapter", m6ao_register(&e, &a, 1, NULL) == LV_OK,
               "register failed");

    /* 1. intent persistence failure: record kept persisted=0, no send. */
    g_skip = 0;
    g_fail_next = 1;
    memset(&d, 0, sizeof(d));
    memset(&r0, 0, sizeof(r0));
    {
        lv_outbox_submit_request sr;
        m6ao_submit_init(&e, &a, &sr, 500u);
        err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &r0, &d);
    }
    m6ao_check(R, "intent persist failure -> persisted=0/NOT_PERSISTED, error",
               err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
               d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_NOT_PERSISTED) == 0 &&
               r0.record_id != 0u && r0.state == LV_OUTBOX_INTENT &&
               r0.persisted == 0u &&
               (r0.flags & LV_OUTBOX_FLAG_NOT_PERSISTED) != 0u,
               "err=%u state=%u persisted=%u detail=%s", (unsigned)err,
               r0.state, r0.persisted, d.detail == NULL ? "" : d.detail);
    sends0 = a.send_calls;
    err = m6ao_arm(&e, &r0, 110u, &out);
    m6ao_check(R, "arm on unpersisted intent refused, no send",
               err == LV_E_NOT_READY && e.diag.reason == LV_REASON_NOT_READY &&
               e.diag.detail != NULL &&
               strcmp(e.diag.detail, LVMPS_OUTBOX_DETAIL_NOT_PERSISTED) == 0 &&
               out.state == LV_OUTBOX_INTENT && out.send_claim_id == 0u &&
               a.send_calls == sends0,
               "err=%u state=%u detail=%s", (unsigned)err, out.state,
               e.diag.detail == NULL ? "" : e.diag.detail);
    err = sf_persist(&e, &r0, &r0);
    m6ao_check(R, "persist after storage recovery -> durable",
               err == LV_OK && r0.persisted == 1u &&
               (r0.flags & LV_OUTBOX_FLAG_NOT_PERSISTED) == 0u &&
               r0.record_generation == 2u,
               "err=%u persisted=%u gen=%llu", (unsigned)err, r0.persisted,
               (unsigned long long)r0.record_generation);
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 1;
    err = m6ao_arm(&e, &r0, 110u, &out);
    r0 = out;
    err = m6ao_send(&e, &r0, 110u, r0.send_claim_id, &sres);
    m6ao_check(R, "persisted record arms/sends normally", err == LV_OK &&
               sres.record.state == LV_OUTBOX_CONFIRMED,
               "err=%u state=%u", (unsigned)err, sres.record.state);

    /* 2. unpersisted record disappears on reopen (not durable / not restored). */
    g_skip = 0;
    g_fail_next = 1;
    memset(&d, 0, sizeof(d));
    memset(&r0, 0, sizeof(r0));
    {
        lv_outbox_submit_request sr;
        m6ao_submit_init(&e, &a, &sr, 501u);
        err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &r0, &d);
    }
    m6ao_check(R, "second intent persist failure kept in memory only",
               err == LV_E_NOT_READY && r0.persisted == 0u &&
               r0.state == LV_OUTBOX_INTENT, "err=%u persisted=%u",
               (unsigned)err, r0.persisted);
    m6ao_check(R, "reopen after unpersisted intent", m6ao_reopen(&e),
               "reopen failed");
    g_real_store = e.store;
    {
        lv_outbox_record missing;
        memset(&missing, 0, sizeof(missing));
        err = m6ao_get(&e, 0u, m6ao_op(&e, 501u), &missing);
        m6ao_check(R, "unpersisted intent not restored on reopen",
                   err == LV_E_STALE_HANDLE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_OUTBOX_DETAIL_UNKNOWN) == 0,
                   "err=%u detail=%s", (unsigned)err,
                   e.diag.detail == NULL ? "" : e.diag.detail);
    }
    m6ao_check(R, "re-register adapter after reopen", m6ao_register(&e, &a, 1, NULL) == LV_OK,
               "register failed");

    /* 3. SENT pre-persist failure: adapter not called, state ARMED persisted=0 */
    memset(&r0, 0, sizeof(r0));
    err = m6ao_submit(&e, &a, 502u, &r0);
    m6ao_check(R, "submit 502", err == LV_OK, "err=%u", (unsigned)err);
    err = m6ao_arm(&e, &r0, 111u, &out);
    r0 = out;
    sends0 = a.send_calls;
    g_skip = 0;
    g_fail_next = 1;
    memset(&sres, 0, sizeof(sres));
    err = m6ao_send(&e, &r0, 111u, r0.send_claim_id, &sres);
    m6ao_check(R, "SENT persist failure: adapter not called, still ARMED/persisted=0",
               err == LV_E_NOT_READY && e.diag.reason == LV_REASON_UNKNOWN_OUTCOME &&
               e.diag.detail != NULL &&
               strcmp(e.diag.detail, LVMPS_OUTBOX_DETAIL_STORAGE) == 0 &&
               sres.record.state == LV_OUTBOX_ARMED &&
               sres.record.persisted == 0u &&
               (sres.record.flags & LV_OUTBOX_FLAG_NOT_PERSISTED) != 0u &&
               sres.record.attempts == 0u && a.send_calls == sends0,
               "err=%u state=%u persisted=%u attempts=%u calls=%d detail=%s",
               (unsigned)err, sres.record.state, sres.record.persisted,
               sres.record.attempts, a.send_calls,
               e.diag.detail == NULL ? "" : e.diag.detail);
    r0 = sres.record;
    err = sf_persist(&e, &r0, &r0);
    m6ao_check(R, "persist ARMED after storage recovery", err == LV_OK &&
               r0.persisted == 1u && r0.state == LV_OUTBOX_ARMED &&
               r0.send_claim_id != 0u, "err=%u persisted=%u state=%u",
               (unsigned)err, r0.persisted, r0.state);
    a.send_outcome = (uint32_t)LV_OUTBOX_SEND_EXECUTED;
    a.send_receipt = 1;
    err = m6ao_send(&e, &r0, 111u, r0.send_claim_id, &sres);
    m6ao_check(R, "send after persist succeeds", err == LV_OK &&
               sres.record.state == LV_OUTBOX_CONFIRMED,
               "err=%u state=%u detail=%s", (unsigned)err, sres.record.state,
               e.diag.detail == NULL ? "" : e.diag.detail);

    /* 4. result persistence failure: CONFIRMED -> UNKNOWN/persisted=0, not
     * reported complete; reopen loads durable SENT and query resolves. */
    memset(&r0, 0, sizeof(r0));
    err = m6ao_submit(&e, &a, 503u, &r0);
    err = m6ao_arm(&e, &r0, 112u, &out);
    r0 = out;
    memset(&sres, 0, sizeof(sres));
    sends0 = a.send_calls;
    g_skip = 1;
    g_fail_next = 1;
    err = m6ao_send(&e, &r0, 112u, r0.send_claim_id, &sres);
    m6ao_check(R, "result persist failure -> UNKNOWN/persisted=0, no completion",
               err == LV_E_NOT_READY && e.diag.reason == LV_REASON_UNKNOWN_OUTCOME &&
               e.diag.detail != NULL &&
               strcmp(e.diag.detail, LVMPS_OUTBOX_DETAIL_STORAGE) == 0 &&
               (sres.flags & LV_OUTBOX_SEND_FLAG_UNKNOWN) != 0u &&
               (sres.flags & LV_OUTBOX_SEND_FLAG_PERSIST_FAILED) != 0u &&
               (sres.flags & LV_OUTBOX_SEND_FLAG_CONFIRMED) == 0u &&
               sres.record.state == LV_OUTBOX_UNKNOWN &&
               sres.record.persisted == 0u &&
               (sres.record.flags & LV_OUTBOX_FLAG_NOT_PERSISTED) != 0u &&
               sres.record.attempts == 1u && a.send_calls == sends0 + 1,
               "err=%u flags=%u state=%u persisted=%u detail=%s",
               (unsigned)err, sres.flags, sres.record.state,
               sres.record.persisted, e.diag.detail == NULL ? "" : e.diag.detail);
    {
        lv_outbox_record reloaded;
        lv_diag zd;
        memset(&zd, 0, sizeof(zd));
        m6ao_check(R, "reopen after result persist failure", m6ao_reopen(&e),
                   "reopen failed");
        g_real_store = e.store;
        m6ao_check(R, "re-register adapter after second reopen",
                   m6ao_register(&e, &a, 1, NULL) == LV_OK, "register failed");
        memset(&reloaded, 0, sizeof(reloaded));
        err = m6ao_get(&e, 0u, m6ao_op(&e, 503u), &reloaded);
        m6ao_check(R, "reopen loads durable SENT (not UNKNOWN completion)",
                   err == LV_OK && reloaded.state == LV_OUTBOX_SENT &&
                   reloaded.persisted == 1u && reloaded.attempts == 1u &&
                   reloaded.record_id == sres.record.record_id,
                   "err=%u state=%u persisted=%u attempts=%u", (unsigned)err,
                   reloaded.state, reloaded.persisted, reloaded.attempts);
        /* export_pending includes it; recovery query can resolve it */
        {
            lv_outbox_pending_filter pf;
            lv_pending_item items[8];
            uint32_t count = 0u;
            memset(&pf, 0, sizeof(pf));
            pf.struct_size = (uint32_t)sizeof(pf);
            pf.op = reloaded.op;
            err = lvmps_outbox_ops_v1()->export_pending(e.ob, &pf, items, 8u,
                                                        &count, &zd);
            m6ao_check(R, "export_pending shows reloaded SENT record",
                       err == LV_OK && count == 1u &&
                       items[0].op.sequence == 503u,
                       "err=%u count=%u", (unsigned)err, count);
        }
        a.query_outcome = (uint32_t)LV_OUTBOX_QUERY_COMPLETED;
        a.query_evidence = 1;
        err = m6ao_query(&e, &reloaded, &qres);
        m6ao_check(R, "query after reopen resolves SENT -> CONFIRMED",
                   err == LV_OK && qres.record.state == LV_OUTBOX_CONFIRMED &&
                   (qres.flags & LV_OUTBOX_QUERY_FLAG_CONFIRMED) != 0u,
                   "err=%u state=%u flags=%u detail=%s", (unsigned)err,
                   qres.record.state, qres.flags,
                   e.diag.detail == NULL ? "" : e.diag.detail);
    }

    /* 5. large payload (>768 KiB) is offloaded to the store object area and
     * restored byte-identically after reopen. */
    {
        size_t plen = 800u * 1024u;
        uint8_t *buf = (uint8_t *)malloc(plen);
        lv_outbox_submit_request sr;
        lv_outbox_record big;
        uint64_t digest;
        memset(&d, 0, sizeof(d));
        memset(&big, 0, sizeof(big));
        if (buf != NULL) {
            size_t i;
            for (i = 0u; i < plen; ++i) {
                buf[i] = (uint8_t)((i * 131u + 17u) & 0xFFu);
            }
            digest = lvmps_fnv1a64(buf, plen);
            m6ao_submit_init(&e, &a, &sr, 504u);
            sr.payload.ptr = buf;
            sr.payload.len = plen;
            err = lvmps_outbox_ops_v1()->submit(e.ob, &sr, &big, &d);
            m6ao_check(R, "large payload submit succeeds (offloaded)",
                       err == LV_OK && big.payload_len == plen &&
                       big.payload_digest == digest && big.persisted == 1u &&
                       big.state == LV_OUTBOX_INTENT,
                       "err=%u len=%llu detail=%s", (unsigned)err,
                       (unsigned long long)big.payload_len,
                       d.detail == NULL ? "" : d.detail);
            m6ao_check(R, "reopen after large payload", m6ao_reopen(&e),
                       "reopen failed");
            g_real_store = e.store;
            memset(&out, 0, sizeof(out));
            err = m6ao_get(&e, 0u, m6ao_op(&e, 504u), &out);
            m6ao_check(R, "large payload restored identically after reopen",
                       err == LV_OK && out.payload_len == plen &&
                       out.payload.ptr != NULL &&
                       memcmp(out.payload.ptr, buf, plen) == 0,
                       "err=%u len=%llu", (unsigned)err,
                       (unsigned long long)out.payload_len);
            free(buf);
        }
    }

    m6ao_stop(&e);

    /* 6. volatile/AT0 store cannot carry outbox durability (AT1 required). */
    memset(&e2, 0, sizeof(e2));
    if (!m6ao_rel_start(&e2)) {
        printf("env2 base failed\n");
        return 2;
    }
    e2.store_flags = (uint32_t)LV_STORE_OPEN_FLAG_VOLATILE;
    e2.store_floor = (uint32_t)LV_AT0_CONTEXT;
    e2.dur = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    (void)snprintf(e2.root, sizeof(e2.root),
                   "/var/tmp/lv-mps-m6ao-%ld-volatile", (long)getpid());
    err = m6ao_store_open(&e2);
    if (err == LV_OK) {
        lv_err fe = m6ao_open_faults(&e2);
        lv_err oe = fe == LV_OK ? m6ao_open_outbox(&e2) : fe;
        m6ao_check(R, "volatile store env opens (faults/outbox)",
                   oe == LV_OK, "faults=%u outbox=%u", (unsigned)fe,
                   (unsigned)oe);
        if (oe == LV_OK) {
            lv_outbox_submit_request sr;
            m6ao_adapter_init(&a, &e2.clk, "test.adapter.volatile", 1u);
            m6ao_submit_init(&e2, &a, &sr, 600u);
            memset(&r0, 0, sizeof(r0));
            memset(&d, 0, sizeof(d));
            err = lvmps_outbox_ops_v1()->submit(e2.ob, &sr, &r0, &d);
            m6ao_check(R, "AT0/volatile store rejects outbox intent (durability_insufficient)",
                       err == LV_E_OUT_OF_SCOPE &&
                       d.reason == LV_REASON_MISSING_COVERAGE && d.detail != NULL &&
                       strcmp(d.detail, LVMPS_OUTBOX_DETAIL_DURABILITY) == 0 &&
                       r0.record_id == 0u &&
                       lvmps_outbox_ops_v1()->stats(e2.ob, &st, &d) == LV_OK &&
                       st.records == 0u,
                       "err=%u detail=%s", (unsigned)err,
                       d.detail == NULL ? "" : d.detail);
        }
    } else {
        m6ao_check(R, "volatile store opens", 0, "store open err=%u",
                   (unsigned)err);
    }
    m6ao_stop(&e2);
    return m6ao_finish(R, "m6a-outbox-storefail");
}

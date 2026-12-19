/* M6a outbox adversarial: concurrent arm races for the single send right
 * (exactly one generation wins), and concurrent send attempts with the same
 * claim (adapter slow-path sleep) invoke the adapter exactly once. A query
 * racing the in-flight send cannot observe or overwrite the in-flight state. */
#include "unit/m6a_outbox_test_util.h"

#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

typedef struct adv_adapter {
    lv_outbox_adapter_ops ops;
    atomic_int sends;
    atomic_int queries;
} adv_adapter;

static void adv_sleep_ms(long ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000L;
    ts.tv_nsec = (ms % 1000L) * 1000000L;
    (void)nanosleep(&ts, NULL);
}

static lv_err adv_send(void *ctx, const lv_outbox_adapter_send_request *req,
                       lv_outbox_adapter_send_result *out)
{
    adv_adapter *a = (adv_adapter *)ctx;
    (void)req;
    atomic_fetch_add(&a->sends, 1);
    adv_sleep_ms(120);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = (uint32_t)LV_OUTBOX_SEND_ACCEPTED;
    out->status = LV_OK;
    out->external_ref = "adv-ref";
    return LV_OK;
}

static lv_err adv_query(void *ctx, const lv_outbox_adapter_query_request *req,
                        lv_outbox_adapter_query_result *out)
{
    static const uint8_t ev[] = "adv-query-evidence";
    adv_adapter *a = (adv_adapter *)ctx;
    (void)req;
    atomic_fetch_add(&a->queries, 1);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = (uint32_t)LV_OUTBOX_QUERY_COMPLETED;
    out->status = LV_OK;
    out->flags = (uint32_t)LV_OUTBOX_QUERY_RESULT_FLAG_EVIDENCE;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 1u;
    out->evidence.data = ev;
    out->evidence.len = sizeof(ev) - 1u;
    out->evidence.digest = lvmps_fnv1a64(ev, sizeof(ev) - 1u);
    out->source = "adv.query";
    return LV_OK;
}

static lv_err adv_comp(void *ctx, const lv_outbox_adapter_compensate_request *req,
                       lv_outbox_adapter_compensate_result *out)
{
    (void)ctx;
    (void)req;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = (uint32_t)LV_OUTBOX_COMPENSATE_UNKNOWN;
    out->status = LV_OK;
    return LV_OK;
}

typedef struct arm_arg {
    m6ao_env *e;
    lv_op_id op;
    uint64_t exec_gen;
    pthread_barrier_t *bar;
    lv_err err;
    lv_outbox_record rec;
} arm_arg;

static void *arm_thread(void *p)
{
    arm_arg *a = (arm_arg *)p;
    lv_outbox_arm_request r;
    lv_diag d;
    memset(&r, 0, sizeof(r));
    memset(&d, 0, sizeof(d));
    memset(&a->rec, 0, sizeof(a->rec));
    r.struct_size = (uint32_t)sizeof(r);
    r.op = a->op;
    r.execution_generation = a->exec_gen;
    r.now = (lv_mono_time){a->e->clk.ns, a->e->clk.boot};
    r.required_durability = a->e->dur;
    (void)pthread_barrier_wait(a->bar);
    a->err = lvmps_outbox_ops_v1()->arm(a->e->ob, &r, &a->rec, &d);
    return NULL;
}

typedef struct send_arg {
    m6ao_env *e;
    lv_outbox_record rec;
    uint64_t exec_gen;
    pthread_barrier_t *bar;
    lv_err err;
    lv_outbox_send_result sres;
} send_arg;

static void *send_thread(void *p)
{
    send_arg *a = (send_arg *)p;
    lv_outbox_send_request r;
    lv_diag d;
    memset(&r, 0, sizeof(r));
    memset(&d, 0, sizeof(d));
    m6ao_send_req(a->e, &a->rec, a->exec_gen, a->rec.send_claim_id, &r);
    memset(&a->sres, 0, sizeof(a->sres));
    a->sres.struct_size = (uint32_t)sizeof(a->sres);
    if (a->bar != NULL) {
        (void)pthread_barrier_wait(a->bar);
    }
    a->err = lvmps_outbox_ops_v1()->send(a->e->ob, &r, &a->sres, &d);
    return NULL;
}

int main(void)
{
    m6ao_env e;
    m6ao_result *R;
    adv_adapter aa;
    m6ao_adapter idp;
    lv_outbox_adapter_reg reg;
    lv_outbox_adapter_info info;
    lv_outbox_record rec;
    lv_outbox_record out;
    lv_diag d;
    lv_err err;
    pthread_barrier_t bar;
    pthread_t th[4];
    arm_arg args[4];
    uint32_t i;
    int winners = 0;
    int winner_idx = -1;

    if (!m6ao_start(&e, "advconcurrent")) {
        printf("env start failed\n");
        return 2;
    }
    R = &e.res;
    memset(&aa, 0, sizeof(aa));
    atomic_init(&aa.sends, 0);
    atomic_init(&aa.queries, 0);
    aa.ops.api_version = LVMPS_OUTBOX_ADAPTER_API_VERSION;
    aa.ops.struct_size = (uint32_t)sizeof(aa.ops);
    aa.ops.path_class = (uint32_t)LV_DISPOSAL_SLOW;
    aa.ops.version = 1u;
    aa.ops.caps = (uint32_t)(LV_OUTBOX_ADAPTER_CAP_SEND |
                             LV_OUTBOX_ADAPTER_CAP_QUERY |
                             LV_OUTBOX_ADAPTER_CAP_COMPENSATE |
                             LV_OUTBOX_ADAPTER_CAP_EXTERNAL_REF);
    aa.ops.id = "test.adapter.adv";
    aa.ops.id_hash = lvmps_fnv1a64(aa.ops.id, strlen(aa.ops.id));
    aa.ops.ctx = &aa;
    aa.ops.send = adv_send;
    aa.ops.query = adv_query;
    aa.ops.compensate = adv_comp;
    memset(&reg, 0, sizeof(reg));
    memset(&info, 0, sizeof(info));
    memset(&d, 0, sizeof(d));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.flags = (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN;
    reg.ops = &aa.ops;
    err = lvmps_outbox_ops_v1()->register_adapter(e.ob, &reg, &info, &d);
    m6ao_check(R, "register concurrent adapter", err == LV_OK, "err=%u",
               (unsigned)err);
    memset(&idp, 0, sizeof(idp));
    idp.ops.id = aa.ops.id;
    idp.ops.id_hash = aa.ops.id_hash;
    idp.ops.version = aa.ops.version;

    err = m6ao_submit(&e, &idp, 700u, &rec);
    m6ao_check(R, "submit for arm race", err == LV_OK &&
               rec.state == LV_OUTBOX_INTENT, "err=%u state=%u", (unsigned)err,
               rec.state);

    /* four generations race to arm the same INTENT record */
    m6ao_check(R, "init arm barrier", pthread_barrier_init(&bar, NULL, 4u) == 0,
               "barrier init failed");
    for (i = 0u; i < 4u; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].e = &e;
        args[i].op = rec.op;
        args[i].exec_gen = 100u + i;
        args[i].bar = &bar;
        (void)pthread_create(&th[i], NULL, arm_thread, &args[i]);
    }
    for (i = 0u; i < 4u; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    (void)pthread_barrier_destroy(&bar);
    for (i = 0u; i < 4u; ++i) {
        if (args[i].err == LV_OK && args[i].rec.state == LV_OUTBOX_ARMED) {
            winners += 1;
            winner_idx = (int)i;
        }
    }
    m6ao_check(R, "arm race: exactly one generation wins the send right",
               winners == 1 && winner_idx >= 0, "winners=%d", winners);
    {
        uint64_t expected_owner = winner_idx >= 0 ? 100u + (uint64_t)winner_idx : 0u;
        memset(&out, 0, sizeof(out));
        err = m6ao_get(&e, rec.record_id, rec.op, &out);
        m6ao_check(R, "arm race final record has winner claim",
                   err == LV_OK && out.state == LV_OUTBOX_ARMED &&
                   out.send_claim_owner == expected_owner &&
                   out.send_claim_id != 0u && out.persisted == 1u,
                   "err=%u state=%u owner=%llu expected=%llu", (unsigned)err,
                   out.state, (unsigned long long)out.send_claim_owner,
                   (unsigned long long)expected_owner);
        rec = out;
    }
    if (winner_idx < 0) {
        m6ao_stop(&e);
        return m6ao_finish(R, "adv-m6a-outbox-concurrent-send");
    }

    /* two threads send with the same valid claim; adapter sleeps 120ms. */
    {
        send_arg sargs[2];
        pthread_barrier_t sbar;
        uint32_t successes = 0;
        m6ao_check(R, "init send barrier", pthread_barrier_init(&sbar, NULL, 2u) == 0,
                   "barrier init failed");
        for (i = 0u; i < 2u; ++i) {
            memset(&sargs[i], 0, sizeof(sargs[i]));
            sargs[i].e = &e;
            sargs[i].rec = rec;
            sargs[i].exec_gen = 100u + (uint64_t)winner_idx;
            sargs[i].bar = &sbar;
            (void)pthread_create(&th[i], NULL, send_thread, &sargs[i]);
        }
        for (i = 0u; i < 2u; ++i) {
            (void)pthread_join(th[i], NULL);
        }
        (void)pthread_barrier_destroy(&sbar);
        for (i = 0u; i < 2u; ++i) {
            if (sargs[i].err == LV_OK) {
                successes += 1u;
            }
        }
        err = m6ao_get(&e, rec.record_id, rec.op, &out);
        m6ao_check(R, "concurrent same-claim send calls adapter exactly once",
                   successes == 1u && atomic_load(&aa.sends) == 1 &&
                   err == LV_OK && out.state == LV_OUTBOX_SENT &&
                   out.attempts == 1u && out.send_attempted == 1u &&
                   out.send_claim_id == 0u,
                   "successes=%u sends=%d err=%u state=%u attempts=%u",
                   successes, atomic_load(&aa.sends), (unsigned)err,
                   out.state, out.attempts);
        rec = out;
    }

    /* query racing an in-flight send must not resolve or overwrite it */
    {
        send_arg sarg;
        pthread_t sendth;
        lv_outbox_record rec2;
        lv_outbox_query_result qres;
        err = m6ao_submit(&e, &idp, 701u, &rec2);
        m6ao_check(R, "submit second record for in-flight query race",
                   err == LV_OK, "err=%u", (unsigned)err);
        err = m6ao_arm(&e, &rec2, 150u, &out);
        rec2 = out;
        m6ao_check(R, "arm second record", err == LV_OK &&
                   rec2.state == LV_OUTBOX_ARMED, "err=%u", (unsigned)err);
        memset(&sarg, 0, sizeof(sarg));
        sarg.e = &e;
        sarg.rec = rec2;
        sarg.exec_gen = 150u;
        sarg.bar = NULL;
        (void)pthread_create(&sendth, NULL, send_thread, &sarg);
        adv_sleep_ms(20);
        memset(&qres, 0, sizeof(qres));
        err = m6ao_query(&e, &rec2, &qres);
        m6ao_check(R, "query during in-flight send is refused (no overwrite)",
                   err != LV_OK && atomic_load(&aa.queries) == 0 &&
                   e.diag.detail != NULL &&
                   (strcmp(e.diag.detail, LVMPS_OUTBOX_DETAIL_SEND_CLAIMED) == 0 ||
                    strcmp(e.diag.detail, LVMPS_OUTBOX_DETAIL_STATE) == 0),
                   "err=%u detail=%s queries=%d", (unsigned)err,
                   e.diag.detail == NULL ? "" : e.diag.detail,
                   atomic_load(&aa.queries));
        (void)pthread_join(sendth, NULL);
        err = m6ao_get(&e, rec2.record_id, rec2.op, &out);
        m6ao_check(R, "in-flight send completes normally after refused query",
                   sarg.err == LV_OK && err == LV_OK &&
                   out.state == LV_OUTBOX_SENT && out.attempts == 1u &&
                   atomic_load(&aa.sends) == 2 &&
                   atomic_load(&aa.queries) == 0,
                   "senderr=%u err=%u state=%u attempts=%u sends=%d",
                   (unsigned)sarg.err, (unsigned)err, out.state,
                   out.attempts, atomic_load(&aa.sends));
    }

    m6ao_stop(&e);
    return m6ao_finish(R, "adv-m6a-outbox-concurrent-send");
}

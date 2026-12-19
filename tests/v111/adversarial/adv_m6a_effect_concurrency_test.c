/* M6a adversarial test: concurrent dispose/apply execute at most once. */
#define _GNU_SOURCE
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern const lv_faults_ops *lvmps_faults_ops_v1(void);
extern const lv_effect_ops *lvmps_effect_ops_v1(void);

static int gp = 0, gf = 0;
static void ck(const char *n, int c, const char *m)
{
    if (c) { gp++; printf("PASS %s\n", n); }
    else { gf++; printf("FAIL %s: %s\n", n, m); }
}
static _Atomic int g_ns = 100;
static lv_err clk(void *c, lv_mono_time *o)
{
    (void)c;
    o->ns = (uint64_t)atomic_fetch_add(&g_ns, 1);
    o->boot_generation = 1u;
    return LV_OK;
}
typedef struct st { _Atomic uint64_t seq; } st;
static lv_err ap(lv_store *s, const lv_store_log_append *sp,
                 lv_store_log_append_result *o, lv_diag *d)
{
    st *t = (st *)s;
    (void)sp; (void)d;
    memset(o, 0, sizeof(*o));
    o->struct_size = (uint32_t)sizeof(*o);
    o->outcome = (uint32_t)LV_STORE_OUTCOME_COMPLETED;
    o->persisted = 1u;
    o->achieved_durability = sp->required_durability;
    o->sequence = atomic_fetch_add(&t->seq, 1u) + 1u;
    return LV_OK;
}
static const lv_store_ops sops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .append_log = ap
};
static lv_cell_id cell(uint64_t i) { lv_cell_id c = {0xE5u, i, 1u}; return c; }
static lv_op_id op(uint64_t q) { lv_op_id o = {3u, 1u, q}; return o; }
static lv_effect_blob bl(const uint8_t *d, size_t n, uint32_t c)
{
    lv_effect_blob b;
    memset(&b, 0, sizeof(b));
    b.data = d; b.len = n; b.codec = c;
    b.digest = n ? lvmps_fnv1a64(d, n) : 0u;
    return b;
}
typedef struct pc {
    uint8_t real[8];
    uint8_t iso[8];
    uint8_t snap[8];
    uint8_t fp[4];
    _Atomic int real_calls;
} pc;
static pc g_pc;
static lv_err p_iso(void *ctx, const lv_shadow_request *rq, lv_effect_blob *o,
                    lv_diag *d)
{
    pc *p = (pc *)ctx; (void)rq; (void)d;
    memcpy(p->iso, p->real, 8u);
    memset(o, 0, sizeof(*o));
    o->codec = 1u; o->data = p->iso; o->len = 8u;
    o->digest = lvmps_fnv1a64(p->iso, 8u);
    return LV_OK;
}
static lv_err p_fwd(void *ctx, lv_effect_blob iso, const lv_shadow_request *rq,
                    lv_effect_blob *obs, uint64_t *rw, lv_diag *d)
{
    pc *p = (pc *)ctx; (void)rq; (void)d;
    if (iso.data == NULL || iso.len < 8u) return LV_E_INTERNAL;
    p->iso[0] ^= 0x01u;
    memset(obs, 0, sizeof(*obs));
    obs->codec = 1u; obs->data = p->iso; obs->len = 8u;
    obs->digest = lvmps_fnv1a64(p->iso, 8u);
    *rw = 0u;
    return LV_OK;
}
static lv_err p_snap(void *ctx, lv_effect_blob t, lv_effect_blob *o, lv_diag *d)
{
    pc *p = (pc *)ctx; (void)d;
    memcpy(p->snap, t.data, 8u);
    memset(o, 0, sizeof(*o));
    o->codec = 1u; o->data = p->snap; o->len = 8u;
    return LV_OK;
}
static lv_err p_cmp(void *ctx, lv_effect_blob a, lv_effect_blob b,
                    uint64_t *eq, uint64_t *off, lv_diag *d)
{
    (void)ctx; (void)d;
    *eq = (a.len == b.len && (a.len == 0u || memcmp(a.data, b.data, a.len) == 0))
              ? 1u : 0u;
    *off = 0u;
    return LV_OK;
}
static lv_err p_fp(void *ctx, const lv_shadow_request *rq, lv_effect_blob *o,
                   lv_diag *d)
{
    pc *p = (pc *)ctx; (void)rq; (void)d;
    memset(o, 0, sizeof(*o));
    o->codec = 1u; o->data = p->fp; o->len = 4u;
    return LV_OK;
}
static lv_err p_rel(void *ctx, lv_effect_blob iso, lv_diag *d)
{
    (void)ctx; (void)iso; (void)d;
    return LV_OK;
}
static lv_err p_inv(void *ctx, const lv_disposal_call *c,
                    lv_disposal_call_result *o)
{
    pc *p = (pc *)ctx;
    struct timespec ts = {0, 2000000L};
    memset(o, 0, sizeof(*o));
    o->struct_size = (uint32_t)sizeof(*o);
    if ((c->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_SHADOW) != 0u) {
        if ((c->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_TRIAL_INVERSE) == 0u &&
            c->shadow_target.data != NULL && c->baseline.data != NULL) {
            memcpy((void *)c->shadow_target.data, c->baseline.data,
                   c->baseline.len < 8u ? c->baseline.len : 8u);
        }
        o->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
        o->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        o->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
        return LV_OK;
    }
    atomic_fetch_add(&p->real_calls, 1);
    nanosleep(&ts, NULL);
    memcpy(p->real, c->baseline.data, 8u);
    o->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
    o->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
    o->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
    return LV_OK;
}

typedef struct worker {
    lv_effects *fx;
    pthread_barrier_t *bar;
    uint64_t cid;
    uint64_t rid;
    lv_op_id op;
    int kind; /* 0 dispose, 1 apply */
    uint64_t shadow_ref;
    lv_err err;
    uint32_t outcome;
    uint32_t state;
    uint32_t flags;
    uint32_t record_state;
} worker;

static void *run_worker(void *arg)
{
    worker *w = (worker *)arg;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    pthread_barrier_wait(w->bar);
    if (w->kind == 0) {
        lv_effect_dispose_request q;
        lv_effect_dispose_result o;
        memset(&q, 0, sizeof(q));
        memset(&o, 0, sizeof(o));
        q.struct_size = (uint32_t)sizeof(q);
        q.contribution_id = w->cid;
        q.disposal_record_id = w->rid;
        q.op = w->op;
        q.requester_id_hash = lvmps_fnv1a64("adv.worker", 10u);
        q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        w->err = lvmps_effect_ops_v1()->dispose(w->fx, &q, &o, &d);
        w->outcome = o.outcome;
        w->state = o.state;
        w->flags = o.flags;
        w->record_state = o.record_state;
    } else {
        lv_effect_apply_request q;
        lv_effect_apply_result o;
        memset(&q, 0, sizeof(q));
        memset(&o, 0, sizeof(o));
        q.struct_size = (uint32_t)sizeof(q);
        q.contribution_id = w->cid;
        q.disposal_record_id = w->rid;
        q.op = w->op;
        q.commit_ref = 77u;
        q.outcome = (uint32_t)LV_FINISH_PERFORMED;
        q.postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        q.shadow_ref = w->shadow_ref;
        q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        w->err = lvmps_effect_ops_v1()->apply_effect(w->fx, &q, &o, &d);
        w->outcome = o.state;
        w->flags = o.flags;
        w->record_state = o.record_state;
    }
    return NULL;
}

static int setup_contrib(lv_effects *fx, lv_effect_domain *dom,
                         uint64_t *cid, uint64_t *rid, lv_op_id *opout,
                         uint64_t *shadow_ref, int do_shadow_flag)
{
    lv_disposal_template tmpl;
    lv_disposal_template_reg reg;
    lv_effect_domain_spec ds;
    lv_effect_begin_request q;
    lv_effect_begin_result br;
    lv_shadow_request sq;
    lv_shadow_probe probe;
    lv_shadow_result sr;
    lv_contribution_record c;
    lv_disposal_record r;
    lv_diag d;
    uint8_t base[8] = {0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87};
    uint8_t can[1] = {0x02};
    uint8_t imp[2] = {1, 2};
    uint64_t subj;
    lv_err e;
    memset(&d, 0, sizeof(d));
    subj = 100u + (*cid == 0u ? 1u : 2u);
    memset(&tmpl, 0, sizeof(tmpl));
    tmpl.struct_size = (uint32_t)sizeof(tmpl);
    tmpl.flags = (uint32_t)LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED;
    tmpl.disposal_kind = (uint32_t)LV_EFFECT_DISPOSAL_INVERSE;
    tmpl.boundary = (uint32_t)LV_EFFECT_IN_BOUND;
    tmpl.reversibility = (uint32_t)LV_EFFECT_REVERSIBILITY_VERIFIED_INVERSE;
    tmpl.effect_kind = (uint32_t)LV_EFFECT_STATE;
    tmpl.shadow_required = 1u; tmpl.queryable = 1u;
    tmpl.template_id = 50u; tmpl.template_version = 1u;
    tmpl.target_domain = cell(2u); tmpl.responsible = "adv.worker";
    tmpl.impact = bl(imp, 2u, 1u);
    tmpl.entry.kind = (uint32_t)LV_EFFECT_ENTRY_KERNEL_SERVICE;
    tmpl.entry.path_class = (uint32_t)LV_DISPOSAL_FAST;
    tmpl.entry.api_version = 1u; tmpl.entry.entry_ref = "adv.inv";
    tmpl.entry.provider_id_hash = 0x77u; tmpl.entry.provider_version = 1u;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.tmpl = tmpl; reg.invoke = p_inv; reg.ctx = &g_pc;
    e = lvmps_effect_ops_v1()->register_template(fx, &reg, NULL, &d);
    if (e != LV_OK) return 0;
    memset(&ds, 0, sizeof(ds));
    ds.struct_size = (uint32_t)sizeof(ds);
    ds.owner = cell(subj); ds.instance = cell(2u); ds.task = cell(3u);
    ds.execution_generation = 1u; ds.responsible = "adv.worker";
    ds.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    e = lvmps_effect_ops_v1()->create_domain(fx, &ds, dom, &d);
    if (e != LV_OK) return 0;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.effect_domain_id = dom->domain_id; q.domain = dom->owner;
    q.task = dom->task; q.instance = dom->instance;
    q.execution_generation = 1u; q.op = op(subj);
    q.template_id = 50u; q.template_version = 1u;
    q.target_ref = "adv.obj"; q.target_generation = 4u;
    q.expected_version = 8u; q.version = 1u; q.recovery_version = 1u;
    q.responsible = "adv.worker";
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    q.baseline = bl(base, 8u, 1u); q.canonical_input = bl(can, 1u, 1u);
    e = lvmps_effect_ops_v1()->begin_operation(fx, &q, &br, &d);
    if (e != LV_OK) return 0;
    *cid = br.contribution_id; *rid = br.disposal_record_id; *opout = q.op;
    if (do_shadow_flag == 0) return 1;
    memcpy(g_pc.real, base, 8u);
    memset(&c, 0, sizeof(c));
    memset(&r, 0, sizeof(r));
    (void)lvmps_effect_ops_v1()->get_contribution(fx, *cid, &c, &d);
    (void)lvmps_effect_ops_v1()->get_disposal_record(fx, *rid, &r, &d);
    memset(&sq, 0, sizeof(sq));
    memset(&probe, 0, sizeof(probe));
    probe.struct_size = (uint32_t)sizeof(probe);
    probe.ctx = &g_pc;
    probe.isolate = p_iso; probe.apply_forward = p_fwd;
    probe.snapshot = p_snap; probe.compare = p_cmp;
    probe.fingerprint_unbound = p_fp; probe.release = p_rel;
    sq.struct_size = (uint32_t)sizeof(sq);
    sq.op = c.op; sq.contribution_id = c.contribution_id;
    sq.disposal_record_id = r.record_id;
    sq.expected_record_generation = c.record_generation;
    sq.template_id = c.disposal.template_id;
    sq.template_version = c.disposal.template_version;
    sq.template_hash = c.disposal.template_hash;
    sq.effect_kind = c.effect_kind; sq.boundary = c.boundary;
    sq.target_ref = c.target_ref; sq.target_ref_hash = c.target_ref_hash;
    sq.target_generation = c.target_generation;
    sq.expected_version = c.expected_version;
    sq.canonical_input = r.canonical_input; sq.baseline = r.baseline;
    sq.unbound_fingerprint = bl(g_pc.fp, 4u, 1u);
    sq.read_set = c.read_set; sq.write_set = c.write_set;
    sq.recovery_version = r.recovery_version; sq.budget_steps = 100u;
    sq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    sq.probe = &probe; sq.evidence = c.evidence;
    memset(&sr, 0, sizeof(sr));
    e = lvmps_effect_ops_v1()->shadow_validate(fx, &sq, &sr, &d);
    if (e != LV_OK) return 0;
    *shadow_ref = sr.shadow_ref;
    return 1;
}

int main(void)
{
    static _Alignas(64) uint8_t am[8u << 20];
    lv_arena *arena;
    lv_faults *faults;
    lv_effects *fx;
    lv_faults_config fc;
    lv_effects_config ec;
    st ts;
    lv_diag d;
    lv_effect_domain dom;
    uint64_t cid = 0u, rid = 0u, sref = 0u;
    lv_op_id o;
    int round;

    memset(&ts, 0, sizeof(ts));
    memset(&d, 0, sizeof(d));
    memset(&g_pc, 0, sizeof(g_pc));
    memcpy(g_pc.fp, "FP01", 4u);
    if (lvmps_arena_create(am, sizeof(am), &arena) != LV_OK) return 1;
    memset(&fc, 0, sizeof(fc));
    fc.struct_size = (uint32_t)sizeof(fc);
    fc.arena = arena; fc.store = &sops; fc.store_handle = (lv_store *)&ts;
    fc.writer_id = 5u; fc.max_facts = 64u; fc.max_audits = 256u;
    fc.max_pending_reports = 4u;
    fc.report_policy.struct_size = (uint32_t)sizeof(fc.report_policy);
    fc.report_policy.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    fc.report_policy.batch_limit = 4u; fc.report_policy.max_pending = 4u;
    fc.report_policy.max_retries = 1u; fc.clock = clk;
    if (lvmps_faults_ops_v1()->open(NULL, &fc, &faults, &d) != LV_OK) return 1;
    memset(&ec, 0, sizeof(ec));
    ec.struct_size = (uint32_t)sizeof(ec);
    ec.arena = arena; ec.store = &sops; ec.store_handle = (lv_store *)&ts;
    ec.faults = lvmps_faults_ops_v1(); ec.faults_handle = faults;
    ec.writer_id = 5u; ec.max_templates = 8u; ec.max_domains = 8u;
    ec.max_contributions = 16u; ec.max_disposal_records = 16u;
    ec.max_evidence = 8u; ec.clock = clk;
    if (lvmps_effect_ops_v1()->open(NULL, &ec, &fx, &d) != LV_OK) return 1;
    memset(g_pc.real, 0, sizeof(g_pc.real));
    g_pc.real[0] = 0x10u;
    if (!setup_contrib(fx, &dom, &cid, &rid, &o, &sref, 1)) {
        printf("setup failed\n");
        return 1;
    }
    /* Apply the first contribution so that concurrent dispose has a real
     * effect to undo. */
    {
        lv_effect_apply_request aq;
        lv_effect_apply_result ar;
        lv_err ae;
        memset(&aq, 0, sizeof(aq));
        memset(&ar, 0, sizeof(ar));
        aq.struct_size = (uint32_t)sizeof(aq);
        aq.contribution_id = cid;
        aq.disposal_record_id = rid;
        aq.op = o;
        aq.commit_ref = 1u;
        aq.outcome = (uint32_t)LV_FINISH_PERFORMED;
        aq.postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        aq.shadow_ref = sref;
        aq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        ae = lvmps_effect_ops_v1()->apply_effect(fx, &aq, &ar, &d);
        if (ae != LV_OK) {
            printf("initial apply failed: %u %s\n", (unsigned)ae,
                   d.detail == NULL ? "" : d.detail);
            return 1;
        }
    }
    /* Round 0: concurrent dispose; Round 1: concurrent apply. */
    for (round = 0; round < 2; ++round) {
        pthread_t th[4];
        worker w[4];
        pthread_barrier_t bar;
        int i;
        if (round == 1) {
            if (!setup_contrib(fx, &dom, &cid, &rid, &o, &sref, 1)) {
                printf("setup2 failed\n");
                return 1;
            }
        }
        pthread_barrier_init(&bar, NULL, 4u);
        memset(w, 0, sizeof(w));
        for (i = 0; i < 4; ++i) {
            w[i].fx = fx; w[i].bar = &bar; w[i].cid = cid; w[i].rid = rid;
            w[i].op = o; w[i].shadow_ref = sref; w[i].kind = round;
            pthread_create(&th[i], NULL, run_worker, &w[i]);
        }
        for (i = 0; i < 4; ++i) pthread_join(th[i], NULL);
        pthread_barrier_destroy(&bar);
        if (round == 0) {
            int undone = 0, already = 0, refused = 0, bad = 0;
            for (i = 0; i < 4; ++i) {
                if (w[i].outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE) undone++;
                else if (w[i].outcome ==
                         (uint32_t)LV_EFFECT_DISPOSE_ALREADY_DONE) already++;
                else if (w[i].outcome ==
                         (uint32_t)LV_EFFECT_DISPOSE_REFUSED) refused++;
                else bad++;
            }
            ck("concurrent dispose: inverse executed exactly once",
               atomic_load(&g_pc.real_calls) == 1 && undone == 1 &&
                   bad == 0 && (already + refused) == 3,
               "double execution or wrong outcome");
            {
                lv_effect_stats stats;
                lv_contribution_record c;
                memset(&stats, 0, sizeof(stats));
                memset(&c, 0, sizeof(c));
                (void)lvmps_effect_ops_v1()->stats(fx, &stats, &d);
                (void)lvmps_effect_ops_v1()->get_contribution(fx, cid, &c, &d);
                ck("concurrent dispose: final state UNDONE, undones==1",
                   c.state == (uint32_t)LV_CONTRIBUTION_UNDONE &&
                       stats.undones == 1u && stats.compensations == 0u,
                   "final state wrong");
            }
        } else {
            int fresh = 0, idem = 0, bad = 0;
            for (i = 0; i < 4; ++i) {
                if (w[i].err == LV_OK) {
                    if ((w[i].flags &
                         (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_IDEMPOTENT) !=
                        0u) idem++;
                    else fresh++;
                } else bad++;
            }
            ck("concurrent apply: exactly one non-idempotent APPLIED",
               fresh == 1 && idem == 3 && bad == 0,
               "apply duplication");
        }
    }
    lvmps_effect_ops_v1()->close(fx, &d);
    lvmps_faults_ops_v1()->close(faults, &d);
    printf("[adv_m6a_effect_concurrency] passed=%d failed=%d\n", gp, gf);
    return gf == 0 ? 0 : 1;
}

/* M6a adversarial test: fault capacity, append-only audit, concurrent emit. */
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const lv_faults_ops *lvmps_faults_ops_v1(void);

static int gp = 0, gf = 0;
static void ck(const char *n, int c, const char *m)
{
    if (c) { gp++; printf("PASS %s\n", n); }
    else { gf++; printf("FAIL %s: %s\n", n, m); }
}
static _Atomic int g_ns = 1000;
static lv_err clk(void *c, lv_mono_time *o)
{
    (void)c;
    o->ns = (uint64_t)atomic_fetch_add(&g_ns, 1);
    o->boot_generation = 1u;
    return LV_OK;
}
typedef struct st { int fail; _Atomic uint64_t seq; _Atomic int calls; } st;
static lv_err ap(lv_store *s, const lv_store_log_append *sp,
                 lv_store_log_append_result *o, lv_diag *d)
{
    st *t = (st *)s;
    (void)d;
    memset(o, 0, sizeof(*o));
    o->struct_size = (uint32_t)sizeof(*o);
    o->writer_id = sp->writer_id;
    if (atomic_load(&t->fail) != 0) {
        o->outcome = (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED;
        return LV_E_NOT_READY;
    }
    atomic_fetch_add(&t->calls, 1);
    o->outcome = (uint32_t)LV_STORE_OUTCOME_COMPLETED;
    o->persisted = 1u;
    o->achieved_durability = sp->required_durability;
    o->sequence = atomic_fetch_add(&t->seq, 1) + 1u;
    return LV_OK;
}
static const lv_store_ops sops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .append_log = ap
};
static lv_cell_id cell(uint64_t i) { lv_cell_id c = {0xF6u, i, 1u}; return c; }
static lv_op_id op(uint64_t q) { lv_op_id o = {4u, 1u, q}; return o; }
static lv_fault_fact mkf(uint64_t seq)
{
    lv_fault_fact f;
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
    f.mode = (uint32_t)LV_MODE_RESTRICTED;
    f.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
    f.reason = LV_REASON_OUT_OF_SCOPE;
    f.category = (uint32_t)LV_FAULT_CAT_CONSTRAINT;
    f.effect_state = (uint32_t)LV_FAULT_EFFECT_NO;
    f.default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    f.actual_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    f.subject = cell(seq + 1u);
    f.domain = cell(seq + 1u);
    f.op = op(seq + 1u);
    f.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    f.evidence.version = 1u;
    f.evidence.data = (const uint8_t *)"ev";
    f.evidence.len = 2u;
    f.detail = "adv.fault";
    return f;
}

typedef struct warg {
    lv_faults *fs;
    int tid;
    int ok;
    int bad;
} warg;

static void *emit_worker(void *arg)
{
    warg *w = (warg *)arg;
    int i;
    for (i = 0; i < 8; ++i) {
        lv_fault_fact f = mkf((uint64_t)(w->tid * 100 + i));
        lv_fault_fact o;
        lv_diag d;
        memset(&o, 0, sizeof(o));
        memset(&d, 0, sizeof(d));
        if (lvmps_faults_ops_v1()->emit(w->fs, &f, &o, &d) == LV_OK &&
            o.fault_id != 0u) {
            w->ok++;
        } else {
            w->bad++;
        }
    }
    return NULL;
}

static lv_faults_config mkcfg(lv_arena *arena, st *ts, uint32_t facts,
                              uint32_t audits, uint32_t max_retries)
{
    lv_faults_config c;
    memset(&c, 0, sizeof(c));
    c.struct_size = (uint32_t)sizeof(c);
    c.arena = arena;
    c.store = &sops;
    c.store_handle = (lv_store *)ts;
    c.writer_id = 9u;
    c.max_facts = facts;
    c.max_audits = audits;
    c.max_pending_reports = 8u;
    c.report_policy.struct_size = (uint32_t)sizeof(c.report_policy);
    c.report_policy.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    c.report_policy.batch_limit = 4u;
    c.report_policy.max_pending = 4u;
    c.report_policy.max_retries = max_retries;
    c.clock = clk;
    return c;
}

int main(void)
{
    static _Alignas(64) uint8_t am[2u << 20];
    lv_arena *arena;
    lv_diag d;
    st ts;
    lv_faults_config cfg;
    lv_faults *fs = NULL;
    lv_err e;

    memset(&d, 0, sizeof(d));
    memset(&ts, 0, sizeof(ts));
    if (lvmps_arena_create(am, sizeof(am), &arena) != LV_OK) return 1;
    /* ---- concurrent emits ---- */
    cfg = mkcfg(arena, &ts, 64u, 2048u, 1u);
    e = lvmps_faults_ops_v1()->open(NULL, &cfg, &fs, &d);
    ck("open concurrent service", e == LV_OK, "open failed");
    {
        pthread_t th[8];
        warg w[8];
        int i;
        for (i = 0; i < 8; ++i) {
            w[i].fs = fs; w[i].tid = i; w[i].ok = 0; w[i].bad = 0;
            pthread_create(&th[i], NULL, emit_worker, &w[i]);
        }
        for (i = 0; i < 8; ++i) pthread_join(th[i], NULL);
        {
            int ok = 0, bad = 0;
            for (i = 0; i < 8; ++i) { ok += w[i].ok; bad += w[i].bad; }
            ck("concurrent emits: 64 facts, all succeed",
               ok == 64 && bad == 0, "emit lost/failed");
        }
    }
    {
        uint32_t n = 0u;
        uint32_t i, j;
        lv_fault_fact f;
        uint64_t ids[64];
        int dup = 0;
        e = lvmps_faults_ops_v1()->count_facts(fs, &n);
        ck("count_facts == 64", e == LV_OK && n == 64u, "count wrong");
        for (i = 0u; i < 64u && e == LV_OK; ++i) {
            memset(&f, 0, sizeof(f));
            e = lvmps_faults_ops_v1()->get_fact(fs, i, &f, &d);
            ids[i] = f.fault_id;
            if (f.fault_id == 0u || f.record_version != 2u) e = LV_E_INTERNAL;
        }
        for (i = 0u; i < 64u; ++i)
            for (j = i + 1u; j < 64u; ++j)
                if (ids[i] == ids[j]) dup = 1;
        ck("fact ids unique, nonzero, version 2", e == LV_OK && dup == 0,
           "duplicate ids");
        {
            lv_fault_audit_record arr[4096];
            uint32_t total = 0u;
            uint32_t cnt = 0u;
            uint32_t per = 0u;
            uint32_t badseq = 0u;
            uint32_t k;
            memset(arr, 0, sizeof(arr));
            e = lvmps_faults_ops_v1()->list_audit(fs, 0u, arr, 4096u, &cnt,
                                                  &d);
            (void)lvmps_faults_ops_v1()->count_audit(fs, 0u, &total);
            ck("audit list total consistent", e == LV_OK && cnt == total &&
               total >= 128u, "audit total wrong");
            e = lvmps_faults_ops_v1()->list_audit(fs, ids[0], arr, 4096u,
                                                  &per, &d);
            for (k = 0u; k < per; ++k) {
                if (arr[k].sequence != k + 1u) badseq = 1u;
            }
            ck("per-fact audit sequence dense from 1", e == LV_OK &&
               per >= 2u && badseq == 0u, "sequence wrong");
        }
        e = lvmps_faults_ops_v1()->emit(fs, &(lv_fault_fact){
                .struct_size = (uint32_t)sizeof(lv_fault_fact)},
            NULL, &d);
        ck("full fact table fails closed (args/invalid or arena full)",
           e == LV_E_INTERNAL || e == LV_E_ARENA_FULL,
           "invalid empty fact accepted");
        {
            lv_fault_fact f3 = mkf(9999u);
            lv_fault_fact o;
            memset(&o, 0, sizeof(o));
            e = lvmps_faults_ops_v1()->emit(fs, &f3, &o, &d);
            ck("emit beyond max_facts -> E_ARENA_FULL/FAULT_LOG_FULL",
               e == LV_E_ARENA_FULL && d.reason == LV_REASON_FAULT_LOG_FULL &&
                   o.fault_id == 0u,
               "over-capacity accepted");
            {
                lv_fault_fact_stats stats;
                memset(&stats, 0, sizeof(stats));
                (void)lvmps_faults_ops_v1()->stats(fs, &stats, &d);
                ck("emit_rejected_full counted", stats.emit_rejected_full >= 1u,
                   "stat missing");
            }
        }
    }
    lvmps_faults_ops_v1()->close(fs, &d);
    fs = NULL;

    /* ---- audit table full: append-only, fail closed, no overwrite ---- */
    memset(&ts, 0, sizeof(ts));
    cfg = mkcfg(arena, &ts, 4u, 2u, 1u);
    e = lvmps_faults_ops_v1()->open(NULL, &cfg, &fs, &d);
    ck("open small-audit service", e == LV_OK, "open failed");
    {
        lv_fault_fact f = mkf(1u);
        lv_fault_fact o;
        lv_fault_fact again;
        lv_fault_audit_record a;
        uint32_t n = 0u;
        memset(&o, 0, sizeof(o));
        e = lvmps_faults_ops_v1()->emit(fs, &f, &o, &d);
        ck("emit fills audit table exactly (DETECTED + report)",
           e == LV_OK && ts.calls == 1, "emit failed");
        memset(&a, 0, sizeof(a));
        a.struct_size = (uint32_t)sizeof(a);
        a.kind = (uint32_t)LV_FAULT_AUDIT_EVIDENCE_ADDED;
        a.fault_id = o.fault_id;
        a.detail = "audit.extra";
        e = lvmps_faults_ops_v1()->append_audit(fs, &a, NULL, &d);
        ck("append_audit on full audit table -> E_ARENA_FULL/CAPACITY",
           e == LV_E_ARENA_FULL && d.reason == LV_REASON_CAPACITY &&
               d.detail != NULL && strcmp(d.detail, "fault.capacity") == 0,
           "audit overflow not rejected");
        {
            lv_fault_fact f2 = mkf(2u);
            lv_fault_fact o2;
            memset(&o2, 0, sizeof(o2));
            e = lvmps_faults_ops_v1()->emit(fs, &f2, &o2, &d);
            ck("emit when audit full fails closed, fact not appended",
               e == LV_E_ARENA_FULL && o2.fault_id == 0u, "accepted");
        }
        e = lvmps_faults_ops_v1()->count_facts(fs, &n);
        ck("audit-full emit appended nothing; first fact intact",
           e == LV_OK && n == 1u &&
               lvmps_faults_ops_v1()->find_fact(fs, o.fault_id, &again, &d) ==
                   LV_OK &&
               again.fault_id == o.fault_id &&
               strcmp(again.detail, "adv.fault") == 0,
           "fact lost/overwritten");
    }
    lvmps_faults_ops_v1()->close(fs, &d);
    fs = NULL;

    /* ---- max_retries=0: flush does not retry, UNRECORDED stays ---- */
    memset(&ts, 0, sizeof(ts));
    cfg = mkcfg(arena, &ts, 4u, 64u, 0u);
    cfg.report_policy.max_retries = 0u;
    e = lvmps_faults_ops_v1()->open(NULL, &cfg, &fs, &d);
    {
        lv_fault_fact f = mkf(1u);
        lv_fault_fact o;
        lv_fault_report_result fr;
        memset(&o, 0, sizeof(o));
        memset(&fr, 0, sizeof(fr));
        atomic_store(&ts.fail, 1);
        e = lvmps_faults_ops_v1()->emit(fs, &f, &o, &d);
        ck("emit with store down -> FAILED report, fact recorded",
           e == LV_OK &&
               o.report_state == (uint32_t)LV_FAULT_REPORT_FAILED,
           "wrong report state");
        e = lvmps_faults_ops_v1()->flush_reports(fs, &fr, &d);
        ck("max_retries=0: flush does not retry, E_NOT_READY persisted=0",
           e == LV_E_NOT_READY && fr.attempted == 0u && fr.persisted == 0u &&
               fr.pending == 1u,
           "retry occurred despite max_retries=0");
        atomic_store(&ts.fail, 0);
        e = lvmps_faults_ops_v1()->flush_reports(fs, &fr, &d);
        ck("still no retry after store recovers when max_retries=0",
           e == LV_E_NOT_READY && fr.attempted == 0u && ts.calls == 0,
           "retry occurred");
    }
    lvmps_faults_ops_v1()->close(fs, &d);
    printf("[adv_m6a_fault_capacity] passed=%d failed=%d\n", gp, gf);
    return gf == 0 ? 0 : 1;
}

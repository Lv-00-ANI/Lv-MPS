/* LVMPS-NEG: reason=INTERNAL exit=1 side_effect=0 */
/* M6a negative test: full fault fact emit/args/table validation.
 * Primary rejection semantic: malformed fact/args rejected with
 * LV_REASON_INTERNAL (first check: wrong struct_size). */
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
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
static lv_err clk(void *c, lv_mono_time *o)
{
    (void)c;
    o->ns += 10u;
    o->boot_generation = 1u;
    return LV_OK;
}
typedef struct st { uint64_t seq; } st;
static lv_err ap(lv_store *s, const lv_store_log_append *sp,
                 lv_store_log_append_result *o, lv_diag *d)
{
    st *t = (st *)s;
    (void)d;
    memset(o, 0, sizeof(*o));
    o->struct_size = (uint32_t)sizeof(*o);
    o->outcome = (uint32_t)LV_STORE_OUTCOME_COMPLETED;
    o->persisted = 1u;
    o->achieved_durability = sp->required_durability;
    o->sequence = ++t->seq;
    return LV_OK;
}
static const lv_store_ops sops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .append_log = ap
};
static lv_cell_id cell(uint64_t i) { lv_cell_id c = {0xA7u, i, 1u}; return c; }
static lv_op_id op(uint64_t q) { lv_op_id o = {6u, 1u, q}; return o; }
static lv_fault_fact mkf(void)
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
    f.subject = cell(1u); f.domain = cell(1u); f.op = op(1u);
    f.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    f.evidence.version = 1u;
    f.evidence.data = (const uint8_t *)"e";
    f.evidence.len = 1u;
    f.detail = "neg.fault";
    return f;
}
static int args(const lv_diag *d)
{
    return d->status == LV_E_INTERNAL && d->detail != NULL &&
           strcmp(d->detail, "fault.args") == 0;
}

int main(void)
{
    static _Alignas(64) uint8_t am[1u << 20];
    lv_arena *arena;
    lv_faults *fs = NULL;
    lv_faults_config cfg;
    st ts;
    lv_diag d;
    lv_fault_fact base;
    lv_fault_fact f;
    lv_fault_fact o;
    lv_err e;
    uint32_t act = 0u;
    lv_fault_audit_record ar;
    char longbuf[300];

    memset(&ts, 0, sizeof(ts));
    memset(&d, 0, sizeof(d));
    if (lvmps_arena_create(am, sizeof(am), &arena) != LV_OK) return 1;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = arena; cfg.store = &sops; cfg.store_handle = (lv_store *)&ts;
    cfg.writer_id = 8u; cfg.max_facts = 2u; cfg.max_audits = 16u;
    cfg.max_pending_reports = 4u;
    cfg.report_policy.struct_size = (uint32_t)sizeof(cfg.report_policy);
    cfg.report_policy.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    cfg.report_policy.batch_limit = 4u; cfg.report_policy.max_pending = 4u;
    cfg.report_policy.max_retries = 1u; cfg.clock = clk;
    e = lvmps_faults_ops_v1()->open(NULL, &cfg, &fs, &d);
    ck("open", e == LV_OK && fs != NULL, "open failed");
    /* invalid open configurations */
    {
        lv_faults_config bad = cfg;
        lv_faults *x = NULL;
        bad.clock = NULL;
        e = lvmps_faults_ops_v1()->open(NULL, &bad, &x, &d);
        ck("open without clock rejected (args)", e == LV_E_INTERNAL &&
           args(&d) && x == NULL, "null clock accepted");
        bad = cfg; bad.max_facts = 0u;
        e = lvmps_faults_ops_v1()->open(NULL, &bad, &x, &d);
        ck("open max_facts=0 rejected (args)", e == LV_E_INTERNAL &&
           args(&d) && x == NULL, "zero capacity accepted");
        bad = cfg; bad.report_policy.batch_limit = 0u;
        e = lvmps_faults_ops_v1()->open(NULL, &bad, &x, &d);
        ck("open report_policy batch_limit=0 rejected (args)",
           e == LV_E_INTERNAL && args(&d), "zero batch accepted");
        bad = cfg; bad.writer_id = 0u;
        e = lvmps_faults_ops_v1()->open(NULL, &bad, &x, &d);
        ck("open writer_id=0 rejected (args)", e == LV_E_INTERNAL &&
           args(&d), "zero writer accepted");
    }
    base = mkf();
    {
        struct { const char *name; void (*mut)(lv_fault_fact *); } cases[14];
        (void)cases;
    }
#define NEG(name, mut)                                                     \
    do {                                                                   \
        f = base;                                                          \
        mut;                                                               \
        memset(&o, 0, sizeof(o));                                          \
        e = lvmps_faults_ops_v1()->emit(fs, &f, &o, &d);                   \
        ck(name, e == LV_E_INTERNAL && args(&d) && o.fault_id == 0u &&     \
                    ts.seq == 0u, "invalid fact accepted");                \
    } while (0)
    NEG("emit wrong struct_size rejected", f.struct_size = 8u);
    NEG("emit wrong record_version rejected", f.record_version = 1u);
    NEG("emit category 0 rejected", f.category = 0u);
    NEG("emit invalid phase rejected", f.phase = 9u);
    NEG("emit phase/effect mismatch rejected",
        f.phase = (uint32_t)LV_FAULT_PHASE_UNKNOWN;
        f.effect_state = (uint32_t)LV_FAULT_EFFECT_NO);
    NEG("emit default action off table rejected",
        f.phase = (uint32_t)LV_FAULT_PHASE_EFFECTIVE;
        f.effect_state = (uint32_t)LV_FAULT_EFFECT_OCCURRED;
        f.flags = (uint32_t)LV_FAULT_FACT_FLAG_BYPASS;
        f.default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
        f.actual_action = (uint32_t)LV_FAULT_ACTION_BLOCK);
    NEG("emit fallback without flag rejected",
        f.fallback_used = 1u);
    NEG("emit fallback actual!=default rejected",
        f.fallback_used = 1u;
        f.flags = (uint32_t)LV_FAULT_FACT_FLAG_FALLBACK_USED;
        f.actual_action = (uint32_t)LV_FAULT_ACTION_REPORT);
    NEG("emit reserved field rejected", f.reserved2 = 1u);
    NEG("emit BYPASS flag on blocked phase rejected",
        f.flags = (uint32_t)LV_FAULT_FACT_FLAG_BYPASS);
    NEG("emit invalid mode rejected", f.mode = 5u);
    NEG("emit unknown related fault rejected", f.related_fault_id = 77u);
    NEG("emit null evidence data with len rejected",
        f.evidence.data = NULL; f.evidence.len = 4u);
    NEG("emit off-table action NONE rejected", f.default_action = 0u);
    f = base;
    memset(longbuf, 'x', sizeof(longbuf));
    longbuf[sizeof(longbuf) - 1u] = '\0';
    f.detail = longbuf;
    e = lvmps_faults_ops_v1()->emit(fs, &f, &o, &d);
    ck("emit detail > MAX rejected (args)", e == LV_E_INTERNAL && args(&d) &&
       ts.seq == 0u, "oversized detail accepted");
    f = base;
    f.evidence.len = (size_t)LVMPS_FAULT_EVIDENCE_MAX + 1u;
    f.evidence.data = (const uint8_t *)longbuf;
    e = lvmps_faults_ops_v1()->emit(fs, &f, &o, &d);
    ck("emit evidence > MAX rejected (args)", e == LV_E_INTERNAL && args(&d) &&
       ts.seq == 0u, "oversized evidence accepted");
    NEG("emit invalid op rejected", f = base;
        f.op.sequence = 0u; f.op.issuance_domain = 0u;
        f.op.boot_generation = 0u; f.op.sequence = 5u);
    /* default_action query rejects invalid */
    e = lvmps_faults_ops_v1()->default_action(fs, 0u,
        (uint32_t)LV_MODE_RESTRICTED, (uint32_t)LV_FAULT_PHASE_BLOCKED, &act, &d);
    ck("default_action zero category rejected", e == LV_E_INTERNAL &&
       args(&d), "zero category accepted");
    e = lvmps_faults_ops_v1()->default_action(fs,
        (uint32_t)LV_FAULT_CAT_CONSTRAINT, 77u,
        (uint32_t)LV_FAULT_PHASE_BLOCKED, &act, &d);
    ck("default_action invalid mode rejected", e == LV_E_INTERNAL &&
       args(&d), "invalid mode accepted");
    e = lvmps_faults_ops_v1()->default_action(fs,
        (uint32_t)LV_FAULT_CAT_CONSTRAINT, (uint32_t)LV_MODE_RESTRICTED, 0u,
        &act, &d);
    ck("default_action invalid phase rejected", e == LV_E_INTERNAL &&
       args(&d), "invalid phase accepted");
    /* invalid audit inputs */
    memset(&ar, 0, sizeof(ar));
    ar.struct_size = (uint32_t)sizeof(ar);
    ar.kind = 0u; ar.fault_id = 1u;
    e = lvmps_faults_ops_v1()->append_audit(fs, &ar, NULL, &d);
    ck("append_audit kind NONE rejected (args)", e == LV_E_INTERNAL &&
       args(&d), "kind 0 accepted");
    ar.kind = (uint32_t)LV_FAULT_AUDIT_EVIDENCE_ADDED;
    e = lvmps_faults_ops_v1()->append_audit(fs, &ar, NULL, &d);
    ck("append_audit unknown fault rejected (fault.unknown)",
       e == LV_E_STALE_HANDLE && d.reason == LV_REASON_HANDLE_STALE &&
           d.detail != NULL && strcmp(d.detail, "fault.unknown") == 0,
       "unknown fault accepted");
    {
        lv_fault_report_status rs;
        memset(&rs, 0, sizeof(rs));
        e = lvmps_faults_ops_v1()->report_status(fs, 777u, &rs, &d);
        ck("report_status unknown fault rejected (fault.unknown)",
           e == LV_E_STALE_HANDLE && d.reason == LV_REASON_HANDLE_STALE &&
               d.detail != NULL && strcmp(d.detail, "fault.unknown") == 0 &&
               rs.fault_id == 0u,
           "unknown report_status accepted");
    }
    ar.struct_size = 0u;
    e = lvmps_faults_ops_v1()->append_audit(fs, &ar, NULL, &d);
    ck("append_audit bad struct_size rejected (args)", e == LV_E_INTERNAL &&
       args(&d), "bad audit accepted");
    /* fill facts: 2 valid then capacity error without report claim */
    f = base;
    memset(&o, 0, sizeof(o));
    e = lvmps_faults_ops_v1()->emit(fs, &f, &o, &d);
    ck("first valid emit", e == LV_OK && o.fault_id == 1u &&
       o.report_state == (uint32_t)LV_FAULT_REPORT_PERSISTED,
       "first emit failed");
    f = base;
    memset(&o, 0, sizeof(o));
    e = lvmps_faults_ops_v1()->emit(fs, &f, &o, &d);
    ck("second valid emit", e == LV_OK && o.fault_id == 2u, "second failed");
    f = base;
    memset(&o, 0, sizeof(o));
    e = lvmps_faults_ops_v1()->emit(fs, &f, &o, &d);
    ck("third emit beyond max_facts -> E_ARENA_FULL/FAULT_LOG_FULL",
       e == LV_E_ARENA_FULL && d.reason == LV_REASON_FAULT_LOG_FULL &&
           d.detail != NULL && strcmp(d.detail, "fault.capacity") == 0 &&
           o.fault_id == 0u && ts.seq == 2u,
       "capacity failed");
    lvmps_faults_ops_v1()->close(fs, &d);
    printf("[neg_m6a_fault_emit] passed=%d failed=%d\n", gp, gf);
    if (gf != 0) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=INTERNAL side_effect=0\n");
    return 1;
}

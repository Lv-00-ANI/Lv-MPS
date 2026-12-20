/* LVMPS-NEG: reason=OUT_OF_SCOPE exit=1 side_effect=0 */
/* M6a negative test: effect boundary/template/shadow/dispose/resolve refusals.
 * Primary rejection semantic: boundary/template/entry refusal with
 * LV_REASON_OUT_OF_SCOPE (first check: in-bound inverse without shadow). */
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const lv_faults_ops *lvmps_faults_ops_v1(void);
extern const lv_effect_ops *lvmps_effect_ops_v1(void);

static int gp = 0, gf = 0;
static void ck(const char *n, int c, const char *m)
{
    if (c) { gp++; printf("PASS %s\n", n); }
    else { gf++; printf("FAIL %s: %s\n", n, m); }
}
static int g_ns = 100;
static lv_err clk(void *c, lv_mono_time *o)
{
    (void)c;
    o->ns = (uint64_t)g_ns++;
    o->boot_generation = 1u;
    return LV_OK;
}
typedef struct st { uint64_t seq; } st;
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
    o->sequence = ++t->seq;
    return LV_OK;
}
static const lv_store_ops sops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .append_log = ap
};
static lv_cell_id cell(uint64_t i) { lv_cell_id c = {0xD4u, i, 1u}; return c; }
static lv_op_id op(uint64_t q) { lv_op_id o = {3u, 1u, q}; return o; }
static lv_effect_blob bl(const uint8_t *d, size_t n, uint32_t c)
{
    lv_effect_blob b;
    memset(&b, 0, sizeof(b));
    b.data = d; b.len = n; b.codec = c;
    b.digest = n ? lvmps_fnv1a64(d, n) : 0u;
    return b;
}
static lv_err inv(void *ctx, const lv_disposal_call *c, lv_disposal_call_result *o)
{
    (void)ctx; (void)c;
    memset(o, 0, sizeof(*o));
    o->struct_size = (uint32_t)sizeof(*o);
    o->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
    o->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
    return LV_OK;
}
static int dp(const lv_diag *d, lv_err e, lv_reason r, const char *det)
{
    return d->status == e && d->reason == r && d->detail != NULL &&
           strcmp(d->detail, det) == 0;
}

int main(void)
{
    static _Alignas(64) uint8_t am[4u << 20];
    lv_arena *arena;
    lv_faults *faults;
    lv_effects *fx;
    lv_faults_config fc;
    lv_effects_config ec;
    st ts;
    lv_diag d;
    lv_disposal_template tmpl, tbad, tout;
    lv_disposal_template_reg reg;
    lv_effect_domain_spec ds;
    lv_effect_domain dom;
    lv_effect_begin_request q;
    lv_effect_begin_result br;
    lv_effect_apply_request aq;
    lv_effect_apply_result ar;
    lv_effect_dispose_request dq;
    lv_effect_dispose_result dr;
    lv_effect_transfer tr;
    lv_effect_transfer_result tres;
    lv_effect_resolution rr;
    lv_effect_resolve_result rres;
    lv_independence_evidence ev;
    lv_effect_domain_close dc;
    uint8_t base[4] = {1, 2, 3, 4}, can[1] = {5}, cmp[2] = {6, 7}, imp[2] = {8, 9};
    uint64_t cid = 0u, rid = 0u;
    lv_err e;

    memset(&ts, 0, sizeof(ts));
    memset(&d, 0, sizeof(d));
    if (lvmps_arena_create(am, sizeof(am), &arena) != LV_OK) return 1;
    memset(&fc, 0, sizeof(fc));
    fc.struct_size = (uint32_t)sizeof(fc);
    fc.arena = arena; fc.store = &sops; fc.store_handle = (lv_store *)&ts;
    fc.writer_id = 3u; fc.max_facts = 32u; fc.max_audits = 128u;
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
    ec.writer_id = 3u; ec.max_templates = 8u; ec.max_domains = 8u;
    ec.max_contributions = 16u; ec.max_disposal_records = 16u;
    ec.max_evidence = 8u; ec.clock = clk;
    if (lvmps_effect_ops_v1()->open(NULL, &ec, &fx, &d) != LV_OK) return 1;

    memset(&tmpl, 0, sizeof(tmpl));
    tmpl.struct_size = (uint32_t)sizeof(tmpl);
    tmpl.flags = (uint32_t)LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED;
    tmpl.disposal_kind = (uint32_t)LV_EFFECT_DISPOSAL_INVERSE;
    tmpl.boundary = (uint32_t)LV_EFFECT_IN_BOUND;
    tmpl.reversibility = (uint32_t)LV_EFFECT_REVERSIBILITY_VERIFIED_INVERSE;
    tmpl.effect_kind = (uint32_t)LV_EFFECT_STATE;
    tmpl.shadow_required = 1u; tmpl.queryable = 1u; tmpl.idempotent = 0u;
    tmpl.template_id = 1u; tmpl.template_version = 1u;
    tmpl.target_domain = cell(2u); tmpl.responsible = "neg.worker";
    tmpl.impact = bl(imp, 2u, 1u);
    tmpl.entry.kind = (uint32_t)LV_EFFECT_ENTRY_KERNEL_SERVICE;
    tmpl.entry.path_class = (uint32_t)LV_DISPOSAL_FAST;
    tmpl.entry.api_version = 1u; tmpl.entry.entry_ref = "neg.inv";
    tmpl.entry.provider_id_hash = 0x44u; tmpl.entry.provider_version = 1u;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.tmpl = tmpl; reg.invoke = inv;
    e = lvmps_effect_ops_v1()->register_template(fx, &reg, NULL, &d);
    ck("valid template registers", e == LV_OK, "register failed");
    tbad = tmpl;
    tbad.template_id = 2u; tbad.shadow_required = 0u; tbad.flags = 0u;
    reg.tmpl = tbad;
    e = lvmps_effect_ops_v1()->register_template(fx, &reg, NULL, &d);
    ck("in-bound inverse without shadow rejected (boundary_mismatch)",
       e == LV_E_OUT_OF_SCOPE && dp(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   "effect.boundary_mismatch"),
       "bad declaration accepted");
    tbad = tmpl; tbad.template_id = 3u;
    tbad.effect_kind = (uint32_t)LV_EFFECT_EXTERNAL;
    reg.tmpl = tbad;
    e = lvmps_effect_ops_v1()->register_template(fx, &reg, NULL, &d);
    ck("external kind with in-bound inverse rejected",
       e == LV_E_OUT_OF_SCOPE && dp(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   "effect.boundary_mismatch"),
       "external in-bound accepted");
    tbad = tmpl; tbad.template_id = 4u; tbad.entry.provider_id_hash = 0u;
    reg.tmpl = tbad;
    e = lvmps_effect_ops_v1()->register_template(fx, &reg, NULL, &d);
    ck("template entry without provider identity rejected (entry_unavailable)",
       e == LV_E_OUT_OF_SCOPE && dp(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   "effect.entry_unavailable"),
       "bad entry accepted");
    tbad = tmpl; tbad.template_id = 5u; tbad.impact = bl(NULL, 0u, 0u);
    reg.tmpl = tbad;
    e = lvmps_effect_ops_v1()->register_template(fx, &reg, NULL, &d);
    ck("template without impact rejected (args)", e == LV_E_INTERNAL &&
       d.detail != NULL && strcmp(d.detail, "effect.args") == 0,
       "empty impact accepted");
    reg.struct_size = 0u; reg.tmpl = tmpl;
    e = lvmps_effect_ops_v1()->register_template(fx, &reg, NULL, &d);
    ck("bad reg struct_size rejected (args)", e == LV_E_INTERNAL &&
       d.detail != NULL && strcmp(d.detail, "effect.args") == 0,
       "bad args accepted");
    memset(&tout, 0, sizeof(tout));
    memset(&tbad, 0, sizeof(tbad));
    tbad.struct_size = (uint32_t)sizeof(tbad);
    tbad.flags = (uint32_t)LV_EFFECT_TEMPLATE_FLAG_EXTERNAL_FORWARD;
    tbad.disposal_kind = (uint32_t)LV_EFFECT_DISPOSAL_COMPENSATION;
    tbad.boundary = (uint32_t)LV_EFFECT_OUT_OF_BOUND;
    tbad.reversibility =
        (uint32_t)LV_EFFECT_REVERSIBILITY_FORWARD_COMPENSATION;
    tbad.effect_kind = (uint32_t)LV_EFFECT_EXTERNAL;
    tbad.template_id = 20u; tbad.template_version = 1u;
    tbad.target_domain = cell(2u); tbad.responsible = "neg.worker";
    tbad.impact = bl(imp, 2u, 1u);
    tbad.entry.kind = (uint32_t)LV_EFFECT_ENTRY_EXTERNAL_ADAPTER;
    tbad.entry.path_class = (uint32_t)LV_DISPOSAL_SLOW;
    tbad.entry.api_version = 1u; tbad.entry.entry_ref = "neg.comp";
    tbad.entry.provider_id_hash = 0x55u; tbad.entry.provider_version = 1u;
    reg.struct_size = (uint32_t)sizeof(reg); reg.tmpl = tbad;
    e = lvmps_effect_ops_v1()->register_template(fx, &reg, NULL, &d);
    ck("out-of-bound compensation template registers", e == LV_OK, "failed");

    memset(&ds, 0, sizeof(ds));
    ds.struct_size = (uint32_t)sizeof(ds);
    ds.owner = cell(1u); ds.instance = cell(2u); ds.task = cell(3u);
    ds.execution_generation = 1u; ds.responsible = "neg.worker";
    ds.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    e = lvmps_effect_ops_v1()->create_domain(fx, &ds, &dom, &d);
    ck("domain created", e == LV_OK, "domain failed");
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.effect_domain_id = dom.domain_id; q.domain = dom.owner;
    q.task = dom.task; q.instance = dom.instance;
    q.execution_generation = 1u; q.op = op(1u); q.template_id = 99u;
    q.template_version = 1u; q.target_ref = "neg.obj";
    q.version = 1u; q.recovery_version = 1u; q.responsible = "neg.worker";
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    e = lvmps_effect_ops_v1()->begin_operation(fx, &q, &br, &d);
    ck("missing template -> template_missing, no ids",
       e == LV_E_OUT_OF_SCOPE && dp(&d, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                                   "effect.template_missing") &&
           br.contribution_id == 0u && br.disposal_record_id == 0u,
       "missing template accepted");
    q.template_id = 1u;
    q.baseline = bl(base, 4u, 1u);
    q.canonical_input = bl(can, 1u, 1u);
    q.compensation = bl(cmp, 2u, 1u);
    e = lvmps_effect_ops_v1()->begin_operation(fx, &q, &br, &d);
    ck("in-bound with compensation -> boundary_mismatch, no ids",
       e == LV_E_OUT_OF_SCOPE && dp(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   "effect.boundary_mismatch") &&
           br.contribution_id == 0u,
       "contradiction accepted");
    q.compensation = bl(NULL, 0u, 0u);
    q.flags = (uint32_t)LV_EFFECT_BEGIN_FLAG_CONTEXT_LOCAL;
    q.required_durability = (uint32_t)LV_AT0_CONTEXT;
    e = lvmps_effect_ops_v1()->begin_operation(fx, &q, &br, &d);
    ck("AT0 without context-local template -> durability_insufficient",
       e == LV_E_OUT_OF_SCOPE && dp(&d, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                                   "effect.durability_insufficient"),
       "AT0 accepted");
    q.flags = 0u; q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    e = lvmps_effect_ops_v1()->begin_operation(fx, &q, &br, &d);
    ck("valid begin for negative further probes", e == LV_OK, "begin failed");
    cid = br.contribution_id; rid = br.disposal_record_id;
    {
        lv_effect_begin_request qbad = q;
        lv_effect_begin_result brbad;
        qbad.canonical_input = bl(cmp, 2u, 1u);
        memset(&brbad, 0xFF, sizeof(brbad));
        e = lvmps_effect_ops_v1()->begin_operation(fx, &qbad, &brbad, &d);
        ck("begin same op different content -> E_TYPE_MISMATCH/TYPE_MISMATCH/record_conflict, zero ids",
           e == LV_E_TYPE_MISMATCH && d.reason == LV_REASON_TYPE_MISMATCH &&
               d.detail != NULL &&
               strcmp(d.detail, "effect.record_conflict") == 0 &&
               brbad.contribution_id == 0u &&
               brbad.disposal_record_id == 0u,
           "conflict begin wrong reason/ids");
    }
    /* apply before shadow */
    memset(&aq, 0, sizeof(aq));
    aq.struct_size = (uint32_t)sizeof(aq);
    aq.contribution_id = cid; aq.disposal_record_id = rid;
    aq.op = op(1u); aq.outcome = (uint32_t)LV_FINISH_PERFORMED;
    aq.postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
    aq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    e = lvmps_effect_ops_v1()->apply_effect(fx, &aq, &ar, &d);
    ck("apply without shadow -> shadow_required, not APPLIED",
       e == LV_E_NOT_READY && dp(&d, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                 "effect.shadow_required") &&
           ar.state != (uint32_t)LV_CONTRIBUTION_APPLIED,
       "applied without shadow");
    /* dispose before apply -> state refusal zero exec */
    memset(&dq, 0, sizeof(dq));
    dq.struct_size = (uint32_t)sizeof(dq);
    dq.contribution_id = cid; dq.disposal_record_id = rid; dq.op = op(1u);
    dq.requester_id_hash = lvmps_fnv1a64("neg.worker", 10u);
    dq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    e = lvmps_effect_ops_v1()->dispose(fx, &dq, &dr, &d);
    ck("dispose REGISTERED -> skipped/state, zero execution",
       e == LV_E_NOT_READY && dr.attempts == 0u &&
           dr.outcome == (uint32_t)LV_EFFECT_DISPOSE_SKIPPED &&
           (dr.flags & (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_SKIPPED) != 0u &&
           dp(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "effect.state"),
       "registered disposed");
    /* resolve batch: unknown contribution rejects whole batch, zero change */
    memset(&rr, 0, sizeof(rr));
    rr.struct_size = (uint32_t)sizeof(rr);
    rr.contribution_id = cid; rr.disposal_record_id = rid; rr.op = op(1u);
    rr.execution_generation = 1u;
    rr.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
    rr.source = "neg.receipt";
    rr.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL; rr.evidence.version = 1u;
    rr.evidence.data = can; rr.evidence.len = 1u;
    {
        lv_effect_resolution batch[2];
        batch[0] = rr; batch[1] = rr;
        batch[1].contribution_id = 9999u;
        memset(&rres, 0, sizeof(rres));
        e = lvmps_effect_ops_v1()->resolve(fx, batch, 2u, &rres, &d);
        ck("resolve batch with unknown member -> whole batch rejected",
           e == LV_E_STALE_HANDLE && rres.accepted == 0u &&
               rres.conflicted == 0u,
           "partial batch applied");
        rr.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
        memset(&rres, 0, sizeof(rres));
        e = lvmps_effect_ops_v1()->resolve(fx, &rr, 1u, &rres, &d);
        ck("resolve UNKNOWN value rejected (args)",
           e == LV_E_INTERNAL && d.detail != NULL &&
               strcmp(d.detail, "effect.args") == 0,
           "unknown resolution accepted");
    }
    /* transfer without confirmation and wrong generation */
    memset(&tr, 0, sizeof(tr));
    tr.struct_size = (uint32_t)sizeof(tr);
    tr.scope = dom.owner; tr.domain_id = dom.domain_id;
    tr.execution_generation = 1u;
    tr.old_responsible = "neg.worker"; tr.new_responsible = "neg.other";
    tr.old_control_generation = 1u; tr.new_control_generation = 2u;
    tr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    e = lvmps_effect_ops_v1()->transfer_responsibility(fx, &tr, &tres, &d);
    ck("transfer unconfirmed -> handover_unconfirmed",
       e == LV_E_NOT_READY && dp(&d, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                 "effect.handover_unconfirmed") &&
           tres.transferred == 0u,
       "unconfirmed transfer accepted");
    tr.acceptance_ref = "neg.accept";
    tr.new_control_generation = 1u;
    e = lvmps_effect_ops_v1()->transfer_responsibility(fx, &tr, &tres, &d);
    ck("transfer same control generation -> handover_control",
       e == LV_E_CONSTRAINT_CHANGED &&
           dp(&d, LV_E_CONSTRAINT_CHANGED, LV_REASON_CONSTRAINT_CHANGED,
              "effect.handover_control"),
       "control reuse accepted");
    tr.new_control_generation = 2u;
    e = lvmps_effect_ops_v1()->transfer_responsibility(fx, &tr, &tres, &d);
    ck("transfer with no pending contribution -> handover_state",
       e == LV_E_OUT_OF_SCOPE && dp(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   "effect.handover_state"),
       "empty transfer accepted");
    /* independence evidence invalid */
    memset(&ev, 0, sizeof(ev));
    ev.struct_size = (uint32_t)sizeof(ev);
    ev.scale = (uint32_t)LV_EQUIV_CANONICAL_BYTES;
    ev.status = (uint32_t)LV_INDEPENDENCE_PROVEN;
    ev.a.contribution_id = cid; ev.b.contribution_id = cid;
    ev.observer = "neg.observer";
    ev.tests_run = (uint32_t)LV_INDEPENDENCE_TEST_FORWARD_COMMUTE;
    e = lvmps_effect_ops_v1()->put_independence_evidence(fx, &ev, NULL, &d);
    ck("PROVEN without mandatory observations -> evidence_conflict",
       e == LV_E_TYPE_MISMATCH && dp(&d, LV_E_TYPE_MISMATCH,
                                     LV_REASON_TYPE_MISMATCH,
                                     "effect.evidence_conflict"),
       "insufficient proof accepted");
    /* close domain with REGISTERED contribution refused */
    memset(&dc, 0, sizeof(dc));
    dc.struct_size = (uint32_t)sizeof(dc);
    dc.domain_id = dom.domain_id; dc.execution_generation = 1u;
    dc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    e = lvmps_effect_ops_v1()->close_domain(fx, &dc, NULL, &d);
    ck("close_domain with REGISTERED contribution -> domain_state",
       e == LV_E_NOT_READY && dp(&d, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                 "effect.domain_state"),
       "closed with registered intent");
    {
        lv_effect_domain tmpd;
        memset(&tmpd, 0, sizeof(tmpd));
        e = lvmps_effect_ops_v1()->get_domain(fx, 777u, &tmpd, &d);
        ck("get missing domain -> domain_missing stale",
           e == LV_E_STALE_HANDLE && dp(&d, LV_E_STALE_HANDLE,
                                        LV_REASON_HANDLE_STALE,
                                        "effect.domain_missing"),
           "missing domain code wrong");
    }
    printf("[neg_m6a_effect] passed=%d failed=%d\n", gp, gf);
    (void)tout;
    if (gf != 0) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

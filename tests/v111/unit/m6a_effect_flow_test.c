/* M6a unit test: effect domains, templates, shadow validation, apply,
 * inverse/compensation dispose, resolve, transfer, evidence and pending export. */
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>

#include "internal/effect/effect_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const lv_faults_ops *lvmps_faults_ops_v1(void);
extern const lv_effect_ops *lvmps_effect_ops_v1(void);

static int g_pass = 0;
static int g_fail = 0;
static void check(const char *name, int cond, const char *msg)
{
    if (cond) {
        g_pass++;
        printf("PASS %s\n", name);
    } else {
        g_fail++;
        printf("FAIL %s: %s\n", name, msg);
    }
}

static int g_ns = 5000;
static lv_err fake_clock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    out->ns = (uint64_t)g_ns;
    g_ns += 100;
    out->boot_generation = 1u;
    return LV_OK;
}

typedef struct tstore {
    int fail;
    int dur_fail;
    int calls;
    uint64_t seq;
} tstore;

static lv_err ts_append_log(lv_store *store, const lv_store_log_append *spec,
                            lv_store_log_append_result *out, lv_diag *diag)
{
    tstore *ts = (tstore *)store;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->writer_id = spec->writer_id;
    if (ts->fail != 0) {
        out->outcome = (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED;
        return LV_E_NOT_READY;
    }
    if (ts->dur_fail != 0) {
        out->outcome = (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED;
        return LV_E_OUT_OF_SCOPE;
    }
    ts->calls++;
    ts->seq++;
    out->outcome = (uint32_t)LV_STORE_OUTCOME_COMPLETED;
    out->achieved_durability = spec->required_durability;
    out->persisted = 1u;
    out->sequence = ts->seq;
    out->segment_id = 1u;
    return LV_OK;
}

static const lv_store_ops g_store_ops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .append_log = ts_append_log
};

typedef struct pctx {
    uint8_t real[8];
    uint8_t iso[8];
    uint8_t fp[4];
    uint8_t snap[8];
    uint8_t obs[8];
    int force_real_writes;
    int inverse_calls;
    int real_calls;
    int mode; /* 0 normal, 1 refused, 2 unknown, 3 partial, 4 failed */
} pctx;

static lv_err p_isolate(void *ctx, const lv_shadow_request *req,
                        lv_effect_blob *out, lv_diag *d)
{
    pctx *p = (pctx *)ctx;
    (void)req;
    (void)d;
    memcpy(p->iso, p->real, 8u);
    memset(out, 0, sizeof(*out));
    out->codec = 1u;
    out->data = p->iso;
    out->len = 8u;
    out->digest = lvmps_fnv1a64(p->iso, 8u);
    return LV_OK;
}

static lv_err p_apply_forward(void *ctx, lv_effect_blob isolated,
                              const lv_shadow_request *req,
                              lv_effect_blob *out_observed,
                              uint64_t *out_real_writes, lv_diag *d)
{
    pctx *p = (pctx *)ctx;
    size_t n = req->canonical_input.len;
    (void)d;
    if (isolated.data == NULL || isolated.len < 8u) {
        return LV_E_INTERNAL;
    }
    if (n > 0u && isolated.data[0] >= 0x80u) {
        p->iso[0] ^= req->canonical_input.data[0];
    } else {
        memcpy(p->obs, p->iso, 8u);
        p->obs[0] = (uint8_t)(p->obs[0] + (n > 0u ? req->canonical_input.data[0] : 1u));
    }
    memset(out_observed, 0, sizeof(*out_observed));
    out_observed->codec = 1u;
    out_observed->data = p->iso;
    out_observed->len = 8u;
    out_observed->digest = lvmps_fnv1a64(p->iso, 8u);
    *out_real_writes = p->force_real_writes != 0 ? 1u : 0u;
    return LV_OK;
}

static lv_err p_snapshot(void *ctx, lv_effect_blob target,
                         lv_effect_blob *out, lv_diag *d)
{
    pctx *p = (pctx *)ctx;
    (void)d;
    memcpy(p->snap, target.data, 8u);
    memset(out, 0, sizeof(*out));
    out->codec = 1u;
    out->data = p->snap;
    out->len = 8u;
    out->digest = lvmps_fnv1a64(p->snap, 8u);
    return LV_OK;
}

static lv_err p_compare(void *ctx, lv_effect_blob expected, lv_effect_blob actual,
                        uint64_t *out_equal, uint64_t *out_first, lv_diag *d)
{
    uint64_t i;
    uint64_t n;
    (void)ctx;
    (void)d;
    n = expected.len < actual.len ? expected.len : actual.len;
    *out_equal = expected.len == actual.len ? 1u : 0u;
    *out_first = 0u;
    for (i = 0u; i < n; ++i) {
        if (expected.data[i] != actual.data[i]) {
            *out_equal = 0u;
            *out_first = i;
            break;
        }
    }
    return LV_OK;
}

static lv_err p_fp(void *ctx, const lv_shadow_request *req,
                   lv_effect_blob *out, lv_diag *d)
{
    pctx *p = (pctx *)ctx;
    (void)req;
    (void)d;
    memset(out, 0, sizeof(*out));
    out->codec = 1u;
    out->data = p->fp;
    out->len = 4u;
    out->digest = lvmps_fnv1a64(p->fp, 4u);
    return LV_OK;
}

static lv_err p_release(void *ctx, lv_effect_blob iso, lv_diag *d)
{
    (void)ctx;
    (void)iso;
    (void)d;
    return LV_OK;
}

static lv_err p_invoke(void *ctx, const lv_disposal_call *call,
                       lv_disposal_call_result *out)
{
    pctx *p = (pctx *)ctx;
    lv_err err = LV_OK;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if ((call->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_SHADOW) != 0u) {
        if ((call->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_TRIAL_INVERSE) !=
            0u) {
            p->inverse_calls++;
            out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
            out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
            out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
            return LV_OK;
        }
        p->inverse_calls++;
        if (p->mode == 1) {
            out->outcome = (uint32_t)LV_EFFECT_DISPOSE_REFUSED;
            return LV_OK;
        }
        if (p->mode == 2) {
            out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNKNOWN;
            return LV_OK;
        }
        if (p->mode == 3) {
            out->outcome = (uint32_t)LV_EFFECT_DISPOSE_PARTIAL;
            out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_RESIDUAL;
            return LV_OK;
        }
        if (p->mode == 4) {
            out->outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
            return LV_OK;
        }
        if (call->shadow_target.data != NULL && call->baseline.data != NULL &&
            call->shadow_target.len >= call->baseline.len) {
            memcpy((void *)call->shadow_target.data, call->baseline.data,
                   call->baseline.len);
        }
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
        out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
        return LV_OK;
    }
    p->real_calls++;
    if (p->mode == 1) {
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_REFUSED;
        return LV_OK;
    }
    if (p->mode == 2) {
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNKNOWN;
        return LV_OK;
    }
    if (p->mode == 3) {
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_PARTIAL;
        out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_RESIDUAL;
        return LV_OK;
    }
    if (p->mode == 4) {
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
        out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_NO_CHANGE;
        return LV_OK;
    }
    if ((call->flags &
         (uint32_t)LV_DISPOSAL_CALL_FLAG_FORWARD_COMPENSATION) != 0u) {
        if (call->compensation.data != NULL && call->compensation.len > 0u) {
            p->real[0] = call->compensation.data[0];
        }
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED;
        out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED |
                     (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_EXTERNAL;
        out->observed.data = p->real;
        out->observed.len = 8u;
        return LV_OK;
    }
    if (call->baseline.data != NULL && call->baseline.len >= 8u) {
        memcpy(p->real, call->baseline.data, 8u);
    }
    out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
    out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
    out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
    out->observed.data = p->real;
    out->observed.len = 8u;
    (void)err;
    return LV_OK;
}

static lv_cell_id cell(uint64_t i)
{
    lv_cell_id c;
    c.realm = 0xB2u;
    c.instance = i;
    c.generation = 1u;
    return c;
}

static lv_op_id op(uint64_t seq)
{
    lv_op_id o;
    o.issuance_domain = 7u;
    o.boot_generation = 1u;
    o.sequence = seq;
    return o;
}

static lv_effect_blob blob(const uint8_t *d, size_t n, uint32_t codec)
{
    lv_effect_blob b;
    memset(&b, 0, sizeof(b));
    b.data = d;
    b.len = n;
    b.codec = codec;
    b.digest = n > 0u ? lvmps_fnv1a64(d, n) : 0u;
    return b;
}

typedef struct env {
    lv_arena *arena;
    tstore ts;
    lv_faults *faults;
    lv_effects *fx;
    pctx pc;
    lv_disposal_template tmpl_in;
    lv_disposal_template tmpl_out;
    lv_effect_domain dom;
    lv_effect_begin_result b1;
    uint8_t baseline[8];
    uint8_t canon[1];
    uint8_t comp[2];
    uint8_t impact[4];
    uint8_t evdata[4];
    uint8_t rdata[4];
    uint8_t wdata[4];
    uint8_t odata[4];
} env;

static lv_cell_id g_owner;
static lv_cell_id g_inst;
static lv_cell_id g_task;

static lv_err env_open(env *e)
{
    static _Alignas(64) uint8_t arena_mem[8u << 20];
    lv_faults_config fcfg;
    lv_effects_config ecfg;
    lv_diag diag;
    lv_err err;
    memset(e, 0, sizeof(*e));
    memset(&diag, 0, sizeof(diag));
    if (lvmps_arena_create(arena_mem, sizeof(arena_mem), &e->arena) != LV_OK) {
        return LV_E_INTERNAL;
    }
    g_owner = cell(1u);
    g_inst = cell(2u);
    g_task = cell(3u);
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.struct_size = (uint32_t)sizeof(fcfg);
    fcfg.arena = e->arena;
    fcfg.store = &g_store_ops;
    fcfg.store_handle = (lv_store *)&e->ts;
    fcfg.writer_id = 11u;
    fcfg.max_facts = 64u;
    fcfg.max_audits = 256u;
    fcfg.max_pending_reports = 8u;
    fcfg.report_policy.struct_size = (uint32_t)sizeof(fcfg.report_policy);
    fcfg.report_policy.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    fcfg.report_policy.batch_limit = 8u;
    fcfg.report_policy.max_pending = 8u;
    fcfg.report_policy.max_retries = 2u;
    fcfg.clock = fake_clock;
    err = lvmps_faults_ops_v1()->open(NULL, &fcfg, &e->faults, &diag);
    if (err != LV_OK) {
        return err;
    }
    memset(&ecfg, 0, sizeof(ecfg));
    ecfg.struct_size = (uint32_t)sizeof(ecfg);
    ecfg.arena = e->arena;
    ecfg.store = &g_store_ops;
    ecfg.store_handle = (lv_store *)&e->ts;
    ecfg.faults = lvmps_faults_ops_v1();
    ecfg.faults_handle = e->faults;
    ecfg.writer_id = 11u;
    ecfg.max_templates = 16u;
    ecfg.max_domains = 16u;
    ecfg.max_contributions = 64u;
    ecfg.max_disposal_records = 64u;
    ecfg.max_evidence = 16u;
    ecfg.default_timeout_ns = 0u;
    ecfg.clock = fake_clock;
    err = lvmps_effect_ops_v1()->open(NULL, &ecfg, &e->fx, &diag);
    if (err != LV_OK) {
        return err;
    }
    memset(e->baseline, 0, sizeof(e->baseline));
    e->baseline[0] = 0x10u;
    e->baseline[1] = 0x20u;
    e->baseline[7] = 0x70u;
    memcpy(e->pc.real, e->baseline, 8u);
    e->canon[0] = 0x03u;
    e->comp[0] = 0xC0u;
    e->comp[1] = 0x01u;
    memcpy(e->impact, "all!", 4u);
    e->evdata[0] = 1u;
    e->evdata[1] = 2u;
    e->evdata[2] = 3u;
    e->evdata[3] = 4u;
    memcpy(e->rdata, "read", 4u);
    memcpy(e->wdata, "writ", 4u);
    memcpy(e->odata, "obsv", 4u);
    memcpy(e->pc.fp, "FP01", 4u);
    return LV_OK;
}

static void env_close(env *e)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (e->fx != NULL) {
        lvmps_effect_ops_v1()->close(e->fx, &d);
    }
    if (e->faults != NULL) {
        lvmps_faults_ops_v1()->close(e->faults, &d);
    }
}

static void mk_in_template(env *e, lv_disposal_template *t, uint64_t id,
                           const char *scope)
{
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    t->flags = (uint32_t)LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED;
    t->disposal_kind = (uint32_t)LV_EFFECT_DISPOSAL_INVERSE;
    t->boundary = (uint32_t)LV_EFFECT_IN_BOUND;
    t->reversibility = (uint32_t)LV_EFFECT_REVERSIBILITY_VERIFIED_INVERSE;
    t->effect_kind = (uint32_t)LV_EFFECT_STATE;
    t->queryable = 1u;
    t->idempotent = 1u;
    t->shadow_required = 1u;
    t->template_id = id;
    t->template_version = 1u;
    t->target_domain = g_inst;
    t->idempotency_scope = scope;
    t->responsible = "worker.1";
    t->impact = blob(e->impact, 4u, 1u);
    t->entry.kind = (uint32_t)LV_EFFECT_ENTRY_KERNEL_SERVICE;
    t->entry.path_class = (uint32_t)LV_DISPOSAL_FAST;
    t->entry.api_version = 1u;
    t->entry.entry_ref = "inv.inbound";
    t->entry.provider_id_hash = UINT64_C(0x1234);
    t->entry.provider_version = 1u;
}

static void mk_out_template(env *e, lv_disposal_template *t, uint64_t id)
{
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    t->flags = (uint32_t)LV_EFFECT_TEMPLATE_FLAG_EXTERNAL_FORWARD;
    t->disposal_kind = (uint32_t)LV_EFFECT_DISPOSAL_COMPENSATION;
    t->boundary = (uint32_t)LV_EFFECT_OUT_OF_BOUND;
    t->reversibility =
        (uint32_t)LV_EFFECT_REVERSIBILITY_FORWARD_COMPENSATION;
    t->effect_kind = (uint32_t)LV_EFFECT_EXTERNAL;
    t->queryable = 1u;
    t->idempotent = 0u;
    t->shadow_required = 0u;
    t->template_id = id;
    t->template_version = 1u;
    t->target_domain = g_inst;
    t->responsible = "worker.1";
    t->impact = blob(e->impact, 4u, 1u);
    t->entry.kind = (uint32_t)LV_EFFECT_ENTRY_EXTERNAL_ADAPTER;
    t->entry.path_class = (uint32_t)LV_DISPOSAL_SLOW;
    t->entry.api_version = 1u;
    t->entry.entry_ref = "inv.outbound";
    t->entry.provider_id_hash = UINT64_C(0x5678);
    t->entry.provider_version = 1u;
}

static void mk_begin(env *e, lv_effect_begin_request *q, const lv_disposal_template *t,
                     uint64_t seq, const char *target, const char *scope,
                     const char *dedup)
{
    memset(q, 0, sizeof(*q));
    q->struct_size = (uint32_t)sizeof(*q);
    q->flags = 0u;
    q->effect_domain_id = e->dom.domain_id;
    q->domain = e->dom.owner;
    q->task = e->dom.task;
    q->instance = e->dom.instance;
    q->execution_generation = e->dom.execution_generation;
    q->op = op(seq);
    q->commit_ref = 500u + seq;
    q->template_id = t->template_id;
    q->template_version = t->template_version;
    q->target_ref = target;
    q->target_generation = 5u;
    q->expected_version = 9u;
    q->version = 3u;
    q->recovery_version = 1u;
    q->responsible = "worker.1";
    q->required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    q->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    q->evidence.version = 1u;
    q->evidence.data = e->evdata;
    q->evidence.len = 4u;
    if (t->boundary == (uint32_t)LV_EFFECT_IN_BOUND) {
        q->baseline = blob(e->baseline, 8u, 1u);
        q->canonical_input = blob(e->canon, 1u, 1u);
    } else {
        q->compensation = blob(e->comp, 2u, 1u);
        q->canonical_input = blob(e->canon, 1u, 1u);
    }
    q->read_set = blob(e->rdata, 4u, 1u);
    q->write_set = blob(e->wdata, 4u, 1u);
    q->observable = blob(e->odata, 4u, 1u);
    q->idempotency_scope = t->idempotent != 0u ? scope : NULL;
    q->dedup_key = t->idempotent != 0u ? dedup : NULL;
}

static int begin_new(env *e, const lv_disposal_template *t, uint64_t seq,
                     const char *target, lv_effect_begin_result *bres)
{
    lv_effect_begin_request q;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    mk_begin(e, &q, t, seq, target, t->idempotent != 0u ? t->idempotency_scope
                                                       : NULL,
             "dedup");
    if (lvmps_effect_ops_v1()->begin_operation(e->fx, &q, bres, &d) != LV_OK) {
        printf("begin %llu failed: %u %s\n", (unsigned long long)seq,
               (unsigned)d.status, d.detail == NULL ? "" : d.detail);
        return 0;
    }
    return 1;
}

static int do_shadow(env *e, uint64_t cid, uint64_t rid, lv_shadow_result *sr)
{
    lv_contribution_record c;
    lv_disposal_record r;
    lv_shadow_request q;
    lv_shadow_probe probe;
    lv_diag d;
    lv_err err;
    memset(&d, 0, sizeof(d));
    memset(&c, 0, sizeof(c));
    memset(&r, 0, sizeof(r));
    if (lvmps_effect_ops_v1()->get_contribution(e->fx, cid, &c, &d) != LV_OK ||
        lvmps_effect_ops_v1()->get_disposal_record(e->fx, rid, &r, &d) !=
            LV_OK) {
        return 0;
    }
    memset(&q, 0, sizeof(q));
    memset(&probe, 0, sizeof(probe));
    probe.struct_size = (uint32_t)sizeof(probe);
    probe.ctx = &e->pc;
    probe.isolate = p_isolate;
    probe.apply_forward = p_apply_forward;
    probe.snapshot = p_snapshot;
    probe.compare = p_compare;
    probe.fingerprint_unbound = p_fp;
    probe.release = p_release;
    q.struct_size = (uint32_t)sizeof(q);
    q.op = c.op;
    q.contribution_id = c.contribution_id;
    q.disposal_record_id = r.record_id;
    q.expected_record_generation = c.record_generation;
    q.template_id = c.disposal.template_id;
    q.template_version = c.disposal.template_version;
    q.template_hash = c.disposal.template_hash;
    q.effect_kind = c.effect_kind;
    q.boundary = c.boundary;
    q.target_ref = c.target_ref;
    q.target_ref_hash = c.target_ref_hash;
    q.target_generation = c.target_generation;
    q.expected_version = c.expected_version;
    q.canonical_input = r.canonical_input;
    q.baseline = r.baseline;
    q.unbound_fingerprint = blob(e->pc.fp, 4u, 1u);
    q.read_set = c.read_set;
    q.write_set = c.write_set;
    q.recovery_version = r.recovery_version;
    q.budget_steps = 100u;
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    q.probe = &probe;
    q.evidence = c.evidence;
    memset(sr, 0, sizeof(*sr));
    err = lvmps_effect_ops_v1()->shadow_validate(e->fx, &q, sr, &d);
    if (err != LV_OK) {
        printf("shadow failed: %u %s\n", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
        return 0;
    }
    return 1;
}

static lv_err do_apply(env *e, uint64_t cid, uint64_t rid, uint64_t shadow_ref,
                       uint32_t outcome, uint32_t post, uint32_t flags,
                       lv_effect_apply_result *ar, lv_diag *diag)
{
    lv_effect_apply_request q;
    lv_contribution_record c;
    memset(&c, 0, sizeof(c));
    (void)lvmps_effect_ops_v1()->get_contribution(e->fx, cid, &c, diag);
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.flags = flags;
    q.contribution_id = cid;
    q.disposal_record_id = rid;
    q.op = c.op;
    q.commit_ref = 900u;
    q.outcome = outcome;
    q.postcondition = post;
    q.shadow_ref = shadow_ref;
    q.observed = blob(e->odata, 4u, 1u);
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    q.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    q.evidence.version = 1u;
    q.evidence.data = e->evdata;
    q.evidence.len = 4u;
    return lvmps_effect_ops_v1()->apply_effect(e->fx, &q, ar, diag);
}

static lv_err do_dispose(env *e, uint64_t cid, uint64_t rid,
                         uint64_t requester_hash, lv_effect_dispose_result *dr,
                         lv_diag *diag)
{
    lv_effect_dispose_request q;
    lv_contribution_record c;
    memset(&c, 0, sizeof(c));
    (void)lvmps_effect_ops_v1()->get_contribution(e->fx, cid, &c, diag);
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.contribution_id = cid;
    q.disposal_record_id = rid;
    q.op = c.op;
    q.requester_id_hash = requester_hash;
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    q.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    q.evidence.version = 1u;
    q.evidence.data = e->evdata;
    q.evidence.len = 4u;
    return lvmps_effect_ops_v1()->dispose(e->fx, &q, dr, diag);
}

int main(void)
{
    env e;
    lv_diag d;
    lv_err err;
    lv_disposal_template_reg reg;
    lv_disposal_template tout;
    lv_effect_domain_spec spec;
    lv_effect_domain dom;
    lv_effect_domain_close dc;
    lv_effect_begin_request bq;
    lv_effect_begin_result br;
    lv_effect_apply_result ar;
    lv_shadow_result sr;
    lv_effect_dispose_result dr;
    lv_disposal_record rr;
    uint64_t h_worker1 = lvmps_fnv1a64("worker.1", 8u);
    uint64_t h_worker2 = lvmps_fnv1a64("worker.2", 8u);
    uint64_t c1 = 0u;
    uint64_t r1 = 0u;
    uint64_t c2 = 0u;
    uint64_t r2 = 0u;

    memset(&d, 0, sizeof(d));
    if (env_open(&e) != LV_OK) {
        printf("env open failed\n");
        return 1;
    }
    /* ---- template registration ---- */
    mk_in_template(&e, &e.tmpl_in, 100u, "idem.scope");
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.tmpl = e.tmpl_in;
    reg.invoke = p_invoke;
    reg.ctx = &e.pc;
    memset(&tout, 0, sizeof(tout));
    err = lvmps_effect_ops_v1()->register_template(e.fx, &reg, &tout, &d);
    check("register in-bound template",
          err == LV_OK && tout.template_id == 100u &&
              tout.content_hash != 0u && tout.entry.entry_ref_hash != 0u &&
              tout.responsible_hash == h_worker1,
          "template register failed");
    {
        lv_disposal_template same;
        memset(&same, 0, sizeof(same));
        err = lvmps_effect_ops_v1()->register_template(e.fx, &reg, &same, &d);
        check("template re-register identical is idempotent",
              err == LV_OK && same.content_hash == tout.content_hash,
              "not idempotent");
        reg.tmpl.impact = blob(e.impact, 3u, 1u);
        err = lvmps_effect_ops_v1()->register_template(e.fx, &reg, &same, &d);
        check("template same id/version different content -> template_conflict",
              err == LV_E_TYPE_MISMATCH &&
                  d.reason == LV_REASON_VERSION_MISMATCH && d.detail != NULL &&
                  strcmp(d.detail, "effect.template_conflict") == 0,
              "conflict not detected");
        reg.tmpl.impact = blob(e.impact, 4u, 1u);
    }
    {
        lv_disposal_template bad = e.tmpl_in;
        bad.template_id = 101u;
        bad.shadow_required = 0u;
        reg.tmpl = bad;
        err = lvmps_effect_ops_v1()->register_template(e.fx, &reg, &tout, &d);
        check("in-bound template without shadow -> boundary_mismatch",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                  strcmp(d.detail, "effect.boundary_mismatch") == 0,
              "bad template accepted");
        reg.tmpl = e.tmpl_in;
    }
    mk_out_template(&e, &e.tmpl_out, 200u);
    reg.tmpl = e.tmpl_out;
    err = lvmps_effect_ops_v1()->register_template(e.fx, &reg, &tout, &d);
    check("register out-of-bound external template", err == LV_OK,
          "out template register failed");
    {
        lv_disposal_template got;
        uint32_t cnt = 0u;
        memset(&got, 0, sizeof(got));
        err = lvmps_effect_ops_v1()->get_template(e.fx, 100u, 1u, &got, &d);
        check("get_template", err == LV_OK && got.content_hash ==
              lvmps_effect_template_content_hash(&got),
              "get template mismatch");
        err = lvmps_effect_ops_v1()->get_template(e.fx, 999u, 1u, &got, &d);
        check("get missing template -> template_missing",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                  strcmp(d.detail, "effect.template_missing") == 0,
              "missing template code wrong");
        err = lvmps_effect_ops_v1()->list_templates(e.fx, 0u, &got, 8u, &cnt,
                                                    &d);
        check("list_templates sees 2", err == LV_OK && cnt == 2u,
              "list count wrong");
    }
    /* ---- domain ---- */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.owner = g_owner;
    spec.instance = g_inst;
    spec.task = g_task;
    spec.execution_generation = 1u;
    spec.responsible = "worker.1";
    spec.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(&dom, 0, sizeof(dom));
    err = lvmps_effect_ops_v1()->create_domain(e.fx, &spec, &dom, &d);
    check("create domain",
          err == LV_OK && dom.domain_id != 0u &&
              dom.state == (uint32_t)LV_EFFECT_DOMAIN_OPEN &&
              dom.responsible_hash == h_worker1 &&
              dom.owner.instance == g_owner.instance,
          "domain create failed");
    e.dom = dom;
    {
        lv_effect_domain got;
        memset(&got, 0, sizeof(got));
        err = lvmps_effect_ops_v1()->get_domain(e.fx, dom.domain_id, &got, &d);
        check("get_domain", err == LV_OK && got.domain_id == dom.domain_id,
              "get domain failed");
    }
    /* ---- begin ---- */
    mk_begin(&e, &bq, &e.tmpl_in, 1u, "res.obj.1", "idem.scope/x", "dedup-1");
    memset(&br, 0, sizeof(br));
    err = lvmps_effect_ops_v1()->begin_operation(e.fx, &bq, &br, &d);
    c1 = br.contribution_id;
    r1 = br.disposal_record_id;
    check("begin registers intent before effect",
          err == LV_OK && br.state == (uint32_t)LV_CONTRIBUTION_REGISTERED &&
              br.record_state ==
                  (uint32_t)LV_DISPOSAL_RECORD_REGISTERED &&
              br.contribution_id != 0u && br.disposal_record_id != 0u &&
              br.record_generation == 1u && br.persisted == 1u &&
              br.achieved_durability >=
                  (uint32_t)LV_AT2_MULTI_FILE &&
              br.disposal.template_id == 100u &&
              br.disposal.record_id == br.disposal_record_id,
          "begin result wrong");
    e.b1 = br;
    {
        lv_effect_begin_result br2;
        memset(&br2, 0, sizeof(br2));
        err = lvmps_effect_ops_v1()->begin_operation(e.fx, &bq, &br2, &d);
        check("begin same op/content idempotent, ids stable",
              err == LV_OK &&
                  (br2.flags &
                   (uint32_t)LV_EFFECT_BEGIN_RESULT_FLAG_IDEMPOTENT) != 0u &&
                  br2.contribution_id == c1 &&
                  br2.disposal_record_id == r1 &&
                  br2.record_generation == br.record_generation,
              "idempotent begin wrong");
        bq.canonical_input = blob(e.impact, 4u, 1u);
        err = lvmps_effect_ops_v1()->begin_operation(e.fx, &bq, &br2, &d);
        check("begin same op different content -> E_TYPE_MISMATCH/TYPE_MISMATCH/record_conflict",
              err == LV_E_TYPE_MISMATCH &&
                  d.reason == LV_REASON_TYPE_MISMATCH && d.detail != NULL &&
                  strcmp(d.detail, "effect.record_conflict") == 0 &&
                  br2.contribution_id == 0u,
              "conflict begin wrong");
    }
    {
        lv_effect_begin_request q2;
        lv_effect_begin_result br2;
        mk_begin(&e, &q2, &e.tmpl_in, 2u, "res.obj.2", "idem.scope/x", "dedup-2");
        q2.baseline = blob(NULL, 0u, 0u);
        err = lvmps_effect_ops_v1()->begin_operation(e.fx, &q2, &br2, &d);
        check("in-bound begin without baseline -> baseline_missing",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                  strcmp(d.detail, "effect.baseline_missing") == 0 &&
                  br2.contribution_id == 0u,
              "missing baseline accepted");
        mk_begin(&e, &q2, &e.tmpl_in, 2u, "res.obj.2", "idem.scope/x", "dedup-2");
        q2.compensation = blob(e.comp, 2u, 1u);
        err = lvmps_effect_ops_v1()->begin_operation(e.fx, &q2, &br2, &d);
        check("in-bound begin with compensation -> boundary_mismatch",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                  strcmp(d.detail, "effect.boundary_mismatch") == 0,
              "contradictory declaration accepted");
        mk_begin(&e, &q2, &e.tmpl_in, 2u, "res.obj.2", "idem.scope/x", "dedup-2");
        q2.flags = (uint32_t)LV_EFFECT_BEGIN_FLAG_CONTEXT_LOCAL;
        q2.required_durability = (uint32_t)LV_AT0_CONTEXT;
        err = lvmps_effect_ops_v1()->begin_operation(e.fx, &q2, &br2, &d);
        check("AT0 without context-local template -> durability_insufficient",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                  strcmp(d.detail, "effect.durability_insufficient") == 0,
              "AT0 accepted without context local");
    }
    {
        lv_contribution_record got;
        lv_disposal_record gr;
        memset(&got, 0, sizeof(got));
        memset(&gr, 0, sizeof(gr));
        err = lvmps_effect_ops_v1()->get_contribution(e.fx, c1, &got, &d);
        check("contribution fields complete",
              err == LV_OK &&
                  (got.flags &
                   ((uint32_t)LV_CONTRIBUTION_FLAG_SHADOW_REQUIRED |
                    (uint32_t)LV_CONTRIBUTION_FLAG_QUERYABLE |
                    (uint32_t)LV_CONTRIBUTION_FLAG_IDEMPOTENT)) ==
                      ((uint32_t)LV_CONTRIBUTION_FLAG_SHADOW_REQUIRED |
                       (uint32_t)LV_CONTRIBUTION_FLAG_QUERYABLE |
                       (uint32_t)LV_CONTRIBUTION_FLAG_IDEMPOTENT) &&
                  strcmp(got.target_ref, "res.obj.1") == 0,
              "fields wrong");
        err = lvmps_effect_ops_v1()->get_disposal_record(e.fx, r1, &gr, &d);
        check("disposal record fixed per operation",
              err == LV_OK &&
                  gr.state == (uint32_t)LV_DISPOSAL_RECORD_REGISTERED &&
                  gr.baseline.len == 8u && gr.baseline.data != NULL &&
                  gr.baseline.data[0] == 0x10u &&
                  gr.canonical_input.len == 1u &&
                  gr.content_hash == lvmps_effect_record_content_hash(&gr),
              "record fields wrong");
        err = lvmps_effect_ops_v1()->get_contribution(e.fx, 9999u, &got, &d);
        check("missing contribution -> record_missing",
              err == LV_E_STALE_HANDLE && d.detail != NULL &&
                  strcmp(d.detail, "effect.record_missing") == 0,
              "missing record code wrong");
    }
    /* close with REGISTERED intent must fail */
    memset(&dc, 0, sizeof(dc));
    dc.struct_size = (uint32_t)sizeof(dc);
    dc.domain_id = e.dom.domain_id;
    dc.execution_generation = 1u;
    dc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(&dom, 0, sizeof(dom));
    err = lvmps_effect_ops_v1()->close_domain(e.fx, &dc, &dom, &d);
    check("close_domain refuses REGISTERED intent",
          err == LV_E_NOT_READY && d.detail != NULL &&
              strcmp(d.detail, "effect.domain_state") == 0,
          "closed with registered intent");
    /* ---- apply before shadow ---- */
    memset(&ar, 0, sizeof(ar));
    err = do_apply(&e, c1, r1, 0u, (uint32_t)LV_FINISH_PERFORMED,
                   (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED, 0u, &ar, &d);
    check("apply in-bound before shadow -> shadow_required, zero effect",
          err == LV_E_NOT_READY && d.detail != NULL &&
              strcmp(d.detail, "effect.shadow_required") == 0 &&
              e.pc.real[0] == 0x10u &&
              ar.state != (uint32_t)LV_CONTRIBUTION_APPLIED &&
              ar.state != (uint32_t)LV_CONTRIBUTION_UNKNOWN,
          "apply without shadow succeeded");
    /* ---- shadow failure: real writes nonzero -> zero real effect ---- */
    {
        lv_effect_begin_result b2;
        lv_shadow_result s2;
        if (!begin_new(&e, &e.tmpl_in, 2u, "res.obj.2", &b2)) {
            check("begin for shadow failure", 0, "begin failed");
        } else {
            c2 = b2.contribution_id;
            r2 = b2.disposal_record_id;
            e.pc.force_real_writes = 1;
            memset(&s2, 0, sizeof(s2));
            err = -1;
            {
                lv_contribution_record c;
                lv_disposal_record r;
                lv_shadow_request q;
                lv_shadow_probe probe;
                memset(&c, 0, sizeof(c));
                memset(&r, 0, sizeof(r));
                (void)lvmps_effect_ops_v1()->get_contribution(e.fx, b2.contribution_id, &c, &d);
                (void)lvmps_effect_ops_v1()->get_disposal_record(e.fx, b2.disposal_record_id, &r, &d);
                memset(&q, 0, sizeof(q));
                memset(&probe, 0, sizeof(probe));
                probe.struct_size = (uint32_t)sizeof(probe);
                probe.ctx = &e.pc;
                probe.isolate = p_isolate;
                probe.apply_forward = p_apply_forward;
                probe.snapshot = p_snapshot;
                probe.compare = p_compare;
                probe.fingerprint_unbound = p_fp;
                probe.release = p_release;
                q.struct_size = (uint32_t)sizeof(q);
                q.op = c.op;
                q.contribution_id = c.contribution_id;
                q.disposal_record_id = r.record_id;
                q.expected_record_generation = c.record_generation;
                q.template_id = c.disposal.template_id;
                q.template_version = c.disposal.template_version;
                q.template_hash = c.disposal.template_hash;
                q.effect_kind = c.effect_kind;
                q.boundary = c.boundary;
                q.target_ref = c.target_ref;
                q.target_ref_hash = c.target_ref_hash;
                q.target_generation = c.target_generation;
                q.expected_version = c.expected_version;
                q.canonical_input = r.canonical_input;
                q.baseline = r.baseline;
                q.unbound_fingerprint = blob(e.pc.fp, 4u, 1u);
                q.read_set = c.read_set;
                q.write_set = c.write_set;
                q.recovery_version = r.recovery_version;
                q.budget_steps = 100u;
                q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
                q.probe = &probe;
                err = lvmps_effect_ops_v1()->shadow_validate(e.fx, &q, &s2, &d);
            }
            e.pc.force_real_writes = 0;
            check("shadow real_writes!=0 fails closed, zero real writes",
                  err == LV_E_OUT_OF_SCOPE && s2.passed == 0u &&
                      s2.real_writes == 1u &&
                      (s2.flags &
                       (uint32_t)LV_SHADOW_RESULT_FLAG_REAL_WRITES_NONZERO) !=
                          0u &&
                      d.detail != NULL &&
                      strcmp(d.detail, "effect.shadow_writes") == 0 &&
                      e.pc.real[0] == 0x10u && s2.shadow_ref == 0u,
                  "real write shadow accepted");
            (void)lvmps_effect_ops_v1()->get_disposal_record(e.fx,
                b2.disposal_record_id, &rr, &d);
            check("shadow failure leaves record REGISTERED",
                  rr.state == (uint32_t)LV_DISPOSAL_RECORD_REGISTERED,
                  "record state changed on failed shadow");
        }
    }
    /* Cancel the shadow-failure contribution as known no-effect so the
     * domain can later close. */
    if (c2 != 0u) {
        lv_effect_apply_result ac;
        memset(&ac, 0, sizeof(ac));
        err = do_apply(&e, c2, r2, 0u, (uint32_t)LV_FINISH_NOT_PERFORMED,
                       (uint32_t)LV_EFFECT_POSTCONDITION_NOT_CHECKED,
                       (uint32_t)LV_EFFECT_APPLY_FLAG_NO_EFFECT_KNOWN, &ac,
                       &d);
        check("NOT_PERFORMED with known no-effect -> CANCELLED",
              err == LV_OK &&
                  ac.state == (uint32_t)LV_CONTRIBUTION_CANCELLED &&
                  ac.record_state == (uint32_t)LV_DISPOSAL_RECORD_CANCELLED &&
                  (ac.flags &
                   (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_CANCELLED) != 0u,
              "cancel path wrong");
    }
    /* ---- shadow success ---- */
    e.pc.mode = 0;
    memcpy(e.pc.real, e.baseline, 8u);
    memset(&sr, 0, sizeof(sr));
    err = do_shadow(&e, c1, r1, &sr) ? LV_OK : LV_E_INTERNAL;
    check("shadow nine-step passes with zero real writes",
          err == LV_OK && sr.passed == 1u &&
              sr.steps_done == (uint32_t)LV_SHADOW_STEP_REQUIRED_SHADOW &&
              sr.real_writes == 0u && sr.inverse_callable == 1u &&
              sr.baseline_matched == 1u && sr.unbound_unchanged == 1u &&
              sr.shadow_ref != 0u && sr.record_generation == 2u &&
              sr.target_generation == 5u && sr.expected_version == 9u &&
              e.pc.real[0] == 0x10u && e.pc.inverse_calls >= 2,
          "shadow result wrong");
    {
        lv_contribution_record c;
        lv_disposal_record rrx;
        memset(&c, 0, sizeof(c));
        memset(&rrx, 0, sizeof(rrx));
        (void)lvmps_effect_ops_v1()->get_contribution(e.fx, c1, &c, &d);
        (void)lvmps_effect_ops_v1()->get_disposal_record(e.fx, r1, &rrx, &d);
        check("shadow ref stored in both records",
              (c.flags & (uint32_t)LV_CONTRIBUTION_FLAG_SHADOW_PASSED) != 0u &&
                  c.shadow_ref == sr.shadow_ref && rrx.shadow_ref == sr.shadow_ref &&
                  rrx.state == (uint32_t)LV_DISPOSAL_RECORD_SHADOW_VALIDATED &&
                  rrx.record_generation == 2u && c.record_generation == 2u,
              "shadow not recorded");
    }
    /* wrong shadow ref -> stale */
    memset(&ar, 0, sizeof(ar));
    err = do_apply(&e, c1, r1, sr.shadow_ref + 100u,
                   (uint32_t)LV_FINISH_PERFORMED,
                   (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED, 0u, &ar, &d);
    check("apply wrong shadow ref -> shadow_stale",
          err == LV_E_CONSTRAINT_CHANGED && d.detail != NULL &&
              strcmp(d.detail, "effect.shadow_stale") == 0 &&
              e.pc.real[0] == 0x10u,
          "stale shadow accepted");
    /* ---- apply ---- */
    memset(&ar, 0, sizeof(ar));
    err = do_apply(&e, c1, r1, sr.shadow_ref,
                   (uint32_t)LV_FINISH_PERFORMED,
                   (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED, 0u, &ar, &d);
    check("apply recorded once after shadow",
          err == LV_OK && ar.state == (uint32_t)LV_CONTRIBUTION_APPLIED &&
              ar.record_state == (uint32_t)LV_DISPOSAL_RECORD_APPLIED &&
              ar.record_generation == 3u && ar.persisted == 1u &&
              ar.shadow_ref == sr.shadow_ref,
          "apply failed");
    {
        lv_effect_apply_result ar2;
        memset(&ar2, 0, sizeof(ar2));
        err = do_apply(&e, c1, r1, sr.shadow_ref,
                       (uint32_t)LV_FINISH_PERFORMED,
                       (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED, 0u, &ar2,
                       &d);
        check("apply repeat same outcome idempotent",
              err == LV_OK &&
                  (ar2.flags &
                   (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_IDEMPOTENT) != 0u &&
                  ar2.state == (uint32_t)LV_CONTRIBUTION_APPLIED &&
                  ar2.record_generation == ar.record_generation,
              "apply repeat wrong");
        err = do_apply(&e, c1, r1, sr.shadow_ref,
                       (uint32_t)LV_FINISH_UNKNOWN,
                       (uint32_t)LV_EFFECT_POSTCONDITION_NOT_CHECKED, 0u, &ar2,
                       &d);
        check("apply different outcome -> state_conflict",
              err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
                  strcmp(d.detail, "effect.state_conflict") == 0,
              "conflicting apply accepted");
    }
    /* ---- dispose refusals ---- */
    memset(&dr, 0, sizeof(dr));
    {
        int before = e.pc.real_calls;
        err = do_dispose(&e, c1, r1, h_worker2, &dr, &d);
        check("dispose by non-responsible -> not_responsible, zero call",
              err == LV_E_OWNER_MISMATCH && dr.outcome ==
                  (uint32_t)LV_EFFECT_DISPOSE_REFUSED &&
                  (dr.flags &
                   (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_RESPONSIBLE) !=
                      0u &&
                  e.pc.real_calls == before &&
                  d.detail != NULL &&
                  strcmp(d.detail, "effect.not_responsible") == 0,
              "not responsible not refused");
    }
    check("domain unchanged before dispose", e.pc.real[0] == 0x10u, "real changed");
    /* ---- dispose success ---- */
    {
        int before = e.pc.real_calls;
        memset(&dr, 0, sizeof(dr));
        err = do_dispose(&e, c1, r1, h_worker1, &dr, &d);
        check("dispose in-bound executes inverse and verifies",
              err == LV_OK && dr.outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE &&
                  dr.state == (uint32_t)LV_CONTRIBUTION_UNDONE &&
                  dr.record_state == (uint32_t)LV_DISPOSAL_RECORD_DISPOSED &&
                  dr.attempts == 1u && dr.postcondition ==
                      (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED &&
                  (dr.flags & (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_VERIFIED) != 0u &&
                  e.pc.real_calls == before + 1 && e.pc.real[0] == 0x10u &&
                  e.pc.real[7] == 0x70u,
              "dispose failed");
        memset(&dr, 0, sizeof(dr));
        err = do_dispose(&e, c1, r1, h_worker1, &dr, &d);
        check("second dispose ALREADY_DONE, no second execution",
              err == LV_OK &&
                  dr.outcome == (uint32_t)LV_EFFECT_DISPOSE_ALREADY_DONE &&
                  (dr.flags &
                   (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_ALREADY_DONE) != 0u &&
                  e.pc.real_calls == before + 1,
              "double dispose executed");
    }
    /* ---- out-of-bound compensation ---- */
    {
        lv_effect_begin_result bo;
        lv_effect_apply_result ao;
        lv_effect_dispose_result od;
        memset(&bo, 0, sizeof(bo));
        mk_begin(&e, &bq, &e.tmpl_out, 3u, "res.out.1", NULL, NULL);
        err = lvmps_effect_ops_v1()->begin_operation(e.fx, &bq, &bo, &d);
        check("begin out-of-bound effect",
              err == LV_OK && bo.persisted == 1u &&
                  (bo.flags & (uint32_t)LV_EFFECT_BEGIN_RESULT_FLAG_IDEMPOTENT) == 0u,
              "begin out failed");
        e.pc.real[0] = 0x10u;
        memset(&ao, 0, sizeof(ao));
        err = do_apply(&e, bo.contribution_id, bo.disposal_record_id, 0u,
                       (uint32_t)LV_FINISH_PERFORMED,
                       (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED, 0u, &ao, &d);
        check("out-of-bound apply needs no shadow",
              err == LV_OK &&
                  ao.state == (uint32_t)LV_CONTRIBUTION_APPLIED,
              "out apply failed");
        memset(&od, 0, sizeof(od));
        err = do_dispose(&e, bo.contribution_id, bo.disposal_record_id,
                         h_worker1, &od, &d);
        check("out-of-bound dispose is forward compensation, not undo",
              err == LV_OK &&
                  od.outcome ==
                      (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED &&
                  od.state == (uint32_t)LV_CONTRIBUTION_COMPENSATED &&
                  od.record_state ==
                      (uint32_t)LV_DISPOSAL_RECORD_DISPOSED &&
                  (od.flags &
                   (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_EXTERNAL_FORWARD) !=
                      0u &&
                  e.pc.real[0] == 0xC0u,
              "compensation wrong");
    }
    /* ---- shared write without exclusive recovery right ---- */
    {
        lv_effect_begin_result bs;
        lv_effect_apply_result as;
        lv_shadow_result ss;
        lv_effect_dispose_result ds;
        memset(&bs, 0, sizeof(bs));
        mk_begin(&e, &bq, &e.tmpl_in, 4u, "res.obj.shared", "idem.scope/x",
                 "dedup-shared");
        bq.flags = (uint32_t)LV_EFFECT_BEGIN_FLAG_SHARED_WRITE;
        err = lvmps_effect_ops_v1()->begin_operation(e.fx, &bq, &bs, &d);
        check("begin shared-write contribution", err == LV_OK, "begin failed");
        memcpy(e.pc.real, e.baseline, 8u);
        check("shadow shared-write contribution",
              do_shadow(&e, bs.contribution_id, bs.disposal_record_id, &ss),
              "shadow failed");
        err = do_apply(&e, bs.contribution_id, bs.disposal_record_id,
                       ss.shadow_ref, (uint32_t)LV_FINISH_PERFORMED,
                       (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED, 0u, &as,
                       &d);
        check("apply shared-write contribution", err == LV_OK, "apply failed");
        memset(&ds, 0, sizeof(ds));
        {
            int before = e.pc.real_calls;
            lv_contribution_record c;
            lv_disposal_record r;
            memset(&c, 0, sizeof(c));
            memset(&r, 0, sizeof(r));
            (void)lvmps_effect_ops_v1()->get_contribution(e.fx,
                bs.contribution_id, &c, &d);
            (void)lvmps_effect_ops_v1()->get_disposal_record(e.fx,
                bs.disposal_record_id, &r, &d);
            err = do_dispose(&e, bs.contribution_id, bs.disposal_record_id,
                             h_worker1, &ds, &d);
            check("dispose shared write without exclusive right refused, zero exec",
                  err == LV_E_OUT_OF_SCOPE &&
                      ds.outcome == (uint32_t)LV_EFFECT_DISPOSE_REFUSED &&
                      (ds.flags &
                       (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_SHARED_WRITE_BLOCKED) !=
                          0u &&
                      e.pc.real_calls == before && c.state ==
                          (uint32_t)LV_CONTRIBUTION_APPLIED &&
                      d.detail != NULL &&
                      strcmp(d.detail, "effect.shared_write_no_exclusive") ==
                          0,
                  "shared write disposed silently");
        }
    }
    /* ---- UNKNOWN + resolve COMMITTED + dispose; resolve conflicts; rollback ---- */
    {
        lv_effect_begin_result bu;
        lv_effect_apply_result au;
        lv_effect_resolution res;
        lv_effect_resolve_result rrres;
        lv_effect_dispose_result dd;
        uint64_t cu;
        uint64_t ru;
        int before;
        uint8_t ev2[4] = {9, 8, 7, 6};
        memset(&bu, 0, sizeof(bu));
        if (!begin_new(&e, &e.tmpl_out, 5u, "res.out.unknown", &bu)) {
            check("begin unknown out", 0, "begin failed");
        }
        cu = bu.contribution_id;
        ru = bu.disposal_record_id;
        memset(&au, 0, sizeof(au));
        err = do_apply(&e, cu, ru, 0u, (uint32_t)LV_FINISH_UNKNOWN,
                       (uint32_t)LV_EFFECT_POSTCONDITION_NOT_CHECKED, 0u, &au,
                       &d);
        check("apply UNKNOWN -> UNKNOWN/PENDING, responsibility retained",
              err == LV_OK && au.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN &&
                  au.record_state == (uint32_t)LV_DISPOSAL_RECORD_PENDING &&
                  (au.flags &
                   (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_UNKNOWN) != 0u,
              "unknown apply wrong");
        before = e.pc.real_calls;
        memset(&dd, 0, sizeof(dd));
        err = do_dispose(&e, cu, ru, h_worker1, &dd, &d);
        check("dispose UNKNOWN -> pending_no_retry, zero exec",
              err == LV_E_NOT_READY &&
                  dd.outcome == (uint32_t)LV_EFFECT_DISPOSE_REFUSED &&
                  (dd.flags &
                   (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_PENDING_RETAINED) !=
                      0u &&
                  e.pc.real_calls == before && d.detail != NULL &&
                  strcmp(d.detail, "effect.pending_no_retry") == 0,
              "unknown disposed");
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        res.contribution_id = cu;
        res.disposal_record_id = ru;
        res.op = op(5u);
        res.execution_generation = 1u;
        res.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
        res.target_ref = "res.out.unknown";
        res.expected_version = 9u;
        res.source = "external.receipt";
        res.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
        res.evidence.version = 1u;
        res.evidence.data = e.evdata;
        res.evidence.len = 4u;
        memset(&rrres, 0, sizeof(rrres));
        err = lvmps_effect_ops_v1()->resolve(e.fx, &res, 1u, &rrres, &d);
        check("resolve COMMITTED upgrades UNKNOWN to APPLIED",
              err == LV_OK && rrres.accepted == 1u && rrres.conflicted == 0u,
              "resolve failed");
        {
            lv_contribution_record c;
            memset(&c, 0, sizeof(c));
            (void)lvmps_effect_ops_v1()->get_contribution(e.fx, cu, &c, &d);
            check("resolved contribution flags/evidence",
                  c.state == (uint32_t)LV_CONTRIBUTION_APPLIED &&
                      (c.flags &
                       (uint32_t)LV_CONTRIBUTION_FLAG_RESOLVED_COMMITTED) !=
                          0u &&
                      c.resolution == (uint32_t)LV_RESOLUTION_COMMITTED &&
                      c.resolution_source != NULL &&
                      strcmp(c.resolution_source, "external.receipt") == 0 &&
                      c.resolution_evidence.len == 4u,
                  "resolution fields wrong");
        }
        memset(&rrres, 0, sizeof(rrres));
        err = lvmps_effect_ops_v1()->resolve(e.fx, &res, 1u, &rrres, &d);
        check("resolve identical repeat idempotent",
              err == LV_OK && rrres.idempotent == 1u && rrres.accepted == 0u,
              "resolve not idempotent");
        res.source = "external.other";
        res.evidence.data = ev2;
        res.evidence.digest = lvmps_fnv1a64(ev2, 4u);
        memset(&rrres, 0, sizeof(rrres));
        err = lvmps_effect_ops_v1()->resolve(e.fx, &res, 1u, &rrres, &d);
        check("conflicting resolution isolated, prior preserved",
              err == LV_E_TYPE_MISMATCH &&
                  d.reason == LV_REASON_VERSION_MISMATCH &&
                  d.detail != NULL &&
                  strcmp(d.detail, "effect.resolve_conflict") == 0 &&
                  rrres.conflicted == 1u &&
                  (rrres.flags &
                   (uint32_t)LV_EFFECT_RESOLVE_RESULT_FLAG_CONFLICT_ISOLATED) !=
                      0u &&
                  rrres.first_conflict_contribution == cu,
              "conflict not isolated");
        {
            lv_contribution_record c;
            memset(&c, 0, sizeof(c));
            (void)lvmps_effect_ops_v1()->get_contribution(e.fx, cu, &c, &d);
            check("conflict keeps prior resolution/evidence and isolates",
                  c.resolution == (uint32_t)LV_RESOLUTION_COMMITTED &&
                      c.resolution_source != NULL &&
                      strcmp(c.resolution_source, "external.receipt") == 0 &&
                      c.resolution_evidence.len == 4u &&
                      c.state == (uint32_t)LV_CONTRIBUTION_ISOLATED,
                  "prior resolution lost");
        }
        memset(&dd, 0, sizeof(dd));
        err = do_dispose(&e, cu, ru, h_worker1, &dd, &d);
        check("dispose ISOLATED contribution refused",
              err == LV_E_OUT_OF_SCOPE &&
                  (dd.flags &
                   (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_ISOLATED_DOMAIN) !=
                      0u &&
                  d.detail != NULL && strcmp(d.detail, "effect.isolated") == 0,
              "isolated disposed");
    }
    /* rollback: UNKNOWN -> ROLLED_BACK => UNDONE/COMPENSATED, never CANCELLED */
    {
        lv_effect_begin_result bb;
        lv_effect_apply_result ab;
        lv_effect_resolution res;
        lv_effect_resolve_result rrres;
        uint64_t cb;
        uint64_t rb;
        if (!begin_new(&e, &e.tmpl_out, 6u, "res.out.rollback", &bb)) {
            check("begin rollback out", 0, "begin failed");
        }
        cb = bb.contribution_id;
        rb = bb.disposal_record_id;
        memset(&ab, 0, sizeof(ab));
        err = do_apply(&e, cb, rb, 0u, (uint32_t)LV_FINISH_UNKNOWN,
                       (uint32_t)LV_EFFECT_POSTCONDITION_NOT_CHECKED, 0u, &ab,
                       &d);
        check("apply second UNKNOWN", err == LV_OK &&
              ab.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN, "apply failed");
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        res.contribution_id = cb;
        res.disposal_record_id = rb;
        res.op = op(6u);
        res.execution_generation = 1u;
        res.resolution = (uint32_t)LV_RESOLUTION_ROLLED_BACK;
        res.source = "external.compensation";
        res.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
        res.evidence.version = 1u;
        res.evidence.data = e.evdata;
        res.evidence.len = 4u;
        memset(&rrres, 0, sizeof(rrres));
        err = lvmps_effect_ops_v1()->resolve(e.fx, &res, 1u, &rrres, &d);
        check("resolve ROLLED_BACK accepted", err == LV_OK &&
              rrres.accepted == 1u, "rollback resolve failed");
        {
            lv_contribution_record c;
            lv_disposal_record rrb;
            memset(&c, 0, sizeof(c));
            memset(&rrb, 0, sizeof(rrb));
            (void)lvmps_effect_ops_v1()->get_contribution(e.fx, cb, &c, &d);
            (void)lvmps_effect_ops_v1()->get_disposal_record(e.fx, rb, &rrb, &d);
            check("ROLLED_BACK = happened and compensated, never CANCELLED",
                  c.state == (uint32_t)LV_CONTRIBUTION_COMPENSATED &&
                      c.state != (uint32_t)LV_CONTRIBUTION_CANCELLED &&
                      (c.flags &
                       (uint32_t)LV_CONTRIBUTION_FLAG_RESOLVED_ROLLED_BACK) !=
                          0u &&
                      rrb.state == (uint32_t)LV_DISPOSAL_RECORD_DISPOSED,
                  "rolled_back mapped wrongly");
        }
        res.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
        memset(&rrres, 0, sizeof(rrres));
        err = lvmps_effect_ops_v1()->resolve(e.fx, &res, 1u, &rrres, &d);
        check("resolve UNKNOWN rejected", err == LV_E_INTERNAL &&
              d.detail != NULL && strcmp(d.detail, "effect.args") == 0,
              "UNKNOWN resolution accepted");
    }
    /* ---- transfer ---- */
    {
        lv_effect_begin_result bt;
        lv_effect_apply_result at;
        lv_effect_transfer tr;
        lv_effect_transfer_result tres;
        lv_effect_resolution res;
        lv_effect_resolve_result rrres;
        lv_effect_dispose_result td;
        uint64_t ct;
        uint64_t rt;
        if (!begin_new(&e, &e.tmpl_out, 7u, "res.out.transfer", &bt)) {
            check("begin transfer out", 0, "begin failed");
        }
        ct = bt.contribution_id;
        rt = bt.disposal_record_id;
        memset(&at, 0, sizeof(at));
        err = do_apply(&e, ct, rt, 0u, (uint32_t)LV_FINISH_UNKNOWN,
                       (uint32_t)LV_EFFECT_POSTCONDITION_NOT_CHECKED, 0u, &at,
                       &d);
        check("apply UNKNOWN for transfer", err == LV_OK, "apply failed");
        memset(&tr, 0, sizeof(tr));
        tr.struct_size = (uint32_t)sizeof(tr);
        tr.scope = g_owner;
        tr.domain_id = e.dom.domain_id;
        tr.execution_generation = 1u;
        tr.old_responsible = "worker.1";
        tr.new_responsible = "worker.2";
        tr.old_control_generation = 1u;
        tr.new_control_generation = 2u;
        tr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&tres, 0, sizeof(tres));
        err = lvmps_effect_ops_v1()->transfer_responsibility(e.fx, &tr, &tres,
                                                             &d);
        check("transfer without acceptance evidence -> handover_unconfirmed",
              err == LV_E_NOT_READY && d.detail != NULL &&
                  strcmp(d.detail, "effect.handover_unconfirmed") == 0,
              "unconfirmed transfer accepted");
        tr.acceptance_ref = "accept.1";
        tr.new_control_generation = 1u;
        err = lvmps_effect_ops_v1()->transfer_responsibility(e.fx, &tr, &tres,
                                                             &d);
        check("transfer control generation not newer -> handover_control",
              err == LV_E_CONSTRAINT_CHANGED && d.detail != NULL &&
                  strcmp(d.detail, "effect.handover_control") == 0,
              "control gen not enforced");
        tr.new_control_generation = 2u;
        memset(&tres, 0, sizeof(tres));
        err = lvmps_effect_ops_v1()->transfer_responsibility(e.fx, &tr, &tres,
                                                             &d);
        check("transfer responsibility with confirmed acceptance",
              err == LV_OK && tres.transferred >= 1u &&
                  tres.handover_ref != 0u &&
                  (tres.flags &
                   (uint32_t)LV_EFFECT_TRANSFER_FLAG_OLD_LOST_WRITE) != 0u,
              "transfer failed");
        {
            lv_contribution_record c;
            memset(&c, 0, sizeof(c));
            (void)lvmps_effect_ops_v1()->get_contribution(e.fx, ct, &c, &d);
            check("transferred contribution keeps same id, new responsible",
                  c.contribution_id == ct &&
                      c.responsible_hash == h_worker2 &&
                      c.responsible != NULL &&
                      strcmp(c.responsible, "worker.2") == 0 &&
                      c.handover_ref == tres.handover_ref &&
                      (c.flags &
                       (uint32_t)LV_CONTRIBUTION_FLAG_TRANSFERRED) != 0u,
                  "transfer fields wrong");
        }
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        res.contribution_id = ct;
        res.disposal_record_id = rt;
        res.op = op(7u);
        res.execution_generation = 1u;
        res.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
        res.source = "external.transfer.receipt";
        res.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
        res.evidence.version = 1u;
        res.evidence.data = e.evdata;
        res.evidence.len = 4u;
        memset(&rrres, 0, sizeof(rrres));
        err = lvmps_effect_ops_v1()->resolve(e.fx, &res, 1u, &rrres, &d);
        check("resolve transferred contribution", err == LV_OK, "resolve failed");
        memset(&td, 0, sizeof(td));
        {
            int before = e.pc.real_calls;
            err = do_dispose(&e, ct, rt, h_worker1, &td, &d);
            check("old responsible loses dispose right after transfer",
                  err == LV_E_OWNER_MISMATCH &&
                      (td.flags &
                       (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_RESPONSIBLE) !=
                          0u &&
                      e.pc.real_calls == before,
                  "old owner disposed after transfer");
            memset(&td, 0, sizeof(td));
            err = do_dispose(&e, ct, rt, h_worker2, &td, &d);
            check("new responsible can dispose transferred contribution",
                  err == LV_OK &&
                      td.outcome ==
                          (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED &&
                      e.pc.real_calls == before + 1,
                  "new owner dispose failed");
        }
    }
    /* ---- independence evidence ---- */
    {
        lv_independence_evidence ev;
        lv_independence_evidence out;
        lv_independence_evidence got;
        uint32_t cnt = 0u;
        uint32_t btest = 0u;
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = (uint32_t)sizeof(ev);
        ev.scale = (uint32_t)LV_EQUIV_CANONICAL_BYTES;
        ev.status = (uint32_t)LV_INDEPENDENCE_PROVEN;
        ev.a.contribution_id = c1;
        ev.b.contribution_id = 3u;
        ev.forward_commutative = 1u;
        ev.inverse_a_valid_after_b = 1u;
        ev.inverse_b_valid_after_a = 1u;
        ev.undo_a_after_b_equals_b = 1u;
        ev.undo_b_after_a_equals_a = 1u;
        ev.tests_run = (uint32_t)LV_INDEPENDENCE_TEST_REQUIRED |
                       (uint32_t)LV_INDEPENDENCE_TEST_LOCAL_RESULTS;
        ev.observer = "verifier.indep";
        ev.flags = (uint32_t)LV_INDEPENDENCE_FLAG_FORWARD_COMMUTATIVE |
                   (uint32_t)LV_INDEPENDENCE_FLAG_INVERSE_A_VALID_AFTER_B |
                   (uint32_t)LV_INDEPENDENCE_FLAG_INVERSE_B_VALID_AFTER_A |
                   (uint32_t)LV_INDEPENDENCE_FLAG_UNDO_A_AFTER_B_EQUALS_B |
                   (uint32_t)LV_INDEPENDENCE_FLAG_UNDO_B_AFTER_A_EQUALS_A;
        memset(&out, 0, sizeof(out));
        err = lvmps_effect_ops_v1()->put_independence_evidence(e.fx, &ev, &out,
                                                               &d);
        check("put PROVEN independence evidence",
              err == LV_OK && out.evidence_id != 0u &&
                  out.content_hash != 0u && out.status ==
                      (uint32_t)LV_INDEPENDENCE_PROVEN &&
                  out.observed_at.ns != 0u &&
                  out.observed_boot_generation == 1u &&
                  out.flags == ev.flags,
              "evidence put failed");
        memset(&got, 0, sizeof(got));
        err = lvmps_effect_ops_v1()->get_independence_evidence(
            e.fx, out.evidence_id, &got, &d);
        check("get independence evidence",
              err == LV_OK && got.evidence_id == out.evidence_id &&
                  got.content_hash == out.content_hash,
              "evidence get failed");
        btest = out.evidence_id;
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = (uint32_t)sizeof(ev);
        ev.scale = (uint32_t)LV_EQUIV_CANONICAL_BYTES;
        ev.status = (uint32_t)LV_INDEPENDENCE_PROVEN;
        ev.a.contribution_id = c1;
        ev.b.contribution_id = 3u;
        ev.observer = "verifier.indep.bad";
        ev.tests_run = (uint32_t)LV_INDEPENDENCE_TEST_FORWARD_COMMUTE;
        err = lvmps_effect_ops_v1()->put_independence_evidence(e.fx, &ev, &out,
                                                               &d);
        check("PROVEN without mandatory tests/conditions rejected",
              err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
                  strcmp(d.detail, "effect.evidence_conflict") == 0,
              "insufficient proof accepted");
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = (uint32_t)sizeof(ev);
        ev.scale = (uint32_t)LV_EQUIV_CANONICAL_BYTES;
        ev.status = (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
        ev.a.contribution_id = c1;
        ev.b.contribution_id = 3u;
        ev.tests_run = (uint32_t)LV_INDEPENDENCE_TEST_REQUIRED |
                       (uint32_t)LV_INDEPENDENCE_TEST_LOCAL_RESULTS;
        ev.observer = "verifier.indep.conflict";
        ev.flags = (uint32_t)LV_INDEPENDENCE_FLAG_FORWARD_COMMUTATIVE |
                   (uint32_t)LV_INDEPENDENCE_FLAG_INVERSE_A_VALID_AFTER_B |
                   (uint32_t)LV_INDEPENDENCE_FLAG_INVERSE_B_VALID_AFTER_A |
                   (uint32_t)LV_INDEPENDENCE_FLAG_UNDO_A_AFTER_B_EQUALS_B |
                   (uint32_t)LV_INDEPENDENCE_FLAG_UNDO_B_AFTER_A_EQUALS_A;
        err = lvmps_effect_ops_v1()->put_independence_evidence(e.fx, &ev, &out,
                                                               &d);
        check("contradicting evidence for same pair/scale/tests -> conflict",
              err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
                  strcmp(d.detail, "effect.evidence_conflict") == 0,
              "contradiction accepted");
        err = lvmps_effect_ops_v1()->get_independence_evidence(e.fx,
            btest + 100u, &got, &d);
        check("missing independence evidence -> evidence_missing",
              err == LV_E_STALE_HANDLE && d.detail != NULL &&
                  strcmp(d.detail, "effect.evidence_missing") == 0,
              "missing evidence code wrong");
        err = lvmps_effect_ops_v1()->list_independence_evidence(e.fx, c1,
            &got, 4u, &cnt, &d);
        check("list evidence by contribution", err == LV_OK && cnt == 1u,
              "evidence list wrong");
    }
    /* ---- export_pending ---- */
    {
        lv_effect_pending_filter pf;
        lv_pending_item items[16];
        uint32_t cnt = 0u;
        memset(&pf, 0, sizeof(pf));
        pf.struct_size = (uint32_t)sizeof(pf);
        memset(items, 0, sizeof(items));
        err = lvmps_effect_ops_v1()->export_pending(e.fx, &pf, items, 16u,
                                                    &cnt, &d);
        check("export_pending lists unresolved items, action=0, not done",
              err == LV_OK && cnt >= 1u && items[0].action == 0u &&
                  items[0].next_responsible == NULL &&
                  items[0].responsible != NULL &&
                  items[0].op.sequence != 0u &&
                  items[0].target_ref != NULL &&
                  items[0].disposition_ref != NULL &&
                  strstr(items[0].disposition_ref, "disposal.template=") !=
                      NULL,
              "pending export wrong");
        {
            uint32_t small = 0u;
            lv_pending_item one;
            memset(&one, 0, sizeof(one));
            err = lvmps_effect_ops_v1()->export_pending(e.fx, &pf, &one, 1u,
                                                        &small, &d);
            check("export_pending cap>total/E_ARENA_FULL consistent",
                  err == LV_OK ? small <= 1u : (err == LV_E_ARENA_FULL &&
                                                small == cnt),
                  "cap semantics wrong");
        }
        pf.states = 1u << (uint32_t)LV_CONTRIBUTION_UNKNOWN;
        err = lvmps_effect_ops_v1()->export_pending(e.fx, &pf, items, 16u,
                                                    &cnt, &d);
        check("export_pending explicit state filter", err == LV_OK,
              "filtered export failed");
        memset(&pf, 0, sizeof(pf));
        pf.struct_size = (uint32_t)sizeof(pf);
        err = lvmps_effect_ops_v1()->export_pending(e.fx, &pf, NULL, 0u, &cnt,
                                                    &d);
        check("export_pending count-only reports total (arena_full when cap<total)",
              (err == LV_OK || err == LV_E_ARENA_FULL) && cnt >= 1u,
              "count-only failed");
    }
    /* ---- close domain with pending external responsibility retained ---- */
    {
        lv_effect_domain closed;
        lv_effect_domain_close req;
        lv_effect_begin_result bx;
        memset(&closed, 0, sizeof(closed));
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        req.domain_id = e.dom.domain_id;
        req.execution_generation = 1u;
        req.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        req.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
        req.evidence.version = 1u;
        req.evidence.data = e.evdata;
        req.evidence.len = 4u;
        err = lvmps_effect_ops_v1()->close_domain(e.fx, &req, &closed, &d);
        check("close domain with unresolved responsibility retains pending",
              err == LV_OK &&
                  closed.state == (uint32_t)LV_EFFECT_DOMAIN_CLOSED &&
                  closed.pending_contributions >= 1u &&
                  (closed.flags &
                   (uint32_t)LV_EFFECT_DOMAIN_FLAG_PENDING_EXTERNAL) != 0u &&
                  closed.closed_at.ns != 0u &&
                  closed.contribution_count >= 1u,
              "close domain wrong");
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        req.domain_id = e.dom.domain_id;
        req.execution_generation = 1u;
        req.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        err = lvmps_effect_ops_v1()->close_domain(e.fx, &req, &closed, &d);
        check("closed domain cannot be closed/reopened",
              err == LV_E_DESTROYED && d.detail != NULL &&
                  strcmp(d.detail, "effect.domain_closed") == 0,
              "closed domain re-closed");
        {
            lv_effect_begin_request qx;
            mk_begin(&e, &qx, &e.tmpl_out, 20u, "res.after.close", NULL, NULL);
            err = lvmps_effect_ops_v1()->begin_operation(e.fx, &qx, &bx, &d);
            check("begin on closed domain rejected",
                  err == LV_E_DESTROYED && d.detail != NULL &&
                      strcmp(d.detail, "effect.domain_closed") == 0 &&
                      bx.contribution_id == 0u,
                  "closed domain accepted begin");
        }
    }
    /* ---- stats ---- */
    {
        lv_effect_stats st;
        memset(&st, 0, sizeof(st));
        err = lvmps_effect_ops_v1()->stats(e.fx, &st, &d);
        check("effect stats",
              err == LV_OK && st.templates == 2u && st.domains == 1u &&
                  st.begins >= 6u && st.begins_idempotent >= 1u &&
                  st.applies >= 4u && st.shadows >= 2u &&
                  st.shadows_failed >= 1u && st.undones >= 1u &&
                  st.compensations >= 2u && st.transfers >= 1u &&
                  st.resolutions >= 3u && st.faults_emitted >= 1u,
              "stats wrong");
    }
    check("journal persisted begin/apply/dispose/resolve records",
          e.ts.calls >= 12, "too few journal appends");
    env_close(&e);
    printf("[m6a_effect_flow] passed=%d failed=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

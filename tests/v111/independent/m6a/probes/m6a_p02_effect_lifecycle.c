/* M6a-P02 independent effect lifecycle probe: unknown/pending policy, batch
 * resolve (all-or-nothing, conflict isolation, ROLLED_BACK semantics),
 * responsibility transfer, domain close retaining pending, export_pending. */
#include "m6a_fixture.h"
#include "m6a_model.h"
#include "m6a_probe_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t k_base[8] = {'B', 'A', 'S', 'E', '0', '0', '0', '1'};
static const uint8_t k_input[6] = {'I', 'N', 'P', 'U', 'T', '1'};
static const uint8_t k_read[4] = {'R', 'E', 'A', 'D'};
static const uint8_t k_write[5] = {'W', 'R', 'I', 'T', 'E'};
static const uint8_t k_obs[4] = {'O', 'B', 'S', 'V'};
static const uint8_t k_impact[6] = {'I', 'M', 'P', 'A', 'C', 'T'};
static const uint8_t k_unbound[8] = {'U', 'N', 'B', 'O', 'U', 'N', 'D', '0'};

static lv_effect_blob mkblob(const void *data, size_t len) {
    lv_effect_blob b;
    memset(&b, 0, sizeof(b));
    b.codec = 1u;
    b.data = (const uint8_t *)data;
    b.len = len;
    return b;
}

typedef struct S2 {
    uint8_t iso[64];
    int fp_calls;
    int apply_calls;
    int release_calls;
} S2;

typedef struct I2 {
    uint8_t *iso;
    size_t iso_len;
    int real_calls;
    uint32_t real_outcome;
} I2;

static lv_err s2_isolate(void *vc, const lv_shadow_request *req, lv_effect_blob *out,
                         lv_diag *d) {
    S2 *s = (S2 *)vc;
    (void)d;
    if (req->baseline.len == 0u || req->baseline.len > sizeof(s->iso)) return LV_E_OUT_OF_SCOPE;
    memcpy(s->iso, req->baseline.data, req->baseline.len);
    *out = mkblob(s->iso, req->baseline.len);
    return LV_OK;
}
static lv_err s2_apply(void *vc, lv_effect_blob iso, const lv_shadow_request *req,
                       lv_effect_blob *out_observed, uint64_t *out_rw, lv_diag *d) {
    S2 *s = (S2 *)vc;
    (void)req;
    (void)d;
    s->apply_calls++;
    memcpy(s->iso, iso.data, iso.len);
    s->iso[0] ^= 0x55u;
    *out_observed = mkblob(s->iso, iso.len);
    *out_rw = 0u;
    return LV_OK;
}
static lv_err s2_snapshot(void *vc, lv_effect_blob target, lv_effect_blob *out, lv_diag *d) {
    (void)vc; (void)d;
    *out = mkblob(target.data, target.len);
    return LV_OK;
}
static lv_err s2_compare(void *vc, lv_effect_blob expect, lv_effect_blob actual,
                         uint64_t *out_equal, uint64_t *out_diff, lv_diag *d) {
    size_t n;
    (void)vc; (void)d;
    n = expect.len < actual.len ? expect.len : actual.len;
    for (size_t i = 0; i < n; i++) {
        if (expect.data[i] != actual.data[i]) {
            *out_equal = 0u; *out_diff = (uint64_t)i; return LV_OK;
        }
    }
    *out_equal = expect.len == actual.len ? 1u : 0u;
    *out_diff = expect.len == actual.len ? 0u : (uint64_t)n;
    return LV_OK;
}
static lv_err s2_fp(void *vc, const lv_shadow_request *req, lv_effect_blob *out, lv_diag *d) {
    S2 *s = (S2 *)vc;
    (void)req; (void)d;
    s->fp_calls++;
    *out = mkblob(k_unbound, sizeof(k_unbound));
    return LV_OK;
}
static lv_err s2_release(void *vc, lv_effect_blob iso, lv_diag *d) {
    S2 *s = (S2 *)vc;
    (void)iso; (void)d;
    s->release_calls++;
    return LV_OK;
}

static lv_err inv2(void *vc, const lv_disposal_call *call, lv_disposal_call_result *out) {
    I2 *ic = (I2 *)vc;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if ((call->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_SHADOW) != 0u) {
        if ((call->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_TRIAL_INVERSE) == 0u &&
            ic->iso != NULL && call->baseline.len <= ic->iso_len) {
            memcpy(ic->iso, call->baseline.data, call->baseline.len);
        }
        out->status = LV_OK;
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
        out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
        return LV_OK;
    }
    ic->real_calls++;
    out->status = LV_OK;
    out->outcome = ic->real_outcome;
    out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
    out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
    return LV_OK;
}

static void fill_entry2(lv_disposal_entry *e) {
    static const char *ref = "probe.entry.inverse";
    memset(e, 0, sizeof(*e));
    e->kind = (uint32_t)LV_EFFECT_ENTRY_KERNEL_SERVICE;
    e->path_class = (uint32_t)LV_DISPOSAL_SLOW;
    e->api_version = 1u;
    e->entry_ref = ref;
    e->entry_ref_hash = m6a_fnv1a64(ref, strlen(ref));
    e->provider_id_hash = m6a_fnv1a64("provider.inverse", 16u);
    e->provider_version = 1u;
}

static lv_err p2_begin(m6a_fx *fx, const lv_effect_domain *dom, uint64_t opseq,
                       uint64_t tgen, const char *dedup, lv_effect_begin_result *br,
                       lv_diag *diag) {
    const lv_effect_ops *eo = lvmps_effect_ops_v1();
    lv_effect_begin_request q;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.effect_domain_id = dom->domain_id;
    q.domain = dom->owner;
    q.instance = dom->instance;
    q.execution_generation = 7u;
    q.op = m6a_op(opseq);
    q.commit_ref = 500u + opseq;
    q.template_id = 101u;
    q.template_version = 1u;
    q.target_ref = "target.x";
    q.target_generation = tgen;
    q.expected_version = 11u;
    q.baseline = mkblob(k_base, sizeof(k_base));
    q.canonical_input = mkblob(k_input, sizeof(k_input));
    q.read_set = mkblob(k_read, sizeof(k_read));
    q.write_set = mkblob(k_write, sizeof(k_write));
    q.observable = mkblob(k_obs, sizeof(k_obs));
    q.version = 5u;
    q.recovery_version = 1u;
    q.responsible = "alice";
    q.idempotency_scope = "scope.a";
    q.dedup_key = dedup;
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    q.now = fx->now;
    memset(br, 0, sizeof(*br));
    return eo->begin_operation(fx->effects, &q, br, diag);
}

static lv_err p2_shadow(m6a_fx *fx, const lv_effect_begin_result *br, uint64_t opseq,
                        uint64_t tgen, uint64_t tmpl_hash, S2 *s2, I2 *i2, uint64_t *out_sref,
                        lv_diag *diag) {
    const lv_effect_ops *eo = lvmps_effect_ops_v1();
    lv_shadow_probe sp;
    lv_shadow_request sr;
    lv_shadow_result sres;
    lv_err err;
    memset(&sp, 0, sizeof(sp));
    sp.struct_size = (uint32_t)sizeof(sp);
    sp.ctx = s2;
    sp.isolate = s2_isolate;
    sp.apply_forward = s2_apply;
    sp.snapshot = s2_snapshot;
    sp.compare = s2_compare;
    sp.fingerprint_unbound = s2_fp;
    sp.release = s2_release;
    i2->iso = s2->iso;
    i2->iso_len = sizeof(s2->iso);
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    sr.op = m6a_op(opseq);
    sr.contribution_id = br->contribution_id;
    sr.disposal_record_id = br->disposal_record_id;
    sr.expected_record_generation = br->record_generation;
    sr.template_id = 101u;
    sr.template_version = 1u;
    sr.template_hash = tmpl_hash;
    sr.effect_kind = (uint32_t)LV_EFFECT_STATE;
    sr.boundary = (uint32_t)LV_EFFECT_IN_BOUND;
    sr.target_ref = "target.x";
    sr.target_ref_hash = m6a_fnv1a64("target.x", 8u);
    sr.target_generation = tgen;
    sr.expected_version = 11u;
    sr.canonical_input = mkblob(k_input, sizeof(k_input));
    sr.baseline = mkblob(k_base, sizeof(k_base));
    sr.unbound_fingerprint = mkblob(k_unbound, sizeof(k_unbound));
    sr.read_set = mkblob(k_read, sizeof(k_read));
    sr.write_set = mkblob(k_write, sizeof(k_write));
    sr.recovery_version = 1u;
    sr.now = fx->now;
    sr.budget_steps = 16u;
    sr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    sr.probe = &sp;
    memset(&sres, 0, sizeof(sres));
    err = eo->shadow_validate(fx->effects, &sr, &sres, diag);
    if (err == LV_OK) *out_sref = sres.shadow_ref;
    return err;
}

static lv_err p2_apply(m6a_fx *fx, const lv_effect_begin_result *br, uint64_t opseq,
                       uint64_t sref, uint32_t outcome, lv_effect_apply_result *ar,
                       lv_diag *diag) {
    const lv_effect_ops *eo = lvmps_effect_ops_v1();
    lv_effect_apply_request aq;
    memset(&aq, 0, sizeof(aq));
    aq.struct_size = (uint32_t)sizeof(aq);
    aq.contribution_id = br->contribution_id;
    aq.disposal_record_id = br->disposal_record_id;
    aq.op = m6a_op(opseq);
    aq.commit_ref = 500u + opseq;
    aq.outcome = outcome;
    aq.postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
    aq.shadow_ref = sref;
    aq.now = fx->now;
    aq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(ar, 0, sizeof(*ar));
    return eo->apply_effect(fx->effects, &aq, ar, diag);
}

static lv_err p2_resolve(m6a_fx *fx, uint64_t cid, uint64_t rid, uint64_t opseq,
                         uint32_t resolution, const char *source, uint32_t evkind,
                         lv_effect_resolve_result *rr, lv_diag *diag);

static void fill_res(lv_effect_resolution *r, lv_effect_begin_result *br, uint64_t opseq,
                     uint32_t resolution, const char *source, uint32_t evkind) {
    static const uint8_t evdata[4] = {'E', 'V', 'I', 'D'};
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->contribution_id = br->contribution_id;
    r->disposal_record_id = br->disposal_record_id;
    r->op = m6a_op(opseq);
    r->execution_generation = 7u;
    r->resolution = resolution;
    r->target_ref = "target.x";
    r->expected_version = 11u;
    r->source = source;
    r->evidence.kind = evkind;
    r->evidence.version = 1u;
    r->evidence.data = evdata;
    r->evidence.len = sizeof(evdata);
    r->evidence.digest = m6a_fnv1a64(evdata, sizeof(evdata));
}

static lv_err p2_resolve(m6a_fx *fx, uint64_t cid, uint64_t rid, uint64_t opseq,
                         uint32_t resolution, const char *source, uint32_t evkind,
                         lv_effect_resolve_result *rr, lv_diag *diag) {
    const lv_effect_ops *eo = lvmps_effect_ops_v1();
    lv_effect_resolution r;
    lv_effect_begin_result br;
    memset(&br, 0, sizeof(br));
    br.contribution_id = cid;
    br.disposal_record_id = rid;
    fill_res(&r, &br, opseq, resolution, source, evkind);
    memset(rr, 0, sizeof(*rr));
    return eo->resolve(fx->effects, &r, 1u, rr, diag);
}

int main(void) {
    m6a_ctx ctx;
    m6a_fx fx;
    const lv_effect_ops *eo = lvmps_effect_ops_v1();
    const lv_faults_ops *fo = lvmps_faults_ops_v1();
    lv_err err;
    lv_diag diag;
    lv_cell_id domain_cell;
    lv_cell_id inst_cell;
    lv_effect_domain dom;
    lv_effect_domain_spec dspec;
    lv_disposal_template tmpl;
    lv_disposal_template_reg treg;
    lv_disposal_template tout;
    uint64_t tmpl_hash;
    S2 s2;
    I2 i2;
    lv_effect_begin_result b1;
    lv_effect_begin_result b2;
    lv_effect_begin_result b3;
    lv_effect_begin_result b4;
    uint64_t sref1 = 0u, sref2 = 0u, sref3 = 0u, sref4 = 0u;
    lv_effect_apply_result ar;
    lv_effect_dispose_request dq;
    lv_effect_dispose_result dres;
    lv_effect_resolve_result rr;
    lv_contribution_record cr;
    lv_pending_item items[8];
    uint32_t count = 0u;

    m6a_init(&ctx, "M6a-P02", getenv("M6A_BACKEND") != NULL ? getenv("M6A_BACKEND") : "real-abi");
    if (eo == NULL || eo->open == NULL || fo == NULL || fo->open == NULL) {
        m6a_blocked(&ctx, "effect.ops.available", "ops symbol missing");
        return m6a_finish(&ctx);
    }
    if (m6a_fx_init(&fx, "p02") != 0) {
        m6a_blocked(&ctx, "fixture.init", "init failed");
        return m6a_finish(&ctx);
    }
    err = m6a_store_open(&fx, (uint32_t)LV_AT3_REPO_COMMIT);
    if (err != LV_OK ||
        m6a_faults_open(&fx, 1, 128u, 512u, 64u, 8u, 2u, (uint32_t)LV_AT2_MULTI_FILE) != LV_OK ||
        m6a_effects_open(&fx, 32u, 16u, 64u, 64u, 16u, UINT64_C(0x656666656374)) != LV_OK) {
        m6a_blocked(&ctx, "fixture.effects", "open failed");
        m6a_fx_destroy(&fx);
        return m6a_finish(&ctx);
    }
    domain_cell = m6a_cell(1u, 101u, 1u);
    inst_cell = m6a_cell(1u, 102u, 1u);
    memset(&s2, 0, sizeof(s2));
    memset(&i2, 0, sizeof(i2));
    i2.real_outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
    memset(&i2, 0, sizeof(i2));
    i2.real_outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
    i2.iso = s2.iso;
    i2.iso_len = sizeof(s2.iso);
    memset(&tmpl, 0, sizeof(tmpl));
    tmpl.struct_size = (uint32_t)sizeof(tmpl);
    tmpl.flags = (uint32_t)LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED;
    tmpl.disposal_kind = (uint32_t)LV_EFFECT_DISPOSAL_INVERSE;
    tmpl.boundary = (uint32_t)LV_EFFECT_IN_BOUND;
    tmpl.reversibility = (uint32_t)LV_EFFECT_REVERSIBILITY_VERIFIED_INVERSE;
    tmpl.effect_kind = (uint32_t)LV_EFFECT_STATE;
    tmpl.idempotent = 1u;
    tmpl.shadow_required = 1u;
    tmpl.template_id = 101u;
    tmpl.template_version = 1u;
    tmpl.target_domain = domain_cell;
    tmpl.idempotency_scope = "scope.a";
    tmpl.idempotency_scope_hash = m6a_fnv1a64("scope.a", 7u);
    tmpl.responsible = "alice";
    tmpl.responsible_hash = m6a_fnv1a64("alice", 5u);
    tmpl.impact = mkblob(k_impact, sizeof(k_impact));
    fill_entry2(&tmpl.entry);
    memset(&treg, 0, sizeof(treg));
    treg.struct_size = (uint32_t)sizeof(treg);
    treg.tmpl = tmpl;
    treg.invoke = inv2;
    treg.ctx = &i2;
    memset(&diag, 0, sizeof(diag));
    err = eo->register_template(fx.effects, &treg, &tout, &diag);
    tmpl_hash = tout.content_hash;
    m6a_check(&ctx, "p02.setup_template", err == LV_OK && tmpl_hash != 0u, "err=%u", (unsigned)err);
    memset(&dspec, 0, sizeof(dspec));
    dspec.struct_size = (uint32_t)sizeof(dspec);
    dspec.owner = domain_cell;
    dspec.instance = inst_cell;
    dspec.execution_generation = 7u;
    dspec.responsible = "alice";
    dspec.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(&dom, 0, sizeof(dom));
    memset(&diag, 0, sizeof(diag));
    err = eo->create_domain(fx.effects, &dspec, &dom, &diag);
    if (err != LV_OK) {
        m6a_blocked(&ctx, "p02.domain", "create failed err=%u", (unsigned)err);
        m6a_fx_destroy(&fx);
        return m6a_finish(&ctx);
    }

    /* ---- C1: UNKNOWN is pending, not completed; export; batch atomicity; COMMITTED ---- */
    memset(&diag, 0, sizeof(diag));
    err = p2_begin(&fx, &dom, 1u, 3u, "d1", &b1, &diag);
    m6a_check(&ctx, "unknown.begin", err == LV_OK && b1.contribution_id != 0u, "err=%u", (unsigned)err);
    err = p2_shadow(&fx, &b1, 1u, 3u, tmpl_hash, &s2, &i2, &sref1, &diag);
    m6a_check(&ctx, "unknown.shadow", err == LV_OK && sref1 != 0u, "err=%u detail=%s", (unsigned)err,
              diag.detail != NULL ? diag.detail : "NULL");
    err = p2_apply(&fx, &b1, 1u, sref1, (uint32_t)LV_FINISH_UNKNOWN, &ar, &diag);
    m6a_check(&ctx, "unknown.apply_stays_pending",
              err == LV_OK && ar.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN &&
                  ar.state != (uint32_t)LV_CONTRIBUTION_APPLIED &&
                  (ar.flags & (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_UNKNOWN) != 0u,
              "err=%u state=%u rec=%u flags=%x", (unsigned)err, ar.state, ar.record_state, ar.flags);
    memset(&cr, 0, sizeof(cr));
    (void)eo->get_contribution(fx.effects, b1.contribution_id, &cr, &diag);
    m6a_check(&ctx, "unknown.record_not_completed",
              cr.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN &&
                  (cr.flags & (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY) != 0u,
              "state=%u flags=%x", cr.state, cr.flags);
    {
        lv_effect_dispose_request q;
        lv_effect_dispose_result r;
        int before = i2.real_calls;
        memset(&q, 0, sizeof(q));
        memset(&r, 0, sizeof(r));
        q.struct_size = (uint32_t)sizeof(q);
        q.contribution_id = b1.contribution_id;
        q.disposal_record_id = b1.disposal_record_id;
        q.op = m6a_op(1u);
        q.requester_id_hash = m6a_fnv1a64("alice", 5u);
        q.now = fx.now;
        q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&diag, 0, sizeof(diag));
        err = eo->dispose(fx.effects, &q, &r, &diag);
        m6a_check(&ctx, "unknown.dispose_no_blind_retry",
                  err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_EFFECT_DETAIL_PENDING_NO_RETRY) == 0 &&
                      r.attempts == 0u && i2.real_calls == before &&
                      r.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN,
                  "err=%u detail=%s attempts=%u calls=%d state=%u", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", r.attempts, i2.real_calls, r.state);
    }
    {
        lv_effect_pending_filter pf;
        memset(&pf, 0, sizeof(pf));
        memset(items, 0, sizeof(items));
        pf.struct_size = (uint32_t)sizeof(pf);
        pf.domain_id = dom.domain_id;
        count = 0u;
        memset(&diag, 0, sizeof(diag));
        err = eo->export_pending(fx.effects, &pf, items, 8u, &count, &diag);
        m6a_check(&ctx, "unknown.export_pending_item_shape",
                  err == LV_OK && count >= 1u && items[0].op.sequence == 1u &&
                      items[0].resolution == (uint32_t)LV_RESOLUTION_UNKNOWN &&
                      items[0].action == 0u && items[0].next_responsible == NULL &&
                      items[0].responsible != NULL && strcmp(items[0].responsible, "alice") == 0 &&
                      items[0].block_reason != 0u,
                  "err=%u count=%u action=%u next=%s resp=%s reason=%u flags=%x", (unsigned)err, count,
                  count > 0u ? items[0].action : 0u,
                  count > 0u && items[0].next_responsible != NULL ? items[0].next_responsible : "NULL",
                  count > 0u && items[0].responsible != NULL ? items[0].responsible : "NULL",
                  count > 0u ? items[0].block_reason : 0u, count > 0u ? items[0].flags : 0u);
        memset(&diag, 0, sizeof(diag));
        err = eo->export_pending(fx.effects, &pf, items, 0u, &count, &diag);
        m6a_check(&ctx, "export_pending.cap_zero_not_success",
                  err == LV_E_ARENA_FULL && count >= 1u,
                  "err=%u count=%u", (unsigned)err, count);
    }
    {
        lv_effect_resolution rs[2];
        lv_effect_begin_result dummy;
        memset(&dummy, 0, sizeof(dummy));
        memset(&diag, 0, sizeof(diag));
        fill_res(&rs[0], &b1, 1u, (uint32_t)LV_RESOLUTION_COMMITTED, "ext.source.1", (uint32_t)LV_EVIDENCE_POLICY);
        memset(&dummy, 0, sizeof(dummy));
        dummy.contribution_id = 42424242u;
        fill_res(&rs[1], &dummy, 1u, (uint32_t)LV_RESOLUTION_COMMITTED, "ext.source.1", (uint32_t)LV_EVIDENCE_POLICY);
        memset(&rr, 0, sizeof(rr));
        err = eo->resolve(fx.effects, rs, 2u, &rr, &diag);
        { lv_diag gd; memset(&gd, 0, sizeof(gd));
          memset(&cr, 0, sizeof(cr));
          (void)eo->get_contribution(fx.effects, b1.contribution_id, &cr, &gd); }
        m6a_check(&ctx, "resolve.whole_batch_rejected_zero_change",
                  err != LV_OK && cr.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN &&
                      cr.resolution == (uint32_t)LV_RESOLUTION_UNKNOWN &&
                      rr.accepted == 0u,
                  "err=%u state=%u resolution=%u accepted=%u detail=%s", (unsigned)err, cr.state,
                  cr.resolution, rr.accepted, diag.detail != NULL ? diag.detail : "NULL");
        memset(&diag, 0, sizeof(diag));
        fill_res(&rs[0], &b1, 1u, (uint32_t)LV_RESOLUTION_COMMITTED, "ext.source.1", (uint32_t)LV_EVIDENCE_POLICY);
        memset(&rr, 0, sizeof(rr));
        err = eo->resolve(fx.effects, rs, 1u, &rr, &diag);
        memset(&cr, 0, sizeof(cr));
        (void)eo->get_contribution(fx.effects, b1.contribution_id, &cr, &diag);
        m6a_check(&ctx, "resolve.committed_applies_pending",
                  err == LV_OK && cr.state == (uint32_t)LV_CONTRIBUTION_APPLIED &&
                      cr.resolution == (uint32_t)LV_RESOLUTION_COMMITTED &&
                      cr.resolution_source != NULL && strcmp(cr.resolution_source, "ext.source.1") == 0 &&
                      (cr.flags & (uint32_t)LV_CONTRIBUTION_FLAG_RESOLVED_COMMITTED) != 0u &&
                      (cr.flags & (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY) == 0u,
                  "err=%u state=%u resolution=%u flags=%x detail=%s", (unsigned)err, cr.state,
                  cr.resolution, cr.flags, diag.detail != NULL ? diag.detail : "NULL");
        memset(&rr, 0, sizeof(rr));
        memset(&diag, 0, sizeof(diag));
        err = eo->resolve(fx.effects, rs, 1u, &rr, &diag);
        m6a_check(&ctx, "resolve.consistent_duplicate_idempotent",
                  err == LV_OK && rr.idempotent >= 1u,
                  "err=%u accepted=%u idempotent=%u", (unsigned)err, rr.accepted, rr.idempotent);
        memset(&rr, 0, sizeof(rr));
        memset(&diag, 0, sizeof(diag));
        fill_res(&rs[0], &b1, 1u, (uint32_t)LV_RESOLUTION_UNKNOWN, "ext.source.1", (uint32_t)LV_EVIDENCE_POLICY);
        err = eo->resolve(fx.effects, rs, 1u, &rr, &diag);
        m6a_check(&ctx, "resolve.unknown_value_rejected",
                  err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_EFFECT_DETAIL_ARGS) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        memset(&dq, 0, sizeof(dq));
        dq.struct_size = (uint32_t)sizeof(dq);
        dq.contribution_id = b1.contribution_id;
        dq.disposal_record_id = b1.disposal_record_id;
        dq.op = m6a_op(1u);
        dq.requester_id_hash = m6a_fnv1a64("alice", 5u);
        dq.now = fx.now;
        dq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&dres, 0, sizeof(dres));
        memset(&diag, 0, sizeof(diag));
        err = eo->dispose(fx.effects, &dq, &dres, &diag);
        m6a_check(&ctx, "resolve.committed_then_dispose_undone",
                  err == LV_OK && dres.state == (uint32_t)LV_CONTRIBUTION_UNDONE &&
                      dres.outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE && i2.real_calls == 1,
                  "err=%u state=%u outcome=%u calls=%d", (unsigned)err, dres.state, dres.outcome,
                  i2.real_calls);
    }

    /* ---- C2: ROLLED_BACK = happened and compensated, never CANCELLED ---- */
    memset(&diag, 0, sizeof(diag));
    err = p2_begin(&fx, &dom, 2u, 4u, "d2", &b2, &diag);
    if (p2_shadow(&fx, &b2, 2u, 4u, tmpl_hash, &s2, &i2, &sref2, &diag) != LV_OK ||
        p2_apply(&fx, &b2, 2u, sref2, (uint32_t)LV_FINISH_UNKNOWN, &ar, &diag) != LV_OK) {
        m6a_check(&ctx, "rolledback.setup", false, "setup failed");
    }
    memset(&rr, 0, sizeof(rr));
    memset(&diag, 0, sizeof(diag));
    err = p2_resolve(&fx, b2.contribution_id, b2.disposal_record_id, 2u,
                     (uint32_t)LV_RESOLUTION_ROLLED_BACK, "ext.source.rb", (uint32_t)LV_EVIDENCE_DISPOSAL, &rr, &diag);
    memset(&cr, 0, sizeof(cr));
    (void)eo->get_contribution(fx.effects, b2.contribution_id, &cr, &diag);
    m6a_check(&ctx, "resolve.rolledback_happened_and_compensated_not_cancelled",
              err == LV_OK && cr.state == (uint32_t)LV_CONTRIBUTION_UNDONE &&
                  cr.state != (uint32_t)LV_CONTRIBUTION_CANCELLED &&
                  cr.resolution == (uint32_t)LV_RESOLUTION_ROLLED_BACK &&
                  (cr.flags & (uint32_t)LV_CONTRIBUTION_FLAG_RESOLVED_ROLLED_BACK) != 0u,
              "err=%u state=%u resolution=%u flags=%x detail=%s", (unsigned)err, cr.state,
              cr.resolution, cr.flags, diag.detail != NULL ? diag.detail : "NULL");
    {
        int before = i2.real_calls;
        memset(&dres, 0, sizeof(dres));
        memset(&diag, 0, sizeof(diag));
        dq.contribution_id = b2.contribution_id;
        dq.disposal_record_id = b2.disposal_record_id;
        dq.op = m6a_op(2u);
        err = eo->dispose(fx.effects, &dq, &dres, &diag);
        m6a_check(&ctx, "rolledback.dispose_already_done_no_execution",
                  err == LV_OK && dres.outcome == (uint32_t)LV_EFFECT_DISPOSE_ALREADY_DONE &&
                      i2.real_calls == before,
                  "err=%u outcome=%u calls=%d->%d", (unsigned)err, dres.outcome, before, i2.real_calls);
    }

    /* ---- C3: conflicting resolution keeps prior resolution and isolates ---- */
    memset(&diag, 0, sizeof(diag));
    err = p2_begin(&fx, &dom, 3u, 5u, "d3", &b3, &diag);
    if (p2_shadow(&fx, &b3, 3u, 5u, tmpl_hash, &s2, &i2, &sref3, &diag) != LV_OK ||
        p2_apply(&fx, &b3, 3u, sref3, (uint32_t)LV_FINISH_UNKNOWN, &ar, &diag) != LV_OK) {
        m6a_check(&ctx, "conflict.setup", false, "setup failed");
    }
    memset(&rr, 0, sizeof(rr));
    memset(&diag, 0, sizeof(diag));
    err = p2_resolve(&fx, b3.contribution_id, b3.disposal_record_id, 3u,
                     (uint32_t)LV_RESOLUTION_COMMITTED, "ext.source.c1", (uint32_t)LV_EVIDENCE_POLICY, &rr, &diag);
    m6a_check(&ctx, "conflict.first_committed_accepted", err == LV_OK, "err=%u", (unsigned)err);
    memset(&rr, 0, sizeof(rr));
    memset(&diag, 0, sizeof(diag));
    err = p2_resolve(&fx, b3.contribution_id, b3.disposal_record_id, 3u,
                     (uint32_t)LV_RESOLUTION_ROLLED_BACK, "ext.source.c2", (uint32_t)LV_EVIDENCE_DISPOSAL, &rr, &diag);
    { lv_diag gd; memset(&gd, 0, sizeof(gd));
      memset(&cr, 0, sizeof(cr));
      (void)eo->get_contribution(fx.effects, b3.contribution_id, &cr, &gd); }
    m6a_check(&ctx, "resolve.conflict_isolated_prior_resolution_kept",
              err == LV_E_TYPE_MISMATCH && diag.reason == LV_REASON_VERSION_MISMATCH &&
                  diag.detail != NULL && strcmp(diag.detail, LVMPS_EFFECT_DETAIL_RESOLVE_CONFLICT) == 0 &&
                  rr.conflicted == 1u &&
                      (rr.flags & (uint32_t)LV_EFFECT_RESOLVE_RESULT_FLAG_CONFLICT_ISOLATED) != 0u &&
                  cr.resolution == (uint32_t)LV_RESOLUTION_COMMITTED &&
                  cr.resolution_source != NULL && strcmp(cr.resolution_source, "ext.source.c1") == 0 &&
                  cr.state == (uint32_t)LV_CONTRIBUTION_ISOLATED &&
                  (cr.flags & (uint32_t)LV_CONTRIBUTION_FLAG_ISOLATED) != 0u,
              "err=%u detail=%s conflicted=%u state=%u resolution=%u source=%s", (unsigned)err,
              diag.detail != NULL ? diag.detail : "NULL", rr.conflicted, cr.state, cr.resolution,
              cr.resolution_source != NULL ? cr.resolution_source : "NULL");
    {
        int before = i2.real_calls;
        memset(&dres, 0, sizeof(dres));
        memset(&diag, 0, sizeof(diag));
        dq.contribution_id = b3.contribution_id;
        dq.disposal_record_id = b3.disposal_record_id;
        dq.op = m6a_op(3u);
        err = eo->dispose(fx.effects, &dq, &dres, &diag);
        m6a_check(&ctx, "conflict.isolated_dispose_refused",
                  err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
                      strcmp(diag.detail, LVMPS_EFFECT_DETAIL_ISOLATED) == 0 &&
                      i2.real_calls == before &&
                      dres.outcome == (uint32_t)LV_EFFECT_DISPOSE_REFUSED,
                  "err=%u detail=%s calls=%d", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL",
                  i2.real_calls);
    }

    /* ---- C4: responsibility transfer ---- */
    memset(&diag, 0, sizeof(diag));
    err = p2_begin(&fx, &dom, 4u, 6u, "d4", &b4, &diag);
    if (p2_shadow(&fx, &b4, 4u, 6u, tmpl_hash, &s2, &i2, &sref4, &diag) != LV_OK ||
        p2_apply(&fx, &b4, 4u, sref4, (uint32_t)LV_FINISH_UNKNOWN, &ar, &diag) != LV_OK) {
        m6a_check(&ctx, "transfer.setup", false, "setup failed");
    }
    {
        lv_effect_transfer tr;
        lv_effect_transfer_result tres;
        memset(&tr, 0, sizeof(tr));
        tr.struct_size = (uint32_t)sizeof(tr);
        tr.scope = domain_cell;
        tr.domain_id = dom.domain_id;
        tr.execution_generation = 7u;
        tr.old_responsible = "alice";
        tr.new_responsible = "bob";
        tr.old_control_generation = 1u;
        tr.new_control_generation = 2u;
        tr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        tr.now = fx.now;
        memset(&tres, 0, sizeof(tres));
        memset(&diag, 0, sizeof(diag));
        err = eo->transfer_responsibility(fx.effects, &tr, &tres, &diag);
        m6a_check(&ctx, "transfer.requires_confirmed_acceptance",
                  err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_EFFECT_DETAIL_HANDOVER_UNCONFIRMED) == 0 &&
                      tres.transferred == 0u,
                  "err=%u detail=%s transferred=%u", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", tres.transferred);
        tr.acceptance_ref = "accept.bob";
        tr.old_control_generation = 2u;
        tr.new_control_generation = 2u;
        memset(&tres, 0, sizeof(tres));
        memset(&diag, 0, sizeof(diag));
        err = eo->transfer_responsibility(fx.effects, &tr, &tres, &diag);
        m6a_check(&ctx, "transfer.requires_newer_control_generation",
                  err == LV_E_CONSTRAINT_CHANGED && diag.reason == LV_REASON_CONSTRAINT_CHANGED &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_EFFECT_DETAIL_HANDOVER_CONTROL) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        tr.old_control_generation = 1u;
        tr.new_control_generation = 2u;
        memset(&tres, 0, sizeof(tres));
        memset(&diag, 0, sizeof(diag));
        err = eo->transfer_responsibility(fx.effects, &tr, &tres, &diag);
        m6a_check(&ctx, "transfer.accepted_handover_ref_and_counts",
                  err == LV_OK && tres.transferred >= 1u && tres.handover_ref != 0u &&
                      (tres.flags & (uint32_t)LV_EFFECT_TRANSFER_FLAG_ACCEPTED) != 0u &&
                      (tres.flags & (uint32_t)LV_EFFECT_TRANSFER_FLAG_OLD_LOST_WRITE) != 0u,
                  "err=%u transferred=%u remaining=%u ref=%llu flags=%x detail=%s", (unsigned)err,
                  tres.transferred, tres.remaining, (unsigned long long)tres.handover_ref, tres.flags,
                  diag.detail != NULL ? diag.detail : "NULL");
        memset(&cr, 0, sizeof(cr));
        (void)eo->get_contribution(fx.effects, b4.contribution_id, &cr, &diag);
        m6a_check(&ctx, "transfer.contribution_responsible_and_evidence",
                  cr.responsible != NULL && strcmp(cr.responsible, "bob") == 0 &&
                      cr.responsible_hash == m6a_fnv1a64("bob", 3u) &&
                      cr.handover_ref == tres.handover_ref &&
                      (cr.flags & (uint32_t)LV_CONTRIBUTION_FLAG_TRANSFERRED) != 0u &&
                      cr.contribution_id == b4.contribution_id &&
                      cr.op.sequence == 4u,
                  "resp=%s handover=%llu want=%llu flags=%x cid=%llu",
                  cr.responsible != NULL ? cr.responsible : "NULL",
                  (unsigned long long)cr.handover_ref, (unsigned long long)tres.handover_ref, cr.flags,
                  (unsigned long long)cr.contribution_id);
    }
    {
        int before = i2.real_calls;
        memset(&dq, 0, sizeof(dq));
        dq.struct_size = (uint32_t)sizeof(dq);
        dq.contribution_id = b4.contribution_id;
        dq.disposal_record_id = b4.disposal_record_id;
        dq.op = m6a_op(4u);
        dq.requester_id_hash = m6a_fnv1a64("alice", 5u);
        dq.now = fx.now;
        dq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&dres, 0, sizeof(dres));
        memset(&diag, 0, sizeof(diag));
        err = eo->dispose(fx.effects, &dq, &dres, &diag);
        m6a_check(&ctx, "transfer.old_party_not_responsible",
                  err == LV_E_NOT_READY || err == LV_E_OWNER_MISMATCH,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        (void)before;
    }
    {
        memset(&rr, 0, sizeof(rr));
        memset(&diag, 0, sizeof(diag));
        err = p2_resolve(&fx, b4.contribution_id, b4.disposal_record_id, 4u,
                         (uint32_t)LV_RESOLUTION_COMMITTED, "ext.source.4", (uint32_t)LV_EVIDENCE_POLICY, &rr, &diag);
        if (err != LV_OK) {
            m6a_check(&ctx, "transfer.resolve_after_handover", false, "err=%u detail=%s", (unsigned)err,
                      diag.detail != NULL ? diag.detail : "NULL");
        }
        memset(&dres, 0, sizeof(dres));
        memset(&diag, 0, sizeof(diag));
        dq.requester_id_hash = m6a_fnv1a64("alice", 5u);
        err = eo->dispose(fx.effects, &dq, &dres, &diag);
        m6a_check(&ctx, "transfer.old_party_cannot_dispose_after_handover",
                  m6a_expect(err, &diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                             LVMPS_EFFECT_DETAIL_NOT_RESPONSIBLE),
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        dq.requester_id_hash = m6a_fnv1a64("bob", 3u);
        memset(&dres, 0, sizeof(dres));
        memset(&diag, 0, sizeof(diag));
        err = eo->dispose(fx.effects, &dq, &dres, &diag);
        m6a_check(&ctx, "transfer.new_party_dispose_ok",
                  err == LV_OK && dres.state == (uint32_t)LV_CONTRIBUTION_UNDONE &&
                      dres.disposal_record_id == b4.disposal_record_id,
                  "err=%u state=%u detail=%s", (unsigned)err, dres.state,
                  diag.detail != NULL ? diag.detail : "NULL");
    }

    /* ---- close with pending retained; no reopen; REGISTERED blocks close ---- */
    {
        lv_effect_domain dom2;
        lv_effect_domain got;
        lv_effect_domain_close cl;
        lv_effect_begin_result b5;
        lv_effect_begin_result b6;
        uint64_t sref5 = 0u;
        uint64_t sref6 = 0u;
        memset(&dom2, 0, sizeof(dom2));
        memset(&diag, 0, sizeof(diag));
        dspec.owner = m6a_cell(1u, 103u, 1u);
        err = eo->create_domain(fx.effects, &dspec, &dom2, &diag);
        m6a_check(&ctx, "close.second_domain_created", err == LV_OK && dom2.domain_id != dom.domain_id,
                  "err=%u id=%llu", (unsigned)err, (unsigned long long)dom2.domain_id);
        err = p2_begin(&fx, &dom2, 5u, 7u, "d5", &b5, &diag);
        if (err != LV_OK) {
            m6a_check(&ctx, "close.begin_registered", false, "err=%u", (unsigned)err);
        }
        memset(&cl, 0, sizeof(cl));
        cl.struct_size = (uint32_t)sizeof(cl);
        cl.domain_id = dom2.domain_id;
        cl.execution_generation = 7u;
        cl.now = fx.now;
        cl.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&got, 0, sizeof(got));
        memset(&diag, 0, sizeof(diag));
        err = eo->close_domain(fx.effects, &cl, &got, &diag);
        (void)eo->get_domain(fx.effects, dom2.domain_id, &got, &diag);
        m6a_check(&ctx, "close.with_registered_refused_stays_open",
                  err != LV_OK && got.state == (uint32_t)LV_EFFECT_DOMAIN_OPEN,
                  "err=%u detail=%s state=%u", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", got.state);
        err = p2_shadow(&fx, &b5, 5u, 7u, tmpl_hash, &s2, &i2, &sref5, &diag);
        if (err != LV_OK || p2_apply(&fx, &b5, 5u, sref5, (uint32_t)LV_FINISH_UNKNOWN, &ar, &diag) != LV_OK) {
            m6a_check(&ctx, "close.make_pending", false, "setup failed");
        }
        memset(&got, 0, sizeof(got));
        memset(&diag, 0, sizeof(diag));
        err = eo->close_domain(fx.effects, &cl, &got, &diag);
        m6a_check(&ctx, "close.pending_retained_closed",
                  err == LV_OK && got.state == (uint32_t)LV_EFFECT_DOMAIN_CLOSED &&
                      (got.flags & (uint32_t)LV_EFFECT_DOMAIN_FLAG_PENDING_EXTERNAL) != 0u &&
                      got.pending_contributions >= 1u && got.closed_at.ns != 0u,
                  "err=%u state=%u flags=%x pending=%llu closed_at=%llu", (unsigned)err, got.state,
                  got.flags, (unsigned long long)got.pending_contributions,
                  (unsigned long long)got.closed_at.ns);
        memset(&diag, 0, sizeof(diag));
        err = p2_begin(&fx, &dom2, 6u, 8u, "d6", &b6, &diag);
        m6a_check(&ctx, "close.begin_on_closed_domain_rejected",
                  err == LV_E_DESTROYED || err == LV_E_DRAINING || err == LV_E_NOT_READY,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        memset(&got, 0, sizeof(got));
        memset(&diag, 0, sizeof(diag));
        err = eo->close_domain(fx.effects, &cl, &got, &diag);
        m6a_check(&ctx, "close.cannot_close_twice", err != LV_OK,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        memset(&got, 0, sizeof(got));
        memset(&diag, 0, sizeof(diag));
        err = eo->get_domain(fx.effects, dom2.domain_id, &got, &diag);
        m6a_check(&ctx, "close.domain_and_pending_still_readable",
                  err == LV_OK && got.state == (uint32_t)LV_EFFECT_DOMAIN_CLOSED &&
                      got.pending_contributions >= 1u && got.contribution_count >= 1u,
                  "err=%u state=%u pending=%llu total=%llu", (unsigned)err, got.state,
                  (unsigned long long)got.pending_contributions,
                  (unsigned long long)got.contribution_count);
        {
            lv_effect_pending_filter pf;
            memset(&pf, 0, sizeof(pf));
            memset(items, 0, sizeof(items));
            pf.struct_size = (uint32_t)sizeof(pf);
            pf.domain_id = dom2.domain_id;
            count = 0u;
            memset(&diag, 0, sizeof(diag));
            err = eo->export_pending(fx.effects, &pf, items, 8u, &count, &diag);
            m6a_check(&ctx, "close.pending_exported_after_close",
                      err == LV_OK && count >= 1u && items[0].next_responsible == NULL &&
                          items[0].action == 0u &&
                          items[0].resolution == (uint32_t)LV_RESOLUTION_UNKNOWN,
                      "err=%u count=%u action=%u next=%s resolution=%u", (unsigned)err, count,
                      count > 0u ? items[0].action : 0u,
                      count > 0u && items[0].next_responsible != NULL ? items[0].next_responsible : "NULL",
                      count > 0u ? items[0].resolution : 0u);
        }
        (void)b6;
        (void)sref6;
    }

    printf("INFO p02-scratch %s\n", fx.root);
    m6a_fx_destroy(&fx);
    return m6a_finish(&ctx);
}

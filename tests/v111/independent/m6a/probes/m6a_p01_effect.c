/* M6a-P01 independent effect/disposal probe: templates, domains, begin record,
 * shadow nine-step zero-real-write oracle, apply, dispose, shared-write refusal,
 * independence evidence, resolve batch and responsibility transfer.
 * Only public headers + local probe headers are included. */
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

typedef struct shadow_ctx {
    uint8_t iso[64];
    uint8_t unbound_a[8];
    uint8_t unbound_b[8];
    int change_unbound;
    int fp_calls;
    int isolate_calls;
    int apply_calls;
    int snapshot_calls;
    int compare_calls;
    int release_calls;
    int fail_apply;
    uint64_t real_writes;
} shadow_ctx;

typedef struct inv_ctx {
    lv_effects *effects;
    uint64_t contribution_id;
    int shadow_calls;
    int real_calls;
    int fail_trial;
    int corrupt_restore;
    int reentrant_checked;
    int reentrant_ok;
    lv_err reentrant_err;
    uint8_t *iso;
    size_t iso_len;
    const uint8_t *baseline;
    size_t baseline_len;
    uint32_t real_outcome;
} inv_ctx;

static lv_err sh_isolate(void *vctx, const lv_shadow_request *req,
                         lv_effect_blob *out, lv_diag *diag) {
    shadow_ctx *s = (shadow_ctx *)vctx;
    (void)req;
    (void)diag;
    s->isolate_calls++;
    if (req->baseline.len == 0u || req->baseline.len > sizeof(s->iso)) {
        return LV_E_OUT_OF_SCOPE;
    }
    memcpy(s->iso, req->baseline.data, req->baseline.len);
    *out = mkblob(s->iso, req->baseline.len);
    return LV_OK;
}

static lv_err sh_apply_forward(void *vctx, lv_effect_blob iso,
                               const lv_shadow_request *req,
                               lv_effect_blob *out_observed,
                               uint64_t *out_real_writes, lv_diag *diag) {
    shadow_ctx *s = (shadow_ctx *)vctx;
    (void)req;
    (void)diag;
    s->apply_calls++;
    if (s->fail_apply != 0 || iso.len == 0u || iso.data == NULL) {
        return LV_E_OUT_OF_SCOPE;
    }
    memset(s->iso, 0, sizeof(s->iso));
    memcpy(s->iso, iso.data, iso.len);
    s->iso[0] ^= 0xFFu;
    *out_real_writes = s->real_writes;
    *out_observed = mkblob(s->iso, iso.len);
    return LV_OK;
}

static lv_err sh_snapshot(void *vctx, lv_effect_blob target,
                          lv_effect_blob *out_canonical, lv_diag *diag) {
    shadow_ctx *s = (shadow_ctx *)vctx;
    (void)diag;
    s->snapshot_calls++;
    *out_canonical = mkblob(target.data != NULL ? target.data : s->iso, target.len);
    return LV_OK;
}

static lv_err sh_compare(void *vctx, lv_effect_blob expected, lv_effect_blob actual,
                         uint64_t *out_equal, uint64_t *out_first_diff, lv_diag *diag) {
    shadow_ctx *s = (shadow_ctx *)vctx;
    size_t n;
    uint64_t diff = 0u;
    (void)diag;
    s->compare_calls++;
    n = expected.len < actual.len ? expected.len : actual.len;
    for (size_t i = 0; i < n; i++) {
        if (expected.data == NULL || actual.data == NULL ||
            expected.data[i] != actual.data[i]) {
            diff = (uint64_t)i;
            *out_equal = 0u;
            *out_first_diff = diff;
            return LV_OK;
        }
    }
    *out_equal = expected.len == actual.len ? 1u : 0u;
    *out_first_diff = expected.len == actual.len ? 0u : n;
    return LV_OK;
}

static lv_err sh_fingerprint(void *vctx, const lv_shadow_request *req,
                             lv_effect_blob *out, lv_diag *diag) {
    shadow_ctx *s = (shadow_ctx *)vctx;
    (void)req;
    (void)diag;
    s->fp_calls++;
    if (s->change_unbound != 0 && s->fp_calls >= 2) {
        *out = mkblob(s->unbound_b, sizeof(s->unbound_b));
    } else {
        *out = mkblob(s->unbound_a, sizeof(s->unbound_a));
    }
    return LV_OK;
}

static lv_err sh_release(void *vctx, lv_effect_blob iso, lv_diag *diag) {
    shadow_ctx *s = (shadow_ctx *)vctx;
    (void)iso;
    (void)diag;
    s->release_calls++;
    return LV_OK;
}

static lv_err probe_invoke(void *vctx, const lv_disposal_call *call,
                           lv_disposal_call_result *out) {
    inv_ctx *ic = (inv_ctx *)vctx;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if ((call->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_SHADOW) != 0u) {
        ic->shadow_calls++;
        if (ic->fail_trial != 0) {
            out->status = LV_E_OUT_OF_SCOPE;
            out->outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
            return LV_E_OUT_OF_SCOPE;
        }
        if ((call->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_TRIAL_INVERSE) == 0u) {
            if (ic->iso != NULL && ic->baseline != NULL &&
                ic->baseline_len <= ic->iso_len) {
                memcpy(ic->iso, ic->baseline, ic->baseline_len);
                if (ic->corrupt_restore != 0) {
                    ic->iso[0] ^= 0x01u;
                }
            }
        }
        out->status = LV_OK;
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
        out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
        return LV_OK;
    }
    ic->real_calls++;
    if (ic->effects != NULL && ic->reentrant_checked == 0) {
        lv_contribution_record cr;
        lv_diag rd;
        memset(&cr, 0, sizeof(cr));
        memset(&rd, 0, sizeof(rd));
        ic->reentrant_checked = 1;
        ic->reentrant_err = lvmps_effect_ops_v1()->get_contribution(
            ic->effects, ic->contribution_id, &cr, &rd);
        ic->reentrant_ok = ic->reentrant_err == LV_OK ? 1 : 0;
    }
    out->status = LV_OK;
    out->outcome = ic->real_outcome;
    out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
    out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
    return LV_OK;
}

static void fill_probe(lv_shadow_probe *p, shadow_ctx *s) {
    memset(p, 0, sizeof(*p));
    p->struct_size = (uint32_t)sizeof(*p);
    p->ctx = s;
    p->isolate = sh_isolate;
    p->apply_forward = sh_apply_forward;
    p->snapshot = sh_snapshot;
    p->compare = sh_compare;
    p->fingerprint_unbound = sh_fingerprint;
    p->release = sh_release;
}

static void fill_entry(lv_disposal_entry *e, const char *ref, uint64_t provider_hash) {
    memset(e, 0, sizeof(*e));
    e->kind = (uint32_t)LV_EFFECT_ENTRY_KERNEL_SERVICE;
    e->path_class = (uint32_t)LV_DISPOSAL_SLOW;
    e->api_version = 1u;
    e->entry_ref = ref;
    e->entry_ref_hash = m6a_fnv1a64(ref, strlen(ref));
    e->provider_id_hash = provider_hash;
    e->provider_version = 1u;
}

static void fill_template(lv_disposal_template *t, uint64_t id, uint32_t boundary,
                          lv_cell_id target_domain) {
    static const char *ref = "probe.entry.inverse";
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    t->template_id = id;
    t->template_version = 1u;
    t->target_domain = target_domain;
    t->responsible = "alice";
    t->responsible_hash = m6a_fnv1a64("alice", 5u);
    t->impact = mkblob(k_impact, sizeof(k_impact));
    if (boundary == (uint32_t)LV_EFFECT_IN_BOUND) {
        t->flags = (uint32_t)LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED;
        t->disposal_kind = (uint32_t)LV_EFFECT_DISPOSAL_INVERSE;
        t->boundary = (uint32_t)LV_EFFECT_IN_BOUND;
        t->reversibility = (uint32_t)LV_EFFECT_REVERSIBILITY_VERIFIED_INVERSE;
        t->effect_kind = (uint32_t)LV_EFFECT_STATE;
        t->queryable = 0u;
        t->idempotent = 1u;
        t->shadow_required = 1u;
        t->idempotency_scope = "scope.a";
        t->idempotency_scope_hash = m6a_fnv1a64("scope.a", 7u);
        fill_entry(&t->entry, ref, m6a_fnv1a64("provider.inverse", 16u));
        t->entry.kind = (uint32_t)LV_EFFECT_ENTRY_KERNEL_SERVICE;
    } else {
        t->flags = 0u;
        t->disposal_kind = (uint32_t)LV_EFFECT_DISPOSAL_COMPENSATION;
        t->boundary = (uint32_t)LV_EFFECT_OUT_OF_BOUND;
        t->reversibility = (uint32_t)LV_EFFECT_REVERSIBILITY_FORWARD_COMPENSATION;
        t->effect_kind = (uint32_t)LV_EFFECT_STATE;
        t->queryable = 0u;
        t->idempotent = 0u;
        t->shadow_required = 0u;
        fill_entry(&t->entry, "probe.entry.forward", m6a_fnv1a64("provider.forward", 16u));
    }
}

static void fill_domain_spec(lv_effect_domain_spec *s, lv_cell_id owner, lv_cell_id instance) {
    memset(s, 0, sizeof(*s));
    s->struct_size = (uint32_t)sizeof(*s);
    s->owner = owner;
    s->instance = instance;
    s->execution_generation = 7u;
    s->responsible = "alice";
    s->required_durability = (uint32_t)LV_AT2_MULTI_FILE;
}

int main(void) {
    m6a_ctx ctx;
    m6a_fx fx;
    const lv_effect_ops *eo = lvmps_effect_ops_v1();
    const lv_faults_ops *fo = lvmps_faults_ops_v1();
    lv_diag diag;
    lv_err err;
    lv_cell_id domain_cell;
    lv_cell_id inst_cell;
    lv_effect_domain dom;
    lv_effect_domain_spec dspec;
    lv_disposal_template tmpl;
    lv_disposal_template_reg treg;
    lv_disposal_template tmpl_out;
    lv_effect_begin_request bq;
    lv_effect_begin_result br;
    lv_contribution_record cr;
    lv_disposal_record dr;
    inv_ctx ic;
    shadow_ctx sc;
    lv_shadow_probe sp;
    lv_shadow_request sr;
    lv_shadow_result sres;
    lv_effect_apply_request aq;
    lv_effect_apply_result ar;
    lv_effect_dispose_request dq;
    lv_effect_dispose_result dres;
    uint64_t contrib_b = 0u;

    m6a_init(&ctx, "M6a-P01", getenv("M6A_BACKEND") != NULL ? getenv("M6A_BACKEND") : "real-abi");
    if (eo == NULL || eo->open == NULL || fo == NULL || fo->open == NULL) {
        m6a_blocked(&ctx, "effect.ops.available", "ops symbol missing");
        return m6a_finish(&ctx);
    }
    if (m6a_fx_init(&fx, "p01") != 0) {
        m6a_blocked(&ctx, "fixture.init", "scratch/arena init failed");
        return m6a_finish(&ctx);
    }
    err = m6a_store_open(&fx, (uint32_t)LV_AT3_REPO_COMMIT);
    if (err != LV_OK) {
        m6a_blocked(&ctx, "fixture.store", "store open failed err=%u", (unsigned)err);
        m6a_fx_destroy(&fx);
        return m6a_finish(&ctx);
    }
    if (m6a_faults_open(&fx, 1, 128u, 512u, 64u, 8u, 2u, (uint32_t)LV_AT2_MULTI_FILE) != LV_OK ||
        m6a_effects_open(&fx, 32u, 16u, 64u, 64u, 16u, UINT64_C(0x656666656374)) != LV_OK) {
        m6a_blocked(&ctx, "fixture.effects", "effects/faults open failed");
        m6a_fx_destroy(&fx);
        return m6a_finish(&ctx);
    }
    domain_cell = m6a_cell(1u, 101u, 1u);
    inst_cell = m6a_cell(1u, 102u, 1u);
    memset(&ic, 0, sizeof(ic));
    memset(&sc, 0, sizeof(sc));
    memcpy(sc.unbound_a, k_unbound, sizeof(k_unbound));
    memcpy(sc.unbound_b, k_unbound, sizeof(k_unbound));
    sc.unbound_b[7] = '1';
    sc.unbound_b[7] = '1';
    ic.baseline = k_base;
    ic.baseline_len = sizeof(k_base);
    ic.iso = sc.iso;
    ic.iso_len = sizeof(sc.iso);
    ic.iso_len = sizeof(sc.iso);
    ic.real_outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
    ic.effects = fx.effects;
    fill_probe(&sp, &sc);

    /* ---- template rules ---- */
    fill_template(&tmpl, 101u, (uint32_t)LV_EFFECT_IN_BOUND, domain_cell);
    memset(&treg, 0, sizeof(treg));
    memset(&diag, 0, sizeof(diag));
    treg.struct_size = (uint32_t)sizeof(treg);
    treg.tmpl = tmpl;
    treg.invoke = probe_invoke;
    treg.ctx = &ic;
    err = eo->register_template(fx.effects, &treg, &tmpl_out, &diag);
    m6a_check(&ctx, "template.inbound.register", err == LV_OK && tmpl_out.content_hash != 0u &&
                  tmpl_out.template_id == 101u, "err=%u hash=%llu", (unsigned)err,
              (unsigned long long)tmpl_out.content_hash);
    {
        uint64_t h = tmpl_out.content_hash;
        memset(&tmpl_out, 0, sizeof(tmpl_out));
        memset(&diag, 0, sizeof(diag));
        err = eo->register_template(fx.effects, &treg, &tmpl_out, &diag);
        m6a_check(&ctx, "template.same_identity_idempotent",
                  err == LV_OK && tmpl_out.content_hash == h,
                  "err=%u hash=%llu want=%llu", (unsigned)err,
                  (unsigned long long)tmpl_out.content_hash, (unsigned long long)h);
    }
    {
        lv_disposal_template_reg bad = treg;
        bad.tmpl.responsible = "bob";
        bad.tmpl.responsible_hash = m6a_fnv1a64("bob", 3u);
        memset(&diag, 0, sizeof(diag));
        err = eo->register_template(fx.effects, &bad, &tmpl_out, &diag);
        m6a_check(&ctx, "template.same_version_conflict",
                  m6a_expect(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                             LVMPS_EFFECT_DETAIL_TEMPLATE_CONFLICT),
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        lv_disposal_template_reg bad = treg;
        bad.tmpl.template_id = 199u;
        bad.tmpl.disposal_kind = (uint32_t)LV_EFFECT_DISPOSAL_COMPENSATION;
        memset(&diag, 0, sizeof(diag));
        err = eo->register_template(fx.effects, &bad, &tmpl_out, &diag);
        m6a_check(&ctx, "template.inbound_needs_inverse",
                  err != LV_OK && err != LV_E_INTERNAL,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        memset(&diag, 0, sizeof(diag));
        memset(&tmpl_out, 0, sizeof(tmpl_out));
        err = eo->get_template(fx.effects, 999u, 1u, &tmpl_out, &diag);
        m6a_check(&ctx, "template.missing",
                  m6a_expect(err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                             LVMPS_EFFECT_DETAIL_TEMPLATE_MISSING),
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    fill_template(&tmpl, 102u, (uint32_t)LV_EFFECT_OUT_OF_BOUND, domain_cell);
    memset(&treg, 0, sizeof(treg));
    treg.struct_size = (uint32_t)sizeof(treg);
    treg.tmpl = tmpl;
    treg.invoke = probe_invoke;
    treg.ctx = &ic;
    memset(&diag, 0, sizeof(diag));
    err = eo->register_template(fx.effects, &treg, &tmpl_out, &diag);
    m6a_check(&ctx, "template.outbound.register", err == LV_OK && tmpl_out.content_hash != 0u,
              "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");

    /* ---- domain create/get/close rules ---- */
    fill_domain_spec(&dspec, domain_cell, inst_cell);
    memset(&dom, 0, sizeof(dom));
    memset(&diag, 0, sizeof(diag));
    err = eo->create_domain(fx.effects, &dspec, &dom, &diag);
    m6a_check(&ctx, "domain.create.open_empty",
              err == LV_OK && dom.domain_id != 0u && dom.state == (uint32_t)LV_EFFECT_DOMAIN_OPEN &&
                  dom.contribution_count == 0u && dom.responsible_hash == m6a_fnv1a64("alice", 5u),
              "err=%u state=%u id=%llu", (unsigned)err, dom.state, (unsigned long long)dom.domain_id);

    /* ---- in-bound begin: record completeness + stable ids ---- */
    memset(&bq, 0, sizeof(bq));
    bq.struct_size = (uint32_t)sizeof(bq);
    bq.effect_domain_id = dom.domain_id;
    bq.domain = domain_cell;
    bq.instance = inst_cell;
    bq.execution_generation = 7u;
    bq.op = m6a_op(1u);
    bq.commit_ref = 77u;
    bq.template_id = 101u;
    bq.template_version = 1u;
    bq.target_ref = "target.x";
    bq.target_generation = 3u;
    bq.expected_version = 11u;
    bq.baseline = mkblob(k_base, sizeof(k_base));
    bq.canonical_input = mkblob(k_input, sizeof(k_input));
    bq.read_set = mkblob(k_read, sizeof(k_read));
    bq.write_set = mkblob(k_write, sizeof(k_write));
    bq.observable = mkblob(k_obs, sizeof(k_obs));
    bq.version = 5u;
    bq.recovery_version = 1u;
    bq.responsible = "alice";
    bq.idempotency_scope = "scope.a.sub";
    bq.dedup_key = "dedup-1";
    bq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    bq.now = fx.now;
    memset(&br, 0, sizeof(br));
    memset(&diag, 0, sizeof(diag));
    err = eo->begin_operation(fx.effects, &bq, &br, &diag);
    m6a_check(&ctx, "begin.registered_persisted_ids",
              err == LV_OK && br.state == (uint32_t)LV_CONTRIBUTION_REGISTERED &&
                  br.record_state == (uint32_t)LV_DISPOSAL_RECORD_REGISTERED &&
                  br.persisted == 1u && br.contribution_id != 0u &&
                  br.disposal_record_id != 0u && br.record_generation == 1u &&
                  br.disposal.record_id == br.disposal_record_id && br.disposal.template_id == 101u,
              "err=%u state=%u recstate=%u persisted=%u cid=%llu rid=%llu gen=%llu",
              (unsigned)err, br.state, br.record_state, br.persisted,
              (unsigned long long)br.contribution_id, (unsigned long long)br.disposal_record_id,
              (unsigned long long)br.record_generation);
    ic.contribution_id = br.contribution_id;
    memset(&cr, 0, sizeof(cr));
    memset(&diag, 0, sizeof(diag));
    err = eo->get_contribution(fx.effects, br.contribution_id, &cr, &diag);
    if (err == LV_OK) {
        m6a_check(&ctx, "contribution.fields_complete",
                  cr.contribution_id == br.contribution_id &&
                      cr.effect_domain_id == dom.domain_id &&
                      cr.domain.instance == domain_cell.instance &&
                      cr.instance.instance == inst_cell.instance &&
                      cr.execution_generation == 7u &&
                      cr.op.sequence == bq.op.sequence && cr.commit_ref == 77u &&
                      cr.target_ref != NULL && strcmp(cr.target_ref, "target.x") == 0 &&
                      cr.target_generation == 3u && cr.expected_version == 11u &&
                      cr.version == 5u,
                  "state=%u gen=%llu flags=%x", cr.state,
                  (unsigned long long)cr.record_generation, cr.flags);
    }
    if (cr.contribution_id == br.contribution_id && cr.effect_domain_id == dom.domain_id &&
        cr.domain.instance == domain_cell.instance && cr.instance.instance == inst_cell.instance &&
        cr.execution_generation == 7u && cr.op.sequence == bq.op.sequence && cr.commit_ref == 77u &&
        cr.target_generation == 3u && cr.expected_version == 11u && cr.version == 5u &&
        cr.target_ref != NULL && strcmp(cr.target_ref, "target.x") == 0) {
        m6a_check(&ctx, "contribution.begin_record_content", true, "fields matched");
    } else if (err == LV_OK) {
        m6a_check(&ctx, "contribution.record_complete", false, "fields mismatch");
    }
    if (err == LV_OK) {
        m6a_check(&ctx, "contribution.begin_record_content",
                  cr.record_generation == 1u && cr.state == (uint32_t)LV_CONTRIBUTION_REGISTERED &&
                      cr.disposal.record_id == br.disposal_record_id &&
                      cr.responsible != NULL && strcmp(cr.responsible, "alice") == 0 &&
                      cr.responsible_hash == m6a_fnv1a64("alice", 5u) &&
                      cr.idempotency_scope != NULL && strcmp(cr.idempotency_scope, "scope.a.sub") == 0 &&
                      cr.dedup_key != NULL && strcmp(cr.dedup_key, "dedup-1") == 0 &&
                      cr.write_set.len == sizeof(k_write) && cr.write_set.data != NULL &&
                      memcmp(cr.write_set.data, k_write, sizeof(k_write)) == 0 &&
                      cr.write_set.digest == m6a_fnv1a64(k_write, sizeof(k_write)) &&
                      cr.content_hash != 0u &&
                      (cr.flags & (uint32_t)LV_CONTRIBUTION_FLAG_SHADOW_REQUIRED) != 0u &&
                      (cr.flags & (uint32_t)LV_CONTRIBUTION_FLAG_IDEMPOTENT) != 0u,
                  "gen=%llu flags=%x wlen=%zu wdig=%llu wantdig=%llu",
                  (unsigned long long)cr.record_generation, cr.flags, cr.write_set.len,
                  (unsigned long long)cr.write_set.digest,
                  (unsigned long long)m6a_fnv1a64(k_write, sizeof(k_write)));
    }
    memset(&dr, 0, sizeof(dr));
    memset(&diag, 0, sizeof(diag));
    err = eo->get_disposal_record(fx.effects, br.disposal_record_id, &dr, &diag);
    m6a_check(&ctx, "disposal_record.per_operation_basis",
              err == LV_OK && dr.state == (uint32_t)LV_DISPOSAL_RECORD_REGISTERED &&
                  dr.contribution_id == br.contribution_id && dr.record_generation == 1u &&
                  dr.template_id == 101u && dr.template_version == 1u &&
                  dr.baseline.len == sizeof(k_base) && dr.baseline.data != NULL &&
                  memcmp(dr.baseline.data, k_base, sizeof(k_base)) == 0 &&
                  dr.target_ref != NULL && strcmp(dr.target_ref, "target.x") == 0 &&
                  dr.entry.entry_ref != NULL && strcmp(dr.entry.entry_ref, "probe.entry.inverse") == 0 &&
                  dr.responsible != NULL && strcmp(dr.responsible, "alice") == 0 &&
                  dr.content_hash != 0u,
              "err=%u state=%u baseline_len=%zu entry=%s", (unsigned)err, dr.state, dr.baseline.len,
              dr.entry.entry_ref != NULL ? dr.entry.entry_ref : "NULL");

    /* duplicate begin: same op + same content -> same ids, idempotent */
    {
        lv_effect_begin_result br2;
        memset(&br2, 0, sizeof(br2));
        memset(&diag, 0, sizeof(diag));
        err = eo->begin_operation(fx.effects, &bq, &br2, &diag);
        m6a_check(&ctx, "begin.duplicate_same_content_same_ids",
                  err == LV_OK && br2.contribution_id == br.contribution_id &&
                      br2.disposal_record_id == br.disposal_record_id &&
                      (br2.flags & (uint32_t)LV_EFFECT_BEGIN_RESULT_FLAG_IDEMPOTENT) != 0u,
                  "err=%u cid=%llu rid=%llu flags=%x detail=%s", (unsigned)err,
                  (unsigned long long)br2.contribution_id,
                  (unsigned long long)br2.disposal_record_id, br2.flags,
                  diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        lv_effect_begin_request bad = bq;
        lv_effect_begin_result br2;
        bad.target_generation = 999u;
        memset(&br2, 0, sizeof(br2));
        memset(&diag, 0, sizeof(diag));
        err = eo->begin_operation(fx.effects, &bad, &br2, &diag);
        m6a_check(&ctx, "begin.duplicate_op_diff_content_rejected",
                  m6a_expect(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                             LVMPS_EFFECT_DETAIL_RECORD_CONFLICT) &&
                      br2.contribution_id == 0u && br2.disposal_record_id == 0u,
                  "err=%u detail=%s cid=%llu", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL",
                  (unsigned long long)br2.contribution_id);
    }
    {
        lv_effect_begin_request bad = bq;
        lv_effect_begin_result br2;
        bad.op = m6a_op(99u);
        bad.idempotency_scope = "other.scope";
        memset(&br2, 0, sizeof(br2));
        memset(&diag, 0, sizeof(diag));
        err = eo->begin_operation(fx.effects, &bad, &br2, &diag);
        m6a_check(&ctx, "begin.idempotency_scope_outside_template_rejected",
                  err != LV_OK && br2.contribution_id == 0u,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        lv_effect_begin_request bad = bq;
        lv_effect_begin_result br2;
        bad.op = m6a_op(98u);
        bad.baseline = mkblob(NULL, 0u);
        memset(&br2, 0, sizeof(br2));
        memset(&diag, 0, sizeof(diag));
        err = eo->begin_operation(fx.effects, &bad, &br2, &diag);
        m6a_check(&ctx, "begin.inbound_missing_baseline_rejected",
                  err != LV_OK && br2.contribution_id == 0u,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }

    /* ---- shadow validation: failure cases leave zero state; real writes 0 ---- */
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    sr.op = bq.op;
    sr.contribution_id = br.contribution_id;
    sr.disposal_record_id = br.disposal_record_id;
    sr.expected_record_generation = 1u;
    sr.template_id = 101u;
    sr.template_version = 1u;
    sr.template_hash = tmpl_out.content_hash;
    {
        lv_disposal_template got;
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        memset(&diag, 0, sizeof(diag));
        if (eo->get_template(fx.effects, 101u, 1u, &got, &diag) == LV_OK) {
            sr.template_hash = got.content_hash;
        }
    }
    sr.effect_kind = (uint32_t)LV_EFFECT_STATE;
    sr.boundary = (uint32_t)LV_EFFECT_IN_BOUND;
    sr.target_ref = "target.x";
    sr.target_ref_hash = m6a_fnv1a64("target.x", 8u);
    sr.target_generation = 3u;
    sr.expected_version = 11u;
    sr.canonical_input = mkblob(k_input, sizeof(k_input));
    sr.baseline = mkblob(k_base, sizeof(k_base));
    sr.unbound_fingerprint = mkblob(k_unbound, sizeof(k_unbound));
    sr.read_set = mkblob(k_read, sizeof(k_read));
    sr.write_set = mkblob(k_write, sizeof(k_write));
    sr.recovery_version = 1u;
    sr.now = fx.now;
    sr.budget_steps = 16u;
    sr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    sr.probe = &sp;
    {
        lv_shadow_result badres;
        uint64_t gen_before = 1u;
        /* apply before shadow: must refuse and not change state */
        memset(&aq, 0, sizeof(aq));
        memset(&ar, 0, sizeof(ar));
        aq.struct_size = (uint32_t)sizeof(aq);
        aq.contribution_id = br.contribution_id;
        aq.disposal_record_id = br.disposal_record_id;
        aq.op = bq.op;
        aq.commit_ref = 77u;
        aq.outcome = (uint32_t)LV_FINISH_PERFORMED;
        aq.postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        aq.now = fx.now;
        aq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&diag, 0, sizeof(diag));
        err = eo->apply_effect(fx.effects, &aq, &ar, &diag);
        m6a_check(&ctx, "apply.before_shadow_refused",
                  err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                      diag.detail != NULL && strcmp(diag.detail, LVMPS_EFFECT_DETAIL_SHADOW_REQUIRED) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        memset(&cr, 0, sizeof(cr));
        (void)eo->get_contribution(fx.effects, br.contribution_id, &cr, &diag);
        m6a_check(&ctx, "apply.before_shadow_zero_state",
                  cr.state == (uint32_t)LV_CONTRIBUTION_REGISTERED && cr.shadow_ref == 0u &&
                      cr.record_generation == gen_before,
                  "state=%u spread=%llu gen=%llu", cr.state,
                  (unsigned long long)cr.shadow_ref, (unsigned long long)cr.record_generation);

        /* shadow failure: a real-target write observed during the shadow trial */
        uint64_t gen_pre = 1u;
        memset(&badres, 0, sizeof(badres));
        memset(&sc, 0, sizeof(sc));
        memcpy(sc.unbound_a, k_unbound, sizeof(k_unbound));
        memcpy(sc.unbound_b, k_unbound, sizeof(k_unbound));
        sc.unbound_b[7] = '1';
        ic.iso = sc.iso;
        ic.iso_len = sizeof(sc.iso);
        sc.real_writes = 1u;
        memset(&diag, 0, sizeof(diag));
        err = eo->shadow_validate(fx.effects, &sr, &badres, &diag);
        sc.real_writes = 0u;
        m6a_check(&ctx, "shadow.real_writes_nonzero_zero_effect",
                  err != LV_OK && badres.passed == 0u && badres.shadow_ref == 0u &&
                      badres.real_writes == 1u &&
                      (badres.flags & (uint32_t)LV_SHADOW_RESULT_FLAG_REAL_WRITES_NONZERO) != 0u,
                  "err=%u passed=%u rw=%llu flags=%x detail=%s", (unsigned)err, badres.passed,
                  (unsigned long long)badres.real_writes, badres.flags,
                  diag.detail != NULL ? diag.detail : "NULL");
        memset(&cr, 0, sizeof(cr));
        (void)eo->get_contribution(fx.effects, br.contribution_id, &cr, &diag);
        m6a_check(&ctx, "shadow.real_writes_failure_zero_state",
                  cr.state == (uint32_t)LV_CONTRIBUTION_REGISTERED && cr.shadow_ref == 0u &&
                      cr.record_generation == gen_pre,
                  "state=%u spread=%llu gen=%llu", cr.state,
                  (unsigned long long)cr.shadow_ref, (unsigned long long)cr.record_generation);
    }

    /* trial inverse not callable */
    {
        lv_shadow_result badres;
        ic.fail_trial = 1;
        memset(&badres, 0, sizeof(badres));
        memset(&diag, 0, sizeof(diag));
        err = eo->shadow_validate(fx.effects, &sr, &badres, &diag);
        ic.fail_trial = 0;
        m6a_check(&ctx, "shadow.trial_inverse_not_callable",
                  err != LV_OK && badres.passed == 0u && badres.shadow_ref == 0u &&
                      (badres.flags & (uint32_t)LV_SHADOW_RESULT_FLAG_INVERSE_NOT_CALLABLE) != 0u,
                  "err=%u passed=%u flags=%x detail=%s", (unsigned)err, badres.passed,
                  badres.flags, diag.detail != NULL ? diag.detail : "NULL");
    }
    /* baseline mismatch after inverse */
    {
        lv_shadow_result badres;
        ic.corrupt_restore = 1;
        memset(&badres, 0, sizeof(badres));
        memset(&diag, 0, sizeof(diag));
        err = eo->shadow_validate(fx.effects, &sr, &badres, &diag);
        ic.corrupt_restore = 0;
        m6a_check(&ctx, "shadow.inverse_restore_baseline_mismatch",
                  err != LV_OK && badres.passed == 0u && badres.shadow_ref == 0u &&
                      (badres.flags & (uint32_t)LV_SHADOW_RESULT_FLAG_BASELINE_MISMATCH) != 0u,
                  "err=%u passed=%u flags=%x detail=%s", (unsigned)err, badres.passed,
                  badres.flags, diag.detail != NULL ? diag.detail : "NULL");
    }
    /* unbound region fingerprint changed */
    {
        lv_shadow_result badres;
        sc.fp_calls = 0;
        sc.change_unbound = 1;
        memset(&badres, 0, sizeof(badres));
        memset(&diag, 0, sizeof(diag));
        err = eo->shadow_validate(fx.effects, &sr, &badres, &diag);
        sc.change_unbound = 0;
        m6a_check(&ctx, "shadow.undeclared_region_changed",
                  err != LV_OK && badres.passed == 0u && badres.shadow_ref == 0u &&
                      (badres.flags & (uint32_t)LV_SHADOW_RESULT_FLAG_UNBOUND_CHANGED) != 0u,
                  "err=%u passed=%u flags=%x detail=%s", (unsigned)err, badres.passed,
                  badres.flags, diag.detail != NULL ? diag.detail : "NULL");
    }
    /* failures left record at generation 1 with no shadow */
    {
        memset(&cr, 0, sizeof(cr));
        (void)eo->get_contribution(fx.effects, br.contribution_id, &cr, &diag);
        m6a_check(&ctx, "shadow.failures_zero_state",
                  cr.state == (uint32_t)LV_CONTRIBUTION_REGISTERED && cr.shadow_ref == 0u &&
                      cr.record_generation == 1u,
                  "state=%u spread=%llu gen=%llu", cr.state,
                  (unsigned long long)cr.shadow_ref, (unsigned long long)cr.record_generation);
    }
    /* successful shadow validation: zero real writes, all required steps */
    {
        memset(&sres, 0, sizeof(sres));
        memset(&sc, 0, sizeof(sc));
        memcpy(sc.unbound_a, k_unbound, sizeof(k_unbound));
        memcpy(sc.unbound_b, k_unbound, sizeof(k_unbound));
        sc.unbound_b[7] = '1';
        ic.iso = sc.iso;
        ic.iso_len = sizeof(sc.iso);
        memset(&diag, 0, sizeof(diag));
        err = eo->shadow_validate(fx.effects, &sr, &sres, &diag);
        m6a_check(&ctx, "shadow.pass_zero_real_writes",
                  err == LV_OK && sres.passed == 1u && sres.shadow_ref != 0u &&
                      sres.real_writes == 0u && sres.inverse_callable == 1u &&
                      sres.baseline_matched == 1u && sres.unbound_unchanged == 1u &&
                      (sres.flags & (uint32_t)LV_SHADOW_RESULT_FLAG_PASSED) != 0u &&
                      (sres.steps_done & (uint32_t)LV_SHADOW_STEP_REQUIRED_SHADOW) ==
                          (uint32_t)LV_SHADOW_STEP_REQUIRED_SHADOW &&
                      (sres.steps_done & ((uint32_t)LV_SHADOW_STEP_REAL_APPLY |
                                          (uint32_t)LV_SHADOW_STEP_PUBLISH)) == 0u,
                  "err=%u passed=%u ref=%llu rw=%llu steps=%x detail=%s", (unsigned)err,
                  sres.passed, (unsigned long long)sres.shadow_ref,
                  (unsigned long long)sres.real_writes, sres.steps_done,
                  diag.detail != NULL ? diag.detail : "NULL");
        m6a_check(&ctx, "shadow.probe_calls_observed",
                  sc.isolate_calls == 1 && sc.apply_calls == 1 && sc.release_calls == 1 &&
                      sc.compare_calls >= 3 && sc.fp_calls >= 2,
                  "iso=%d apply=%d rel=%d cmp=%d fp=%d", sc.isolate_calls, sc.apply_calls,
                  sc.release_calls, sc.compare_calls, sc.fp_calls);
        memset(&cr, 0, sizeof(cr));
        (void)eo->get_contribution(fx.effects, br.contribution_id, &cr, &diag);
        m6a_check(&ctx, "shadow.record_bound_and_generation_bumped",
                  cr.state == (uint32_t)LV_CONTRIBUTION_REGISTERED &&
                      cr.shadow_ref == sres.shadow_ref && cr.record_generation == 2u &&
                      (cr.flags & (uint32_t)LV_CONTRIBUTION_FLAG_SHADOW_PASSED) != 0u,
                  "state=%u ref=%llu gen=%llu flags=%x", cr.state,
                  (unsigned long long)cr.shadow_ref, (unsigned long long)cr.record_generation,
                  cr.flags);
        memset(&dr, 0, sizeof(dr));
        (void)eo->get_disposal_record(fx.effects, br.disposal_record_id, &dr, &diag);
        m6a_check(&ctx, "shadow.disposal_record_shadow_validated",
                  dr.state == (uint32_t)LV_DISPOSAL_RECORD_SHADOW_VALIDATED &&
                      dr.shadow_ref == sres.shadow_ref,
                  "state=%u ref=%llu", dr.state, (unsigned long long)dr.shadow_ref);
    }

    /* ---- apply: wrong shadow ref refused, correct apply, idempotent, conflict ---- */
    {
        lv_effect_apply_request bad = aq;
        bad.shadow_ref = 12345u;
        memset(&diag, 0, sizeof(diag));
        err = eo->apply_effect(fx.effects, &bad, &ar, &diag);
        m6a_check(&ctx, "apply.wrong_shadow_ref_refused",
                  err != LV_OK && diag.detail != NULL &&
                      strncmp(diag.detail, "effect.shadow", 13u) == 0,
                  "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
    }
    {
        lv_effect_apply_result ar2;
        memset(&diag, 0, sizeof(diag));
        aq.shadow_ref = sres.shadow_ref;
        memset(&ar, 0, sizeof(ar));
        err = eo->apply_effect(fx.effects, &aq, &ar, &diag);
        m6a_check(&ctx, "apply.performed_verified_applied",
                  err == LV_OK && ar.state == (uint32_t)LV_CONTRIBUTION_APPLIED &&
                      ar.record_state == (uint32_t)LV_DISPOSAL_RECORD_APPLIED &&
                      ar.persisted == 1u && ar.shadow_ref == sres.shadow_ref,
                  "err=%u state=%u rec=%u persisted=%u detail=%s", (unsigned)err,
                  ar.state, ar.record_state, ar.persisted,
                  diag.detail != NULL ? diag.detail : "NULL");
        memset(&ar2, 0, sizeof(ar2));
        memset(&diag, 0, sizeof(diag));
        err = eo->apply_effect(fx.effects, &aq, &ar2, &diag);
        m6a_check(&ctx, "apply.same_outcome_idempotent",
                  err == LV_OK && (ar2.flags & (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_IDEMPOTENT) != 0u &&
                      ar2.state == (uint32_t)LV_CONTRIBUTION_APPLIED,
                  "err=%u flags=%x detail=%s", (unsigned)err, ar2.flags,
                  diag.detail != NULL ? diag.detail : "NULL");
        memset(&diag, 0, sizeof(diag));
        aq.outcome = (uint32_t)LV_FINISH_UNKNOWN;
        err = eo->apply_effect(fx.effects, &aq, &ar2, &diag);
        m6a_check(&ctx, "apply.different_outcome_conflict",
                  m6a_expect(err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                             LVMPS_EFFECT_DETAIL_STATE_CONFLICT),
                  "err=%u state=%u detail=%s", (unsigned)err, ar2.state,
                  diag.detail != NULL ? diag.detail : "NULL");
        aq.outcome = (uint32_t)LV_FINISH_PERFORMED;
    }

    /* ---- dispose: wrong responsible, success, already-done, no lock in callback ---- */
    {
        memset(&dq, 0, sizeof(dq));
        memset(&dres, 0, sizeof(dres));
        dq.struct_size = (uint32_t)sizeof(dq);
        dq.contribution_id = br.contribution_id;
        dq.disposal_record_id = br.disposal_record_id;
        dq.op = bq.op;
        dq.requester_id_hash = m6a_fnv1a64("mallory", 7u);
        dq.now = fx.now;
        dq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&diag, 0, sizeof(diag));
        err = eo->dispose(fx.effects, &dq, &dres, &diag);
        m6a_check(&ctx, "dispose.wrong_responsible_refused",
                  m6a_expect(err, &diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                             LVMPS_EFFECT_DETAIL_NOT_RESPONSIBLE) &&
                      dres.attempts == 0u && ic.real_calls == 0,
                  "err=%u detail=%s calls=%d", (unsigned)err,
                  diag.detail != NULL ? diag.detail : "NULL", ic.real_calls);
        m6a_check(&ctx, "dispose.refusal_zero_state",
                  dres.state == (uint32_t)LV_CONTRIBUTION_APPLIED && dres.outcome == (uint32_t)LV_EFFECT_DISPOSE_REFUSED,
                  "state=%u outcome=%u", dres.state, dres.outcome);
        dq.requester_id_hash = m6a_fnv1a64("alice", 5u);
        memset(&dres, 0, sizeof(dres));
        memset(&diag, 0, sizeof(diag));
        err = eo->dispose(fx.effects, &dq, &dres, &diag);
        m6a_check(&ctx, "dispose.inverse_verified_undone",
                  err == LV_OK && dres.outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE &&
                      dres.state == (uint32_t)LV_CONTRIBUTION_UNDONE &&
                      dres.record_state == (uint32_t)LV_DISPOSAL_RECORD_DISPOSED &&
                      dres.attempts >= 1u && ic.real_calls == 1 &&
                      (dres.flags & (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_VERIFIED) != 0u,
                  "err=%u outcome=%u state=%u rec=%u attempts=%u calls=%d", (unsigned)err,
                  dres.outcome, dres.state, dres.record_state, dres.attempts, ic.real_calls);
        m6a_check(&ctx, "dispose.callback_reentrant_read_ok",
                  ic.reentrant_checked == 1 && ic.reentrant_ok == 1,
                  "checked=%d ok=%d err=%u (callback ran outside service lock)",
                  ic.reentrant_checked, ic.reentrant_ok, (unsigned)ic.reentrant_err);
        memset(&dres, 0, sizeof(dres));
        memset(&diag, 0, sizeof(diag));
        err = eo->dispose(fx.effects, &dq, &dres, &diag);
        m6a_check(&ctx, "dispose.repeat_already_done_no_second_call",
                  err == LV_OK && dres.outcome == (uint32_t)LV_EFFECT_DISPOSE_ALREADY_DONE &&
                      (dres.flags & (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_ALREADY_DONE) != 0u &&
                      ic.real_calls == 1,
                  "err=%u outcome=%u calls=%d", (unsigned)err, dres.outcome, ic.real_calls);
        memset(&cr, 0, sizeof(cr));
        (void)eo->get_contribution(fx.effects, br.contribution_id, &cr, &diag);
        m6a_check(&ctx, "dispose.record_final_state",
                  cr.state == (uint32_t)LV_CONTRIBUTION_UNDONE &&
                      cr.resolution == (uint32_t)LV_RESOLUTION_UNKNOWN,
                  "state=%u resolution=%u", cr.state, cr.resolution);
    }

    /* ---- out-of-bound compensation flow ---- */
    {
        lv_effect_begin_request oq;
        lv_effect_begin_result obr;
        lv_effect_apply_request oaq;
        lv_effect_apply_result oar;
        memset(&oq, 0, sizeof(oq));
        oq.struct_size = (uint32_t)sizeof(oq);
        oq.effect_domain_id = dom.domain_id;
        oq.domain = domain_cell;
        oq.instance = inst_cell;
        oq.execution_generation = 7u;
        oq.op = m6a_op(2u);
        oq.template_id = 102u;
        oq.template_version = 1u;
        oq.target_ref = "target.out";
        oq.target_generation = 4u;
        oq.expected_version = 12u;
        oq.compensation = mkblob(k_input, sizeof(k_input));
        oq.canonical_input = mkblob(k_input, sizeof(k_input));
        oq.read_set = mkblob(k_read, sizeof(k_read));
        oq.write_set = mkblob(k_write, sizeof(k_write));
        oq.observable = mkblob(k_obs, sizeof(k_obs));
        oq.version = 5u;
        oq.recovery_version = 1u;
        oq.responsible = "alice";
        oq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        oq.now = fx.now;
        memset(&obr, 0, sizeof(obr));
        memset(&diag, 0, sizeof(diag));
        err = eo->begin_operation(fx.effects, &oq, &obr, &diag);
        contrib_b = obr.contribution_id;
        m6a_check(&ctx, "outbound.begin_registered",
                  err == LV_OK && obr.state == (uint32_t)LV_CONTRIBUTION_REGISTERED &&
                      obr.persisted == 1u && obr.contribution_id != 0u,
                  "err=%u state=%u detail=%s", (unsigned)err, obr.state,
                  diag.detail != NULL ? diag.detail : "NULL");
        memset(&oaq, 0, sizeof(oaq));
        oaq.struct_size = (uint32_t)sizeof(oaq);
        oaq.contribution_id = obr.contribution_id;
        oaq.disposal_record_id = obr.disposal_record_id;
        oaq.op = oq.op;
        oaq.outcome = (uint32_t)LV_FINISH_PERFORMED;
        oaq.postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        oaq.now = fx.now;
        oaq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&oar, 0, sizeof(oar));
        memset(&diag, 0, sizeof(diag));
        err = eo->apply_effect(fx.effects, &oaq, &oar, &diag);
        m6a_check(&ctx, "outbound.apply_no_shadow_required",
                  err == LV_OK && oar.state == (uint32_t)LV_CONTRIBUTION_APPLIED,
                  "err=%u state=%u detail=%s", (unsigned)err, oar.state,
                  diag.detail != NULL ? diag.detail : "NULL");
        ic.real_outcome = (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED;
        memset(&dq, 0, sizeof(dq));
        dq.struct_size = (uint32_t)sizeof(dq);
        dq.contribution_id = obr.contribution_id;
        dq.disposal_record_id = obr.disposal_record_id;
        dq.op = oq.op;
        dq.requester_id_hash = m6a_fnv1a64("alice", 5u);
        dq.now = fx.now;
        dq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&dres, 0, sizeof(dres));
        memset(&diag, 0, sizeof(diag));
        err = eo->dispose(fx.effects, &dq, &dres, &diag);
        m6a_check(&ctx, "outbound.compensation_verified_compensated",
                  err == LV_OK && dres.outcome == (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED &&
                      dres.state == (uint32_t)LV_CONTRIBUTION_COMPENSATED &&
                      dres.record_state == (uint32_t)LV_DISPOSAL_RECORD_DISPOSED &&
                      dres.state != (uint32_t)LV_CONTRIBUTION_UNDONE,
                  "err=%u outcome=%u state=%u", (unsigned)err, dres.outcome, dres.state);
        ic.real_outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
    }

    /* ---- shared write / aliased without exclusive recovery right: refuse ---- */
    {
        int k;
        for (k = 0; k < 2; k++) {
            lv_effect_begin_request sq = bq;
            lv_effect_begin_result sbr;
            lv_shadow_result ssres;
            lv_effect_apply_result sar;
            int calls_before;
            sq.op = m6a_op((uint64_t)(10 + k));
            sq.target_generation = (uint64_t)(20 + k);
            sq.flags = k == 0 ? (uint32_t)LV_EFFECT_BEGIN_FLAG_SHARED_WRITE
                              : (uint32_t)LV_EFFECT_BEGIN_FLAG_ALIASED;
            sq.dedup_key = k == 0 ? "dedup-shared" : "dedup-alias";
            memset(&sbr, 0, sizeof(sbr));
            memset(&diag, 0, sizeof(diag));
            err = eo->begin_operation(fx.effects, &sq, &sbr, &diag);
            m6a_check(&ctx, k == 0 ? "shared.begin_registered" : "alias.begin_registered",
                      err == LV_OK && sbr.contribution_id != 0u,
                      "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
            if (err != LV_OK) {
                continue;
            }
            memset(&sr, 0, sizeof(sr));
            sr.struct_size = (uint32_t)sizeof(sr);
            sr.op = sq.op;
            sr.contribution_id = sbr.contribution_id;
            sr.disposal_record_id = sbr.disposal_record_id;
            sr.expected_record_generation = 1u;
            sr.template_id = 101u;
            sr.template_version = 1u;
            sr.template_hash = sbr.disposal.template_hash;
            sr.effect_kind = (uint32_t)LV_EFFECT_STATE;
            sr.boundary = (uint32_t)LV_EFFECT_IN_BOUND;
            sr.target_ref = "target.x";
            sr.target_ref_hash = m6a_fnv1a64("target.x", 8u);
            sr.target_generation = sq.target_generation;
            sr.expected_version = 11u;
            sr.canonical_input = mkblob(k_input, sizeof(k_input));
            sr.baseline = mkblob(k_base, sizeof(k_base));
            sr.read_set = mkblob(k_read, sizeof(k_read));
            sr.write_set = mkblob(k_write, sizeof(k_write));
            sr.recovery_version = 1u;
            sr.now = fx.now;
            sr.budget_steps = 16u;
            sr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
            sr.probe = &sp;
            memset(&sc, 0, sizeof(sc));
            memcpy(sc.unbound_a, k_unbound, sizeof(k_unbound));
            memcpy(sc.unbound_b, k_unbound, sizeof(k_unbound));
            sc.unbound_b[7] = '1';
            ic.iso = sc.iso;
            ic.iso_len = sizeof(sc.iso);
            memset(&ssres, 0, sizeof(ssres));
            memset(&diag, 0, sizeof(diag));
            err = eo->shadow_validate(fx.effects, &sr, &ssres, &diag);
            if (err != LV_OK) {
                m6a_check(&ctx, k == 0 ? "shared.shadow_ok" : "alias.shadow_ok", false,
                          "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
                continue;
            }
            memset(&aq, 0, sizeof(aq));
            aq.struct_size = (uint32_t)sizeof(aq);
            aq.contribution_id = sbr.contribution_id;
            aq.disposal_record_id = sbr.disposal_record_id;
            aq.op = sq.op;
            aq.outcome = (uint32_t)LV_FINISH_PERFORMED;
            aq.postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
            aq.shadow_ref = ssres.shadow_ref;
            aq.now = fx.now;
            aq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
            memset(&sar, 0, sizeof(sar));
            memset(&diag, 0, sizeof(diag));
            err = eo->apply_effect(fx.effects, &aq, &sar, &diag);
            if (err != LV_OK) {
                m6a_check(&ctx, k == 0 ? "shared.apply_ok" : "alias.apply_ok", false,
                          "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
                continue;
            }
            calls_before = ic.real_calls;
            memset(&dq, 0, sizeof(dq));
            dq.struct_size = (uint32_t)sizeof(dq);
            dq.contribution_id = sbr.contribution_id;
            dq.disposal_record_id = sbr.disposal_record_id;
            dq.op = sq.op;
            dq.requester_id_hash = m6a_fnv1a64("alice", 5u);
            dq.now = fx.now;
            dq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
            memset(&dres, 0, sizeof(dres));
            memset(&diag, 0, sizeof(diag));
            err = eo->dispose(fx.effects, &dq, &dres, &diag);
            m6a_check(&ctx, k == 0 ? "shared.dispose_refused_no_execution"
                                  : "alias.dispose_refused_no_execution",
                      m6a_expect(err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                 LVMPS_EFFECT_DETAIL_SHARED_WRITE_NO_EXCLUSIVE) &&
                          ic.real_calls == calls_before && dres.attempts == 0u &&
                          dres.state == (uint32_t)LV_CONTRIBUTION_APPLIED,
                      "err=%u detail=%s calls=%d->%d state=%u", (unsigned)err,
                      diag.detail != NULL ? diag.detail : "NULL", calls_before, ic.real_calls,
                      dres.state);
        }
    }

    /* ---- independence evidence ---- */
    {
        lv_contribution_record c1;
        lv_contribution_record c2;
        lv_independence_evidence ev;
        lv_independence_evidence evout;
        lv_independence_evidence evget;
        memset(&c1, 0, sizeof(c1));
        memset(&c2, 0, sizeof(c2));
        (void)eo->get_contribution(fx.effects, br.contribution_id, &c1, &diag);
        (void)eo->get_contribution(fx.effects, cr.contribution_id, &c2, &diag);
        (void)eo->list_contributions(fx.effects, dom.domain_id, 0u, &c2, 1u, NULL, &diag);
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = (uint32_t)sizeof(ev);
        ev.scale = (uint32_t)LV_EQUIV_CANONICAL_BYTES;
        ev.status = (uint32_t)LV_INDEPENDENCE_PROVEN;
        ev.a.contribution_id = br.contribution_id;
        ev.a.effect_domain_id = dom.domain_id;
        ev.a.execution_generation = 7u;
        ev.b.contribution_id = contrib_b != 0u ? contrib_b : br.contribution_id;
        ev.b.effect_domain_id = dom.domain_id;
        ev.b.execution_generation = 7u;
        ev.forward_commutative = 1u;
        ev.inverse_a_valid_after_b = 1u;
        ev.inverse_b_valid_after_a = 1u;
        ev.undo_a_after_b_equals_b = 1u;
        ev.undo_b_after_a_equals_a = 1u;
        ev.local_results_unchanged = 1u;
        ev.tests_run = (uint32_t)LV_INDEPENDENCE_TEST_REQUIRED;
        ev.observer = "observer.probe";
        ev.basis_ref = "basis.probe";
        memset(&evout, 0, sizeof(evout));
        memset(&diag, 0, sizeof(diag));
        err = eo->put_independence_evidence(fx.effects, &ev, &evout, &diag);
        m6a_check(&ctx, "independence.proven_required_tests_accepted",
                  err == LV_OK && evout.evidence_id != 0u && evout.content_hash != 0u &&
                      evout.status == (uint32_t)LV_INDEPENDENCE_PROVEN &&
                      evout.observer != NULL && strcmp(evout.observer, "observer.probe") == 0,
                  "err=%u id=%llu hash=%llu detail=%s", (unsigned)err,
                  (unsigned long long)evout.evidence_id, (unsigned long long)evout.content_hash,
                  diag.detail != NULL ? diag.detail : "NULL");
        memset(&evget, 0, sizeof(evget));
        memset(&diag, 0, sizeof(diag));
        err = eo->get_independence_evidence(fx.effects, evout.evidence_id, &evget, &diag);
        m6a_check(&ctx, "independence.get_returns_same_evidence",
                  err == LV_OK && evget.evidence_id == evout.evidence_id &&
                      evget.content_hash == evout.content_hash && evget.scale == ev.scale &&
                      evget.tests_run == ev.tests_run && evget.forward_commutative == 1u,
                  "err=%u id=%llu", (unsigned)err, (unsigned long long)evget.evidence_id);
        {
            lv_independence_evidence bad = ev;
            lv_independence_evidence bo;
            bad.tests_run = (uint32_t)(LV_INDEPENDENCE_TEST_REQUIRED & ~(uint32_t)LV_INDEPENDENCE_TEST_ALIAS);
            bad.a.contribution_id = br.contribution_id + 1u;
            memset(&bo, 0, sizeof(bo));
            memset(&diag, 0, sizeof(diag));
            err = eo->put_independence_evidence(fx.effects, &bad, &bo, &diag);
            m6a_check(&ctx, "independence.proven_missing_required_test_rejected",
                      err != LV_OK,
                      "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        }
        {
            lv_independence_evidence bad = ev;
            lv_independence_evidence bo;
            bad.shared_write = 1u;
            bad.exclusive_recovery_right = 0u;
            bad.a.contribution_id = br.contribution_id + 2u;
            memset(&bo, 0, sizeof(bo));
            memset(&diag, 0, sizeof(diag));
            err = eo->put_independence_evidence(fx.effects, &bad, &bo, &diag);
            m6a_check(&ctx, "independence.shared_write_without_exclusive_rejected",
                      err != LV_OK || bo.status == (uint32_t)LV_INDEPENDENCE_CONFLICT,
                      "err=%u status=%u detail=%s", (unsigned)err, bo.status,
                      diag.detail != NULL ? diag.detail : "NULL");
        }
        {
            lv_independence_evidence ng;
            memset(&ng, 0, sizeof(ng));
            memset(&diag, 0, sizeof(diag));
            err = eo->get_independence_evidence(fx.effects, 987654321u, &ng, &diag);
            m6a_check(&ctx, "independence.unknown_id_rejected",
                      m6a_expect(err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                 LVMPS_EFFECT_DETAIL_EVIDENCE_MISSING),
                      "err=%u detail=%s", (unsigned)err, diag.detail != NULL ? diag.detail : "NULL");
        }
        (void)c1;
        (void)c2;
    }

    printf("INFO p01-scratch %s\n", fx.root);
    m6a_fx_destroy(&fx);
    return m6a_finish(&ctx);
}

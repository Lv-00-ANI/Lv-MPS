/* WP-05 MPS-16 independent effect-evidence integrity probe.
 * Public headers + local headers only. Oracle: effect.h evidence/blob digest
 * rules, record-content/observation rules, and D13 section 13.
 * It exercises contribution registration evidence, not the full M6a shadow
 * nine-step matrix (covered by the M6a slice). */
#include "wp05_probe_common.h"
#include "wp05_ops.h"

#include <lvmps/common.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/store.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static lv_err fixed_clock(void *ctx, lv_mono_time *out) {
    if (ctx == NULL || out == NULL) return LV_E_INTERNAL;
    *out = *(const lv_mono_time *)ctx;
    return LV_OK;
}

static lv_cell_id cell(uint64_t realm, uint64_t inst, uint64_t gen) {
    lv_cell_id c;
    c.realm = realm; c.instance = inst; c.generation = gen;
    return c;
}

static lv_op_id opid(uint64_t seq) {
    lv_op_id o;
    o.issuance_domain = UINT64_C(0x57504546);
    o.boot_generation = lvmps_boot_generation();
    o.sequence = seq;
    return o;
}

static lv_effect_blob blob(const void *data, size_t len) {
    lv_effect_blob b;
    memset(&b, 0, sizeof(b));
    b.codec = 1u;
    b.data = (const uint8_t *)data;
    b.len = len;
    b.digest = lvmps_fnv1a64(data, len);
    return b;
}

static lv_err dummy_invoke(void *ctx, const lv_disposal_call *call,
                           lv_disposal_call_result *out) {
    (void)ctx; (void)call; (void)out;
    return LV_E_INTERNAL; /* never called by this probe */
}

static void fill_entry(lv_disposal_entry *e, const char *ref) {
    memset(e, 0, sizeof(*e));
    e->kind = (uint32_t)LV_EFFECT_ENTRY_KERNEL_SERVICE;
    e->path_class = (uint32_t)LV_DISPOSAL_SLOW;
    e->api_version = 1u;
    e->entry_ref = ref;
    e->entry_ref_hash = lvmps_fnv1a64(ref, strlen(ref));
    e->provider_id_hash = lvmps_fnv1a64("wp05.provider", 13u);
    e->provider_version = 1u;
}

int main(void) {
    wp05_ctx c;
    const lv_effect_ops *eo = lvmps_effect_ops_v1();
    const lv_faults_ops *fo = lvmps_faults_ops_v1();
    const lv_store_ops *so = lvmps_store_ops_v1();
    const size_t arena_bytes = 64u * 1024u * 1024u;
    uint8_t *mem = NULL;
    lv_arena *arena = NULL;
    lv_store *store = NULL;
    lv_faults *faults = NULL;
    lv_effects *fx = NULL;
    lv_mono_time now;
    lv_diag dg;
    lv_err err;
    char root[] = "/var/tmp/wp05-efx-XXXXXX";
    char store_root[512];
    char cmd[600];
    lv_cell_id domcell, instcell;
    lv_disposal_template_reg treg;
    lv_disposal_template tmpl, tmpl_out;
    lv_effect_domain_spec dspec;
    lv_effect_domain dom;
    lv_effect_begin_request bq;
    lv_effect_begin_result br;
    lv_contribution_record cr, cr_snap;
    uint64_t cid = 0u, rid = 0u, chash = 0u;
    uint8_t evbuf[10] = {'E', 'V', 'I', 'D', 'E', 'N', 'C', 'E', '-', '1'};
    uint64_t evdig = lvmps_fnv1a64(evbuf, sizeof(evbuf));

    wp05_init(&c, "wp05-effect", "effect-evidence");
    mem = aligned_alloc(64u, arena_bytes);
    now.ns = UINT64_C(1000000000);
    now.boot_generation = lvmps_boot_generation();
    if (eo == NULL || eo->open == NULL || fo == NULL || fo->open == NULL ||
        so == NULL || so->open == NULL || mem == NULL ||
        lvmps_arena_create(mem, arena_bytes, &arena) != LV_OK) {
        wp05_block(&c, "effect.fixture", "D13-13:result-envelope", "effect.ops",
                   "fixture_error", "arena/ops init failed");
        free(mem);
        return wp05_finish(&c);
    }
    if (mkdtemp(root) == NULL) {
        wp05_block(&c, "effect.fixture", "D13-13:result-envelope", "mkdtemp",
                   "environment_error", "scratch dir failed");
        free(mem);
        return wp05_finish(&c);
    }
    (void)snprintf(store_root, sizeof(store_root), "%s/store", root);
    if (mkdir(store_root, 0700) != 0) {
        wp05_block(&c, "effect.fixture", "D13-13:result-envelope", "mkdir",
                   "environment_error", "store dir failed");
        free(mem);
        return wp05_finish(&c);
    }
    {
        lv_store_open_config scfg;
        memset(&scfg, 0, sizeof(scfg));
        memset(&dg, 0, sizeof(dg));
        scfg.struct_size = (uint32_t)sizeof(scfg);
        scfg.root_path = store_root;
        scfg.required_durability = (uint32_t)LV_AT3_REPO_COMMIT;
        err = so->open(&scfg, &store, &dg);
    }
    if (err == LV_OK && store != NULL) {
        lv_faults_config fcfg;
        memset(&fcfg, 0, sizeof(fcfg));
        memset(&dg, 0, sizeof(dg));
        fcfg.struct_size = (uint32_t)sizeof(fcfg);
        fcfg.arena = arena;
        fcfg.store = so;
        fcfg.store_handle = store;
        fcfg.writer_id = UINT64_C(0x77704546);
        fcfg.max_facts = 64u;
        fcfg.max_audits = 256u;
        fcfg.max_pending_reports = 16u;
        fcfg.report_policy.struct_size = (uint32_t)sizeof(fcfg.report_policy);
        fcfg.report_policy.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        fcfg.report_policy.batch_limit = 8u;
        fcfg.report_policy.max_pending = 16u;
        fcfg.report_policy.max_retries = 1u;
        fcfg.clock = fixed_clock;
        fcfg.clock_ctx = &now;
        err = fo->open(fo->ctx, &fcfg, &faults, &dg);
    }
    if (err == LV_OK && faults != NULL) {
        lv_effects_config ecfg;
        memset(&ecfg, 0, sizeof(ecfg));
        memset(&dg, 0, sizeof(dg));
        ecfg.struct_size = (uint32_t)sizeof(ecfg);
        ecfg.arena = arena;
        ecfg.store = so;
        ecfg.store_handle = store;
        ecfg.faults = fo;
        ecfg.faults_handle = faults;
        ecfg.writer_id = UINT64_C(0x656666656374);
        ecfg.max_templates = 16u;
        ecfg.max_domains = 8u;
        ecfg.max_contributions = 32u;
        ecfg.max_disposal_records = 32u;
        ecfg.max_evidence = 8u;
        ecfg.default_required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        ecfg.default_timeout_ns = 0u;
        ecfg.clock = fixed_clock;
        ecfg.clock_ctx = &now;
        err = eo->open(eo->ctx, &ecfg, &fx, &dg);
    }
    if (err != LV_OK || fx == NULL) {
        wp05_block(&c, "effect.fixture", "D13-13:result-envelope", "effects.open",
                   "fixture_error", "store/faults/effects open failed");
        if (store != NULL && so->close != NULL) (void)so->close(store, &dg);
        free(mem);
        return wp05_finish(&c);
    }

    domcell = cell(1u, 500u, 1u);
    instcell = cell(1u, 501u, 1u);

    /* ---- template + domain setup ---- */
    {
        static const uint8_t impact[6] = {'I', 'M', 'P', 'A', 'C', 'T'};
        memset(&tmpl, 0, sizeof(tmpl));
        tmpl.struct_size = (uint32_t)sizeof(tmpl);
        tmpl.flags = (uint32_t)LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED;
        tmpl.disposal_kind = (uint32_t)LV_EFFECT_DISPOSAL_INVERSE;
        tmpl.boundary = (uint32_t)LV_EFFECT_IN_BOUND;
        tmpl.reversibility = (uint32_t)LV_EFFECT_REVERSIBILITY_VERIFIED_INVERSE;
        tmpl.effect_kind = (uint32_t)LV_EFFECT_STATE;
        tmpl.queryable = 0u;
        tmpl.idempotent = 1u;
        tmpl.shadow_required = 1u;
        tmpl.template_id = 5001u;
        tmpl.template_version = 1u;
        tmpl.target_domain = domcell;
        tmpl.idempotency_scope = "wp05.scope";
        tmpl.idempotency_scope_hash = lvmps_fnv1a64("wp05.scope", 10u);
        tmpl.responsible = "wp05";
        tmpl.responsible_hash = lvmps_fnv1a64("wp05", 4u);
        tmpl.impact = blob(impact, sizeof(impact));
        fill_entry(&tmpl.entry, "wp05.entry.inverse");
        memset(&treg, 0, sizeof(treg));
        treg.struct_size = (uint32_t)sizeof(treg);
        treg.tmpl = tmpl;
        treg.invoke = dummy_invoke;
        treg.ctx = NULL;
        memset(&tmpl_out, 0, sizeof(tmpl_out));
        memset(&dg, 0, sizeof(dg));
        err = eo->register_template(fx, &treg, &tmpl_out, &dg);
        {
            int ok = err == LV_OK && tmpl_out.template_id == 5001u &&
                     tmpl_out.template_version == 1u && tmpl_out.content_hash != 0u;
            wp05_check(&c, "effect.template_register_content_hash", ok,
                       "D13-13:evidence-not-forged", "effects.register_template",
                       "template_register_or_hash_failed",
                       "err=%u hash=%llu detail=%s", (unsigned)err,
                       (unsigned long long)tmpl_out.content_hash,
                       dg.detail != NULL ? dg.detail : "NULL");
        }
        memset(&dspec, 0, sizeof(dspec));
        dspec.struct_size = (uint32_t)sizeof(dspec);
        dspec.owner = domcell;
        dspec.instance = instcell;
        dspec.execution_generation = 9u;
        dspec.responsible = "wp05";
        dspec.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        memset(&dom, 0, sizeof(dom));
        memset(&dg, 0, sizeof(dg));
        err = eo->create_domain(fx, &dspec, &dom, &dg);
        if (err != LV_OK || dom.domain_id == 0u) {
            wp05_block(&c, "effect.fixture_domain", "D13-13:result-envelope",
                       "effects.create_domain", "fixture_error", "create_domain failed");
            goto done;
        }
    }

    /* ---- begin request with evidence digest 0: service computes digest ---- */
    {
        static const uint8_t baseline[8] = {'B', 'A', 'S', 'E', '0', '0', '0', '1'};
        static const uint8_t input[6] = {'I', 'N', 'P', 'U', 'T', '1'};
        static const uint8_t rd[4] = {'R', 'E', 'A', 'D'};
        static const uint8_t wr[5] = {'W', 'R', 'I', 'T', 'E'};
        static const uint8_t obs[4] = {'O', 'B', 'S', 'V'};
        memset(&bq, 0, sizeof(bq));
        bq.struct_size = (uint32_t)sizeof(bq);
        bq.effect_domain_id = dom.domain_id;
        bq.domain = domcell;
        bq.instance = instcell;
        bq.execution_generation = 9u;
        bq.op = opid(1u);
        bq.commit_ref = 42u;
        bq.template_id = 5001u;
        bq.template_version = 1u;
        bq.target_ref = "wp05.target";
        bq.target_generation = 3u;
        bq.expected_version = 7u;
        bq.baseline = blob(baseline, sizeof(baseline));
        bq.canonical_input = blob(input, sizeof(input));
        bq.read_set = blob(rd, sizeof(rd));
        bq.write_set = blob(wr, sizeof(wr));
        bq.observable = blob(obs, sizeof(obs));
        bq.version = 5u;
        bq.recovery_version = 1u;
        bq.responsible = "wp05";
        bq.idempotency_scope = "wp05.scope.sub";
        bq.dedup_key = "wp05-dedup-1";
        bq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        bq.now = now;
        bq.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
        bq.evidence.version = 5u;
        bq.evidence.data = evbuf;
        bq.evidence.len = sizeof(evbuf);
        bq.evidence.digest = 0u; /* service computes FNV-1a 64 */
        memset(&br, 0, sizeof(br));
        memset(&dg, 0, sizeof(dg));
        err = eo->begin_operation(fx, &bq, &br, &dg);
        cid = br.contribution_id;
        rid = br.disposal_record_id;
        memset(&cr, 0, sizeof(cr));
        memset(&dg, 0, sizeof(dg));
        if (err == LV_OK) err = eo->get_contribution(fx, cid, &cr, &dg);
        {
            int ok = err == LV_OK && cid != 0u && rid != 0u && br.persisted == 1u &&
                     br.state == (uint32_t)LV_CONTRIBUTION_REGISTERED &&
                     cr.contribution_id == cid && cr.state == (uint32_t)LV_CONTRIBUTION_REGISTERED &&
                     cr.evidence.kind == (uint32_t)LV_EVIDENCE_POLICY && cr.evidence.version == 5u &&
                     cr.evidence.len == sizeof(evbuf) && cr.evidence.data != NULL &&
                     memcmp(cr.evidence.data, evbuf, sizeof(evbuf)) == 0 &&
                     cr.evidence.digest == evdig && cr.content_hash != 0u;
            wp05_check(&c, "effect.begin_evidence_copied_digest", ok,
                       "D13-13:evidence-integrity", "lv_contribution_record.evidence",
                       "effect_evidence_not_copied_or_digest_wrong",
                       "err=%u cid=%llu persisted=%llu len=%zu digest=%llu want=%llu",
                       (unsigned)err, (unsigned long long)cid, (unsigned long long)br.persisted,
                       cr.evidence.len, (unsigned long long)cr.evidence.digest,
                       (unsigned long long)evdig);
        }
        chash = cr.content_hash;
        cr_snap = cr;
    }

    /* ---- lv_effect_blob digest mismatch: invalid args, named reason, zero state ---- */
    {
        lv_effect_begin_request badq = bq;
        lv_effect_begin_result badr;
        lv_effect_stats st0, st1;
        lv_diag dgb, dgs;
        lv_err e1, e2;
        badq.op = opid(2u);
        badq.write_set.digest = lvmps_fnv1a64("WRITE", 5u) ^ UINT64_C(1);
        memset(&badr, 0, sizeof(badr));
        memset(&dgb, 0, sizeof(dgb)); memset(&dgs, 0, sizeof(dgs));
        memset(&st0, 0x55, sizeof(st0)); memset(&st1, 0x55, sizeof(st1));
        e1 = eo->stats(fx, &st0, &dgs);
        e2 = eo->begin_operation(fx, &badq, &badr, &dgb);
        (void)eo->stats(fx, &st1, &dgs);
        {
            int ok = e1 == LV_OK && e2 == LV_E_INTERNAL &&
                     st0.contributions == st1.contributions && st0.begins == st1.begins;
            wp05_check(&c, "effect.tamper_blob_digest_rejected_zero_state", ok,
                       "effect.h:blob-digest-must-match", "effects.begin_operation",
                       "tampered_blob_digest_not_rejected_or_side_effect",
                       "e1=%u e2=%u contrib=%llu->%llu begins=%llu->%llu",
                       (unsigned)e1, (unsigned)e2,
                       (unsigned long long)st0.contributions,
                       (unsigned long long)st1.contributions,
                       (unsigned long long)st0.begins,
                       (unsigned long long)st1.begins);
        }
        {
            int ok = dgb.reason == LV_REASON_INTERNAL && dgb.detail != NULL &&
                     strcmp(dgb.detail, LVMPS_EFFECT_DETAIL_ARGS) == 0;
            wp05_check(&c, "effect.tamper_blob_digest_named_reason", ok,
                       "effect.h:invalid-args-named-reason", "effects.begin_operation",
                       "tampered_blob_digest_missing_named_reason",
                       "reason=%u detail=%s (want INTERNAL/effect.args)",
                       (unsigned)dgb.reason,
                       dgb.detail != NULL ? dgb.detail : "NULL");
        }
    }

    /* ---- evidence digest is service-derived: bogus caller digest is normalized ---- */
    {
        lv_effect_begin_request nq = bq;
        lv_effect_begin_result nr;
        lv_contribution_record ng;
        lv_diag dgn;
        lv_err e1, e2;
        nq.op = opid(3u);
        nq.evidence.digest = evdig ^ UINT64_C(0x55);
        memset(&nr, 0, sizeof(nr));
        memset(&dgn, 0, sizeof(dgn));
        e1 = eo->begin_operation(fx, &nq, &nr, &dgn);
        memset(&ng, 0, sizeof(ng));
        memset(&dgn, 0, sizeof(dgn));
        if (e1 == LV_OK) e2 = eo->get_contribution(fx, nr.contribution_id, &ng, &dgn);
        else e2 = e1;
        {
            int ok = e1 == LV_OK && e2 == LV_OK && nr.contribution_id != 0u &&
                     nr.contribution_id != cid &&
                     ng.evidence.len == sizeof(evbuf) && ng.evidence.data != NULL &&
                     memcmp(ng.evidence.data, evbuf, sizeof(evbuf)) == 0 &&
                     ng.evidence.digest == evdig;
            wp05_check(&c, "effect.evidence_digest_normalized", ok,
                       "effect.h:evidence-envelope-traceability", "lv_contribution_record.evidence",
                       "evidence_digest_forged_not_normalized",
                       "e1=%u e2=%u cid=%llu digest=%llu want=%llu",
                       (unsigned)e1, (unsigned)e2,
                       (unsigned long long)nr.contribution_id,
                       (unsigned long long)ng.evidence.digest,
                       (unsigned long long)evdig);
        }
    }

    /* ---- duplicate begin: idempotent same ids, no second record ---- */
    {
        lv_effect_begin_result br2;
        lv_effect_stats st0, st1;
        lv_diag dg2;
        lv_err e1, e2;
        memset(&br2, 0, sizeof(br2));
        memset(&dg2, 0, sizeof(dg2));
        memset(&st0, 0, sizeof(st0)); memset(&st1, 0, sizeof(st1));
        e1 = eo->stats(fx, &st0, &dg2);
        e2 = eo->begin_operation(fx, &bq, &br2, &dg2);
        (void)eo->stats(fx, &st1, &dg2);
        {
            int ok = e1 == LV_OK && e2 == LV_OK &&
                     br2.contribution_id == cid && br2.disposal_record_id == rid &&
                     (br2.flags & (uint32_t)LV_EFFECT_BEGIN_RESULT_FLAG_IDEMPOTENT) != 0u &&
                     st1.contributions == st0.contributions;
            wp05_check(&c, "effect.duplicate_begin_idempotent_same_ids", ok,
                       "D13-12.1:idempotent-begin", "effects.begin_operation",
                       "duplicate_begin_duplicated_record",
                       "e1=%u e2=%u cid=%llu/%llu rid=%llu/%llu flags=%x contrib=%llu->%llu",
                       (unsigned)e1, (unsigned)e2, (unsigned long long)br2.contribution_id,
                       (unsigned long long)cid, (unsigned long long)br2.disposal_record_id,
                       (unsigned long long)rid, br2.flags,
                       (unsigned long long)st0.contributions,
                       (unsigned long long)st1.contributions);
        }
    }

    /* ---- same op, different content: conflict rejected, original not overwritten ---- */
    {
        static const uint8_t evil_wr[5] = {'W', 'R', 'I', 'T', 'X'};
        uint8_t evil_ev[10] = {'T', 'A', 'M', 'P', 'E', 'R', '-', 'E', 'V', '2'};
        lv_effect_begin_request cq = bq;
        lv_effect_begin_result crr;
        lv_contribution_record after;
        lv_diag dgc;
        lv_err e1, e2;
        cq.write_set = blob(evil_wr, sizeof(evil_wr));
        cq.evidence.data = evil_ev;
        cq.evidence.len = sizeof(evil_ev);
        cq.evidence.digest = lvmps_fnv1a64(evil_ev, sizeof(evil_ev));
        memset(&crr, 0, sizeof(crr));
        memset(&dgc, 0, sizeof(dgc));
        e1 = eo->begin_operation(fx, &cq, &crr, &dgc);
        memset(&after, 0, sizeof(after));
        memset(&dg, 0, sizeof(dg));
        e2 = eo->get_contribution(fx, cid, &after, &dg);
        {
            int ok = e1 == LV_E_TYPE_MISMATCH && dgc.detail != NULL &&
                     strcmp(dgc.detail, LVMPS_EFFECT_DETAIL_RECORD_CONFLICT) == 0 &&
                     e2 == LV_OK && after.content_hash == chash &&
                     after.evidence.len == sizeof(evbuf) &&
                     after.evidence.digest == evdig &&
                     after.write_set.len == 5u && after.write_set.data != NULL &&
                     memcmp(after.write_set.data, "WRITE", 5u) == 0 &&
                     after.record_generation == cr_snap.record_generation;
            wp05_check(&c, "effect.conflict_not_overwrite", ok,
                       "effect.h:same-op-diff-content-conflict", "effects.begin_operation",
                       "conflict_overwrote_original_or_unnamed",
                       "e1=%u detail=%s e2=%u hash_same=%d gen=%llu/%llu",
                       (unsigned)e1, dgc.detail != NULL ? dgc.detail : "NULL",
                       (unsigned)e2, after.content_hash == chash,
                       (unsigned long long)after.record_generation,
                       (unsigned long long)cr_snap.record_generation);
        }
        {
            int ok = dgc.reason == LV_REASON_TYPE_MISMATCH;
            wp05_check(&c, "effect.conflict_reason_matches_header", ok,
                       "effect.h:record-conflict-TYPE_MISMATCH", "effects.begin_operation",
                       "conflict_reason_differs_from_header",
                       "reason=%u (%s) want=%u (TYPE_MISMATCH); err=%u detail=%s",
                       (unsigned)dgc.reason, lvmps_reason_name(dgc.reason),
                       (unsigned)LV_REASON_TYPE_MISMATCH, (unsigned)e1,
                       dgc.detail != NULL ? dgc.detail : "NULL");
        }
    }

    /* ---- missing template / missing contribution: named rejections ---- */
    {
        lv_disposal_template gt;
        lv_contribution_record gc;
        lv_diag d1, d2;
        lv_err e1, e2;
        memset(&gt, 0, sizeof(gt)); memset(&gc, 0, sizeof(gc));
        memset(&d1, 0, sizeof(d1)); memset(&d2, 0, sizeof(d2));
        e1 = eo->get_template(fx, 9999u, 1u, &gt, &d1);
        e2 = eo->get_contribution(fx, UINT64_C(0xDEADBEEF), &gc, &d2);
        {
            int ok = e1 == LV_E_OUT_OF_SCOPE && d1.reason == LV_REASON_MISSING_COVERAGE &&
                     d1.detail != NULL &&
                     strcmp(d1.detail, LVMPS_EFFECT_DETAIL_TEMPLATE_MISSING) == 0 &&
                     e2 == LV_E_STALE_HANDLE && d2.reason == LV_REASON_HANDLE_STALE &&
                     d2.detail != NULL && strcmp(d2.detail, LVMPS_EFFECT_DETAIL_RECORD_MISSING) == 0;
            wp05_check(&c, "effect.missing_named_reject", ok,
                       "D13-13:named-reason", "effects.get_template/get_contribution",
                       "missing_effect_object_not_named",
                       "e1=%u d1=%s e2=%u d2=%s", (unsigned)e1,
                       d1.detail != NULL ? d1.detail : "NULL", (unsigned)e2,
                       d2.detail != NULL ? d2.detail : "NULL");
        }
    }

    /* ---- observation invariance: reads do not bump generation/counters ---- */
    {
        lv_effect_stats st0, st1;
        lv_contribution_record g1, g2;
        lv_disposal_record dr;
        lv_contribution_record list[8];
        uint32_t lc = 0u;
        lv_diag dgo;
        lv_err e0, e1, e2, e3, e4;
        int i;
        memset(&st0, 0, sizeof(st0)); memset(&st1, 0, sizeof(st1));
        memset(&dgo, 0, sizeof(dgo));
        e0 = eo->stats(fx, &st0, &dgo);
        e1 = LV_OK; e2 = LV_OK; e3 = LV_OK; e4 = LV_OK;
        for (i = 0; i < 3; i++) {
            memset(&g1, 0, sizeof(g1));
            e1 = eo->get_contribution(fx, cid, &g1, &dgo);
        }
        memset(&g2, 0, sizeof(g2));
        e2 = eo->get_contribution(fx, cid, &g2, &dgo);
        memset(&dr, 0, sizeof(dr));
        e3 = eo->get_disposal_record(fx, rid, &dr, &dgo);
        e4 = eo->list_contributions(fx, dom.domain_id, 0u, list, 8u, &lc, &dgo);
        (void)eo->stats(fx, &st1, &dgo);
        {
            int same = e0 == LV_OK && e1 == LV_OK && e2 == LV_OK && e3 == LV_OK &&
                       e4 == LV_OK &&
                       g2.contribution_id == cr_snap.contribution_id &&
                       g2.record_generation == cr_snap.record_generation &&
                       g2.content_hash == cr_snap.content_hash &&
                       g2.state == cr_snap.state &&
                       g2.evidence.digest == cr_snap.evidence.digest &&
                       g2.evidence.len == cr_snap.evidence.len &&
                       g2.write_set.digest == cr_snap.write_set.digest &&
                       dr.record_generation == 1u &&
                       st1.begins == st0.begins &&
                       st1.contributions == st0.contributions &&
                       st1.templates == st0.templates && st1.domains == st0.domains;
            wp05_check(&c, "effect.observation_invariant", same,
                       "D13-13:observation-readonly", "effects.get_contribution/stats/list",
                       "observation_changed_effect_record_or_counters",
                       "e=%u/%u/%u/%u/%u gen=%llu/%llu hash=%llu/%llu begins=%llu->%llu contrib=%llu->%llu list=%u",
                       (unsigned)e0, (unsigned)e1, (unsigned)e2, (unsigned)e3,
                       (unsigned)e4,
                       (unsigned long long)g2.record_generation,
                       (unsigned long long)cr_snap.record_generation,
                       (unsigned long long)g2.content_hash,
                       (unsigned long long)cr_snap.content_hash,
                       (unsigned long long)st0.begins, (unsigned long long)st1.begins,
                       (unsigned long long)st0.contributions,
                       (unsigned long long)st1.contributions, lc);
        }
    }

    /* ---- caller buffer mutation after begin does not alter stored evidence ---- */
    {
        lv_contribution_record g;
        lv_diag dgm;
        lv_err e;
        memset(evbuf, 'Z', sizeof(evbuf));
        memset(&g, 0, sizeof(g));
        memset(&dgm, 0, sizeof(dgm));
        e = eo->get_contribution(fx, cid, &g, &dgm);
        {
            int ok = e == LV_OK && g.evidence.len == 10u && g.evidence.data != NULL &&
                     memcmp(g.evidence.data, "EVIDENCE-1", 10u) == 0 &&
                     g.evidence.digest == evdig;
            wp05_check(&c, "effect.caller_buffer_mutation_isolated", ok,
                       "D13-13:evidence-integrity", "lv_contribution_record.evidence",
                       "stored_effect_evidence_changed_by_caller_tamper",
                       "err=%u len=%zu digest=%llu want=%llu", (unsigned)e,
                       g.evidence.len, (unsigned long long)g.evidence.digest,
                       (unsigned long long)evdig);
        }
    }

    /* ---- effect -> fault evidence cross-check: recorded facts keep digest integrity ---- */
    {
        lv_effect_stats st;
        lv_fault_fact_stats fs;
        uint32_t fc = 0u, i;
        int ok = 1;
        memset(&st, 0, sizeof(st)); memset(&fs, 0, sizeof(fs));
        memset(&dg, 0, sizeof(dg));
        (void)eo->stats(fx, &st, &dg);
        (void)fo->stats(faults, &fs, &dg);
        (void)fo->count_facts(faults, &fc);
        for (i = 0u; i < fc && i < 64u; i++) {
            lv_fault_fact ff;
            lv_diag df;
            memset(&ff, 0, sizeof(ff)); memset(&df, 0, sizeof(df));
            if (fo->get_fact(faults, i, &ff, &df) != LV_OK) { ok = 0; continue; }
            if (ff.evidence.len > 0u) {
                if (ff.evidence.data == NULL || ff.evidence.len > LVMPS_FAULT_EVIDENCE_MAX ||
                    ff.evidence.digest != lvmps_fnv1a64(ff.evidence.data, ff.evidence.len)) ok = 0;
            }
        }
        ok = ok && st.faults_emitted == fs.emitted && fc == fs.emitted;
        wp05_check(&c, "effect.fault_evidence_crosscheck", ok,
                   "D13-12.5:fault-record", "effects.stats/faults.stats",
                   "effect_fault_evidence_inconsistent",
                   "faults_emitted=%llu fs.emitted=%llu count=%u", 
                   (unsigned long long)st.faults_emitted,
                   (unsigned long long)fs.emitted, fc);
    }

done:
    if (fx != NULL && eo->close != NULL) {
        memset(&dg, 0, sizeof(dg));
        (void)eo->close(fx, &dg);
    }
    if (faults != NULL && fo->close != NULL) {
        memset(&dg, 0, sizeof(dg));
        (void)fo->close(faults, &dg);
    }
    if (store != NULL && so->close != NULL) {
        memset(&dg, 0, sizeof(dg));
        (void)so->close(store, &dg);
    }
    (void)snprintf(cmd, sizeof(cmd), "rm -rf -- '%s'", root);
    {
        int sret = system(cmd);
        (void)sret;
    }
    free(mem);
    return wp05_finish(&c);
}

/* M6b-P07: pending ledger, 2x2 probes, backfill, reconciliation findings,
 * responsibility handover, and "not complete while unpersisted".
 * Independent verification, task-50. Oracle: O7. */
#include "m6b_fixture.h"
#include "m6b_helpers.h"
#include "m6b_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static m6b_ctx g;
static m6b_fixture fx;
static const uint64_t DOM = 0x6001ull;
static lv_type_record g_trec;

typedef struct scn {
    const uint8_t *snap;
    size_t snap_len;
    uint64_t snap_gen, snap_hash;
} scn;

static lv_err scn_build(lv_store *s, const scn *sc, char *anchor, size_t acap, lv_diag *diag) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_write_result wr;
    lv_store_type_snapshot_put psp;
    lv_binding_record r;
    lv_cell_id cell = m6b_cell_id(DOM, 1u);
    lv_err err;
    char last[80] = "";
    memset(&psp, 0, sizeof(psp));
    psp.struct_size = (uint32_t)sizeof(psp);
    psp.bytes.ptr = sc->snap;
    psp.bytes.len = sc->snap_len;
    psp.required_durability = LV_AT3_REPO_COMMIT;
    memset(diag, 0, sizeof(*diag));
    err = ops->put_type_snapshot(s, &psp, &wr, diag);
    if (err != LV_OK) return err;
    (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    m6b_bind_auth_default(&r, M6B_FX_REALM, DOM, 1u);
    memset(diag, 0, sizeof(*diag));
    err = ops->put_binding(s, &r, LV_AT3_REPO_COMMIT, &wr, diag);
    if (err != LV_OK) return err;
    (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    m6b_bind_disposal_default(&r, M6B_FX_REALM, DOM, 1u, 0x5555666677778888ull);
    memset(diag, 0, sizeof(*diag));
    err = ops->put_binding(s, &r, LV_AT3_REPO_COMMIT, &wr, diag);
    if (err != LV_OK) return err;
    (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    m6b_bind_mode_grant(&r, M6B_FX_REALM, DOM, 1u, 0x4242424242424242ull, LV_MODE_SUBJECT_REL_NONE);
    memset(diag, 0, sizeof(*diag));
    err = ops->put_binding(s, &r, LV_AT3_REPO_COMMIT, &wr, diag);
    if (err != LV_OK) return err;
    (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    m6b_bind_type_match(&r, &g_trec, &cell, 1u);
    memset(diag, 0, sizeof(*diag));
    err = ops->put_binding(s, &r, LV_AT3_REPO_COMMIT, &wr, diag);
    if (err != LV_OK) return err;
    (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    (void)snprintf(anchor, acap, "%s", last);
    return LV_OK;
}

static lv_recovery *rec_open(lv_store *s, lv_diag *diag) {
    const lv_recovery_ops *rops = lvmps_recovery_ops_v1();
    lv_recovery_config cfg;
    lv_recovery *rh = NULL;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.store = lvmps_store_ops_v1();
    cfg.store_handle = s;
    cfg.type_system = fx.services.type_system;
    cfg.artifacts = NULL;
    cfg.recovery_id = "m6bv";
    memset(diag, 0, sizeof(*diag));
    if (rops == NULL || rops->open(rops->ctx, &cfg, &rh, diag) != LV_OK) return NULL;
    return rh;
}

static lv_op_id opid(uint64_t seq) {
    lv_op_id o = m6b_op_id(seq);
    return o;
}

static void pend_init(lv_pending_item *it, uint64_t seq, const char *disposition,
                      const char *target, const char *responsible) {
    memset(it, 0, sizeof(*it));
    it->struct_size = (uint32_t)sizeof(*it);
    it->op = opid(seq);
    it->task = m6b_cell_id(DOM, 1u);
    it->execution_generation = 2u;
    it->block_reason = LV_REASON_UNKNOWN_OUTCOME;
    it->resolution = LV_RESOLUTION_UNKNOWN;
    it->scope = "domain-scope";
    it->resources = target;
    it->target_ref = target;
    it->expected_version = seq * 100u;
    it->disposition_ref = disposition;
    it->responsible = responsible;
    it->deadline = "none";
}

static void ev_set(lv_evidence *e, const char *data) {
    memset(e, 0, sizeof(*e));
    e->kind = LV_EVIDENCE_DISPOSAL;
    e->version = 1u;
    e->data = (const uint8_t *)data;
    e->len = data != NULL ? strlen(data) : 0u;
    e->digest = m6bv_fnv1a64(data, e->len);
}

typedef struct probe_cfg {
    int calls;
    uint64_t last_seq;
    int handle_seq[8];
    uint32_t outcome[8];
    int count;
    int decline_all;
} probe_cfg;

static lv_err probe_fn(void *ctx, const lv_recovery_probe_request *req,
                       lv_recovery_probe_result *out) {
    probe_cfg *p = (probe_cfg *)ctx;
    p->calls++;
    p->last_seq = req->op.sequence;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (p->decline_all) {
        out->diag.status = LV_E_OUT_OF_SCOPE;
        out->diag.reason = LV_REASON_OUT_OF_SCOPE;
        out->diag.detail = "probe.not_handled";
        return LV_E_OUT_OF_SCOPE;
    }
    for (int i = 0; i < p->count; i++) {
        if (p->handle_seq[i] == (int)req->op.sequence) {
            out->outcome = p->outcome[i];
            if (p->outcome[i] == LV_PROBE_COMPLETED || p->outcome[i] == LV_PROBE_NOT_HAPPENED) {
                ev_set(&out->evidence, p->outcome[i] == LV_PROBE_COMPLETED
                                           ? "probe-says-completed"
                                           : "probe-says-not-happened");
            }
            return LV_OK;
        }
    }
    /* not handled -> decline to next provider */
    out->diag.status = LV_E_OUT_OF_SCOPE;
    out->diag.reason = LV_REASON_OUT_OF_SCOPE;
    out->diag.detail = "probe.not_handled";
    return LV_E_OUT_OF_SCOPE;
}

static void fill_req(lv_recovery_request *req, const char *anchor, uint64_t gen,
                     uint64_t hash, const lv_recovery_anchor *a) {
    memset(req, 0, sizeof(*req));
    req->struct_size = (uint32_t)sizeof(*req);
    req->mode = LV_RECOVERY_MODE_CRASH_REBUILD;
    req->domain = m6b_cell_id(DOM, 1u);
    req->execution_generation = 2u;
    req->old_control_generation = 1u;
    req->new_control_generation = 2u;
    req->isolation_ref = "isolation:test";
    req->required_durability = LV_AT2_MULTI_FILE;
    req->anchor = a;
    (void)anchor; (void)gen; (void)hash;
}

static void init_anchor(lv_recovery_anchor *a, const char *anchor, uint64_t gen, uint64_t hash) {
    memset(a, 0, sizeof(*a));
    a->struct_size = (uint32_t)sizeof(*a);
    a->structure_commit = anchor;
    a->type_snapshot_generation = gen;
    a->type_snapshot_hash = hash;
}

static lv_err run_simple(lv_recovery *rh, lv_recovery_anchor *a, const char *anchor,
                         uint64_t gen, uint64_t hash, const lv_pending_item *pend,
                         uint32_t npend, const lv_recovery_probe *probes, uint32_t nprobes,
                         const lv_recovery_txn_observation *txns, uint32_t ntxns,
                         lv_recovery_report *rep, lv_diag *diag) {
    const lv_recovery_ops *rops = lvmps_recovery_ops_v1();
    lv_recovery_request req;
    init_anchor(a, anchor, gen, hash);
    fill_req(&req, anchor, gen, hash, a);
    req.pending = pend;
    req.pending_count = npend;
    req.probes = probes;
    req.probe_count = nprobes;
    req.txns = txns;
    req.txn_count = ntxns;
    memset(rep, 0, sizeof(*rep));
    memset(diag, 0, sizeof(*diag));
    return rops->run(rh, &req, rep, diag);
}

int main(void) {
    m6b_init(&g, "M6b-P07", "real-abi");
    char base[512];
    char root[700], anchor[80] = "";
    lv_diag diag;
    lv_err err;
    uint8_t *A = NULL;
    size_t Alen = 0;
    uint64_t gen = 0, hash = 0;
    m6bv_ts_view tsv;
    const lv_recovery_ops *rops = lvmps_recovery_ops_v1();
    const lv_store_ops *sops = lvmps_store_ops_v1();
    lv_store *s = NULL;

    if (m6b_scratch_create("p07", base, sizeof(base)) != 0 || rops == NULL || sops == NULL) {
        m6b_blocked(&g, "scratch_or_ops", "ops/scratch unavailable");
        return m6b_finish(&g);
    }
    memset(&diag, 0, sizeof(diag));
    err = m6b_fx_start(&fx, m6b_plugin_dir(), &diag);
    if (err != LV_OK || fx.services.type_system == NULL) {
        m6b_blocked(&g, "fixture.start", "boot failed: %s", diag.detail ? diag.detail : "?");
        (void)m6b_scratch_rm(base);
        return m6b_finish(&g);
    }
    memset(&g_trec, 0, sizeof(g_trec));
    memset(&diag, 0, sizeof(diag));
    err = fx.services.type_system->get_type_by_tag(fx.services.type_system->ctx,
                                                   LV_BASE_TYPE_MEMORY, 1u, &g_trec, &diag);
    if (err != LV_OK) {
        m6b_blocked(&g, "base_type", "base.memory v1 unavailable");
        (void)m6b_scratch_rm(base);
        return m6b_finish(&g);
    }
    {
        lv_bytes_out out;
        memset(&out, 0, sizeof(out));
        memset(&diag, 0, sizeof(diag));
        err = fx.services.type_system->export_snapshot(fx.services.type_system->ctx, &out, NULL, &diag);
        if (err != LV_E_ARENA_FULL || out.len <= 64u) {
            m6b_blocked(&g, "snapshot.export", "export err=%d", (int)err);
            (void)m6b_scratch_rm(base);
            return m6b_finish(&g);
        }
        Alen = out.len;
        A = (uint8_t *)malloc(Alen);
        if (A == NULL) { m6b_blocked(&g, "snapshot.alloc", "oom"); (void)m6b_scratch_rm(base); return m6b_finish(&g); }
        out.buf = A; out.cap = Alen; out.len = 0;
        memset(&diag, 0, sizeof(diag));
        err = fx.services.type_system->export_snapshot(fx.services.type_system->ctx, &out, NULL, &diag);
        if (err != LV_OK || m6bv_ts_parse(A, Alen, &tsv) != 0) {
            m6b_blocked(&g, "snapshot.export2", "export err=%d", (int)err);
            (void)m6b_scratch_rm(base);
            return m6b_finish(&g);
        }
        gen = tsv.generation;
        hash = tsv.snapshot_hash;
    }

    /* ============ A. 2x2 without probes ============ */
    {
        scn sc;
        lv_pending_item p[4];
        lv_recovery_anchor a;
        lv_recovery_report rep;
        (void)snprintf(root, sizeof(root), "%s/quad", base);
        (void)m6b_mkdir_p(root);
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&s, root, NULL, 0u, LV_AT0_CONTEXT, &diag);
        if (err == LV_OK) err = scn_build(s, &sc, anchor, sizeof(anchor), &diag);
        m6b_check(&g, "quad.setup", err == LV_OK, "setup err=%d", (int)err);
        pend_init(&p[0], 1, "idempotent:scope-A", "res-1", "old-party");
        pend_init(&p[1], 2, "effect:non-idem", "res-2", "old-party");
        pend_init(&p[2], 3, "idempotent:scope-B", "res-3", "old-party");
        pend_init(&p[3], 4, "plain-disposition", "res-4", "old-party");
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, &diag);
            m6b_check(&g, "quad.open", rh != NULL, "recovery open");
            if (rh != NULL) {
                err = run_simple(rh, &a, anchor, gen, hash, p, 4, NULL, 0, NULL, 0, &rep, &diag);
                m6b_check(&g, "quad.unresolved_not_complete",
                          err == LV_E_NOT_READY && diag.reason == LV_REASON_UNKNOWN_OUTCOME &&
                          diag.detail != NULL && strcmp(diag.detail, "recovery.pending") == 0 &&
                          rep.state == LV_RECOVERY_INCOMPLETE && rep.pending == 4u &&
                          rep.skipped == 2u && rep.confirmed == 0u && rep.residual == 0u &&
                          (rep.flags & LV_RECOVERY_REPORT_FLAG_SKIPPED_NOT_DONE) != 0 &&
                          (rep.flags & LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED) != 0,
                          "err=%d detail=%s state=%u pending=%u skipped=%u confirmed=%u flags=0x%x",
                          (int)err, diag.detail ? diag.detail : "NULL", rep.state,
                          rep.pending, rep.skipped, rep.confirmed, rep.flags);
                {
                    lv_pending_item out[8];
                    uint32_t cnt = 0;
                    memset(out, 0, sizeof(out));
                    memset(&diag, 0, sizeof(diag));
                    err = rops->list_pending(rh, out, 8, &cnt, &diag);
                    m6b_check(&g, "quad.list_pending",
                              err == LV_OK && cnt == 4u &&
                              out[0].action == LV_RECOVERY_ACTION_REPLAY_REAUTH &&
                              out[1].action == LV_RECOVERY_ACTION_SKIP_PENDING &&
                              out[2].action == LV_RECOVERY_ACTION_REPLAY_REAUTH &&
                              out[3].action == LV_RECOVERY_ACTION_SKIP_PENDING &&
                              out[0].resolution == LV_RESOLUTION_UNKNOWN &&
                              out[0].next_responsible != NULL && out[0].next_responsible[0] != '\0',
                              "err=%d n=%u actions=%u,%u,%u,%u", (int)err, cnt,
                              out[0].action, out[1].action, out[2].action, out[3].action);
                }
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
            s = NULL;
        }
    }

    /* ============ B. probe outcomes (2x2 queryable paths) ============ */
    {
        scn sc;
        lv_pending_item p[6];
        lv_recovery_anchor a;
        lv_recovery_report rep;
        lv_recovery_probe probes[2];
        probe_cfg pcfg;
        (void)snprintf(root, sizeof(root), "%s/probes", base);
        (void)m6b_mkdir_p(root);
        memset(&pcfg, 0, sizeof(pcfg));
        pcfg.count = 6;
        {
            uint32_t outs[6] = {LV_PROBE_NOT_HAPPENED, LV_PROBE_COMPLETED, LV_PROBE_PARTIAL,
                                LV_PROBE_INDETERMINATE, LV_PROBE_EVIDENCE_UNAVAILABLE,
                                LV_PROBE_COMPLETED};
            for (int i = 0; i < 6; i++) { pcfg.handle_seq[i] = i + 10; pcfg.outcome[i] = outs[i]; }
        }
        /* second provider declines everything; op15 handled by first provider only for
           "all-declined" case we override: make first provider decline op15 */
        pcfg.handle_seq[5] = 99; /* never matches op15 */
        memset(probes, 0, sizeof(probes));
        probes[0].struct_size = (uint32_t)sizeof(probes[0]);
        probes[0].provider_id = "m6bv.probe.1";
        probes[0].provider_id_hash = m6bv_fnv1a64("m6bv.probe.1", 12);
        probes[0].ctx = &pcfg;
        probes[0].probe = probe_fn;
        probes[1].struct_size = (uint32_t)sizeof(probes[1]);
        probes[1].provider_id = "m6bv.probe.decliner";
        probes[1].provider_id_hash = m6bv_fnv1a64("m6bv.probe.decliner", 19);
        {
            probe_cfg pcfg2;
            memset(&pcfg2, 0, sizeof(pcfg2));
            pcfg2.decline_all = 1;
            probes[1].ctx = &pcfg2;
            probes[1].probe = probe_fn;
            sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
            memset(&diag, 0, sizeof(diag));
            err = m6b_open_store(&s, root, NULL, 0u, LV_AT0_CONTEXT, &diag);
            if (err == LV_OK) err = scn_build(s, &sc, anchor, sizeof(anchor), &diag);
            m6b_check(&g, "probes.setup", err == LV_OK, "setup err=%d", (int)err);
            for (int i = 0; i < 6; i++) pend_init(&p[i], (uint64_t)(10 + i), "effect:q", "res-q", "old-party");
            if (s != NULL && anchor[0] != '\0') {
                lv_recovery *rh = rec_open(s, &diag);
                if (rh != NULL) {
                    err = run_simple(rh, &a, anchor, gen, hash, p, 6, probes, 2, NULL, 0, &rep, &diag);
                    m6b_check(&g, "probes.incomplete_not_complete",
                              err != LV_OK && rep.state == LV_RECOVERY_INCOMPLETE &&
                              rep.confirmed == 2u && rep.pending == 4u && rep.skipped == 0u &&
                              rep.residual == 0u &&
                              diag.detail != NULL && strcmp(diag.detail, "recovery.pending") == 0,
                              "err=%d detail=%s state=%u confirmed=%u pending=%u skipped=%u",
                              (int)err, diag.detail ? diag.detail : "NULL", rep.state,
                              rep.confirmed, rep.pending, rep.skipped);
                    {
                        lv_pending_item out[8];
                        uint32_t cnt = 0;
                        memset(out, 0, sizeof(out));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->list_pending(rh, out, 8, &cnt, &diag);
                        m6b_check(&g, "probes.actions",
                                  err == LV_OK && cnt == 6u &&
                                  out[0].action == LV_RECOVERY_ACTION_NOT_PERFORMED &&
                                  out[1].action == LV_RECOVERY_ACTION_CONFIRMED &&
                                  out[1].resolution == LV_RESOLUTION_COMMITTED &&
                                  out[2].action == LV_RECOVERY_ACTION_AWAIT_EVIDENCE &&
                                  out[3].action == LV_RECOVERY_ACTION_AWAIT_EVIDENCE &&
                                  out[4].action == LV_RECOVERY_ACTION_AWAIT_EVIDENCE &&
                                  out[5].action == LV_RECOVERY_ACTION_AWAIT_EVIDENCE,
                                  "n=%u actions=%u,%u,%u,%u,%u,%u res1=%u", cnt,
                                  out[0].action, out[1].action, out[2].action,
                                  out[3].action, out[4].action, out[5].action,
                                  out[1].resolution);
                    }
                    m6b_check(&g, "probes.provider_called",
                              pcfg.calls >= 6 && pcfg.last_seq != 0,
                              "provider calls=%d last_seq=%llu", pcfg.calls,
                              (unsigned long long)pcfg.last_seq);
                    (void)rops->close(rh, &diag);
                }
                (void)sops->close(s, &diag);
                s = NULL;
            }
        }
    }

    /* ============ C. backfill ============ */
    {
        scn sc;
        lv_pending_item p[3];
        lv_recovery_anchor a;
        lv_recovery_report rep;
        (void)snprintf(root, sizeof(root), "%s/backfill", base);
        (void)m6b_mkdir_p(root);
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&s, root, NULL, 0u, LV_AT0_CONTEXT, &diag);
        if (err == LV_OK) err = scn_build(s, &sc, anchor, sizeof(anchor), &diag);
        m6b_check(&g, "backfill.setup", err == LV_OK, "setup err=%d", (int)err);
        pend_init(&p[0], 20, "effect:non-idem", "res-20", "old-party");
        pend_init(&p[1], 21, "effect:non-idem", "res-21", "old-party");
        pend_init(&p[2], 22, "effect:non-idem", "res-22", "old-party");
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, &diag);
            if (rh != NULL) {
                err = run_simple(rh, &a, anchor, gen, hash, p, 3, NULL, 0, NULL, 0, &rep, &diag);
                m6b_check(&g, "backfill.run_pending",
                          err != LV_OK && rep.state == LV_RECOVERY_INCOMPLETE && rep.pending == 3u,
                          "err=%d state=%u pending=%u", (int)err, rep.state, rep.pending);
                {
                    lv_recovery_backfill bf[3];
                    lv_recovery_backfill_result br;
                    lv_evidence ev;
                    memset(bf, 0, sizeof(bf));
                    ev_set(&ev, "receipt-op20");
                    bf[0].struct_size = (uint32_t)sizeof(bf[0]);
                    bf[0].op = p[0].op; bf[0].task = p[0].task;
                    bf[0].execution_generation = 2u; bf[0].resolution = LV_RESOLUTION_COMMITTED;
                    bf[0].target_ref = "res-WRONG"; bf[0].expected_version = 2000u;
                    bf[0].source = "external-query"; bf[0].evidence = ev;
                    memset(&br, 0, sizeof(br));
                    memset(&diag, 0, sizeof(diag));
                    err = rops->backfill(rh, bf, 1, &br, &diag);
                    m6b_check(&g, "backfill.unknown_target_rejected",
                              err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_MISSING_COVERAGE &&
                              diag.detail != NULL &&
                              strcmp(diag.detail, "recovery.backfill_unknown") == 0 &&
                              br.accepted == 0u && br.idempotent == 0u && br.conflicted == 0u,
                              "err=%d detail=%s accepted=%u", (int)err,
                              diag.detail ? diag.detail : "NULL", br.accepted);
                    /* wrong expected_version -> entire batch rejected, zero change */
                    bf[0].expected_version = 9999u;
                    memset(&br, 0, sizeof(br));
                    memset(&diag, 0, sizeof(diag));
                    err = rops->backfill(rh, bf, 1, &br, &diag);
                    m6b_check(&g, "backfill.expected_version_mismatch",
                              err == LV_E_OUT_OF_SCOPE && br.accepted == 0u &&
                              diag.detail != NULL &&
                              strcmp(diag.detail, "recovery.backfill_unknown") == 0,
                              "err=%d detail=%s accepted=%u", (int)err,
                              diag.detail ? diag.detail : "NULL", br.accepted);
                    bf[0].target_ref = "res-20";
                    bf[0].expected_version = 2000u;
                    /* valid batch: op20 COMMITTED, op21 ROLLED_BACK */
                    ev_set(&ev, "receipt-op20");
                    bf[0].evidence = ev;
                    ev_set(&ev, "receipt-op21-rolled-back");
                    memset(&bf[1], 0, sizeof(bf[1]));
                    bf[1].struct_size = (uint32_t)sizeof(bf[1]);
                    bf[1].op = p[1].op; bf[1].task = p[1].task;
                    bf[1].execution_generation = 2u; bf[1].resolution = LV_RESOLUTION_ROLLED_BACK;
                    bf[1].target_ref = "res-21"; bf[1].expected_version = 2100u;
                    bf[1].source = "external-query"; bf[1].evidence = ev;
                    memset(&br, 0, sizeof(br));
                    memset(&diag, 0, sizeof(diag));
                    err = rops->backfill(rh, bf, 2, &br, &diag);
                    m6b_check(&g, "backfill.valid_batch",
                              err == LV_OK && br.accepted == 2u && br.idempotent == 0u &&
                              br.conflicted == 0u,
                              "err=%d accepted=%u idem=%u conflict=%u", (int)err,
                              br.accepted, br.idempotent, br.conflicted);
                    /* identical repeat -> idempotent */
                    memset(&br, 0, sizeof(br));
                    memset(&diag, 0, sizeof(diag));
                    err = rops->backfill(rh, bf, 2, &br, &diag);
                    m6b_check(&g, "backfill.idempotent_repeat",
                              err == LV_OK && br.accepted == 0u && br.idempotent == 2u &&
                              br.conflicted == 0u,
                              "err=%d accepted=%u idem=%u conflict=%u", (int)err,
                              br.accepted, br.idempotent, br.conflicted);
                    /* conflicting evidence for op20 -> conflict isolated, op22 consistent still applied */
                    {
                        lv_recovery_backfill mix[2];
                        lv_evidence ev2;
                        memset(mix, 0, sizeof(mix));
                        ev_set(&ev2, "different-evidence-op20");
                        mix[0] = bf[0];
                        mix[0].resolution = LV_RESOLUTION_ROLLED_BACK;
                        mix[0].evidence = ev2;
                        memset(&mix[1], 0, sizeof(mix[1]));
                        mix[1].struct_size = (uint32_t)sizeof(mix[1]);
                        mix[1].op = p[2].op; mix[1].task = p[2].task;
                        mix[1].execution_generation = 2u; mix[1].resolution = LV_RESOLUTION_COMMITTED;
                        mix[1].target_ref = "res-22"; mix[1].expected_version = 2200u;
                        mix[1].source = "external-query";
                        ev_set(&ev2, "receipt-op22");
                        mix[1].evidence = ev2;
                        memset(&br, 0, sizeof(br));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->backfill(rh, mix, 2, &br, &diag);
                        m6b_check(&g, "backfill.conflict_isolated",
                                  err == LV_E_TYPE_MISMATCH && diag.reason == LV_REASON_VERSION_MISMATCH &&
                                  diag.detail != NULL &&
                                  strcmp(diag.detail, "recovery.backfill_conflict") == 0 &&
                                  br.accepted == 1u && br.conflicted == 1u &&
                                  (br.flags & LV_RECOVERY_BACKFILL_FLAG_CONFLICT_ISOLATED) != 0 &&
                                  br.first_conflict_op.sequence == 20u,
                                  "err=%d detail=%s accepted=%u conflicted=%u first_conflict=%llu",
                                  (int)err, diag.detail ? diag.detail : "NULL", br.accepted,
                                  br.conflicted, (unsigned long long)br.first_conflict_op.sequence);
                    }
                    /* verify ledger: op20 keeps COMMITTED; op21 ROLLED_BACK; op22 COMMITTED; op23 none */
                    {
                        lv_pending_item out[8];
                        uint32_t cnt = 0;
                        memset(out, 0, sizeof(out));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->list_pending(rh, out, 8, &cnt, &diag);
                        m6b_check(&g, "backfill.ledger_resolutions",
                                  err == LV_OK && cnt == 3u &&
                                  out[0].resolution == LV_RESOLUTION_COMMITTED &&
                                  out[1].resolution == LV_RESOLUTION_ROLLED_BACK &&
                                  out[2].resolution == LV_RESOLUTION_COMMITTED &&
                                  out[1].action != LV_RECOVERY_ACTION_NOT_PERFORMED,
                                  "n=%u res=%u,%u,%u", cnt, out[0].resolution,
                                  out[1].resolution, out[2].resolution);
                    }
                    /* run again -> all resolved -> COMPLETE */
                    err = run_simple(rh, &a, anchor, gen, hash, NULL, 0, NULL, 0, NULL, 0, &rep, &diag);
                    m6b_check(&g, "backfill.resolved_complete",
                              err == LV_OK && rep.state == LV_RECOVERY_COMPLETE &&
                              rep.pending == 0u && rep.confirmed >= 3u,
                              "err=%d detail=%s state=%u pending=%u confirmed=%u", (int)err,
                              diag.detail ? diag.detail : "NULL", rep.state, rep.pending,
                              rep.confirmed);
                    (void)rops->close(rh, &diag);
                    /* reopen: resolved state persisted, not resurrected as pending */
                    {
                        lv_recovery *rh2 = rec_open(s, &diag);
                        uint32_t cnt = 99;
                        if (rh2 != NULL) {
                            lv_pending_item out[8];
                            memset(out, 0, sizeof(out));
                            memset(&diag, 0, sizeof(diag));
                            err = rops->list_pending(rh2, out, 8, &cnt, &diag);
                            m6b_check(&g, "backfill.reopen_state_persisted",
                                      err == LV_OK && cnt == 3u &&
                                      out[1].resolution == LV_RESOLUTION_ROLLED_BACK &&
                                      out[1].action != LV_RECOVERY_ACTION_NOT_PERFORMED,
                                      "reopen n=%u res1=%u action1=%u", cnt,
                                      out[1].resolution, out[1].action);
                            (void)rops->close(rh2, &diag);
                        } else {
                            m6b_blocked(&g, "backfill.reopen", "reopen failed diag=%s",
                                        diag.detail ? diag.detail : "NULL");
                        }
                    }
                }
            }
            (void)sops->close(s, &diag);
            s = NULL;
        }
    }

    /* ============ D. transfer ============ */
    {
        scn sc;
        lv_pending_item p[2];
        lv_recovery_anchor a;
        lv_recovery_report rep;
        (void)snprintf(root, sizeof(root), "%s/transfer", base);
        (void)m6b_mkdir_p(root);
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&s, root, NULL, 0u, LV_AT0_CONTEXT, &diag);
        if (err == LV_OK) err = scn_build(s, &sc, anchor, sizeof(anchor), &diag);
        m6b_check(&g, "transfer.setup", err == LV_OK, "setup err=%d", (int)err);
        pend_init(&p[0], 30, "effect:non-idem", "res-30", "old-party");
        pend_init(&p[1], 31, "effect:non-idem", "res-31", "old-party");
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, &diag);
            if (rh != NULL) {
                lv_recovery_transfer tr;
                lv_recovery_transfer_result tres;
                err = run_simple(rh, &a, anchor, gen, hash, p, 2, NULL, 0, NULL, 0, &rep, &diag);
                m6b_check(&g, "transfer.run_pending", rep.pending == 2u && rep.skipped == 2u,
                          "pending=%u skipped=%u", rep.pending, rep.skipped);
                memset(&tr, 0, sizeof(tr));
                tr.struct_size = (uint32_t)sizeof(tr);
                tr.scope = m6b_cell_id(DOM, 1u);
                tr.execution_generation = 2u;
                tr.old_responsible = "old-party";
                tr.new_responsible = "new-party";
                tr.old_control_generation = 1u;
                tr.new_control_generation = 1u; /* not newer */
                tr.required_durability = LV_AT2_MULTI_FILE;
                memset(&tres, 0, sizeof(tres));
                memset(&diag, 0, sizeof(diag));
                err = rops->transfer(rh, &tr, &tres, &diag);
                m6b_check(&g, "transfer.wrong_gen",
                          err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                          diag.detail != NULL && strcmp(diag.detail, "recovery.handover") == 0 &&
                          tres.transferred == 0u && tres.handover_ref == 0u,
                          "err=%d detail=%s transferred=%u", (int)err,
                          diag.detail ? diag.detail : "NULL", tres.transferred);
                tr.new_control_generation = 2u; /* accepted? no evidence */
                memset(&tres, 0, sizeof(tres));
                memset(&diag, 0, sizeof(diag));
                err = rops->transfer(rh, &tr, &tres, &diag);
                m6b_check(&g, "transfer.unconfirmed",
                          err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                          diag.detail != NULL &&
                          strcmp(diag.detail, "recovery.handover_unconfirmed") == 0 &&
                          tres.transferred == 0u && tres.handover_ref == 0u,
                          "err=%d detail=%s transferred=%u", (int)err,
                          diag.detail ? diag.detail : "NULL", tres.transferred);
                tr.acceptance_ref = "acceptance:new-controller";
                /* unknown op -> whole transfer rejected */
                {
                    lv_op_id badops[2];
                    badops[0] = p[0].op;
                    badops[1] = opid(399);
                    tr.ops = badops;
                    tr.op_count = 2u;
                    memset(&tres, 0, sizeof(tres));
                    memset(&diag, 0, sizeof(diag));
                    err = rops->transfer(rh, &tr, &tres, &diag);
                    m6b_check(&g, "transfer.unknown_op",
                              err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_MISSING_COVERAGE &&
                              diag.detail != NULL &&
                              strcmp(diag.detail, "recovery.handover_unknown_op") == 0 &&
                              tres.transferred == 0u && tres.handover_ref == 0u,
                              "err=%d detail=%s transferred=%u", (int)err,
                              diag.detail ? diag.detail : "NULL", tres.transferred);
                    tr.ops = NULL;
                    tr.op_count = 0u;
                }
                /* success: all pending in scope */
                memset(&tres, 0, sizeof(tres));
                memset(&diag, 0, sizeof(diag));
                err = rops->transfer(rh, &tr, &tres, &diag);
                m6b_check(&g, "transfer.ok",
                          err == LV_OK && tres.transferred == 2u && tres.remaining == 0u &&
                          tres.handover_ref != 0u &&
                          (tres.flags & LV_RECOVERY_TRANSFER_FLAG_ACCEPTED) != 0 &&
                          (tres.flags & LV_RECOVERY_TRANSFER_FLAG_OLD_LOST_WRITE) != 0,
                          "err=%d transferred=%u remaining=%u handover=%llu flags=0x%x",
                          (int)err, tres.transferred, tres.remaining,
                          (unsigned long long)tres.handover_ref, tres.flags);
                {
                    lv_pending_item out[8];
                    uint32_t cnt = 0;
                    memset(out, 0, sizeof(out));
                    memset(&diag, 0, sizeof(diag));
                    err = rops->list_pending(rh, out, 8, &cnt, &diag);
                    m6b_check(&g, "transfer.items_updated",
                              err == LV_OK && cnt == 2u &&
                              out[0].handover_ref == tres.handover_ref &&
                              out[1].handover_ref == tres.handover_ref &&
                              out[0].responsible != NULL &&
                              strcmp(out[0].responsible, "new-party") == 0 &&
                              out[0].action == LV_RECOVERY_ACTION_SKIP_PENDING &&
                              out[0].resolution == LV_RESOLUTION_UNKNOWN,
                              "n=%u h0=%llu h1=%llu resp=%s action=%u", cnt,
                              (unsigned long long)out[0].handover_ref,
                              (unsigned long long)out[1].handover_ref,
                              out[0].responsible ? out[0].responsible : "NULL",
                              out[0].action);
                }
                (void)rops->close(rh, &diag);
                {
                    lv_recovery *rh2 = rec_open(s, &diag);
                    lv_pending_item out[8];
                    uint32_t cnt = 0;
                    if (rh2 != NULL) {
                        memset(out, 0, sizeof(out));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->list_pending(rh2, out, 8, &cnt, &diag);
                        m6b_check(&g, "transfer.reopen_persisted",
                                  err == LV_OK && cnt == 2u &&
                                  out[0].handover_ref == tres.handover_ref &&
                                  out[0].responsible != NULL &&
                                  strcmp(out[0].responsible, "new-party") == 0,
                                  "reopen n=%u h0=%llu resp=%s", cnt,
                                  (unsigned long long)out[0].handover_ref,
                                  out[0].responsible ? out[0].responsible : "NULL");
                        (void)rops->close(rh2, &diag);
                    } else {
                        m6b_blocked(&g, "transfer.reopen", "reopen failed diag=%s",
                                    diag.detail ? diag.detail : "NULL");
                    }
                }
                {
                    /* empty transfer: fresh domain with no unresolved items */
                    char root2[700];
                    lv_store *s2 = NULL;
                    lv_recovery *rh3 = NULL;
                    lv_recovery_anchor a2;
                    lv_recovery_report rep2;
                    (void)snprintf(root2, sizeof(root2), "%s/transfer_empty", base);
                    (void)m6b_mkdir_p(root2);
                    memset(&diag, 0, sizeof(diag));
                    err = m6b_open_store(&s2, root2, NULL, 0u, LV_AT0_CONTEXT, &diag);
                    if (err == LV_OK) {
                        char anchor2[80] = "";
                        err = scn_build(s2, &sc, anchor2, sizeof(anchor2), &diag);
                        if (err == LV_OK) {
                            rh3 = rec_open(s2, &diag);
                            if (rh3 != NULL) {
                                err = run_simple(rh3, &a2, anchor2, gen, hash, NULL, 0, NULL, 0,
                                                 NULL, 0, &rep2, &diag);
                                m6b_check(&g, "transfer.empty_setup_run",
                                          err == LV_OK && rep2.state == LV_RECOVERY_COMPLETE,
                                          "setup run err=%d state=%u", (int)err, rep2.state);
                                memset(&tres, 0, sizeof(tres));
                                memset(&diag, 0, sizeof(diag));
                                err = rops->transfer(rh3, &tr, &tres, &diag);
                                m6b_check(&g, "transfer.no_pending",
                                          err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                                          diag.detail != NULL &&
                                          strcmp(diag.detail, "recovery.handover") == 0,
                                          "err=%d detail=%s", (int)err,
                                          diag.detail ? diag.detail : "NULL");
                                (void)rops->close(rh3, &diag);
                            }
                        }
                        (void)sops->close(s2, &diag);
                    } else {
                        m6b_blocked(&g, "transfer.empty_setup", "open err=%d", (int)err);
                    }
                }
            }
            (void)sops->close(s, &diag);
            s = NULL;
        }
    }

    /* ============ E. reconciliation findings ============ */
    {
        scn sc;
        lv_recovery_anchor a;
        lv_recovery_report rep;
        (void)snprintf(root, sizeof(root), "%s/reconcile", base);
        (void)m6b_mkdir_p(root);
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&s, root, NULL, 0u, LV_AT0_CONTEXT, &diag);
        if (err == LV_OK) err = scn_build(s, &sc, anchor, sizeof(anchor), &diag);
        m6b_check(&g, "reconcile.setup", err == LV_OK, "setup err=%d", (int)err);
        if (s != NULL && anchor[0] != '\0') {
            lv_recovery *rh = rec_open(s, &diag);
            if (rh != NULL) {
                lv_recovery_txn_observation t[4];
                memset(t, 0, sizeof(t));
                for (int i = 0; i < 4; i++) {
                    t[i].struct_size = (uint32_t)sizeof(t[i]);
                    t[i].op = opid((uint64_t)(50 + i));
                    t[i].transaction_id = "txn-id";
                    t[i].affected_scope = "domain-scope";
                    ev_set(&t[i].evidence, "txn-evidence");
                }
                /* 0: intent without commit */
                t[0].flags = LV_RECONCILE_OBS_FLAG_HAS_INTENT;
                t[0].intent_ref = "log:intent:50";
                /* 1: commit without result */
                t[1].flags = LV_RECONCILE_OBS_FLAG_HAS_INTENT | LV_RECONCILE_OBS_FLAG_HAS_COMMIT;
                t[1].intent_ref = "log:intent:51";
                t[1].commit_ref = "commit:51";
                /* 2: result ref missing */
                t[2].flags = LV_RECONCILE_OBS_FLAG_HAS_INTENT | LV_RECONCILE_OBS_FLAG_HAS_COMMIT |
                             LV_RECONCILE_OBS_FLAG_HAS_RESULT | LV_RECONCILE_OBS_FLAG_REF_MISSING;
                t[2].intent_ref = "log:intent:52";
                t[2].commit_ref = "commit:52";
                t[2].result_ref = "log:result:52";
                /* 3: digest mismatch */
                t[3].flags = LV_RECONCILE_OBS_FLAG_HAS_INTENT | LV_RECONCILE_OBS_FLAG_HAS_COMMIT |
                             LV_RECONCILE_OBS_FLAG_HAS_RESULT;
                t[3].intent_ref = "log:intent:53";
                t[3].commit_ref = "commit:53";
                t[3].result_ref = "log:result:53";
                t[3].write_set_digest = "write-set-aaa";
                t[3].actual_digest = "actual-bbb";
                /* single cases: state mapping */
                {
                    struct { int idx; uint32_t want_state; uint32_t want_case; uint32_t want_disp; const char *nm; } single[4] = {
                        {0, LV_RECOVERY_INCOMPLETE, LV_RECONCILE_CASE_INTENT_WITHOUT_COMMIT,
                         LV_RECONCILE_DISPOSITION_VERIFY_TXN, "intent"},
                        {1, LV_RECOVERY_INCOMPLETE, LV_RECONCILE_CASE_COMMIT_WITHOUT_RESULT,
                         LV_RECONCILE_DISPOSITION_RECORD_RESULT, "commit"},
                        {2, LV_RECOVERY_BLOCKED, LV_RECONCILE_CASE_RESULT_REF_MISSING,
                         LV_RECONCILE_DISPOSITION_BLOCK_WRITES, "ref_missing"},
                        {3, LV_RECOVERY_ISOLATED, LV_RECONCILE_CASE_DIGEST_MISMATCH,
                         LV_RECONCILE_DISPOSITION_ISOLATE, "digest"},
                    };
                    for (int i = 0; i < 4; i++) {
                        lv_reconcile_finding f[4];
                        uint32_t fc = 0;
                        err = run_simple(rh, &a, anchor, gen, hash, NULL, 0, NULL, 0,
                                         &t[single[i].idx], 1, &rep, &diag);
                        m6b_check(&g, i == 0 ? "reconcile.intent" :
                                     i == 1 ? "reconcile.commit" :
                                     i == 2 ? "reconcile.ref_missing" : "reconcile.digest",
                                  err == LV_E_NOT_READY && diag.reason == LV_REASON_UNKNOWN_OUTCOME &&
                                  diag.detail != NULL &&
                                  strcmp(diag.detail, "recovery.reconcile") == 0 &&
                                  rep.state == single[i].want_state &&
                                  rep.reconcile_findings == 1u && rep.reconcile_open == 1u,
                                  "err=%d detail=%s state=%u findings=%u open=%u", (int)err,
                                  diag.detail ? diag.detail : "NULL", rep.state,
                                  rep.reconcile_findings, rep.reconcile_open);
                        memset(f, 0, sizeof(f));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->list_reconcile(rh, f, 4, &fc, &diag);
                        m6b_check(&g, i == 0 ? "reconcile.intent.finding" :
                                     i == 1 ? "reconcile.commit.finding" :
                                     i == 2 ? "reconcile.ref_missing.finding" :
                                              "reconcile.digest.finding",
                                  err == LV_OK && fc == 1u &&
                                  f[0].case_kind == single[i].want_case &&
                                  f[0].disposition == single[i].want_disp &&
                                  (f[0].flags & LV_RECONCILE_FINDING_FLAG_OPEN) != 0 &&
                                  (f[0].flags & LV_RECONCILE_FINDING_FLAG_RESOLVED) == 0 &&
                                  (i != 2 || (f[0].flags & LV_RECONCILE_FINDING_FLAG_BLOCKS_WRITES) != 0) &&
                                  (i != 3 || (f[0].flags & LV_RECONCILE_FINDING_FLAG_ISOLATED) != 0),
                                  "n=%u case=%u disp=%u flags=0x%x", fc, f[0].case_kind,
                                  f[0].disposition, f[0].flags);
                    }
                }
                /* combined: 4 findings, counts, isolated state */
                err = run_simple(rh, &a, anchor, gen, hash, NULL, 0, NULL, 0, t, 4, &rep, &diag);
                m6b_check(&g, "reconcile.combined",
                          err == LV_E_NOT_READY && rep.state == LV_RECOVERY_ISOLATED &&
                          rep.reconcile_findings == 4u && rep.reconcile_open == 4u &&
                          rep.reconcile_intent_without_commit == 1u &&
                          rep.reconcile_commit_without_result == 1u &&
                          rep.reconcile_ref_missing == 1u &&
                          rep.reconcile_digest_mismatch == 1u,
                          "err=%d state=%u findings=%u open=%u counts=%u,%u,%u,%u", (int)err,
                          rep.state, rep.reconcile_findings, rep.reconcile_open,
                          rep.reconcile_intent_without_commit,
                          rep.reconcile_commit_without_result,
                          rep.reconcile_ref_missing, rep.reconcile_digest_mismatch);
                {
                    lv_reconcile_finding f[8];
                    uint32_t fc = 0;
                    memset(f, 0, sizeof(f));
                    memset(&diag, 0, sizeof(diag));
                    err = rops->list_reconcile(rh, f, 8, &fc, &diag);
                    m6b_check(&g, "reconcile.list_order",
                              err == LV_OK && fc == 4u &&
                              f[0].case_kind == LV_RECONCILE_CASE_INTENT_WITHOUT_COMMIT &&
                              f[1].case_kind == LV_RECONCILE_CASE_COMMIT_WITHOUT_RESULT &&
                              f[2].case_kind == LV_RECONCILE_CASE_RESULT_REF_MISSING &&
                              f[3].case_kind == LV_RECONCILE_CASE_DIGEST_MISMATCH,
                              "fc=%u kinds=%u,%u,%u,%u", fc, f[0].case_kind, f[1].case_kind,
                              f[2].case_kind, f[3].case_kind);
                }
                /* resolved finding with evidence -> no open finding; complete */
                {
                    lv_recovery_txn_observation tr[2];
                    memset(tr, 0, sizeof(tr));
                    tr[0] = t[0];
                    tr[0].flags |= LV_RECONCILE_OBS_FLAG_RESOLVED;
                    ev_set(&tr[0].evidence, "verified-txn-id-no-change");
                    tr[1] = t[1];
                    tr[1].flags |= LV_RECONCILE_OBS_FLAG_RESOLVED;
                    ev_set(&tr[1].evidence, "result-recorded-from-evidence");
                    err = run_simple(rh, &a, anchor, gen, hash, NULL, 0, NULL, 0, tr, 2, &rep, &diag);
                    m6b_check(&g, "reconcile.resolved_complete",
                              err == LV_OK && rep.state == LV_RECOVERY_COMPLETE &&
                              rep.reconcile_findings == 2u && rep.reconcile_open == 0u,
                              "err=%d detail=%s state=%u findings=%u open=%u", (int)err,
                              diag.detail ? diag.detail : "NULL", rep.state,
                              rep.reconcile_findings, rep.reconcile_open);
                    {
                        lv_reconcile_finding f[4];
                        uint32_t fc = 0;
                        memset(f, 0, sizeof(f));
                        memset(&diag, 0, sizeof(diag));
                        err = rops->list_reconcile(rh, f, 4, &fc, &diag);
                        m6b_check(&g, "reconcile.resolved_flags",
                                  err == LV_OK && fc == 2u &&
                                  (f[0].flags & LV_RECONCILE_FINDING_FLAG_RESOLVED) != 0 &&
                                  (f[0].flags & LV_RECONCILE_FINDING_FLAG_OPEN) == 0 &&
                                  (f[1].flags & LV_RECONCILE_FINDING_FLAG_RESOLVED) != 0,
                                  "fc=%u flags=%u,%u", fc, f[0].flags, f[1].flags);
                    }
                }
                (void)rops->close(rh, &diag);
            }
            (void)sops->close(s, &diag);
            s = NULL;
        }
    }

    /* ============ F. ledger persistence failure -> never COMPLETE while unpersisted ============ */
    {
        scn sc;
        lv_recovery_anchor a;
        lv_recovery_report rep;
        lv_store *ro = NULL;
        (void)snprintf(root, sizeof(root), "%s/ro", base);
        (void)m6b_mkdir_p(root);
        sc.snap = A; sc.snap_len = Alen; sc.snap_gen = gen; sc.snap_hash = hash;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&s, root, NULL, 0u, LV_AT0_CONTEXT, &diag);
        if (err == LV_OK) err = scn_build(s, &sc, anchor, sizeof(anchor), &diag);
        m6b_check(&g, "persist.setup", err == LV_OK, "setup err=%d", (int)err);
        if (s != NULL) { (void)sops->close(s, &diag); s = NULL; }
        if (anchor[0] != '\0') {
            memset(&diag, 0, sizeof(diag));
            err = m6b_open_store(&ro, root, NULL, LV_STORE_OPEN_FLAG_READ_ONLY, LV_AT0_CONTEXT, &diag);
            m6b_check(&g, "persist.ro_open", err == LV_OK && ro != NULL, "ro open err=%d", (int)err);
            if (err == LV_OK) {
                lv_recovery *rh = rec_open(ro, &diag);
                if (rh != NULL) {
                    err = run_simple(rh, &a, anchor, gen, hash, NULL, 0, NULL, 0, NULL, 0, &rep, &diag);
                    m6b_check(&g, "persist.readonly_not_complete",
                              err != LV_OK && rep.state != LV_RECOVERY_COMPLETE &&
                              (rep.state == LV_RECOVERY_BLOCKED || rep.state == LV_RECOVERY_INCOMPLETE) &&
                              rep.ledger_sequence == 0u && diag.detail != NULL &&
                              (strcmp(diag.detail, "store.read_only") == 0 ||
                               strcmp(diag.detail, "store.io") == 0 ||
                               strcmp(diag.detail, "recovery.pending") == 0),
                              "err=%d detail=%s state=%u seq=%llu", (int)err,
                              diag.detail ? diag.detail : "NULL", rep.state,
                              (unsigned long long)rep.ledger_sequence);
                    (void)rops->close(rh, &diag);
                } else {
                    m6b_blocked(&g, "persist.ro_recovery_open", "recovery open on ro store failed");
                }
                (void)sops->close(ro, &diag);
            }
        }
    }

    free(A);
    (void)m6b_scratch_rm(base);
    return m6b_finish(&g);
}
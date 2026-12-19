/* M6b.B recovery unit test: pending ledger 2x2 decisions, read-only probes,
 * external backfill (idempotent/conflict/unknown), responsibility handover,
 * 2x2 reconciliation findings and persistence across reopen. */
#include "unit/m6b_recovery_test_util.h"

/* ------------------------------------------------------------- probes */

typedef struct m6brec_probe_ctx {
    int calls;
    int mode; /* 0 = per-op outcome, 1 = decline */
    uint32_t last_op_seq;
} m6brec_probe_ctx;

static lv_err m6brec_probe_fn(void *ctx, const lv_recovery_probe_request *req,
                              lv_recovery_probe_result *out)
{
    m6brec_probe_ctx *p = (m6brec_probe_ctx *)ctx;
    p->calls += 1;
    p->last_op_seq = (uint32_t)req->op.sequence;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (p->mode == 1) {
        out->diag.status = LV_E_OUT_OF_SCOPE;
        out->diag.reason = LV_REASON_OUT_OF_SCOPE;
        out->diag.detail = LVMPS_RECOVERY_DETAIL_PROBE_NOT_HANDLED;
        return LV_E_OUT_OF_SCOPE;
    }
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 3u;
    out->evidence.digest = UINT64_C(0xE0) + req->op.sequence;
    switch (req->op.sequence) {
    case 3u:
        out->outcome = (uint32_t)LV_PROBE_COMPLETED;
        break;
    case 4u:
        out->outcome = (uint32_t)LV_PROBE_NOT_HAPPENED;
        break;
    case 5u:
        out->outcome = (uint32_t)LV_PROBE_PARTIAL;
        break;
    case 6u:
        out->outcome = (uint32_t)LV_PROBE_EVIDENCE_UNAVAILABLE;
        break;
    case 7u:
        out->outcome = (uint32_t)LV_PROBE_INDETERMINATE;
        break;
    default:
        out->outcome = (uint32_t)LV_PROBE_EVIDENCE_UNAVAILABLE;
        break;
    }
    return LV_OK;
}

static lv_err m6brec_probe_decline(void *ctx,
                                   const lv_recovery_probe_request *req,
                                   lv_recovery_probe_result *out)
{
    m6brec_probe_ctx *p = (m6brec_probe_ctx *)ctx;
    (void)req;
    p->calls += 1;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->diag.status = LV_E_OUT_OF_SCOPE;
    out->diag.reason = LV_REASON_OUT_OF_SCOPE;
    out->diag.detail = LVMPS_RECOVERY_DETAIL_PROBE_NOT_HANDLED;
    return LV_E_OUT_OF_SCOPE;
}

static lv_err m6brec_run_r(m6brec_env *e, const lv_recovery_request *req,
                           lv_recovery_report *rep)
{
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    memset(&e->diag, 0, sizeof(e->diag));
    return lvmps_recovery_ops_v1()->run(e->rec, req, rep, &e->diag);
}

static int m6brec_setup(m6brec_env *e, const char *tag, uint64_t *gen,
                        uint64_t *hash)
{
    if (!m6brec_start(e, tag, (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(e) || !m6brec_publish_snapshot(e, gen, hash) ||
        !m6brec_put_default_bindings(e)) {
        return 0;
    }
    return m6brec_open_rec(e) == LV_OK;
}

static int t_skip_backfill(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_pending_item in[2];
    lv_pending_item out[4];
    lv_recovery_backfill bf[2];
    lv_recovery_backfill_result bres;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_err err;
    uint32_t count = 0u;
    static const uint8_t ev1[4] = {1, 2, 3, 4};
    static const uint8_t ev2[4] = {5, 6, 7, 8};

    if (!m6brec_setup(&e, "skipbf", &gen, &hash)) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    m6brec_pending_item(&in[0], 1u, "scope.one", "res.one", "disposition:send", 9u,
                        &e.domain);
    m6brec_pending_item(&in[1], 2u, "scope.two", "res.two",
                        "idempotent:dedup-scope-1", 3u, &e.domain);
    req.pending = in;
    req.pending_count = 2u;
    err = m6brec_run_r(&e, &req, &rep);
    m6brec_check(tc, "no probe: non-idempotent skipped, idempotent replay_pending",
                 err == LV_E_NOT_READY &&
                 m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                LV_REASON_UNKNOWN_OUTCOME,
                                LVMPS_RECOVERY_DETAIL_PENDING) &&
                 rep.state == (uint32_t)LV_RECOVERY_INCOMPLETE &&
                 rep.pending == 2u && rep.skipped == 1u && rep.confirmed == 0u &&
                 (rep.flags & LV_RECOVERY_REPORT_FLAG_SKIPPED_NOT_DONE) != 0u,
                 "err=%u state=%u p=%u sk=%u detail=%s", (unsigned)err, rep.state,
                 rep.pending, rep.skipped,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    m6brec_check(tc, "list_pending: actions + next responsibility",
                 lvmps_recovery_ops_v1()->list_pending(e.rec, out, 4u, &count,
                                                       &e.diag) == LV_OK &&
                 count == 2u &&
                 out[0].action == (uint32_t)LV_RECOVERY_ACTION_SKIP_PENDING &&
                 strstr(out[0].next_responsible, "NOT completed") != NULL &&
                 out[1].action == (uint32_t)LV_RECOVERY_ACTION_REPLAY_REAUTH &&
                 strstr(out[1].next_responsible, "NEW authorization") != NULL &&
                 out[0].resolution == (uint32_t)LV_RESOLUTION_UNKNOWN,
                 "count=%u a0=%u a1=%u", count, out[0].action, out[1].action);

    /* Whole batch validated first: an unknown op rejects the batch with zero
     * change (the otherwise-valid O1 record is not applied). */
    memset(bf, 0, sizeof(bf));
    bf[0].struct_size = (uint32_t)sizeof(bf[0]);
    bf[0].op.issuance_domain = M6BREC_REALM;
    bf[0].op.boot_generation = 1u;
    bf[0].op.sequence = 1u;
    bf[0].task = e.domain;
    bf[0].execution_generation = 1u;
    bf[0].resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
    bf[0].target_ref = "res.one";
    bf[0].expected_version = 9u;
    bf[0].source = "external.receipt";
    bf[0].evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    bf[0].evidence.digest = UINT64_C(0x11);
    bf[0].evidence.data = ev1;
    bf[0].evidence.len = sizeof(ev1);
    bf[1] = bf[0];
    bf[1].op.sequence = 999u;
    memset(&bres, 0, sizeof(bres));
    bres.struct_size = (uint32_t)sizeof(bres);
    err = lvmps_recovery_ops_v1()->backfill(e.rec, bf, 2u, &bres, &e.diag);
    m6brec_check(tc, "backfill: unknown op rejects whole batch, zero change",
                 err == LV_E_OUT_OF_SCOPE &&
                 m6brec_diag_is(&e.diag, LV_E_OUT_OF_SCOPE,
                                LV_REASON_MISSING_COVERAGE,
                                LVMPS_RECOVERY_DETAIL_BACKFILL_UNKNOWN) &&
                 bres.accepted == 0u && bres.idempotent == 0u &&
                 bres.conflicted == 0u &&
                 lvmps_recovery_ops_v1()->list_pending(e.rec, out, 4u, &count,
                                                       &e.diag) == LV_OK &&
                 out[0].resolution == (uint32_t)LV_RESOLUTION_UNKNOWN,
                 "err=%u accepted=%u", (unsigned)err, bres.accepted);
    /* Target / expected version mismatch is unknown too. */
    bf[0].target_ref = "res.wrong";
    err = lvmps_recovery_ops_v1()->backfill(e.rec, bf, 1u, &bres, &e.diag);
    m6brec_check(tc, "backfill: target mismatch -> backfill_unknown",
                 err == LV_E_OUT_OF_SCOPE &&
                 m6brec_diag_is(&e.diag, LV_E_OUT_OF_SCOPE,
                                LV_REASON_MISSING_COVERAGE,
                                LVMPS_RECOVERY_DETAIL_BACKFILL_UNKNOWN),
                 "err=%u detail=%s", (unsigned)err,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    bf[0].target_ref = "res.one";
    bf[0].expected_version = 8u;
    err = lvmps_recovery_ops_v1()->backfill(e.rec, bf, 1u, &bres, &e.diag);
    m6brec_check(tc, "backfill: expected version mismatch -> backfill_unknown",
                 err == LV_E_OUT_OF_SCOPE &&
                 m6brec_diag_is(&e.diag, LV_E_OUT_OF_SCOPE,
                                LV_REASON_MISSING_COVERAGE,
                                LVMPS_RECOVERY_DETAIL_BACKFILL_UNKNOWN),
                 "err=%u detail=%s", (unsigned)err,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    bf[0].expected_version = 9u;

    /* Valid backfill -> accepted, item closed as COMMITTED. */
    err = lvmps_recovery_ops_v1()->backfill(e.rec, bf, 1u, &bres, &e.diag);
    m6brec_check(tc, "backfill: committed accepted",
                 err == LV_OK && bres.accepted == 1u && bres.idempotent == 0u &&
                 bres.conflicted == 0u,
                 "err=%u acc=%u idem=%u conf=%u", (unsigned)err,
                 bres.accepted, bres.idempotent, bres.conflicted);
    err = lvmps_recovery_ops_v1()->backfill(e.rec, bf, 1u, &bres, &e.diag);
    m6brec_check(tc, "backfill: identical repeat idempotent",
                 err == LV_OK && bres.accepted == 0u && bres.idempotent == 1u &&
                 bres.conflicted == 0u,
                 "err=%u acc=%u idem=%u", (unsigned)err, bres.accepted,
                 bres.idempotent);
    /* Different evidence -> conflict, prior resolution/evidence preserved. */
    bf[0].source = "external.receipt.other";
    bf[0].evidence.digest = UINT64_C(0x99);
    bf[0].evidence.data = ev2;
    err = lvmps_recovery_ops_v1()->backfill(e.rec, bf, 1u, &bres, &e.diag);
    m6brec_check(tc, "backfill: conflict isolated, prior preserved",
                 err == LV_E_TYPE_MISMATCH &&
                 m6brec_diag_is(&e.diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_VERSION_MISMATCH,
                                LVMPS_RECOVERY_DETAIL_BACKFILL_CONFLICT) &&
                 bres.accepted == 0u && bres.conflicted == 1u &&
                 bres.first_conflict_op.sequence == 1u &&
                 (bres.flags &
                  LV_RECOVERY_BACKFILL_FLAG_CONFLICT_ISOLATED) != 0u &&
                 lvmps_recovery_ops_v1()->list_pending(e.rec, out, 4u, &count,
                                                       &e.diag) == LV_OK &&
                 out[0].resolution == (uint32_t)LV_RESOLUTION_COMMITTED &&
                 out[0].evidence.digest == UINT64_C(0x11),
                 "err=%u conf=%u res=%u ev=%llu", (unsigned)err, bres.conflicted,
                 out[0].resolution, (unsigned long long)out[0].evidence.digest);
    /* ROLLED_BACK means compensated, not "never happened": explicit value. */
    memset(&bf[0], 0, sizeof(bf[0]));
    bf[0].struct_size = (uint32_t)sizeof(bf[0]);
    bf[0].op.issuance_domain = M6BREC_REALM;
    bf[0].op.boot_generation = 1u;
    bf[0].op.sequence = 2u;
    bf[0].task = e.domain;
    bf[0].execution_generation = 1u;
    bf[0].resolution = (uint32_t)LV_RESOLUTION_ROLLED_BACK;
    bf[0].target_ref = "res.two";
    bf[0].expected_version = 3u;
    bf[0].source = "external.compensation";
    bf[0].evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    bf[0].evidence.digest = UINT64_C(0x22);
    err = lvmps_recovery_ops_v1()->backfill(e.rec, bf, 1u, &bres, &e.diag);
    m6brec_check(tc, "backfill: rolled_back recorded",
                 err == LV_OK && bres.accepted == 1u &&
                 lvmps_recovery_ops_v1()->list_pending(e.rec, out, 4u, &count,
                                                       &e.diag) == LV_OK &&
                 out[1].resolution == (uint32_t)LV_RESOLUTION_ROLLED_BACK &&
                 out[1].action == (uint32_t)LV_RECOVERY_ACTION_NONE &&
                 out[1].evidence.digest == UINT64_C(0x22),
                 "err=%u res=%u", (unsigned)err, out[1].resolution);
    /* All resolved: re-run completes and confirms both. */
    req.pending = NULL;
    req.pending_count = 0u;
    err = m6brec_run_r(&e, &req, &rep);
    m6brec_check(tc, "run after backfill: COMPLETE, confirmed=2",
                 err == LV_OK && rep.state == (uint32_t)LV_RECOVERY_COMPLETE &&
                 rep.confirmed == 2u && rep.pending == 0u,
                 "err=%u state=%u conf=%u pend=%u", (unsigned)err, rep.state,
                 rep.confirmed, rep.pending);
    m6brec_stop(&e);
    return 1;
}

static int t_probes(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_pending_item in[6];
    lv_pending_item out[8];
    m6brec_probe_ctx pctx;
    lv_recovery_probe probes[2];
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    uint32_t count = 0u;
    uint32_t i;
    lv_err err;

    if (!m6brec_setup(&e, "probes", &gen, &hash)) {
        m6brec_stop(&e);
        return 0;
    }
    memset(&pctx, 0, sizeof(pctx));
    memset(probes, 0, sizeof(probes));
    pctx.mode = 0;
    probes[0].struct_size = (uint32_t)sizeof(probes[0]);
    probes[0].provider_id = "test.probe";
    probes[0].provider_id_hash = 0x1234u;
    probes[0].ctx = &pctx;
    probes[0].probe = m6brec_probe_fn;
    probes[1].struct_size = (uint32_t)sizeof(probes[1]);
    probes[1].provider_id = "test.decliner";
    probes[1].provider_id_hash = 0x5678u;
    probes[1].ctx = &pctx;
    probes[1].probe = m6brec_probe_decline;
    for (i = 0u; i < 6u; ++i) {
        m6brec_pending_item(&in[i], 3u + i, "scope.probe", "res.p",
                            "disposition:query", 0u, &e.domain);
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    req.pending = in;
    req.pending_count = 6u;
    req.probes = probes;
    req.probe_count = 2u;
    err = m6brec_run_r(&e, &req, &rep);
    m6brec_check(tc, "probes: confirmed=2, pending=4, not complete",
                 err == LV_E_NOT_READY &&
                 m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                LV_REASON_UNKNOWN_OUTCOME,
                                LVMPS_RECOVERY_DETAIL_PENDING) &&
                 rep.state == (uint32_t)LV_RECOVERY_INCOMPLETE &&
                 rep.confirmed == 2u && rep.pending == 4u && rep.skipped == 0u &&
                 rep.residual == 0u && rep.refused == 0u,
                 "err=%u state=%u conf=%u pend=%u sk=%u detail=%s", (unsigned)err,
                 rep.state, rep.confirmed, rep.pending, rep.skipped,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    m6brec_check(tc, "probes: provider was really invoked (read-only contract)",
                 pctx.calls > 0, "calls=%d", pctx.calls);
    m6brec_check(tc, "probes: list actions",
                 lvmps_recovery_ops_v1()->list_pending(e.rec, out, 8u, &count,
                                                       &e.diag) == LV_OK &&
                 count == 6u &&
                 out[0].action == (uint32_t)LV_RECOVERY_ACTION_CONFIRMED &&
                 out[0].resolution == (uint32_t)LV_RESOLUTION_COMMITTED &&
                 out[1].action == (uint32_t)LV_RECOVERY_ACTION_NOT_PERFORMED &&
                 out[1].resolution == (uint32_t)LV_RESOLUTION_UNKNOWN &&
                 out[2].action == (uint32_t)LV_RECOVERY_ACTION_AWAIT_EVIDENCE &&
                 out[3].action == (uint32_t)LV_RECOVERY_ACTION_AWAIT_EVIDENCE &&
                 out[4].action == (uint32_t)LV_RECOVERY_ACTION_AWAIT_EVIDENCE &&
                 out[5].action == (uint32_t)LV_RECOVERY_ACTION_AWAIT_EVIDENCE,
                 "count=%u a=%u,%u,%u,%u,%u,%u", count, out[0].action,
                 out[1].action, out[2].action, out[3].action, out[4].action,
                 out[5].action);
    m6brec_stop(&e);
    return 1;
}

static int t_transfer(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_pending_item in[2];
    lv_pending_item out[4];
    lv_recovery_transfer tr;
    lv_recovery_transfer_result tres;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    uint32_t count = 0u;
    lv_err err;
    lv_op_id subset_ops[1];

    if (!m6brec_setup(&e, "transfer", &gen, &hash)) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    m6brec_pending_item(&in[0], 10u, "scope.x", "res.x", "disposition:x", 0u,
                        &e.domain);
    m6brec_pending_item(&in[1], 11u, "scope.x", "res.y", "disposition:y", 0u,
                        &e.domain);
    req.pending = in;
    req.pending_count = 2u;
    err = m6brec_run_r(&e, &req, &rep);
    m6brec_check(tc, "transfer setup: two skipped pending",
                 err == LV_E_NOT_READY && rep.pending == 2u &&
                 rep.skipped == 2u, "err=%u p=%u sk=%u", (unsigned)err,
                 rep.pending, rep.skipped);
    memset(&tr, 0, sizeof(tr));
    tr.struct_size = (uint32_t)sizeof(tr);
    tr.scope = e.domain;
    tr.execution_generation = 1u;
    tr.old_responsible = "old.owner";
    tr.new_responsible = "new.owner";
    tr.old_control_generation = 1u;
    tr.new_control_generation = 2u;
    tr.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    memset(&tres, 0, sizeof(tres));
    tres.struct_size = (uint32_t)sizeof(tres);
    /* Unconfirmed acceptance. */
    err = lvmps_recovery_ops_v1()->transfer(e.rec, &tr, &tres, &e.diag);
    m6brec_check(tc, "transfer: unconfirmed -> handover_unconfirmed",
                 err == LV_E_NOT_READY &&
                 m6brec_diag_is(&e.diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_RECOVERY_DETAIL_HANDOVER_UNCONFIRMED),
                 "err=%u detail=%s", (unsigned)err,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    /* Wrong generation. */
    tr.new_control_generation = 1u;
    tr.acceptance_ref = "accept.receipt.1";
    err = lvmps_recovery_ops_v1()->transfer(e.rec, &tr, &tres, &e.diag);
    m6brec_check(tc, "transfer: generation not newer -> handover",
                 err == LV_E_NOT_READY &&
                 m6brec_diag_is(&e.diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_RECOVERY_DETAIL_HANDOVER),
                 "err=%u detail=%s", (unsigned)err,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    tr.new_control_generation = 2u;
    /* Unknown op. */
    subset_ops[0] = in[0].op;
    subset_ops[0].sequence = 999u;
    tr.ops = subset_ops;
    tr.op_count = 1u;
    err = lvmps_recovery_ops_v1()->transfer(e.rec, &tr, &tres, &e.diag);
    m6brec_check(tc, "transfer: unknown op -> handover_unknown_op",
                 err == LV_E_OUT_OF_SCOPE &&
                 m6brec_diag_is(&e.diag, LV_E_OUT_OF_SCOPE,
                                LV_REASON_MISSING_COVERAGE,
                                LVMPS_RECOVERY_DETAIL_HANDOVER_UNKNOWN_OP),
                 "err=%u detail=%s", (unsigned)err,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    /* Explicit subset: only O10 transferred; O11 remains old responsibility. */
    subset_ops[0] = in[0].op;
    err = lvmps_recovery_ops_v1()->transfer(e.rec, &tr, &tres, &e.diag);
    m6brec_check(tc, "transfer: subset transferred=1 remaining=1",
                 err == LV_OK && tres.transferred == 1u &&
                 tres.remaining == 1u && tres.handover_ref != 0u &&
                 tres.ledger_sequence > 0u &&
                 (tres.flags & LV_RECOVERY_TRANSFER_FLAG_ACCEPTED) != 0u &&
                 (tres.flags & LV_RECOVERY_TRANSFER_FLAG_OLD_LOST_WRITE) != 0u,
                 "err=%u tr=%u rem=%u ref=%llu", (unsigned)err,
                 tres.transferred, tres.remaining,
                 (unsigned long long)tres.handover_ref);
    m6brec_check(tc, "transfer: list shows new responsible/handover_ref",
                 lvmps_recovery_ops_v1()->list_pending(e.rec, out, 4u, &count,
                                                       &e.diag) == LV_OK &&
                 count == 2u && strcmp(out[0].responsible, "new.owner") == 0 &&
                 out[0].handover_ref == tres.handover_ref &&
                 strcmp(out[1].responsible, "old.owner") == 0 &&
                 out[1].handover_ref == 0u,
                 "r0=%s r1=%s", out[0].responsible, out[1].responsible);
    /* Whole scope (op_count == 0): transfers the remaining pending item. */
    tr.ops = NULL;
    tr.op_count = 0u;
    tr.acceptance_ref = "accept.receipt.2";
    tr.takeover_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    tr.takeover_evidence.version = 1u;
    tr.takeover_evidence.digest = UINT64_C(0xABC);
    err = lvmps_recovery_ops_v1()->transfer(e.rec, &tr, &tres, &e.diag);
    m6brec_check(tc, "transfer: whole scope transferred=2 remaining=0",
                 err == LV_OK && tres.transferred == 2u &&
                 tres.remaining == 0u && tres.evidence.digest == UINT64_C(0xABC),
                 "err=%u tr=%u rem=%u", (unsigned)err, tres.transferred,
                 tres.remaining);
    /* Re-run: both remain pending (handed over != resolved) => residual=2. */
    err = m6brec_run_r(&e, &req, &rep);
    m6brec_check(tc, "transfer: residual pending, not complete",
                 err == LV_E_NOT_READY &&
                 rep.state == (uint32_t)LV_RECOVERY_INCOMPLETE &&
                 rep.pending == 2u && rep.residual == 2u && rep.confirmed == 0u,
                 "err=%u state=%u p=%u r=%u", (unsigned)err, rep.state,
                 rep.pending, rep.residual);
    /* Reopen: responsibility persists in the journal. */
    m6brec_close_rec(&e);
    if (m6brec_reopen_store(&e, (uint32_t)LV_AT2_MULTI_FILE) &&
        m6brec_open_rec(&e) == LV_OK) {
        m6brec_check(tc, "transfer: reopened ledger keeps responsibility",
                     lvmps_recovery_ops_v1()->list_pending(e.rec, out, 4u,
                                                           &count, &e.diag) ==
                             LV_OK &&
                     count == 2u &&
                     strcmp(out[0].responsible, "new.owner") == 0 &&
                     out[0].handover_ref != 0u &&
                     out[1].handover_ref != 0u,
                     "count=%u r0=%s h0=%llu", count, out[0].responsible,
                     (unsigned long long)out[0].handover_ref);
    } else {
        m6brec_check(tc, "transfer: reopen", 0, "reopen failed");
    }
    m6brec_stop(&e);
    return 1;
}

static int t_reconcile(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_recovery_txn_observation txns[4];
    lv_reconcile_finding findings[4];
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    uint32_t count = 0u;
    lv_err err;
    static const uint8_t ev[4] = {9, 9, 9, 9};
    uint32_t i;

    if (!m6brec_setup(&e, "reconcile", &gen, &hash)) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    for (i = 0u; i < 4u; ++i) {
        memset(&txns[i], 0, sizeof(txns[i]));
        txns[i].struct_size = (uint32_t)sizeof(txns[i]);
        txns[i].op.issuance_domain = M6BREC_REALM;
        txns[i].op.boot_generation = 1u;
        txns[i].op.sequence = 20u + i;
    }
    /* Intent without commit + commit without result + digest mismatch. */
    txns[0].flags = (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_INTENT;
    txns[0].transaction_id = "txn.intent";
    txns[0].intent_ref = "log:intent";
    txns[1].flags = (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_COMMIT;
    txns[1].transaction_id = "txn.commit";
    txns[1].commit_ref = "commit:abc";
    txns[2].flags = (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_INTENT |
                    (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_COMMIT |
                    (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_RESULT;
    txns[2].transaction_id = "txn.mismatch";
    txns[2].write_set_digest = "digest.aa";
    txns[2].actual_digest = "digest.bb";
    txns[3].flags = (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_INTENT |
                    (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_COMMIT |
                    (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_RESULT;
    txns[3].transaction_id = "txn.ok";
    txns[3].write_set_digest = "digest.same";
    txns[3].actual_digest = "digest.same";
    req.txns = txns;
    req.txn_count = 4u;
    err = m6brec_run_r(&e, &req, &rep);
    m6brec_check(tc, "reconcile: 3 findings (intent/commit/mismatch), ISOLATED",
                 err == LV_E_NOT_READY &&
                 m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                LV_REASON_UNKNOWN_OUTCOME,
                                LVMPS_RECOVERY_DETAIL_RECONCILE) &&
                 rep.state == (uint32_t)LV_RECOVERY_ISOLATED &&
                 rep.reconcile_findings == 3u &&
                 rep.reconcile_intent_without_commit == 1u &&
                 rep.reconcile_commit_without_result == 1u &&
                 rep.reconcile_digest_mismatch == 1u &&
                 rep.reconcile_open == 3u,
                 "err=%u state=%u f=%u o=%u detail=%s", (unsigned)err,
                 rep.state, rep.reconcile_findings, rep.reconcile_open,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    m6brec_check(tc, "reconcile: findings order/case/disposition/flags",
                 lvmps_recovery_ops_v1()->list_reconcile(e.rec, findings, 4u,
                                                         &count, &e.diag) ==
                     LV_OK &&
                 count == 3u &&
                 findings[0].case_kind ==
                     (uint32_t)LV_RECONCILE_CASE_INTENT_WITHOUT_COMMIT &&
                 findings[0].disposition ==
                     (uint32_t)LV_RECONCILE_DISPOSITION_VERIFY_TXN &&
                 (findings[0].flags & LV_RECONCILE_FINDING_FLAG_OPEN) != 0u &&
                 findings[1].case_kind ==
                     (uint32_t)LV_RECONCILE_CASE_COMMIT_WITHOUT_RESULT &&
                 findings[1].disposition ==
                     (uint32_t)LV_RECONCILE_DISPOSITION_RECORD_RESULT &&
                 findings[2].case_kind ==
                     (uint32_t)LV_RECONCILE_CASE_DIGEST_MISMATCH &&
                 findings[2].disposition ==
                     (uint32_t)LV_RECONCILE_DISPOSITION_ISOLATE &&
                 (findings[2].flags &
                  LV_RECONCILE_FINDING_FLAG_ISOLATED) != 0u,
                 "count=%u c=%u,%u,%u", count, findings[0].case_kind,
                 findings[1].case_kind, findings[2].case_kind);

    /* Missing reference blocks writes (BLOCKED). */
    memset(&txns[0], 0, sizeof(txns[0]));
    txns[0].struct_size = (uint32_t)sizeof(txns[0]);
    txns[0].op.issuance_domain = M6BREC_REALM;
    txns[0].op.boot_generation = 1u;
    txns[0].op.sequence = 30u;
    txns[0].flags = (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_INTENT |
                    (uint32_t)LV_RECONCILE_OBS_FLAG_REF_MISSING;
    txns[0].transaction_id = "txn.missingref";
    txns[0].affected_scope = "scope.missing";
    req.txns = txns;
    req.txn_count = 1u;
    err = m6brec_run_r(&e, &req, &rep);
    m6brec_check(tc, "reconcile: missing reference -> BLOCK_WRITES/BLOCKED",
                 err == LV_E_NOT_READY &&
                 m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                LV_REASON_UNKNOWN_OUTCOME,
                                LVMPS_RECOVERY_DETAIL_RECONCILE) &&
                 rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
                 rep.reconcile_ref_missing == 1u && rep.reconcile_open == 1u &&
                 lvmps_recovery_ops_v1()->list_reconcile(e.rec, findings, 4u,
                                                         &count, &e.diag) ==
                     LV_OK &&
                 count == 1u &&
                 findings[0].disposition ==
                     (uint32_t)LV_RECONCILE_DISPOSITION_BLOCK_WRITES &&
                 (findings[0].flags &
                  LV_RECONCILE_FINDING_FLAG_BLOCKS_WRITES) != 0u &&
                 strstr(findings[0].next_responsible, "block") != NULL,
                 "err=%u state=%u miss=%u", (unsigned)err, rep.state,
                 rep.reconcile_ref_missing);

    /* Resolved with evidence -> finding reported RESOLVED, COMPLETE, and the
     * last run's findings reload from the journal. */
    txns[0].flags |= (uint32_t)LV_RECONCILE_OBS_FLAG_RESOLVED;
    txns[0].evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    txns[0].evidence.version = 1u;
    txns[0].evidence.digest = UINT64_C(0x42);
    txns[0].evidence.data = ev;
    txns[0].evidence.len = sizeof(ev);
    err = m6brec_run_r(&e, &req, &rep);
    m6brec_check(tc, "reconcile: resolved with evidence -> COMPLETE",
                 err == LV_OK && rep.state == (uint32_t)LV_RECOVERY_COMPLETE &&
                 rep.reconcile_findings == 1u && rep.reconcile_open == 0u &&
                 lvmps_recovery_ops_v1()->list_reconcile(e.rec, findings, 4u,
                                                         &count, &e.diag) ==
                     LV_OK &&
                 count == 1u &&
                 (findings[0].flags &
                  LV_RECONCILE_FINDING_FLAG_RESOLVED) != 0u,
                 "err=%u state=%u open=%u", (unsigned)err, rep.state,
                 rep.reconcile_open);
    m6brec_close_rec(&e);
    if (m6brec_reopen_store(&e, (uint32_t)LV_AT2_MULTI_FILE) &&
        m6brec_open_rec(&e) == LV_OK) {
        m6brec_check(tc, "reconcile: findings reload from journal",
                     lvmps_recovery_ops_v1()->list_reconcile(e.rec, findings,
                                                             4u, &count,
                                                             &e.diag) == LV_OK &&
                     count == 1u &&
                     (findings[0].flags &
                      LV_RECONCILE_FINDING_FLAG_RESOLVED) != 0u,
                     "count=%u", count);
    } else {
        m6brec_check(tc, "reconcile: reopen", 0, "reopen failed");
    }
    /* Invalid observation: RESOLVED without evidence is rejected. */
    txns[0].evidence.kind = (uint32_t)LV_EVIDENCE_NONE;
    txns[0].evidence.digest = 0u;
    txns[0].evidence.data = NULL;
    txns[0].evidence.len = 0u;
    err = m6brec_run_r(&e, &req, &rep);
    m6brec_check(tc, "reconcile: resolved without evidence -> args",
                 err == LV_E_INTERNAL &&
                 m6brec_diag_is(&e.diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_RECOVERY_DETAIL_ARGS),
                 "err=%u detail=%s", (unsigned)err,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    m6brec_stop(&e);
    return 1;
}

int main(void)
{
    m6brec_result tc;
    memset(&tc, 0, sizeof(tc));
    (void)t_skip_backfill(&tc);
    (void)t_probes(&tc);
    (void)t_transfer(&tc);
    (void)t_reconcile(&tc);
    return m6brec_finish(&tc, "m6b_recovery_pending");
}

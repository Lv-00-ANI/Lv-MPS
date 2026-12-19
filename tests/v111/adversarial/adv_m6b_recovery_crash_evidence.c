/* M6b.B recovery adversarial test: crash/reopen continuity and storage fault
 * injection.
 *
 * (1) Two pending operations survive a process reopen (store + recovery
 *     handle closed and reopened over the same /var/tmp root); evidence that
 *     arrives after the crash resolves them without replay; the resolved
 *     ledger persists and a later rerun is idempotent.
 * (2) A real fsync fault injected at the store boundary makes the ledger
 *     append fail; recovery fails closed and NEVER reports COMPLETE; after the
 *     fault is removed a rerun completes.
 */
#include "unit/m6b_recovery_test_util.h"

typedef struct m6brec_adv_probe {
    int calls;
    int resolve;
} m6brec_adv_probe;

static lv_err m6brec_adv_probe_fn(void *ctx, const lv_recovery_probe_request *req,
                                  lv_recovery_probe_result *out)
{
    m6brec_adv_probe *p = (m6brec_adv_probe *)ctx;
    p->calls += 1;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 1u;
    out->evidence.digest = UINT64_C(0x300) + req->op.sequence;
    if (p->resolve == 0) {
        out->outcome = (uint32_t)LV_PROBE_EVIDENCE_UNAVAILABLE;
        return LV_OK;
    }
    if (req->op.sequence == 1u) {
        out->outcome = (uint32_t)LV_PROBE_COMPLETED;
    } else {
        out->outcome = (uint32_t)LV_PROBE_NOT_HAPPENED;
    }
    return LV_OK;
}

static void m6brec_adv_item(lv_pending_item *in, uint64_t seq, const char *disp,
                            const lv_cell_id *task)
{
    memset(in, 0, sizeof(*in));
    in->struct_size = (uint32_t)sizeof(*in);
    in->op.issuance_domain = M6BREC_REALM;
    in->op.boot_generation = 1u;
    in->op.sequence = seq;
    in->task = *task;
    in->execution_generation = 1u;
    in->block_reason = (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
    in->scope = "scope.crash";
    in->resources = "res.one";
    in->target_ref = "res.target";
    in->expected_version = 11u;
    in->disposition_ref = disp;
    in->responsible = "old.owner";
    in->deadline = "retry-after-evidence";
}

static lv_err m6brec_adv_run(m6brec_env *e, lv_recovery_request *req,
                             lv_recovery_report *rep)
{
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    memset(&e->diag, 0, sizeof(e->diag));
    return lvmps_recovery_ops_v1()->run(e->rec, req, rep, &e->diag);
}

static int t_crash_evidence_arrives(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_pending_item in[2];
    lv_pending_item out[3];
    m6brec_adv_probe pctx;
    lv_recovery_probe probe;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    uint32_t count = 0u;
    lv_err err;

    if (!m6brec_start(&e, "advcrash", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash) ||
        !m6brec_put_default_bindings(&e) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 0;
    }
    memset(&pctx, 0, sizeof(pctx));
    memset(&probe, 0, sizeof(probe));
    probe.struct_size = (uint32_t)sizeof(probe);
    probe.provider_id = "adv.probe";
    probe.provider_id_hash = 0x4242u;
    probe.ctx = &pctx;
    probe.probe = m6brec_adv_probe_fn;
    m6brec_adv_item(&in[0], 1u, "disposition:send", &e.domain);
    m6brec_adv_item(&in[1], 2u, "idempotent:dedup-scope-9", &e.domain);
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    req.pending = in;
    req.pending_count = 2u;
    req.probes = &probe;
    req.probe_count = 1u;
    err = m6brec_adv_run(&e, &req, &rep);
    m6brec_check(tc, "adv: evidence unavailable -> pending, not complete",
                 err == LV_E_NOT_READY &&
                 rep.state == (uint32_t)LV_RECOVERY_INCOMPLETE &&
                 rep.pending == 2u && rep.skipped == 0u && rep.confirmed == 0u,
                 "err=%u state=%u p=%u sk=%u", (unsigned)err, rep.state,
                 rep.pending, rep.skipped);
    m6brec_check(tc, "adv: ledger persisted across process reopen (unresolved)",
                 lvmps_recovery_ops_v1()->list_pending(e.rec, out, 3u, &count,
                                                       &e.diag) == LV_OK &&
                 count == 2u && strcmp(out[0].responsible, "old.owner") == 0,
                 "count=%u", count);
    m6brec_close_rec(&e);
    if (!m6brec_reopen_store(&e, (uint32_t)LV_AT2_MULTI_FILE) ||
        m6brec_open_rec(&e) != LV_OK) {
        m6brec_check(tc, "adv: reopen", 0, "reopen failed");
        m6brec_stop(&e);
        return 0;
    }
    m6brec_check(tc, "adv: reopened handle reloads the pending ledger",
                 lvmps_recovery_ops_v1()->list_pending(e.rec, out, 3u, &count,
                                                       &e.diag) == LV_OK &&
                 count == 2u &&
                 out[0].action == (uint32_t)LV_RECOVERY_ACTION_AWAIT_EVIDENCE &&
                 out[1].action == (uint32_t)LV_RECOVERY_ACTION_AWAIT_EVIDENCE,
                 "count=%u a0=%u a1=%u", count, out[0].action, out[1].action);
    /* Evidence becomes available after the crash: O1 completed, O2 not
     * happened. Re-delivering the same pending input is a duplicate, not a
     * conflict. */
    pctx.resolve = 1;
    err = m6brec_adv_run(&e, &req, &rep);
    m6brec_check(tc, "adv: evidence resolves pending -> COMPLETE confirmed=2",
                 err == LV_OK && rep.state == (uint32_t)LV_RECOVERY_COMPLETE &&
                 rep.confirmed == 2u && rep.pending == 0u &&
                 rep.skipped == 0u && rep.residual == 0u,
                 "err=%u state=%u conf=%u p=%u", (unsigned)err, rep.state,
                 rep.confirmed, rep.pending);
    memset(&out, 0, sizeof(out));
    m6brec_check(tc, "adv: resolved items persisted (reopen; actions/resolutions kept)",
                 (m6brec_close_rec(&e), 1) &&
                 m6brec_reopen_store(&e, (uint32_t)LV_AT2_MULTI_FILE) &&
                 m6brec_open_rec(&e) == LV_OK &&
                 lvmps_recovery_ops_v1()->list_pending(e.rec, out, 3u, &count,
                                                       &e.diag) == LV_OK &&
                 count == 2u &&
                 out[0].action == (uint32_t)LV_RECOVERY_ACTION_CONFIRMED &&
                 out[0].resolution == (uint32_t)LV_RESOLUTION_COMMITTED &&
                 out[1].action == (uint32_t)LV_RECOVERY_ACTION_NOT_PERFORMED &&
                 out[1].resolution == (uint32_t)LV_RESOLUTION_UNKNOWN,
                 "count=%u a0=%u r0=%u a1=%u r1=%u", count, out[0].action,
                 out[0].resolution, out[1].action, out[1].resolution);
    /* Rerun after reopen: idempotent COMPLETE, still 2 confirmed. */
    err = m6brec_adv_run(&e, &req, &rep);
    m6brec_check(tc, "adv: idempotent rerun after reopen COMPLETE",
                 err == LV_OK && rep.state == (uint32_t)LV_RECOVERY_COMPLETE &&
                 rep.confirmed == 2u && rep.pending == 0u,
                 "err=%u state=%u conf=%u", (unsigned)err, rep.state,
                 rep.confirmed);
    m6brec_stop(&e);
    return 1;
}

static int t_store_fault_no_false_complete(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_err err;
    int fault_ok = 0;

    if (!m6brec_start(&e, "advfault", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash) ||
        !m6brec_put_default_bindings(&e)) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_close_rec(&e);
    /* Reopen the store with a real fsync fault injected at the store boundary
     * (LVMPS_STORE_FAULT is read once at store open). */
    if (setenv("LVMPS_STORE_FAULT", "fsync_file_fail", 1) != 0) {
        m6brec_stop(&e);
        return 0;
    }
    if (!m6brec_store_open_root(&e, e.root, (uint32_t)LV_AT2_MULTI_FILE, 0u)) {
        unsetenv("LVMPS_STORE_FAULT");
        m6brec_stop(&e);
        return 0;
    }
    if (m6brec_open_rec(&e) != LV_OK) {
        unsetenv("LVMPS_STORE_FAULT");
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    err = m6brec_adv_run(&e, &req, &rep);
    m6brec_check(tc, "adv fault: ledger append fails -> not COMPLETE, not LV_OK",
                 err != LV_OK &&
                 rep.state != (uint32_t)LV_RECOVERY_COMPLETE &&
                 rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
                 (err == LV_E_NOT_READY || err == LV_E_OUT_OF_SCOPE),
                 "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    fault_ok = (rep.state != (uint32_t)LV_RECOVERY_COMPLETE);
    m6brec_close_rec(&e);
    unsetenv("LVMPS_STORE_FAULT");
    /* Remove the fault: reopen and rerun; recovery must now be able to
     * complete (a failed persistence never leaves a permanent COMPLETE claim). */
    if (!m6brec_reopen_store(&e, (uint32_t)LV_AT2_MULTI_FILE) ||
        m6brec_open_rec(&e) != LV_OK) {
        m6brec_check(tc, "adv fault: reopen without fault", 0, "reopen failed");
        m6brec_stop(&e);
        return 0;
    }
    err = m6brec_adv_run(&e, &req, &rep);
    m6brec_check(tc, "adv fault: rerun without fault -> COMPLETE",
                 fault_ok && err == LV_OK &&
                 rep.state == (uint32_t)LV_RECOVERY_COMPLETE,
                 "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    m6brec_stop(&e);
    return 1;
}

int main(void)
{
    m6brec_result tc;
    memset(&tc, 0, sizeof(tc));
    (void)t_crash_evidence_arrives(&tc);
    (void)t_store_fault_no_false_complete(&tc);
    return m6brec_finish(&tc, "m6b_recovery_adversarial");
}

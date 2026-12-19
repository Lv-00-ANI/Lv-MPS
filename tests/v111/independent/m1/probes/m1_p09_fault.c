/* M1-P09 fault facts (kernel-generated, append-only, non-deletable), default
 * disposition and UNKNOWN outcome handling. Real public ABI only.
 */
#include "m1_fixture.h"
#include "m1_helpers.h"
#include "m1_probe_common.h"

#include <stdio.h>
#include <string.h>

static void fill_versions(lv_gate_request *req, const m1_bound_task *bt) {
    req->versions.view_epoch = bt->binding.view_epoch;
    req->versions.service_gen = 1u;
    req->versions.binding_gen = bt->auth.binding_gen;
    req->versions.task_gen = bt->auth.task_gen;
    req->versions.type_version = 1u;
    req->versions.auth_version = bt->auth.auth_version;
    req->versions.constraint_version = bt->binding.constraint_version;
    req->versions.disposal_version = 0u;
}

static int reject_missing_key(m1_fixture *fx, m1_bound_task *bt, uint32_t tag,
                              lv_handle target, lv_diag *diag, int *out_unrecorded) {
    m1_target_obs tobs;
    lv_gate_request req;
    lv_finish_report rep;
    memset(&tobs, 0, sizeof(tobs));
    memset(&rep, 0, sizeof(rep));
    lv_err e = m1_fx_request(fx, bt->task, target, tag, LV_EFFECT_NONE, 0u, &req, diag);
    if (e == LV_OK) fill_versions(&req, bt);
    if (e != LV_OK) return 0;
    e = lvmps_gate_invoke(fx->gate, &req, m1_target_count, &tobs, &rep, diag);
    if (out_unrecorded != NULL) *out_unrecorded = (diag->flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0u;
    return e == LV_E_UNJUDGED && tobs.calls == 0 && rep.outcome == LV_FINISH_NOT_PERFORMED;
}

int main(void) {
    m1_ctx tc;
    m1_fixture fx;
    lv_diag diag;
    lv_err err;
    m1_init(&tc, "M1-P09", "real-abi");
    lvmps_diag_clear(&diag);

    err = m1_fx_start(&fx, m1_plugin_dir(), &diag);
    m1_check(&tc, "fixture_start", err == LV_OK && fx.faults != NULL,
             "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    m1_user_pair pair;
    err = m1_setup_user_pair(&fx, 0x2700u, 0x2700u, "p09", m1_check_legal, NULL, &pair, &diag);
    m1_check(&tc, "user_pair_registers", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    /* Task A: allow view covers only 0x2799, so 0x2700 is a missing key. */
    lv_allow_entry other = m1_allow(LV_EFFECT_NONE, 0x2799u, 0u);
    m1_bound_task bt;
    err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 4u, &other, 1u, 1u, 1u, &bt, &diag);
    m1_check(&tc, "task_bound", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    /* --- A: rejection writes a kernel BLOCKED fault fact ------------------ */
    uint32_t f0 = 0u;
    (void)lvmps_fault_count(fx.faults, &f0);
    {
        m1_target_obs tobs;
        lv_gate_request req;
        lv_finish_report rep;
        lv_handle target;
        memset(&tobs, 0, sizeof(tobs));
        memset(&rep, 0, sizeof(rep));
        lv_err e = m1_fx_issue_target(&fx, bt.task, 0x2700u, LV_MODE_RESTRICTED, &target, &diag);
        if (e == LV_OK) e = m1_fx_request(&fx, bt.task, target, 0x2700u, LV_EFFECT_NONE, 0u, &req, &diag);
        if (e == LV_OK) fill_versions(&req, &bt);
        if (e == LV_OK) e = lvmps_gate_invoke(fx.gate, &req, m1_target_count, &tobs, &rep, &diag);
        uint32_t f1 = 0u;
        lv_fault_record fr;
        memset(&fr, 0, sizeof(fr));
        (void)lvmps_fault_count(fx.faults, &f1);
        lv_err fg = f1 > 0u ? lvmps_fault_get(fx.faults, f1 - 1u, &fr) : LV_E_OUT_OF_SCOPE;
        lv_fault_record *last = &fr;
        m1_check(&tc, "rejection_records_blocked_fault_fact",
                 e == LV_E_UNJUDGED && fg == LV_OK && f1 == f0 + 1u &&
                 last->fault_id != 0u &&
                 last->boot_generation == lvmps_boot_generation() &&
                 last->phase == LV_FAULT_PHASE_BLOCKED &&
                 last->mode == LV_MODE_RESTRICTED &&
                 last->subject.realm == bt.task.realm &&
                 last->subject.instance == bt.task.instance &&
                 last->subject.generation == bt.task.generation &&
                 last->op.issuance_domain == req.op.issuance_domain &&
                 last->op.sequence == req.op.sequence &&
                 last->reason == LV_REASON_MISSING_COVERAGE &&
                 last->default_disposition != 0u &&
                 last->actual_disposition != 0u &&
                 last->fallback_used == 0u &&
                 last->disposition_plugin_ref == 0u &&
                 last->disposition_plugin_version == 0u &&
                 last->occurred_at.boot_generation == lvmps_boot_generation() &&
                 last->evidence.len <= LVMPS_FAULT_EVIDENCE_MAX,
                 "err=%s count=%u->%u phase=%u mode=%u reason=%s default=%u actual=%u fallback=%u plugin_ref=%llu",
                 lvmps_err_name(e), f0, f1, last->phase, last->mode,
                 lvmps_reason_name((lv_reason)last->reason),
                 last->default_disposition, last->actual_disposition,
                 last->fallback_used, (unsigned long long)last->disposition_plugin_ref);
    }

    /* --- B: append-only: old fact unchanged after more appends ------------ */
    {
        lv_fault_record r0_before, r0_after;
        uint32_t n0 = 0u, n_before = 0u, n_after = 0u;
        memset(&r0_before, 0, sizeof(r0_before));
        memset(&r0_after, 0, sizeof(r0_after));
        (void)lvmps_fault_count(fx.faults, &n_before);
        lv_err g0 = lvmps_fault_get(fx.faults, 0u, &r0_before);
        lv_handle reuse;
        if (m1_fx_issue_target(&fx, bt.task, 0x2700u, LV_MODE_RESTRICTED, &reuse, &diag) != LV_OK) {
            m1_check(&tc, "reuse_target_handle", 0, "issue failed");
            return m1_finish(&tc);
        }
        for (int i = 0; i < 4; i++) {
            (void)reject_missing_key(&fx, &bt, 0x2700u, reuse, &diag, NULL);
        }
        (void)lvmps_fault_count(fx.faults, &n_after);
        lv_err g1 = lvmps_fault_get(fx.faults, 0u, &r0_after);
        n0 = n_after;
        m1_check(&tc, "fault_log_append_only_old_fact_intact",
                 g0 == LV_OK && g1 == LV_OK && n_after == n_before + 4u &&
                 memcmp(&r0_before, &r0_after, sizeof(r0_before)) == 0,
                 "before=%u after=%u old_unchanged=%d", n_before, n_after,
                 memcmp(&r0_before, &r0_after, sizeof(r0_before)) == 0);
        /* out-of-range get and unknown id find are named failures */
        lv_fault_record tmp;
        lv_err eo = lvmps_fault_get(fx.faults, n0 + 100u, &tmp);
        lv_err ef = lvmps_fault_find(fx.faults, 0xDEADBEEFull, &tmp);
        m1_check(&tc, "fault_get_find_missing_named",
                 eo == LV_E_OUT_OF_SCOPE && ef == LV_E_STALE_HANDLE,
                 "get=%s find=%s", lvmps_err_name(eo), lvmps_err_name(ef));
    }

    /* --- C: UNKNOWN outcome appends an UNKNOWN-phase fact and releases ---- */
    {
        lv_allow_entry al = m1_allow(LV_EFFECT_NONE, 0x2700u, 0u);
        m1_bound_task ut;
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, &al, 1u, 1u, 1u, &ut, &diag);
        m1_target_obs tobs;
        lv_gate_request req;
        lv_finish_report rep;
        lv_handle target;
        lv_fault_record fr;
        uint32_t fb = 0u, fa = 0u;
        memset(&tobs, 0, sizeof(tobs));
        tobs.outcome = LV_FINISH_UNKNOWN;
        tobs.outcome_override = 1;
        tobs.ret_status = LV_OK;
        memset(&rep, 0, sizeof(rep));
        (void)lvmps_fault_count(fx.faults, &fb);
        lv_err e = m1_fx_issue_target(&fx, ut.task, 0x2700u, LV_MODE_RESTRICTED, &target, &diag);
        if (e == LV_OK) e = m1_fx_request(&fx, ut.task, target, 0x2700u, LV_EFFECT_NONE, 0u, &req, &diag);
        if (e == LV_OK) fill_versions(&req, &ut);
        if (e == LV_OK) e = lvmps_gate_invoke(fx.gate, &req, m1_target_count, &tobs, &rep, &diag);
        (void)lvmps_fault_count(fx.faults, &fa);
        memset(&fr, 0, sizeof(fr));
        if (fa > 0u) (void)lvmps_fault_get(fx.faults, fa - 1u, &fr);
        lv_gate_stats st;
        memset(&st, 0, sizeof(st));
        (void)lvmps_gate_stats(fx.gate, &st);
        m1_check(&tc, "unknown_outcome_fact_not_completion",
                 e == LV_OK && tobs.calls == 1 && rep.outcome == LV_FINISH_UNKNOWN &&
                 fa == fb + 1u && fr.phase == LV_FAULT_PHASE_UNKNOWN &&
                 fr.subject.instance == ut.task.instance &&
                 fr.mode == LV_MODE_RESTRICTED &&
                 st.in_flight == 0u && st.reserved_units == 0u,
                 "err=%s calls=%d outcome=%u phase=%u count=%u->%u in_flight=%llu reserved=%llu",
                 lvmps_err_name(e), tobs.calls, rep.outcome, fr.phase, fb, fa,
                 (unsigned long long)st.in_flight, (unsigned long long)st.reserved_units);
    }

    /* --- D: phase vocabulary and evidence bounds via direct emit ---------- */
    {
        uint8_t ev[8] = {1, 2, 3, 4, 5, 6, 7, 8};
        lv_fault_record r;
        memset(&r, 0, sizeof(r));
        r.subject = bt.task;
        r.op.issuance_domain = 1u; r.op.boot_generation = lvmps_boot_generation(); r.op.sequence = 1u;
        r.mode = LV_MODE_RESTRICTED;
        r.phase = LV_FAULT_PHASE_EFFECTIVE;
        r.reason = LV_REASON_OUT_OF_SCOPE;
        r.default_disposition = LV_FAULT_DISPOSITION_TERMINATE;
        r.actual_disposition = LV_FAULT_DISPOSITION_REPORT;
        r.evidence.kind = LV_EVIDENCE_VERDICT;
        r.evidence.version = 1u;
        r.evidence.data = ev;
        r.evidence.len = sizeof(ev);
        r.evidence.digest = lvmps_fnv1a64(ev, sizeof(ev));
        lv_err e1 = lvmps_fault_emit(fx.faults, &r, &diag);
        uint64_t id1 = r.fault_id;
        lv_fault_record g1;
        memset(&g1, 0, sizeof(g1));
        lv_err eg1 = id1 != 0u ? lvmps_fault_find(fx.faults, id1, &g1) : LV_E_STALE_HANDLE;

        memset(&r, 0, sizeof(r));
        r.subject = bt.task;
        r.mode = LV_MODE_RESTRICTED;
        r.phase = LV_FAULT_PHASE_BYPASS;
        r.reason = LV_REASON_OUT_OF_SCOPE;
        r.default_disposition = LV_FAULT_DISPOSITION_TERMINATE;
        r.actual_disposition = LV_FAULT_DISPOSITION_REPORT;
        lv_err e2 = lvmps_fault_emit(fx.faults, &r, &diag);
        uint64_t id2 = r.fault_id;
        lv_fault_record g2;
        memset(&g2, 0, sizeof(g2));
        lv_err eg2 = id2 != 0u ? lvmps_fault_find(fx.faults, id2, &g2) : LV_E_STALE_HANDLE;

        /* oversized evidence rejected without appending */
        uint8_t big[LVMPS_FAULT_EVIDENCE_MAX + 8u];
        memset(big, 0xAB, sizeof(big));
        uint32_t cb = 0u, ca = 0u;
        (void)lvmps_fault_count(fx.faults, &cb);
        lv_fault_record bad;
        memset(&bad, 0, sizeof(bad));
        bad.subject = bt.task;
        bad.mode = LV_MODE_RESTRICTED;
        bad.phase = LV_FAULT_PHASE_BLOCKED;
        bad.reason = LV_REASON_INTERNAL;
        bad.default_disposition = LV_FAULT_DISPOSITION_BLOCK;
        bad.actual_disposition = LV_FAULT_DISPOSITION_BLOCK;
        bad.evidence.data = big;
        bad.evidence.len = sizeof(big);
        lv_err e3 = lvmps_fault_emit(fx.faults, &bad, &diag);
        lv_err e4;
        {
            lv_fault_record bad2;
            memset(&bad2, 0, sizeof(bad2));
            bad2.subject = bt.task;
            bad2.mode = LV_MODE_RESTRICTED;
            bad2.phase = 99u;
            bad2.reason = LV_REASON_INTERNAL;
            bad2.default_disposition = LV_FAULT_DISPOSITION_BLOCK;
            bad2.actual_disposition = LV_FAULT_DISPOSITION_BLOCK;
            e4 = lvmps_fault_emit(fx.faults, &bad2, &diag);
        }
        (void)lvmps_fault_count(fx.faults, &ca);
        m1_check(&tc, "phase_vocabulary_preserved_and_bad_emit_rejected",
                 e1 == LV_OK && eg1 == LV_OK && g1.phase == LV_FAULT_PHASE_EFFECTIVE &&
                 g1.evidence.len == sizeof(ev) && g1.evidence.digest == lvmps_fnv1a64(ev, sizeof(ev)) &&
                 e2 == LV_OK && eg2 == LV_OK && g2.phase == LV_FAULT_PHASE_BYPASS &&
                 e3 == LV_E_INTERNAL && e4 == LV_E_INTERNAL && ca == cb,
                 "effective=%s bypass=%s oversized=%s badphase=%s count=%u->%u",
                 lvmps_err_name(e1), lvmps_err_name(e2), lvmps_err_name(e3),
                 lvmps_err_name(e4), cb, ca);
    }

    /* --- E: fault log full -> rejections still fail closed + unrecorded --- */
    {
        lv_fault_record r0_before, r0_after;
        memset(&r0_before, 0, sizeof(r0_before));
        memset(&r0_after, 0, sizeof(r0_after));
        (void)lvmps_fault_get(fx.faults, 0u, &r0_before);
        int unrecorded = 0;
        int all_rejected = 1;
        int attempts = 0;
        int first_unrecorded_at = -1;
        lv_handle reuse;
        if (m1_fx_issue_target(&fx, bt.task, 0x2700u, LV_MODE_RESTRICTED, &reuse, &diag) != LV_OK) {
            m1_check(&tc, "fault_log_full_fails_closed_and_reports_unrecorded", 0, "issue failed");
            return m1_finish(&tc);
        }
        lv_gate_stats st;
        memset(&st, 0, sizeof(st));
        (void)lvmps_gate_stats(fx.gate, &st);
        uint64_t fail_before = st.fault_emit_failures;
        for (attempts = 0; attempts < 300; attempts++) {
            lv_diag d;
            int unrec = 0;
            lvmps_diag_clear(&d);
            if (!reject_missing_key(&fx, &bt, 0x2700u, reuse, &d, &unrec)) {
                all_rejected = 0;
                break;
            }
            if (unrec && first_unrecorded_at < 0) {
                first_unrecorded_at = attempts;
                unrecorded = 1;
            }
            if (unrecorded && attempts >= first_unrecorded_at + 10) break;
        }
        (void)lvmps_gate_stats(fx.gate, &st);
        uint32_t fc = 0u;
        (void)lvmps_fault_count(fx.faults, &fc);
        (void)lvmps_fault_get(fx.faults, 0u, &r0_after);
        m1_check(&tc, "fault_log_full_fails_closed_and_reports_unrecorded",
                 all_rejected && unrecorded && fc <= 128u &&
                 st.fault_emit_failures > fail_before &&
                 memcmp(&r0_before, &r0_after, sizeof(r0_before)) == 0,
                 "attempts=%d all_rejected=%d unrecorded_at=%d count=%u emit_failures=%llu->%llu old_intact=%d",
                 attempts, all_rejected, first_unrecorded_at, fc,
                 (unsigned long long)fail_before,
                 (unsigned long long)st.fault_emit_failures,
                 memcmp(&r0_before, &r0_after, sizeof(r0_before)) == 0);
    }

    return m1_finish(&tc);
}
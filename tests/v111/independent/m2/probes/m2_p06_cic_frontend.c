/* M2-P06 CIC IND/CONSTRUCT/CASE/FIX、规范编码、三态与预算 (EU7; MPS-41/42/43).
 *
 * Independent public-ABI probe (V lane, task-30). Oracle: O7, D13 5.4/7.2/7.3/
 * 7.7, T5 MPS-41/42/43, frozen M2 public headers (kernel/cic.h) and the
 * lvcic-model v1 canonical format. Drives the real judge bound to the real
 * kplug.decider_cic through public lvmps_judge_decide (TYPE kind).
 */
#include "m2_helpers.h"
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/plugin.h>

#include <stdio.h>
#include <string.h>

static m2_fixture g_fx;

typedef struct p06_res {
    lv_err err;
    lv_tri verdict;
    lv_err vstatus;
    lv_reason reason;
    uint32_t budget_kind;
    const char *detail;
    const char *evidence_kind;
    uint32_t evidence_version;
    size_t evidence_len;
    uint64_t evidence_digest;
} p06_res;

static p06_res decide(const uint8_t *model, size_t len, uint64_t steps,
                      uint64_t bytes, uint32_t depth) {
    lv_judge_request req;
    lv_verdict v;
    lv_diag diag;
    p06_res r;
    memset(&r, 0, sizeof(r));
    memset(&req, 0, sizeof(req));
    memset(&v, 0, sizeof(v));
    lvmps_diag_clear(&diag);
    req.judge_kind = LV_JUDGE_TYPE;
    req.view_codec = LVMPS_TYPE_MODEL_VIEW_CODEC_V1;
    req.view.ptr = model;
    req.view.len = len;
    req.facts_codec = 0u;
    req.facts.ptr = NULL;
    req.facts.len = 0u;
    req.mode = LV_MODE_RESTRICTED;
    req.budget.steps = steps;
    req.budget.bytes = bytes;
    req.budget.depth = depth;
    req.budget.flags = 0u;
    r.err = lvmps_judge_decide(g_fx.judge, &req, &v, &diag);
    r.verdict = v.verdict;
    r.vstatus = v.status;
    r.reason = v.reason != LV_REASON_NONE ? v.reason : diag.reason;
    r.budget_kind = v.diag.budget_kind != 0u ? v.diag.budget_kind : diag.budget_kind;
    r.detail = v.diag.detail != NULL ? v.diag.detail : diag.detail;
    r.evidence_version = v.evidence.version;
    r.evidence_len = v.evidence.len;
    r.evidence_digest = v.evidence.digest;
    r.evidence_kind = v.evidence.kind == LV_EVIDENCE_CIC ? "cic" :
                      v.evidence.kind == LV_EVIDENCE_NONE ? "none" : "other";
    return r;
}

static int not_legal(const p06_res *r) {
    return r->verdict != LV_TRI_LEGAL && r->vstatus != LV_E_CONSTRAINT_CHANGED;
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_err err;
    uint8_t model[16384];
    size_t mlen;
    p06_res r;
    m2_init(&ctx, "M2-P06", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);
    /* Standalone public kernel-ABI path: no boot, load the real decider plugin
     * directly, then drive it through the fixed-point judge (TYPE kind). */
    err = m2_fx_prepare(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "host_objects_prepared_without_boot", err == LV_OK,
             "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);
    {
        char path[1024];
        lv_plugin_load_spec spec;
        lv_plugin_load_record rec;
        void *sym = NULL;
        (void)snprintf(path, sizeof(path), "%s/kplug_decider_cic.so", m2_plugin_dir());
        memset(&spec, 0, sizeof(spec));
        spec.expected_id = "kplug.decider_cic";
        spec.expected_id_hash = lvmps_fnv1a64("kplug.decider_cic", strlen("kplug.decider_cic"));
        spec.expected_version = 0u; /* descriptor validated by the loader; version pinned by M2 evidence checks */
        spec.role = LV_PLUGIN_ROLE_KERNEL;
        spec.cell_max_inflight = 1u;
        memset(&rec, 0, sizeof(rec));
        err = lvmps_plugin_loader_load(g_fx.loader, path, &spec, &rec, &diag);
        m2_check(&ctx, "decider_cic_loaded_directly_via_public_kernel_loader",
                 err == LV_OK && rec.state == LV_PLUGIN_ACTIVE,
                 "err=%u (%s) state=%u reason=%d", err, lvmps_err_name(err),
                 rec.state, (int)diag.reason);
        if (err != LV_OK) return m2_finish(&ctx);
        err = lvmps_plugin_loader_resolve(g_fx.loader, rec.load_id,
                                          "lvmps_decider_cic_v1", &sym);
        m2_check(&ctx, "m1_decider_symbol_resolved_nonnull",
                 err == LV_OK && sym != NULL &&
                 ((const lv_decider *(*)(void))sym)() != NULL,
                 "err=%u sym=%p", err, sym);
        if (err != LV_OK || sym == NULL) return m2_finish(&ctx);
    }

    /* --- M1 canonical sample compatibility --- */
    mlen = m2_model_minimal(model, sizeof(model), "m2v.p06.scope", "abstraction", "residual");
    m2_check(&ctx, "encoder_minimal_model_built", mlen > 0u, "len=%zu", mlen);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "m1_minimal_model_legal_with_cic_evidence_v2",
             r.err == LV_OK && r.verdict == LV_TRI_LEGAL && r.vstatus == LV_OK &&
             r.reason == LV_REASON_NONE && r.evidence_kind != NULL &&
             strcmp(r.evidence_kind, "cic") == 0 &&
             r.evidence_version == LVMPS_CIC_EVIDENCE_VERSION &&
             r.evidence_len == mlen && r.evidence_digest == lvmps_fnv1a64(model, mlen),
             "err=%u (%s) verdict=%d status=%u reason=%d ev_kind=%s ev_v=%u ev_len=%zu/%zu digest_ok=%d",
             r.err, lvmps_err_name(r.err), (int)r.verdict, r.vstatus, (int)r.reason,
             r.evidence_kind ? r.evidence_kind : "(null)", r.evidence_version,
             r.evidence_len, mlen,
             r.evidence_digest == lvmps_fnv1a64(model, mlen));

    /* --- illegal proof obligation -> PROBLEM (not pass, not error) --- */
    mlen = m2_model_bad_obligation(model, sizeof(model), "m2v.p06.bad", "abstraction", "residual");
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "ill_typed_obligation_problem_type_mismatch",
             r.err == LV_OK && r.verdict == LV_TRI_PROBLEM && r.vstatus == LV_OK &&
             r.reason == LV_REASON_TYPE_MISMATCH &&
             r.evidence_version == LVMPS_CIC_EVIDENCE_VERSION,
             "err=%u (%s) verdict=%d status=%u reason=%d ev_v=%u",
             r.err, lvmps_err_name(r.err), (int)r.verdict, r.vstatus,
             (int)r.reason, r.evidence_version);

    /* --- budget categories: steps, bytes, depth --- */
    mlen = m2_model_bad_obligation(model, sizeof(model), "m2v.p06.budget",
                                   "abstraction", "residual");
    r = decide(model, mlen, 1u, LVMPS_TYPE_MODEL_BUDGET_BYTES, 128u);
    m2_check(&ctx, "steps_budget_exhausted_undecidable_steps",
             r.err == LV_OK && r.verdict == LV_TRI_UNDECIDABLE &&
             r.reason == LV_REASON_BUDGET_EXHAUSTED && r.budget_kind == LV_BUDGET_STEPS,
             "err=%u verdict=%d reason=%d budget_kind=%u", r.err, (int)r.verdict,
             (int)r.reason, r.budget_kind);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS, 64u, 128u);
    m2_check(&ctx, "bytes_budget_exhausted_undecidable_bytes",
             r.err == LV_OK && r.verdict == LV_TRI_UNDECIDABLE &&
             r.reason == LV_REASON_BUDGET_EXHAUSTED && r.budget_kind == LV_BUDGET_BYTES,
             "err=%u verdict=%d reason=%d budget_kind=%u", r.err, (int)r.verdict,
             (int)r.reason, r.budget_kind);
    mlen = m2_model_deep(model, sizeof(model), "m2v.p06.deep", "abstraction", "residual", 200u);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "deep_model_depth_budget_undecidable_depth",
             r.err == LV_OK && r.verdict == LV_TRI_UNDECIDABLE &&
             r.reason == LV_REASON_DEPTH_EXCEEDED && r.budget_kind == LV_BUDGET_DEPTH,
             "err=%u verdict=%d reason=%d budget_kind=%u len=%zu",
             r.err, (int)r.verdict, (int)r.reason, r.budget_kind, mlen);
    /* zero budget -> undecidable, never pass */
    mlen = m2_model_minimal(model, sizeof(model), "m2v.p06.zero", "abstraction", "residual");
    r = decide(model, mlen, 0u, 0u, 0u);
    m2_check(&ctx, "zero_budget_undecidable_never_legal",
             r.err != LV_OK || r.verdict == LV_TRI_UNDECIDABLE,
             "err=%u verdict=%d reason=%d", r.err, (int)r.verdict, (int)r.reason);

    /* --- empty model: UNDECIDABLE/MISSING_COVERAGE, never LEGAL --- */
    mlen = m2_model_empty(model, sizeof(model), "m2v.p06.empty", "abstraction", "residual");
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "empty_model_undecidable_missing_coverage_never_legal",
             not_legal(&r) && r.reason == LV_REASON_MISSING_COVERAGE,
             "err=%u verdict=%d status=%u reason=%d", r.err, (int)r.verdict,
             r.vstatus, (int)r.reason);

    /* --- malformed encodings: never LEGAL --- */
    mlen = m2_model_minimal(model, sizeof(model), "m2v.p06.mal", "abstraction", "residual");
    {
        uint8_t bad[4096];
        size_t blen;
        blen = m2_model_bad_magic(bad, sizeof(bad), model, mlen);
        r = decide(bad, blen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                   LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
        m2_check(&ctx, "bad_magic_rejected_never_legal",
                 not_legal(&r) && r.err != LV_OK,
                 "err=%u (%s) verdict=%d status=%u reason=%d", r.err,
                 lvmps_err_name(r.err), (int)r.verdict, r.vstatus, (int)r.reason);
        blen = m2_model_trailing(bad, sizeof(bad), model, mlen);
        r = decide(bad, blen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                   LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
        m2_check(&ctx, "trailing_bytes_rejected_never_legal",
                 not_legal(&r) && r.err != LV_OK,
                 "err=%u (%s) verdict=%d status=%u reason=%d", r.err,
                 lvmps_err_name(r.err), (int)r.verdict, r.vstatus, (int)r.reason);
        /* truncated canonical model */
        r = decide(model, mlen - 1u, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                   LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
        m2_check(&ctx, "truncated_model_rejected_never_legal",
                 not_legal(&r) && r.err != LV_OK,
                 "err=%u (%s) verdict=%d status=%u reason=%d", r.err,
                 lvmps_err_name(r.err), (int)r.verdict, r.vstatus, (int)r.reason);
        /* view larger than limit */
        r = decide(model, 20000u, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                   LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
        m2_check(&ctx, "oversized_view_rejected_never_legal",
                 not_legal(&r), "err=%u (%s) verdict=%d status=%u",
                 r.err, lvmps_err_name(r.err), (int)r.verdict, r.vstatus);
    }

    /* --- IND / CONSTRUCT / CASE: validated Nat recipe (O | S Nat; O:Nat, S O:Nat, Case O : App(motive,O)) --- */
    mlen = m2_model_nat_legal(model, sizeof(model), "m2v.p06.nat", "inductive Nat",
                              "arithmetic not modeled");
    m2_check(&ctx, "encoder_nat_inductive_case_model_built", mlen > 0u, "len=%zu", mlen);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "ind_construct_case_nat_legal",
             r.err == LV_OK && r.verdict == LV_TRI_LEGAL && r.vstatus == LV_OK &&
             r.reason == LV_REASON_NONE &&
             r.evidence_version == LVMPS_CIC_EVIDENCE_VERSION &&
             r.evidence_len == mlen && r.evidence_digest == lvmps_fnv1a64(model, mlen),
             "err=%u (%s) verdict=%d status=%u reason=%d ev_v=%u detail=%s",
             r.err, lvmps_err_name(r.err), (int)r.verdict, r.vstatus,
             (int)r.reason, r.evidence_version, r.detail ? r.detail : "(null)");

    /* --- wrong proof (Sort0 : Nat) -> PROBLEM/TYPE_MISMATCH --- */
    mlen = m2_model_nat_wrong_proof(model, sizeof(model), "m2v.p06.wrongproof",
                                    "inductive Nat", "arithmetic not modeled");
    m2_check(&ctx, "encoder_nat_wrong_proof_model_built", mlen > 0u, "len=%zu", mlen);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "wrong_proof_problem_type_mismatch_never_legal",
             r.err == LV_OK && r.verdict == LV_TRI_PROBLEM &&
             r.vstatus == LV_OK && r.reason == LV_REASON_TYPE_MISMATCH,
             "err=%u (%s) verdict=%d status=%u reason=%d detail=%s",
             r.err, lvmps_err_name(r.err), (int)r.verdict, r.vstatus,
             (int)r.reason, r.detail ? r.detail : "(null)");

    /* --- out-of-range constructor index (a=2) -> PROBLEM/TYPE_MISMATCH --- */
    mlen = m2_model_nat_bad_ctor_index(model, sizeof(model), "m2v.p06.badctor",
                                       "inductive Nat", "arithmetic not modeled");
    m2_check(&ctx, "encoder_nat_bad_ctor_index_model_built", mlen > 0u, "len=%zu", mlen);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "constructor_index_out_of_range_problem_type_mismatch",
             r.err == LV_OK && r.verdict == LV_TRI_PROBLEM &&
             r.vstatus == LV_OK && r.reason == LV_REASON_TYPE_MISMATCH,
             "err=%u (%s) verdict=%d status=%u reason=%d detail=%s",
             r.err, lvmps_err_name(r.err), (int)r.verdict, r.vstatus,
             (int)r.reason, r.detail ? r.detail : "(null)");

    /* --- CASE with missing branch (only O branch) -> PROBLEM/TYPE_MISMATCH --- */
    mlen = m2_model_nat_bad_case_branches(model, sizeof(model), "m2v.p06.badcase",
                                          "inductive Nat", "arithmetic not modeled");
    m2_check(&ctx, "encoder_nat_bad_case_branches_model_built", mlen > 0u, "len=%zu", mlen);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "case_wrong_branch_count_problem_type_mismatch",
             r.err == LV_OK && r.verdict == LV_TRI_PROBLEM &&
             r.vstatus == LV_OK && r.reason == LV_REASON_TYPE_MISMATCH,
             "err=%u (%s) verdict=%d status=%u reason=%d detail=%s",
             r.err, lvmps_err_name(r.err), (int)r.verdict, r.vstatus,
             (int)r.reason, r.detail ? r.detail : "(null)");

    /* --- negative positivity -> PROBLEM/TYPE_MISMATCH, never LEGAL --- */
    mlen = m2_model_nat_bad_positivity(model, sizeof(model), "m2v.p06.negpos",
                                       "inductive Nat", "arithmetic not modeled");
    m2_check(&ctx, "encoder_nat_bad_positivity_model_built", mlen > 0u, "len=%zu", mlen);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "negative_positivity_problem_type_mismatch_never_legal",
             r.err == LV_OK && r.verdict == LV_TRI_PROBLEM &&
             r.vstatus == LV_OK && r.reason == LV_REASON_TYPE_MISMATCH,
             "err=%u (%s) verdict=%d status=%u reason=%d detail=%s",
             r.err, lvmps_err_name(r.err), (int)r.verdict, r.vstatus,
             (int)r.reason, r.detail ? r.detail : "(null)");

    /* --- indexed positivity boundary -> UNDECIDABLE/MISSING_COVERAGE + detail --- */
    mlen = m2_model_nat_indexed_boundary(model, sizeof(model), "m2v.p06.indexed",
                                         "indexed family boundary", "indices not modeled");
    m2_check(&ctx, "encoder_nat_indexed_boundary_model_built", mlen > 0u, "len=%zu", mlen);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "indexed_positivity_boundary_undecidable_missing_coverage",
             r.err == LV_OK && r.verdict == LV_TRI_UNDECIDABLE &&
             r.reason == LV_REASON_MISSING_COVERAGE &&
             r.detail != NULL && strcmp(r.detail, LVMPS_CIC_DETAIL_INDEXED_POSITIVITY) == 0,
             "err=%u (%s) verdict=%d status=%u reason=%d detail=%s",
             r.err, lvmps_err_name(r.err), (int)r.verdict, r.vstatus,
             (int)r.reason, r.detail ? r.detail : "(null)");

    /* --- nested inductive boundary -> UNDECIDABLE/MISSING_COVERAGE + detail --- */
    mlen = m2_model_nat_nested_boundary(model, sizeof(model), "m2v.p06.nested",
                                        "nested inductive boundary", "nesting not modeled");
    m2_check(&ctx, "encoder_nat_nested_boundary_model_built", mlen > 0u, "len=%zu", mlen);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "nested_positivity_boundary_undecidable_missing_coverage",
             r.err == LV_OK && r.verdict == LV_TRI_UNDECIDABLE &&
             r.reason == LV_REASON_MISSING_COVERAGE &&
             r.detail != NULL && strcmp(r.detail, LVMPS_CIC_DETAIL_NESTED_POSITIVITY) == 0,
             "err=%u (%s) verdict=%d status=%u reason=%d detail=%s",
             r.err, lvmps_err_name(r.err), (int)r.verdict, r.vstatus,
             (int)r.reason, r.detail ? r.detail : "(null)");

    /* --- FIX boundary -> UNDECIDABLE/MISSING_COVERAGE + cic.fix_wellfounded --- */
    mlen = m2_model_fix_boundary(model, sizeof(model), "m2v.p06.fix",
                                 "fix boundary", "well-founded recursion not modeled");
    m2_check(&ctx, "encoder_fix_boundary_model_built", mlen > 0u, "len=%zu", mlen);
    r = decide(model, mlen, LVMPS_TYPE_MODEL_BUDGET_STEPS,
               LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH);
    m2_check(&ctx, "fix_boundary_undecidable_missing_coverage_detail",
             r.err == LV_OK && r.verdict == LV_TRI_UNDECIDABLE &&
             r.reason == LV_REASON_MISSING_COVERAGE &&
             r.detail != NULL && strcmp(r.detail, LVMPS_CIC_DETAIL_FIX_WELLFOUNDED) == 0,
             "err=%u (%s) verdict=%d reason=%d detail=%s",
             r.err, lvmps_err_name(r.err), (int)r.verdict, (int)r.reason,
             r.detail ? r.detail : "(null)");

    return m2_finish(&ctx);
}

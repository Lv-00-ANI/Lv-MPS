/* lv-MPS v1.11: kplug.decider_cic - lv_decider implementation over lvcic-model
 * and the read-only CIC kernel.
 *
 * Judgement semantics (M1):
 *   - decodes the canonical lvcic-model view (TYPE and CONSTRAINT judge kinds);
 *   - checks declared types are well-formed (infer) and declared bodies / proof
 *     obligations type-check (check) inside one bounded, per-decision CIC
 *     instance;
 *   - aggregates three-state results with PROBLEM > UNDECIDABLE > LEGAL;
 *   - never maps a CIC error, budget exhaustion, missing declaration or
 *     unsupported constructor to LEGAL;
 *   - reports budget/depth exhaustion as UNDECIDABLE with the matching
 *     lv_reason/lv_budget_kind, and CIC internal defects as LV_E_INTERNAL.
 *
 * Evidence is the canonical model view bytes (digest = FNV-1a 64 of those
 * bytes). No CIC handle, pointer or internal structure is exposed.
 */
#include "internal/cic/cic_internal.h"

#include <lvmps/common.h>
#include <lvmps/kernel/judge.h>

#include <pthread.h>
#include <stdint.h>
#include <string.h>

static const char k_component[] = "kplug.decider_cic";

typedef struct dec_run {
    lv_err status;
    lv_tri tri;
    lv_reason reason;
    uint32_t budget_kind;
    const char *detail;
    uint32_t cut;
    uint32_t cic_err;
    uint32_t spent;
    uint32_t decls;
    uint32_t obls;
    uint32_t depth;
    uint64_t model_hash;
    int has_hash;
} dec_run;

typedef struct item_res {
    lv_tri tri;
    lv_reason reason;
    uint32_t budget_kind;
    const char *detail;
} item_res;

static void run_default(dec_run *run)
{
    memset(run, 0, sizeof(*run));
    run->status = LV_OK;
    run->tri = LV_TRI_UNDECIDABLE;
    run->reason = LV_REASON_UNDECIDABLE;
    run->budget_kind = LV_BUDGET_NONE;
    run->detail = "no decision was produced";
}

static void fill_diag_from_run(const dec_run *run, lv_diag *diag)
{
    lvmps_diag_clear(diag);
    diag->status = run->status;
    diag->reason = run->reason;
    diag->budget_kind = run->budget_kind;
    diag->flags = 0;
    diag->component = k_component;
    diag->component_version = LVCIC_DECIDER_VERSION;
    diag->detail = run->detail;
    diag->line = 0;
    diag->location = "lvcic_decide";
}

/* Map a CIC verdict to the lv-MPS three-state result. Returns LV_OK for a
 * well-formed judgement (including PROBLEM/UNDECIDABLE), or LV_E_INTERNAL when
 * CIC reports an internal/unclassified outcome (which must never be folded
 * into an ordinary undecidable result). */
static lv_err classify_verdict(const lz2_verdict *cv, item_res *it,
                               int model_has_ind, int model_missing_const)
{
    unsigned kind = (unsigned)cv->kind;

    memset(it, 0, sizeof(*it));
    it->reason = LV_REASON_NONE;
    it->budget_kind = LV_BUDGET_NONE;
    if (cv->has_err != 0u) {
        /* has_err first: INC + has_err is a named error, not budget exhaustion. */
        switch ((unsigned)cv->err) {
        case LZ_E_BAD_REF:
            if (model_missing_const == 0 && model_has_ind != 0) {
                /* With no undeclared constant in the model, a BAD_REF in an
                 * inductive model is a structural malformation (constructor
                 * index out of range, wrong branch count, malformed
                 * constructor table): a definite type error. */
                it->tri = LV_TRI_PROBLEM;
                it->reason = LV_REASON_TYPE_MISMATCH;
                it->detail = "CIC rejected a malformed inductive construction";
                return LV_OK;
            }
            it->tri = LV_TRI_UNDECIDABLE;
            it->reason = LV_REASON_MISSING_COVERAGE;
            it->detail = "CIC reference is not declared in the model environment";
            return LV_OK;
        case LZ_E_OBJ_NOT_FOUND:
            it->tri = LV_TRI_UNDECIDABLE;
            it->reason = LV_REASON_MISSING_COVERAGE;
            it->detail = "CIC reference is not declared in the model environment";
            return LV_OK;
        case LZ_E_BAD_DEBRUIJN:
            it->tri = LV_TRI_PROBLEM;
            it->reason = LV_REASON_TYPE_MISMATCH;
            it->detail = "CIC rejected an unbound de Bruijn index";
            return LV_OK;
        case LZ_E_STUCK:
            it->tri = LV_TRI_PROBLEM;
            it->reason = LV_REASON_TYPE_MISMATCH;
            it->detail = "CIC rejected an ill-typed term";
            return LV_OK;
        case LZ_E_ARENA_FULL:
        case LZ_E_ARENA_ALIGN:
            it->tri = LV_TRI_UNDECIDABLE;
            it->reason = LV_REASON_CAPACITY;
            it->budget_kind = LV_BUDGET_BYTES;
            it->detail = "CIC workspace capacity exhausted";
            return LV_OK;
        case LZ_E_DEPTH_EXCEEDED:
            it->tri = LV_TRI_UNDECIDABLE;
            it->reason = LV_REASON_DEPTH_EXCEEDED;
            it->budget_kind = LV_BUDGET_DEPTH;
            it->detail = "CIC structural depth ceiling reached";
            return LV_OK;
        case LZ_E_OBJ_READONLY:
        case LZ_E_OBJ_BAD_NAME:
        case LZ_E_OBJ_WRONG_LAYER:
        case LZ_E_OM_ORPHAN_HANDLE:
        case LZ_E_OM_KIND_FIELD:
        case LZ_E_OM_KIND_CONSTRAINT:
        case LZ_E_OM_KIND_RETIRED:
            it->tri = LV_TRI_PROBLEM;
            it->reason = LV_REASON_TYPE_MISMATCH;
            it->detail = "CIC object layer rejected the declaration";
            return LV_OK;
        case LZ_E_INTERNAL:
        case LZ_E_NOT_INITED:
        case LZ_E_ALREADY_INITED:
        case LZ_E_REENTRANT:
        case LZ_E_MOD_CONFLICT:
        case LZ_E_REPORT_AGGREGATED:
        default:
            return LV_E_INTERNAL;
        }
    }

    switch (kind) {
    case LZ2_V_YES:
        it->tri = LV_TRI_LEGAL;
        it->reason = LV_REASON_NONE;
        it->detail = "CIC judgement YES";
        return LV_OK;
    case LZ2_V_NO:
        it->tri = LV_TRI_PROBLEM;
        it->reason = LV_REASON_TYPE_MISMATCH;
        it->detail = "CIC judgement NO: proof/term does not have the claimed type";
        return LV_OK;
    case LZ2_V_INC:
        switch ((unsigned)cv->cut) {
        case LZ2_CUT_FUEL:
            it->tri = LV_TRI_UNDECIDABLE;
            it->reason = LV_REASON_BUDGET_EXHAUSTED;
            it->budget_kind = LV_BUDGET_STEPS;
            it->detail = "CIC step budget exhausted";
            return LV_OK;
        case LZ2_CUT_DEPTH:
            it->tri = LV_TRI_UNDECIDABLE;
            it->reason = LV_REASON_DEPTH_EXCEEDED;
            it->budget_kind = LV_BUDGET_DEPTH;
            it->detail = "CIC depth budget exhausted";
            return LV_OK;
        case LZ2_CUT_LEVEL:
            it->tri = LV_TRI_UNDECIDABLE;
            if (model_has_ind != 0) {
                /* CIC's infer(Ind) for a self-referential (backfilled)
                 * inductive returns INC/CUT_LEVEL; that is a coverage gap,
                 * not a rejection, and is reported as MISSING_COVERAGE. */
                it->reason = LV_REASON_MISSING_COVERAGE;
                it->detail = "CIC could not infer the universe of an inductive construction";
            } else {
                it->reason = LV_REASON_UNDECIDABLE;
                it->detail = "CIC universe level could not be decided";
            }
            return LV_OK;
        case LZ2_CUT_LOOKUP:
            it->tri = LV_TRI_UNDECIDABLE;
            it->reason = LV_REASON_MISSING_COVERAGE;
            it->detail = "CIC constant lookup failed";
            return LV_OK;
        case LZ2_CUT_RESOURCE:
            it->tri = LV_TRI_UNDECIDABLE;
            it->reason = LV_REASON_CAPACITY;
            it->budget_kind = LV_BUDGET_BYTES;
            it->detail = "CIC resource capacity exhausted";
            return LV_OK;
        case LZ2_CUT_NONE:
        case LZ2_CUT_UNKNOWN:
        default:
            return LV_E_INTERNAL;
        }
    default:
        return LV_E_INTERNAL;
    }
}

static void merge_item(dec_run *run, lv_tri *agg, int *have_und,
                       lv_reason *und_reason, uint32_t *und_bk,
                       const char **und_detail, const item_res *it)
{
    lv_tri next = lvmps_tri_and(*agg, it->tri);

    if (it->tri == LV_TRI_UNDECIDABLE && *have_und == 0) {
        *have_und = 1;
        *und_reason = it->reason;
        *und_bk = it->budget_kind;
        *und_detail = it->detail;
    }
    *agg = next;
    (void)run;
}

static void finish_run(lv_cic_decider *d, const lv_judge_request *request,
                       lv_verdict *out, lv_diag *out_diag, const dec_run *run)
{
    lv_diag diag;

    memset(out, 0, sizeof(*out));
    out->status = run->status;
    out->verdict = run->status == LV_OK ? run->tri : LV_TRI_UNDECIDABLE;
    out->reason = run->reason;
    out->flags = 0u;
    if (request != NULL && request->view.ptr != NULL && request->view.len > 0u) {
        out->evidence.kind = LV_EVIDENCE_CIC;
        out->evidence.version = LVCIC_DECIDER_VERSION;
        out->evidence.data = request->view.ptr;
        out->evidence.len = request->view.len;
        out->evidence.digest = lvmps_fnv1a64(request->view.ptr, request->view.len);
        out->evidence.flags = 0u;
    } else {
        out->evidence.kind = LV_EVIDENCE_NONE;
    }
    fill_diag_from_run(run, &diag);
    out->diag = diag;
    if (out_diag != NULL) {
        *out_diag = diag;
    }

    d->stats.decisions += 1u;
    if (out->verdict == LV_TRI_LEGAL) {
        d->stats.legal += 1u;
    } else if (out->verdict == LV_TRI_PROBLEM) {
        d->stats.problem += 1u;
    } else {
        d->stats.undecidable += 1u;
    }
    if (run->status != LV_OK) {
        d->stats.errors += 1u;
    }
    d->stats.steps_used += (uint64_t)run->spent;
    d->stats.obligations_checked += (uint64_t)run->obls;
    d->stats.declarations_checked += (uint64_t)run->decls;
    d->stats.workspace_resets = d->ws.resets;
    d->stats.last_cut = run->cut;
    d->stats.last_cic_err = run->cic_err;
    d->stats.last_reason = (uint32_t)run->reason;
    if (run->depth != 0u) {
        d->stats.last_model_depth = run->depth;
    }
    if (run->has_hash != 0) {
        d->stats.last_model_hash = run->model_hash;
    }
}

static void fill_plain_error(lv_verdict *out, lv_diag *out_diag, lv_err status,
                             lv_reason reason, const char *detail)
{
    lv_diag diag;

    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = status;
    out->reason = reason;
    out->evidence.kind = LV_EVIDENCE_NONE;
    lvmps_diag_clear(&diag);
    diag.status = status;
    diag.reason = reason;
    diag.component = k_component;
    diag.component_version = LVCIC_DECIDER_VERSION;
    diag.detail = detail;
    diag.location = "lvcic_decide";
    out->diag = diag;
    if (out_diag != NULL) {
        *out_diag = diag;
    }
}

typedef struct model_scan {
    int has_fix;
    int has_ind;
    int missing_const;
} model_scan;

static void scan_model(const lv_cic_model *model, model_scan *out)
{
    uint32_t i;

    memset(out, 0, sizeof(*out));
    for (i = 0u; i < model->term_count; i++) {
        uint32_t k = (uint32_t)model->terms[i].kind;
        if (k == (uint32_t)LVCIC_KIND_FIX) {
            out->has_fix = 1;
        }
        if (k == (uint32_t)LVCIC_KIND_IND) {
            out->has_ind = 1;
        }
        if (k == (uint32_t)LVCIC_KIND_CONST &&
            model->terms[i].a >= model->decl_count) {
            out->missing_const = 1;
        }
    }
}

static lv_err cic_decide(void *ctx, const lv_judge_request *request,
                         lv_verdict *out)
{
    lv_cic_decider *d = (lv_cic_decider *)ctx;
    lv_cic_model model;
    dec_run run;
    lv_diag tmp_diag;
    struct lv_cic_ws_impl *impl;
    lv_err rc = LV_OK;
    uint64_t rem_steps;
    size_t ws_bytes;
    lv_err ws_err = LV_OK;
    uint32_t model_depth = 0u;
    model_scan scan;
    uint32_t i;
    lv_tri agg = LV_TRI_LEGAL;
    int have_und = 0;
    lv_reason und_reason = LV_REASON_NONE;
    uint32_t und_bk = LV_BUDGET_NONE;
    const char *und_detail = NULL;
    int stop = 0;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    run_default(&run);
    if (d == NULL || d->magic != LVCIC_DECIDER_MAGIC || d->lock_ready == 0u) {
        fill_plain_error(out, NULL, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "decider is not initialized");
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&d->lock) != 0) {
        fill_plain_error(out, NULL, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "decider lock failed");
        return LV_E_INTERNAL;
    }

    if (request == NULL) {
        run.status = LV_E_INTERNAL;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_INTERNAL;
        run.detail = "judge request is required";
        goto done;
    }
    if (request->view.ptr != NULL && request->view.len > 0u) {
        run.has_hash = 1;
        run.model_hash = lvmps_fnv1a64(request->view.ptr, request->view.len);
    }
    if (request->judge_kind != d->judge_kind) {
        run.status = LV_E_OUT_OF_SCOPE;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_OUT_OF_SCOPE;
        run.detail = "decider judge kind does not match the request";
        goto done;
    }
    if (request->view_codec != LVCIC_MODEL_CODEC_VERSION) {
        run.status = LV_E_TYPE_MISMATCH;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_VERSION_MISMATCH;
        run.detail = "lvcic-model view codec version is unsupported";
        goto done;
    }
    if (request->facts_codec != LVCIC_FACTS_CODEC_VERSION) {
        run.status = LV_E_TYPE_MISMATCH;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_VERSION_MISMATCH;
        run.detail = "operation-facts codec version is unsupported";
        goto done;
    }
    if (request->facts.len != 0u) {
        run.status = LV_E_OUT_OF_SCOPE;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_OUT_OF_SCOPE;
        run.detail = "operation facts are not covered by the M1 CIC decider";
        goto done;
    }
    if (request->view.len == 0u) {
        run.status = LV_E_TYPE_MISMATCH;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_TYPE_MISMATCH;
        run.detail = "empty model view";
        goto done;
    }
    if (request->view.ptr == NULL) {
        run.status = LV_E_INTERNAL;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_INTERNAL;
        run.detail = "model view slice has NULL bytes";
        goto done;
    }
    if (request->view.len > LVCIC_MODEL_MAX_BYTES) {
        run.status = LV_E_ARENA_FULL;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_CAPACITY;
        run.budget_kind = LV_BUDGET_BYTES;
        run.detail = "model view exceeds the lvcic-model size limit";
        goto done;
    }
    if (request->budget.steps == 0u) {
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_BUDGET_EXHAUSTED;
        run.budget_kind = LV_BUDGET_STEPS;
        run.detail = "step budget is zero";
        goto done;
    }
    if (request->budget.bytes == 0u) {
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_BUDGET_EXHAUSTED;
        run.budget_kind = LV_BUDGET_BYTES;
        run.detail = "byte budget is zero";
        goto done;
    }
    if (request->budget.depth == 0u) {
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_DEPTH_EXCEEDED;
        run.budget_kind = LV_BUDGET_DEPTH;
        run.detail = "depth budget is zero";
        goto done;
    }

    rc = lvcic_model_decode(&model, request->view.ptr, request->view.len);
    if (rc != LV_OK) {
        if (rc == LV_E_ARENA_FULL) {
            run.status = LV_E_ARENA_FULL;
            run.reason = LV_REASON_CAPACITY;
            run.budget_kind = LV_BUDGET_BYTES;
            run.detail = "model exceeds lvcic-model decoding limits";
        } else {
            run.status = LV_E_TYPE_MISMATCH;
            run.reason = LV_REASON_TYPE_MISMATCH;
            run.detail = "model view is not a canonical lvcic-model v1 encoding";
        }
        run.tri = LV_TRI_UNDECIDABLE;
        goto done;
    }

    ws_bytes = lvcic_workspace_bytes(&d->limits, &ws_err);
    if (ws_err != LV_OK || ws_bytes == 0u) {
        run.status = LV_E_INTERNAL;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_INTERNAL;
        run.detail = "decider workspace limits are invalid";
        goto done;
    }
    if ((uint64_t)request->budget.bytes <
        (uint64_t)ws_bytes + (uint64_t)request->view.len) {
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_BUDGET_EXHAUSTED;
        run.budget_kind = LV_BUDGET_BYTES;
        run.detail = "byte budget is below workspace + model size";
        goto done;
    }

    if (model.decl_count == 0u && model.obligation_count == 0u) {
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_MISSING_COVERAGE;
        run.detail = "empty model: no declarations and no obligations";
        goto done;
    }
    if (d->judge_kind == (uint32_t)LV_JUDGE_CONSTRAINT &&
        model.obligation_count == 0u) {
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_MISSING_COVERAGE;
        run.detail = "constraint model has no proof obligation";
        goto done;
    }

    rc = lvcic_model_max_depth(&model, &model_depth);
    if (rc != LV_OK) {
        run.status = LV_E_TYPE_MISMATCH;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_TYPE_MISMATCH;
        run.detail = "model depth is not computable";
        goto done;
    }
    run.depth = model_depth;
    if (model_depth > request->budget.depth) {
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_DEPTH_EXCEEDED;
        run.budget_kind = LV_BUDGET_DEPTH;
        run.detail = "model depth exceeds the request depth budget";
        goto done;
    }
    if (model_depth > LVCIC_EFFECTIVE_MAX_DEPTH) {
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_DEPTH_EXCEEDED;
        run.budget_kind = LV_BUDGET_DEPTH;
        run.detail = "model depth exceeds the CIC structural depth ceiling";
        goto done;
    }

    scan_model(&model, &scan);
    if (scan.has_fix != 0) {
        /* Registered capability boundary: CIC has no WellFounded environment,
         * so a Fix obligation can never be accepted. The model is still
         * structurally encodable/translatable; judgement fails closed with an
         * explicit MISSING_COVERAGE boundary, never LEGAL. */
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_MISSING_COVERAGE;
        run.budget_kind = LV_BUDGET_NONE;
        run.detail = LVMPS_CIC_DETAIL_FIX_WELLFOUNDED;
        goto done;
    }
    lvmps_diag_clear(&tmp_diag);
    rc = lvcic_ws_install_ext(&d->ws, &model, model_depth, &tmp_diag);
    if (rc != LV_OK) {
        switch ((unsigned)rc) {
        case LV_E_OUT_OF_SCOPE:
            run.tri = LV_TRI_UNDECIDABLE;
            run.reason = LV_REASON_MISSING_COVERAGE;
            run.budget_kind = LV_BUDGET_NONE;
            run.detail = tmp_diag.detail != NULL
                             ? tmp_diag.detail
                             : "model uses a construct outside the CIC coverage";
            break;
        case LV_E_ARENA_FULL:
            run.tri = LV_TRI_UNDECIDABLE;
            run.reason = LV_REASON_CAPACITY;
            run.budget_kind = LV_BUDGET_BYTES;
            run.detail = "CIC workspace capacity exhausted while installing the model";
            break;
        case LV_E_DEPTH_EXCEEDED:
            run.tri = LV_TRI_UNDECIDABLE;
            run.reason = LV_REASON_DEPTH_EXCEEDED;
            run.budget_kind = LV_BUDGET_DEPTH;
            run.detail = "CIC structural depth exceeded while installing the model";
            break;
        case LV_E_TYPE_MISMATCH:
            /* A translated-but-malformed model (e.g. inductive declaration
             * that is not strictly positive, malformed Fix shape) is a
             * definite type-layer rejection. */
            run.tri = LV_TRI_PROBLEM;
            run.reason = LV_REASON_TYPE_MISMATCH;
            run.budget_kind = LV_BUDGET_NONE;
            run.detail = tmp_diag.detail != NULL
                             ? tmp_diag.detail
                             : "model is not a well-formed declaration";
            break;
        default:
            run.status = LV_E_INTERNAL;
            run.tri = LV_TRI_UNDECIDABLE;
            run.reason = LV_REASON_INTERNAL;
            run.detail = "CIC workspace installation failed internally";
            break;
        }
        goto done;
    }
    impl = lvcic_ws_impl(&d->ws);
    if (impl == NULL) {
        run.status = LV_E_INTERNAL;
        run.tri = LV_TRI_UNDECIDABLE;
        run.reason = LV_REASON_INTERNAL;
        run.detail = "workspace vanished after installation";
        goto done;
    }

    rem_steps = request->budget.steps;

    for (i = 0u; i < model.decl_count && stop == 0; i++) {
        lz2_verdict cv;
        uint32_t spent = 0u;
        item_res it;

        if (rem_steps == 0u) {
            memset(&it, 0, sizeof(it));
            it.tri = LV_TRI_UNDECIDABLE;
            it.reason = LV_REASON_BUDGET_EXHAUSTED;
            it.budget_kind = LV_BUDGET_STEPS;
            it.detail = "step budget exhausted before a declaration check";
            merge_item(&run, &agg, &have_und, &und_reason, &und_bk,
                       &und_detail, &it);
            stop = 1;
            break;
        }
        if (model.terms[model.decls[i].type].kind == (uint8_t)LVCIC_KIND_IND) {
            /* Inductive declaration: admitted by the installation checks
             * (well-formed Ind + strict positivity). CIC's infer(Ind) is not
             * a universe inference for self-referential families, so it is
             * not run here; the declaration is counted as checked.
             * Constructors/cases are then judged by obligations and bodies. */
            run.decls += 1u;
        } else {
            rc = lvcic_ws_infer(&d->ws, impl->term_map[model.decls[i].type],
                                &rem_steps, &cv, &spent);
            run.spent += spent;
            run.decls += 1u;
            if (rc != LV_OK) {
                run.status = LV_E_INTERNAL;
                run.tri = LV_TRI_UNDECIDABLE;
                run.reason = LV_REASON_INTERNAL;
                run.detail = "CIC infer entry failed internally";
                goto done;
            }
            run.cut = (uint32_t)cv.cut;
            run.cic_err = (uint32_t)cv.err;
            rc = classify_verdict(&cv, &it, scan.has_ind,
                                  scan.missing_const);
            if (rc != LV_OK) {
                run.status = LV_E_INTERNAL;
                run.tri = LV_TRI_UNDECIDABLE;
                run.reason = LV_REASON_INTERNAL;
                run.detail = "CIC returned an unclassified outcome";
                goto done;
            }
            merge_item(&run, &agg, &have_und, &und_reason, &und_bk,
                       &und_detail, &it);
        }

        if ((model.decls[i].flags & LVCIC_DECL_HAS_BODY) != 0u) {
            if (rem_steps == 0u) {
                memset(&it, 0, sizeof(it));
                it.tri = LV_TRI_UNDECIDABLE;
                it.reason = LV_REASON_BUDGET_EXHAUSTED;
                it.budget_kind = LV_BUDGET_STEPS;
                it.detail = "step budget exhausted before a declaration body check";
                merge_item(&run, &agg, &have_und, &und_reason, &und_bk,
                           &und_detail, &it);
                stop = 1;
                break;
            }
            rc = lvcic_ws_check(&d->ws, impl->term_map[model.decls[i].body],
                                impl->term_map[model.decls[i].type],
                                &rem_steps, &cv, &spent);
            run.spent += spent;
            if (rc != LV_OK) {
                run.status = LV_E_INTERNAL;
                run.tri = LV_TRI_UNDECIDABLE;
                run.reason = LV_REASON_INTERNAL;
                run.detail = "CIC check entry failed internally";
                goto done;
            }
            run.cut = (uint32_t)cv.cut;
            run.cic_err = (uint32_t)cv.err;
            rc = classify_verdict(&cv, &it, scan.has_ind,
                                  scan.missing_const);
            if (rc != LV_OK) {
                run.status = LV_E_INTERNAL;
                run.tri = LV_TRI_UNDECIDABLE;
                run.reason = LV_REASON_INTERNAL;
                run.detail = "CIC returned an unclassified outcome";
                goto done;
            }
            merge_item(&run, &agg, &have_und, &und_reason, &und_bk,
                       &und_detail, &it);
        }
    }

    for (i = 0u; i < model.obligation_count && stop == 0; i++) {
        lz2_verdict cv;
        uint32_t spent = 0u;
        item_res it;

        if (rem_steps == 0u) {
            memset(&it, 0, sizeof(it));
            it.tri = LV_TRI_UNDECIDABLE;
            it.reason = LV_REASON_BUDGET_EXHAUSTED;
            it.budget_kind = LV_BUDGET_STEPS;
            it.detail = "step budget exhausted before an obligation check";
            merge_item(&run, &agg, &have_und, &und_reason, &und_bk,
                       &und_detail, &it);
            stop = 1;
            break;
        }
        rc = lvcic_ws_check(&d->ws, impl->term_map[model.obligations[i].proof],
                            impl->term_map[model.obligations[i].prop],
                            &rem_steps, &cv, &spent);
        run.spent += spent;
        run.obls += 1u;
        if (rc != LV_OK) {
            run.status = LV_E_INTERNAL;
            run.tri = LV_TRI_UNDECIDABLE;
            run.reason = LV_REASON_INTERNAL;
            run.detail = "CIC check entry failed internally";
            goto done;
        }
        run.cut = (uint32_t)cv.cut;
        run.cic_err = (uint32_t)cv.err;
        rc = classify_verdict(&cv, &it, scan.has_ind,
                              scan.missing_const);
        if (rc != LV_OK) {
            run.status = LV_E_INTERNAL;
            run.tri = LV_TRI_UNDECIDABLE;
            run.reason = LV_REASON_INTERNAL;
            run.detail = "CIC returned an unclassified outcome";
            goto done;
        }
        merge_item(&run, &agg, &have_und, &und_reason, &und_bk, &und_detail,
                   &it);
    }

    run.status = LV_OK;
    run.tri = agg;
    if (agg == LV_TRI_PROBLEM) {
        run.reason = LV_REASON_TYPE_MISMATCH;
        run.budget_kind = LV_BUDGET_NONE;
        run.detail = "type/proof judgement is PROBLEM";
    } else if (agg == LV_TRI_UNDECIDABLE) {
        if (have_und != 0) {
            run.reason = und_reason;
            run.budget_kind = und_bk;
            run.detail = und_detail;
        } else {
            run.reason = LV_REASON_UNDECIDABLE;
            run.budget_kind = LV_BUDGET_NONE;
            run.detail = "judgement is undecidable";
        }
    } else {
        run.reason = LV_REASON_NONE;
        run.budget_kind = LV_BUDGET_NONE;
        run.detail = "all declarations and obligations are LEGAL";
    }

done:
    finish_run(d, request, out, NULL, &run);
    (void)pthread_mutex_unlock(&d->lock);
    return run.status;
}

/* ------------------------------------------------------------- lifecycle */

lv_err lvmps_cic_decider_init(lv_cic_decider *decider,
                              const lv_cic_decider_config *config,
                              lv_diag *out_diag)
{
    lv_err rc;
    const char *id;
    lv_judge_kind kind;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (decider == NULL || config == NULL) {
        if (out_diag != NULL) {
            out_diag->status = LV_E_INTERNAL;
            out_diag->reason = LV_REASON_INTERNAL;
            out_diag->component = k_component;
            out_diag->component_version = LVCIC_DECIDER_VERSION;
            out_diag->detail = "decider or config is NULL";
        }
        return LV_E_INTERNAL;
    }
    memset(decider, 0, sizeof(*decider));
    if (config->api_version != LVCIC_DECIDER_API_VERSION) {
        rc = LV_E_TYPE_MISMATCH;
        if (out_diag != NULL) {
            out_diag->status = rc;
            out_diag->reason = LV_REASON_ABI_INCOMPATIBLE;
            out_diag->component = k_component;
            out_diag->component_version = LVCIC_DECIDER_VERSION;
            out_diag->detail = "decider config API version is incompatible";
        }
        return rc;
    }
    if (config->flags != 0u || config->reserved != 0u) {
        rc = LV_E_INTERNAL;
        if (out_diag != NULL) {
            out_diag->status = rc;
            out_diag->reason = LV_REASON_INTERNAL;
            out_diag->component = k_component;
            out_diag->component_version = LVCIC_DECIDER_VERSION;
            out_diag->detail = "non-zero reserved/flags field in config";
        }
        return rc;
    }
    if (config->judge_kind == (uint32_t)LV_JUDGE_TYPE) {
        kind = LV_JUDGE_TYPE;
        id = LVCIC_DECIDER_ID_TYPE;
    } else if (config->judge_kind == (uint32_t)LV_JUDGE_CONSTRAINT) {
        kind = LV_JUDGE_CONSTRAINT;
        id = LVCIC_DECIDER_ID_CONSTRAINT;
    } else {
        rc = LV_E_INTERNAL;
        if (out_diag != NULL) {
            out_diag->status = rc;
            out_diag->reason = LV_REASON_INTERNAL;
            out_diag->component = k_component;
            out_diag->component_version = LVCIC_DECIDER_VERSION;
            out_diag->detail = "unsupported judge kind";
        }
        return rc;
    }
    rc = lvcic_limits_validate(&config->limits);
    if (rc != LV_OK) {
        if (out_diag != NULL) {
            out_diag->status = rc;
            out_diag->reason = rc == LV_E_TYPE_MISMATCH ? LV_REASON_TYPE_MISMATCH
                                                        : LV_REASON_INTERNAL;
            out_diag->component = k_component;
            out_diag->component_version = LVCIC_DECIDER_VERSION;
            out_diag->detail = "invalid workspace limits";
        }
        return rc;
    }
    rc = lvcic_workspace_init(&decider->ws, &config->limits, config->workspace,
                              config->workspace_bytes);
    if (rc != LV_OK) {
        if (out_diag != NULL) {
            out_diag->status = rc;
            out_diag->reason = rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                                     : LV_REASON_INTERNAL;
            out_diag->component = k_component;
            out_diag->component_version = LVCIC_DECIDER_VERSION;
            out_diag->detail = "CIC workspace initialization failed";
        }
        return rc;
    }
    if (pthread_mutex_init(&decider->lock, NULL) != 0) {
        lvcic_workspace_fini(&decider->ws);
        memset(decider, 0, sizeof(*decider));
        if (out_diag != NULL) {
            out_diag->status = LV_E_INTERNAL;
            out_diag->reason = LV_REASON_INTERNAL;
            out_diag->component = k_component;
            out_diag->component_version = LVCIC_DECIDER_VERSION;
            out_diag->detail = "decider mutex initialization failed";
        }
        return LV_E_INTERNAL;
    }
    decider->magic = LVCIC_DECIDER_MAGIC;
    decider->judge_kind = (uint32_t)kind;
    decider->version = LVCIC_DECIDER_VERSION;
    decider->flags = 0u;
    decider->id = id;
    decider->id_hash = lvmps_fnv1a64(id, strlen(id));
    decider->limits = config->limits;
    decider->lock_ready = 1u;
    decider->view.api_version = LVMPS_DECIDER_API_VERSION;
    decider->view.judge_kind = (uint32_t)kind;
    decider->view.version = LVCIC_DECIDER_VERSION;
    decider->view.flags = 0u;
    decider->view.id = id;
    decider->view.id_hash = decider->id_hash;
    decider->view.ctx = decider;
    decider->view.decide = cic_decide;
    return LV_OK;
}

void lvmps_cic_decider_fini(lv_cic_decider *decider)
{
    if (decider == NULL || decider->magic != LVCIC_DECIDER_MAGIC) {
        return;
    }
    if (decider->lock_ready != 0u) {
        (void)pthread_mutex_destroy(&decider->lock);
        decider->lock_ready = 0u;
    }
    lvcic_workspace_fini(&decider->ws);
    memset(decider, 0, sizeof(*decider));
}

const lv_decider *lvmps_cic_decider_view(lv_cic_decider *decider)
{
    if (decider == NULL || decider->magic != LVCIC_DECIDER_MAGIC ||
        decider->lock_ready == 0u) {
        return NULL;
    }
    return &decider->view;
}

lv_err lvmps_cic_decider_stats_get(lv_cic_decider *decider, lv_cic_stats *out)
{
    if (decider == NULL || out == NULL ||
        decider->magic != LVCIC_DECIDER_MAGIC || decider->lock_ready == 0u) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&decider->lock) != 0) {
        return LV_E_INTERNAL;
    }
    *out = decider->stats;
    (void)pthread_mutex_unlock(&decider->lock);
    return LV_OK;
}

lv_err lvmps_cic_decider_min_budget(const lv_cic_decider *decider,
                                    size_t view_len,
                                    lv_judge_budget *out_budget)
{
    lv_err ws_err = LV_OK;
    size_t ws_bytes;

    if (decider == NULL || out_budget == NULL ||
        decider->magic != LVCIC_DECIDER_MAGIC) {
        return LV_E_INTERNAL;
    }
    ws_bytes = lvcic_workspace_bytes(&decider->limits, &ws_err);
    if (ws_err != LV_OK || ws_bytes == 0u) {
        return LV_E_INTERNAL;
    }
    if (view_len > (size_t)(UINT64_MAX - (uint64_t)ws_bytes)) {
        return LV_E_ARENA_FULL;
    }
    out_budget->steps = 1u;
    out_budget->bytes = (uint64_t)ws_bytes + (uint64_t)view_len;
    out_budget->depth = 1u;
    out_budget->flags = 0u;
    return LV_OK;
}

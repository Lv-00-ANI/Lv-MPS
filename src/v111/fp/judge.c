/* lv-MPS v1.11 fixed point: judge interface engine (M0.A1).
 *
 * Implements kernel/judge.h. The judge owns only the decider binding table and
 * the three-state envelope semantics; it performs no type/CIC logic and never
 * mutates target objects or executes dispositions.
 *
 * Fail-closed rules implemented here:
 *   - missing decider -> LV_E_UNJUDGED, verdict UNDECIDABLE, reason
 *     CHECKER_UNAVAILABLE, no callback;
 *   - decider error (non-OK return OR out->status non-OK OR a LEGAL verdict
 *     paired with an error) -> error propagated, verdict forced UNDECIDABLE,
 *     decider diagnostic preserved;
 *   - invalid verdict enumerator with status LV_OK -> LV_E_UNJUDGED, verdict
 *     UNDECIDABLE, reason CHECKER_FAILED;
 *   - a valid non-LEGAL verdict with status LV_OK returns LV_OK unchanged
 *     (budget exhaustion / UNDECIDABLE is never upgraded);
 *   - malformed request (bad kind/mode, non-zero reserved, NULL bytes with
 *     non-zero length) -> LV_E_INTERNAL without invoking the decider.
 *
 * Binding state is protected by one internal mutex. decide snapshots the
 * decider binding under the lock and invokes the decider callback after
 * releasing it, so callbacks may re-enter bind/unbind/decide and no callback
 * runs with the judge lock held. bind/unbind linearize at the lock; a decide
 * that snapshotted before an unbind still completes with its snapshot.
 */
#include "internal/fp/fp_internal.h"

#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include <stdint.h>

#define FP_JUDGE_MAGIC UINT64_C(0x4c564a5544474531) /* "LVJUDGE1" */
#define FP_JUDGE_KIND_COUNT 2u

typedef struct fp_decider_slot {
    uint32_t bound;
    uint32_t reserved;
    lv_decider decider;
} fp_decider_slot;

struct lv_judge {
    uint64_t magic;
    pthread_mutex_t lock;
    fp_decider_slot slots[FP_JUDGE_KIND_COUNT];
};

static int fp_kind_index(uint32_t judge_kind)
{
    switch (judge_kind) {
    case LV_JUDGE_TYPE:
        return 0;
    case LV_JUDGE_CONSTRAINT:
        return 1;
    default:
        return -1;
    }
}

static bool fp_verdict_valid(lv_tri verdict)
{
    return verdict == LV_TRI_LEGAL || verdict == LV_TRI_PROBLEM ||
           verdict == LV_TRI_UNDECIDABLE;
}

static void fp_verdict_default(lv_verdict *out)
{
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_E_UNJUDGED;
    out->reason = LV_REASON_NONE;
    out->evidence.kind = LV_EVIDENCE_NONE;
    /* diag stays neutral (status LV_OK, reason NONE, no issuer) until the
     * judge or the decider fills it; success with an untouched diag must not
     * carry a synthetic failure reason. */
}

/* Synthesize a fail-closed verdict for judge-detected failures (invalid
 * arguments, malformed request, missing decider). */
static lv_err fp_judge_fail(lv_verdict *out, lv_diag *out_diag, lv_err err,
                            lv_reason reason, const char *detail)
{
    fp_verdict_default(out);
    out->status = err;
    out->reason = reason;
    out->diag.status = err;
    out->diag.reason = reason;
    out->diag.component = FP_COMPONENT_JUDGE;
    out->diag.component_version = FP_COMPONENT_VERSION;
    out->diag.detail = detail;
    if (out_diag != NULL) {
        *out_diag = out->diag;
    }
    return err;
}

/* Normalize a decider-reported error: never LEGAL, preserve the decider's
 * diagnostic fields (component/detail/reason), propagate the error code. */
static lv_err fp_judge_finalize_error(lv_verdict *out, lv_diag *out_diag,
                                      lv_err err, lv_reason fallback_reason,
                                      const char *fallback_detail)
{
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = err;
    if (out->reason == LV_REASON_NONE) {
        if (out->diag.reason != LV_REASON_NONE) {
            out->reason = out->diag.reason;
        } else {
            out->reason = fallback_reason;
        }
    }
    if (out->diag.status == LV_OK || out->diag.status != err) {
        out->diag.status = err;
    }
    if (out->diag.reason == LV_REASON_NONE) {
        out->diag.reason = out->reason;
    }
    if (out->diag.component == NULL) {
        out->diag.component = FP_COMPONENT_JUDGE;
        out->diag.component_version = FP_COMPONENT_VERSION;
    }
    if (out->diag.detail == NULL && fallback_detail != NULL) {
        out->diag.detail = fallback_detail;
    }
    if (out_diag != NULL) {
        *out_diag = out->diag;
    }
    return err;
}

lv_err lvmps_judge_create(lv_arena *arena, lv_judge **out)
{
    lv_judge *judge = NULL;
    size_t mark;
    lv_err rc;

    if (arena == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    mark = lvmps_arena_mark(arena);
    if (mark == SIZE_MAX) {
        return LV_E_INTERNAL;
    }
    rc = lvmps_arena_alloc(arena, sizeof(*judge), _Alignof(lv_judge),
                           (void **)&judge);
    if (rc != LV_OK) {
        (void)lvmps_arena_rewind(arena, mark);
        return rc;
    }
    memset(judge, 0, sizeof(*judge));
    if (pthread_mutex_init(&judge->lock, NULL) != 0) {
        (void)lvmps_arena_rewind(arena, mark);
        return LV_E_INTERNAL;
    }
    judge->magic = FP_JUDGE_MAGIC;
    *out = judge;
    return LV_OK;
}

lv_err lvmps_judge_bind(lv_judge *judge, const lv_decider *decider,
                        lv_diag *out_diag)
{
    int index;
    uint64_t hash;
    lv_err rc = LV_OK;
    lv_reason reason = LV_REASON_NONE;
    const char *detail = NULL;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (judge == NULL || decider == NULL) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_JUDGE, "invalid argument");
        return LV_E_INTERNAL;
    }
    if (judge->magic != FP_JUDGE_MAGIC) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_JUDGE, "corrupt or uninitialized judge");
        return LV_E_INTERNAL;
    }
    index = fp_kind_index(decider->judge_kind);
    if (index < 0) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_JUDGE, "invalid decider judge kind");
        return LV_E_INTERNAL;
    }
    if (decider->api_version != LVMPS_DECIDER_API_VERSION) {
        fp_diag_fail(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_ABI_INCOMPATIBLE,
                     FP_COMPONENT_JUDGE, "decider API version is incompatible");
        return LV_E_TYPE_MISMATCH;
    }
    if (decider->id == NULL || decider->id[0] == '\0') {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_JUDGE, "decider id must be non-empty");
        return LV_E_INTERNAL;
    }
    hash = lvmps_fnv1a64(decider->id, strlen(decider->id));
    if (decider->id_hash != hash) {
        fp_diag_fail(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     FP_COMPONENT_JUDGE, "decider id hash mismatch");
        return LV_E_TYPE_MISMATCH;
    }
    if (decider->decide == NULL) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_JUDGE, "decider decide callback is NULL");
        return LV_E_INTERNAL;
    }

    (void)pthread_mutex_lock(&judge->lock);
    if (judge->magic != FP_JUDGE_MAGIC) {
        rc = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        detail = "corrupt or uninitialized judge";
    } else if (judge->slots[index].bound != 0) {
        rc = LV_E_TYPE_MISMATCH;
        reason = LV_REASON_TYPE_MISMATCH;
        detail = "duplicate decider binding for judge kind";
    } else {
        memset(&judge->slots[index], 0, sizeof(judge->slots[index]));
        judge->slots[index].decider = *decider;
        judge->slots[index].bound = 1;
    }
    (void)pthread_mutex_unlock(&judge->lock);

    if (rc != LV_OK) {
        fp_diag_fail(out_diag, rc, reason, FP_COMPONENT_JUDGE, detail);
    }
    return rc;
}

lv_err lvmps_judge_unbind(lv_judge *judge, uint32_t judge_kind,
                          lv_diag *out_diag)
{
    int index;
    lv_err rc = LV_OK;
    lv_reason reason = LV_REASON_NONE;
    const char *detail = NULL;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (judge == NULL) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_JUDGE, "invalid argument");
        return LV_E_INTERNAL;
    }
    if (judge->magic != FP_JUDGE_MAGIC) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_JUDGE, "corrupt or uninitialized judge");
        return LV_E_INTERNAL;
    }
    index = fp_kind_index(judge_kind);
    if (index < 0) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_JUDGE, "invalid judge kind");
        return LV_E_INTERNAL;
    }

    (void)pthread_mutex_lock(&judge->lock);
    if (judge->magic != FP_JUDGE_MAGIC) {
        rc = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        detail = "corrupt or uninitialized judge";
    } else if (judge->slots[index].bound == 0) {
        rc = LV_E_STALE_HANDLE;
        reason = LV_REASON_BINDING_STALE;
        detail = "no decider is bound for the requested kind";
    } else {
        memset(&judge->slots[index], 0, sizeof(judge->slots[index]));
    }
    (void)pthread_mutex_unlock(&judge->lock);

    if (rc != LV_OK) {
        fp_diag_fail(out_diag, rc, reason, FP_COMPONENT_JUDGE, detail);
    }
    return rc;
}

lv_err lvmps_judge_decide(lv_judge *judge, const lv_judge_request *request,
                          lv_verdict *out, lv_diag *out_diag)
{
    int index;
    bool have_decider = false;
    fp_decider_slot snapshot;
    lv_err callback_rc;
    lv_err error;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (out == NULL) {
        if (out_diag != NULL) {
            fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         FP_COMPONENT_JUDGE, "out verdict is required");
        }
        return LV_E_INTERNAL;
    }
    fp_verdict_default(out);
    if (out_diag != NULL) {
        *out_diag = out->diag;
    }

    if (judge == NULL || judge->magic != FP_JUDGE_MAGIC) {
        return fp_judge_fail(out, out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             "invalid judge");
    }
    if (request == NULL) {
        return fp_judge_fail(out, out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             "request is required");
    }
    index = fp_kind_index(request->judge_kind);
    if (index < 0) {
        return fp_judge_fail(out, out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             "invalid judge kind in request");
    }
    if (request->mode != LV_MODE_RESTRICTED &&
        request->mode != LV_MODE_UNRESTRICTED) {
        return fp_judge_fail(out, out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             "invalid mode in request");
    }
    if (request->reserved != 0) {
        return fp_judge_fail(out, out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             "non-zero reserved field in request");
    }
    if (!fp_slice_valid(request->view) || !fp_slice_valid(request->facts)) {
        return fp_judge_fail(out, out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             "malformed request byte slice");
    }

    memset(&snapshot, 0, sizeof(snapshot));
    (void)pthread_mutex_lock(&judge->lock);
    if (judge->magic != FP_JUDGE_MAGIC) {
        (void)pthread_mutex_unlock(&judge->lock);
        return fp_judge_fail(out, out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             "corrupt or uninitialized judge");
    }
    if (judge->slots[index].bound != 0) {
        snapshot = judge->slots[index];
        have_decider = true;
    }
    (void)pthread_mutex_unlock(&judge->lock);

    if (!have_decider) {
        return fp_judge_fail(out, out_diag, LV_E_UNJUDGED,
                             LV_REASON_CHECKER_UNAVAILABLE,
                             "no decider bound for requested judge kind");
    }

    /* Re-initialize the caller-visible envelope before crossing into decider
     * code so a decider that forgets to fill fields fails closed. */
    fp_verdict_default(out);
    callback_rc = snapshot.decider.decide(snapshot.decider.ctx, request, out);

    error = LV_OK;
    if (callback_rc != LV_OK) {
        error = callback_rc;
    } else if (out->status != LV_OK) {
        error = out->status;
    }
    if (error != LV_OK) {
        lv_reason fallback;
        if (error == LV_E_UNJUDGED) {
            fallback = LV_REASON_UNDECIDABLE;
        } else if (error == LV_E_OUT_OF_SCOPE) {
            fallback = LV_REASON_OUT_OF_SCOPE;
        } else {
            fallback = LV_REASON_CHECKER_FAILED;
        }
        return fp_judge_finalize_error(out, out_diag, error, fallback,
                                       "decider reported an error");
    }
    if (!fp_verdict_valid(out->verdict)) {
        out->verdict = LV_TRI_UNDECIDABLE;
        return fp_judge_finalize_error(out, out_diag, LV_E_UNJUDGED,
                                       LV_REASON_CHECKER_FAILED,
                                       "decider returned an invalid verdict");
    }

    /* Valid verdict with status LV_OK: return LV_OK even for PROBLEM or
     * UNDECIDABLE; the caller decides how to reject. Never upgrade. */
    if (out_diag != NULL) {
        *out_diag = out->diag;
    }
    return LV_OK;
}

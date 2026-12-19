/* M0.A1 judge unit tests (m0-fp).
 *
 * Covers kernel/judge.h: bind/unbind/decide, three-state pass-through,
 * budget/UNDECIDABLE preservation, missing decider, decider errors and invalid
 * verdicts failing closed, request validation, diagnostic preservation,
 * callback-outside-lock reentrancy and concurrent binding races.
 */
#include "fp_test_util.h"

#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

static _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char g_storage[65536];
static lv_arena *g_arena = NULL;

static int reset_arena(size_t size)
{
    if (size > sizeof(g_storage) || size < LVMPS_ARENA_MIN_SIZE) {
        return 0;
    }
    memset(g_storage, 0, sizeof(g_storage));
    return lvmps_arena_create(g_storage, size, &g_arena) == LV_OK;
}

static lv_judge *new_judge(void)
{
    lv_judge *judge = NULL;
    if (!reset_arena(sizeof(g_storage))) {
        return NULL;
    }
    if (lvmps_judge_create(g_arena, &judge) != LV_OK) {
        return NULL;
    }
    return judge;
}

typedef struct dec_ctx {
    atomic_uint calls;
    lv_judge *judge;
    const lv_judge_request *last_request;
    lv_judge_request captured;
    int capture;
    atomic_int in_callback;
    atomic_int release_callback;
    int recursion_depth;
    lv_err reentrant_unbind_rc;
    lv_err reentrant_bind_rc;
    lv_err reentrant_decide_rc;
    lv_tri reentrant_verdict;
} dec_ctx;

static const uint8_t g_evidence_bytes[4] = {0xde, 0xad, 0xbe, 0xef};

static lv_err cb_legal(void *opaque, const lv_judge_request *request,
                       lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;

    atomic_fetch_add(&ctx->calls, 1);
    if (ctx->capture != 0) {
        ctx->captured = *request;
        ctx->last_request = request;
    }
    out->verdict = LV_TRI_LEGAL;
    out->flags = 5u;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->evidence.kind = LV_EVIDENCE_CIC;
    out->evidence.version = 9u;
    out->evidence.data = g_evidence_bytes;
    out->evidence.len = sizeof(g_evidence_bytes);
    out->evidence.digest = lvmps_fnv1a64(g_evidence_bytes,
                                         sizeof(g_evidence_bytes));
    out->diag.status = LV_OK;
    out->diag.reason = LV_REASON_NONE;
    out->diag.component = "test.decider.ok";
    out->diag.component_version = 3u;
    out->diag.detail = "accepted";
    return LV_OK;
}

static lv_err cb_problem(void *opaque, const lv_judge_request *request,
                         lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    (void)request;
    atomic_fetch_add(&ctx->calls, 1);
    out->verdict = LV_TRI_PROBLEM;
    out->status = LV_OK;
    out->reason = LV_REASON_OUT_OF_SCOPE;
    out->diag.status = LV_OK;
    out->diag.reason = LV_REASON_OUT_OF_SCOPE;
    out->diag.component = "test.decider.problem";
    out->diag.detail = "violates rule";
    return LV_OK;
}

static lv_err cb_budget(void *opaque, const lv_judge_request *request,
                        lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    (void)request;
    atomic_fetch_add(&ctx->calls, 1);
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_OK;
    out->reason = LV_REASON_BUDGET_EXHAUSTED;
    out->diag.status = LV_OK;
    out->diag.reason = LV_REASON_BUDGET_EXHAUSTED;
    out->diag.budget_kind = LV_BUDGET_STEPS;
    out->diag.component = "test.decider.budget";
    out->diag.detail = "steps exhausted";
    return LV_OK;
}

static lv_err cb_undecidable_no_reason(void *opaque,
                                       const lv_judge_request *request,
                                       lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    (void)request;
    atomic_fetch_add(&ctx->calls, 1);
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

static lv_err cb_error(void *opaque, const lv_judge_request *request,
                       lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    (void)request;
    atomic_fetch_add(&ctx->calls, 1);
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_E_INTERNAL;
    out->reason = LV_REASON_CHECKER_FAILED;
    out->diag.status = LV_E_INTERNAL;
    out->diag.reason = LV_REASON_CHECKER_FAILED;
    out->diag.component = "test.decider.error";
    out->diag.component_version = 4u;
    out->diag.detail = "decider exploded";
    return LV_E_INTERNAL;
}

static lv_err cb_error_but_legal(void *opaque, const lv_judge_request *request,
                                 lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    (void)request;
    atomic_fetch_add(&ctx->calls, 1);
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->diag.component = "test.decider.bad";
    out->diag.detail = "claimed legal while failing";
    return LV_E_UNJUDGED;
}

static lv_err cb_legal_with_error_status(void *opaque,
                                         const lv_judge_request *request,
                                         lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    (void)request;
    atomic_fetch_add(&ctx->calls, 1);
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_E_UNJUDGED;
    out->reason = LV_REASON_CHECKER_FAILED;
    out->diag.status = LV_E_UNJUDGED;
    out->diag.reason = LV_REASON_CHECKER_FAILED;
    out->diag.component = "test.decider.status";
    out->diag.detail = "error status with legal verdict";
    return LV_OK;
}

static lv_err cb_invalid_verdict(void *opaque, const lv_judge_request *request,
                                 lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    (void)request;
    atomic_fetch_add(&ctx->calls, 1);
    out->verdict = (lv_tri)7;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->diag.status = LV_OK;
    out->diag.component = "test.decider.invalid";
    out->diag.detail = "verdict=7";
    return LV_OK;
}

static lv_err cb_no_touch(void *opaque, const lv_judge_request *request,
                          lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    (void)request;
    (void)out;
    atomic_fetch_add(&ctx->calls, 1);
    return LV_OK;
}

static lv_err cb_problem_with_error_status(void *opaque,
                                           const lv_judge_request *request,
                                           lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    (void)request;
    atomic_fetch_add(&ctx->calls, 1);
    out->verdict = LV_TRI_PROBLEM;
    out->status = LV_E_INTERNAL;
    out->reason = LV_REASON_CHECKER_FAILED;
    out->diag.status = LV_E_INTERNAL;
    out->diag.reason = LV_REASON_CHECKER_FAILED;
    out->diag.component = "test.decider.problem_error";
    return LV_OK;
}

static lv_err cb_rc_differs_from_status(void *opaque,
                                        const lv_judge_request *request,
                                        lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    (void)request;
    atomic_fetch_add(&ctx->calls, 1);
    out->verdict = LV_TRI_PROBLEM;
    out->status = LV_E_OUT_OF_SCOPE;
    out->reason = LV_REASON_OUT_OF_SCOPE;
    out->diag.status = LV_E_OUT_OF_SCOPE;
    out->diag.reason = LV_REASON_OUT_OF_SCOPE;
    out->diag.component = "test.decider.mixed";
    return LV_E_INTERNAL;
}

static lv_err cb_reentrant(void *opaque, const lv_judge_request *request,
                           lv_verdict *out)
{
    dec_ctx *ctx = (dec_ctx *)opaque;
    lv_diag diag;
    lv_verdict inner;
    lv_judge_request inner_request;

    atomic_fetch_add(&ctx->calls, 1);
    if (ctx->recursion_depth == 0) {
        /* Re-enter bind/unbind while this very callback is running. */
        ctx->recursion_depth = 1;
        ctx->reentrant_unbind_rc =
            lvmps_judge_unbind(ctx->judge, request->judge_kind, &diag);
        {
            lv_decider other = {0};
            other.api_version = LVMPS_DECIDER_API_VERSION;
            other.judge_kind = (request->judge_kind == LV_JUDGE_TYPE)
                                   ? LV_JUDGE_CONSTRAINT
                                   : LV_JUDGE_TYPE;
            other.id = "reentrant.other";
            other.id_hash = lvmps_fnv1a64(other.id, strlen(other.id));
            other.decide = cb_legal;
            other.ctx = ctx;
            ctx->reentrant_bind_rc = lvmps_judge_bind(ctx->judge, &other, &diag);
        }
        inner_request = *request;
        inner_request.judge_kind = request->judge_kind;
        memset(&inner, 0xEE, sizeof(inner));
        ctx->reentrant_decide_rc =
            lvmps_judge_decide(ctx->judge, &inner_request, &inner, &diag);
        ctx->reentrant_verdict = inner.verdict;
        ctx->recursion_depth = 0;
    }
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

static lv_decider make_decider(uint32_t kind, const char *id,
                               lv_err (*fn)(void *, const lv_judge_request *,
                                            lv_verdict *),
                               void *ctx)
{
    lv_decider decider;
    memset(&decider, 0, sizeof(decider));
    decider.api_version = LVMPS_DECIDER_API_VERSION;
    decider.judge_kind = kind;
    decider.version = 7u;
    decider.flags = 0;
    decider.id = id;
    decider.id_hash = lvmps_fnv1a64(id, strlen(id));
    decider.ctx = ctx;
    decider.decide = fn;
    return decider;
}

static lv_judge_request make_request(uint32_t kind, uint32_t mode)
{
    lv_judge_request request;
    memset(&request, 0, sizeof(request));
    request.judge_kind = kind;
    request.view_codec = 1u;
    request.view.ptr = (const uint8_t *)"view-bytes";
    request.view.len = 10u;
    request.facts_codec = 1u;
    request.mode = mode;
    request.facts.ptr = (const uint8_t *)"facts";
    request.facts.len = 5u;
    request.budget.steps = 1000u;
    request.budget.bytes = 4096u;
    request.budget.depth = 8u;
    request.budget.flags = 3u;
    request.op.issuance_domain = 11u;
    request.op.boot_generation = 22u;
    request.op.sequence = 33u;
    request.subject.realm = 1u;
    request.subject.instance = 2u;
    request.subject.generation = 3u;
    return request;
}

static int initialize_judge(lv_judge **judge)
{
    *judge = new_judge();
    if (*judge == NULL) {
        FP_CHECK(0, "judge create failed");
        return 0;
    }
    return 1;
}

static void test_create_and_bind(void)
{
    lv_judge *judge = NULL;
    lv_judge *second = NULL;
    lv_decider decider;
    lv_diag diag;
    lv_err rc;
    dec_ctx ctx;
    size_t used_after_first;

    memset(&ctx, 0, sizeof(ctx));
    memset(&diag, 0, sizeof(diag));

    rc = lvmps_judge_create(NULL, &judge);
    FP_CHECK(rc == LV_E_INTERNAL, "create NULL arena rc=%u", rc);
    if (!reset_arena(LVMPS_ARENA_MIN_SIZE)) {
        FP_CHECK(0, "small arena create failed");
        return;
    }
    rc = lvmps_judge_create(g_arena, NULL);
    FP_CHECK(rc == LV_E_INTERNAL, "create NULL out rc=%u", rc);
    rc = lvmps_judge_create(g_arena, &judge);
    FP_CHECK(rc == LV_OK && judge != NULL, "create judge rc=%u", rc);
    if (rc != LV_OK) {
        return;
    }
    used_after_first = lvmps_arena_used(g_arena);
    rc = lvmps_judge_create(g_arena, &second);
    FP_CHECK(rc == LV_E_ARENA_FULL && second == NULL,
             "second judge in minimum arena rc=%u", rc);
    FP_CHECK(lvmps_arena_used(g_arena) == used_after_first,
             "failed judge create must rewind arena");

    /* bind validation */
    decider = make_decider(LV_JUDGE_TYPE, "type.decider", cb_legal, &ctx);
    rc = lvmps_judge_bind(NULL, &decider, &diag);
    FP_CHECK(rc == LV_E_INTERNAL && diag.status == LV_E_INTERNAL &&
                 diag.reason == LV_REASON_INTERNAL,
             "bind NULL judge rc=%u", rc);
    rc = lvmps_judge_bind(judge, NULL, &diag);
    FP_CHECK(rc == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
             "bind NULL decider rc=%u", rc);

    {
        lv_decider bad = decider;
        bad.api_version = 0;
        rc = lvmps_judge_bind(judge, &bad, &diag);
        FP_CHECK(rc == LV_E_TYPE_MISMATCH &&
                     diag.status == LV_E_TYPE_MISMATCH &&
                     diag.reason == LV_REASON_ABI_INCOMPATIBLE,
                 "bind api 0 rc=%u reason=%u", rc, diag.reason);
        bad = decider;
        bad.api_version = LVMPS_DECIDER_API_VERSION + 1u;
        rc = lvmps_judge_bind(judge, &bad, &diag);
        FP_CHECK(rc == LV_E_TYPE_MISMATCH &&
                     diag.reason == LV_REASON_ABI_INCOMPATIBLE,
                 "bind api future rc=%u reason=%u", rc, diag.reason);
        bad = decider;
        bad.judge_kind = 0;
        rc = lvmps_judge_bind(judge, &bad, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
                 "bind bad kind 0 rc=%u", rc);
        bad = decider;
        bad.judge_kind = 9;
        rc = lvmps_judge_bind(judge, &bad, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
                 "bind bad kind 9 rc=%u", rc);
        bad = decider;
        bad.id = NULL;
        rc = lvmps_judge_bind(judge, &bad, &diag);
        FP_CHECK(rc == LV_E_INTERNAL, "bind NULL id rc=%u", rc);
        bad = decider;
        bad.id = "";
        rc = lvmps_judge_bind(judge, &bad, &diag);
        FP_CHECK(rc == LV_E_INTERNAL, "bind empty id rc=%u", rc);
        bad = decider;
        bad.id_hash ^= 1u;
        rc = lvmps_judge_bind(judge, &bad, &diag);
        FP_CHECK(rc == LV_E_TYPE_MISMATCH &&
                     diag.reason == LV_REASON_TYPE_MISMATCH,
                 "bind id hash mismatch rc=%u reason=%u", rc, diag.reason);
        bad = decider;
        bad.decide = NULL;
        rc = lvmps_judge_bind(judge, &bad, &diag);
        FP_CHECK(rc == LV_E_INTERNAL, "bind NULL decide rc=%u", rc);
    }

    rc = lvmps_judge_bind(judge, &decider, &diag);
    FP_CHECK(rc == LV_OK && diag.status == LV_OK && diag.reason == LV_REASON_NONE,
             "bind type decider rc=%u", rc);
    /* Duplicate binding for the same kind is rejected, even with same id. */
    rc = lvmps_judge_bind(judge, &decider, &diag);
    FP_CHECK(rc == LV_E_TYPE_MISMATCH &&
                 diag.reason == LV_REASON_TYPE_MISMATCH,
             "duplicate bind rc=%u reason=%u", rc, diag.reason);
    {
        lv_decider other = make_decider(LV_JUDGE_TYPE, "type.decider.2",
                                        cb_legal, &ctx);
        rc = lvmps_judge_bind(judge, &other, &diag);
        FP_CHECK(rc == LV_E_TYPE_MISMATCH, "duplicate bind other id rc=%u", rc);
    }

    /* unbind validation */
    rc = lvmps_judge_unbind(NULL, LV_JUDGE_TYPE, &diag);
    FP_CHECK(rc == LV_E_INTERNAL, "unbind NULL judge rc=%u", rc);
    rc = lvmps_judge_unbind(judge, 0, &diag);
    FP_CHECK(rc == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
             "unbind bad kind rc=%u", rc);
    rc = lvmps_judge_unbind(judge, LV_JUDGE_CONSTRAINT, &diag);
    FP_CHECK(rc == LV_E_STALE_HANDLE &&
                 diag.status == LV_E_STALE_HANDLE &&
                 diag.reason == LV_REASON_BINDING_STALE,
             "unbind unbound rc=%u reason=%u", rc, diag.reason);
    rc = lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag);
    FP_CHECK(rc == LV_OK, "unbind bound rc=%u", rc);
    rc = lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag);
    FP_CHECK(rc == LV_E_STALE_HANDLE, "double unbind rc=%u", rc);
    /* Rebind after unbind is allowed. */
    rc = lvmps_judge_bind(judge, &decider, &diag);
    FP_CHECK(rc == LV_OK, "rebind after unbind rc=%u", rc);
}

static void test_decide_missing_and_passthrough(void)
{
    lv_judge *judge = NULL;
    lv_judge_request request;
    lv_verdict verdict;
    lv_diag diag;
    dec_ctx ctx;
    lv_decider decider;
    lv_err rc;

    memset(&ctx, 0, sizeof(ctx));
    if (!initialize_judge(&judge)) {
        return;
    }
    ctx.judge = judge;
    request = make_request(LV_JUDGE_TYPE, LV_MODE_RESTRICTED);
    memset(&verdict, 0xEE, sizeof(verdict));
    memset(&diag, 0xEE, sizeof(diag));
    rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
    FP_CHECK(rc == LV_E_UNJUDGED, "missing decider rc=%u", rc);
    FP_CHECK(verdict.verdict == LV_TRI_UNDECIDABLE,
             "missing decider verdict=%d", (int)verdict.verdict);
    FP_CHECK(verdict.reason == LV_REASON_CHECKER_UNAVAILABLE,
             "missing decider verdict reason=%u", verdict.reason);
    FP_CHECK(verdict.status == LV_E_UNJUDGED, "missing decider status=%u",
             verdict.status);
    FP_CHECK(diag.status == LV_E_UNJUDGED &&
                 diag.reason == LV_REASON_CHECKER_UNAVAILABLE &&
                 diag.component != NULL,
             "missing decider diag status=%u reason=%u", diag.status, diag.reason);
    FP_CHECK(verdict.evidence.kind == LV_EVIDENCE_NONE && verdict.evidence.data == NULL,
             "missing decider evidence is empty");

    /* Bind only TYPE; a CONSTRAINT request still misses without invoking it. */
    decider = make_decider(LV_JUDGE_TYPE, "type.only", cb_legal, &ctx);
    FP_CHECK(lvmps_judge_bind(judge, &decider, &diag) == LV_OK, "bind type only");
    {
        lv_judge_request creq = make_request(LV_JUDGE_CONSTRAINT,
                                             LV_MODE_RESTRICTED);
        rc = lvmps_judge_decide(judge, &creq, &verdict, &diag);
        FP_CHECK(rc == LV_E_UNJUDGED && verdict.verdict == LV_TRI_UNDECIDABLE &&
                     diag.reason == LV_REASON_CHECKER_UNAVAILABLE,
                 "other-kind decider not used rc=%u", rc);
        FP_CHECK(atomic_load(&ctx.calls) == 0u,
                 "missing-kind decide invoked no callback");
    }

    /* LEGAL pass-through with evidence/diag preservation and request capture. */
    ctx.capture = 1;
    rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
    FP_CHECK(rc == LV_OK, "legal decide rc=%u", rc);
    FP_CHECK(verdict.verdict == LV_TRI_LEGAL && verdict.status == LV_OK &&
                 verdict.reason == LV_REASON_NONE && verdict.flags == 5u,
             "legal verdict passthrough");
    FP_CHECK(verdict.evidence.kind == LV_EVIDENCE_CIC &&
                 verdict.evidence.version == 9u &&
                 verdict.evidence.data == g_evidence_bytes &&
                 verdict.evidence.len == 4u &&
                 verdict.evidence.digest ==
                     lvmps_fnv1a64(g_evidence_bytes, 4u),
             "evidence passthrough");
    FP_CHECK(verdict.diag.component != NULL &&
                 strcmp(verdict.diag.component, "test.decider.ok") == 0 &&
                 verdict.diag.component_version == 3u &&
                 verdict.diag.detail != NULL &&
                 strcmp(verdict.diag.detail, "accepted") == 0 &&
                 diag.component != NULL &&
                 strcmp(diag.component, "test.decider.ok") == 0 &&
                 diag.status == LV_OK && diag.reason == LV_REASON_NONE,
             "diag passthrough to verdict and out_diag");
    FP_CHECK(atomic_load(&ctx.calls) == 1u, "callback invoked once");
    FP_CHECK(ctx.last_request == &request, "decider received caller request");
    FP_CHECK(ctx.captured.budget.steps == 1000u &&
                 ctx.captured.budget.bytes == 4096u &&
                 ctx.captured.budget.depth == 8u &&
                 ctx.captured.budget.flags == 3u &&
                 ctx.captured.view_codec == 1u &&
                 ctx.captured.facts_codec == 1u &&
                 ctx.captured.view.len == 10u &&
                 ctx.captured.facts.len == 5u &&
                 ctx.captured.mode == LV_MODE_RESTRICTED &&
                 ctx.captured.op.sequence == 33u &&
                 ctx.captured.subject.generation == 3u,
             "request fields forwarded unchanged");

    /* PROBLEM with status LV_OK returns LV_OK (caller rejects). */
    {
        lv_decider problem = make_decider(LV_JUDGE_TYPE, "type.problem",
                                          cb_problem, &ctx);
        FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
                 "unbind legal");
        FP_CHECK(lvmps_judge_bind(judge, &problem, &diag) == LV_OK,
                 "bind problem");
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_OK && verdict.verdict == LV_TRI_PROBLEM &&
                     verdict.status == LV_OK &&
                     verdict.reason == LV_REASON_OUT_OF_SCOPE,
                 "PROBLEM is returned with LV_OK rc=%u verdict=%d", rc,
                 (int)verdict.verdict);
        FP_CHECK(diag.reason == LV_REASON_OUT_OF_SCOPE,
                 "PROBLEM diag reason preserved: %u", diag.reason);
    }

    /* Budget exhaustion: UNDECIDABLE + BUDGET_EXHAUSTED never upgraded. */
    {
        lv_decider budget = make_decider(LV_JUDGE_TYPE, "type.budget",
                                         cb_budget, &ctx);
        FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
                 "unbind problem");
        FP_CHECK(lvmps_judge_bind(judge, &budget, &diag) == LV_OK,
                 "bind budget");
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_OK && verdict.verdict == LV_TRI_UNDECIDABLE &&
                     verdict.status == LV_OK &&
                     verdict.reason == LV_REASON_BUDGET_EXHAUSTED,
                 "budget verdict rc=%u verdict=%d reason=%u", rc,
                 (int)verdict.verdict, verdict.reason);
        FP_CHECK(diag.budget_kind == LV_BUDGET_STEPS &&
                     diag.reason == LV_REASON_BUDGET_EXHAUSTED,
                 "budget diag preserved kind=%u reason=%u", diag.budget_kind,
                 diag.reason);
    }

    /* UNDECIDABLE with no reason stays as reported (never upgraded). */
    {
        lv_decider undec = make_decider(LV_JUDGE_TYPE, "type.undec",
                                        cb_undecidable_no_reason, &ctx);
        FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
                 "unbind budget");
        FP_CHECK(lvmps_judge_bind(judge, &undec, &diag) == LV_OK,
                 "bind undecidable");
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_OK && verdict.verdict == LV_TRI_UNDECIDABLE &&
                     verdict.status == LV_OK && verdict.reason == LV_REASON_NONE,
                 "bare UNDECIDABLE passthrough rc=%u verdict=%d", rc,
                 (int)verdict.verdict);
    }
}

static void test_decider_errors_fail_closed(void)
{
    lv_judge *judge = NULL;
    lv_judge_request request;
    lv_verdict verdict;
    lv_diag diag;
    dec_ctx ctx;
    lv_err rc;

    memset(&ctx, 0, sizeof(ctx));
    if (!initialize_judge(&judge)) {
        return;
    }
    request = make_request(LV_JUDGE_TYPE, LV_MODE_RESTRICTED);

    /* Decider error is propagated; verdict forced to UNDECIDABLE; diag kept. */
    {
        lv_decider d = make_decider(LV_JUDGE_TYPE, "err", cb_error, &ctx);
        FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind err");
        memset(&verdict, 0xEE, sizeof(verdict));
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_E_INTERNAL, "error propagated rc=%u", rc);
        FP_CHECK(verdict.verdict == LV_TRI_UNDECIDABLE &&
                     verdict.status == LV_E_INTERNAL &&
                     verdict.reason == LV_REASON_CHECKER_FAILED,
                 "error verdict fail-closed v=%d st=%u r=%u",
                 (int)verdict.verdict, verdict.status, verdict.reason);
        FP_CHECK(verdict.diag.component != NULL &&
                     strcmp(verdict.diag.component, "test.decider.error") == 0 &&
                     verdict.diag.component_version == 4u &&
                     verdict.diag.detail != NULL &&
                     strcmp(verdict.diag.detail, "decider exploded") == 0,
                 "decider diag preserved");
        FP_CHECK(diag.status == LV_E_INTERNAL &&
                     diag.reason == LV_REASON_CHECKER_FAILED &&
                     diag.component != NULL &&
                     strcmp(diag.component, "test.decider.error") == 0,
                 "out_diag mirrors decider diag");
        FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
                 "unbind err");
    }

    /* Error return while claiming LEGAL: never yields LEGAL. */
    {
        lv_decider d = make_decider(LV_JUDGE_TYPE, "err.legal", cb_error_but_legal,
                                    &ctx);
        FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind err.legal");
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_E_UNJUDGED, "err.legal rc=%u", rc);
        FP_CHECK(verdict.verdict == LV_TRI_UNDECIDABLE &&
                     verdict.status == LV_E_UNJUDGED,
                 "LEGAL on error forced to UNDECIDABLE");
        FP_CHECK(diag.component != NULL &&
                     strcmp(diag.component, "test.decider.bad") == 0 &&
                     diag.detail != NULL,
                 "failing decider diag preserved");
        FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
                 "unbind err.legal");
    }

    /* LV_OK return but out->status is an error, with LEGAL verdict. */
    {
        lv_decider d = make_decider(LV_JUDGE_TYPE, "status.error",
                                    cb_legal_with_error_status, &ctx);
        FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind status.error");
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_E_UNJUDGED, "status.error rc=%u", rc);
        FP_CHECK(verdict.verdict == LV_TRI_UNDECIDABLE &&
                     verdict.status == LV_E_UNJUDGED &&
                     verdict.reason == LV_REASON_CHECKER_FAILED,
                 "error status on LEGAL fails closed");
        FP_CHECK(diag.status == LV_E_UNJUDGED &&
                     diag.reason == LV_REASON_CHECKER_FAILED &&
                     diag.component != NULL &&
                     strcmp(diag.component, "test.decider.status") == 0,
                 "error status diag preserved");
        FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
                 "unbind status.error");
    }

    /* Invalid verdict enumerator with status LV_OK. */
    {
        lv_decider d = make_decider(LV_JUDGE_TYPE, "invalid",
                                    cb_invalid_verdict, &ctx);
        FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind invalid");
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_E_UNJUDGED, "invalid verdict rc=%u", rc);
        FP_CHECK(verdict.verdict == LV_TRI_UNDECIDABLE &&
                     verdict.status == LV_E_UNJUDGED &&
                     verdict.reason == LV_REASON_CHECKER_FAILED,
                 "invalid verdict fail-closed v=%d st=%u r=%u",
                 (int)verdict.verdict, verdict.status, verdict.reason);
        FP_CHECK(diag.status == LV_E_UNJUDGED &&
                     diag.reason == LV_REASON_CHECKER_FAILED &&
                     diag.component != NULL &&
                     strcmp(diag.component, "test.decider.invalid") == 0,
                 "invalid verdict diag preserved");
        FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
                 "unbind invalid");
    }

    /* Decider that leaves *out untouched and returns LV_OK. */
    {
        lv_decider d = make_decider(LV_JUDGE_TYPE, "no.touch", cb_no_touch, &ctx);
        FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind no.touch");
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_E_UNJUDGED, "no-touch decider rc=%u", rc);
        FP_CHECK(verdict.verdict == LV_TRI_UNDECIDABLE &&
                     verdict.status == LV_E_UNJUDGED,
                 "no-touch decider fails closed");
        FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
                 "unbind no.touch");
    }

    /* PROBLEM verdict paired with an error status is still an error. */
    {
        lv_decider d = make_decider(LV_JUDGE_TYPE, "problem.error",
                                    cb_problem_with_error_status, &ctx);
        FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind problem.error");
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_E_INTERNAL, "problem.error rc=%u", rc);
        FP_CHECK(verdict.verdict == LV_TRI_UNDECIDABLE &&
                     verdict.status == LV_E_INTERNAL &&
                     verdict.reason == LV_REASON_CHECKER_FAILED,
                 "error status dominates PROBLEM verdict");
        FP_CHECK(diag.component != NULL &&
                     strcmp(diag.component, "test.decider.problem_error") == 0,
                 "problem.error diag preserved");
        FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
                 "unbind problem.error");
    }

    /* Callback return code differs from out->status: callback return wins. */
    {
        lv_decider d = make_decider(LV_JUDGE_TYPE, "mixed",
                                    cb_rc_differs_from_status, &ctx);
        FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind mixed");
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_E_INTERNAL, "mixed rc=%u", rc);
        FP_CHECK(verdict.verdict == LV_TRI_UNDECIDABLE &&
                     verdict.status == LV_E_INTERNAL,
                 "callback return code propagated, verdict fail-closed");
        FP_CHECK(diag.component != NULL &&
                     strcmp(diag.component, "test.decider.mixed") == 0,
                 "mixed diag preserved");
        FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
                 "unbind mixed");
    }

    /* Callback failure is not sticky: a good decider can be bound after. */
    {
        lv_decider good = make_decider(LV_JUDGE_TYPE, "good.after",
                                       cb_legal, &ctx);
        FP_CHECK(lvmps_judge_bind(judge, &good, &diag) == LV_OK, "bind good");
        rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
        FP_CHECK(rc == LV_OK && verdict.verdict == LV_TRI_LEGAL &&
                     verdict.status == LV_OK,
                 "good decider after failures rc=%u", rc);
    }
}

static void test_request_validation(void)
{
    lv_judge *judge = NULL;
    lv_judge_request request;
    lv_verdict verdict;
    lv_diag diag;
    dec_ctx ctx;
    lv_decider d;
    lv_err rc;

    memset(&ctx, 0, sizeof(ctx));
    if (!initialize_judge(&judge)) {
        return;
    }
    d = make_decider(LV_JUDGE_TYPE, "validate", cb_legal, &ctx);
    FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind validate");
    request = make_request(LV_JUDGE_TYPE, LV_MODE_RESTRICTED);

    rc = lvmps_judge_decide(NULL, &request, &verdict, &diag);
    FP_CHECK(rc == LV_E_INTERNAL && verdict.verdict == LV_TRI_UNDECIDABLE &&
                 verdict.status == LV_E_INTERNAL &&
                 diag.status == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
             "NULL judge rc=%u", rc);
    rc = lvmps_judge_decide(judge, NULL, &verdict, &diag);
    FP_CHECK(rc == LV_E_INTERNAL && verdict.verdict == LV_TRI_UNDECIDABLE &&
                 diag.status == LV_E_INTERNAL,
             "NULL request rc=%u", rc);
    rc = lvmps_judge_decide(judge, &request, NULL, &diag);
    FP_CHECK(rc == LV_E_INTERNAL && diag.status == LV_E_INTERNAL,
             "NULL out rc=%u", rc);
    rc = lvmps_judge_decide(NULL, NULL, &verdict, NULL);
    FP_CHECK(rc == LV_E_INTERNAL && verdict.verdict == LV_TRI_UNDECIDABLE &&
                 verdict.status == LV_E_INTERNAL,
             "NULL judge+request with NULL diag rc=%u", rc);

    {
        lv_judge_request bad = request;
        bad.judge_kind = 0;
        rc = lvmps_judge_decide(judge, &bad, &verdict, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && verdict.verdict == LV_TRI_UNDECIDABLE &&
                     diag.reason == LV_REASON_INTERNAL,
                 "bad kind 0 rc=%u", rc);
        bad = request;
        bad.judge_kind = 3;
        rc = lvmps_judge_decide(judge, &bad, &verdict, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
                 "bad kind 3 rc=%u", rc);
        bad = request;
        bad.mode = 2;
        rc = lvmps_judge_decide(judge, &bad, &verdict, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
                 "bad mode 2 rc=%u", rc);
        bad = request;
        bad.mode = LVMPS_MODE_ANY;
        rc = lvmps_judge_decide(judge, &bad, &verdict, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
                 "mode ANY is not a request mode rc=%u", rc);
        bad = request;
        bad.reserved = 1;
        rc = lvmps_judge_decide(judge, &bad, &verdict, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
                 "non-zero reserved rc=%u", rc);
        bad = request;
        bad.view.ptr = NULL;
        bad.view.len = 3;
        rc = lvmps_judge_decide(judge, &bad, &verdict, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
                 "NULL view with len>0 rc=%u", rc);
        bad = request;
        bad.facts.ptr = NULL;
        bad.facts.len = 1;
        rc = lvmps_judge_decide(judge, &bad, &verdict, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
                 "NULL facts with len>0 rc=%u", rc);
        FP_CHECK(atomic_load(&ctx.calls) == 0u,
                 "invalid requests must not invoke callback");
        FP_CHECK(verdict.verdict == LV_TRI_UNDECIDABLE,
                 "invalid request verdict fail-closed");
    }

    /* Empty slices with NULL pointers are well formed; nonzero flags are
     * forwarded, not rejected. */
    {
        lv_judge_request ok = request;
        ok.view.ptr = NULL;
        ok.view.len = 0;
        ok.facts.ptr = NULL;
        ok.facts.len = 0;
        ok.flags = 0x55u;
        fp_test_watchdog(10);
        rc = lvmps_judge_decide(judge, &ok, &verdict, &diag);
        fp_test_watchdog_cancel();
        FP_CHECK(rc == LV_OK && verdict.verdict == LV_TRI_LEGAL,
                 "empty slices + flags accepted rc=%u", rc);
        FP_CHECK(atomic_load(&ctx.calls) == 1u, "callback called for valid req");
    }
}

static void test_reentrancy(void)
{
    lv_judge *judge = NULL;
    lv_judge_request request;
    lv_verdict verdict;
    lv_diag diag;
    dec_ctx ctx;
    lv_decider d;
    lv_err rc;

    memset(&ctx, 0, sizeof(ctx));
    if (!initialize_judge(&judge)) {
        return;
    }
    ctx.judge = judge;
    d = make_decider(LV_JUDGE_TYPE, "reentrant", cb_reentrant, &ctx);
    FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind reentrant");
    request = make_request(LV_JUDGE_TYPE, LV_MODE_RESTRICTED);

    fp_test_watchdog(15);
    rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
    fp_test_watchdog_cancel();
    FP_CHECK(rc == LV_OK && verdict.verdict == LV_TRI_LEGAL,
             "reentrant callback decide rc=%u", rc);
    FP_CHECK(ctx.reentrant_unbind_rc == LV_OK,
             "callback could unbind itself without deadlock: rc=%u",
             ctx.reentrant_unbind_rc);
    FP_CHECK(ctx.reentrant_bind_rc == LV_OK,
             "callback could bind the other kind: rc=%u", ctx.reentrant_bind_rc);
    /* The callback's recursive decide happened after it unbound its own kind,
     * so it must have failed closed with CHECKER_UNAVAILABLE. */
    FP_CHECK(ctx.reentrant_decide_rc == LV_E_UNJUDGED &&
                 ctx.reentrant_verdict == LV_TRI_UNDECIDABLE,
             "recursive decide after unbind fail-closed rc=%u verdict=%d",
             ctx.reentrant_decide_rc, (int)ctx.reentrant_verdict);
    FP_CHECK(atomic_load(&ctx.calls) == 1u,
             "reentrant recursive decide did not re-enter unbound decider");

    /* The type binding is gone; the constraint binding made by the callback is
     * present. */
    rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
    FP_CHECK(rc == LV_E_UNJUDGED &&
                 diag.reason == LV_REASON_CHECKER_UNAVAILABLE,
             "post-reentrancy type decide misses rc=%u", rc);
    {
        lv_judge_request creq = make_request(LV_JUDGE_CONSTRAINT,
                                             LV_MODE_RESTRICTED);
        rc = lvmps_judge_decide(judge, &creq, &verdict, &diag);
        FP_CHECK(rc == LV_OK && verdict.verdict == LV_TRI_LEGAL,
                 "constraint decider bound inside callback works rc=%u", rc);
    }
}

typedef struct lockfree_ctx {
    atomic_int in_callback;
    atomic_int release_callback;
    atomic_uint calls;
} lockfree_ctx;

static lv_err cb_lockfree(void *opaque, const lv_judge_request *request,
                          lv_verdict *out)
{
    lockfree_ctx *ctx = (lockfree_ctx *)opaque;
    int spins = 0;
    (void)request;
    atomic_fetch_add(&ctx->calls, 1);
    atomic_store_explicit(&ctx->in_callback, 1, memory_order_release);
    while (atomic_load_explicit(&ctx->release_callback, memory_order_acquire) == 0 &&
           spins < 3000) {
        fp_test_sleep_ms(1);
        spins++;
    }
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

static void *lockfree_decide_thread(void *opaque)
{
    lv_judge *judge = (lv_judge *)opaque;
    lv_judge_request request = make_request(LV_JUDGE_TYPE, LV_MODE_RESTRICTED);
    lv_verdict verdict;
    lv_diag diag;

    memset(&verdict, 0, sizeof(verdict));
    (void)lvmps_judge_decide(judge, &request, &verdict, &diag);
    return NULL;
}

static void test_callback_not_under_lock(void)
{
    lv_judge *judge = NULL;
    lv_decider d;
    lockfree_ctx ctx;
    pthread_t decider_thread;
    lv_diag diag;
    int spins = 0;

    memset(&ctx, 0, sizeof(ctx));
    if (!initialize_judge(&judge)) {
        return;
    }
    d = make_decider(LV_JUDGE_TYPE, "lockfree", cb_lockfree, &ctx);
    FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind lockfree");

    fp_test_watchdog(15);
    FP_CHECK(pthread_create(&decider_thread, NULL, lockfree_decide_thread,
                            judge) == 0,
             "create decide thread");
    while (atomic_load_explicit(&ctx.in_callback, memory_order_acquire) == 0 &&
           spins < 3000) {
        fp_test_sleep_ms(1);
        spins++;
    }
    FP_CHECK(atomic_load(&ctx.in_callback) == 1, "callback started");
    /* If decide held the judge lock across the callback, this unbind would
     * block until the callback's spin timeout, and the callback spin only ends
     * when release_callback is set here. */
    FP_CHECK(lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &diag) == LV_OK,
             "unbind completes while callback is running (no lock held)");
    atomic_store_explicit(&ctx.release_callback, 1, memory_order_release);
    (void)pthread_join(decider_thread, NULL);
    fp_test_watchdog_cancel();
    FP_CHECK(atomic_load(&ctx.calls) == 1u, "callback ran once");
}

typedef struct toggle_arg {
    lv_judge *judge;
    dec_ctx *cb_ctx;
    atomic_int stop;
    atomic_uint bind_rc_bad;
    atomic_uint toggles;
} toggle_arg;

static void *toggle_bind_thread(void *opaque)
{
    toggle_arg *arg = (toggle_arg *)opaque;
    lv_decider d;

    memset(&d, 0, sizeof(d));
    d.api_version = LVMPS_DECIDER_API_VERSION;
    d.judge_kind = LV_JUDGE_TYPE;
    d.version = 1u;
    d.id = "toggle.decider";
    d.id_hash = lvmps_fnv1a64(d.id, strlen(d.id));
    d.decide = cb_legal;
    d.ctx = arg->cb_ctx;
    while (atomic_load_explicit(&arg->stop, memory_order_acquire) == 0) {
        lv_diag diag;
        lv_err rc = lvmps_judge_unbind(arg->judge, LV_JUDGE_TYPE, &diag);
        if (rc != LV_OK && rc != LV_E_STALE_HANDLE) {
            atomic_fetch_add(&arg->bind_rc_bad, 1);
        }
        rc = lvmps_judge_bind(arg->judge, &d, &diag);
        if (rc != LV_OK && rc != LV_E_TYPE_MISMATCH) {
            atomic_fetch_add(&arg->bind_rc_bad, 1);
        }
        atomic_fetch_add(&arg->toggles, 1);
    }
    return NULL;
}

typedef struct race_decide_arg {
    lv_judge *judge;
    unsigned iterations;
    atomic_uint bad;
    atomic_uint ok_legal;
    atomic_uint unjudged;
} race_decide_arg;

static void *race_decide_thread(void *opaque)
{
    race_decide_arg *arg = (race_decide_arg *)opaque;
    lv_judge_request request = make_request(LV_JUDGE_TYPE, LV_MODE_RESTRICTED);
    unsigned i;

    for (i = 0; i < arg->iterations; ++i) {
        lv_verdict verdict;
        lv_diag diag;
        lv_err rc;
        memset(&verdict, 0xEE, sizeof(verdict));
        memset(&diag, 0xEE, sizeof(diag));
        rc = lvmps_judge_decide(arg->judge, &request, &verdict, &diag);
        if (rc == LV_OK) {
            if (verdict.verdict != LV_TRI_LEGAL || verdict.status != LV_OK ||
                verdict.reason != LV_REASON_NONE) {
                atomic_fetch_add(&arg->bad, 1);
            }
            atomic_fetch_add(&arg->ok_legal, 1);
        } else if (rc == LV_E_UNJUDGED) {
            if (verdict.verdict != LV_TRI_UNDECIDABLE ||
                verdict.status != LV_E_UNJUDGED ||
                verdict.reason != LV_REASON_CHECKER_UNAVAILABLE ||
                verdict.diag.reason != LV_REASON_CHECKER_UNAVAILABLE ||
                diag.status != LV_E_UNJUDGED ||
                diag.reason != LV_REASON_CHECKER_UNAVAILABLE) {
                atomic_fetch_add(&arg->bad, 1);
            }
            atomic_fetch_add(&arg->unjudged, 1);
        } else {
            atomic_fetch_add(&arg->bad, 1);
        }
    }
    return NULL;
}

static void test_concurrent_bind_decide(void)
{
    enum { DECIDERS = 4, ITERATIONS = 1500 };
    lv_judge *judge = NULL;
    dec_ctx ctx;
    lv_decider d;
    lv_diag diag;
    pthread_t decider_threads[DECIDERS];
    pthread_t toggler;
    toggle_arg targ;
    race_decide_arg rargs[DECIDERS];
    unsigned i;
    unsigned bad = 0;
    unsigned ok_legal = 0;
    unsigned unjudged = 0;

    memset(&ctx, 0, sizeof(ctx));
    if (!initialize_judge(&judge)) {
        return;
    }
    d = make_decider(LV_JUDGE_TYPE, "race", cb_legal, &ctx);
    FP_CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind race");

    memset(&targ, 0, sizeof(targ));
    targ.judge = judge;
    targ.cb_ctx = &ctx;
    atomic_init(&targ.stop, 0);
    atomic_init(&targ.bind_rc_bad, 0);
    atomic_init(&targ.toggles, 0);

    for (i = 0; i < DECIDERS; ++i) {
        memset(&rargs[i], 0, sizeof(rargs[i]));
        rargs[i].judge = judge;
        rargs[i].iterations = ITERATIONS;
        atomic_init(&rargs[i].bad, 0);
        atomic_init(&rargs[i].ok_legal, 0);
        atomic_init(&rargs[i].unjudged, 0);
    }
    fp_test_watchdog(30);
    FP_CHECK(pthread_create(&toggler, NULL, toggle_bind_thread, &targ) == 0,
             "create toggler");
    for (i = 0; i < DECIDERS; ++i) {
        FP_CHECK(pthread_create(&decider_threads[i], NULL, race_decide_thread,
                                &rargs[i]) == 0,
                 "create decide %u", i);
    }
    for (i = 0; i < DECIDERS; ++i) {
        (void)pthread_join(decider_threads[i], NULL);
    }
    atomic_store_explicit(&targ.stop, 1, memory_order_release);
    (void)pthread_join(toggler, NULL);
    fp_test_watchdog_cancel();

    for (i = 0; i < DECIDERS; ++i) {
        bad += atomic_load(&rargs[i].bad);
        ok_legal += atomic_load(&rargs[i].ok_legal);
        unjudged += atomic_load(&rargs[i].unjudged);
    }
    FP_CHECK(bad == 0, "raced decides produced only fail-closed outcomes: bad=%u",
             bad);
    FP_CHECK(ok_legal > 0, "some decides succeeded with LEGAL");
    FP_CHECK(atomic_load(&targ.bind_rc_bad) == 0,
             "bind/unbind race errors=%u", atomic_load(&targ.bind_rc_bad));
    FP_CHECK(atomic_load(&targ.toggles) > 0, "toggler made progress");
    (void)unjudged;
}

int main(void)
{
    test_create_and_bind();
    test_decide_missing_and_passthrough();
    test_decider_errors_fail_closed();
    test_request_validation();
    test_reentrancy();
    test_callback_not_under_lock();
    test_concurrent_bind_decide();
    return fp_test_done("judge_decide");
}

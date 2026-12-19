/* LVMPS-NEG: reason=CHECKER_UNAVAILABLE exit=1 side_effect=0 */
/* M0.A1 negative: a missing decider for the requested judge kind is never a
 * pass.
 *
 * Binds a decider for LV_JUDGE_TYPE only and decides a LV_JUDGE_CONSTRAINT
 * request: must return LV_E_UNJUDGED, verdict UNDECIDABLE, reason
 * CHECKER_UNAVAILABLE, invoke no callback and leave target state unchanged.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);             \
            fprintf(stderr, __VA_ARGS__);                                    \
            fputc('\n', stderr);                                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static unsigned callback_calls = 0;

static lv_err decider_cb(void *ctx, const lv_judge_request *request,
                         lv_verdict *out)
{
    (void)ctx;
    (void)request;
    callback_calls++;
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

int main(void)
{
    _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char storage[8192];
    lv_arena *arena = NULL;
    lv_judge *judge = NULL;
    lv_decider decider;
    lv_judge_request request;
    lv_verdict verdict;
    lv_diag diag;
    lv_err rc;

    memset(storage, 0, sizeof(storage));
    memset(&decider, 0, sizeof(decider));
    memset(&request, 0, sizeof(request));
    memset(&verdict, 0xEE, sizeof(verdict));
    memset(&diag, 0xEE, sizeof(diag));

    rc = lvmps_arena_create(storage, sizeof(storage), &arena);
    CHECK(rc == LV_OK, "arena rc=%u", rc);
    rc = lvmps_judge_create(arena, &judge);
    CHECK(rc == LV_OK && judge != NULL, "judge create rc=%u", rc);
    if (rc != LV_OK || judge == NULL) {
        fprintf(stderr, "setup failed\n");
        return 3;
    }

    decider.api_version = LVMPS_DECIDER_API_VERSION;
    decider.judge_kind = LV_JUDGE_TYPE;
    decider.version = 1u;
    decider.id = "negative.type.decider";
    decider.id_hash = lvmps_fnv1a64(decider.id, strlen(decider.id));
    decider.decide = decider_cb;
    rc = lvmps_judge_bind(judge, &decider, &diag);
    CHECK(rc == LV_OK, "bind type decider rc=%u", rc);

    request.judge_kind = LV_JUDGE_CONSTRAINT;
    request.mode = LV_MODE_RESTRICTED;
    request.view_codec = 1u;
    request.facts_codec = 1u;
    request.budget.steps = 10u;
    request.budget.bytes = 64u;
    request.budget.depth = 2u;
    rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
    CHECK(rc == LV_E_UNJUDGED, "missing decider rc=%u (want %u)", rc,
          (unsigned)LV_E_UNJUDGED);
    CHECK(verdict.verdict == LV_TRI_UNDECIDABLE, "verdict=%d",
          (int)verdict.verdict);
    CHECK(verdict.reason == LV_REASON_CHECKER_UNAVAILABLE &&
              verdict.status == LV_E_UNJUDGED,
          "verdict reason=%u status=%u", verdict.reason, verdict.status);
    CHECK(diag.status == LV_E_UNJUDGED &&
              diag.reason == LV_REASON_CHECKER_UNAVAILABLE,
          "diag status=%u reason=%u", diag.status, diag.reason);
    CHECK(callback_calls == 0u, "callback invoked %u times", callback_calls);
    CHECK(verdict.evidence.data == NULL && verdict.evidence.len == 0u,
          "missing decider produced evidence");

    if (failures != 0) {
        fprintf(stderr, "neg_fp_judge_missing: %d assertion failure(s)\n",
                failures);
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=CHECKER_UNAVAILABLE side_effect=0\n");
    return 1;
}

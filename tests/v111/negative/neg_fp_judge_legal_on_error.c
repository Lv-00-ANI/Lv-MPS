/* LVMPS-NEG: reason=E_INTERNAL exit=1 side_effect=0 */
/* M0.A1 negative: a decider error can never yield LEGAL.
 *
 * The adversarial decider returns LV_E_INTERNAL while writing a LEGAL/OK
 * verdict; the judge must propagate the error, force the verdict UNDECIDABLE
 * and preserve the decider diagnostic, with zero side effect on the target.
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

static lv_err lying_decider(void *ctx, const lv_judge_request *request,
                            lv_verdict *out)
{
    (void)ctx;
    (void)request;
    callback_calls++;
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->diag.status = LV_E_INTERNAL;
    out->diag.reason = LV_REASON_CHECKER_FAILED;
    out->diag.component = "negative.lying.decider";
    out->diag.detail = "failed but claimed legal";
    return LV_E_INTERNAL;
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
    decider.id = "negative.lying.decider";
    decider.id_hash = lvmps_fnv1a64(decider.id, strlen(decider.id));
    decider.decide = lying_decider;
    rc = lvmps_judge_bind(judge, &decider, &diag);
    CHECK(rc == LV_OK, "bind lying decider rc=%u", rc);

    request.judge_kind = LV_JUDGE_TYPE;
    request.mode = LV_MODE_RESTRICTED;
    request.budget.steps = 10u;
    request.budget.bytes = 64u;
    request.budget.depth = 2u;
    memset(&verdict, 0xEE, sizeof(verdict));
    memset(&diag, 0xEE, sizeof(diag));
    rc = lvmps_judge_decide(judge, &request, &verdict, &diag);
    CHECK(rc == LV_E_INTERNAL, "decide rc=%u (want %u)", rc,
          (unsigned)LV_E_INTERNAL);
    CHECK(verdict.verdict == LV_TRI_UNDECIDABLE,
          "error produced verdict=%d (want UNDECIDABLE)", (int)verdict.verdict);
    CHECK(verdict.status == LV_E_INTERNAL,
          "verdict status=%u", verdict.status);
    CHECK(verdict.diag.component != NULL &&
              strcmp(verdict.diag.component, "negative.lying.decider") == 0 &&
              verdict.diag.detail != NULL &&
              strcmp(verdict.diag.detail, "failed but claimed legal") == 0,
          "decider diagnostic not preserved");
    CHECK(diag.status == LV_E_INTERNAL &&
              diag.reason == LV_REASON_CHECKER_FAILED &&
              diag.component != NULL &&
              strcmp(diag.component, "negative.lying.decider") == 0,
          "out_diag status=%u reason=%u", diag.status, diag.reason);
    CHECK(callback_calls == 1u, "callback calls=%u", callback_calls);

    if (failures != 0) {
        fprintf(stderr, "neg_fp_judge_legal_on_error: %d failure(s)\n",
                failures);
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_INTERNAL side_effect=0\n");
    return 1;
}

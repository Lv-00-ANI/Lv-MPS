/* LVMPS-NEG: reason=BUDGET_EXHAUSTED exit=1 side_effect=0 */
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "cic/cic.h"
#include "unit/cic_test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static cic_test_env g_env;

int main(void)
{
    static lv_cic_model m;
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    lv_judge_budget b;
    lv_judge_budget minb;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    CIC_CHECK(lvmps_cic_decider_min_budget(&g_env.dec_type, len, &minb) == LV_OK);

    /* Byte budget below workspace + view: rejected as UNDECIDABLE before any
     * CIC work (fail closed, no silent workspace overshoot). */
    b = (lv_judge_budget){200000u, (uint64_t)minb.bytes - 1u, 128u, 0u};
    rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len, &b,
                               &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);
    CIC_CHECK(v.diag.budget_kind == LV_BUDGET_BYTES);

    /* Zero byte budget. */
    b = (lv_judge_budget){200000u, 0u, 128u, 0u};
    rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len, &b,
                               &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);
    CIC_CHECK(v.diag.budget_kind == LV_BUDGET_BYTES);

    /* Exact minimum byte budget is accepted (control). */
    b = (lv_judge_budget){200000u, minb.bytes, 128u, 0u};
    rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len, &b,
                               &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK && v.verdict == LV_TRI_LEGAL);

    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("BUDGET_EXHAUSTED");
}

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
    lv_judge_budget b;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);

    /* Zero steps: no CIC work may be performed; budget exhaustion is
     * UNDECIDABLE with reason BUDGET_EXHAUSTED and budget kind STEPS. */
    b = (lv_judge_budget){0u, 65536u, 128u, 0u};
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &b, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);
    CIC_CHECK(v.diag.budget_kind == LV_BUDGET_STEPS);

    /* One step is consumed by the first CIC entry; the remaining obligation
     * cannot be judged and the aggregate must stay UNDECIDABLE. */
    b = (lv_judge_budget){1u, 65536u, 128u, 0u};
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &b, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);
    CIC_CHECK(v.diag.budget_kind == LV_BUDGET_STEPS);

    /* With the full budget the same model is LEGAL (control). */
    cic_test_budget(&b);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &b, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK && v.verdict == LV_TRI_LEGAL);

    /* Steps actually spent never exceed the request. */
    {
        lv_cic_stats st;
        CIC_CHECK(lvmps_cic_decider_stats_get(&g_env.dec_type, &st) == LV_OK);
        CIC_CHECK(st.steps_used <= CIC_TEST_BUDGET_STEPS + 1u);
    }

    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("BUDGET_EXHAUSTED");
}

/* LVMPS-NEG: reason=DEPTH_EXCEEDED exit=1 side_effect=0 */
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
    /* Model term height is 8; a depth budget of 4 cannot cover it. */
    CIC_CHECK(cic_test_model_deep(&m, 8u) == LV_OK);
    b = (lv_judge_budget){200000u, 65536u, 4u, 0u};
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &b, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_DEPTH_EXCEEDED);
    CIC_CHECK(v.diag.budget_kind == LV_BUDGET_DEPTH);

    /* Zero depth budget: no term can be judged. */
    b = (lv_judge_budget){200000u, 65536u, 0u, 0u};
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &b, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_DEPTH_EXCEEDED);
    CIC_CHECK(v.diag.budget_kind == LV_BUDGET_DEPTH);

    /* Control: depth 128 admits the same model. */
    b = (lv_judge_budget){200000u, 65536u, 128u, 0u};
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &b, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK && v.verdict == LV_TRI_LEGAL);

    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("DEPTH_EXCEEDED");
}

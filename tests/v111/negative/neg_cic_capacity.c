/* LVMPS-NEG: reason=CAPACITY exit=1 side_effect=0 */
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
    lv_cic_limits small;
    lv_judge_budget b;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;

    lvcic_limits_default(&small);
    small.term_cap = 64u; /* too small for the model below */
    small.pool_cap = 8u;
    small.theta_cap = 16u;
    CIC_CHECK(cic_test_env_init(&g_env, 1u, &small) == LV_OK);

    /* 90 applications need far more than 64 arena terms. The adapter must
     * report a named capacity failure as UNDECIDABLE/CAPACITY, not truncate
     * or crash. */
    CIC_CHECK(cic_test_model_many_terms(&m, 90u) == LV_OK);
    cic_test_budget(&b);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, &b, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_CAPACITY);
    CIC_CHECK(v.diag.budget_kind == LV_BUDGET_BYTES);

    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("CAPACITY");
}

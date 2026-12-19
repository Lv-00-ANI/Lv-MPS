/* LVMPS-NEG: reason=TYPE_MISMATCH exit=1 side_effect=0 */
/* M2 negative: a non-strictly-positive inductive declaration is a definite
 * type-layer rejection (CIC POS_NEGATIVE), not an undecidable boundary:
 * PROBLEM / TYPE_MISMATCH with status LV_OK, never LEGAL. */
#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "unit/cic_m2_test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static cic_test_env g_env;

int main(void)
{
    static lv_cic_model m;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);
    CIC_CHECK(cic_m2_model_negative_positivity(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_PROBLEM);
    CIC_CHECK(v.reason == LV_REASON_TYPE_MISMATCH);
    CIC_CHECK(v.verdict != LV_TRI_LEGAL);
    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("TYPE_MISMATCH");
}

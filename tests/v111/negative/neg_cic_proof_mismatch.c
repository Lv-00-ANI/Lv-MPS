/* LVMPS-NEG: reason=TYPE_MISMATCH exit=1 side_effect=0 */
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
    lv_verdict v;
    lv_diag diag;
    lv_err rc;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);
    /* (lam p:P. p) has type P -> P, not P -> (P -> P): CIC judgment NO must
     * map to PROBLEM with status LV_OK (a definite rejection, not an error). */
    CIC_CHECK(cic_test_model_problem(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_PROBLEM);
    CIC_CHECK(v.reason == LV_REASON_TYPE_MISMATCH);
    CIC_CHECK(v.diag.status == LV_OK);
    CIC_CHECK(v.diag.reason == LV_REASON_TYPE_MISMATCH);

    /* No side effect: the decider counts the decision exactly once and the
     * judge returns the verdict unchanged. */
    {
        lv_cic_stats st;
        CIC_CHECK(lvmps_cic_decider_stats_get(&g_env.dec_type, &st) == LV_OK);
        CIC_CHECK(st.decisions == 1u && st.problem == 1u && st.legal == 0u);
    }

    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("TYPE_MISMATCH");
}

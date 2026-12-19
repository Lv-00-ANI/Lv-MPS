/* LVMPS-NEG: reason=MISSING_COVERAGE exit=1 side_effect=0 */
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

    /* Fix in the proof: encoded/hashed, but CIC Fix has no well-founded
     * environment and translate v1 rejects it: must be UNDECIDABLE. */
    CIC_CHECK(cic_test_model_fix(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);

    /* Inductive node: CIC supports non-recursive Ind, but the M1 front end
     * does not translate it; must be UNDECIDABLE, never silently accepted. */
    CIC_CHECK(cic_test_model_ind(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);

    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("MISSING_COVERAGE");
}

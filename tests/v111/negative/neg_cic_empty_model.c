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

    CIC_CHECK(cic_test_env_init(&g_env, 3u, NULL) == LV_OK);
    /* A model with no declarations and no obligations has nothing to judge;
     * an empty loop must not count as a pass. */
    lvcic_model_reset(&m);
    CIC_CHECK(lvcic_model_set_meta(&m, "empty.scope", "none", "none") == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);

    /* Same model under the constraint judge kind is also undecidable. */
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_CONSTRAINT, &m, NULL, &v,
                         &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);

    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("MISSING_COVERAGE");
}

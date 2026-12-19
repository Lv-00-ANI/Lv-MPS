/* LVMPS-NEG: reason=MISSING_COVERAGE exit=1 side_effect=0 */
/* M2 negative: a Fix obligation is a registered capability boundary (CIC has no
 * WellFounded environment). It must be UNDECIDABLE/MISSING_COVERAGE with the
 * "cic.fix_wellfounded" detail token, never LEGAL, under a real judge binding. */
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
    CIC_CHECK(cic_test_model_fix(&m) == LV_OK);
    rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_MISSING_COVERAGE);
    CIC_CHECK(v.diag.detail != NULL &&
              strcmp(v.diag.detail, LVMPS_CIC_DETAIL_FIX_WELLFOUNDED) == 0);
    CIC_CHECK(v.evidence.kind == LV_EVIDENCE_CIC &&
              v.evidence.version == LVMPS_CIC_EVIDENCE_VERSION);
    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("MISSING_COVERAGE");
}

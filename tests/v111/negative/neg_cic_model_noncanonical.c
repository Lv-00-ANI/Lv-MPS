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
    uint8_t nc[512];
    size_t nclen = cic_test_build_noncanonical_minimal(nc);
    lv_verdict v;
    lv_diag diag;
    lv_err rc;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);
    /* The bytes encode the minimal model but duplicate an unreachable node;
     * a canonical decoder must refuse rather than accept an alias. */
    rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, nc, nclen,
                               NULL, &v, &diag);
    CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_TYPE_MISMATCH);
    CIC_CHECK(v.evidence.kind == LV_EVIDENCE_CIC);

    /* A canonical encoding of the same minimal model is LEGAL: the refusal
     * above is about canonicality, not about the model being invalid. */
    {
        static lv_cic_model m;
        CIC_CHECK(lvcic_model_build_minimal(&m, "t", "n", "n") == LV_OK);
        rc = cic_test_decide(&g_env, (uint32_t)LV_JUDGE_TYPE, &m, NULL, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK && v.verdict == LV_TRI_LEGAL);
    }

    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("TYPE_MISMATCH");
}

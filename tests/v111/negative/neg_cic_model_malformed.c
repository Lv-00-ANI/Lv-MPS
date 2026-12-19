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
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);

    /* Flip a byte in the proof region: canonicality / schema check must
     * reject; the judge must not report LEGAL. */
    bytes[len - 1u] ^= 0x7Fu;
    rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len,
                               NULL, &v, &diag);
    CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_TYPE_MISMATCH);

    /* Truncated view. */
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len - 1u,
                               NULL, &v, &diag);
    CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_TYPE_MISMATCH);

    /* Trailing garbage. */
    bytes[len] = 0u;
    rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, bytes, len + 1u,
                               NULL, &v, &diag);
    CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);

    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("TYPE_MISMATCH");
}

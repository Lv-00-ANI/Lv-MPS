/* LVMPS-NEG: reason=VERSION_MISMATCH exit=1 side_effect=0 */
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
    lv_judge_request req;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);

    memset(&req, 0, sizeof(req));
    req.judge_kind = (uint32_t)LV_JUDGE_TYPE;
    req.view_codec = LVCIC_MODEL_CODEC_VERSION + 1u;
    req.view.ptr = bytes;
    req.view.len = len;
    req.facts_codec = LVCIC_FACTS_CODEC_VERSION;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    cic_test_budget(&req.budget);
    rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
    CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_VERSION_MISMATCH);

    /* An unsupported facts codec is also a version mismatch, not a pass. */
    req.view_codec = LVCIC_MODEL_CODEC_VERSION;
    req.facts_codec = LVCIC_FACTS_CODEC_VERSION + 1u;
    rc = lvmps_judge_decide(g_env.judge, &req, &v, &diag);
    CIC_CHECK(rc == LV_E_TYPE_MISMATCH && v.status == LV_E_TYPE_MISMATCH);
    CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(v.reason == LV_REASON_VERSION_MISMATCH);

    cic_test_env_fini(&g_env);
    CIC_NEG_RESULT("VERSION_MISMATCH");
}

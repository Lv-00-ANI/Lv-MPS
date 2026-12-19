/* lv-MPS v1.11 adversarial test: budget accounting and boundary monotonicity.
 *
 * Sweeps step/depth/byte budgets against the CIC decider and checks:
 *   - reported steps consumed never exceed the requested step budget;
 *   - zero/none budgets never produce LEGAL;
 *   - depth budget below the model's term height is DEPTH_EXCEEDED;
 *   - byte budget below workspace + view is BUDGET_EXHAUSTED;
 *   - controls with sufficient budgets are LEGAL.
 *
 * Exit 0 = no counterexample. */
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
    static lv_cic_model idm, deepm;
    uint8_t id_bytes[LVCIC_MODEL_MAX_BYTES];
    uint8_t deep_bytes[LVCIC_MODEL_MAX_BYTES];
    size_t id_len = 0u, deep_len = 0u;
    uint32_t s;
    int saw_legal = 0;

    CIC_CHECK(cic_test_env_init(&g_env, 1u, NULL) == LV_OK);
    CIC_CHECK(cic_test_model_id(&idm) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&idm, id_bytes, sizeof(id_bytes), &id_len) == LV_OK);
    CIC_CHECK(cic_test_model_deep(&deepm, 8u) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&deepm, deep_bytes, sizeof(deep_bytes), &deep_len) == LV_OK);

    /* 1. Step sweep on the id model: consumed steps never exceed the request. */
    for (s = 0u; s <= 40u; s++) {
        lv_judge_budget b = (lv_judge_budget){s, 65536u, 128u, 0u};
        lv_verdict v;
        lv_diag diag;
        lv_cic_stats before, after;
        uint64_t delta;
        lv_err rc;

        CIC_CHECK(lvmps_cic_decider_stats_get(&g_env.dec_type, &before) == LV_OK);
        rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, id_bytes,
                                   id_len, &b, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK);
        CIC_CHECK(lvmps_cic_decider_stats_get(&g_env.dec_type, &after) == LV_OK);
        delta = after.steps_used - before.steps_used;
        CIC_CHECK(after.decisions == before.decisions + 1u);
        CIC_CHECK(delta <= (uint64_t)s);
        if (s == 0u) {
            CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
            CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);
            CIC_CHECK(delta == 0u);
        } else if (v.verdict == LV_TRI_LEGAL) {
            saw_legal = 1;
            CIC_CHECK(v.reason == LV_REASON_NONE);
        } else {
            CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
            CIC_CHECK(v.reason == LV_REASON_BUDGET_EXHAUSTED);
            CIC_CHECK(v.diag.budget_kind == LV_BUDGET_STEPS);
        }
    }
    CIC_CHECK(saw_legal == 1);

    /* 2. Depth sweep on the deep model (term height 8). */
    for (s = 0u; s <= 10u; s++) {
        lv_judge_budget b = (lv_judge_budget){200000u, 65536u, s, 0u};
        lv_verdict v;
        lv_diag diag;
        lv_err rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE,
                                          deep_bytes, deep_len, &b, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK);
        if (s < 8u) {
            CIC_CHECK(v.verdict == LV_TRI_UNDECIDABLE);
            CIC_CHECK(v.reason == LV_REASON_DEPTH_EXCEEDED);
            CIC_CHECK(v.diag.budget_kind == LV_BUDGET_DEPTH);
        } else {
            CIC_CHECK(v.verdict == LV_TRI_LEGAL);
        }
    }

    /* 3. Step sweep on the deep model: consumed <= requested. */
    for (s = 0u; s <= 30u; s++) {
        lv_judge_budget b = (lv_judge_budget){s, 65536u, 128u, 0u};
        lv_verdict v;
        lv_diag diag;
        lv_cic_stats before, after;
        uint64_t delta;
        lv_err rc;

        CIC_CHECK(lvmps_cic_decider_stats_get(&g_env.dec_type, &before) == LV_OK);
        rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, deep_bytes,
                                   deep_len, &b, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.status == LV_OK);
        CIC_CHECK(lvmps_cic_decider_stats_get(&g_env.dec_type, &after) == LV_OK);
        delta = after.steps_used - before.steps_used;
        CIC_CHECK(delta <= (uint64_t)s);
        CIC_CHECK(v.verdict != LV_TRI_PROBLEM);
    }

    /* 4. Byte-budget boundary around workspace + view. */
    {
        lv_judge_budget minb;
        lv_judge_budget b;
        lv_verdict v;
        lv_diag diag;
        lv_err rc;

        CIC_CHECK(lvmps_cic_decider_min_budget(&g_env.dec_type, id_len, &minb) == LV_OK);
        b = (lv_judge_budget){200000u, minb.bytes - 1u, 128u, 0u};
        rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, id_bytes,
                                   id_len, &b, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.verdict == LV_TRI_UNDECIDABLE &&
                  v.reason == LV_REASON_BUDGET_EXHAUSTED &&
                  v.diag.budget_kind == LV_BUDGET_BYTES);
        b = (lv_judge_budget){200000u, minb.bytes, 128u, 0u};
        rc = cic_test_decide_bytes(&g_env, (uint32_t)LV_JUDGE_TYPE, id_bytes,
                                   id_len, &b, &v, &diag);
        CIC_CHECK(rc == LV_OK && v.verdict == LV_TRI_LEGAL);
    }

    /* 5. Statistics reflect every decision and no error was counted. */
    {
        lv_cic_stats st;
        CIC_CHECK(lvmps_cic_decider_stats_get(&g_env.dec_type, &st) == LV_OK);
        CIC_CHECK(st.errors == 0u);
        CIC_CHECK(st.decisions == st.legal + st.problem + st.undecidable);
        CIC_CHECK(st.legal > 0u && st.undecidable > 0u && st.problem == 0u);
    }

    cic_test_env_fini(&g_env);
    printf("PASS adv_cic_budget_sweep\n");
    return 0;
}

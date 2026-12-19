/* lv-MPS v1.11 (M2.2) unit test: kplug.decider_cic M2 ops export
 * (lvmps_decider_cic_ops_v1): config identity, one-time pre-decision
 * configure, pool/cache stats and invalidation through the plugin wrapper, plus
 * the lead ruling A version split (descriptor=1, decider/evidence=2). */
#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/plugin.h>

#include "cic/cic.h"
#include "cic/cic_plugin.h"
#include "unit/cic_m2_test_util.h"

/* Compile the initial-material wrapper source into this test translation unit
 * (same approach as cic_plugin_test.c); dlopen/loader resolution is covered by
 * the independent M2 probes. */
#include "../../../src/v111/plugins/initial/kplug_decider_cic.c"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned char g_arena_mem[16384] __attribute__((aligned(64)));

int main(void)
{
    static lv_cic_model m;
    const lv_kernel_plugin_desc *desc;
    const lv_cic_decider_ops *ops;
    lv_kernel_plugin_env env;
    void *state = NULL;
    lv_arena *arena = NULL;
    lv_judge *judge = NULL;
    lv_diag diag;
    lv_err rc;
    lv_judge_request req;
    lv_verdict v;
    lv_cic_config_info info;
    lv_cic_pool_stats ps;
    lv_cic_cache_stats cs;
    lv_cic_runtime_config cfg;
    lv_cic_cache_filter flt;
    lv_cic_invalidate_result inv;
    lv_cic_stats st;
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;

    CIC_CHECK(lvmps_arena_create(g_arena_mem, sizeof(g_arena_mem), &arena) == LV_OK);
    CIC_CHECK(lvmps_judge_create(arena, &judge) == LV_OK);

    desc = lvmps_kernel_plugin_v1();
    CIC_CHECK(desc != NULL);
    /* Lead ruling A: descriptor version 1 (initial-plan compatible) while the
     * decider/evidence version is 2. */
    CIC_CHECK(desc->version == LVCIC_PLUGIN_VERSION);
    CIC_CHECK(desc->version == 1u);
    CIC_CHECK(LVCIC_DECIDER_VERSION == 2u);
    CIC_CHECK(lvmps_decider_cic_v1() == NULL);
    CIC_CHECK(lvmps_decider_cic_ops_v1() == NULL);

    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.arena = arena;
    env.judge = judge;
    rc = desc->init(&env, &state);
    CIC_CHECK(rc == LV_OK && state != NULL);
    CIC_CHECK(lvmps_decider_cic_v1() != NULL);
    ops = lvmps_decider_cic_ops_v1();
    CIC_CHECK(ops != NULL && ops->api_version == LVMPS_CIC_API_VERSION);
    CIC_CHECK(ops->struct_size == (uint32_t)sizeof(*ops));
    CIC_CHECK(ops->ctx != NULL);

    /* Config identity through the plugin ops view. */
    memset(&info, 0, sizeof(info));
    CIC_CHECK(ops->get_config_info(ops->ctx, &info, &diag) == LV_OK);
    CIC_CHECK(info.decider_version == 2u && info.evidence_version == 2u);
    CIC_CHECK(info.capabilities ==
              (LV_CIC_CAP_IND | LV_CIC_CAP_CONSTRUCT | LV_CIC_CAP_CASE |
               LV_CIC_CAP_LETIN | LV_CIC_CAP_FIX_TRANSLATE));
    CIC_CHECK(info.boundaries ==
              (LV_CIC_BOUNDARY_FIX_WELLFOUNDED |
               LV_CIC_BOUNDARY_INDEXED_POSITIVITY |
               LV_CIC_BOUNDARY_NESTED_POSITIVITY));
    CIC_CHECK(info.config_digest != 0u && info.cic_config_digest != 0u);
    /* Defaults before configure: one worker, cache disabled. */
    CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
    CIC_CHECK(ps.instance_count == 1u && ps.self_checks == 1u);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.capacity == 0u);

    /* Configure is available before the first judge decision. */
    memset(&cfg, 0, sizeof(cfg));
    cfg.api_version = LVMPS_CIC_API_VERSION;
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.pool.instances = 2u;
    cfg.pool.queue_max = 2u;
    cfg.cache.enabled = 1u;
    cfg.cache.capacity = 2u;
    CIC_CHECK(ops->configure(ops->ctx, &cfg, &diag) == LV_OK);
    CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
    CIC_CHECK(ps.instance_count == 2u && ps.queue_max == 2u &&
              ps.self_checks == 2u);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.capacity == 2u && cs.entries == 0u);
    rc = ops->configure(ops->ctx, &cfg, &diag);
    CIC_CHECK(rc == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
              diag.detail != NULL &&
              strcmp(diag.detail, "cic.configure_order") == 0);

    /* Judge decisions through the bound M1 decider view, observed by ops. */
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    memset(&req, 0, sizeof(req));
    req.judge_kind = (uint32_t)LV_JUDGE_TYPE;
    req.view_codec = LVMPS_CIC_MODEL_CODEC_VERSION;
    req.view.ptr = bytes;
    req.view.len = len;
    req.facts_codec = LVCIC_FACTS_CODEC_VERSION;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    req.budget.steps = 200000u;
    req.budget.bytes = 65536u;
    req.budget.depth = 128u;
    rc = lvmps_judge_decide(judge, &req, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK && v.verdict == LV_TRI_LEGAL);
    CIC_CHECK(v.evidence.kind == LV_EVIDENCE_CIC && v.evidence.version == 2u &&
              v.evidence.data == bytes && v.evidence.digest ==
                  lvmps_fnv1a64(bytes, len));
    rc = lvmps_judge_decide(judge, &req, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK && v.verdict == LV_TRI_LEGAL);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.hits == 1u && cs.misses == 1u && cs.stores == 1u &&
              cs.entries == 1u);
    CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
    CIC_CHECK(ps.decisions == 2u && ps.completed == 2u && ps.failed == 0u);
    CIC_CHECK(lvmps_cic_runtime_stats_get(g_cic_runtime, &st) == LV_OK);
    CIC_CHECK(st.decisions == 2u && st.legal == 2u);

    /* Cache invalidation through ops; next decision recomputes. */
    memset(&flt, 0, sizeof(flt));
    flt.struct_size = (uint32_t)sizeof(flt);
    flt.scope = LV_CIC_CACHE_INVALIDATE_ALL;
    CIC_CHECK(ops->invalidate_cache(ops->ctx, &flt, &inv, &diag) == LV_OK);
    CIC_CHECK(inv.matched == 1u && inv.invalidated == 1u &&
              inv.remaining == 0u);
    rc = lvmps_judge_decide(judge, &req, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.verdict == LV_TRI_LEGAL);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.hits == 1u && cs.misses == 2u && cs.entries == 1u);

    /* Fix boundary through the plugin judge path keeps the token. */
    CIC_CHECK(cic_test_model_fix(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    req.view.ptr = bytes;
    req.view.len = len;
    rc = lvmps_judge_decide(judge, &req, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK &&
              v.verdict == LV_TRI_UNDECIDABLE &&
              v.reason == LV_REASON_MISSING_COVERAGE);
    CIC_CHECK(v.diag.detail != NULL &&
              strcmp(v.diag.detail, LVMPS_CIC_DETAIL_FIX_WELLFOUNDED) == 0);

    /* fini destroys the runtime: view and ops disappear; judge fails closed. */
    rc = desc->fini(state);
    CIC_CHECK(rc == LV_OK);
    CIC_CHECK(lvmps_decider_cic_v1() == NULL);
    CIC_CHECK(lvmps_decider_cic_ops_v1() == NULL);
    rc = lvmps_judge_decide(judge, &req, &v, &diag);
    CIC_CHECK(rc == LV_E_UNJUDGED && v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(desc->fini(state) == LV_OK);
    CIC_CHECK(desc->fini(NULL) == LV_OK);

    /* Re-init after fini works and starts from defaults (configure available). */
    state = NULL;
    CIC_CHECK(desc->init(&env, &state) == LV_OK);
    ops = lvmps_decider_cic_ops_v1();
    CIC_CHECK(ops != NULL);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.capacity == 0u && cs.hits == 0u && cs.misses == 0u);
    CIC_CHECK(desc->fini(state) == LV_OK);
    CIC_CHECK(lvmps_decider_cic_ops_v1() == NULL);

    printf("PASS cic_m2_plugin_ops_test\n");
    return 0;
}

/* lv-MPS v1.11 (M2.2) unit test: CIC judgement runtime (bounded pool +
 * in-memory verdict cache), config/version identity, one-time configure and
 * cache invalidation semantics (module-internal runtime API; the public ops
 * view is covered by cic_m2_plugin_ops_test.c). */
#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include "cic/cic.h"
#include "unit/cic_m2_test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void make_req(lv_judge_request *req, uint32_t kind, const uint8_t *bytes,
                     size_t len, uint64_t steps, uint64_t budget_bytes,
                     uint32_t depth)
{
    memset(req, 0, sizeof(*req));
    req->judge_kind = kind;
    req->view_codec = LVMPS_CIC_MODEL_CODEC_VERSION;
    req->view.ptr = bytes;
    req->view.len = len;
    req->facts_codec = LVCIC_FACTS_CODEC_VERSION;
    req->mode = (uint32_t)LV_MODE_RESTRICTED;
    req->budget.steps = steps;
    req->budget.bytes = budget_bytes;
    req->budget.depth = depth;
    req->budget.flags = 0u;
}

static lv_err decide_model(lv_cic_runtime *rt, const lv_cic_model *m,
                           uint64_t steps, lv_verdict *v, uint8_t *bytes_out,
                           size_t *len_out, uint64_t *hash_out)
{
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    lv_judge_request req;
    const lv_decider *view = lvmps_cic_runtime_decider(rt);
    lv_err rc;

    rc = lvcic_model_encode(m, bytes, sizeof(bytes), &len);
    if (rc != LV_OK) {
        return rc;
    }
    make_req(&req, view->judge_kind, bytes, len, steps, 65536u, 128u);
    rc = view->decide(view->ctx, &req, v);
    if (bytes_out != NULL) {
        memcpy(bytes_out, bytes, len);
    }
    if (len_out != NULL) {
        *len_out = len;
    }
    if (hash_out != NULL) {
        *hash_out = lvmps_fnv1a64(bytes, len);
    }
    return rc;
}

static int expect_verdict(lv_err rc, const lv_verdict *v, lv_tri tri,
                          lv_reason reason, const char *what)
{
    if (rc != LV_OK || v->status != LV_OK || v->verdict != tri ||
        v->reason != reason) {
        fprintf(stderr,
                "FAIL %s: rc=%u status=%u verdict=%s reason=%s detail=%s\n",
                what, (unsigned)rc, (unsigned)v->status,
                lvmps_tri_name(v->verdict), lvmps_reason_name(v->reason),
                v->diag.detail != NULL ? v->diag.detail : "(null)");
        return 1;
    }
    return 0;
}

int main(void)
{
    static lv_cic_model m;
    lv_cic_runtime *rt = NULL;
    lv_cic_runtime *rt2 = NULL;
    lv_cic_runtime *rtc = NULL;
    const lv_cic_decider_ops *ops;
    lv_cic_config_info info;
    lv_cic_pool_stats ps;
    lv_cic_cache_stats cs;
    lv_cic_runtime_config cfg;
    lv_cic_cache_filter flt;
    lv_cic_invalidate_result inv;
    lv_cic_stats st;
    lv_verdict v;
    lv_diag diag;
    lv_err rc;
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    uint64_t hash = 0u;
    uint64_t id_hash = 0u;
    uint64_t id_key_digest = 0u;
    uint64_t fix_hash = 0u;

    /* 1. Config identity (build-independent, non-zero digests). */
    rc = lvmps_cic_runtime_create(&rt, (uint32_t)LV_JUDGE_TYPE, NULL, &diag);
    CIC_CHECK(rc == LV_OK && rt != NULL);
    CIC_CHECK(lvmps_cic_runtime_decider(rt) != NULL);
    ops = lvmps_cic_runtime_ops(rt);
    CIC_CHECK(ops != NULL && ops->api_version == LVMPS_CIC_API_VERSION);
    CIC_CHECK(ops->struct_size == (uint32_t)sizeof(*ops));
    memset(&info, 0, sizeof(info));
    CIC_CHECK(ops->get_config_info(ops->ctx, &info, &diag) == LV_OK);
    CIC_CHECK(info.struct_size == (uint32_t)sizeof(info));
    CIC_CHECK(info.adapter_version == LVMPS_CIC_ADAPTER_VERSION);
    CIC_CHECK(info.decider_version == 2u);
    CIC_CHECK(info.model_codec_version == LVMPS_CIC_MODEL_CODEC_VERSION);
    CIC_CHECK(info.model_encoding_version == LVMPS_CIC_MODEL_ENCODING_VERSION);
    CIC_CHECK(info.model_schema_version == LVMPS_CIC_MODEL_SCHEMA_VERSION);
    CIC_CHECK(info.cache_format == LVMPS_CIC_CACHE_FORMAT_V1);
    CIC_CHECK(info.cache_key_version == LVMPS_CIC_CACHE_KEY_V1);
    CIC_CHECK(info.evidence_version == LVMPS_CIC_EVIDENCE_VERSION);
    CIC_CHECK(info.evidence_version == 2u);
    CIC_CHECK(info.capabilities ==
              (LV_CIC_CAP_IND | LV_CIC_CAP_CONSTRUCT | LV_CIC_CAP_CASE |
               LV_CIC_CAP_LETIN | LV_CIC_CAP_FIX_TRANSLATE));
    CIC_CHECK(info.boundaries ==
              (LV_CIC_BOUNDARY_FIX_WELLFOUNDED |
               LV_CIC_BOUNDARY_INDEXED_POSITIVITY |
               LV_CIC_BOUNDARY_NESTED_POSITIVITY));
    CIC_CHECK(info.max_instances == LVMPS_CIC_MAX_INSTANCES);
    CIC_CHECK(info.max_queue == LVMPS_CIC_MAX_QUEUE);
    CIC_CHECK(info.max_cache_entries == LVMPS_CIC_MAX_CACHE_ENTRIES);
    CIC_CHECK(info.max_model_bytes == LVCIC_MODEL_MAX_BYTES);
    CIC_CHECK(info.max_limits.term_cap == LVMPS_CIC_TERM_CAP_MAX);
    CIC_CHECK(info.max_limits.pool_cap == LVMPS_CIC_POOL_CAP_MAX);
    CIC_CHECK(info.max_limits.theta_cap == LVMPS_CIC_THETA_CAP_MAX);
    CIC_CHECK(info.cic_commit_hash != 0u && info.cic_config_digest != 0u &&
              info.config_digest != 0u);
    {
        static const char commit[] = "3f81a322b1881086e651fc4f9873e602d112b9a3";
        CIC_CHECK(info.cic_commit_hash ==
                  lvmps_fnv1a64(commit, sizeof(commit) - 1u));
    }

    /* 2. Default runtime: pool of one, cache disabled, M1-compatible. */
    memset(&ps, 0, sizeof(ps));
    CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
    CIC_CHECK(ps.struct_size == (uint32_t)sizeof(ps));
    CIC_CHECK(ps.instance_count == 1u && ps.queue_max == LVMPS_CIC_DEFAULT_QUEUE);
    CIC_CHECK(ps.self_checks == 1u && ps.busy == 0u && ps.waiting == 0u);
    memset(&cs, 0, sizeof(cs));
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.capacity == 0u && cs.entries == 0u);

    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(decide_model(rt, &m, 200000u, &v, bytes, &len, &hash) == LV_OK);
    CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_LEGAL, LV_REASON_NONE,
                             "default id") == 0);
    CIC_CHECK(v.evidence.kind == LV_EVIDENCE_CIC && v.evidence.version == 2u);
    CIC_CHECK(v.evidence.data != NULL && v.evidence.len == len &&
              v.evidence.digest == hash);
    CIC_CHECK(decide_model(rt, &m, 200000u, &v, NULL, NULL, NULL) == LV_OK);
    CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_LEGAL, LV_REASON_NONE,
                             "default id 2") == 0);
    CIC_CHECK(lvmps_cic_runtime_stats_get(rt, &st) == LV_OK);
    CIC_CHECK(st.decisions == 2u && st.legal == 2u && st.problem == 0u &&
              st.undecidable == 0u && st.errors == 0u);
    CIC_CHECK(st.steps_used > 0u && st.obligations_checked == 2u &&
              st.declarations_checked == 2u);
    CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
    CIC_CHECK(ps.decisions == 2u && ps.completed == 2u && ps.failed == 0u);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.hits == 0u && cs.misses == 0u && cs.stores == 0u);
    lvmps_cic_runtime_destroy(rt);
    rt = NULL;

    /* 3. Configure once (before any decision): pool of 2 + cache of 4. */
    memset(&cfg, 0, sizeof(cfg));
    cfg.api_version = LVMPS_CIC_API_VERSION;
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.pool.instances = 2u;
    cfg.pool.queue_max = 2u;
    cfg.cache.enabled = 1u;
    cfg.cache.capacity = 4u;
    CIC_CHECK(lvmps_cic_runtime_create(&rtc, (uint32_t)LV_JUDGE_TYPE, NULL,
                                       &diag) == LV_OK);
    ops = lvmps_cic_runtime_ops(rtc);
    CIC_CHECK(ops->configure(ops->ctx, &cfg, &diag) == LV_OK);
    CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
    CIC_CHECK(ps.instance_count == 2u && ps.queue_max == 2u &&
              ps.self_checks == 2u);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.capacity == 4u && cs.entries == 0u);
    /* Second configure (even before first decision) is refused. */
    rc = ops->configure(ops->ctx, &cfg, &diag);
    CIC_CHECK(rc == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY);
    CIC_CHECK(diag.detail != NULL &&
              strcmp(diag.detail, "cic.configure_order") == 0);

    /* 3a. First decision misses and stores; second is a cache hit. */
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(decide_model(rtc, &m, 200000u, &v, bytes, &len, &id_hash) == LV_OK);
    CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_LEGAL, LV_REASON_NONE,
                             "cache miss id") == 0);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.hits == 0u && cs.misses == 1u && cs.stores == 1u &&
              cs.entries == 1u && cs.capacity == 4u);
    id_key_digest = cs.last_key_digest;
    CIC_CHECK(id_key_digest != 0u);
    CIC_CHECK(lvmps_cic_runtime_stats_get(rtc, &st) == LV_OK);
    {
        uint64_t steps_before = st.steps_used;
        CIC_CHECK(decide_model(rtc, &m, 200000u, &v, NULL, NULL, NULL) == LV_OK);
        CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_LEGAL, LV_REASON_NONE,
                                 "cache hit id") == 0);
        CIC_CHECK(v.evidence.data != NULL && v.evidence.digest == id_hash &&
                  v.evidence.version == 2u);
        CIC_CHECK(v.diag.component != NULL &&
                  strcmp(v.diag.component, "kplug.decider_cic") == 0);
        CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
        CIC_CHECK(cs.hits == 1u && cs.misses == 1u && cs.entries == 1u);
        CIC_CHECK(lvmps_cic_runtime_stats_get(rtc, &st) == LV_OK);
        CIC_CHECK(st.decisions == 2u && st.legal == 2u &&
                  st.steps_used == steps_before);
        CIC_CHECK(ops->get_pool_stats(ops->ctx, &ps, &diag) == LV_OK);
        CIC_CHECK(ps.decisions == 2u && ps.completed == 2u && ps.failed == 0u);
    }

    /* 3b. Same model with a different budget is a different key: it misses,
     * is judged under that budget and cached separately (INC is budget-local). */
    CIC_CHECK(decide_model(rtc, &m, 1u, &v, NULL, NULL, NULL) == LV_OK);
    CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_UNDECIDABLE,
                             LV_REASON_BUDGET_EXHAUSTED, "budget-local inc") == 0);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.misses == 2u && cs.stores == 2u && cs.entries == 2u &&
              cs.stale_rejects >= 1u && cs.inc_entries == 1u);
    CIC_CHECK(decide_model(rtc, &m, 1u, &v, NULL, NULL, NULL) == LV_OK);
    CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_UNDECIDABLE,
                             LV_REASON_BUDGET_EXHAUSTED, "budget-local hit") == 0);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.hits == 2u && cs.entries == 2u);
    CIC_CHECK(decide_model(rtc, &m, 200000u, &v, NULL, NULL, NULL) == LV_OK);
    CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_LEGAL, LV_REASON_NONE,
                             "normal budget still legal") == 0);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.hits == 3u);

    /* 3c. PROBLEM and boundary verdicts are cached under their own keys. */
    CIC_CHECK(cic_test_model_problem(&m) == LV_OK);
    CIC_CHECK(decide_model(rtc, &m, 200000u, &v, NULL, NULL, &hash) == LV_OK);
    CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_PROBLEM, LV_REASON_TYPE_MISMATCH,
                             "cache problem") == 0);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.entries == 3u && cs.stores == 3u);

    CIC_CHECK(cic_test_model_fix(&m) == LV_OK);
    CIC_CHECK(decide_model(rtc, &m, 200000u, &v, NULL, NULL, &fix_hash) == LV_OK);
    CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_UNDECIDABLE,
                             LV_REASON_MISSING_COVERAGE, "cache fix") == 0);
    CIC_CHECK(v.diag.detail != NULL &&
              strcmp(v.diag.detail, LVMPS_CIC_DETAIL_FIX_WELLFOUNDED) == 0);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.entries == 4u && cs.inc_entries == 2u);
    /* Hit on the Fix boundary returns the same token. */
    CIC_CHECK(decide_model(rtc, &m, 200000u, &v, NULL, NULL, NULL) == LV_OK);
    CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_UNDECIDABLE,
                             LV_REASON_MISSING_COVERAGE, "fix hit") == 0);
    CIC_CHECK(v.diag.detail != NULL &&
              strcmp(v.diag.detail, LVMPS_CIC_DETAIL_FIX_WELLFOUNDED) == 0);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.hits == 4u && cs.entries == 4u);

    /* 3d. Capacity 4: a fifth distinct key evicts the least recently used. */
    CIC_CHECK(cic_test_model_q_to_p(&m, 1) == LV_OK);
    CIC_CHECK(decide_model(rtc, &m, 200000u, &v, NULL, NULL, NULL) == LV_OK);
    CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_LEGAL, LV_REASON_NONE,
                             "evicting store") == 0);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.entries == 4u && cs.evictions == 1u && cs.stores == 5u);
    /* The least-recently-used entry was the budget-local INC; one INC (Fix)
     * remains cached. */
    CIC_CHECK(cs.inc_entries == 1u);

    /* 3e. Invalidation scopes. */
    memset(&flt, 0, sizeof(flt));
    flt.struct_size = (uint32_t)sizeof(flt);
    flt.scope = LV_CIC_CACHE_INVALIDATE_BY_MODEL_HASH;
    flt.model_hash = fix_hash;
    memset(&inv, 0, sizeof(inv));
    CIC_CHECK(ops->invalidate_cache(ops->ctx, &flt, &inv, &diag) == LV_OK);
    CIC_CHECK(inv.struct_size == (uint32_t)sizeof(inv));
    CIC_CHECK(inv.matched == 1u && inv.invalidated == 1u);
    CIC_CHECK(inv.config_digest == info.config_digest);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.entries == 3u && cs.invalidations == 1u);
    CIC_CHECK(cs.inc_entries == 0u); /* the Fix INC entry was invalidated */

    /* BY_KEY_DIGEST: recompute the id key then invalidate exactly it. */
    CIC_CHECK(decide_model(rtc, &m, 200000u, &v, NULL, NULL, NULL) == LV_OK);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    {
        uint64_t key_digest = cs.last_key_digest;
        memset(&flt, 0, sizeof(flt));
        flt.struct_size = (uint32_t)sizeof(flt);
        flt.scope = LV_CIC_CACHE_INVALIDATE_BY_KEY_DIGEST;
        flt.key_digest = key_digest;
        CIC_CHECK(ops->invalidate_cache(ops->ctx, &flt, &inv, &diag) == LV_OK);
        CIC_CHECK(inv.matched == 1u && inv.invalidated == 1u);
    }
    /* BY_CONFIG with zero = current: clear every remaining entry. */
    memset(&flt, 0, sizeof(flt));
    flt.struct_size = (uint32_t)sizeof(flt);
    flt.scope = LV_CIC_CACHE_INVALIDATE_BY_CONFIG;
    flt.config_digest = 0u;
    CIC_CHECK(ops->invalidate_cache(ops->ctx, &flt, &inv, &diag) == LV_OK);
    CIC_CHECK(inv.remaining == 0u);
    CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
    CIC_CHECK(cs.entries == 0u && cs.inc_entries == 0u);
    /* ALL on an empty cache is a no-op success. */
    memset(&flt, 0, sizeof(flt));
    flt.struct_size = (uint32_t)sizeof(flt);
    flt.scope = LV_CIC_CACHE_INVALIDATE_ALL;
    CIC_CHECK(ops->invalidate_cache(ops->ctx, &flt, &inv, &diag) == LV_OK);
    CIC_CHECK(inv.matched == 0u && inv.invalidated == 0u);

    /* 3f. Bad invalidation filters fail closed with cic.args. */
    {
        lv_cic_cache_filter bad;
        memset(&bad, 0, sizeof(bad));
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.scope = 99u;
        CIC_CHECK(ops->invalidate_cache(ops->ctx, &bad, &inv, &diag) ==
                  LV_E_INTERNAL);
        bad.scope = LV_CIC_CACHE_INVALIDATE_BY_MODEL_HASH;
        bad.model_hash = 0u;
        CIC_CHECK(ops->invalidate_cache(ops->ctx, &bad, &inv, &diag) ==
                  LV_E_INTERNAL);
        bad.scope = LV_CIC_CACHE_INVALIDATE_BY_KEY_DIGEST;
        bad.key_digest = 0u;
        CIC_CHECK(ops->invalidate_cache(ops->ctx, &bad, &inv, &diag) ==
                  LV_E_INTERNAL);
        bad.scope = LV_CIC_CACHE_INVALIDATE_ALL;
        bad.struct_size = 1u;
        CIC_CHECK(ops->invalidate_cache(ops->ctx, &bad, &inv, &diag) ==
                  LV_E_INTERNAL);
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.flags = 1u;
        CIC_CHECK(ops->invalidate_cache(ops->ctx, &bad, &inv, &diag) ==
                  LV_E_INTERNAL);
        CIC_CHECK(ops->invalidate_cache(ops->ctx, NULL, &inv, &diag) ==
                  LV_E_INTERNAL);
        CIC_CHECK(ops->invalidate_cache(ops->ctx, &bad, NULL, &diag) ==
                  LV_E_INTERNAL);
    }

    /* 3g. configure after a decision is refused (cic.configure_order). */
    rc = ops->configure(ops->ctx, &cfg, &diag);
    CIC_CHECK(rc == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
              diag.detail != NULL &&
              strcmp(diag.detail, "cic.configure_order") == 0);
    CIC_CHECK(lvmps_cic_runtime_stats_get(rtc, &st) == LV_OK);
    CIC_CHECK(st.decisions == st.legal + st.problem + st.undecidable);
    CIC_CHECK(st.errors == 0u);
    lvmps_cic_runtime_destroy(rtc);
    rtc = NULL;

    /* 4. Configure validation (fresh runtimes; failures leave defaults). */
    {
        lv_cic_runtime_config bad;
        CIC_CHECK(lvmps_cic_runtime_create(&rt2, (uint32_t)LV_JUDGE_TYPE, NULL,
                                           &diag) == LV_OK);
        ops = lvmps_cic_runtime_ops(rt2);
        memset(&bad, 0, sizeof(bad));
        bad.api_version = 99u;
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.pool.instances = 1u;
        rc = ops->configure(ops->ctx, &bad, &diag);
        CIC_CHECK(rc == LV_E_TYPE_MISMATCH &&
                  diag.reason == LV_REASON_ABI_INCOMPATIBLE);
        bad.api_version = LVMPS_CIC_API_VERSION;
        bad.struct_size = 1u;
        CIC_CHECK(ops->configure(ops->ctx, &bad, &diag) == LV_E_INTERNAL);
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.pool.instances = 0u;
        rc = ops->configure(ops->ctx, &bad, &diag);
        CIC_CHECK(rc == LV_E_TYPE_MISMATCH &&
                  diag.reason == LV_REASON_MISSING_COVERAGE &&
                  diag.detail != NULL && strcmp(diag.detail, "cic.config") == 0);
        bad.pool.instances = 1u;
        bad.pool.queue_max = LVMPS_CIC_MAX_QUEUE + 1u;
        CIC_CHECK(ops->configure(ops->ctx, &bad, &diag) == LV_E_TYPE_MISMATCH);
        bad.pool.queue_max = 0u;
        bad.cache.enabled = 1u;
        bad.cache.capacity = 0u;
        CIC_CHECK(ops->configure(ops->ctx, &bad, &diag) == LV_E_TYPE_MISMATCH);
        bad.cache.capacity = LVMPS_CIC_MAX_CACHE_ENTRIES + 1u;
        CIC_CHECK(ops->configure(ops->ctx, &bad, &diag) == LV_E_TYPE_MISMATCH);
        bad.cache.enabled = 0u;
        bad.cache.capacity = 0u;
        bad.pool.limits.term_cap = LVMPS_CIC_TERM_CAP_MIN - 1u;
        CIC_CHECK(ops->configure(ops->ctx, &bad, &diag) == LV_E_TYPE_MISMATCH);
        bad.pool.limits.term_cap = 0u;
        bad.pool.flags = 1u;
        CIC_CHECK(ops->configure(ops->ctx, &bad, &diag) == LV_E_INTERNAL);
        bad.pool.flags = 0u;
        bad.flags = 1u;
        CIC_CHECK(ops->configure(ops->ctx, &bad, &diag) == LV_E_INTERNAL);
        bad.flags = 0u;
        /* Failed configurations did not consume the one-time configure. */
        bad.pool.instances = 1u;
        bad.pool.queue_max = 0u;
        bad.pool.limits.term_cap = 0u;
        bad.pool.limits.pool_cap = 0u;
        bad.pool.limits.theta_cap = 0u;
        bad.cache.enabled = 1u;
        bad.cache.capacity = 1u;
        CIC_CHECK(ops->configure(ops->ctx, &bad, &diag) == LV_OK);
        CIC_CHECK(ops->get_cache_stats(ops->ctx, &cs, &diag) == LV_OK);
        CIC_CHECK(cs.capacity == 1u);
        lvmps_cic_runtime_destroy(rt2);
        rt2 = NULL;
    }

    /* 5. CONSTRAINT runtime: minimal model is UNDECIDABLE/MISSING_COVERAGE;
     * a proof-obligation model is LEGAL. */
    {
        lv_cic_model minimal;
        lv_judge_request req;
        const lv_decider *view;
        CIC_CHECK(lvmps_cic_runtime_create(&rt2, (uint32_t)LV_JUDGE_CONSTRAINT,
                                           NULL, &diag) == LV_OK);
        view = lvmps_cic_runtime_decider(rt2);
        CIC_CHECK(view != NULL && view->judge_kind == (uint32_t)LV_JUDGE_CONSTRAINT);
        CIC_CHECK(lvcic_model_build_minimal(&minimal, "base.test", "none",
                                            "none") == LV_OK);
        CIC_CHECK(lvcic_model_encode(&minimal, bytes, sizeof(bytes), &len) == LV_OK);
        make_req(&req, (uint32_t)LV_JUDGE_CONSTRAINT, bytes, len, 200000u, 65536u,
                 128u);
        rc = view->decide(view->ctx, &req, &v);
        CIC_CHECK(expect_verdict(rc, &v, LV_TRI_UNDECIDABLE,
                                 LV_REASON_MISSING_COVERAGE,
                                 "constraint minimal") == 0);
        CIC_CHECK(cic_test_model_id(&m) == LV_OK);
        CIC_CHECK(decide_model(rt2, &m, 200000u, &v, NULL, NULL, NULL) == LV_OK);
        CIC_CHECK(expect_verdict(LV_OK, &v, LV_TRI_LEGAL, LV_REASON_NONE,
                                 "constraint id") == 0);
        CIC_CHECK(lvmps_cic_runtime_stats_get(rt2, &st) == LV_OK);
        CIC_CHECK(st.decisions == 2u && st.undecidable == 1u &&
                  st.legal == 1u && st.problem == 0u);
        lvmps_cic_runtime_destroy(rt2);
        rt2 = NULL;
    }

    /* 6. Defensive NULL handling. */
    {
        lv_cic_stats st2;
        lvmps_cic_runtime_destroy(NULL);
        CIC_CHECK(lvmps_cic_runtime_decider(NULL) == NULL);
        CIC_CHECK(lvmps_cic_runtime_ops(NULL) == NULL);
        CIC_CHECK(lvmps_cic_runtime_stats_get(NULL, &st2) == LV_E_INTERNAL);
        CIC_CHECK(lvmps_cic_runtime_create(NULL, (uint32_t)LV_JUDGE_TYPE, NULL,
                                           &diag) == LV_E_INTERNAL);
        CIC_CHECK(lvmps_cic_runtime_create(&rt2, 99u, NULL, &diag) ==
                  LV_E_INTERNAL);
        CIC_CHECK(rt2 == NULL);
    }

    printf("PASS cic_m2_runtime_test\n");
    return 0;
}

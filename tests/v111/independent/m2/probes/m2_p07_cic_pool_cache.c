/* M2-P07 CIC 判定池/多实例/并发/缓存/失效/不可用失败关闭 (EU7; MPS-42/43).
 *
 * Independent public-ABI probe (V lane, task-30). Oracle: O8, D13 5.4/11.1/7.2/
 * 7.7, T5 MPS-42/43, frozen M2 public headers (kernel/cic.h).
 *
 * Standard independent path: prepare host objects, load the real
 * kplug_decider_cic.so directly through the public kernel plugin loader,
 * resolve lvmps_decider_cic_ops_v1, configure BEFORE the first decision, then
 * drive the real decider through lvmps_judge_decide (TYPE).
 */
#include "m2_helpers.h"
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/plugin.h>

#include <pthread.h>
#include <stdio.h>
#include <string.h>

static m2_fixture g_fx;
static const lv_cic_decider_ops *g_cic;
static const lv_decider *g_dec;
static uint8_t g_model[1024];
static size_t g_model_len;
static uint8_t g_bad_model[1024];
static size_t g_bad_len;

static lv_err decide_once(const uint8_t *model, size_t len, uint64_t steps,
                          uint64_t bytes, uint32_t depth, lv_verdict *v,
                          lv_diag *diag) {
    lv_judge_request req;
    memset(&req, 0, sizeof(req));
    req.judge_kind = LV_JUDGE_TYPE;
    req.view_codec = LVMPS_TYPE_MODEL_VIEW_CODEC_V1;
    req.view.ptr = model;
    req.view.len = len;
    req.facts_codec = 0u;
    req.mode = LV_MODE_RESTRICTED;
    req.budget.steps = steps;
    req.budget.bytes = bytes;
    req.budget.depth = depth;
    return lvmps_judge_decide(g_fx.judge, &req, v, diag);
}

typedef struct p07_thread_arg {
    int index;
    int iters;
    int ok;
    int bad_verdicts;
    int other_errors;
    uint64_t legal_count;
} p07_thread_arg;

static void *p07_worker(void *arg) {
    p07_thread_arg *a = (p07_thread_arg *)arg;
    int i;
    for (i = 0; i < a->iters; i++) {
        lv_verdict v;
        lv_diag d;
        lv_err e;
        memset(&v, 0, sizeof(v));
        lvmps_diag_clear(&d);
        /* distinct budget per call/thread forces distinct cache keys while
         * remaining sufficient for the minimal model; exercises the pool. */
        e = decide_once(g_model, g_model_len, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                        LVMPS_TYPE_MODEL_BUDGET_BYTES,
                        100u + (uint32_t)(a->index * 16 + i), &v, &d);
        if (e != LV_OK) {
            a->other_errors++;
        } else if (v.verdict == LV_TRI_LEGAL && v.status == LV_OK) {
            a->legal_count++;
        } else if (v.verdict == LV_TRI_PROBLEM) {
            a->bad_verdicts++;
        } else {
            a->other_errors++;
        }
    }
    a->ok = (a->bad_verdicts == 0 && a->other_errors == 0);
    return NULL;
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason reason;
    char path[1024];
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    void *sym = NULL;
    lv_cic_config_info ci;
    lv_cic_pool_stats ps0, ps1;
    lv_cic_cache_stats cs0, cs1, cs2, cs3;
    lv_cic_runtime_config rcfg;
    lv_verdict v;
    m2_init(&ctx, "M2-P07", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);

    /* prepare only (no boot, no decider decision has happened yet) */
    err = m2_fx_prepare(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "host_objects_prepared_without_boot", err == LV_OK,
             "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);

    (void)snprintf(path, sizeof(path), "%s/kplug_decider_cic.so", m2_plugin_dir());
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = "kplug.decider_cic";
    spec.expected_id_hash = lvmps_fnv1a64("kplug.decider_cic", strlen("kplug.decider_cic"));
    spec.expected_version = 0u; /* skip expected-version check; loader validates descriptor */
    spec.role = LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 1u;
    memset(&rec, 0, sizeof(rec));
    err = lvmps_plugin_loader_load(g_fx.loader, path, &spec, &rec, &diag);
    m2_check(&ctx, "decider_cic_loaded_directly_via_public_kernel_loader",
             err == LV_OK && rec.state == LV_PLUGIN_ACTIVE,
             "err=%u (%s) state=%u path=%s reason=%d", err, lvmps_err_name(err),
             rec.state, path, (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);

    /* resolve M1 decider view and M2 ops view from the same plugin */
    err = lvmps_plugin_loader_resolve(g_fx.loader, rec.load_id,
                                      "lvmps_decider_cic_v1", &sym);
    m2_check(&ctx, "m1_decider_symbol_resolved", err == LV_OK && sym != NULL,
             "err=%u sym=%p", err, sym);
    g_dec = err == LV_OK ? ((const lv_decider *(*)(void))sym)() : NULL;
    sym = NULL;
    err = lvmps_plugin_loader_resolve(g_fx.loader, rec.load_id,
                                      LVMPS_DECIDER_CIC_OPS_SYMBOL, &sym);
    m2_check(&ctx, "m2_cic_ops_symbol_resolved", err == LV_OK && sym != NULL,
             "err=%u (%s) sym=%p", err, lvmps_err_name(err), sym);
    g_cic = err == LV_OK ? ((const lv_cic_decider_ops *(*)(void))sym)() : NULL;
    m2_check(&ctx, "cic_ops_abi_and_ctx_present",
             g_cic != NULL && g_cic->api_version == LVMPS_CIC_API_VERSION &&
             g_cic->get_config_info != NULL && g_cic->configure != NULL &&
             g_cic->get_pool_stats != NULL && g_cic->get_cache_stats != NULL &&
             g_cic->invalidate_cache != NULL && g_cic->ctx != NULL,
             "ops=%p api=%u", (const void *)g_cic, g_cic ? g_cic->api_version : 0u);
    if (g_cic == NULL || g_cic->api_version != LVMPS_CIC_API_VERSION) return m2_finish(&ctx);

    /* --- config/version identity before configure --- */
    memset(&ci, 0, sizeof(ci));
    ci.struct_size = (uint32_t)sizeof(ci);
    err = g_cic->get_config_info(g_cic->ctx, &ci, &diag);
    m2_check(&ctx, "config_info_identity_versions_and_capabilities",
             err == LV_OK && ci.adapter_version == LVMPS_CIC_ADAPTER_VERSION &&
             ci.model_codec_version == LVMPS_CIC_MODEL_CODEC_VERSION &&
             ci.model_encoding_version == LVMPS_CIC_MODEL_ENCODING_VERSION &&
             ci.model_schema_version == LVMPS_CIC_MODEL_SCHEMA_VERSION &&
             ci.cache_format == LVMPS_CIC_CACHE_FORMAT_V1 &&
             ci.cache_key_version == LVMPS_CIC_CACHE_KEY_V1 &&
             ci.evidence_version == LVMPS_CIC_EVIDENCE_VERSION &&
             ci.decider_version == LVMPS_CIC_EVIDENCE_VERSION &&
             (ci.capabilities & (LV_CIC_CAP_IND | LV_CIC_CAP_CONSTRUCT |
                                 LV_CIC_CAP_CASE | LV_CIC_CAP_LETIN)) ==
                 (LV_CIC_CAP_IND | LV_CIC_CAP_CONSTRUCT | LV_CIC_CAP_CASE |
                  LV_CIC_CAP_LETIN) &&
             (ci.boundaries & LV_CIC_BOUNDARY_FIX_WELLFOUNDED) != 0u &&
             ci.cic_commit_hash != 0u && ci.cic_config_digest != 0u &&
             ci.config_digest != 0u && ci.max_instances >= 2u &&
             ci.max_limits.pool_cap == LVMPS_CIC_POOL_CAP_MAX,
             "err=%u adapter=%u decider=%u ev=%u caps=0x%x bnd=0x%x commits=%llx cfg=%llx digest=%llx",
             err, ci.adapter_version, ci.decider_version, ci.evidence_version,
             ci.capabilities, ci.boundaries,
             (unsigned long long)ci.cic_commit_hash,
             (unsigned long long)ci.cic_config_digest,
             (unsigned long long)ci.config_digest);

    /* build models */
    g_model_len = m2_model_minimal(g_model, sizeof(g_model), "m2v.p07.scope",
                                   "abstraction", "residual");
    g_bad_len = m2_model_bad_obligation(g_bad_model, sizeof(g_bad_model),
                                        "m2v.p07.badscope", "abstraction", "residual");
    m2_check(&ctx, "models_built", g_model_len > 0u && g_bad_len > 0u,
             "legal_len=%zu bad_len=%zu", g_model_len, g_bad_len);

    /* --- configure pool+cache once; second configure rejected --- */
    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.api_version = LVMPS_CIC_API_VERSION;
    rcfg.struct_size = (uint32_t)sizeof(rcfg);
    rcfg.pool.instances = 2u;
    rcfg.pool.queue_max = 8u;
    rcfg.pool.limits.term_cap = 0u;
    rcfg.pool.limits.pool_cap = 0u;
    rcfg.pool.limits.theta_cap = 0u;
    rcfg.cache.enabled = 1u;
    rcfg.cache.capacity = 8u;
    err = g_cic->configure(g_cic->ctx, &rcfg, &diag);
    m2_check(&ctx, "configure_two_instances_cache_enabled_ok", err == LV_OK,
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err),
             (int)diag.reason, diag.detail ? diag.detail : "(null)");
    err = g_cic->configure(g_cic->ctx, &rcfg, &diag);
    reason = diag.reason;
    m2_check(&ctx, "second_configure_rejected_configure_order",
             err == LV_E_NOT_READY && reason == LV_REASON_NOT_READY &&
             diag.detail != NULL && strstr(diag.detail, "cic.configure_order") != NULL,
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err),
             (int)reason, diag.detail ? diag.detail : "(null)");

    memset(&ps0, 0, sizeof(ps0));
    ps0.struct_size = (uint32_t)sizeof(ps0);
    err = g_cic->get_pool_stats(g_cic->ctx, &ps0, &diag);
    m2_check(&ctx, "pool_stats_two_instances_queue8",
             err == LV_OK && ps0.instance_count == 2u && ps0.queue_max == 8u &&
             ps0.quarantined == 0u && ps0.drift_failures == 0u,
             "err=%u instances=%u queue_max=%u quarantined=%llu drift=%llu self_checks=%llu",
             err, ps0.instance_count, ps0.queue_max,
             (unsigned long long)ps0.quarantined,
             (unsigned long long)ps0.drift_failures,
             (unsigned long long)ps0.self_checks);

    /* --- first legal decision: miss/store; second same key: hit --- */
    memset(&cs0, 0, sizeof(cs0));
    cs0.struct_size = (uint32_t)sizeof(cs0);
    g_cic->get_cache_stats(g_cic->ctx, &cs0, &diag);
    memset(&v, 0, sizeof(v));
    err = decide_once(g_model, g_model_len, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                      LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH,
                      &v, &diag);
    m2_check(&ctx, "first_decision_legal_evidence_v2",
             err == LV_OK && v.verdict == LV_TRI_LEGAL && v.status == LV_OK &&
             v.evidence.kind == LV_EVIDENCE_CIC &&
             v.evidence.version == LVMPS_CIC_EVIDENCE_VERSION &&
             v.evidence.len == g_model_len &&
             v.evidence.digest == lvmps_fnv1a64(g_model, g_model_len),
             "err=%u verdict=%d ev_v=%u ev_len=%zu", err, (int)v.verdict,
             v.evidence.version, v.evidence.len);
    memset(&cs1, 0, sizeof(cs1));
    cs1.struct_size = (uint32_t)sizeof(cs1);
    g_cic->get_cache_stats(g_cic->ctx, &cs1, &diag);
    m2_check(&ctx, "first_decision_cache_miss_store",
             cs1.misses >= cs0.misses + 1u && cs1.stores >= cs0.stores + 1u &&
             cs1.entries >= 1u && cs1.last_key_digest != 0u,
             "misses %llu->%llu stores %llu->%llu entries=%u",
             (unsigned long long)cs0.misses, (unsigned long long)cs1.misses,
             (unsigned long long)cs0.stores, (unsigned long long)cs1.stores,
             cs1.entries);
    memset(&v, 0, sizeof(v));
    err = decide_once(g_model, g_model_len, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                      LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH,
                      &v, &diag);
    memset(&cs2, 0, sizeof(cs2));
    cs2.struct_size = (uint32_t)sizeof(cs2);
    g_cic->get_cache_stats(g_cic->ctx, &cs2, &diag);
    m2_check(&ctx, "same_key_second_decision_cache_hit_same_evidence",
             err == LV_OK && v.verdict == LV_TRI_LEGAL &&
             v.evidence.version == LVMPS_CIC_EVIDENCE_VERSION &&
             cs2.hits >= cs1.hits + 1u && cs2.misses == cs1.misses,
             "err=%u verdict=%d hits %llu->%llu misses %llu->%llu",
             err, (int)v.verdict, (unsigned long long)cs1.hits,
             (unsigned long long)cs2.hits, (unsigned long long)cs1.misses,
             (unsigned long long)cs2.misses);

    /* --- different budget -> different key -> miss (never wrong hit) --- */
    memset(&v, 0, sizeof(v));
    err = decide_once(g_model, g_model_len, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                      LVMPS_TYPE_MODEL_BUDGET_BYTES, 100u, &v, &diag);
    memset(&cs3, 0, sizeof(cs3));
    cs3.struct_size = (uint32_t)sizeof(cs3);
    g_cic->get_cache_stats(g_cic->ctx, &cs3, &diag);
    m2_check(&ctx, "different_budget_key_misses_not_hit",
             err == LV_OK && v.verdict == LV_TRI_LEGAL &&
             cs3.misses >= cs2.misses + 1u && cs3.hits == cs2.hits,
             "err=%u verdict=%d misses %llu->%llu hits %llu->%llu",
             err, (int)v.verdict, (unsigned long long)cs2.misses,
             (unsigned long long)cs3.misses, (unsigned long long)cs2.hits,
             (unsigned long long)cs3.hits);

    /* --- problem model: PROBLEM cached with same key; never turned LEGAL --- */
    memset(&v, 0, sizeof(v));
    err = decide_once(g_bad_model, g_bad_len, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                      LVMPS_TYPE_MODEL_BUDGET_BYTES, LVMPS_TYPE_MODEL_BUDGET_DEPTH,
                      &v, &diag);
    {
        lv_verdict v2;
        memset(&v2, 0, sizeof(v2));
        lv_err e2 = decide_once(g_bad_model, g_bad_len, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                                LVMPS_TYPE_MODEL_BUDGET_BYTES,
                                LVMPS_TYPE_MODEL_BUDGET_DEPTH, &v2, &diag);
        m2_check(&ctx, "problem_model_stays_problem_on_hit_not_legal",
                 err == LV_OK && v.verdict == LV_TRI_PROBLEM &&
                 v.reason == LV_REASON_TYPE_MISMATCH &&
                 e2 == LV_OK && v2.verdict == LV_TRI_PROBLEM &&
                 v2.reason == LV_REASON_TYPE_MISMATCH,
                 "err=%u verdict=%d reason=%d second_err=%u second_verdict=%d",
                 err, (int)v.verdict, (int)v.reason, e2, (int)v2.verdict);
    }

    /* --- cache eviction does not change verdict (capacity 8) --- */
    {
        int i;
        int all_legal = 1;
        for (i = 0; i < 12; i++) {
            lv_verdict vv;
            memset(&vv, 0, sizeof(vv));
            err = decide_once(g_model, g_model_len, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                              LVMPS_TYPE_MODEL_BUDGET_BYTES, 200u + (uint32_t)i,
                              &vv, &diag);
            if (err != LV_OK || vv.verdict != LV_TRI_LEGAL) all_legal = 0;
        }
        memset(&cs3, 0, sizeof(cs3));
        cs3.struct_size = (uint32_t)sizeof(cs3);
        g_cic->get_cache_stats(g_cic->ctx, &cs3, &diag);
        m2_check(&ctx, "cache_eviction_bounded_and_verdict_stable",
                 all_legal && cs3.evictions >= 1u && cs3.entries <= 8u,
                 "all_legal=%d evictions=%llu entries=%u",
                 all_legal, (unsigned long long)cs3.evictions, cs3.entries);
    }

    /* --- invalidate_cache scopes --- */
    {
        lv_cic_cache_filter f;
        lv_cic_invalidate_result ir;
        /* invalid filter scope -> E_INTERNAL/cic.args */
        memset(&f, 0, sizeof(f));
        memset(&ir, 0, sizeof(ir));
        f.struct_size = (uint32_t)sizeof(f);
        f.scope = 99u;
        ir.struct_size = (uint32_t)sizeof(ir);
        err = g_cic->invalidate_cache(g_cic->ctx, &f, &ir, &diag);
        reason = diag.reason;
        m2_check(&ctx, "invalidate_invalid_scope_rejected_args",
                 err == LV_E_INTERNAL && reason == LV_REASON_INTERNAL &&
                 diag.detail != NULL && strstr(diag.detail, "cic.args") != NULL,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err),
                 (int)reason, diag.detail ? diag.detail : "(null)");
        /* BY_MODEL_HASH with zero hash -> rejected */
        memset(&f, 0, sizeof(f));
        f.struct_size = (uint32_t)sizeof(f);
        f.scope = LV_CIC_CACHE_INVALIDATE_BY_MODEL_HASH;
        f.model_hash = 0u;
        err = g_cic->invalidate_cache(g_cic->ctx, &f, &ir, &diag);
        m2_check(&ctx, "invalidate_by_model_hash_zero_rejected",
                 err == LV_E_INTERNAL, "err=%u (%s) reason=%d", err,
                 lvmps_err_name(err), (int)diag.reason);

        /* BY_MODEL_HASH matching current model */
        memset(&f, 0, sizeof(f));
        memset(&ir, 0, sizeof(ir));
        f.struct_size = (uint32_t)sizeof(f);
        f.scope = LV_CIC_CACHE_INVALIDATE_BY_MODEL_HASH;
        f.model_hash = lvmps_fnv1a64(g_model, g_model_len);
        ir.struct_size = (uint32_t)sizeof(ir);
        memset(&cs0, 0, sizeof(cs0));
        cs0.struct_size = (uint32_t)sizeof(cs0);
        g_cic->get_cache_stats(g_cic->ctx, &cs0, &diag);
        err = g_cic->invalidate_cache(g_cic->ctx, &f, &ir, &diag);
        m2_check(&ctx, "invalidate_by_model_hash_matches_entries",
                 err == LV_OK && ir.matched >= 1u && ir.invalidated >= 1u &&
                 ir.config_digest == ci.config_digest,
                 "err=%u matched=%u invalidated=%u remaining=%llu",
                 err, ir.matched, ir.invalidated,
                 (unsigned long long)ir.remaining);
        /* decide -> miss + store re-computes */
        memset(&cs1, 0, sizeof(cs1));
        cs1.struct_size = (uint32_t)sizeof(cs1);
        g_cic->get_cache_stats(g_cic->ctx, &cs1, &diag);
        memset(&v, 0, sizeof(v));
        err = decide_once(g_model, g_model_len, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                          LVMPS_TYPE_MODEL_BUDGET_BYTES,
                          LVMPS_TYPE_MODEL_BUDGET_DEPTH, &v, &diag);
        memset(&cs2, 0, sizeof(cs2));
        cs2.struct_size = (uint32_t)sizeof(cs2);
        g_cic->get_cache_stats(g_cic->ctx, &cs2, &diag);
        m2_check(&ctx, "after_invalidation_recomputed_on_miss_not_stale_hit",
                 err == LV_OK && v.verdict == LV_TRI_LEGAL &&
                 cs2.misses >= cs1.misses + 1u &&
                 cs2.invalidations >= cs1.invalidations,
                 "err=%u verdict=%d misses %llu->%llu invalidations %llu->%llu",
                 err, (int)v.verdict, (unsigned long long)cs1.misses,
                 (unsigned long long)cs2.misses,
                 (unsigned long long)cs1.invalidations,
                 (unsigned long long)cs2.invalidations);

        /* BY_KEY_DIGEST using last_key_digest */
        memset(&f, 0, sizeof(f));
        memset(&ir, 0, sizeof(ir));
        f.struct_size = (uint32_t)sizeof(f);
        f.scope = LV_CIC_CACHE_INVALIDATE_BY_KEY_DIGEST;
        f.key_digest = cs2.last_key_digest;
        ir.struct_size = (uint32_t)sizeof(ir);
        err = g_cic->invalidate_cache(g_cic->ctx, &f, &ir, &diag);
        m2_check(&ctx, "invalidate_by_key_digest_matches_last_entry",
                 err == LV_OK && cs2.last_key_digest != 0u &&
                 ir.matched >= 1u,
                 "err=%u matched=%u invalidated=%u key=%llx", err, ir.matched,
                 ir.invalidated, (unsigned long long)cs2.last_key_digest);

        /* BY_CONFIG current digest -> entries not matching current = 0 */
        memset(&f, 0, sizeof(f));
        memset(&ir, 0, sizeof(ir));
        f.struct_size = (uint32_t)sizeof(f);
        f.scope = LV_CIC_CACHE_INVALIDATE_BY_CONFIG;
        f.config_digest = ci.config_digest;
        ir.struct_size = (uint32_t)sizeof(ir);
        err = g_cic->invalidate_cache(g_cic->ctx, &f, &ir, &diag);
        m2_check(&ctx, "invalidate_by_config_current_digest_matches_nothing",
                 err == LV_OK && ir.matched == 0u && ir.invalidated == 0u,
                 "err=%u matched=%u invalidated=%u", err, ir.matched, ir.invalidated);
        /* BY_CONFIG zero -> clears all; first store one entry via a decision */
        {
            lv_verdict vv;
            memset(&vv, 0, sizeof(vv));
            (void)decide_once(g_model, g_model_len, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                              LVMPS_TYPE_MODEL_BUDGET_BYTES,
                              LVMPS_TYPE_MODEL_BUDGET_DEPTH, &vv, &diag);
        }
        memset(&ir, 0, sizeof(ir));
        f.config_digest = 0u;
        ir.struct_size = (uint32_t)sizeof(ir);
        err = g_cic->invalidate_cache(g_cic->ctx, &f, &ir, &diag);
        m2_check(&ctx, "invalidate_by_config_zero_clears_all",
                 err == LV_OK && ir.matched >= 1u && ir.remaining == 0u,
                 "err=%u matched=%u remaining=%llu", err, ir.matched,
                 (unsigned long long)ir.remaining);
    }

    /* --- concurrent decisions across 2 pool instances --- */
    {
        pthread_t th[4];
        p07_thread_arg args[4];
        int i;
        memset(args, 0, sizeof(args));
        memset(&ps1, 0, sizeof(ps1));
        ps1.struct_size = (uint32_t)sizeof(ps1);
        g_cic->get_pool_stats(g_cic->ctx, &ps1, &diag);
        for (i = 0; i < 4; i++) {
            args[i].index = i;
            args[i].iters = 8;
            args[i].ok = 0;
            (void)pthread_create(&th[i], NULL, p07_worker, &args[i]);
        }
        for (i = 0; i < 4; i++) (void)pthread_join(th[i], NULL);
        {
            int ok = 1, legal_total = 0;
            p07_thread_arg *a = args;
            for (i = 0; i < 4; i++) {
                if (!args[i].ok || args[i].bad_verdicts != 0 ||
                    args[i].other_errors != 0) ok = 0;
                legal_total += (int)args[i].legal_count;
            }
            memset(&ps0, 0, sizeof(ps0));
            ps0.struct_size = (uint32_t)sizeof(ps0);
            g_cic->get_pool_stats(g_cic->ctx, &ps0, &diag);
            m2_check(&ctx, "concurrent_pool_decisions_consistent_no_cross_talk",
                     ok && legal_total == 32 &&
                     ps0.decisions >= ps1.decisions + 32u &&
                     ps0.completed >= ps1.completed + 32u &&
                     ps0.failed == ps1.failed && ps0.quarantined == 0u,
                     "ok=%d legal=%d decisions %llu->%llu completed %llu->%llu failed %llu->%llu quarantined=%llu",
                     ok, legal_total, (unsigned long long)ps1.decisions,
                     (unsigned long long)ps0.decisions,
                     (unsigned long long)ps1.completed,
                     (unsigned long long)ps0.completed,
                     (unsigned long long)ps1.failed,
                     (unsigned long long)ps0.failed,
                     (unsigned long long)ps0.quarantined);
            (void)a;
        }
    }

    /* --- unload plugin: missing decider fails closed, never LEGAL --- */
    {
        lv_plugin_load_record after;
        memset(&after, 0, sizeof(after));
        err = lvmps_plugin_loader_unload(g_fx.loader, rec.load_id, &diag);
        m2_check(&ctx, "decider_plugin_unloaded", err == LV_OK,
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)diag.reason);
        memset(&v, 0, sizeof(v));
        lvmps_diag_clear(&diag);
        err = decide_once(g_model, g_model_len, LVMPS_TYPE_MODEL_BUDGET_STEPS,
                          LVMPS_TYPE_MODEL_BUDGET_BYTES,
                          LVMPS_TYPE_MODEL_BUDGET_DEPTH, &v, &diag);
        m2_check(&ctx, "after_unload_missing_decider_fails_closed_never_legal",
                 err == LV_E_UNJUDGED && v.verdict == LV_TRI_UNDECIDABLE &&
                 v.status == LV_E_UNJUDGED &&
                 (v.reason == LV_REASON_CHECKER_UNAVAILABLE ||
                  diag.reason == LV_REASON_CHECKER_UNAVAILABLE),
                 "err=%u (%s) verdict=%d status=%u reason=%d diag_reason=%d",
                 err, lvmps_err_name(err), (int)v.verdict, v.status,
                 (int)v.reason, (int)diag.reason);
    }

    return m2_finish(&ctx);
}

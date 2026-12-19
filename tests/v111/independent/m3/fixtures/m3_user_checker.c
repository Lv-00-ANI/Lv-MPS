/* Independent C user checker plugin fixture (M1).
 * Exports lvmps_user_plugin_v1 (hooks=CHECKER) and lvmps_checker_v1.
 * The verdict is read on each check from the file named by
 * M3V_USER_VERDICT_FILE (legal/problem/undecidable/budget/error/invalid).
 * Dependencies/type binding come from M3V_USER_* / M3V_BASE_CHECKER_* env set
 * by the probe before load.
 */
#include <lvmps/plugin/plugin.h>
#include <lvmps/plugin/checker.h>
#include "m3_user_common.h"

static lv_checker_ops g_ops;
static lv_checker_dep g_dep;
static char g_id[64] = "user.m3v.fixture.checker";
static uint64_t g_type_id;
static uint64_t g_type_version;
static int g_ready;

static lv_err checker_check(void *ctx, const lv_checker_query *query,
                            lv_verdict *out) {
    char vb[32];
    (void)ctx;
    (void)query;
    if (out == NULL) return LV_E_INTERNAL;
    m3v_read_verdict(vb, sizeof(vb));
    m3v_trace("check:%s", vb[0] ? vb : "legal");
    memset(out, 0, sizeof(*out));
    if (strcmp(vb, "problem") == 0) {
        out->verdict = LV_TRI_PROBLEM;
        out->reason = LV_REASON_OUT_OF_SCOPE;
        out->status = LV_OK;
    } else if (strcmp(vb, "undecidable") == 0) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->reason = LV_REASON_UNDECIDABLE;
        out->status = LV_OK;
    } else if (strcmp(vb, "budget") == 0) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->reason = LV_REASON_BUDGET_EXHAUSTED;
        out->status = LV_OK;
    } else if (strcmp(vb, "error") == 0) {
        out->verdict = LV_TRI_LEGAL;
        out->reason = LV_REASON_CHECKER_FAILED;
        out->status = LV_E_INTERNAL;
    } else if (strcmp(vb, "invalid") == 0) {
        out->verdict = (lv_tri)99;
        out->reason = LV_REASON_NONE;
        out->status = LV_OK;
    } else {
        out->verdict = LV_TRI_LEGAL;
        out->reason = LV_REASON_NONE;
        out->status = LV_OK;
    }
    return out->status;
}

const lv_checker_ops *lvmps_checker_v1(void) {
    if (!g_ready) {
        g_type_id = m3v_env_u64("M3V_USER_TYPE_ID", 0u);
        g_type_version = m3v_env_u64("M3V_USER_TYPE_VERSION", 1u);
        g_dep.checker_id = strdup(getenv("M3V_BASE_CHECKER_ID") ? getenv("M3V_BASE_CHECKER_ID") : "");
        g_dep.checker_id_hash = m3v_env_u64("M3V_BASE_CHECKER_HASH", 0u);
        g_dep.min_version = (uint32_t)m3v_env_u64("M3V_BASE_CHECKER_VERSION", 1u);
        g_dep.reserved = 0u;
        g_ops.api_version = LVMPS_CHECKER_API_VERSION;
        g_ops.path_class = LV_CHECKER_FAST;
        g_ops.version = 1u;
        g_ops.flags = 0u;
        g_ops.checker_id = g_id;
        g_ops.checker_id_hash = m3v_fnv1a64(g_id, strlen(g_id));
        g_ops.type_id = g_type_id;
        g_ops.type_version = g_type_version;
        g_ops.content_hash = m3v_fnv1a64("user.m3v.fixture.checker|v1", 28u);
        if (g_ops.content_hash == 0u) g_ops.content_hash = 1u;
        g_ops.budget.steps = 200000ull;
        g_ops.budget.bytes = 65536ull;
        g_ops.budget.depth = 8u;
        g_ops.budget.reserved = 0u;
        g_ops.dependencies = &g_dep;
        g_ops.dependency_count = 1u;
        g_ops.ctx = NULL;
        g_ops.check = checker_check;
        g_ready = 1;
    }
    return &g_ops;
}

static lv_err chk_init(const lv_user_plugin_env *env, void **out) {
    m3v_trace("init");
    (void)env;
    *out = NULL;
    return LV_OK;
}
static lv_err chk_fini(void *p) { (void)p; m3v_trace("fini"); return LV_OK; }

static const lv_user_plugin_desc g_desc = {
    .api_version = LVMPS_USER_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = LV_PLUGIN_HOOK_CHECKER,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .plugin_id = "user.m3v.fixture.checker",
    .plugin_id_hash = 0u,
    .language = "c",
    .build_id = "m3v-probe-fixture-v1",
    .init = chk_init,
    .fini = chk_fini,
    .call = NULL,
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void) {
    static lv_user_plugin_desc d;
    static int ready = 0;
    if (!ready) {
        d = g_desc;
        d.plugin_id_hash = m3v_fnv1a64(d.plugin_id, strlen(d.plugin_id));
        ready = 1;
    }
    return &d;
}
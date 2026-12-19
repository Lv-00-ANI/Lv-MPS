/* lv-MPS v1.11 example: C direct user checker plugin (M1).
 *
 * Exports the user plugin entry (hooks = CHECKER) and the checker hook symbol
 * lvmps_checker_v1. A checker only judges the type layer (LEGAL / PROBLEM /
 * UNDECIDABLE); it never executes constraints or dispositions. The meta loader
 * validates the exported ops shape and get_checker_ops returns it; the type
 * system may register it as a USER checker only when its dependency chain is
 * rooted at a base checker (see m1-verifier P07 for a registration example).
 *
 * Environment knobs (demonstration only; never trust-bearing):
 *   LVMPS_DEMO_CHECKER_TYPE_ID       bound type id (default 0x3001)
 *   LVMPS_DEMO_CHECKER_TYPE_VERSION  bound type version (default 1)
 *   LVMPS_DEMO_CHECKER_DEP_ID        base checker id this checker depends on
 *                                    (empty = no dependency; USER checker
 *                                    registration requires a rooted chain)
 *   LVMPS_DEMO_CHECKER_DEP_HASH      FNV-1a 64 of the dependency id (computed
 *                                    if omitted)
 *   LVMPS_DEMO_CHECKER_VERDICT       legal (default) | problem | undecidable
 *
 * Build: -fPIC -shared -Iinclude (no host library linked). ASCII-only.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/plugin.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint64_t chk_fnv1a64(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 0xcbf29ce484222325ull;
    size_t i;

    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static uint64_t chk_env_u64(const char *name, uint64_t dflt)
{
    const char *s = getenv(name);

    if (s == NULL || s[0] == '\0') {
        return dflt;
    }
    return strtoull(s, NULL, 0);
}

static lv_tri g_verdict = LV_TRI_LEGAL;
static lv_reason g_verdict_reason = LV_REASON_NONE;
static lv_checker_ops g_ops;
static lv_checker_dep g_dep;
static char g_dep_id[96];
static int g_ready = 0;

static lv_err demo_checker_check(void *ctx, const lv_checker_query *query,
                                 lv_verdict *out)
{
    (void)ctx;
    (void)query;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = g_verdict;
    out->reason = g_verdict_reason;
    out->status = LV_OK;
    return LV_OK;
}

static const lv_checker_ops *demo_checker_ops(void)
{
    const char *dep;
    const char *verdict;

    if (!g_ready) {
        g_ops.api_version = LVMPS_CHECKER_API_VERSION;
        g_ops.path_class = (uint32_t)LV_CHECKER_FAST;
        g_ops.version = 1u;
        g_ops.flags = 0u;
        g_ops.checker_id = "example.user.checker";
        g_ops.checker_id_hash =
            chk_fnv1a64(g_ops.checker_id, strlen(g_ops.checker_id));
        g_ops.type_id = chk_env_u64("LVMPS_DEMO_CHECKER_TYPE_ID", 0x3001ull);
        g_ops.type_version =
            chk_env_u64("LVMPS_DEMO_CHECKER_TYPE_VERSION", 1ull);
        g_ops.content_hash =
            chk_fnv1a64("example.user.checker|content|v1", 31u);
        if (g_ops.content_hash == 0u) {
            g_ops.content_hash = 1u;
        }
        g_ops.ctx = NULL;
        g_ops.check = demo_checker_check;
        dep = getenv("LVMPS_DEMO_CHECKER_DEP_ID");
        if (dep != NULL && dep[0] != '\0' &&
            strlen(dep) < sizeof(g_dep_id)) {
            memcpy(g_dep_id, dep, strlen(dep) + 1u);
            g_dep.checker_id = g_dep_id;
            g_dep.checker_id_hash = chk_env_u64(
                "LVMPS_DEMO_CHECKER_DEP_HASH",
                chk_fnv1a64(g_dep_id, strlen(g_dep_id)));
            g_dep.min_version = 1u;
            g_dep.reserved = 0u;
            g_ops.dependencies = &g_dep;
            g_ops.dependency_count = 1u;
        } else {
            g_ops.dependencies = NULL;
            g_ops.dependency_count = 0u;
        }
        verdict = getenv("LVMPS_DEMO_CHECKER_VERDICT");
        if (verdict != NULL && strcmp(verdict, "problem") == 0) {
            g_verdict = LV_TRI_PROBLEM;
            g_verdict_reason = LV_REASON_OUT_OF_SCOPE;
        } else if (verdict != NULL && strcmp(verdict, "undecidable") == 0) {
            g_verdict = LV_TRI_UNDECIDABLE;
            g_verdict_reason = LV_REASON_UNDECIDABLE;
        } else {
            g_verdict = LV_TRI_LEGAL;
            g_verdict_reason = LV_REASON_NONE;
        }
        g_ready = 1;
    }
    return &g_ops;
}

static lv_err demo_checker_init(const lv_user_plugin_env *env, void **out)
{
    if (env == NULL || out == NULL ||
        env->api_version != LVMPS_USER_PLUGIN_API_VERSION ||
        env->struct_size < (uint32_t)sizeof(lv_user_plugin_env) ||
        !lvmps_cell_id_valid(env->cell) || env->plugin_id == NULL ||
        env->plugin_id_hash !=
            chk_fnv1a64(env->plugin_id, strlen(env->plugin_id))) {
        return LV_E_TYPE_MISMATCH;
    }
    *out = NULL;
    return LV_OK;
}

static lv_err demo_checker_fini(void *instance_state)
{
    (void)instance_state;
    return LV_OK;
}

static const lv_user_plugin_desc g_desc = {
    .api_version = LVMPS_USER_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = (uint32_t)LV_PLUGIN_HOOK_CHECKER,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .reserved = 0u,
    .plugin_id = "example.user.checker",
    .plugin_id_hash = 0u, /* filled in lvmps_user_plugin_v1() */
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved2 = 0u,
    .language = "c",
    .build_id = "m1-loop-checker-demo-v1",
    .init = demo_checker_init,
    .fini = demo_checker_fini,
    .call = NULL
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void)
{
    static lv_user_plugin_desc d;
    static int ready = 0;

    if (!ready) {
        d = g_desc;
        d.plugin_id_hash = chk_fnv1a64(d.plugin_id, strlen(d.plugin_id));
        ready = 1;
    }
    return &d;
}

const lv_checker_ops *lvmps_checker_v1(void)
{
    return demo_checker_ops();
}

/* M3.A2 meta loader extension ops unit tests (kernel/retire.h).
 *
 * Exercises lv_meta_loader_ext_ops (api_version=1) through the host service
 * entry lvmps_meta_loader_service_ext_ops() and through the exported
 * kplug_meta_loader.so symbol lvmps_meta_loader_ext_ops_v1:
 *   - get_hook_ops: AUTH/DISPOSAL/CHECKER ops for ACTIVE user plugins, hook
 *     kind scoping (BUSINESS/META out of scope), hook-not-declared, stale/
 *     non-ACTIVE records, null args, shape re-validation after mutation, and
 *     multi-instance isolation.
 *   - unload_checked: a real in-test lv_retire_guard_ops implementation with
 *     hold/release/query/stats that validates target arguments; NULL/invalid
 *     guard fail closed; live holds -> E_DRAINING (retire.refs) with the plugin
 *     still ACTIVE; query failure propagates; otherwise the normal unload path
 *     (fini failure -> UNLOAD_FAILED retry, live child drain, stale after
 *     UNLOADED, guard query runs outside the loader lock).
 *   - resolve_symbol: dlsym of known/missing symbols, stale/non-ACTIVE/UNLOADED
 *     states, null args, extra fixture symbol resolution, concurrent resolve
 *     against unload (no crash, closed error set, unload eventually succeeds).
 *   - the kplug_meta_loader.so wrapper export before init (fail-closed static
 *     ops) and after a real kernel-plugin load (bound state).
 *
 * The AUTH/DISPOSAL/CHECKER multi-hook fixture is compiled at test time from
 * an embedded source string into /var/tmp (write scope keeps test sources
 * under tests/v111/unit/m3_protocol_ext_*.c; no repository fixture is added)
 * and cleaned up before exit. ASCII-only.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/plugin/plugin.h>

#include "kernel/protocol/meta_loader.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef LVMPS_V111_BUILD_DIR
#define LVMPS_V111_BUILD_DIR "."
#endif
#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR LVMPS_V111_BUILD_DIR "/kplug"
#endif

#define T_ARENA_BYTES (2u * 1024u * 1024u)
#define T_ISSUANCE_DOMAIN 0x4D334558ull
#define T_REALM 0x4D334552ull
#define TG_MAX_HOLDS 8u

static int g_checks = 0;
static int g_fail = 0;
static char g_trace[256];

#define CHECK(cond, ...) \
    do { \
        g_checks += 1; \
        if (!(cond)) { \
            g_fail += 1; \
            (void)fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            (void)fprintf(stderr, __VA_ARGS__); \
            (void)fprintf(stderr, "\n"); \
        } \
    } while (0)

/* ------------------------------------------------------------ fixture source */

static const char g_fixture_src[] =
    "#include <lvmps/abi.h>\n"
    "#include <lvmps/common.h>\n"
    "#include <lvmps/plugin/auth.h>\n"
    "#include <lvmps/plugin/checker.h>\n"
    "#include <lvmps/plugin/disposal.h>\n"
    "#include <lvmps/plugin/plugin.h>\n"
    "\n"
    "#include <stdint.h>\n"
    "#include <string.h>\n"
    "\n"
    "static uint64_t fx_fnv(const void *d, size_t n)\n"
    "{\n"
    "    const uint8_t *p = (const uint8_t *)d;\n"
    "    uint64_t h = 0xcbf29ce484222325ull;\n"
    "    size_t i;\n"
    "\n"
    "    for (i = 0u; i < n; ++i) {\n"
    "        h ^= (uint64_t)p[i];\n"
    "        h *= 0x100000001b3ull;\n"
    "    }\n"
    "    return h;\n"
    "}\n"
    "\n"
    "static lv_auth_ops g_auth;\n"
    "static lv_disposal_ops g_disp;\n"
    "static lv_checker_ops g_chk;\n"
    "static lv_checker_budget g_budget;\n"
    "static int g_ready;\n"
    "\n"
    "static lv_err fx_auth_decide(void *ctx, const lv_auth_query *query,\n"
    "                             lv_auth_result *out)\n"
    "{\n"
    "    (void)ctx;\n"
    "    (void)query;\n"
    "    if (out == NULL) {\n"
    "        return LV_E_INTERNAL;\n"
    "    }\n"
    "    memset(out, 0, sizeof(*out));\n"
    "    out->verdict = LV_TRI_PROBLEM;\n"
    "    out->action = (uint32_t)LV_AUTH_DENY;\n"
    "    out->status = LV_E_INTERNAL;\n"
    "    out->reason = (uint32_t)LV_REASON_INTERNAL;\n"
    "    return LV_E_INTERNAL;\n"
    "}\n"
    "\n"
    "static lv_err fx_dispose(void *ctx, const lv_disposal_request *request,\n"
    "                         lv_disposal_result *out)\n"
    "{\n"
    "    (void)ctx;\n"
    "    (void)request;\n"
    "    if (out == NULL) {\n"
    "        return LV_E_INTERNAL;\n"
    "    }\n"
    "    memset(out, 0, sizeof(*out));\n"
    "    out->verdict = LV_TRI_PROBLEM;\n"
    "    out->outcome = (uint32_t)LV_DISPOSAL_FAILED;\n"
    "    out->status = LV_E_INTERNAL;\n"
    "    out->reason = (uint32_t)LV_REASON_INTERNAL;\n"
    "    return LV_E_INTERNAL;\n"
    "}\n"
    "\n"
    "static lv_err fx_check(void *ctx, const lv_checker_query *query,\n"
    "                       lv_verdict *out)\n"
    "{\n"
    "    (void)ctx;\n"
    "    (void)query;\n"
    "    if (out == NULL) {\n"
    "        return LV_E_INTERNAL;\n"
    "    }\n"
    "    memset(out, 0, sizeof(*out));\n"
    "    out->verdict = LV_TRI_PROBLEM;\n"
    "    out->status = LV_E_INTERNAL;\n"
    "    out->reason = (uint32_t)LV_REASON_INTERNAL;\n"
    "    return LV_E_INTERNAL;\n"
    "}\n"
    "\n"
    "static void fx_build(void)\n"
    "{\n"
    "    g_budget.steps = 8u;\n"
    "    g_budget.bytes = 16u;\n"
    "    g_budget.depth = 2u;\n"
    "    g_budget.reserved = 0u;\n"
    "\n"
    "    memset(&g_auth, 0, sizeof(g_auth));\n"
    "    g_auth.api_version = LVMPS_AUTH_API_VERSION;\n"
    "    g_auth.path_class = (uint32_t)LV_AUTH_FAST;\n"
    "    g_auth.version = 1u;\n"
    "    g_auth.flags = 0u;\n"
    "    g_auth.provider_id = \"example.ext.auth\";\n"
    "    g_auth.provider_id_hash =\n"
    "        fx_fnv(g_auth.provider_id, strlen(g_auth.provider_id));\n"
    "    g_auth.ctx = NULL;\n"
    "    g_auth.decide = fx_auth_decide;\n"
    "    g_auth.observe = NULL;\n"
    "\n"
    "    memset(&g_disp, 0, sizeof(g_disp));\n"
    "    g_disp.api_version = LVMPS_DISPOSAL_API_VERSION;\n"
    "    g_disp.path_class = (uint32_t)LV_DISPOSAL_FAST;\n"
    "    g_disp.version = 1u;\n"
    "    g_disp.flags = 0u;\n"
    "    g_disp.plugin_id = \"example.ext.disposal\";\n"
    "    g_disp.plugin_id_hash =\n"
    "        fx_fnv(g_disp.plugin_id, strlen(g_disp.plugin_id));\n"
    "    g_disp.categories = 1u;\n"
    "    g_disp.max_retries = 0u;\n"
    "    g_disp.ctx = NULL;\n"
    "    g_disp.dispose = fx_dispose;\n"
    "\n"
    "    memset(&g_chk, 0, sizeof(g_chk));\n"
    "    g_chk.api_version = LVMPS_CHECKER_API_VERSION;\n"
    "    g_chk.path_class = (uint32_t)LV_CHECKER_FAST;\n"
    "    g_chk.version = 1u;\n"
    "    g_chk.flags = 0u;\n"
    "    g_chk.checker_id = \"example.ext.checker\";\n"
    "    g_chk.checker_id_hash =\n"
    "        fx_fnv(g_chk.checker_id, strlen(g_chk.checker_id));\n"
    "    g_chk.type_id = 0x3001ull;\n"
    "    g_chk.type_version = 1u;\n"
    "    g_chk.content_hash =\n"
    "        fx_fnv(\"example.ext.checker|content|v1\",\n"
    "               strlen(\"example.ext.checker|content|v1\"));\n"
    "    if (g_chk.content_hash == 0u) {\n"
    "        g_chk.content_hash = 1u;\n"
    "    }\n"
    "    g_chk.budget = g_budget;\n"
    "    g_chk.dependencies = NULL;\n"
    "    g_chk.dependency_count = 0u;\n"
    "    g_chk.ctx = NULL;\n"
    "    g_chk.check = fx_check;\n"
    "    g_ready = 1;\n"
    "}\n"
    "\n"
    "static lv_err fx_init(const lv_user_plugin_env *env, void **instance_state)\n"
    "{\n"
    "    if (env == NULL || instance_state == NULL ||\n"
    "        env->api_version != LVMPS_USER_PLUGIN_API_VERSION ||\n"
    "        env->struct_size < (uint32_t)sizeof(lv_user_plugin_env) ||\n"
    "        !lvmps_cell_id_valid(env->cell) || env->plugin_id == NULL ||\n"
    "        env->plugin_id_hash != fx_fnv(env->plugin_id, strlen(env->plugin_id))) {\n"
    "        return LV_E_TYPE_MISMATCH;\n"
    "    }\n"
    "    if (!g_ready) {\n"
    "        fx_build();\n"
    "    }\n"
    "    *instance_state = NULL;\n"
    "    return LV_OK;\n"
    "}\n"
    "\n"
    "static lv_err fx_fini(void *instance_state)\n"
    "{\n"
    "    (void)instance_state;\n"
    "    return LV_OK;\n"
    "}\n"
    "\n"
    "const lv_user_plugin_desc *lvmps_user_plugin_v1(void)\n"
    "{\n"
    "    static lv_user_plugin_desc d;\n"
    "    static int ready = 0;\n"
    "\n"
    "    if (!ready) {\n"
    "        memset(&d, 0, sizeof(d));\n"
    "        d.api_version = LVMPS_USER_PLUGIN_API_VERSION;\n"
    "        d.struct_size = (uint32_t)sizeof(d);\n"
    "        d.hooks = (uint32_t)(LV_PLUGIN_HOOK_AUTH | LV_PLUGIN_HOOK_DISPOSAL |\n"
    "                             LV_PLUGIN_HOOK_CHECKER);\n"
    "        d.version = 1u;\n"
    "        d.flags = 0u;\n"
    "        d.abi_major = LVMPS_ABI_MAJOR;\n"
    "        d.abi_minor = LVMPS_ABI_MINOR;\n"
    "        d.plugin_id = \"example.ext.multi\";\n"
    "        d.plugin_id_hash = fx_fnv(d.plugin_id, strlen(d.plugin_id));\n"
    "        d.language = \"c\";\n"
    "        d.build_id = \"m3-ext-fixture-v1\";\n"
    "        d.init = fx_init;\n"
    "        d.fini = fx_fini;\n"
    "        d.call = NULL;\n"
    "        ready = 1;\n"
    "    }\n"
    "    return &d;\n"
    "}\n"
    "\n"
    "const lv_auth_ops *lvmps_auth_v1(void)\n"
    "{\n"
    "    if (!g_ready) {\n"
    "        fx_build();\n"
    "    }\n"
    "    return &g_auth;\n"
    "}\n"
    "\n"
    "const lv_disposal_ops *lvmps_disposal_v1(void)\n"
    "{\n"
    "    if (!g_ready) {\n"
    "        fx_build();\n"
    "    }\n"
    "    return &g_disp;\n"
    "}\n"
    "\n"
    "const lv_checker_ops *lvmps_checker_v1(void)\n"
    "{\n"
    "    if (!g_ready) {\n"
    "        fx_build();\n"
    "    }\n"
    "    return &g_chk;\n"
    "}\n"
    "\n"
    "/* Test-only mutator resolved through resolve_symbol. Mode 0 rebuilds valid ops;\n"
    " * modes 1..16 corrupt exactly one field (rebuilding everything else first). */\n"
    "void lvmps_ext_fixture_corrupt_v1(int mode)\n"
    "{\n"
    "    fx_build();\n"
    "    if (mode == 1) {\n"
    "        g_auth.api_version = 99u;\n"
    "    } else if (mode == 2) {\n"
    "        g_auth.decide = NULL;\n"
    "    } else if (mode == 3) {\n"
    "        g_auth.provider_id_hash ^= 1u;\n"
    "    } else if (mode == 4) {\n"
    "        g_disp.api_version = 99u;\n"
    "    } else if (mode == 5) {\n"
    "        g_disp.dispose = NULL;\n"
    "    } else if (mode == 6) {\n"
    "        g_disp.plugin_id_hash ^= 1u;\n"
    "    } else if (mode == 7) {\n"
    "        g_chk.api_version = 99u;\n"
    "    } else if (mode == 8) {\n"
    "        g_chk.check = NULL;\n"
    "    } else if (mode == 9) {\n"
    "        g_chk.checker_id_hash ^= 1u;\n"
    "    } else if (mode == 10) {\n"
    "        g_chk.type_id = 0u;\n"
    "    } else if (mode == 11) {\n"
    "        g_chk.content_hash = 0u;\n"
    "    } else if (mode == 12) {\n"
    "        g_chk.dependency_count = 1u;\n"
    "        g_chk.dependencies = NULL;\n"
    "    } else if (mode == 13) {\n"
    "        g_auth.path_class = 0u;\n"
    "    } else if (mode == 14) {\n"
    "        g_disp.path_class = 0u;\n"
    "    } else if (mode == 15) {\n"
    "        g_chk.path_class = 0u;\n"
    "    } else if (mode == 16) {\n"
    "        g_chk.version = 0u;\n"
    "    }\n"
    "}\n"
    "";

/* ------------------------------------------------------------ trace helpers */

static void knobs_reset(void)
{
    (void)unsetenv("LVMPS_DEMO_INIT_FAIL");
    (void)unsetenv("LVMPS_DEMO_FINI_FAIL");
    (void)unsetenv("LVMPS_DEMO_CALL_OUTCOME");
    (void)unsetenv("LVMPS_DEMO_CALL_STATUS");
    (void)unsetenv("LVMPS_DEMO_CALL_SLEEP_MS");
    (void)setenv("LVMPS_DEMO_TRACE", g_trace, 1);
}

static void trace_reset(void)
{
    (void)unlink(g_trace);
}

static int trace_count(const char *word)
{
    FILE *f = fopen(g_trace, "r");
    char line[256];
    int n = 0;

    if (f == NULL) {
        return 0;
    }
    while (fgets(line, (int)sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            line[len - 1u] = '\0';
            len -= 1u;
        }
        if (strcmp(line, word) == 0) {
            n += 1;
        }
    }
    (void)fclose(f);
    return n;
}

static void ex_path(const char *name, char *out, size_t cap)
{
    const char *dir = getenv("LVMPS_V111_BUILD_DIR");

    if (dir == NULL || dir[0] == '\0') {
        dir = LVMPS_V111_BUILD_DIR;
    }
    (void)snprintf(out, cap, "%s/examples/%s", dir, name);
}

static void kplug_path(const char *name, char *out, size_t cap)
{
    const char *dir = getenv("LVMPS_V111_KPLUG_DIR");

    if (dir == NULL || dir[0] == '\0') {
        dir = LVMPS_V111_KPLUG_DIR;
    }
    (void)snprintf(out, cap, "%s/%s", dir, name);
}

/* ---------------------------------------------------------------- host setup */

typedef struct thost {
    void *mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_kernel_plugin_env env;
    void *meta;
    const lv_meta_loader_ops *ops;
    const lv_meta_loader_ext_ops *ext;
} thost;

static int host_init(thost *h, int with_meta)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_err e;

    memset(h, 0, sizeof(*h));
    h->mem = aligned_alloc(64u, T_ARENA_BYTES);
    if (h->mem == NULL) {
        return -1;
    }
    if (lvmps_arena_create(h->mem, T_ARENA_BYTES, &h->arena) != LV_OK) {
        return -1;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = T_ISSUANCE_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 128u;
    if (lvmps_handle_table_create(h->arena, &hcfg, &h->handles) != LV_OK) {
        return -1;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = h->arena;
    ccfg.realm = T_REALM;
    ccfg.max_cells = 32u;
    if (lvmps_cell_core_create(&ccfg, &h->cells) != LV_OK) {
        return -1;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 64u;
    fcfg.reserved = 8u;
    if (lvmps_fault_log_create(h->arena, &fcfg, &h->faults) != LV_OK) {
        return -1;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = h->arena;
    gcfg.handles = h->handles;
    gcfg.cells = h->cells;
    gcfg.faults = h->faults;
    gcfg.issuance_domain = T_ISSUANCE_DOMAIN;
    gcfg.max_hooks = 8u;
    gcfg.max_tickets = 64u;
    gcfg.required_hook_kinds = 0u;
    gcfg.flags = 0u;
    if (lvmps_gate_create(&gcfg, &h->gate) != LV_OK) {
        return -1;
    }
    memset(&h->mech, 0, sizeof(h->mech));
    h->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    h->mech.struct_size = (uint32_t)sizeof(h->mech);
    h->mech.capability_mask = 0u;
    memset(&h->env, 0, sizeof(h->env));
    h->env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    h->env.struct_size = (uint32_t)sizeof(h->env);
    h->env.arena = h->arena;
    h->env.handles = h->handles;
    h->env.cells = h->cells;
    h->env.gate = h->gate;
    h->env.faults = h->faults;
    h->env.mechanisms = &h->mech;
    h->env.plugin_id = "kplug.meta_loader";
    h->env.plugin_id_hash =
        lvmps_fnv1a64("kplug.meta_loader", strlen("kplug.meta_loader"));
    h->env.plugin_version = 1u;
    if (with_meta) {
        e = lvmps_meta_loader_service_init(&h->env, &h->meta);
        if (e != LV_OK) {
            return -1;
        }
        h->ops = lvmps_meta_loader_service_ops(h->meta);
        h->ext = lvmps_meta_loader_service_ext_ops(h->meta);
        if (h->ops == NULL || h->ext == NULL || h->ops->ctx != h->meta ||
            h->ext->ctx != h->meta) {
            return -1;
        }
    }
    return 0;
}

static void host_fini(thost *h)
{
    if (h->meta != NULL) {
        (void)lvmps_meta_loader_service_fini(h->meta);
        h->meta = NULL;
    }
    if (h->mem != NULL) {
        free(h->mem);
        h->mem = NULL;
    }
}

static lv_err load_with(const lv_meta_loader_ops *mops, const char *path,
                        const char *exp_id, uint32_t exp_ver,
                        lv_user_plugin_record *rec, lv_diag *diag)
{
    lv_user_plugin_load spec;

    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = path;
    spec.expected_id = exp_id;
    spec.expected_id_hash =
        exp_id != NULL ? lvmps_fnv1a64(exp_id, strlen(exp_id)) : 0u;
    spec.expected_version = exp_ver;
    spec.max_inflight = 4u;
    spec.quota_units = 8u;
    if (rec != NULL) {
        memset(rec, 0, sizeof(*rec));
        rec->struct_size = (uint32_t)sizeof(*rec);
    }
    return mops->load_user(mops->ctx, &spec, rec, diag);
}

static lv_err load_named(thost *h, const char *file, const char *exp_id,
                         uint32_t exp_ver, lv_user_plugin_record *rec,
                         lv_diag *diag)
{
    char path[512];

    ex_path(file, path, sizeof(path));
    return load_with(h->ops, path, exp_id, exp_ver, rec, diag);
}

static void check_ext_err(int line, const char *what, lv_err got,
                          const lv_diag *diag, lv_err want_err,
                          lv_reason want_reason, const char *want_detail)
{
    g_checks += 1;
    if (got != want_err || diag->status != want_err ||
        diag->reason != want_reason || diag->detail == NULL ||
        strcmp(diag->detail, want_detail) != 0) {
        g_fail += 1;
        (void)fprintf(stderr,
                      "FAIL %s:%d: %s: got e=%s status=%s reason=%s detail=%s; "
                      "want e=%s reason=%s detail=%s\n",
                      __FILE__, line, what, lvmps_err_name(got),
                      lvmps_err_name(diag->status),
                      lvmps_reason_name(diag->reason),
                      diag->detail != NULL ? diag->detail : "(null)",
                      lvmps_err_name(want_err), lvmps_reason_name(want_reason),
                      want_detail);
    }
}

/* --------------------------------------------------------- test retire guard */

/* A real in-test lv_retire_guard_ops implementation: it stores hold records,
 * validates target/spec arguments, matches PLUGIN targets by load_id or cell,
 * counts holds/refs/holders, supports injected query failure and reentrant
 * query callbacks (to prove the loader does not hold its lock across query). */

typedef struct tg_hold_rec {
    uint32_t used;
    uint64_t hold_id;
    lv_cell_id holder;
    lv_retire_target target;
    uint64_t count;
} tg_hold_rec;

typedef struct tguard {
    lv_retire_guard_ops ops;
    uint64_t next_hold_id;
    uint32_t hold_calls;
    uint32_t release_calls;
    uint32_t query_calls;
    uint32_t bad_spec_calls;
    uint32_t bad_target_calls;
    lv_err inject_query_err;
    int inject_query_diag;
    int override_counts;
    uint64_t override_holds;
    uint64_t override_refs;
    void (*on_query)(void *arg);
    void *on_query_arg;
    lv_retire_target last_target;
    tg_hold_rec holds[TG_MAX_HOLDS];
} tguard;

static int tg_target_valid(const lv_retire_target *t)
{
    if (t == NULL || t->struct_size != (uint32_t)sizeof(*t) ||
        t->kind != (uint32_t)LV_RETIRE_TARGET_PLUGIN || t->flags != 0u) {
        return 0;
    }
    return t->load_id != 0u || lvmps_cell_id_valid(t->cell);
}

/* Hold targets may also be AUTH_PROVIDER/DISPOSAL_PROVIDER (provider id/hash/
 * version plus load_id/cell); a PLUGIN query matches them by load_id/cell. */
static int tg_hold_target_valid(const lv_retire_target *t)
{
    if (tg_target_valid(t)) {
        return 1;
    }
    if (t == NULL || t->struct_size != (uint32_t)sizeof(*t) ||
        t->flags != 0u ||
        (t->kind != (uint32_t)LV_RETIRE_TARGET_AUTH_PROVIDER &&
         t->kind != (uint32_t)LV_RETIRE_TARGET_DISPOSAL_PROVIDER)) {
        return 0;
    }
    if (t->provider_id == NULL || t->provider_id[0] == '\0' ||
        t->provider_version == 0u ||
        t->provider_id_hash !=
            lvmps_fnv1a64(t->provider_id, strlen(t->provider_id))) {
        return 0;
    }
    return t->load_id != 0u || lvmps_cell_id_valid(t->cell);
}

static lv_err tg_hold(void *ctx, const lv_retire_hold *spec,
                      lv_retire_hold *out, lv_diag *diag)
{
    tguard *g = (tguard *)ctx;
    uint32_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    g->hold_calls += 1u;
    if (spec == NULL || out == NULL ||
        spec->struct_size != (uint32_t)sizeof(*spec) ||
        spec->flags != 0u || spec->count < 1u ||
        !lvmps_cell_id_valid(spec->holder) ||
        !tg_hold_target_valid(&spec->target)) {
        g->bad_spec_calls += 1u;
        if (diag != NULL) {
            diag->status = LV_E_INTERNAL;
            diag->reason = LV_REASON_INTERNAL;
            diag->detail = "test.guard.bad_hold_spec";
        }
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < TG_MAX_HOLDS; ++i) {
        if (!g->holds[i].used) {
            g->holds[i].used = 1u;
            g->holds[i].hold_id = g->next_hold_id;
            g->next_hold_id += 1u;
            g->holds[i].holder = spec->holder;
            g->holds[i].target = spec->target;
            g->holds[i].count = spec->count;
            *out = *spec;
            out->hold_id = g->holds[i].hold_id;
            return LV_OK;
        }
    }
    if (diag != NULL) {
        diag->status = LV_E_POOL_FULL;
        diag->reason = LV_REASON_CAPACITY;
        diag->detail = "test.guard.full";
    }
    return LV_E_POOL_FULL;
}

static lv_err tg_release(void *ctx, uint64_t hold_id, lv_diag *diag)
{
    tguard *g = (tguard *)ctx;
    uint32_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    for (i = 0u; i < TG_MAX_HOLDS; ++i) {
        if (g->holds[i].used && g->holds[i].hold_id == hold_id) {
            g->holds[i].used = 0u;
            g->release_calls += 1u;
            return LV_OK;
        }
    }
    if (diag != NULL) {
        diag->status = LV_E_STALE_HANDLE;
        diag->reason = LV_REASON_HANDLE_STALE;
        diag->detail = "test.guard.stale_hold";
    }
    return LV_E_STALE_HANDLE;
}

static lv_err tg_query(void *ctx, const lv_retire_target *target,
                       lv_retire_query *out, lv_diag *diag)
{
    tguard *g = (tguard *)ctx;
    uint32_t i;
    uint64_t holds = 0u;
    uint64_t refs = 0u;
    uint64_t holders = 0u;
    lv_cell_id seen[TG_MAX_HOLDS];
    uint32_t seen_n = 0u;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    g->query_calls += 1u;
    if (!tg_target_valid(target) || out == NULL ||
        out->struct_size != (uint32_t)sizeof(*out)) {
        g->bad_target_calls += 1u;
        if (diag != NULL) {
            diag->status = LV_E_INTERNAL;
            diag->reason = LV_REASON_INTERNAL;
            diag->detail = "test.guard.bad_query_target";
        }
        return LV_E_INTERNAL;
    }
    g->last_target = *target;
    if (g->on_query != NULL) {
        g->on_query(g->on_query_arg);
    }
    if (g->inject_query_err != LV_OK) {
        if (diag != NULL && g->inject_query_diag) {
            diag->status = g->inject_query_err;
            diag->reason = LV_REASON_OUT_OF_SCOPE;
            diag->detail = "test.guard.query_injected";
        }
        return g->inject_query_err;
    }
    out->flags = 0u;
    if (g->override_counts) {
        out->live_holds = g->override_holds;
        out->live_refs = g->override_refs;
        out->holders = 0u;
        memset(out->by_kind, 0, sizeof(out->by_kind));
        return LV_OK;
    }
    for (i = 0u; i < TG_MAX_HOLDS; ++i) {
        const tg_hold_rec *r = &g->holds[i];
        int match;
        int dup = 0;
        uint32_t j;

        if (!r->used) {
            continue;
        }
        match = (target->load_id != 0u &&
                 r->target.load_id == target->load_id) ||
                (lvmps_cell_id_valid(target->cell) &&
                 r->target.cell.realm == target->cell.realm &&
                 r->target.cell.instance == target->cell.instance &&
                 r->target.cell.generation == target->cell.generation);
        if (!match) {
            continue;
        }
        holds += 1u;
        refs += r->count;
        for (j = 0u; j < seen_n; ++j) {
            if (seen[j].realm == r->holder.realm &&
                seen[j].instance == r->holder.instance &&
                seen[j].generation == r->holder.generation) {
                dup = 1;
                break;
            }
        }
        if (!dup && seen_n < TG_MAX_HOLDS) {
            seen[seen_n] = r->holder;
            seen_n += 1u;
            holders += 1u;
        }
    }
    out->live_holds = holds;
    out->live_refs = refs;
    out->holders = holders;
    memset(out->by_kind, 0, sizeof(out->by_kind));
    out->by_kind[LV_RETIRE_TARGET_PLUGIN] = refs;
    return LV_OK;
}

static lv_err tg_stats(void *ctx, lv_retire_guard_stats *out, lv_diag *diag)
{
    tguard *g = (tguard *)ctx;
    uint32_t i;
    uint32_t live = 0u;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out == NULL || out->struct_size != (uint32_t)sizeof(*out)) {
        if (diag != NULL) {
            diag->status = LV_E_INTERNAL;
            diag->reason = LV_REASON_INTERNAL;
            diag->detail = "test.guard.bad_stats";
        }
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < TG_MAX_HOLDS; ++i) {
        if (g->holds[i].used) {
            live += 1u;
        }
    }
    out->flags = 0u;
    out->live_holds = live;
    out->live_holders = live;
    out->holds = g->hold_calls;
    out->releases = g->release_calls;
    out->rejects = g->bad_spec_calls + g->bad_target_calls;
    out->stale_rejects = 0u;
    out->capacity_rejects = 0u;
    return LV_OK;
}

static void tg_init(tguard *g)
{
    memset(g, 0, sizeof(*g));
    g->ops.api_version = LVMPS_RETIRE_API_VERSION;
    g->ops.struct_size = (uint32_t)sizeof(g->ops);
    g->ops.ctx = g;
    g->ops.configure = NULL;
    g->ops.hold = tg_hold;
    g->ops.release = tg_release;
    g->ops.query = tg_query;
    g->ops.stats = tg_stats;
    g->next_hold_id = 1u;
}

static void tg_make_target(uint64_t load_id, lv_cell_id cell,
                           lv_retire_target *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->kind = (uint32_t)LV_RETIRE_TARGET_PLUGIN;
    out->flags = 0u;
    out->load_id = load_id;
    out->cell = cell;
}

static lv_err tg_place_hold(tguard *g, lv_cell_id holder,
                            const lv_retire_target *target, uint64_t count,
                            uint64_t *out_id)
{
    lv_retire_hold spec;
    lv_retire_hold out;
    lv_diag diag;
    lv_err e;

    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.flags = 0u;
    spec.holder = holder;
    spec.target = *target;
    spec.count = count;
    memset(&out, 0, sizeof(out));
    out.struct_size = (uint32_t)sizeof(out);
    lvmps_diag_clear(&diag);
    e = g->ops.hold(g->ops.ctx, &spec, &out, &diag);
    if (e == LV_OK && out_id != NULL) {
        *out_id = out.hold_id;
    }
    return e;
}

static lv_err tg_release_hold(tguard *g, uint64_t hold_id, lv_diag *diag)
{
    return g->ops.release(g->ops.ctx, hold_id, diag);
}

/* ------------------------------------------------------ fixture .so builder */

static int fixture_build(char *so_path, size_t so_cap)
{
    const char *root = getenv("LVMPS_V111_ROOT");
    char src_path[256];
    char log_path[256];
    char cmd[1200];
    FILE *f;
    size_t need;
    int rc;

    if (root == NULL || root[0] == '\0') {
        root = ".";
    }
    (void)snprintf(src_path, sizeof(src_path), "/var/tmp/m3-ext-fixture-%ld.c",
                   (long)getpid());
    (void)snprintf(log_path, sizeof(log_path), "/var/tmp/m3-ext-fixture-%ld.log",
                   (long)getpid());
    (void)snprintf(so_path, so_cap, "/var/tmp/m3-ext-fixture-%ld.so",
                   (long)getpid());
    f = fopen(src_path, "w");
    if (f == NULL) {
        return -1;
    }
    need = strlen(g_fixture_src);
    if (fwrite(g_fixture_src, 1u, need, f) != need) {
        (void)fclose(f);
        return -1;
    }
    (void)fclose(f);
    (void)snprintf(cmd, sizeof(cmd),
                   "gcc -std=c17 -O2 -fPIC -shared -I'%s/include' '%s' -o '%s' "
                   "> '%s' 2>&1",
                   root, src_path, so_path, log_path);
    rc = system(cmd);
    if (rc != 0) {
        FILE *lf = fopen(log_path, "r");
        char buf[512];

        (void)fprintf(stderr, "fixture build failed (rc=%d): ", rc);
        if (lf != NULL) {
            while (fgets(buf, (int)sizeof(buf), lf) != NULL) {
                (void)fputs(buf, stderr);
            }
            (void)fclose(lf);
        } else {
            (void)fprintf(stderr, "no build log\n");
        }
        return -1;
    }
    (void)unlink(log_path);
    return 0;
}

static void fixture_cleanup(void)
{
    char path[256];

    (void)snprintf(path, sizeof(path), "/var/tmp/m3-ext-fixture-%ld.c",
                   (long)getpid());
    (void)unlink(path);
    (void)snprintf(path, sizeof(path), "/var/tmp/m3-ext-fixture-%ld.so",
                   (long)getpid());
    (void)unlink(path);
    (void)snprintf(path, sizeof(path), "/var/tmp/m3-ext-fixture-%ld.log",
                   (long)getpid());
    (void)unlink(path);
}

/* --------------------------------------------------- extra check helpers */

static void check_validate_fail(int line, const char *what, lv_err got,
                                const lv_diag *diag, lv_reason want_reason,
                                const void *ops)
{
    g_checks += 1;
    if (got != LV_E_TYPE_MISMATCH || diag->status != LV_E_TYPE_MISMATCH ||
        diag->reason != want_reason || diag->detail == NULL ||
        diag->detail[0] == '\0' || ops != NULL) {
        g_fail += 1;
        (void)fprintf(stderr,
                      "FAIL %s:%d: %s: e=%s reason=%s detail=%s ops=%p\n",
                      __FILE__, line, what, lvmps_err_name(got),
                      lvmps_reason_name(diag->reason),
                      diag->detail != NULL ? diag->detail : "(null)", ops);
    }
}

typedef struct reent_arg {
    thost *h;
    uint64_t load_id;
    lv_err err;
    uint32_t state;
    int called;
} reent_arg;

static void reent_on_query(void *arg)
{
    reent_arg *ra = (reent_arg *)arg;
    lv_user_plugin_record got;
    lv_diag d;

    ra->called += 1;
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    lvmps_diag_clear(&d);
    ra->err = ra->h->ops->get_user(ra->h->ops->ctx, ra->load_id, &got, &d);
    ra->state = got.state;
}

/* ------------------------------------------------------------- test cases */

static void test_service_and_multi_instance(void)
{
    thost h;
    void *second = NULL;
    const lv_meta_loader_ext_ops *ext2;
    const lv_meta_loader_ext_ops *null_ext;
    lv_user_plugin_record rec;
    lv_diag diag;
    const void *out_ops = (const void *)0x1;
    void *out_sym = (void *)0x1;
    lv_err e;

    null_ext = lvmps_meta_loader_service_ext_ops(NULL);
    CHECK(null_ext != NULL &&
          null_ext->api_version == LVMPS_RETIRE_API_VERSION &&
          null_ext->struct_size == (uint32_t)sizeof(lv_meta_loader_ext_ops) &&
          null_ext->ctx == NULL && null_ext->get_hook_ops != NULL &&
          null_ext->unload_checked != NULL && null_ext->resolve_symbol != NULL,
          "null-state ext ops is a non-NULL fail-closed table");
    lvmps_diag_clear(&diag);
    e = null_ext->get_hook_ops(NULL, 1u, (uint32_t)LV_PLUGIN_HOOK_AUTH,
                               &out_ops, &diag);
    check_ext_err(__LINE__, "null ext get_hook_ops", e, &diag, LV_E_INTERNAL,
                  LV_REASON_INTERNAL, "retire.args");
    CHECK(out_ops == NULL, "null ext get_hook_ops clears out_ops");
    out_sym = (void *)0x1;
    e = null_ext->resolve_symbol(NULL, 1u, "x", &out_sym, &diag);
    check_ext_err(__LINE__, "null ext resolve_symbol", e, &diag,
                  LV_E_INTERNAL, LV_REASON_INTERNAL, "retire.args");
    CHECK(out_sym == NULL, "null ext resolve_symbol clears out");
    e = null_ext->unload_checked(NULL, 1u, NULL, &diag);
    check_ext_err(__LINE__, "null ext unload_checked", e, &diag,
                  LV_E_INTERNAL, LV_REASON_INTERNAL, "retire.args");

    CHECK(host_init(&h, 1) == 0, "host init");
    CHECK(h.ext != NULL && h.ext->ctx == h.meta &&
          h.ext->api_version == LVMPS_RETIRE_API_VERSION &&
          h.ext->struct_size == (uint32_t)sizeof(lv_meta_loader_ext_ops) &&
          h.ext != lvmps_meta_loader_service_ext_ops(NULL),
          "state ext ops bound to initialized state");

    e = lvmps_meta_loader_service_init(&h.env, &second);
    CHECK(e == LV_OK && second != NULL && second != h.meta,
          "second loader instance independent: %s", lvmps_err_name(e));
    ext2 = lvmps_meta_loader_service_ext_ops(second);
    CHECK(ext2 != NULL && ext2 != h.ext && ext2->ctx == second,
          "second instance has its own ext ops");

    knobs_reset();
    trace_reset();
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "load demo in instance 1: %s", lvmps_err_name(e));
    out_ops = (const void *)0x1;
    e = ext2->get_hook_ops(ext2->ctx, rec.load_id, LV_PLUGIN_HOOK_AUTH,
                           &out_ops, &diag);
    check_ext_err(__LINE__, "instance 2 does not see instance 1 load", e,
                  &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                  "retire.load");
    CHECK(out_ops == NULL, "instance 2 ext get_hook_ops clears out");
    out_sym = (void *)0x1;
    e = ext2->resolve_symbol(ext2->ctx, rec.load_id, "lvmps_user_plugin_v1",
                             &out_sym, &diag);
    check_ext_err(__LINE__, "instance 2 resolve does not see instance 1 load",
                  e, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                  "retire.load");
    CHECK(out_sym == NULL, "instance 2 ext resolve clears out");
    CHECK(lvmps_meta_loader_service_fini(second) == LV_OK,
          "second instance fini");

    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_OK, "unload demo: %s", lvmps_err_name(e));
    e = lvmps_meta_loader_service_fini(h.meta);
    CHECK(e == LV_OK, "instance 1 fini");

    null_ext = lvmps_meta_loader_service_ext_ops(h.meta);
    CHECK(null_ext != NULL && null_ext->ctx == NULL &&
          null_ext->get_hook_ops != NULL,
          "ext ops after fini is the fail-closed static table");
    out_ops = (const void *)0x1;
    e = null_ext->get_hook_ops(NULL, rec.load_id, LV_PLUGIN_HOOK_AUTH,
                               &out_ops, &diag);
    check_ext_err(__LINE__, "post-fini ext get_hook_ops", e, &diag,
                  LV_E_INTERNAL, LV_REASON_INTERNAL, "retire.args");
    CHECK(out_ops == NULL, "post-fini ext clears out");
    h.meta = NULL;
    host_fini(&h);
    (void)unlink(g_trace);
}

static void test_hooks_examples(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_user_plugin_record crec;
    lv_diag diag;
    const void *ops = NULL;
    const lv_checker_ops *ref = NULL;
    lv_err e;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    lvmps_diag_clear(&diag);

    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK && rec.hooks == (uint32_t)LV_PLUGIN_HOOK_BUSINESS,
          "load demo: %s hooks=0x%x", lvmps_err_name(e), rec.hooks);
    if (e != LV_OK) {
        host_fini(&h);
        return;
    }

    {
        uint32_t kinds[6] = {
            (uint32_t)LV_PLUGIN_HOOK_BUSINESS,
            (uint32_t)LV_PLUGIN_HOOK_META,
            (uint32_t)LV_PLUGIN_HOOK_TYPE,
            (uint32_t)LV_PLUGIN_HOOK_OUTBOUND,
            0u,
            0x80u
        };
        uint32_t i;

        for (i = 0u; i < 6u; ++i) {
            ops = (const void *)0x1;
            e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id, kinds[i], &ops,
                                    &diag);
            check_ext_err(__LINE__, "unsupported hook kind", e, &diag,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                          "retire.unsupported");
            CHECK(ops == NULL, "out_ops cleared on out-of-scope hook kind");
        }
    }
    {
        uint32_t kinds[3] = {
            (uint32_t)LV_PLUGIN_HOOK_AUTH,
            (uint32_t)LV_PLUGIN_HOOK_DISPOSAL,
            (uint32_t)LV_PLUGIN_HOOK_CHECKER
        };
        uint32_t i;

        for (i = 0u; i < 3u; ++i) {
            ops = (const void *)0x1;
            e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id, kinds[i], &ops,
                                    &diag);
            check_ext_err(__LINE__, "hook not declared on business plugin", e,
                          &diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                          "retire.load");
            CHECK(ops == NULL, "out_ops cleared when hook undeclared");
        }
    }
    e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id, LV_PLUGIN_HOOK_AUTH, NULL,
                            &diag);
    check_ext_err(__LINE__, "NULL out_ops", e, &diag, LV_E_INTERNAL,
                  LV_REASON_INTERNAL, "retire.args");
    {
        uint64_t unknown[2] = { 0u, 999999u };
        uint32_t i;

        for (i = 0u; i < 2u; ++i) {
            ops = (const void *)0x1;
            e = h.ext->get_hook_ops(h.ext->ctx, unknown[i],
                                    LV_PLUGIN_HOOK_AUTH, &ops, &diag);
            check_ext_err(__LINE__, "unknown load id get_hook_ops", e, &diag,
                          LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "retire.load");
            CHECK(ops == NULL, "out_ops cleared on unknown load");
        }
    }

    e = load_named(&h, "user_plugin_checker_demo.so", "example.user.checker",
                   1u, &crec, &diag);
    CHECK(e == LV_OK && crec.hooks == (uint32_t)LV_PLUGIN_HOOK_CHECKER,
          "load checker demo: %s", lvmps_err_name(e));
    if (e == LV_OK) {
        e = h.ops->get_checker_ops(h.ops->ctx, crec.load_id, &ref, &diag);
        CHECK(e == LV_OK && ref != NULL, "get_checker_ops: %s",
              lvmps_err_name(e));
        ops = NULL;
        e = h.ext->get_hook_ops(h.ext->ctx, crec.load_id,
                                LV_PLUGIN_HOOK_CHECKER, &ops, &diag);
        CHECK(e == LV_OK && ops == (const void *)ref && ref != NULL,
              "get_hook_ops(CHECKER) returns get_checker_ops pointer: e=%s",
              lvmps_err_name(e));
        if (e == LV_OK && ops != NULL) {
            const lv_checker_ops *cops = (const lv_checker_ops *)ops;

            CHECK(cops->api_version == LVMPS_CHECKER_API_VERSION &&
                  cops->checker_id != NULL &&
                  strcmp(cops->checker_id, "example.user.checker") == 0 &&
                  cops->checker_id_hash ==
                      lvmps_fnv1a64(cops->checker_id,
                                    strlen(cops->checker_id)) &&
                  cops->check != NULL,
                  "returned checker ops shape matches the loaded plugin");
        }
        ops = (const void *)0x1;
        e = h.ext->get_hook_ops(h.ext->ctx, crec.load_id, LV_PLUGIN_HOOK_AUTH,
                                &ops, &diag);
        check_ext_err(__LINE__, "AUTH undeclared on checker plugin", e, &diag,
                      LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                      "retire.load");
        CHECK(ops == NULL, "out_ops cleared on checker AUTH");
        ops = (const void *)0x1;
        e = h.ext->get_hook_ops(h.ext->ctx, crec.load_id,
                                LV_PLUGIN_HOOK_DISPOSAL, &ops, &diag);
        check_ext_err(__LINE__, "DISPOSAL undeclared on checker plugin", e,
                      &diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                      "retire.load");
        CHECK(ops == NULL, "out_ops cleared on checker DISPOSAL");
    }

    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_OK, "unload demo: %s", lvmps_err_name(e));
    ops = (const void *)0x1;
    e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id, LV_PLUGIN_HOOK_AUTH, &ops,
                            &diag);
    check_ext_err(__LINE__, "get_hook_ops on UNLOADED record", e, &diag,
                  LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, "retire.load");
    CHECK(ops == NULL, "out_ops cleared on unloaded record");
    if (crec.load_id != 0u) {
        e = h.ops->unload_user(h.ops->ctx, crec.load_id, &diag);
        CHECK(e == LV_OK, "unload checker demo: %s", lvmps_err_name(e));
        ops = (const void *)0x1;
        e = h.ext->get_hook_ops(h.ext->ctx, crec.load_id,
                                LV_PLUGIN_HOOK_CHECKER, &ops, &diag);
        check_ext_err(__LINE__, "get_hook_ops(CHECKER) on UNLOADED record", e,
                      &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                      "retire.load");
        CHECK(ops == NULL, "out_ops cleared on unloaded checker");
    }
    host_fini(&h);
    (void)unlink(g_trace);
}

static void test_hooks_fixture(void)
{
    thost h;
    char so_path[256];
    lv_user_plugin_record rec;
    lv_diag diag;
    const void *ops = NULL;
    void *handle = NULL;
    const char *de = NULL;
    const lv_auth_ops *exp_auth = NULL;
    const lv_disposal_ops *exp_disp = NULL;
    const lv_checker_ops *exp_chk = NULL;
    void *sym = NULL;
    void (*corrupt_fn)(int) = NULL;
    lv_err e;
    struct {
        int mode;
        uint32_t kind;
        lv_reason reason;
    } cases[15] = {
        { 1, (uint32_t)LV_PLUGIN_HOOK_AUTH, LV_REASON_ABI_INCOMPATIBLE },
        { 2, (uint32_t)LV_PLUGIN_HOOK_AUTH, LV_REASON_TYPE_MISMATCH },
        { 3, (uint32_t)LV_PLUGIN_HOOK_AUTH, LV_REASON_TYPE_MISMATCH },
        { 4, (uint32_t)LV_PLUGIN_HOOK_DISPOSAL, LV_REASON_ABI_INCOMPATIBLE },
        { 5, (uint32_t)LV_PLUGIN_HOOK_DISPOSAL, LV_REASON_TYPE_MISMATCH },
        { 6, (uint32_t)LV_PLUGIN_HOOK_DISPOSAL, LV_REASON_TYPE_MISMATCH },
        { 7, (uint32_t)LV_PLUGIN_HOOK_CHECKER, LV_REASON_ABI_INCOMPATIBLE },
        { 8, (uint32_t)LV_PLUGIN_HOOK_CHECKER, LV_REASON_TYPE_MISMATCH },
        { 9, (uint32_t)LV_PLUGIN_HOOK_CHECKER, LV_REASON_TYPE_MISMATCH },
        { 10, (uint32_t)LV_PLUGIN_HOOK_CHECKER, LV_REASON_TYPE_MISMATCH },
        { 11, (uint32_t)LV_PLUGIN_HOOK_CHECKER, LV_REASON_TYPE_MISMATCH },
        { 12, (uint32_t)LV_PLUGIN_HOOK_CHECKER, LV_REASON_TYPE_MISMATCH },
        { 13, (uint32_t)LV_PLUGIN_HOOK_AUTH, LV_REASON_TYPE_MISMATCH },
        { 14, (uint32_t)LV_PLUGIN_HOOK_DISPOSAL, LV_REASON_TYPE_MISMATCH },
        { 15, (uint32_t)LV_PLUGIN_HOOK_CHECKER, LV_REASON_TYPE_MISMATCH }
    };
    uint32_t ci;

    CHECK(fixture_build(so_path, sizeof(so_path)) == 0,
          "build multi-hook fixture .so");
    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    lvmps_diag_clear(&diag);
    handle = dlopen(so_path, RTLD_NOW | RTLD_LOCAL);
    de = dlerror();
    CHECK(handle != NULL, "dlopen fixture: %s", de != NULL ? de : "ok");
    if (handle != NULL) {
        typedef const lv_auth_ops *(*auth_entry_fn)(void);
        typedef const lv_disposal_ops *(*disp_entry_fn)(void);
        typedef const lv_checker_ops *(*chk_entry_fn)(void);
        typedef const lv_user_plugin_desc *(*user_entry_fn)(void);
        auth_entry_fn aentry = NULL;
        disp_entry_fn dentry = NULL;
        chk_entry_fn centry = NULL;
        user_entry_fn uentry = NULL;

        sym = dlsym(handle, "lvmps_auth_v1");
        memcpy(&aentry, &sym, sizeof(aentry));
        sym = dlsym(handle, "lvmps_disposal_v1");
        memcpy(&dentry, &sym, sizeof(dentry));
        sym = dlsym(handle, "lvmps_checker_v1");
        memcpy(&centry, &sym, sizeof(centry));
        sym = dlsym(handle, "lvmps_user_plugin_v1");
        memcpy(&uentry, &sym, sizeof(uentry));
        if (aentry != NULL) {
            exp_auth = aentry();
        }
        if (dentry != NULL) {
            exp_disp = dentry();
        }
        if (centry != NULL) {
            exp_chk = centry();
        }
        CHECK(exp_auth != NULL && exp_disp != NULL && exp_chk != NULL &&
              uentry != NULL,
              "fixture exports auth/disposal/checker/user entry symbols");

        e = load_with(h.ops, so_path, "example.ext.multi", 1u, &rec, &diag);
        CHECK(e == LV_OK && rec.hooks ==
              (uint32_t)(LV_PLUGIN_HOOK_AUTH | LV_PLUGIN_HOOK_DISPOSAL |
                         LV_PLUGIN_HOOK_CHECKER),
              "load multi-hook fixture: %s hooks=0x%x", lvmps_err_name(e),
              rec.hooks);
        if (e == LV_OK) {
            const void *aops = NULL;
            const void *dops = NULL;
            const void *cops = NULL;

            e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id,
                                    LV_PLUGIN_HOOK_AUTH, &aops, &diag);
            CHECK(e == LV_OK && aops == (const void *)exp_auth,
                  "get_hook_ops(AUTH) returns plugin auth ops: e=%s",
                  lvmps_err_name(e));
            if (e == LV_OK && aops != NULL) {
                const lv_auth_ops *ao = (const lv_auth_ops *)aops;

                CHECK(ao->api_version == LVMPS_AUTH_API_VERSION &&
                      ao->path_class == (uint32_t)LV_AUTH_FAST &&
                      ao->provider_id != NULL &&
                      strcmp(ao->provider_id, "example.ext.auth") == 0 &&
                      ao->decide != NULL,
                      "auth ops shape");
            }
            e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id,
                                    LV_PLUGIN_HOOK_DISPOSAL, &dops, &diag);
            CHECK(e == LV_OK && dops == (const void *)exp_disp,
                  "get_hook_ops(DISPOSAL) returns plugin disposal ops: e=%s",
                  lvmps_err_name(e));
            if (e == LV_OK && dops != NULL) {
                const lv_disposal_ops *dop = (const lv_disposal_ops *)dops;

                CHECK(dop->api_version == LVMPS_DISPOSAL_API_VERSION &&
                      dop->plugin_id != NULL &&
                      strcmp(dop->plugin_id, "example.ext.disposal") == 0 &&
                      dop->dispose != NULL,
                      "disposal ops shape");
            }
            e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id,
                                    LV_PLUGIN_HOOK_CHECKER, &cops, &diag);
            CHECK(e == LV_OK && cops == (const void *)exp_chk,
                  "get_hook_ops(CHECKER) returns plugin checker ops: e=%s",
                  lvmps_err_name(e));
            if (e == LV_OK && cops != NULL) {
                const lv_checker_ops *cop = (const lv_checker_ops *)cops;

                CHECK(cop->api_version == LVMPS_CHECKER_API_VERSION &&
                      cop->checker_id != NULL &&
                      strcmp(cop->checker_id, "example.ext.checker") == 0 &&
                      cop->type_id == 0x3001ull && cop->check != NULL,
                      "checker ops shape");
            }
            CHECK(aops != NULL && dops != NULL && cops != NULL &&
                  aops != dops && dops != cops && aops != cops,
                  "three hook ops pointers are distinct");

            /* Resolve the extra (non-hook) mutator symbol and the entry
             * symbol through resolve_symbol; it is a supply primitive only. */
            sym = NULL;
            e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id,
                                      "lvmps_ext_fixture_corrupt_v1", &sym,
                                      &diag);
            CHECK(e == LV_OK && sym != NULL,
                  "resolve extra fixture symbol: %s", lvmps_err_name(e));
            if (sym != NULL) {
                memcpy(&corrupt_fn, &sym, sizeof(corrupt_fn));
            }
            sym = NULL;
            e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id,
                                      "lvmps_user_plugin_v1", &sym, &diag);
            CHECK(e == LV_OK && sym != NULL,
                  "resolve fixture entry symbol: %s", lvmps_err_name(e));
            if (sym != NULL) {
                const lv_user_plugin_desc *desc = NULL;
                user_entry_fn fx_entry = NULL;

                memcpy(&fx_entry, &sym, sizeof(fx_entry));
                desc = fx_entry();
                CHECK(desc != NULL && desc->plugin_id != NULL &&
                      strcmp(desc->plugin_id, "example.ext.multi") == 0 &&
                      desc->hooks ==
                          (uint32_t)(LV_PLUGIN_HOOK_AUTH |
                                     LV_PLUGIN_HOOK_DISPOSAL |
                                     LV_PLUGIN_HOOK_CHECKER),
                      "resolved fixture entry returns the descriptor");
            }

            if (corrupt_fn != NULL) {
                /* Every post-load mutation must be caught by the retrieval
                 * re-validation, with the same error as load-time validation. */
                for (ci = 0u; ci < 15u; ++ci) {
                    corrupt_fn(cases[ci].mode);
                    ops = (const void *)0x1;
                    e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id,
                                            cases[ci].kind, &ops, &diag);
                    check_validate_fail(__LINE__, "mutated ops rejected", e,
                                        &diag, cases[ci].reason, ops);
                    if (cases[ci].mode == 1 && ci == 0u) {
                        /* Corrupting auth must not affect disposal/checker. */
                        const void *dops2 = NULL;
                        lv_diag d2;

                        lvmps_diag_clear(&d2);
                        e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id,
                                                LV_PLUGIN_HOOK_DISPOSAL,
                                                &dops2, &d2);
                        CHECK(e == LV_OK && dops2 == (const void *)exp_disp,
                              "auth corruption does not affect disposal ops");
                    }
                }
                corrupt_fn(0);
                {
                    const void *aops2 = NULL;
                    const void *dops2 = NULL;
                    const void *cops2 = NULL;

                    e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id,
                                            LV_PLUGIN_HOOK_AUTH, &aops2,
                                            &diag);
                    CHECK(e == LV_OK && aops2 == (const void *)exp_auth,
                          "rebuilt auth ops accepted again: %s",
                          lvmps_err_name(e));
                    e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id,
                                            LV_PLUGIN_HOOK_DISPOSAL, &dops2,
                                            &diag);
                    CHECK(e == LV_OK && dops2 == (const void *)exp_disp,
                          "rebuilt disposal ops accepted again: %s",
                          lvmps_err_name(e));
                    e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id,
                                            LV_PLUGIN_HOOK_CHECKER, &cops2,
                                            &diag);
                    CHECK(e == LV_OK && cops2 == (const void *)exp_chk,
                          "rebuilt checker ops accepted again: %s",
                          lvmps_err_name(e));
                }
            }

            e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
            CHECK(e == LV_OK, "unload fixture: %s", lvmps_err_name(e));
            ops = (const void *)0x1;
            e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id,
                                    LV_PLUGIN_HOOK_AUTH, &ops, &diag);
            check_ext_err(__LINE__, "get_hook_ops on unloaded fixture", e,
                          &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "retire.load");
            CHECK(ops == NULL, "out_ops cleared on unloaded fixture");
            sym = (void *)0x1;
            e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id,
                                      "lvmps_auth_v1", &sym, &diag);
            check_ext_err(__LINE__, "resolve on unloaded fixture", e, &diag,
                          LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "retire.load");
            CHECK(sym == NULL, "out cleared on unloaded fixture");
        }
        dlclose(handle);
    }
    host_fini(&h);
    fixture_cleanup();
    (void)unlink(g_trace);
}

static void test_inactive_records(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_user_plugin_record rec2;
    lv_user_plugin_record got;
    lv_diag diag;
    tguard g;
    const void *ops = NULL;
    void *sym = (void *)0x1;
    lv_err e;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    lvmps_diag_clear(&diag);

    /* FAILED load record (ABI rejection before a Cell exists). */
    e = load_named(&h, "user_plugin_badabi.so", "example.user.badabi", 1u,
                   &rec, &diag);
    CHECK(e == LV_E_TYPE_MISMATCH && rec.state == LV_PLUGIN_FAILED &&
          rec.load_id != 0u,
          "badabi load leaves FAILED record: e=%s state=%u",
          lvmps_err_name(e), rec.state);
    ops = (const void *)0x1;
    e = h.ext->get_hook_ops(h.ext->ctx, rec.load_id, LV_PLUGIN_HOOK_AUTH,
                            &ops, &diag);
    check_ext_err(__LINE__, "get_hook_ops on FAILED record", e, &diag,
                  LV_E_NOT_READY, LV_REASON_NOT_READY, "retire.load");
    CHECK(ops == NULL, "out_ops cleared on FAILED record");
    sym = (void *)0x1;
    e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id, "lvmps_user_plugin_v1",
                              &sym, &diag);
    check_ext_err(__LINE__, "resolve on FAILED record", e, &diag,
                  LV_E_NOT_READY, LV_REASON_NOT_READY, "retire.load");
    CHECK(sym == NULL, "out cleared on FAILED record");
    tg_init(&g);
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_E_NOT_READY && diag.status == LV_E_NOT_READY &&
          diag.reason == LV_REASON_NOT_READY && g.query_calls == 1u &&
          g.bad_target_calls == 0u && g.last_target.load_id == rec.load_id,
          "unload_checked on FAILED record delegates to existing unload path: "
          "e=%s reason=%s query=%u",
          lvmps_err_name(e), lvmps_reason_name(diag.reason), g.query_calls);

    /* UNLOAD_FAILED record (fini failure, retryable). */
    (void)setenv("LVMPS_DEMO_FINI_FAIL", "1", 1);
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec2,
                   &diag);
    CHECK(e == LV_OK, "load demo for fini failure: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        (void)unsetenv("LVMPS_DEMO_FINI_FAIL");
        host_fini(&h);
        return;
    }
    e = h.ops->unload_user(h.ops->ctx, rec2.load_id, &diag);
    CHECK(e == LV_E_INTERNAL, "fini failure reports error: %s",
          lvmps_err_name(e));
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    e = h.ops->get_user(h.ops->ctx, rec2.load_id, &got, &diag);
    CHECK(e == LV_OK && got.state == LV_PLUGIN_UNLOAD_FAILED &&
          (got.flags & LV_PLUGIN_RECORD_FINI_FAILED) != 0u,
          "record UNLOAD_FAILED with FINI_FAILED: state=%u flags=0x%x",
          got.state, got.flags);
    ops = (const void *)0x1;
    e = h.ext->get_hook_ops(h.ext->ctx, rec2.load_id, LV_PLUGIN_HOOK_AUTH,
                            &ops, &diag);
    check_ext_err(__LINE__, "get_hook_ops on UNLOAD_FAILED record", e, &diag,
                  LV_E_NOT_READY, LV_REASON_NOT_READY, "retire.load");
    CHECK(ops == NULL, "out_ops cleared on UNLOAD_FAILED record");
    sym = (void *)0x1;
    e = h.ext->resolve_symbol(h.ext->ctx, rec2.load_id,
                              "lvmps_user_plugin_v1", &sym, &diag);
    check_ext_err(__LINE__, "resolve on UNLOAD_FAILED record", e, &diag,
                  LV_E_NOT_READY, LV_REASON_NOT_READY, "retire.load");
    CHECK(sym == NULL, "out cleared on UNLOAD_FAILED record");

    (void)unsetenv("LVMPS_DEMO_FINI_FAIL");
    e = h.ops->unload_user(h.ops->ctx, rec2.load_id, &diag);
    CHECK(e == LV_OK, "retry unload after fini failure: %s",
          lvmps_err_name(e));
    ops = (const void *)0x1;
    e = h.ext->get_hook_ops(h.ext->ctx, rec2.load_id, LV_PLUGIN_HOOK_AUTH,
                            &ops, &diag);
    check_ext_err(__LINE__, "get_hook_ops after retry UNLOADED", e, &diag,
                  LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, "retire.load");
    CHECK(ops == NULL, "out_ops cleared after UNLOADED");
    sym = (void *)0x1;
    e = h.ext->resolve_symbol(h.ext->ctx, rec2.load_id,
                              "lvmps_user_plugin_v1", &sym, &diag);
    check_ext_err(__LINE__, "resolve after retry UNLOADED", e, &diag,
                  LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, "retire.load");
    CHECK(sym == NULL, "out cleared after UNLOADED");
    host_fini(&h);
    (void)unlink(g_trace);
}

static void expect_state(thost *h, uint64_t load_id, uint32_t want_state,
                         int line, const char *what)
{
    lv_user_plugin_record got;
    lv_diag d;
    lv_err e;

    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    lvmps_diag_clear(&d);
    e = h->ops->get_user(h->ops->ctx, load_id, &got, &d);
    g_checks += 1;
    if (e != LV_OK || got.state != want_state) {
        g_fail += 1;
        (void)fprintf(stderr, "FAIL %s:%d: %s: get_user e=%s state=%u want=%u\n",
                      __FILE__, line, what, lvmps_err_name(e), got.state,
                      want_state);
    }
}

static void test_unload_checked(void)
{
    thost h;
    lv_user_plugin_record rec;
    lv_diag diag;
    tguard g;
    lv_retire_guard_ops bad;
    lv_retire_target target;
    uint64_t hold1 = 0u;
    lv_err e;
    int fini_before;
    int finifail_before;
    reent_arg ra;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    lvmps_diag_clear(&diag);

    /* A. no holds: guard is queried for the plugin target, then unload runs. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "load demo: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        host_fini(&h);
        return;
    }
    tg_init(&g);
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_OK, "unload_checked with no holds: %s (%s)",
          lvmps_err_name(e), diag.detail != NULL ? diag.detail : "");
    CHECK(g.query_calls == 1u && g.bad_target_calls == 0u &&
          g.last_target.struct_size == (uint32_t)sizeof(lv_retire_target) &&
          g.last_target.kind == (uint32_t)LV_RETIRE_TARGET_PLUGIN &&
          g.last_target.flags == 0u &&
          g.last_target.load_id == rec.load_id &&
          memcmp(&g.last_target.cell, &rec.cell, sizeof(rec.cell)) == 0,
          "guard query received PLUGIN target with load_id and cell");
    CHECK(trace_count("fini") == 1, "fini ran once: %d", trace_count("fini"));
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_UNLOADED, __LINE__,
                 "after unload_checked");
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    check_ext_err(__LINE__, "unload_checked on UNLOADED record", e, &diag,
                  LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, "retire.load");
    CHECK(g.query_calls == 1u, "UNLOADED unload_checked does not query guard");

    /* B. live hold blocks unload; plugin stays ACTIVE; release unloads. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "reload demo: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        host_fini(&h);
        return;
    }
    tg_init(&g);
    tg_make_target(rec.load_id, rec.cell, &target);
    e = tg_place_hold(&g, rec.cell, &target, 2u, &hold1);
    CHECK(e == LV_OK && hold1 != 0u, "place hold: %s", lvmps_err_name(e));
    fini_before = trace_count("fini");
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    check_ext_err(__LINE__, "live hold blocks unload_checked", e, &diag,
                  LV_E_DRAINING, LV_REASON_NOT_READY, "retire.refs");
    CHECK(g.query_calls == 1u && g.last_target.load_id == rec.load_id &&
          memcmp(&g.last_target.cell, &rec.cell, sizeof(rec.cell)) == 0,
          "guard queried for hold check");
    CHECK(trace_count("fini") == fini_before, "fini not called while hold live");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "live hold leaves plugin ACTIVE");
    lvmps_diag_clear(&diag);
    e = tg_release_hold(&g, hold1, &diag);
    CHECK(e == LV_OK, "release hold: %s", lvmps_err_name(e));
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_OK && trace_count("fini") == fini_before + 1,
          "unload after hold release: %s", lvmps_err_name(e));
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_UNLOADED, __LINE__,
                 "unloaded after release");

    /* C. PLUGIN target matches by cell alone and by load_id alone. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "reload demo for cell-only hold: %s",
          lvmps_err_name(e));
    tg_init(&g);
    tg_make_target(0u, rec.cell, &target);
    e = tg_place_hold(&g, rec.cell, &target, 1u, &hold1);
    CHECK(e == LV_OK, "place cell-only hold: %s", lvmps_err_name(e));
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    check_ext_err(__LINE__, "cell-only hold blocks unload", e, &diag,
                  LV_E_DRAINING, LV_REASON_NOT_READY, "retire.refs");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "cell-only hold leaves plugin ACTIVE");
    e = tg_release_hold(&g, hold1, &diag);
    CHECK(e == LV_OK, "release cell-only hold: %s", lvmps_err_name(e));
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_OK, "unload after cell-only hold release: %s",
          lvmps_err_name(e));

    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "reload demo for load-id-only hold: %s",
          lvmps_err_name(e));
    tg_init(&g);
    {
        lv_cell_id zero_cell;

        memset(&zero_cell, 0, sizeof(zero_cell));
        tg_make_target(rec.load_id, zero_cell, &target);
    }
    e = tg_place_hold(&g, rec.cell, &target, 3u, &hold1);
    CHECK(e == LV_OK, "place load-id-only hold: %s", lvmps_err_name(e));
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    check_ext_err(__LINE__, "load-id-only hold blocks unload", e, &diag,
                  LV_E_DRAINING, LV_REASON_NOT_READY, "retire.refs");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "load-id-only hold leaves plugin ACTIVE");
    e = tg_release_hold(&g, hold1, &diag);
    CHECK(e == LV_OK, "release load-id-only hold: %s", lvmps_err_name(e));
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_OK, "unload after load-id-only hold release: %s",
          lvmps_err_name(e));

    /* C2. AUTH_PROVIDER / DISPOSAL_PROVIDER holds that carry this plugin's
     * load_id and cell also block unload_checked: a PLUGIN guard query matches
     * any hold by load_id or cell (same semantics as the real guard). */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "reload demo for provider holds: %s",
          lvmps_err_name(e));
    {
        uint32_t pk;

        for (pk = 0u; pk < 2u; ++pk) {
            const char *pid = pk == 0u ? "example.ext.auth"
                                       : "example.ext.disposal";

            tg_init(&g);
            memset(&target, 0, sizeof(target));
            target.struct_size = (uint32_t)sizeof(target);
            target.kind = pk == 0u
                              ? (uint32_t)LV_RETIRE_TARGET_AUTH_PROVIDER
                              : (uint32_t)LV_RETIRE_TARGET_DISPOSAL_PROVIDER;
            target.flags = 0u;
            target.provider_id = pid;
            target.provider_id_hash =
                lvmps_fnv1a64(pid, strlen(pid));
            target.provider_version = 1u;
            target.load_id = rec.load_id;
            target.cell = rec.cell;
            e = tg_place_hold(&g, rec.cell, &target, 1u, &hold1);
            CHECK(e == LV_OK, "place provider hold: %s", lvmps_err_name(e));
            e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops,
                                      &diag);
            check_ext_err(__LINE__, "provider hold blocks unload", e, &diag,
                          LV_E_DRAINING, LV_REASON_NOT_READY, "retire.refs");
            expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE,
                         __LINE__, "provider hold leaves plugin ACTIVE");
            e = tg_release_hold(&g, hold1, &diag);
            CHECK(e == LV_OK, "release provider hold: %s",
                  lvmps_err_name(e));
        }
        e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
        CHECK(e == LV_OK, "unload after provider holds released: %s",
              lvmps_err_name(e));
    }

    /* D. an unrelated hold does not block this plugin. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "reload demo for unrelated hold: %s",
          lvmps_err_name(e));
    tg_init(&g);
    {
        lv_cell_id zero_cell;

        memset(&zero_cell, 0, sizeof(zero_cell));
        tg_make_target(rec.load_id + 1000u, zero_cell, &target);
    }
    e = tg_place_hold(&g, rec.cell, &target, 1u, &hold1);
    CHECK(e == LV_OK, "place unrelated hold: %s", lvmps_err_name(e));
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_OK, "unrelated hold does not block unload: %s",
          lvmps_err_name(e));
    e = tg_release_hold(&g, hold1, &diag);
    CHECK(e == LV_OK, "release unrelated hold: %s", lvmps_err_name(e));

    /* E. either live_holds > 0 or live_refs > 0 alone blocks. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "reload demo for count overrides: %s",
          lvmps_err_name(e));
    tg_init(&g);
    g.override_counts = 1;
    g.override_holds = 1u;
    g.override_refs = 0u;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    check_ext_err(__LINE__, "live_holds>0 alone blocks unload", e, &diag,
                  LV_E_DRAINING, LV_REASON_NOT_READY, "retire.refs");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "live_holds-only block leaves ACTIVE");
    g.override_holds = 0u;
    g.override_refs = 1u;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    check_ext_err(__LINE__, "live_refs>0 alone blocks unload", e, &diag,
                  LV_E_DRAINING, LV_REASON_NOT_READY, "retire.refs");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "live_refs-only block leaves ACTIVE");
    g.override_counts = 0;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_OK, "unload after count overrides cleared: %s",
          lvmps_err_name(e));

    /* F. guard query failures propagate and fail closed (no unload). */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "reload demo for query failure: %s",
          lvmps_err_name(e));
    tg_init(&g);
    g.inject_query_err = LV_E_OUT_OF_SCOPE;
    g.inject_query_diag = 0;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    check_ext_err(__LINE__, "guard query error (no diag) propagates", e,
                  &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                  "retire.guard");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "query error leaves plugin ACTIVE");
    g.inject_query_diag = 1;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    check_ext_err(__LINE__, "guard query error (with diag) propagates", e,
                  &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                  "test.guard.query_injected");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "query error with diag leaves plugin ACTIVE");
    g.inject_query_diag = 0;
    g.inject_query_err = (lv_err)77;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    check_ext_err(__LINE__, "non-closed guard query error normalizes", e,
                  &diag, LV_E_INTERNAL, LV_REASON_INTERNAL, "retire.guard");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "non-closed query error leaves plugin ACTIVE");
    g.inject_query_err = LV_OK;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_OK, "unload after query failures cleared: %s",
          lvmps_err_name(e));

    /* G. NULL and unusable guards fail closed without querying or unloading. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "reload demo for guard validation: %s",
          lvmps_err_name(e));
    fini_before = trace_count("fini");
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, NULL, &diag);
    check_ext_err(__LINE__, "NULL guard", e, &diag, LV_E_NOT_READY,
                  LV_REASON_NOT_READY, "retire.guard");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "NULL guard leaves plugin ACTIVE");
    CHECK(trace_count("fini") == fini_before, "NULL guard does not run fini");

    tg_init(&g);
    bad = g.ops;
    bad.query = NULL;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &bad, &diag);
    check_ext_err(__LINE__, "guard with NULL query", e, &diag,
                  LV_E_NOT_READY, LV_REASON_NOT_READY, "retire.guard");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "NULL query guard leaves plugin ACTIVE");

    tg_init(&g);
    bad = g.ops;
    bad.api_version = 99u;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &bad, &diag);
    check_ext_err(__LINE__, "guard with bad api_version", e, &diag,
                  LV_E_NOT_READY, LV_REASON_NOT_READY, "retire.unsupported");
    CHECK(g.query_calls == 0u, "bad api_version guard query not called");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "bad api_version guard leaves plugin ACTIVE");

    tg_init(&g);
    bad = g.ops;
    bad.struct_size = 4u;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &bad, &diag);
    check_ext_err(__LINE__, "guard with bad struct_size", e, &diag,
                  LV_E_NOT_READY, LV_REASON_NOT_READY, "retire.unsupported");
    CHECK(g.query_calls == 0u, "bad struct_size guard query not called");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                 "bad struct_size guard leaves plugin ACTIVE");
    CHECK(trace_count("fini") == fini_before, "invalid guards never run fini");

    tg_init(&g);
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_OK, "unload with valid guard after invalid ones: %s",
          lvmps_err_name(e));

    /* H. guard->query runs outside the loader lock: it may re-enter the
     * loader (get_user on the same state) without deadlocking. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "reload demo for reentrant query: %s",
          lvmps_err_name(e));
    tg_init(&g);
    memset(&ra, 0, sizeof(ra));
    ra.h = &h;
    ra.load_id = rec.load_id;
    ra.err = LV_E_INTERNAL;
    g.on_query = reent_on_query;
    g.on_query_arg = &ra;
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_OK && ra.called == 1 && ra.err == LV_OK &&
          ra.state == (uint32_t)LV_PLUGIN_ACTIVE,
          "guard query ran outside loader lock and re-entered get_user: e=%s "
          "called=%d reent_err=%s state=%u",
          lvmps_err_name(e), ra.called, lvmps_err_name(ra.err), ra.state);

    /* I. live child Cell: guard passes, existing unload drain path refuses,
     * plugin stays ACTIVE; after child retirement unload succeeds. */
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "reload demo for live child: %s", lvmps_err_name(e));
    {
        lv_cell_spec cspec;
        lv_cell_id child;

        memset(&cspec, 0, sizeof(cspec));
        cspec.parent = rec.cell;
        cspec.mode = (uint32_t)LV_MODE_RESTRICTED;
        cspec.max_inflight = 2u;
        cspec.quota_units = 2u;
        memset(&child, 0, sizeof(child));
        e = lvmps_cell_core_add(h.cells, &cspec, &child);
        CHECK(e == LV_OK, "child cell added: %s", lvmps_err_name(e));
        if (e == LV_OK) {
            CHECK(lvmps_cell_core_transition(h.cells, &child,
                                             (uint32_t)LV_CELL_LOADING) ==
                      LV_OK &&
                  lvmps_cell_core_transition(h.cells, &child,
                                             (uint32_t)LV_CELL_READY) ==
                      LV_OK &&
                  lvmps_cell_core_transition(h.cells, &child,
                                             (uint32_t)LV_CELL_RUNNING) ==
                      LV_OK,
                  "child cell running");
        }
        tg_init(&g);
        e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
        CHECK(e == LV_E_DRAINING && diag.reason == LV_REASON_NOT_READY &&
              g.query_calls == 1u,
              "live child blocks via existing drain path: e=%s reason=%s "
              "detail=%s",
              lvmps_err_name(e), lvmps_reason_name(diag.reason),
              diag.detail != NULL ? diag.detail : "");
        expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                     "live child leaves plugin ACTIVE");
        if (lvmps_cell_id_valid(child)) {
            (void)lvmps_cell_core_transition(h.cells, &child,
                                             (uint32_t)LV_CELL_DRAINING);
            (void)lvmps_cell_core_transition(h.cells, &child,
                                             (uint32_t)LV_CELL_DRAINED);
            (void)lvmps_cell_core_transition(h.cells, &child,
                                             (uint32_t)LV_CELL_DESTROYED);
        }
        e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
        CHECK(e == LV_OK, "unload after child retired: %s",
              lvmps_err_name(e));
    }

    /* J. fini failure: E_INTERNAL, record UNLOAD_FAILED (not reported as
     * unloaded), hold blocks the retry, retry succeeds once fini works. */
    (void)setenv("LVMPS_DEMO_FINI_FAIL", "1", 1);
    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "load demo for fini failure: %s", lvmps_err_name(e));
    tg_init(&g);
    fini_before = trace_count("fini");
    finifail_before = trace_count("fini-fail");
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_E_INTERNAL && diag.status == LV_E_INTERNAL &&
          g.query_calls == 1u,
          "fini failure returns E_INTERNAL: e=%s detail=%s", lvmps_err_name(e),
          diag.detail != NULL ? diag.detail : "");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_UNLOAD_FAILED, __LINE__,
                 "fini failure leaves UNLOAD_FAILED");
    {
        lv_user_plugin_record got;
        lv_diag d2;

        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        lvmps_diag_clear(&d2);
        e = h.ops->get_user(h.ops->ctx, rec.load_id, &got, &d2);
        CHECK(e == LV_OK &&
              (got.flags & LV_PLUGIN_RECORD_FINI_FAILED) != 0u &&
              got.load_id == rec.load_id,
              "failed fini sets FINI_FAILED flag: flags=0x%x", got.flags);
    }
    CHECK(trace_count("fini") == fini_before + 1 &&
          trace_count("fini-fail") == finifail_before + 1,
          "fini called once and failed");
    tg_make_target(rec.load_id, rec.cell, &target);
    e = tg_place_hold(&g, rec.cell, &target, 1u, &hold1);
    CHECK(e == LV_OK && hold1 != 0u, "place hold on UNLOAD_FAILED record");
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    check_ext_err(__LINE__, "hold blocks retry of UNLOAD_FAILED record", e,
                  &diag, LV_E_DRAINING, LV_REASON_NOT_READY, "retire.refs");
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_UNLOAD_FAILED, __LINE__,
                 "hold-blocked retry stays UNLOAD_FAILED");
    e = tg_release_hold(&g, hold1, &diag);
    CHECK(e == LV_OK, "release hold on UNLOAD_FAILED record: %s",
          lvmps_err_name(e));
    (void)unsetenv("LVMPS_DEMO_FINI_FAIL");
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    CHECK(e == LV_OK && trace_count("fini") == fini_before + 2,
          "retry after fini recovers: %s (fini=%d)", lvmps_err_name(e),
          trace_count("fini"));
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_UNLOADED, __LINE__,
                 "UNLOADED after successful retry");
    host_fini(&h);
    (void)unlink(g_trace);
}

static void test_resolve_symbol(void)
{
    thost h;
    char demo[512];
    lv_user_plugin_record rec;
    lv_user_plugin_record crec;
    lv_diag diag;
    void *sym = NULL;
    void *sym2 = NULL;
    void *handle = NULL;
    const char *de = NULL;
    lv_err e;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    lvmps_diag_clear(&diag);
    ex_path("user_plugin_demo.so", demo, sizeof(demo));

    e = load_named(&h, "user_plugin_demo.so", "example.user.demo", 1u, &rec,
                   &diag);
    CHECK(e == LV_OK, "load demo: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        host_fini(&h);
        return;
    }
    sym = (void *)0x1;
    e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id,
                              "lvmps_user_plugin_v1", &sym, &diag);
    CHECK(e == LV_OK && sym != NULL, "resolve known entry symbol: %s",
          lvmps_err_name(e));
    handle = dlopen(demo, RTLD_NOW | RTLD_LOCAL);
    de = dlerror();
    CHECK(handle != NULL, "dlopen demo independently: %s",
          de != NULL ? de : "ok");
    if (handle != NULL) {
        typedef const lv_user_plugin_desc *(*user_entry_fn)(void);
        void *dsym = dlsym(handle, "lvmps_user_plugin_v1");
        user_entry_fn entry = NULL;

        CHECK(dsym != NULL && dsym == sym,
              "resolve returns the same pointer as dlsym");
        memcpy(&entry, &dsym, sizeof(entry));
        if (entry != NULL) {
            const lv_user_plugin_desc *desc = entry();

            CHECK(desc != NULL && desc->plugin_id != NULL &&
                  strcmp(desc->plugin_id, "example.user.demo") == 0,
                  "resolved entry is callable and names the plugin");
        }
        (void)dlclose(handle);
    }
    sym2 = NULL;
    e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id,
                              "lvmps_user_plugin_v1", &sym2, &diag);
    CHECK(e == LV_OK && sym2 == sym, "resolve is stable across calls");
    sym = (void *)0x1;
    e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id,
                              "lvmps_no_such_symbol_v1", &sym, &diag);
    check_ext_err(__LINE__, "resolve missing symbol", e, &diag,
                  LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                  "retire.unsupported");
    CHECK(sym == NULL, "out cleared on missing symbol");
    sym = (void *)0x1;
    e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id, NULL, &sym, &diag);
    check_ext_err(__LINE__, "resolve NULL symbol", e, &diag, LV_E_INTERNAL,
                  LV_REASON_INTERNAL, "retire.args");
    CHECK(sym == NULL, "out cleared on NULL symbol");
    sym = (void *)0x1;
    e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id, "", &sym, &diag);
    check_ext_err(__LINE__, "resolve empty symbol", e, &diag, LV_E_INTERNAL,
                  LV_REASON_INTERNAL, "retire.args");
    CHECK(sym == NULL, "out cleared on empty symbol");
    e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id, "lvmps_user_plugin_v1",
                              NULL, &diag);
    check_ext_err(__LINE__, "resolve NULL out", e, &diag, LV_E_INTERNAL,
                  LV_REASON_INTERNAL, "retire.args");
    sym = (void *)0x1;
    e = h.ext->resolve_symbol(h.ext->ctx, 999999u, "lvmps_user_plugin_v1",
                              &sym, &diag);
    check_ext_err(__LINE__, "resolve unknown load", e, &diag,
                  LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, "retire.load");
    CHECK(sym == NULL, "out cleared on unknown load");

    e = load_named(&h, "user_plugin_checker_demo.so", "example.user.checker",
                   1u, &crec, &diag);
    CHECK(e == LV_OK, "load checker demo: %s", lvmps_err_name(e));
    if (e == LV_OK) {
        void *csym = NULL;

        e = h.ext->resolve_symbol(h.ext->ctx, crec.load_id,
                                  "lvmps_checker_v1", &csym, &diag);
        CHECK(e == LV_OK && csym != NULL,
              "resolve checker hook symbol: %s", lvmps_err_name(e));
        if (csym != NULL) {
            typedef const lv_checker_ops *(*chk_entry_fn)(void);
            chk_entry_fn cf = NULL;

            memcpy(&cf, &csym, sizeof(cf));
            if (cf != NULL) {
                const lv_checker_ops *co = cf();

                CHECK(co != NULL && co->checker_id != NULL &&
                      strcmp(co->checker_id, "example.user.checker") == 0,
                      "resolved checker entry is callable");
            }
        }
        e = h.ops->unload_user(h.ops->ctx, crec.load_id, &diag);
        CHECK(e == LV_OK, "unload checker demo: %s", lvmps_err_name(e));
        csym = (void *)0x1;
        e = h.ext->resolve_symbol(h.ext->ctx, crec.load_id, "lvmps_checker_v1",
                                  &csym, &diag);
        check_ext_err(__LINE__, "resolve on unloaded checker", e, &diag,
                      LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                      "retire.load");
        CHECK(csym == NULL, "out cleared on unloaded checker");
    }
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    CHECK(e == LV_OK, "unload demo: %s", lvmps_err_name(e));
    sym = (void *)0x1;
    e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id,
                              "lvmps_user_plugin_v1", &sym, &diag);
    check_ext_err(__LINE__, "resolve on unloaded demo", e, &diag,
                  LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, "retire.load");
    CHECK(sym == NULL, "out cleared on unloaded demo");
    host_fini(&h);
    (void)unlink(g_trace);
}

static void test_wrapper_export(void)
{
    thost h;
    char kpath[512];
    char demo[512];
    lv_plugin_loader *loader = NULL;
    lv_plugin_loader_config lcfg;
    lv_plugin_load_spec lspec;
    lv_plugin_load_record wrec;
    const lv_meta_loader_ext_ops *wext = NULL;
    const lv_meta_loader_ops *wmops = NULL;
    lv_user_plugin_record rec;
    tguard g;
    lv_diag diag;
    const lv_meta_loader_ext_ops *pre = NULL;
    void *hnd = NULL;
    void *sym = NULL;
    const void *ops = NULL;
    void *outsym = NULL;
    const char *de = NULL;
    lv_err e;

    kplug_path("kplug_meta_loader.so", kpath, sizeof(kpath));
    ex_path("user_plugin_demo.so", demo, sizeof(demo));

    /* 1. Standalone dlopen: the wrapper exports the ext ops symbol; before its
     * init the returned table is non-NULL and every operation fails closed. */
    hnd = dlopen(kpath, RTLD_NOW | RTLD_LOCAL);
    de = dlerror();
    CHECK(hnd != NULL, "dlopen kplug_meta_loader.so: %s",
          de != NULL ? de : "ok");
    if (hnd != NULL) {
        void *esym = dlsym(hnd, LVMPS_META_LOADER_EXT_OPS_SYMBOL);

        CHECK(esym != NULL, "wrapper exports %s",
              LVMPS_META_LOADER_EXT_OPS_SYMBOL);
        if (esym != NULL) {
            typedef const lv_meta_loader_ext_ops *(*ext_entry_fn)(void);
            ext_entry_fn fn = NULL;

            memcpy(&fn, &esym, sizeof(fn));
            if (fn != NULL) {
                pre = fn();
            }
            CHECK(pre != NULL &&
                  pre->api_version == LVMPS_RETIRE_API_VERSION &&
                  pre->struct_size ==
                      (uint32_t)sizeof(lv_meta_loader_ext_ops) &&
                  pre->ctx == NULL && pre->get_hook_ops != NULL &&
                  pre->unload_checked != NULL && pre->resolve_symbol != NULL,
                  "pre-init wrapper ext ops is a static fail-closed table");
            if (pre != NULL) {
                lvmps_diag_clear(&diag);
                e = pre->get_hook_ops(pre->ctx, 1u, LV_PLUGIN_HOOK_AUTH, &ops,
                                      &diag);
                check_ext_err(__LINE__, "pre-init wrapper get_hook_ops", e,
                              &diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "retire.args");
                outsym = (void *)0x1;
                e = pre->resolve_symbol(pre->ctx, 1u, "x", &outsym, &diag);
                check_ext_err(__LINE__, "pre-init wrapper resolve_symbol", e,
                              &diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "retire.args");
                e = pre->unload_checked(pre->ctx, 1u, NULL, &diag);
                check_ext_err(__LINE__, "pre-init wrapper unload_checked", e,
                              &diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "retire.args");
            }
        }
        (void)dlclose(hnd);
    }

    /* 2. Load the wrapper through the real kernel plugin loader, resolve the
     * ext symbol from the loaded plugin, and drive user plugins through it. */
    CHECK(host_init(&h, 0) == 0, "host init for wrapper integration");
    knobs_reset();
    trace_reset();
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = h.arena;
    lcfg.cells = h.cells;
    lcfg.handles = h.handles;
    lcfg.gate = h.gate;
    lcfg.faults = h.faults;
    lcfg.mechanisms = &h.mech;
    lcfg.issuance_domain = T_ISSUANCE_DOMAIN;
    lcfg.max_plugins = 8u;
    e = lvmps_plugin_loader_create(&lcfg, &loader);
    CHECK(e == LV_OK && loader != NULL, "plugin loader create: %s",
          lvmps_err_name(e));
    if (e == LV_OK) {
        memset(&lspec, 0, sizeof(lspec));
        lspec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
        lspec.cell_max_inflight = 4u;
        lspec.cell_quota_units = 64u;
        memset(&wrec, 0, sizeof(wrec));
        lvmps_diag_clear(&diag);
        e = lvmps_plugin_loader_load(loader, kpath, &lspec, &wrec, &diag);
        CHECK(e == LV_OK && wrec.load_id != 0u,
              "load kplug_meta_loader.so via kernel loader: %s (%s)",
              lvmps_err_name(e), diag.detail != NULL ? diag.detail : "");
        if (e == LV_OK) {
            sym = NULL;
            e = lvmps_plugin_loader_resolve(loader, wrec.load_id,
                                            LVMPS_META_LOADER_EXT_OPS_SYMBOL,
                                            &sym);
            CHECK(e == LV_OK && sym != NULL,
                  "resolve ext ops symbol from loaded wrapper: %s",
                  lvmps_err_name(e));
            if (sym != NULL) {
                typedef const lv_meta_loader_ext_ops *(*ext_entry_fn)(void);
                ext_entry_fn fn = NULL;

                memcpy(&fn, &sym, sizeof(fn));
                if (fn != NULL) {
                    wext = fn();
                }
            }
            sym = NULL;
            e = lvmps_plugin_loader_resolve(loader, wrec.load_id,
                                            LVMPS_META_LOADER_OPS_SYMBOL,
                                            &sym);
            CHECK(e == LV_OK && sym != NULL,
                  "resolve frozen meta ops symbol from loaded wrapper: %s",
                  lvmps_err_name(e));
            if (sym != NULL) {
                typedef const lv_meta_loader_ops *(*meta_entry_fn)(void);
                meta_entry_fn fn = NULL;

                memcpy(&fn, &sym, sizeof(fn));
                if (fn != NULL) {
                    wmops = fn();
                }
            }
            if (wmops != NULL) {
                /* expect_state() uses h.ops; bind it to the wrapper's ops. */
                h.ops = wmops;
            }
            CHECK(wext != NULL && wmops != NULL &&
                  wext->api_version == LVMPS_RETIRE_API_VERSION &&
                  wext->struct_size ==
                      (uint32_t)sizeof(lv_meta_loader_ext_ops) &&
                  wext->ctx != NULL && wext->ctx == wmops->ctx,
                  "wrapper ext ops and meta ops share the initialized state");
            if (wext != NULL && wmops != NULL) {
                e = load_with(wmops, demo, "example.user.demo", 1u, &rec,
                              &diag);
                CHECK(e == LV_OK,
                      "load demo through wrapper meta ops: %s",
                      lvmps_err_name(e));
                if (e == LV_OK) {
                    ops = (const void *)0x1;
                    e = wext->get_hook_ops(wext->ctx, rec.load_id,
                                           LV_PLUGIN_HOOK_CHECKER, &ops,
                                           &diag);
                    check_ext_err(__LINE__,
                                  "wrapper get_hook_ops undeclared hook", e,
                                  &diag, LV_E_NOT_READY,
                                  LV_REASON_MISSING_COVERAGE, "retire.load");
                    CHECK(ops == NULL, "wrapper out_ops cleared");
                    ops = (const void *)0x1;
                    e = wext->get_hook_ops(wext->ctx, rec.load_id,
                                           LV_PLUGIN_HOOK_BUSINESS, &ops,
                                           &diag);
                    check_ext_err(__LINE__,
                                  "wrapper get_hook_ops(BUSINESS)", e, &diag,
                                  LV_E_OUT_OF_SCOPE,
                                  LV_REASON_MISSING_COVERAGE,
                                  "retire.unsupported");
                    CHECK(ops == NULL, "wrapper out_ops cleared (scope)");
                    outsym = (void *)0x1;
                    e = wext->resolve_symbol(wext->ctx, rec.load_id,
                                             "lvmps_user_plugin_v1", &outsym,
                                             &diag);
                    CHECK(e == LV_OK && outsym != NULL,
                          "wrapper resolve known symbol: %s",
                          lvmps_err_name(e));
                    e = wext->unload_checked(wext->ctx, rec.load_id, NULL,
                                             &diag);
                    check_ext_err(__LINE__, "wrapper unload_checked no guard",
                                  e, &diag, LV_E_NOT_READY,
                                  LV_REASON_NOT_READY, "retire.guard");
                    expect_state(&h, rec.load_id,
                                 (uint32_t)LV_PLUGIN_ACTIVE, __LINE__,
                                 "wrapper NULL guard leaves plugin ACTIVE");
                    tg_init(&g);
                    e = wext->unload_checked(wext->ctx, rec.load_id, &g.ops,
                                             &diag);
                    CHECK(e == LV_OK && g.query_calls == 1u &&
                          g.last_target.load_id == rec.load_id,
                          "wrapper unload_checked with guard: %s",
                          lvmps_err_name(e));
                    CHECK(trace_count("fini") == 1,
                          "wrapper unload ran fini once: %d",
                          trace_count("fini"));
                    expect_state(&h, rec.load_id,
                                 (uint32_t)LV_PLUGIN_UNLOADED, __LINE__,
                                 "wrapper unloaded plugin state");
                }
            }
            e = lvmps_plugin_loader_unload(loader, wrec.load_id, &diag);
            CHECK(e == LV_OK,
                  "unload wrapper after user plugins unloaded: %s",
                  lvmps_err_name(e));
        }
    }
    host_fini(&h);
    (void)unlink(g_trace);
}

/* ------------------------------------------------ concurrent resolve/unload */

typedef struct race_arg {
    thost *h;
    uint64_t load_id;
    atomic_int stop;
    atomic_int ran;
    uint32_t iters;
    uint32_t ok_resolve;
    uint32_t stale_resolve;
    uint32_t bad_resolve;
    uint32_t ok_hook;
    uint32_t stale_hook;
    uint32_t bad_hook;
} race_arg;

static void *race_worker(void *p)
{
    race_arg *a = (race_arg *)p;
    lv_diag diag;
    struct timespec pause;

    pause.tv_sec = 0;
    pause.tv_nsec = 100000L;
    while (!atomic_load_explicit(&a->stop, memory_order_acquire)) {
        void *sym = NULL;
        const void *ops = NULL;
        lv_err e;

        lvmps_diag_clear(&diag);
        e = a->h->ext->resolve_symbol(a->h->ext->ctx, a->load_id,
                                      "lvmps_user_plugin_v1", &sym, &diag);
        if (e == LV_OK && sym != NULL) {
            a->ok_resolve += 1u;
        } else if (e == LV_E_STALE_HANDLE || e == LV_E_NOT_READY) {
            a->stale_resolve += 1u;
        } else {
            a->bad_resolve += 1u;
        }
        lvmps_diag_clear(&diag);
        e = a->h->ext->get_hook_ops(a->h->ext->ctx, a->load_id,
                                    (uint32_t)LV_PLUGIN_HOOK_CHECKER, &ops,
                                    &diag);
        if (e == LV_OK && ops != NULL) {
            a->ok_hook += 1u;
        } else if (e == LV_E_STALE_HANDLE || e == LV_E_NOT_READY) {
            a->stale_hook += 1u;
        } else {
            a->bad_hook += 1u;
        }
        a->iters += 1u;
        atomic_store_explicit(&a->ran, 1, memory_order_release);
        if ((a->iters & 0x3Fu) == 0u) {
            (void)nanosleep(&pause, NULL);
        }
    }
    return NULL;
}

static void test_concurrent_resolve_unload(void)
{
    thost h;
    lv_user_plugin_record rec;
    tguard g;
    race_arg a;
    pthread_t th;
    lv_diag diag;
    lv_err e;
    int unloaded = 0;
    lv_err last_err = LV_OK;
    uint32_t attempts = 0u;

    CHECK(host_init(&h, 1) == 0, "host init");
    knobs_reset();
    trace_reset();
    lvmps_diag_clear(&diag);
    e = load_named(&h, "user_plugin_checker_demo.so", "example.user.checker",
                   1u, &rec, &diag);
    CHECK(e == LV_OK, "load checker demo for race: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        host_fini(&h);
        return;
    }
    tg_init(&g);
    memset(&a, 0, sizeof(a));
    a.h = &h;
    a.load_id = rec.load_id;
    atomic_init(&a.stop, 0);
    atomic_init(&a.ran, 0);
    CHECK(pthread_create(&th, NULL, race_worker, &a) == 0, "race worker start");
    {
        uint32_t wait;

        /* Let the worker perform lookups before the unload race starts. */
        for (wait = 0u; wait < 1000u; ++wait) {
            struct timespec ws;

            if (atomic_load_explicit(&a.ran, memory_order_acquire) != 0) {
                break;
            }
            ws.tv_sec = 0;
            ws.tv_nsec = 1000000L;
            (void)nanosleep(&ws, NULL);
        }
    }
    while (attempts < 20000u && !unloaded) {
        lv_diag d2;

        lvmps_diag_clear(&d2);
        e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &d2);
        if (e == LV_OK) {
            unloaded = 1;
            break;
        }
        if (e == LV_E_DRAINING || e == LV_E_NOT_READY) {
            struct timespec ts;

            attempts += 1u;
            ts.tv_sec = 0;
            ts.tv_nsec = 200000L;
            (void)nanosleep(&ts, NULL);
            continue;
        }
        last_err = e;
        break;
    }
    atomic_store_explicit(&a.stop, 1, memory_order_release);
    CHECK(pthread_join(th, NULL) == 0, "race worker joined");
    if (!unloaded) {
        lvmps_diag_clear(&diag);
        e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
        unloaded = (e == LV_OK);
    }
    CHECK(unloaded, "concurrent unload eventually succeeds (last_err=%s)",
          lvmps_err_name(last_err));
    CHECK(a.bad_resolve == 0u && a.bad_hook == 0u,
          "concurrent lookups used only closed outcomes: bad_resolve=%u "
          "bad_hook=%u",
          a.bad_resolve, a.bad_hook);
    CHECK(a.iters > 0u,
          "worker performed lookups: iters=%u ok_resolve=%u stale_resolve=%u "
          "ok_hook=%u stale_hook=%u",
          a.iters, a.ok_resolve, a.stale_resolve, a.ok_hook, a.stale_hook);
    expect_state(&h, rec.load_id, (uint32_t)LV_PLUGIN_UNLOADED, __LINE__,
                 "plugin UNLOADED after racing unload");
    {
        void *sym = (void *)0x1;

        e = h.ext->resolve_symbol(h.ext->ctx, rec.load_id,
                                  "lvmps_user_plugin_v1", &sym, &diag);
        check_ext_err(__LINE__, "resolve after racing unload", e, &diag,
                      LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                      "retire.load");
        CHECK(sym == NULL, "out cleared after racing unload");
    }
    host_fini(&h);
    (void)unlink(g_trace);
}

int main(void)
{
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m3-ext-%ld-trace.txt",
                   (long)getpid());
    (void)unlink(g_trace);

    test_service_and_multi_instance();
    test_hooks_examples();
    test_hooks_fixture();
    test_inactive_records();
    test_unload_checked();
    test_resolve_symbol();
    test_wrapper_export();
    test_concurrent_resolve_unload();

    (void)unlink(g_trace);
    fixture_cleanup();
    (void)printf("m3_protocol_ext_test: checks=%d failed=%d\n", g_checks,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}




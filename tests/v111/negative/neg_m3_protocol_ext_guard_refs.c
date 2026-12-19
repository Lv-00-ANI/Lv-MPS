/* LVMPS-NEG: reason=E_DRAINING exit=1 side_effect=0 */
/* M3.A2 negative: unload_checked with live guard holds/refs (query returns
 * live_holds=1, live_refs=2) rejects with LV_E_DRAINING / LV_REASON_NOT_READY
 * / "retire.refs"; the plugin stays ACTIVE and fini is not invoked. */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/plugin/plugin.h>

#include "kernel/protocol/meta_loader.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define N_ARENA_BYTES (1u * 1024u * 1024u)

static int g_fail = 0;

static void req(int cond, int line, const char *what)
{
    if (cond == 0) {
        g_fail = 1;
        (void)fprintf(stderr, "NEG-FAIL %s:%d: %s\n", __FILE__, line, what);
    }
}

#define REQ(cond, what) req((cond) != 0, __LINE__, what)

typedef struct nhost {
    void *mem;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_kernel_plugin_env env;
    void *meta;
    const lv_meta_loader_ops *ops;
    const lv_meta_loader_ext_ops *ext;
} nhost;

static int host_init(nhost *h)
{
    lv_cell_core_config ccfg;
    lv_err e;

    memset(h, 0, sizeof(*h));
    h->mem = aligned_alloc(64u, N_ARENA_BYTES);
    if (h->mem == NULL) {
        return -1;
    }
    if (lvmps_arena_create(h->mem, N_ARENA_BYTES, &h->arena) != LV_OK) {
        return -1;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = h->arena;
    ccfg.realm = 0x4D334552ull;
    ccfg.max_cells = 16u;
    if (lvmps_cell_core_create(&ccfg, &h->cells) != LV_OK) {
        return -1;
    }
    memset(&h->env, 0, sizeof(h->env));
    h->env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    h->env.struct_size = (uint32_t)sizeof(h->env);
    h->env.arena = h->arena;
    h->env.cells = h->cells;
    h->env.plugin_id = "kplug.meta_loader";
    h->env.plugin_id_hash =
        lvmps_fnv1a64("kplug.meta_loader", strlen("kplug.meta_loader"));
    h->env.plugin_version = 1u;
    e = lvmps_meta_loader_service_init(&h->env, &h->meta);
    if (e != LV_OK) {
        return -1;
    }
    h->ops = lvmps_meta_loader_service_ops(h->meta);
    h->ext = lvmps_meta_loader_service_ext_ops(h->meta);
    return (h->ops != NULL && h->ext != NULL) ? 0 : -1;
}

static void host_fini(nhost *h)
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

static void demo_path(char *out, size_t cap)
{
    const char *dir = getenv("LVMPS_V111_BUILD_DIR");

    if (dir == NULL || dir[0] == '\0') {
        dir = ".";
    }
    (void)snprintf(out, cap, "%s/examples/user_plugin_demo.so", dir);
}

static lv_err load_demo(nhost *h, lv_user_plugin_record *rec, lv_diag *diag)
{
    lv_user_plugin_load spec;
    char path[512];

    demo_path(path, sizeof(path));
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = path;
    spec.expected_id = "example.user.demo";
    spec.expected_id_hash =
        lvmps_fnv1a64("example.user.demo", strlen("example.user.demo"));
    spec.expected_version = 1u;
    spec.max_inflight = 4u;
    spec.quota_units = 8u;
    memset(rec, 0, sizeof(*rec));
    rec->struct_size = (uint32_t)sizeof(*rec);
    return h->ops->load_user(h->ops->ctx, &spec, rec, diag);
}

static int plugin_state(nhost *h, uint64_t load_id)
{
    lv_user_plugin_record got;
    lv_diag diag;

    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    lvmps_diag_clear(&diag);
    if (h->ops->get_user(h->ops->ctx, load_id, &got, &diag) != LV_OK) {
        return -1;
    }
    return (int)got.state;
}

static char g_trace[256];

static void trace_setup(void)
{
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/neg-m3-ext-%ld.txt",
                   (long)getpid());
    (void)unlink(g_trace);
    (void)setenv("LVMPS_DEMO_TRACE", g_trace, 1);
}

static void trace_cleanup(void)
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

typedef struct nguard {
    lv_retire_guard_ops ops;
    uint32_t query_calls;
    int target_ok;
    lv_err inject_err;
    uint64_t live_holds;
    uint64_t live_refs;
} nguard;

static lv_err ng_query(void *ctx, const lv_retire_target *target,
                       lv_retire_query *out, lv_diag *diag)
{
    nguard *g = (nguard *)ctx;

    g->query_calls += 1u;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (target != NULL && out != NULL &&
        target->struct_size == (uint32_t)sizeof(*target) &&
        target->kind == (uint32_t)LV_RETIRE_TARGET_PLUGIN &&
        target->flags == 0u && target->load_id != 0u &&
        lvmps_cell_id_valid(target->cell) &&
        out->struct_size == (uint32_t)sizeof(*out)) {
        g->target_ok = 1;
    } else {
        g->target_ok = 0;
        if (diag != NULL) {
            diag->status = LV_E_INTERNAL;
            diag->reason = LV_REASON_INTERNAL;
            diag->detail = "neg.guard.bad_target";
        }
        return LV_E_INTERNAL;
    }
    if (g->inject_err != LV_OK) {
        if (diag != NULL) {
            diag->status = g->inject_err;
            diag->reason = LV_REASON_OUT_OF_SCOPE;
            diag->detail = "neg.guard.injected";
        }
        return g->inject_err;
    }
    out->flags = 0u;
    out->live_holds = g->live_holds;
    out->live_refs = g->live_refs;
    out->holders = g->live_holds;
    memset(out->by_kind, 0, sizeof(out->by_kind));
    out->by_kind[LV_RETIRE_TARGET_PLUGIN] = g->live_refs;
    return LV_OK;
}

static void ng_init(nguard *g)
{
    memset(g, 0, sizeof(*g));
    g->ops.api_version = LVMPS_RETIRE_API_VERSION;
    g->ops.struct_size = (uint32_t)sizeof(g->ops);
    g->ops.ctx = g;
    g->ops.query = ng_query;
}

static int ext_err_matches(lv_err got, const lv_diag *diag, lv_err want_err,
                           lv_reason want_reason, const char *want_detail)
{
    return got == want_err && diag->status == want_err &&
           diag->reason == want_reason && diag->detail != NULL &&
           strcmp(diag->detail, want_detail) == 0;
}

int main(void)
{
    nhost h;
    lv_user_plugin_record rec;
    nguard g;
    lv_diag diag;
    lv_err e;

    trace_setup();
    if (host_init(&h) != 0) {
        (void)fprintf(stderr, "NEG-FAIL: host init\n");
        return 3;
    }
    lvmps_diag_clear(&diag);
    e = load_demo(&h, &rec, &diag);
    REQ(e == LV_OK && rec.state == LV_PLUGIN_ACTIVE, "demo plugin loaded ACTIVE");

    ng_init(&g);
    g.live_holds = 1u;
    g.live_refs = 2u;
    lvmps_diag_clear(&diag);
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    REQ(ext_err_matches(e, &diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                        "retire.refs"),
        "live holds -> E_DRAINING/retire.refs");
    REQ(g.query_calls == 1u && g.target_ok == 1,
        "guard queried once with the plugin target");
    REQ(plugin_state(&h, rec.load_id) == (int)LV_PLUGIN_ACTIVE,
        "plugin remains ACTIVE while holds are live");
    REQ(trace_count("fini") == 0, "held unload does not run fini");

    g.live_holds = 0u;
    g.live_refs = 0u;
    lvmps_diag_clear(&diag);
    e = h.ext->unload_checked(h.ext->ctx, rec.load_id, &g.ops, &diag);
    REQ(e == LV_OK, "cleanup unload after refs drop");
    REQ(trace_count("fini") == 1, "cleanup unload runs fini once");
    host_fini(&h);
    trace_cleanup();
    if (g_fail != 0) {
        return 3;
    }
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0\n");
    return 1;
}

/* M3.A2 meta loader extension <-> real retire guard integration test.
 *
 * Loads the real kplug.lifecycle.so (lvmps_retire_guard_ops_v1) and
 * kplug_meta_loader.so (lvmps_meta_loader_ext_ops_v1) through the kernel plugin
 * loader and drives unload_checked with the real guard instead of an in-test
 * guard:
 *   - a real PLUGIN hold blocks unload_checked with E_DRAINING / retire.refs
 *     and the user plugin stays ACTIVE (no fini);
 *   - release permits the unload (state UNLOADED, fini ran);
 *   - a real AUTH_PROVIDER hold that carries the plugin load_id/cell and a
 *     cell-only PLUGIN hold also block unload_checked through the PLUGIN
 *     guard query;
 *   - both kernel-plugin wrappers unload cleanly afterwards.
 *
 * The in-test guard semantics live in m3_protocol_ext_test.c; this file proves
 * compatibility with the lifecycle lane's real guard implementation.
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
#include <lvmps/plugin/plugin.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef LVMPS_V111_BUILD_DIR
#define LVMPS_V111_BUILD_DIR "."
#endif
#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR LVMPS_V111_BUILD_DIR "/kplug"
#endif

#define RG_ARENA_BYTES (4u * 1024u * 1024u)
#define RG_ISSUANCE_DOMAIN 0x4D334558ull
#define RG_REALM 0x4D334552ull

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

typedef const lv_retire_guard_ops *(*guard_entry_fn)(void);
typedef const lv_meta_loader_ext_ops *(*ext_entry_fn)(void);
typedef const lv_meta_loader_ops *(*meta_entry_fn)(void);

typedef struct rhost {
    void *mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
    uint64_t lifecycle_load;
    uint64_t meta_load;
    const lv_retire_guard_ops *guard;
    const lv_meta_loader_ext_ops *ext;
    const lv_meta_loader_ops *mops;
} rhost;

static void kplug_path(const char *name, char *out, size_t cap)
{
    const char *dir = getenv("LVMPS_V111_KPLUG_DIR");

    if (dir == NULL || dir[0] == '\0') {
        dir = LVMPS_V111_KPLUG_DIR;
    }
    (void)snprintf(out, cap, "%s/%s", dir, name);
}

static void demo_path(char *out, size_t cap)
{
    const char *dir = getenv("LVMPS_V111_BUILD_DIR");

    if (dir == NULL || dir[0] == '\0') {
        dir = LVMPS_V111_BUILD_DIR;
    }
    (void)snprintf(out, cap, "%s/examples/user_plugin_demo.so", dir);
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

static int trace_setup(void)
{
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m3-ext-rg-%ld.txt",
                   (long)getpid());
    (void)unlink(g_trace);
    return setenv("LVMPS_DEMO_TRACE", g_trace, 1) == 0 ? 0 : -1;
}

static lv_err load_kplug(rhost *h, const char *path, uint64_t *out_id,
                         lv_diag *diag)
{
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_err e;

    memset(&spec, 0, sizeof(spec));
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 4u;
    spec.cell_quota_units = 64u;
    memset(&rec, 0, sizeof(rec));
    lvmps_diag_clear(diag);
    e = lvmps_plugin_loader_load(h->loader, path, &spec, &rec, diag);
    if (e == LV_OK) {
        *out_id = rec.load_id;
    }
    return e;
}

static int resolve_ops(rhost *h, uint64_t load_id, const char *symbol,
                       void **out_fn)
{
    void *p = NULL;
    lv_err e = lvmps_plugin_loader_resolve(h->loader, load_id, symbol, &p);

    if (e != LV_OK || p == NULL) {
        return -1;
    }
    *out_fn = p;
    return 0;
}

static lv_err load_demo(rhost *h, lv_user_plugin_record *rec, lv_diag *diag)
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
    return h->mops->load_user(h->mops->ctx, &spec, rec, diag);
}

static int plugin_state(rhost *h, uint64_t load_id)
{
    lv_user_plugin_record got;
    lv_diag diag;

    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    lvmps_diag_clear(&diag);
    if (h->mops->get_user(h->mops->ctx, load_id, &got, &diag) != LV_OK) {
        return -1;
    }
    return (int)got.state;
}

static int host_start(rhost *h)
{
    char lc_path[512];
    char ml_path[512];
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_plugin_loader_config lcfg;
    lv_retire_guard_config rcfg;
    lv_diag diag;
    void *fn = NULL;
    guard_entry_fn guard_entry = NULL;
    ext_entry_fn ext_entry = NULL;
    meta_entry_fn meta_entry = NULL;
    lv_err e;

    memset(h, 0, sizeof(*h));
    h->mem = aligned_alloc(64u, RG_ARENA_BYTES);
    if (h->mem == NULL ||
        lvmps_arena_create(h->mem, RG_ARENA_BYTES, &h->arena) != LV_OK) {
        return -1;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = RG_ISSUANCE_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 128u;
    if (lvmps_handle_table_create(h->arena, &hcfg, &h->handles) != LV_OK) {
        return -1;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = h->arena;
    ccfg.realm = RG_REALM;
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
    gcfg.issuance_domain = RG_ISSUANCE_DOMAIN;
    gcfg.max_hooks = 8u;
    gcfg.max_tickets = 64u;
    if (lvmps_gate_create(&gcfg, &h->gate) != LV_OK) {
        return -1;
    }
    memset(&h->mech, 0, sizeof(h->mech));
    h->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    h->mech.struct_size = (uint32_t)sizeof(h->mech);
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = h->arena;
    lcfg.cells = h->cells;
    lcfg.handles = h->handles;
    lcfg.gate = h->gate;
    lcfg.faults = h->faults;
    lcfg.mechanisms = &h->mech;
    lcfg.issuance_domain = RG_ISSUANCE_DOMAIN;
    lcfg.max_plugins = 8u;
    if (lvmps_plugin_loader_create(&lcfg, &h->loader) != LV_OK) {
        return -1;
    }

    kplug_path("kplug_lifecycle.so", lc_path, sizeof(lc_path));
    kplug_path("kplug_meta_loader.so", ml_path, sizeof(ml_path));
    e = load_kplug(h, lc_path, &h->lifecycle_load, &diag);
    CHECK(e == LV_OK && h->lifecycle_load != 0u,
          "load kplug_lifecycle.so: %s (%s)", lvmps_err_name(e),
          diag.detail != NULL ? diag.detail : "");
    if (e != LV_OK) {
        return -1;
    }
    e = load_kplug(h, ml_path, &h->meta_load, &diag);
    CHECK(e == LV_OK && h->meta_load != 0u, "load kplug_meta_loader.so: %s",
          lvmps_err_name(e));
    if (e != LV_OK) {
        return -1;
    }

    if (resolve_ops(h, h->lifecycle_load, LVMPS_RETIRE_GUARD_OPS_SYMBOL,
                    &fn) != 0) {
        CHECK(0, "resolve %s", LVMPS_RETIRE_GUARD_OPS_SYMBOL);
        return -1;
    }
    memcpy(&guard_entry, &fn, sizeof(guard_entry));
    h->guard = guard_entry();
    CHECK(h->guard != NULL && h->guard->configure != NULL &&
          h->guard->hold != NULL && h->guard->release != NULL &&
          h->guard->query != NULL && h->guard->stats != NULL &&
          h->guard->api_version == LVMPS_RETIRE_API_VERSION &&
          h->guard->struct_size == (uint32_t)sizeof(lv_retire_guard_ops),
          "real guard ops shape");
    if (h->guard == NULL) {
        return -1;
    }
    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.struct_size = (uint32_t)sizeof(rcfg);
    rcfg.arena = h->arena;
    rcfg.cells = h->cells;
    rcfg.max_holds = 32u;
    rcfg.max_holders = 32u;
    lvmps_diag_clear(&diag);
    e = h->guard->configure(h->guard->ctx, &rcfg, &diag);
    CHECK(e == LV_OK, "configure real guard: %s (%s)", lvmps_err_name(e),
          diag.detail != NULL ? diag.detail : "");
    if (e != LV_OK) {
        return -1;
    }

    fn = NULL;
    if (resolve_ops(h, h->meta_load, LVMPS_META_LOADER_EXT_OPS_SYMBOL,
                    &fn) != 0) {
        CHECK(0, "resolve %s", LVMPS_META_LOADER_EXT_OPS_SYMBOL);
        return -1;
    }
    memcpy(&ext_entry, &fn, sizeof(ext_entry));
    h->ext = ext_entry();
    fn = NULL;
    if (resolve_ops(h, h->meta_load, LVMPS_META_LOADER_OPS_SYMBOL,
                    &fn) != 0) {
        CHECK(0, "resolve %s", LVMPS_META_LOADER_OPS_SYMBOL);
        return -1;
    }
    memcpy(&meta_entry, &fn, sizeof(meta_entry));
    h->mops = meta_entry();
    CHECK(h->ext != NULL && h->mops != NULL &&
          h->ext->ctx != NULL && h->ext->ctx == h->mops->ctx,
          "meta ext ops and meta ops share the initialized state");
    return (h->ext != NULL && h->mops != NULL) ? 0 : -1;
}

static void host_stop(rhost *h)
{
    lv_diag diag;

    lvmps_diag_clear(&diag);
    if (h->meta_load != 0u) {
        lv_err e = lvmps_plugin_loader_unload(h->loader, h->meta_load, &diag);

        CHECK(e == LV_OK, "unload kplug_meta_loader.so: %s",
              lvmps_err_name(e));
    }
    lvmps_diag_clear(&diag);
    if (h->lifecycle_load != 0u) {
        lv_err e = lvmps_plugin_loader_unload(h->loader, h->lifecycle_load,
                                              &diag);

        CHECK(e == LV_OK, "unload kplug_lifecycle.so: %s", lvmps_err_name(e));
    }
    if (h->mem != NULL) {
        free(h->mem);
        h->mem = NULL;
    }
}

static lv_err place_hold(rhost *h, lv_cell_id holder, const lv_retire_target *t,
                         uint64_t count, uint64_t *out_id, lv_diag *diag)
{
    lv_retire_hold spec;
    lv_retire_hold out;
    lv_op_id op;
    lv_err e;

    if (lvmps_gate_op_id(h->gate, &op) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.flags = 0u;
    spec.holder = holder;
    spec.op = op;
    spec.target = *t;
    spec.count = count;
    memset(&out, 0, sizeof(out));
    out.struct_size = (uint32_t)sizeof(out);
    lvmps_diag_clear(diag);
    e = h->guard->hold(h->guard->ctx, &spec, &out, diag);
    if (e == LV_OK && out_id != NULL) {
        *out_id = out.hold_id;
    }
    return e;
}

static void make_plugin_target(uint64_t load_id, lv_cell_id cell,
                               lv_retire_target *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->kind = (uint32_t)LV_RETIRE_TARGET_PLUGIN;
    out->flags = 0u;
    out->load_id = load_id;
    out->cell = cell;
}

static void expect_blocked(rhost *h, uint64_t load_id, const char *what)
{
    lv_diag diag;
    lv_err e;

    lvmps_diag_clear(&diag);
    e = h->ext->unload_checked(h->ext->ctx, load_id, h->guard, &diag);
    CHECK(e == LV_E_DRAINING && diag.status == LV_E_DRAINING &&
          diag.reason == LV_REASON_NOT_READY && diag.detail != NULL &&
          strcmp(diag.detail, "retire.refs") == 0,
          "%s blocks unload_checked with E_DRAINING/retire.refs: e=%s "
          "detail=%s",
          what, lvmps_err_name(e),
          diag.detail != NULL ? diag.detail : "(null)");
    CHECK(plugin_state(h, load_id) == (int)LV_PLUGIN_ACTIVE,
          "%s leaves plugin ACTIVE", what);
}

int main(void)
{
    rhost h;
    lv_user_plugin_record rec;
    lv_retire_target target;
    lv_diag diag;
    uint64_t hold_id = 0u;
    lv_err e;
    int fini_before;

    if (trace_setup() != 0) {
        return 1;
    }
    if (host_start(&h) != 0) {
        host_stop(&h);
        (void)unlink(g_trace);
        (void)printf("m3_protocol_ext_real_guard_test: checks=%d failed=%d\n",
                     g_checks, g_fail);
        return 1;
    }
    lvmps_diag_clear(&diag);

    /* 1. Real PLUGIN hold blocks unload_checked; release permits unload. */
    e = load_demo(&h, &rec, &diag);
    CHECK(e == LV_OK && rec.state == LV_PLUGIN_ACTIVE,
          "load demo through wrapper meta ops: %s", lvmps_err_name(e));
    if (e == LV_OK) {
        make_plugin_target(rec.load_id, rec.cell, &target);
        e = place_hold(&h, rec.cell, &target, 2u, &hold_id, &diag);
        CHECK(e == LV_OK && hold_id != 0u, "real guard hold on PLUGIN target: %s",
              lvmps_err_name(e));
        fini_before = trace_count("fini");
        expect_blocked(&h, rec.load_id, "real PLUGIN hold");
        CHECK(trace_count("fini") == fini_before,
              "held unload_checked did not run fini");
        lvmps_diag_clear(&diag);
        e = h.guard->release(h.guard->ctx, hold_id, &diag);
        CHECK(e == LV_OK, "real guard release: %s", lvmps_err_name(e));
        lvmps_diag_clear(&diag);
        e = h.ext->unload_checked(h.ext->ctx, rec.load_id, h.guard, &diag);
        CHECK(e == LV_OK, "unload_checked after real guard release: %s",
              lvmps_err_name(e));
        CHECK(plugin_state(&h, rec.load_id) == (int)LV_PLUGIN_UNLOADED,
              "plugin UNLOADED after release");
        CHECK(trace_count("fini") == fini_before + 1,
              "unload after release ran fini once");
    }

    /* 2. Real AUTH_PROVIDER hold (load_id/cell) and cell-only PLUGIN hold both
     * block through the PLUGIN guard query, matching the guard's documented
     * match-by-load_id-or-cell semantics. */
    e = load_demo(&h, &rec, &diag);
    CHECK(e == LV_OK, "reload demo: %s", lvmps_err_name(e));
    if (e == LV_OK) {
        uint32_t i;

        for (i = 0u; i < 2u; ++i) {
            memset(&target, 0, sizeof(target));
            target.struct_size = (uint32_t)sizeof(target);
            if (i == 0u) {
                const char *pid = "example.ext.auth";

                target.kind = (uint32_t)LV_RETIRE_TARGET_AUTH_PROVIDER;
                target.provider_id = pid;
                target.provider_id_hash =
                    lvmps_fnv1a64(pid, strlen(pid));
                target.provider_version = 1u;
                target.load_id = rec.load_id;
                target.cell = rec.cell;
            } else {
                target.kind = (uint32_t)LV_RETIRE_TARGET_PLUGIN;
                target.load_id = 0u;
                target.cell = rec.cell;
            }
            e = place_hold(&h, rec.cell, &target, 1u, &hold_id, &diag);
            CHECK(e == LV_OK, "place hold %u: %s", i, lvmps_err_name(e));
            expect_blocked(&h, rec.load_id,
                           i == 0u ? "real AUTH_PROVIDER hold"
                                   : "real cell-only PLUGIN hold");
            lvmps_diag_clear(&diag);
            e = h.guard->release(h.guard->ctx, hold_id, &diag);
            CHECK(e == LV_OK, "release hold: %s", lvmps_err_name(e));
        }
        lvmps_diag_clear(&diag);
        e = h.ext->unload_checked(h.ext->ctx, rec.load_id, h.guard, &diag);
        CHECK(e == LV_OK, "unload after provider/cell holds released: %s",
              lvmps_err_name(e));
        CHECK(plugin_state(&h, rec.load_id) == (int)LV_PLUGIN_UNLOADED,
              "plugin UNLOADED after provider/cell holds released");
    }

    host_stop(&h);
    (void)unlink(g_trace);
    (void)printf("m3_protocol_ext_real_guard_test: checks=%d failed=%d\n",
                 g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}

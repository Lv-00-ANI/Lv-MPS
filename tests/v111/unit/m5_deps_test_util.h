/* M5 deps/views implementation-side test utilities (real library, real ABI).
 * Not a test source: auto-discovery only compiles *.c.
 */
#ifndef M5_DEPS_TEST_UTIL_H
#define M5_DEPS_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/views.h>

#include "internal/deps/deps_internal.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR "build/linux/v111/kplug"
#endif
#ifndef LVMPS_V111_FIXTURE_DIR
#define LVMPS_V111_FIXTURE_DIR "build/linux/v111/tests/fixtures"
#endif

#define M5DU_ARENA_BYTES (8u * 1024u * 1024u)
#define M5DU_REALM UINT64_C(0x4D355245414C4D)
#define M5DU_REALM_B UINT64_C(0x4D355245414C4E)
#define M5DU_PROTO_HASH UINT64_C(0x1001)
#define M5DU_PROTO_HASH_B UINT64_C(0x2002)
#define M5DU_PROTO_HASH_C UINT64_C(0x3003)

typedef struct m5_result {
    int passed;
    int failed;
} m5_result;

typedef struct m5_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
    lv_plugin_load_record rec;
    void *svc;
    const lv_deps_ops *ops;
    lv_diag diag;
    int started;
    int via_wrapper;
} m5_env;

static inline void m5_check(m5_result *r, const char *name, int cond,
                            const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m5_check(m5_result *r, const char *name, int cond,
                            const char *fmt, ...)
{
    va_list ap;
    if (cond) {
        r->passed++;
        printf("PASS %s\n", name);
        return;
    }
    r->failed++;
    printf("FAIL %s: ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static inline int m5_finish(const m5_result *r, const char *probe)
{
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

static inline const char *m5_plugin_dir(void)
{
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    return d != NULL && d[0] != '\0' ? d : LVMPS_V111_KPLUG_DIR;
}

static inline const char *m5_fixture_dir(void)
{
    const char *d = getenv("LVMPS_V111_FIXTURE_DIR");
    return d != NULL && d[0] != '\0' ? d : LVMPS_V111_FIXTURE_DIR;
}

static inline const char *m5_detail(const m5_env *e)
{
    return e->diag.detail != NULL ? e->diag.detail : "-";
}

static inline int m5_cell_eq(lv_cell_id a, lv_cell_id b)
{
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static inline lv_err m5_env_alloc(m5_env *e, int need_gate_and_handles)
{
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_err err;
    memset(e, 0, sizeof(*e));
    e->arena_mem = aligned_alloc(64u, M5DU_ARENA_BYTES);
    if (e->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_arena_create(e->arena_mem, M5DU_ARENA_BYTES, &e->arena);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M5DU_REALM;
    ccfg.max_cells = 128u;
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 256u;
    fcfg.reserved = 8u;
    err = lvmps_fault_log_create(e->arena, &fcfg, &e->faults);
    if (err != LV_OK) {
        return err;
    }
    if (need_gate_and_handles != 0) {
        lv_handle_config hcfg;
        lv_gate_config gcfg;
        memset(&hcfg, 0, sizeof(hcfg));
        hcfg.issuance_domain = UINT64_C(0x4D35444F4D41);
        hcfg.boot_generation = lvmps_boot_generation();
        hcfg.pool_epoch = 1u;
        hcfg.capacity = 1024u;
        err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
        if (err != LV_OK) {
            return err;
        }
        memset(&gcfg, 0, sizeof(gcfg));
        gcfg.arena = e->arena;
        gcfg.handles = e->handles;
        gcfg.cells = e->cells;
        gcfg.faults = e->faults;
        gcfg.issuance_domain = UINT64_C(0x4D35444F4D41);
        gcfg.max_hooks = 8u;
        gcfg.max_tickets = 256u;
        gcfg.required_hook_kinds = 0u;
        err = lvmps_gate_create(&gcfg, &e->gate);
        if (err != LV_OK) {
            return err;
        }
        memset(&e->mech, 0, sizeof(e->mech));
        e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
        e->mech.struct_size = (uint32_t)sizeof(e->mech);
    }
    return LV_OK;
}

static inline lv_err m5_start_direct(m5_env *e, uint32_t max_edges,
                                     uint32_t max_providers, uint32_t max_cells)
{
    lv_kernel_plugin_env env;
    lv_deps_config cfg;
    lv_err err;
    err = m5_env_alloc(e, 0);
    if (err != LV_OK) {
        return err;
    }
    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.arena = e->arena;
    env.cells = e->cells;
    env.faults = e->faults;
    env.plugin_id = "kplug.deps";
    env.plugin_id_hash = lvmps_fnv1a64("kplug.deps", strlen("kplug.deps"));
    env.plugin_version = 1u;
    err = lvmps_deps_service_create(&env, &e->svc, &e->ops);
    if (err != LV_OK) {
        return err;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e->arena;
    cfg.cells = e->cells;
    cfg.faults = e->faults;
    cfg.max_edges = max_edges;
    cfg.max_providers = max_providers;
    cfg.max_cells = max_cells;
    lvmps_diag_clear(&e->diag);
    err = e->ops->configure(e->ops->ctx, &cfg, &e->diag);
    if (err != LV_OK) {
        return err;
    }
    e->started = 1;
    return LV_OK;
}

static inline lv_err m5_start_wrapper(m5_env *e)
{
    lv_kernel_plugin_env env;
    lv_plugin_loader_config lcfg;
    lv_plugin_load_spec spec;
    lv_deps_config cfg;
    char path[512];
    void *sym = NULL;
    const lv_deps_ops *(*entry)(void) = NULL;
    lv_err err;
    err = m5_env_alloc(e, 1);
    if (err != LV_OK) {
        return err;
    }
    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.arena = e->arena;
    env.handles = e->handles;
    env.cells = e->cells;
    env.faults = e->faults;
    env.gate = e->gate;
    env.mechanisms = &e->mech;
    env.plugin_id = "kplug.deps";
    env.plugin_id_hash = lvmps_fnv1a64("kplug.deps", strlen("kplug.deps"));
    env.plugin_version = 1u;
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = e->arena;
    lcfg.cells = e->cells;
    lcfg.handles = e->handles;
    lcfg.gate = e->gate;
    lcfg.faults = e->faults;
    lcfg.mechanisms = &e->mech;
    lcfg.issuance_domain = UINT64_C(0x4D354C4F4144);
    lcfg.max_plugins = 8u;
    err = lvmps_plugin_loader_create(&lcfg, &e->loader);
    if (err != LV_OK) {
        return err;
    }
    (void)snprintf(path, sizeof(path), "%s/kplug_deps.so", m5_plugin_dir());
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = "kplug.deps";
    spec.expected_id_hash = lvmps_fnv1a64("kplug.deps", strlen("kplug.deps"));
    spec.expected_version = 1u;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 4u;
    spec.cell_quota_units = 64u;
    memset(&e->rec, 0, sizeof(e->rec));
    lvmps_diag_clear(&e->diag);
    err = lvmps_plugin_loader_load(e->loader, path, &spec, &e->rec,
                                   &e->diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_plugin_loader_resolve(e->loader, e->rec.load_id,
                                      LVMPS_DEPS_OPS_SYMBOL, &sym);
    if (err != LV_OK || sym == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    _Static_assert(sizeof(entry) == sizeof(sym), "pointer size mismatch");
    memcpy(&entry, &sym, sizeof(entry));
    e->ops = entry();
    if (e->ops == NULL) {
        return LV_E_INTERNAL;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e->arena;
    cfg.cells = e->cells;
    cfg.faults = e->faults;
    lvmps_diag_clear(&e->diag);
    err = e->ops->configure(e->ops->ctx, &cfg, &e->diag);
    if (err != LV_OK) {
        return err;
    }
    e->via_wrapper = 1;
    e->started = 1;
    return LV_OK;
}

static inline void m5_stop(m5_env *e)
{
    if (e->started == 0) {
        free(e->arena_mem);
        e->arena_mem = NULL;
        return;
    }
    if (e->via_wrapper != 0) {
        lv_diag d;
        lvmps_diag_clear(&d);
        (void)lvmps_plugin_loader_unload(e->loader, e->rec.load_id, &d);
    } else if (e->svc != NULL) {
        lvmps_deps_service_destroy(e->svc);
        e->svc = NULL;
    }
    e->started = 0;
    free(e->arena_mem);
    e->arena_mem = NULL;
}

static inline lv_err m5_add_cell(m5_env *e, lv_cell_id parent,
                                 lv_cell_id *out)
{
    lv_cell_spec spec;
    lv_cell_id id;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 8u;
    spec.quota_units = 1000u;
    err = lvmps_cell_core_add(e->cells, &spec, &id);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(e->cells, &id, (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &id, (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &id, (uint32_t)LV_CELL_RUNNING);
    }
    if (err == LV_OK && out != NULL) {
        *out = id;
    }
    return err;
}

static inline void m5_fill_edge(lv_dep_edge *e, lv_cell_id consumer,
                                uint64_t realm, const char *key,
                                const char *proto, uint64_t content_hash,
                                uint32_t flags)
{
    memset(e, 0, sizeof(*e));
    e->struct_size = (uint32_t)sizeof(*e);
    e->flags = flags;
    e->consumer = consumer;
    e->role = "client";
    e->realm = realm;
    e->service_key = key;
    e->protocol.protocol_id = proto;
    e->protocol.protocol_version = 1u;
    e->protocol.content_hash = content_hash;
}

static inline lv_err m5_declare(m5_env *e, const lv_dep_edge *edge,
                                lv_dep_edge *out)
{
    lv_diag d;
    lv_dep_edge tmp;
    lv_err err;
    lvmps_diag_clear(&d);
    memset(&tmp, 0, sizeof(tmp));
    tmp.struct_size = (uint32_t)sizeof(tmp);
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    err = e->ops->declare_edge(e->ops->ctx, edge,
                               out != NULL ? out : &tmp, &d);
    e->diag = d;
    return err;
}

static inline lv_err m5_withdraw_edge(m5_env *e, uint64_t edge_id,
                                      uint64_t expected_gen, lv_dep_edge *out,
                                      lv_dep_edge_withdraw *out_req)
{
    lv_dep_edge_withdraw req;
    lv_dep_edge tmp;
    lv_diag d;
    lv_err err;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.edge_id = edge_id;
    req.expected_edge_gen = expected_gen;
    req.reason = LV_REASON_NONE;
    lvmps_diag_clear(&d);
    memset(&tmp, 0, sizeof(tmp));
    tmp.struct_size = (uint32_t)sizeof(tmp);
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    err = e->ops->withdraw_edge(e->ops->ctx, &req,
                                out != NULL ? out : &tmp, &d);
    if (out_req != NULL) {
        *out_req = req;
    }
    e->diag = d;
    return err;
}

static inline void m5_fill_pub(lv_dep_provider_publication *p, uint64_t realm,
                               const char *key, const char *proto,
                               uint64_t content_hash, uint32_t kind,
                               lv_cell_id provider, uint64_t provider_gen)
{
    memset(p, 0, sizeof(*p));
    p->struct_size = (uint32_t)sizeof(*p);
    p->realm = realm;
    p->service_key = key;
    p->protocol.protocol_id = proto;
    p->protocol.protocol_version = 1u;
    p->protocol.content_hash = content_hash;
    p->protocol.interface_hash = 0u;
    p->provider_kind = kind;
    p->provider = provider;
    p->provider_gen = provider_gen;
}

static inline lv_err m5_announce(m5_env *e, const lv_dep_provider_publication *p,
                                 lv_dep_provider_publication *out)
{
    lv_diag d;
    lv_dep_provider_publication tmp;
    lv_err err;
    lvmps_diag_clear(&d);
    memset(&tmp, 0, sizeof(tmp));
    tmp.struct_size = (uint32_t)sizeof(tmp);
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    err = e->ops->announce_provider(e->ops->ctx, p,
                                    out != NULL ? out : &tmp, &d);
    e->diag = d;
    return err;
}

static inline lv_err m5_withdraw_provider(m5_env *e, uint64_t realm,
                                          const char *key, uint64_t exp_gen)
{
    lv_dep_provider_withdraw req;
    lv_diag d;
    lv_err err;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.realm = realm;
    req.service_key = key;
    req.expected_provider_gen = exp_gen;
    lvmps_diag_clear(&d);
    err = e->ops->withdraw_provider(e->ops->ctx, &req, &d);
    e->diag = d;
    return err;
}

static inline lv_err m5_resolve(m5_env *e, const lv_dep_edge *edge,
                                lv_resolution_binding *out)
{
    lv_diag d;
    lv_err err;
    lvmps_diag_clear(&d);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    err = e->ops->resolve_service(e->ops->ctx, edge, out, &d);
    e->diag = d;
    return err;
}

static inline void m5_fill_task_change(lv_dep_change *c, lv_cell_id consumer)
{
    memset(c, 0, sizeof(*c));
    c->struct_size = (uint32_t)sizeof(*c);
    c->kind = (uint32_t)LV_DEP_CHANGE_TASK_PLAN;
    c->consumer = consumer;
}

static inline void m5_fill_provider_change(lv_dep_change *c, uint64_t realm,
                                           const char *key,
                                           lv_cell_id provider,
                                           uint64_t provider_gen)
{
    memset(c, 0, sizeof(*c));
    c->struct_size = (uint32_t)sizeof(*c);
    c->kind = (uint32_t)LV_DEP_CHANGE_PROVIDER;
    c->realm = realm;
    c->service_key = key;
    c->provider = provider;
    c->provider_gen = provider_gen;
}

static inline void m5_fill_proto_change(lv_dep_change *c, uint64_t realm,
                                        const char *proto)
{
    memset(c, 0, sizeof(*c));
    c->struct_size = (uint32_t)sizeof(*c);
    c->kind = (uint32_t)LV_DEP_CHANGE_PROTOCOL_DEFINITION;
    c->realm = realm;
    c->protocol_id = proto;
}

static inline lv_err m5_refresh(m5_env *e, const lv_dep_change *changes,
                                uint32_t count, uint32_t flags,
                                lv_dep_refresh_result *out,
                                lv_cell_id *affected, size_t cap)
{
    lv_dep_refresh_request req;
    lv_diag d;
    lv_err err;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.flags = flags;
    req.changes = changes;
    req.change_count = count;
    lvmps_diag_clear(&d);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    err = e->ops->refresh(e->ops->ctx, &req, out, affected, cap, &d);
    e->diag = d;
    return err;
}

static inline lv_err m5_refresh_all(m5_env *e, lv_dep_refresh_result *out)
{
    return m5_refresh(e, NULL, 0u, (uint32_t)LV_DEP_REFRESH_ALL, out, NULL,
                      0u);
}

static inline lv_err m5_get_view(m5_env *e, lv_cell_id cell,
                                 lv_view_info *out)
{
    lv_diag d;
    lv_err err;
    lvmps_diag_clear(&d);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    err = e->ops->get_view(e->ops->ctx, cell, out, &d);
    e->diag = d;
    return err;
}

static inline lv_err m5_publish(m5_env *e, lv_cell_id cell,
                                uint64_t expected_epoch,
                                uint64_t expected_round,
                                lv_view_publish_result *out)
{
    lv_view_publish_request req;
    lv_diag d;
    lv_err err;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.cell = cell;
    req.expected_epoch = expected_epoch;
    req.expected_round = expected_round;
    lvmps_diag_clear(&d);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    err = e->ops->publish_view(e->ops->ctx, &req, out, &d);
    e->diag = d;
    return err;
}

static inline lv_err m5_release_retiring(m5_env *e, lv_cell_id cell,
                                         uint64_t resolution_id,
                                         uint64_t binding_gen, uint32_t flags)
{
    lv_deps_release_retiring req;
    lv_diag d;
    lv_err err;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.flags = flags;
    req.cell = cell;
    req.resolution_id = resolution_id;
    req.expected_binding_gen = binding_gen;
    lvmps_diag_clear(&d);
    err = e->ops->release_retiring(e->ops->ctx, &req, &d);
    e->diag = d;
    return err;
}

static inline lv_err m5_list_entries(m5_env *e, lv_cell_id cell,
                                     uint32_t kind, lv_view_entry *out,
                                     size_t cap, size_t *count)
{
    lv_diag d;
    lv_err err;
    lvmps_diag_clear(&d);
    err = e->ops->list_view_entries(e->ops->ctx, cell, kind, out, cap, count,
                                    &d);
    e->diag = d;
    return err;
}

static inline void m5_mark_evidence(lv_evidence *ev)
{
    static const uint8_t bytes[4] = {0x4D, 0x35, 0x45, 0x56};
    memset(ev, 0, sizeof(*ev));
    ev->kind = (uint32_t)LV_EVIDENCE_POLICY;
    ev->version = 1u;
    ev->data = bytes;
    ev->len = sizeof(bytes);
    ev->digest = UINT64_C(0x4D3545564944454E);
}

#endif /* M5_DEPS_TEST_UTIL_H */

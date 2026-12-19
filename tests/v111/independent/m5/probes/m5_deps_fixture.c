/* M5 deps fixture implementation. */
#define _POSIX_C_SOURCE 200809L
#include "m5_deps_fixture.h"
#include "m5_model.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef const lv_kernel_plugin_desc *(*m5_kplug_desc_fn)(void);
typedef const lv_deps_ops *(*m5_deps_ops_fn)(void);

int m5_deps_open(m5_deps_fx *fx, uint32_t max_edges, uint32_t max_providers,
                 uint32_t max_cells) {
    const char *path = getenv("M5_DEPS_PLUGIN");
    lv_kernel_plugin_env env;
    m5_kplug_desc_fn desc_fn;
    m5_deps_ops_fn ops_fn;
    lv_deps_config cfg;
    lv_err err;
    if (fx == NULL || path == NULL || path[0] == '\0') {
        return -1;
    }
    memset(fx, 0, sizeof(*fx));
    fx->arena_mem = aligned_alloc(64u, M5_ARENA_BYTES);
    if (fx->arena_mem == NULL) {
        return -1;
    }
    if (lvmps_arena_create(fx->arena_mem, M5_ARENA_BYTES, &fx->arena) != LV_OK) {
        free(fx->arena_mem);
        return -1;
    }
    fx->dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (fx->dl == NULL) {
        return -1;
    }
    *(void **)(&desc_fn) = dlsym(fx->dl, "lvmps_kernel_plugin_v1");
    *(void **)(&ops_fn) = dlsym(fx->dl, "lvmps_deps_ops_v1");
    if (desc_fn == NULL || ops_fn == NULL) {
        return -1;
    }
    fx->desc = desc_fn();
    if (fx->desc == NULL || fx->desc->init == NULL) {
        return -1;
    }
    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.arena = fx->arena;
    env.plugin_id = "kplug.deps";
    env.plugin_id_hash = lvmps_fnv1a64("kplug.deps", strlen("kplug.deps"));
    env.plugin_version = 1u;
    err = fx->desc->init(&env, &fx->instance);
    if (err != LV_OK) {
        return -1;
    }
    fx->ops = ops_fn();
    if (fx->ops == NULL || fx->ops->api_version != LVMPS_DEPS_API_VERSION ||
        fx->ops->struct_size != (uint32_t)sizeof(lv_deps_ops)) {
        return -1;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = fx->arena;
    cfg.max_edges = max_edges;
    cfg.max_providers = max_providers;
    cfg.max_cells = max_cells;
    lvmps_diag_clear(&fx->diag);
    err = fx->ops->configure(fx->ops->ctx, &cfg, &fx->diag);
    if (err != LV_OK) {
        return -1;
    }
    return 0;
}

void m5_deps_close(m5_deps_fx *fx) {
    if (fx == NULL) {
        return;
    }
    if (fx->desc != NULL && fx->instance != NULL && fx->desc->fini != NULL) {
        (void)fx->desc->fini(fx->instance);
    }
    if (fx->dl != NULL) {
        (void)dlclose(fx->dl);
    }
    free(fx->arena_mem);
    memset(fx, 0, sizeof(*fx));
}

lv_err m5_deps_announce(m5_deps_fx *fx, lv_dep_provider_publication *pub,
                        lv_dep_provider_publication *out) {
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&fx->diag);
    return fx->ops->announce_provider(fx->ops->ctx, pub, out, &fx->diag);
}

lv_err m5_deps_announce_direct(m5_deps_fx *fx, uint64_t realm,
                               const char *key, const char *proto_id,
                               uint64_t content_hash, lv_cell_id provider,
                               uint64_t provider_gen, uint64_t seq,
                               lv_dep_provider_publication *out) {
    lv_dep_provider_publication pub;
    memset(&pub, 0, sizeof(pub));
    pub.struct_size = (uint32_t)sizeof(pub);
    pub.realm = realm;
    pub.service_key = key;
    pub.protocol = m5_proto(proto_id, 1u, content_hash, 0u);
    pub.provider_kind = (uint32_t)LV_DEP_PROVIDER_DIRECT;
    pub.provider = provider;
    pub.provider_gen = provider_gen;
    pub.op = m5_op(UINT64_C(0x4d355601), seq);
    pub.actor = provider;
    pub.evidence = m5_evidence(LV_EVIDENCE_POLICY, "m5v-announce");
    return m5_deps_announce(fx, &pub, out);
}

lv_err m5_deps_declare(m5_deps_fx *fx, lv_dep_edge *edge, lv_dep_edge *out) {
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    lvmps_diag_clear(&fx->diag);
    return fx->ops->declare_edge(fx->ops->ctx, edge, out, &fx->diag);
}

lv_err m5_deps_refresh_all(m5_deps_fx *fx, lv_dep_refresh_result *out) {
    lv_dep_refresh_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.flags = LV_DEP_REFRESH_ALL;
    req.op = m5_op(UINT64_C(0x4d355602), 1u);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&fx->diag);
    return fx->ops->refresh(fx->ops->ctx, &req, out, NULL, 0u, &fx->diag);
}

lv_err m5_deps_refresh_one(m5_deps_fx *fx, const lv_dep_change *change,
                           uint32_t n, lv_dep_refresh_result *out) {
    lv_dep_refresh_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.changes = change;
    req.change_count = n;
    req.op = m5_op(UINT64_C(0x4d355603), 1u);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&fx->diag);
    return fx->ops->refresh(fx->ops->ctx, &req, out, NULL, 0u, &fx->diag);
}

lv_err m5_deps_publish(m5_deps_fx *fx, lv_cell_id cell, uint64_t epoch,
                       uint64_t round, lv_view_publish_result *out) {
    lv_view_publish_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.cell = cell;
    req.expected_epoch = epoch;
    req.expected_round = round;
    req.op = m5_op(UINT64_C(0x4d355604), 1u);
    req.actor = cell;
    req.evidence = m5_evidence(LV_EVIDENCE_POLICY, "m5v-publish");
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&fx->diag);
    return fx->ops->publish_view(fx->ops->ctx, &req, out, &fx->diag);
}

lv_err m5_deps_get_view(m5_deps_fx *fx, lv_cell_id cell, lv_view_info *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&fx->diag);
    return fx->ops->get_view(fx->ops->ctx, cell, out, &fx->diag);
}

lv_err m5_deps_get_entry(m5_deps_fx *fx, lv_cell_id cell, uint32_t kind,
                         uint64_t edge_id, lv_view_entry *out, bool *found) {
    lv_view_entry arr[64];
    size_t count = 0;
    lv_err err;
    if (found != NULL) {
        *found = false;
    }
    lvmps_diag_clear(&fx->diag);
    err = fx->ops->list_view_entries(fx->ops->ctx, cell, kind, arr, 64u, &count,
                                      &fx->diag);
    if (err != LV_OK) {
        return err;
    }
    for (size_t i = 0; i < count && i < 64u; i++) {
        if (arr[i].resolution.edge_id == edge_id || edge_id == 0u) {
            if (out != NULL) {
                *out = arr[i];
            }
            if (found != NULL) {
                *found = true;
            }
            break;
        }
    }
    return LV_OK;
}

lv_err m5_deps_actual(m5_deps_fx *fx, lv_cell_id provider, uint64_t gen,
                      lv_dep_actual_ref *out, size_t cap, size_t *count) {
    lv_dep_ref_query q;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.provider = provider;
    q.provider_gen = gen;
    lvmps_diag_clear(&fx->diag);
    return fx->ops->actual_refs(fx->ops->ctx, &q, out, cap, count, &fx->diag);
}

/* M5 independent verification fixture: load the real kplug.deps wrapper from
 * the private BUILD and obtain the public lvmps_deps_ops_v1 service. */
#ifndef M5_DEPS_FIXTURE_H
#define M5_DEPS_FIXTURE_H

#include <lvmps/common.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/plugin.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M5_ARENA_BYTES (64u * 1024u * 1024u)
#define M5_REALM_A UINT64_C(101)
#define M5_REALM_B UINT64_C(202)

typedef struct m5_deps_fx {
    uint8_t *arena_mem;
    lv_arena *arena;
    void *dl;
    void *instance;
    const lv_kernel_plugin_desc *desc;
    const lv_deps_ops *ops;
    lv_diag diag;
} m5_deps_fx;

int m5_deps_open(m5_deps_fx *fx, uint32_t max_edges, uint32_t max_providers,
                 uint32_t max_cells);
void m5_deps_close(m5_deps_fx *fx);
lv_err m5_deps_announce(m5_deps_fx *fx, lv_dep_provider_publication *pub,
                        lv_dep_provider_publication *out);
lv_err m5_deps_announce_direct(m5_deps_fx *fx, uint64_t realm,
                               const char *key, const char *proto_id,
                               uint64_t content_hash, lv_cell_id provider,
                               uint64_t provider_gen, uint64_t seq,
                               lv_dep_provider_publication *out);
lv_err m5_deps_declare(m5_deps_fx *fx, lv_dep_edge *edge, lv_dep_edge *out);
lv_err m5_deps_refresh_all(m5_deps_fx *fx, lv_dep_refresh_result *out);
lv_err m5_deps_refresh_one(m5_deps_fx *fx, const lv_dep_change *change,
                           uint32_t n, lv_dep_refresh_result *out);
lv_err m5_deps_publish(m5_deps_fx *fx, lv_cell_id cell, uint64_t epoch,
                       uint64_t round, lv_view_publish_result *out);
lv_err m5_deps_get_view(m5_deps_fx *fx, lv_cell_id cell, lv_view_info *out);
lv_err m5_deps_get_entry(m5_deps_fx *fx, lv_cell_id cell, uint32_t kind,
                         uint64_t edge_id, lv_view_entry *out, bool *found);
lv_err m5_deps_actual(m5_deps_fx *fx, lv_cell_id provider, uint64_t gen,
                      lv_dep_actual_ref *out, size_t cap, size_t *count);

#ifdef __cplusplus
}
#endif

#endif /* M5_DEPS_FIXTURE_H */

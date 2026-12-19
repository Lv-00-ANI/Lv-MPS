/* lv-MPS v1.11 internal: kplug.deps service state and shared helpers.
 *
 * NOT public ABI. Only src/v111/kernel/deps, src/v111/kernel/views and the
 * implementation-side tests include this header. The public contract is
 * include/lvmps/kernel/{deps,views}.h.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_DEPS_H
#define LVMPS_INTERNAL_DEPS_H

#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/views.h>

#include <pthread.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Hard caps independent of the configured limits. */
#define LVMPS_DEPS_MAX_EDGES_CAP 4096u
#define LVMPS_DEPS_MAX_PROVIDERS_CAP 4096u
#define LVMPS_DEPS_MAX_CELLS_CAP 4096u
#define LVMPS_DEPS_MAX_EVIDENCE 512u
#define LVMPS_DEPS_RETIRING_FACTOR 4u
#define LVMPS_DEPS_RETIRING_MIN 64u

/* Evidence copy owned by the service. */
typedef struct deps_evidence {
    uint32_t kind;
    uint32_t version;
    uint8_t data[LVMPS_DEPS_MAX_EVIDENCE];
    size_t len;
    uint64_t digest;
    uint32_t flags;
} deps_evidence;

/* One declared dependency edge D. All returned strings/cap arrays point into
 * this slot; slots are never freed or reused, so copies/bindings stay valid
 * until service destruction. */
typedef struct deps_edge {
    int used;
    lv_dep_edge rec; /* pointers inside point to the inline buffers below */
    char role[LVMPS_DEP_ROLE_MAX + 1];
    char service_key[LVMPS_DEP_SERVICE_KEY_MAX + 1];
    char protocol_id[LVMPS_DEP_PROTOCOL_ID_MAX + 1];
    char req_caps[LVMPS_DEP_CAPABILITY_MAX][LVMPS_DEP_CAPABILITY_NAME_MAX + 1];
    char opt_caps[LVMPS_DEP_CAPABILITY_MAX][LVMPS_DEP_CAPABILITY_NAME_MAX + 1];
    const char *req_ptrs[LVMPS_DEP_CAPABILITY_MAX];
    const char *opt_ptrs[LVMPS_DEP_CAPABILITY_MAX];
    deps_evidence evidence;
    uint64_t last_binding_gen; /* last binding_gen minted for this edge */
} deps_edge;

/* One (realm, service_key) publication slot; keeps tombstones (no current
 * publication) and generation history so old/stale announcements are
 * rejected instead of resurrecting a retired generation. */
typedef struct deps_provider_slot {
    int used;
    int has_current;
    uint64_t realm;
    char service_key[LVMPS_DEP_SERVICE_KEY_MAX + 1];
    char protocol_id[LVMPS_DEP_PROTOCOL_ID_MAX + 1];
    lv_protocol_ref protocol;
    uint32_t provider_kind;
    lv_cell_id provider;
    uint64_t provider_gen;
    uint64_t slot_id;
    uint64_t slot_epoch;
    lv_cell_id backend;
    uint64_t backend_gen;
    uint32_t backend_visible;
    uint32_t flags; /* LV_DEP_PROVIDER_FLAG_* */
    uint32_t cap_count;
    char caps[LVMPS_DEP_CAPABILITY_MAX][LVMPS_DEP_CAPABILITY_NAME_MAX + 1];
    const char *cap_ptrs[LVMPS_DEP_CAPABILITY_MAX];
    uint64_t publication_id;
    lv_op_id op;
    lv_cell_id actor;
    deps_evidence evidence;
    lv_mono_time published_at;
    uint64_t last_provider_gen; /* max provider_gen ever current for this key */
    uint64_t last_backend_gen;  /* max nonzero backend_gen for last provider/gen */
} deps_provider_slot;

/* One resolution placed in a view. res borrows strings/cap arrays from the
 * edge slot (never freed). */
typedef struct deps_entry {
    uint32_t kind;  /* lv_view_kind */
    uint32_t state; /* lv_dep_state */
    uint64_t view_epoch;
    lv_resolution_binding res;
} deps_entry;

/* Per-Cell view V: desired / committed / retiring and epoch. */
typedef struct deps_view {
    int used;
    lv_cell_id cell;
    uint64_t epoch;
    uint64_t desired_round;
    uint64_t committed_round;
    deps_entry *desired;
    uint32_t desired_count;
    deps_entry *committed;
    uint32_t committed_count;
    deps_entry *retiring;
    uint32_t retiring_count;
    uint32_t status;
    uint32_t desired_status;
    uint32_t desired_cycle_len;
    lv_cell_id desired_cycle_cells[LVMPS_VIEW_MAX_CYCLE];
    uint64_t desired_cycle_edge_ids[LVMPS_VIEW_MAX_CYCLE];
    uint32_t committed_cycle_len;
    lv_cell_id committed_cycle_cells[LVMPS_VIEW_MAX_CYCLE];
    uint64_t committed_cycle_edge_ids[LVMPS_VIEW_MAX_CYCLE];
    lv_mono_time published_at;
    lv_mono_time desired_at;
} deps_view;

/* Scratch copies for the pure resolve_service() output (no view/edge slot). */
typedef struct deps_scratch {
    char role[LVMPS_DEP_ROLE_MAX + 1];
    char service_key[LVMPS_DEP_SERVICE_KEY_MAX + 1];
    char protocol_id[LVMPS_DEP_PROTOCOL_ID_MAX + 1];
    char req_caps[LVMPS_DEP_CAPABILITY_MAX][LVMPS_DEP_CAPABILITY_NAME_MAX + 1];
    char opt_caps[LVMPS_DEP_CAPABILITY_MAX][LVMPS_DEP_CAPABILITY_NAME_MAX + 1];
    const char *req_ptrs[LVMPS_DEP_CAPABILITY_MAX];
    const char *opt_ptrs[LVMPS_DEP_CAPABILITY_MAX];
} deps_scratch;

typedef struct lv_deps_service {
    pthread_mutex_t lock;
    int configured;
    uint32_t max_edges;
    uint32_t max_providers;
    uint32_t max_cells;
    uint64_t max_retiring_total;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_fault_log *faults;
    deps_edge *edges;
    deps_provider_slot *providers;
    deps_view *views;
    uint32_t views_used;
    uint64_t next_edge_id;
    uint64_t next_publication_id;
    uint64_t next_resolution_id;
    uint64_t round_counter;
    uint64_t retiring_total;
    deps_scratch scratch;
    lv_deps_stats counters;
    lv_deps_ops ops;
} lv_deps_service;

/* Counter selector for deps_fail(). */
enum deps_counter_kind {
    DEPS_CNT_NONE = 0,
    DEPS_CNT_ARGS = 1,
    DEPS_CNT_CAPACITY = 2,
    DEPS_CNT_STALE_EPOCH = 3,
    DEPS_CNT_STALE_PROVIDER = 4
};

/* Service lifecycle (host library API; kplug_deps.so calls the create/destroy
 * pair through the host symbol table). */
lv_err lvmps_deps_service_create(const lv_kernel_plugin_env *env,
                                 void **out_state,
                                 const lv_deps_ops **out_ops);
void lvmps_deps_service_destroy(void *state);

/* Shared helpers (deps_service.c unless noted). */
lv_err deps_fail(lv_deps_service *st, lv_diag *diag, lv_err err,
                 lv_reason reason, const char *detail, uint32_t counter);
lv_deps_service *deps_service_from_ctx(void *ctx);
int deps_name_valid(const char *s, size_t maxlen);
int deps_evidence_input_ok(const lv_evidence *ev);
void deps_ok(lv_diag *diag);
int deps_cell_known(const lv_deps_service *st, lv_cell_id cell);
int deps_cell_live(const lv_deps_service *st, lv_cell_id cell);
deps_edge *deps_edge_find(lv_deps_service *st, uint64_t edge_id);
deps_provider_slot *deps_provider_find(lv_deps_service *st, uint64_t realm,
                                       const char *service_key);
deps_view *deps_view_find(lv_deps_service *st, lv_cell_id cell);
deps_view *deps_view_alloc(lv_deps_service *st, lv_cell_id cell);
uint32_t deps_view_count(const lv_deps_service *st);
uint32_t deps_declared_count(const lv_deps_service *st, lv_cell_id cell,
                             int required_only);
void deps_view_state_counts(const lv_deps_service *st, const deps_view *v,
                            uint32_t *out_desired_status,
                            uint32_t *out_status);
uint32_t deps_view_status_committed(const lv_deps_service *st,
                                    const deps_view *v, uint32_t declared);
uint32_t deps_view_status_desired(const lv_deps_service *st,
                                  const deps_view *v, uint32_t declared);
int deps_provider_ready(lv_deps_service *st, const deps_provider_slot *pub);
void deps_resolve_one(lv_deps_service *st, const deps_edge *e,
                      lv_resolution_binding *out, lv_mono_time now);
void deps_edge_export(const deps_edge *e, lv_dep_edge *out);
void deps_provider_export(const deps_provider_slot *p,
                          lv_dep_provider_publication *out);
void deps_view_entry_export(const deps_entry *in, lv_view_entry *out);

/* Views translation unit (src/v111/kernel/views/views_store.c). */
lv_err deps_op_get_view(void *ctx, lv_cell_id cell, lv_view_info *out,
                        lv_diag *diag);
lv_err deps_op_list_view_entries(void *ctx, lv_cell_id cell, uint32_t kind,
                                 lv_view_entry *out, size_t cap,
                                 size_t *out_count, lv_diag *diag);
lv_err deps_op_publish_view(void *ctx,
                            const lv_view_publish_request *request,
                            lv_view_publish_result *out, lv_diag *diag);
lv_err deps_op_release_retiring(void *ctx,
                                const lv_deps_release_retiring *request,
                                lv_diag *diag);
lv_err deps_op_actual_refs(void *ctx, const lv_dep_ref_query *query,
                           lv_dep_actual_ref *out, size_t cap,
                           size_t *out_count, lv_diag *diag);

/* Refresh translation unit (src/v111/kernel/deps/deps_refresh.c). */
lv_err deps_op_refresh(void *ctx, const lv_dep_refresh_request *request,
                       lv_dep_refresh_result *out, lv_cell_id *affected,
                       size_t affected_cap, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_DEPS_H */

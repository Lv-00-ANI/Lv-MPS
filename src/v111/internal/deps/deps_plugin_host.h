/* lv-MPS v1.11 internal: user-plugin dependency / service-exposure /
 * cross-domain compensation extension host (plugin/dependencies.h).
 *
 * NOT public ABI. The host resolves the optional lvmps_dependencies_v1
 * extension symbol of an ACTIVE loaded user plugin through an integration
 * supplied resolver callback (the meta loader adapter owns dlopen/ACTIVE
 * state and instance_state), validates it fail-closed, registers a deep copy
 * of declarations/exposures/compensation, maps dependency declarations onto
 * kplug.deps edges for the plugin's Cell (when a deps service is attached)
 * and routes compensation calls on the slow path with bounded retries.
 *
 * Compensating callbacks run outside every host lock. A per-registration
 * busy flag rejects reentrant/concurrent compensation with
 * E_NOT_READY/deps.host.reentrant (fail closed). Missing/failing adapters
 * never yield COMPENSATED/ALREADY_COMPENSATED.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_DEPS_PLUGIN_HOST_H
#define LVMPS_INTERNAL_DEPS_PLUGIN_HOST_H

#include <lvmps/common.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/plugin/dependencies.h>
#include <lvmps/plugin/plugin.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_DEPS_HOST_MAX_EXTENSIONS 64u
#define LVMPS_DEPS_HOST_HARD_EXTENSIONS 256u
#define LVMPS_DEPS_HOST_MAX_DECLS_PER_PLUGIN 32u
#define LVMPS_DEPS_HOST_MAX_EXPOSURES_PER_PLUGIN 32u
#define LVMPS_DEPS_HOST_MAX_RETRIES 16u

#define LVMPS_DEPS_HOST_DETAIL_ARGS "deps.host.args"
#define LVMPS_DEPS_HOST_DETAIL_CONFIG "deps.host.config"
#define LVMPS_DEPS_HOST_DETAIL_CAPACITY "deps.host.capacity"
#define LVMPS_DEPS_HOST_DETAIL_UNAVAILABLE "deps.host.unavailable"
#define LVMPS_DEPS_HOST_DETAIL_RESOLVE "deps.host.resolve"
#define LVMPS_DEPS_HOST_DETAIL_NOT_ACTIVE "deps.host.not_active"
#define LVMPS_DEPS_HOST_DETAIL_EXT_ABI "deps.host.extension_abi"
#define LVMPS_DEPS_HOST_DETAIL_EXT_IDENTITY "deps.host.identity"
#define LVMPS_DEPS_HOST_DETAIL_BOUNDS "deps.host.bounds"
#define LVMPS_DEPS_HOST_DETAIL_COMP_ABI "deps.host.compensation_abi"
#define LVMPS_DEPS_HOST_DETAIL_COMP_UNAVAILABLE "deps.host.compensation_unavailable"
#define LVMPS_DEPS_HOST_DETAIL_COMP_UNVERIFIED "deps.host.compensation_unverified"
#define LVMPS_DEPS_HOST_DETAIL_COMP_EVIDENCE "deps.host.evidence_missing"
#define LVMPS_DEPS_HOST_DETAIL_OUTBOUND_MISSING "deps.host.outbound_missing"
#define LVMPS_DEPS_HOST_DETAIL_REENTRANT "deps.host.reentrant"
#define LVMPS_DEPS_HOST_DETAIL_DUPLICATE "deps.host.duplicate"
#define LVMPS_DEPS_HOST_DETAIL_UNKNOWN "deps.host.unknown"
#define LVMPS_DEPS_HOST_DETAIL_BUSY "deps.host.busy"
#define LVMPS_DEPS_HOST_DETAIL_ROLLBACK "deps.host.rollback_failed"

/* Integration resolver callback (provided by the host wiring / test adapter).
 * Must return the meta-loader record (state must be ACTIVE), the base user
 * plugin descriptor, the optional lvmps_dependencies_v1 descriptor (NULL when
 * the symbol is absent), and the plugin's instance_state for compensation
 * callbacks. E_OUT_OF_SCOPE/LV_REASON_MISSING_COVERAGE from the callback is
 * interpreted as "extension symbol absent" (fail closed: no declarations, no
 * exposures, no compensation). Any other error rejects registration. */
typedef lv_err (*lv_deps_host_resolve_fn)(
    void *ctx, uint64_t load_id, lv_user_plugin_record *out_record,
    const lv_user_plugin_desc **out_base,
    const lv_dependencies_desc **out_ext, void **out_instance_state,
    lv_diag *diag);

typedef struct lv_deps_host_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_deps_host_resolve_fn resolve;
    void *resolve_ctx;
    const lv_deps_ops *deps; /* optional; when set declarations map to edges */
    void *deps_ctx;
    uint32_t max_extensions; /* 0 = LVMPS_DEPS_HOST_MAX_EXTENSIONS */
    uint32_t reserved;
} lv_deps_host_config;

typedef struct lv_deps_host_plugin_info {
    uint64_t load_id;
    lv_cell_id cell;
    char plugin_id[96];
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t dependency_decl_count;
    uint32_t service_exposure_count;
    uint32_t has_compensation;
    uint32_t mapped_edge_count;
    uint32_t flags;
} lv_deps_host_plugin_info;

typedef struct lv_deps_host_stats {
    uint64_t registrations;
    uint64_t registration_rejects;
    uint64_t unregistrations;
    uint64_t declarations_total;
    uint64_t declarations_mapped;
    uint64_t exposures_total;
    uint64_t edge_declare_failures;
    uint64_t rollbacks;
    uint64_t compensation_calls;
    uint64_t compensation_compensated;
    uint64_t compensation_pending;
    uint64_t compensation_refused;
    uint64_t compensation_failed;
    uint64_t compensation_unavailable;
    uint64_t query_calls;
    uint64_t verify_calls;
    uint64_t verify_passed;
    uint64_t reentrant_rejects;
} lv_deps_host_stats;

/* Authoritative slot/handover binding inputs for exposing a claimed service.
 * The host never invents provider_gen: it must be supplied by the
 * slots/handover bridge. */
typedef struct lv_deps_exposure_binding {
    uint32_t struct_size;
    uint32_t flags; /* LV_DEP_PROVIDER_FLAG_* (broker revalidation) */
    uint64_t provider_gen; /* required non-zero */
    uint64_t slot_id;
    uint64_t slot_epoch;
    lv_cell_id backend; /* broker current backend; zero for direct/none */
    uint64_t backend_gen;
    uint32_t backend_visible;
    uint32_t reserved;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    uint32_t reserved2;
    uint32_t reserved3;
} lv_deps_exposure_binding;

typedef struct lv_deps_host lv_deps_host;

lv_err lvmps_deps_host_create(const lv_deps_host_config *cfg,
                              lv_deps_host **out, lv_diag *diag);
void lvmps_deps_host_destroy(lv_deps_host *host);

/* Register the ACTIVE plugin load_id (resolver supplies the extension and
 * instance_state). Declarations are mapped to deps edges for the plugin Cell
 * when a deps service is attached; any failure rolls back mapped edges and
 * registers nothing. Idempotent double registration is rejected. */
lv_err lvmps_deps_host_register(lv_deps_host *host, uint64_t load_id,
                                lv_diag *diag);
/* Withdraw mapped edges and unregister; rejects while compensation runs. */
lv_err lvmps_deps_host_unregister(lv_deps_host *host, uint64_t load_id,
                                  lv_diag *diag);

lv_err lvmps_deps_host_get_plugin(const lv_deps_host *host, uint64_t load_id,
                                  lv_deps_host_plugin_info *out,
                                  lv_diag *diag);
lv_err lvmps_deps_host_list_plugins(const lv_deps_host *host,
                                    lv_deps_host_plugin_info *out,
                                    size_t cap, size_t *out_count,
                                    lv_diag *diag);
lv_err lvmps_deps_host_list_declarations(const lv_deps_host *host,
                                         uint64_t load_id,
                                         lv_dep_plugin_decl *out, size_t cap,
                                         size_t *out_count, lv_diag *diag);
lv_err lvmps_deps_host_list_exposures(const lv_deps_host *host,
                                      uint64_t load_id,
                                      lv_service_exposure *out, size_t cap,
                                      size_t *out_count, lv_diag *diag);
/* Build a provider publication input from a claimed exposure and authoritative
 * binding inputs; caller passes the result to deps->announce_provider(). */
lv_err lvmps_deps_host_exposure_publication(
    const lv_deps_host *host, uint64_t load_id, uint32_t exposure_index,
    const lv_deps_exposure_binding *binding,
    lv_dep_provider_publication *out, lv_diag *diag);

/* Slow-path compensation adapter routing (plugin/dependencies.h). Callbacks
 * run outside host locks. Missing adapter -> E_NOT_READY and UNKNOWN/PENDING
 * result; reentrant/concurrent call -> E_NOT_READY/deps.host.reentrant. A
 * determined outcome (COMPENSATED/ALREADY_COMPENSATED/REFUSED/FAILED/PENDING)
 * returns LV_OK; non-OK callback statuses and unverified results fail closed
 * and never report compensated. */
lv_err lvmps_deps_host_compensate(lv_deps_host *host, uint64_t load_id,
                                  const lv_compensation_request *request,
                                  lv_compensation_result *out,
                                  lv_diag *diag);
lv_err lvmps_deps_host_query_compensation(
    lv_deps_host *host, uint64_t load_id,
    const lv_compensation_request *request,
    lv_compensation_query_result *out, lv_diag *diag);
lv_err lvmps_deps_host_verify_compensation(
    lv_deps_host *host, uint64_t load_id,
    const lv_compensation_request *request,
    lv_compensation_verify_result *out, lv_diag *diag);
lv_err lvmps_deps_host_stats(const lv_deps_host *host,
                             lv_deps_host_stats *out, lv_diag *diag);

/* Meta-loader-backed resolver helper: resolves lvmps_user_plugin_v1 and the
 * optional lvmps_dependencies_v1 from an ACTIVE load_id via
 * lv_meta_loader_ext_ops.resolve_symbol, and fills the record via
 * lv_meta_loader_ops.get_user. instance_state must be supplied through the
 * optional get_instance_state callback (the meta loader currently has no
 * public accessor; pass NULL when callbacks do not need state). */
typedef lv_err (*lv_deps_host_state_fn)(void *ctx, uint64_t load_id,
                                        void **out_state);
typedef struct lv_deps_meta_resolver {
    const lv_meta_loader_ops *ops;
    const lv_meta_loader_ext_ops *ext;
    lv_deps_host_state_fn get_instance_state;
    void *state_ctx;
} lv_deps_meta_resolver;

lv_err lvmps_deps_host_meta_resolver(
    void *ctx, uint64_t load_id, lv_user_plugin_record *out_record,
    const lv_user_plugin_desc **out_base,
    const lv_dependencies_desc **out_ext, void **out_instance_state,
    lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_DEPS_PLUGIN_HOST_H */

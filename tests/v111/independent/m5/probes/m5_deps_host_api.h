/* M5 verification local declaration of the non-public deps extension host
 * integration surface (exported symbols of liblvmps_v111.a). The public
 * headers do not declare the host entry points; only the plugin ABI in
 * lvmps/plugin/dependencies.h is public. Signatures are recorded here so the
 * probe never includes implementation internal headers; see O3/dependency-registry. */
#ifndef M5_DEPS_HOST_API_H
#define M5_DEPS_HOST_API_H

#include <lvmps/common.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/dependencies.h>
#include <lvmps/plugin/plugin.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef lv_err (*lv_deps_host_resolve_fn)(
    void *ctx, uint64_t load_id, lv_user_plugin_record *out_record,
    const lv_user_plugin_desc **out_base,
    const lv_dependencies_desc **out_ext, void **out_instance_state,
    lv_diag *diag);

typedef struct lv_deps_host_config {
    uint32_t struct_size;
    uint32_t flags;
    lv_deps_host_resolve_fn resolve;
    void *resolve_ctx;
    const lv_deps_ops *deps;
    void *deps_ctx;
    uint32_t max_extensions;
    uint32_t reserved;
} lv_deps_host_config;

typedef struct lv_deps_host lv_deps_host;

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

typedef struct lv_deps_exposure_binding {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t provider_gen;
    uint64_t slot_id;
    uint64_t slot_epoch;
    lv_cell_id backend;
    uint64_t backend_gen;
    uint32_t backend_visible;
    uint32_t reserved;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    uint32_t reserved2;
    uint32_t reserved3;
} lv_deps_exposure_binding;

lv_err lvmps_deps_host_create(const lv_deps_host_config *cfg,
                              lv_deps_host **out, lv_diag *diag);
void lvmps_deps_host_destroy(lv_deps_host *host);
lv_err lvmps_deps_host_register(lv_deps_host *host, uint64_t load_id,
                                lv_diag *diag);
lv_err lvmps_deps_host_unregister(lv_deps_host *host, uint64_t load_id,
                                  lv_diag *diag);
lv_err lvmps_deps_host_get_plugin(const lv_deps_host *host, uint64_t load_id,
                                  lv_deps_host_plugin_info *out,
                                  lv_diag *diag);
lv_err lvmps_deps_host_list_plugins(const lv_deps_host *host,
                                    lv_deps_host_plugin_info *out,
                                    size_t cap, size_t *out_count,
                                    lv_diag *diag);
lv_err lvmps_deps_host_exposure_publication(
    const lv_deps_host *host, uint64_t load_id, uint32_t exposure_index,
    const lv_deps_exposure_binding *binding,
    lv_dep_provider_publication *out, lv_diag *diag);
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

#ifdef __cplusplus
}
#endif

#endif /* M5_DEPS_HOST_API_H */

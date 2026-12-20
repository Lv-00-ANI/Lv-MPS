/* lv-MPS v1.11 internal: host accessors for kernel plugin wrappers that export
 * a service ops symbol of the same name (M10 C6 / WP-07). NOT a public ABI.
 *
 * The service implementations export their ops tables through the canonical
 * symbols (e.g. lvmps_effect_ops_v1). A kernel plugin wrapper .so must export
 * the same canonical symbol, so its init cannot call that symbol without
 * relying on executable symbol interposition. The host library therefore
 * provides distinctly named accessors below; wrapper init resolves them from
 * the host executable (whole-archive + -rdynamic) and publishes the returned
 * table through its own canonical symbol. The service implementation remains
 * the single authority; no wrapper owns or duplicates service state.
 */
#ifndef LVMPS_INTERNAL_INITIAL_HOST_OPS_H
#define LVMPS_INTERNAL_INITIAL_HOST_OPS_H

#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/outbox.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/revocation.h>
#include <lvmps/kernel/store.h>

#ifdef __cplusplus
extern "C" {
#endif

const lv_effect_ops *lvmps_initial_host_effect_ops(void);
const lv_revocation_ops *lvmps_initial_host_revocation_ops(void);
const lv_outbox_ops *lvmps_initial_host_outbox_ops(void);
const lv_faults_ops *lvmps_initial_host_faults_ops(void);
const lv_store_ops *lvmps_initial_host_store_ops(void);
const lv_recovery_ops *lvmps_initial_host_recovery_ops(void);
const lv_artifact_ops *lvmps_initial_host_artifact_ops(void);
const lv_bridge_ops *lvmps_initial_host_bridge_python_ops(void);
const lv_bridge_ops *lvmps_initial_host_bridge_c_ops(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_INITIAL_HOST_OPS_H */

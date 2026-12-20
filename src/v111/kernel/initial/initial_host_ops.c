/* lv-MPS v1.11: host-side ops accessors for kernel plugin wrappers whose
 * exported canonical ops symbol collides with the host service accessor
 * (M10 C6 / WP-07). The host implementation stays the single authority for
 * every ops table; wrappers publish the returned pointer under their canonical
 * symbol and own no service state beyond that borrowed pointer.
 */
#include "internal/initial/initial_host_ops.h"

#include <lvmps/bridge.h>

/* Canonical host accessors (library symbols). They are intentionally not all
 * declared in public headers; each definition is in the corresponding kernel
 * service source. */
const lv_effect_ops *lvmps_effect_ops_v1(void);
const lv_revocation_ops *lvmps_revocation_ops_v1(void);
const lv_outbox_ops *lvmps_outbox_ops_v1(void);
const lv_faults_ops *lvmps_faults_ops_v1(void);
const lv_store_ops *lvmps_store_ops_v1(void);
const lv_recovery_ops *lvmps_recovery_ops_v1(void);
const lv_artifact_ops *lvmps_artifact_ops_v1(void);
const lv_bridge_ops *lvmps_bridge_v1(void);
const lv_bridge_ops *lvmps_bridge_c_identity_v1(void);

const lv_effect_ops *lvmps_initial_host_effect_ops(void)
{
    return lvmps_effect_ops_v1();
}

const lv_revocation_ops *lvmps_initial_host_revocation_ops(void)
{
    return lvmps_revocation_ops_v1();
}

const lv_outbox_ops *lvmps_initial_host_outbox_ops(void)
{
    return lvmps_outbox_ops_v1();
}

const lv_faults_ops *lvmps_initial_host_faults_ops(void)
{
    return lvmps_faults_ops_v1();
}

const lv_store_ops *lvmps_initial_host_store_ops(void)
{
    return lvmps_store_ops_v1();
}

const lv_recovery_ops *lvmps_initial_host_recovery_ops(void)
{
    return lvmps_recovery_ops_v1();
}

const lv_artifact_ops *lvmps_initial_host_artifact_ops(void)
{
    return lvmps_artifact_ops_v1();
}

const lv_bridge_ops *lvmps_initial_host_bridge_python_ops(void)
{
    return lvmps_bridge_v1();
}

const lv_bridge_ops *lvmps_initial_host_bridge_c_ops(void)
{
    return lvmps_bridge_c_identity_v1();
}

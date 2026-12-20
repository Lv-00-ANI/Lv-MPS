/* lv-MPS v1.11 internal: kplug.resource (ownership) host helpers.
 *
 * NOT a public include/lvmps ABI. Shared by the host ownership implementation
 * (src/v111/kernel/ownership/) and the kplug.resource wrapper
 * (src/v111/plugins/initial/kplug_resource.c). The wrapper is built as a
 * standalone .so and resolves these host-exported helpers from the host
 * executable at dlopen time (whole-archive + -rdynamic), following the
 * kplug.type_system / kplug.lifecycle wrapper pattern.
 */
#ifndef LVMPS_INTERNAL_OWNERSHIP_H
#define LVMPS_INTERNAL_OWNERSHIP_H

#include <lvmps/common.h>
#include <lvmps/kernel/ownership.h>
#include <lvmps/kernel/plugin.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_OWNERSHIP_PLUGIN_ID "kplug.resource"
#define LVMPS_OWNERSHIP_PLUGIN_ID_HASH UINT64_C(0x1ea651551f59ba70)
#define LVMPS_OWNERSHIP_PLUGIN_VERSION 1u
#define LVMPS_OWNERSHIP_PLUGIN_BUILD_ID "lvmps-m10-ownership-v1"

/* Kernel integration identities allowed to register obligations and resolve
 * them on behalf of the current owner (kernel effect/outbox/recovery
 * integration acting for the holding relation). These are the FNV-1a 64
 * hashes of the kernel component ids; no user-supplied string reaches this
 * comparison. */
#define LVMPS_OWNERSHIP_INTEGRATION_EFFECTS_HASH UINT64_C(0xc338ce8380cc71d2)
#define LVMPS_OWNERSHIP_INTEGRATION_OUTBOX_HASH UINT64_C(0xad33a15bf42c50d9)
#define LVMPS_OWNERSHIP_INTEGRATION_RECOVERY_HASH UINT64_C(0xd897d09f27e1e1e3)

/* Plugin lifecycle for kplug.resource. init validates the kernel plugin
 * environment (gate, cells, faults and arena required; missing -> NOT_READY),
 * allocates one wrapper instance and returns its lv_ownership_ops table.
 * open() creates/destroys independent ownership service instances carrying
 * the caller's ownership configuration (arena/cells/gate/faults/types/store/
 * clock), so one wrapper mapping may open several services. fini destroys
 * the instance and its ops table. */
lv_err lvmps_ownership_plugin_init(const lv_kernel_plugin_env *env,
                                   void **out_state,
                                   const lv_ownership_ops **out_ops);
lv_err lvmps_ownership_plugin_fini(void *state);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_OWNERSHIP_H */

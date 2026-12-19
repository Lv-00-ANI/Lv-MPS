/* lv-MPS v1.11 internal header: lifecycle and retire-guard kernel services (M3).
 *
 * NOT a public include/lvmps ABI. Shared by the host lifecycle implementation
 * (src/v111/kernel/lifecycle/) and the initial-material plugin wrapper
 * (src/v111/plugins/initial/kplug_lifecycle.c). The wrapper is a standalone
 * .so that resolves these host-exported symbols from the host executable at
 * dlopen time; it carries no service state of its own besides the two service
 * instances it creates in init and destroys in fini.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_LIFECYCLE_H
#define LVMPS_INTERNAL_LIFECYCLE_H

#include <lvmps/common.h>
#include <lvmps/kernel/lifecycle.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_LIFECYCLE_PLUGIN_ID "kplug.lifecycle"
#define LVMPS_LIFECYCLE_PLUGIN_ID_HASH UINT64_C(0x8374db0acf433358)
#define LVMPS_LIFECYCLE_PLUGIN_VERSION 1u
#define LVMPS_LIFECYCLE_PLUGIN_BUILD_ID "lvmps-m3-lifecycle-v1"

/* Create an independent lifecycle service instance from the kernel plugin
 * environment. Requires env->cells and env->gate (the service cannot close
 * admission or inspect the Cell registry without them); env->arena/faults are
 * remembered as defaults for configure(). The returned ops are not configured:
 * configure() must succeed before any other lifecycle operation. */
lv_err lvmps_lifecycle_service_create(const lv_kernel_plugin_env *env,
                                      void **out_state,
                                      const lv_lifecycle_ops **out_ops);

/* Destroy a lifecycle service instance. Caller must have drained/destroyed
 * dependent Cells; this only releases service-owned memory. Returns
 * LV_E_INTERNAL for NULL or unknown state. */
lv_err lvmps_lifecycle_service_destroy(void *state);

/* Create an independent retire-guard service instance from the kernel plugin
 * environment. Requires env->cells (hold() validates the holder Cell). The
 * returned ops are not configured: configure() must succeed first. */
lv_err lvmps_retire_guard_service_create(const lv_kernel_plugin_env *env,
                                         void **out_state,
                                         const lv_retire_guard_ops **out_ops);

lv_err lvmps_retire_guard_service_destroy(void *state);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_LIFECYCLE_H */

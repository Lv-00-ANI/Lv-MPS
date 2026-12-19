/* lv-MPS v1.11 internal interface: minimal meta loader service (M1).
 *
 * NOT public ABI. Host implementation lives in
 * src/v111/kernel/protocol/meta_loader.c and is compiled into
 * liblvmps_v111.a. The initial-material wrapper
 * src/v111/plugins/initial/kplug_meta_loader.c is a standalone .so built
 * without the host library; it exports the kernel plugin entry and the
 * service symbol lvmps_meta_loader_ops_v1() and calls the host-exported
 * functions declared here (resolved through the host's -rdynamic symbol
 * table). Unit tests may call the service entry directly to exercise the
 * loader without the initial-material group.
 *
 * Plugin identity: kplug.meta_loader, version 1, kind GENERIC, no
 * dependencies. Multiple loader states may coexist in one host process (e.g.
 * two trusted initial-material sets); every state owns its record table, lock
 * and user-plugin lifetime. The wrapper keeps one state per loaded .so copy.
 *
 * Service lifecycle:
 *   init(env, &state)  builds loader state on env->arena; env->cells is
 *                      required, env->faults is used only to report boundary
 *                      bypass attempts (NULL = such reports are skipped).
 *   ops(state)         returns the static lv_meta_loader_ops for the state.
 *   ext_ops(state)     returns the optional lv_meta_loader_ext_ops extension
 *                      (kernel/retire.h: get_hook_ops, unload_checked,
 *                      resolve_symbol) bound to the state; never NULL, and
 *                      with state == NULL or an invalid/finished state every
 *                      extension operation fails closed with LV_E_INTERNAL.
 *                      The initial-material wrapper exports it as
 *                      lvmps_meta_loader_ext_ops_v1.
 *   fini(state)        succeeds only when no user plugin is still ACTIVE,
 *                      LOADING, UNLOADING or awaiting cleanup (FINI_FAILED);
 *                      else LV_E_DRAINING and the state stays valid/retryable.
 *                      It never unloads user plugins on its own: unloading is
 *                      an explicit, observed action; a group unload with live
 *                      user plugins fails honestly instead of orphaning them.
 */
#ifndef LVMPS_INTERNAL_META_LOADER_H
#define LVMPS_INTERNAL_META_LOADER_H

#include <lvmps/common.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize the loader state from the kernel plugin environment. Exported
 * from the host library for kplug_meta_loader.so. */
lv_err lvmps_meta_loader_service_init(const lv_kernel_plugin_env *env,
                                      void **out_state);

/* Tear down the loader state. Fails with LV_E_DRAINING if any user plugin is
 * still active or pending cleanup; the caller may retry after unloading. */
lv_err lvmps_meta_loader_service_fini(void *state);

/* Return the service ops bound to state (ctx == state). Never NULL; with
 * state == NULL the ops exist but every operation fails closed with
 * LV_E_INTERNAL. */
const lv_meta_loader_ops *lvmps_meta_loader_service_ops(void *state);

/* Return the optional meta loader extension ops bound to state (ctx == state;
 * see kernel/retire.h). Never NULL; with state == NULL or an invalid/finished
 * state the ops exist but every operation fails closed with LV_E_INTERNAL.
 * Exported from the host library for kplug_meta_loader.so, which exposes it
 * as lvmps_meta_loader_ext_ops_v1. */
const lv_meta_loader_ext_ops *
lvmps_meta_loader_service_ext_ops(void *state);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_META_LOADER_H */

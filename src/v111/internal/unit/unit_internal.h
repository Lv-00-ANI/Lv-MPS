/* lv-MPS v1.11 internal header: unit structure analysis service (M3.2, MPS-21).
 *
 * Host-side implementation API for include/lvmps/kernel/unit.h. The optional
 * extension symbol lvmps_unit_ops_v1 is exported by the kplug.meta_loader
 * wrapper (src/v111/plugins/initial/kplug_meta_loader.c), which creates one
 * independent host-side service instance through lvmps_unit_service_create()
 * and destroys it through lvmps_unit_service_destroy().
 *
 * Per-instance state is heap-allocated by create() (calloc) and is NOT placed
 * in the kernel plugin environment arena; the wrapper owns the lifetime and
 * must not call ops after destroy(). Returned records/rows point into
 * state-owned storage and are valid until destroy(); callers must not use them
 * concurrently with destroy(). Multiple instances in one process share no
 * registry, statistics or lock state.
 *
 * The service is an optional structural analysis extension: it adds no fixed
 * point, no handle/Cell, no gate hook and no fault facts. configure() must
 * succeed exactly once before any other operation (unconfigured and repeated
 * configure return LV_E_NOT_READY with detail "unit.internal").
 *
 * Internal header only: never included by public headers or user plugins.
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_UNIT_H
#define LVMPS_INTERNAL_UNIT_H

#include <lvmps/common.h>
#include <lvmps/kernel/unit.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Create an independent unit structure analysis service instance.
 *
 * On success stores the heap-allocated state in *out_state and the borrowed
 * ops table (ops->ctx == state) in *out_ops. The state starts unconfigured:
 * the caller must invoke ops->configure() with an lv_unit_config carrying a
 * non-NULL arena before using any other operation. Returns LV_E_INTERNAL for
 * NULL out pointers and LV_E_ARENA_FULL when the state allocation fails; on
 * failure both outputs are set to NULL and no state is retained. */
lv_err lvmps_unit_service_create(void **out_state,
                                 const lv_unit_ops **out_ops);

/* Destroy an instance created by lvmps_unit_service_create(). NULL is
 * ignored. The caller must ensure no operation is in flight on the instance
 * while destroying it, must not call destroy twice for the same state, and
 * must not use the ops or any previously returned record/row pointers after
 * destroy. */
void lvmps_unit_service_destroy(void *state);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_UNIT_H */

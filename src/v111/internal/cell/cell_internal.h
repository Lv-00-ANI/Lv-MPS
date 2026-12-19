/* lv-MPS v1.11 internal header: minimal execution core (CellCore/gate/fault).
 *
 * Internal to src/v111/kernel/cell/ (never included by public headers or
 * user plugins). Declares the non-public operations the invocation gate needs
 * on CellCore: ancestor-aware admission check, atomic quota/in-flight
 * reservation and settlement release. These are the only writable paths into
 * CellCore admission counters; there is no public "reserve" entry, so a
 * capability cannot be minted without going through the gate commit point.
 */
#ifndef LVMPS_INTERNAL_CELL_H
#define LVMPS_INTERNAL_CELL_H

#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Check that actor and every ancestor is RUNNING. Returns LV_OK and, when
 * out_mode != NULL, the actor's mode tag. Error mapping matches the gate:
 * unknown actor -> LV_E_STALE_HANDLE; DRAINING/DRAINED -> LV_E_DRAINING;
 * DESTROYED/FAILED -> LV_E_DESTROYED; CREATED/LOADING/READY -> LV_E_NOT_READY. */
lv_err lvmps_cell_internal_check_admit(lv_cell_core *core,
                                       const lv_cell_id *actor,
                                       uint32_t *out_mode);

/* Atomically re-check the ancestor chain and reserve one in-flight slot plus
 * 'units' quota units on the actor. Either all checks succeed and both
 * counters advance, or nothing changes. Failure codes as check_admit plus
 * LV_E_POOL_FULL when max_inflight or quota_units would be exceeded. */
lv_err lvmps_cell_internal_reserve(lv_cell_core *core,
                                   const lv_cell_id *actor, uint64_t units,
                                   uint32_t *out_mode);

/* Release one in-flight slot and 'units' quota units previously reserved on
 * the actor. Settlement is allowed regardless of the actor's current state
 * (a FAILED/DRAINING cell must still be able to settle outstanding tickets).
 * Returns LV_E_STALE_HANDLE if the actor is unknown and LV_E_INTERNAL if the
 * counters would underflow (no change in either failure case). */
lv_err lvmps_cell_internal_release(lv_cell_core *core,
                                   const lv_cell_id *actor, uint64_t units);

/* M4 internal extension: create a Cell with an explicitly validated mode.
 * Used only by the mode service (kernel/modes.h ops.cell_add) after it has
 * validated an explicit ModeGrant and the authority / restricted-parent rules.
 * mode must be LV_MODE_RESTRICTED or LV_MODE_UNRESTRICTED. Parent state and
 * registry-slot rules are identical to lvmps_cell_core_add; unlike the public
 * M0 entry, a parent of either mode may create a child of either mode (the
 * mode service decides whether the child's mode is authorized; a restricted
 * parent never auto-produces an unrestricted child because the service requires
 * an independent explicit grant). The public lvmps_cell_core_add continues to
 * reject LV_MODE_UNRESTRICTED and restricted-parent mode escalation unchanged. */
lv_err lvmps_cell_internal_add_ex(lv_cell_core *core, const lv_cell_spec *spec,
                                  uint32_t mode, lv_cell_id *out_id);

/* Shared internal diagnostic initializer. Strings are static/borrowed. */
static inline void lvmps_mk_diag_set(lv_diag *diag, lv_err status,
                                     lv_reason reason, uint32_t flags,
                                     const char *component,
                                     const char *location) {
    if (diag == NULL) {
        return;
    }
    lvmps_diag_clear(diag);
    diag->status = status;
    diag->reason = reason;
    diag->flags = flags;
    diag->component = component;
    diag->component_version = 1u;
    diag->location = location;
}

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_CELL_H */

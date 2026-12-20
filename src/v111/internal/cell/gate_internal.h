/* lv-MPS v1.11 internal header: read-only gate inspection for M4 auth host.
 *
 * Lead-approved minimal internal accessor (task-43): exposes the immutable
 * gate configuration flags so the kernel default authorization host can
 * reject slow provider bindings in a strict-hot deployment without changing
 * the frozen public gate.h surface or any gate semantics.
 */
#ifndef LVMPS_INTERNAL_GATE_H
#define LVMPS_INTERNAL_GATE_H

#include <lvmps/common.h>
#include <lvmps/kernel/gate.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returns the gate config.flags (LV_GATE_FLAG_*). NULL gate -> 0. */
uint32_t lvmps_gate_internal_flags(const lv_gate *gate);

/* M10 WP-08: remove the Cell's installed version tuple (internal control-plane
 * helper for assembly reverse withdrawal of a failed attempt). Idempotent:
 * no installed tuple -> LV_OK with out_diag OK. NULL gate/cell -> E_INTERNAL.
 * Does not allocate; concurrent admissions observe the missing tuple and fail
 * closed. */
lv_err lvmps_gate_clear_versions(lv_gate *gate, const lv_cell_id *cell,
                                 lv_diag *out_diag);

/* M10 C1: gate component identity used for gate-origin full-field fault
 * facts (component_id_hash = FNV-1a 64 of the id, component_version). */
#define LVMPS_GATE_COMPONENT_ID "lvmps.kernel.gate"
#define LVMPS_GATE_COMPONENT_VERSION 1u

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_GATE_H */

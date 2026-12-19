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

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_GATE_H */

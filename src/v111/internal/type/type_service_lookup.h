/* lv-MPS v1.11: internal type-service instance lookup (M10 WP-08/WP-09).
 *
 * NOT a public include/lvmps ABI. Lets the assembly service's default stage-8
 * verifier resolve the REAL type system instance bound to its CellCore/gate
 * without adding a public header or a config field. Instances register on
 * successful lvmps_type_plugin_init and unregister on fini; lookup is exact
 * on (cells, gate), fails closed on no match or ambiguous match, and never
 * returns a half-initialised or finalised instance.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_TYPE_SERVICE_LOOKUP_H
#define LVMPS_INTERNAL_TYPE_SERVICE_LOOKUP_H

#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/type.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Resolve the active type system ops for the instance using exactly `cells`
 * and `gate`. On success *out_ops is the instance ops table (ctx is its
 * plugin-private state) and LV_OK is returned. Bad arguments (NULL cells,
 * gate, out_ops) -> LV_E_INTERNAL. No live instance, inactive instance or
 * more than one matching instance -> LV_E_NOT_READY / LV_REASON_NOT_READY;
 * *out_ops is set to NULL on every failure. Read-only; no allocation, no
 * callback, no registry mutation. The returned pointer is borrowed and valid
 * while the instance remains active (the type plugin stays loaded for the
 * lifetime of the host). */
lv_err lvmps_type_service_lookup(const lv_cell_core *cells, const lv_gate *gate,
                                 const lv_type_system_ops **out_ops,
                                 lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_TYPE_SERVICE_LOOKUP_H */

/* lv-MPS v1.11 internal: assembly service (kplug.meta_loader).
 *
 * NOT public ABI. The meta_loader wrapper creates one assembly service state
 * in init, exports lvmps_assembly_ops_v1() (ops->ctx == state), and destroys
 * it in fini. The service binds sibling kernel services by instance key:
 *   - protocol system: lvmps_protocol_system_ops_for(arena, cells, gate)
 *   - constraint:      lvmps_constraint_ops_for(arena, cells, gate)
 *   - slots:           lvmps_slots_ops_for(arena, cells, gate) (weak; absent
 *                      means slot-binding entries fail closed)
 * 0 or ambiguous matches fail closed (E_NOT_READY / assembly.binding).
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_ASSEMBLY_H
#define LVMPS_INTERNAL_ASSEMBLY_H

#include <lvmps/common.h>
#include <lvmps/kernel/assembly.h>

#ifdef __cplusplus
extern "C" {
#endif

lv_err lvmps_assembly_create(void **out_state,
                             const lv_assembly_ops **out_ops);
void lvmps_assembly_destroy(void *state);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_ASSEMBLY_H */

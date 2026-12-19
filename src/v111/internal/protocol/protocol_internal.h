/* lv-MPS v1.11 internal: protocol system host service (kplug.protocol_system).
 *
 * NOT public ABI. The standalone wrapper
 * src/v111/plugins/initial/kplug_protocol_system.c creates one service state
 * in init, exports lvmps_protocol_system_ops_v1() (ops->ctx == state), and
 * destroys the state in fini. State tables are heap-backed (calloc) and
 * bounded by the public LVMPS_PROTOCOL_SYSTEM_MAX_* limits; every operation
 * serializes on the instance mutex.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_PROTOCOL_SYSTEM_H
#define LVMPS_INTERNAL_PROTOCOL_SYSTEM_H

#include <lvmps/common.h>
#include <lvmps/kernel/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Create an unconfigured protocol system state. configure() must succeed
 * before any other operation. On success *out_ops points at state-owned ops
 * (ops->ctx == state) valid until destroy(). */
lv_err lvmps_protocol_system_create(void **out_state,
                                    const lv_protocol_system_ops **out_ops);

/* Destroy a state created by lvmps_protocol_system_create; unregisters its
 * host-side instance binding. NULL is a no-op. Must not be called while other
 * threads use the ops. */
void lvmps_protocol_system_destroy(void *state);

/* Instance-scoped lookup for kernel consumers (assembly): returns the unique
 * configured protocol system matching (arena/cells/gate, boot generation), or
 * NULL when absent/ambiguous (caller fails closed). */
const lv_protocol_system_ops *lvmps_protocol_system_ops_for(const lv_arena *arena,
                                                            lv_cell_core *cells,
                                                            lv_gate *gate);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_PROTOCOL_SYSTEM_H */

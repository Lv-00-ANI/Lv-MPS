/* lv-MPS v1.11 internal: host-side instance-scoped kernel service binding table.
 *
 * NOT public ABI. Kernel plugins (protocol_system, constraint, assembly) run
 * in one host process; a service that needs a sibling service instance (e.g.
 * assembly stages need the protocol system / constraint / slots instance the
 * caller configured) must bind to the instance of the SAME kernel context,
 * never to a single mutable process-global default. This table is keyed by
 * (boot_generation, cells, gate) with an optional exact arena tie-breaker:
 *   - an entry is registered by the service when its configure/create
 *     succeeds and unregistered when it is destroyed;
 *   - lookup returns the unique matching instance; 0 matches or ambiguity
 *     (several matches with no unique arena tie-breaker) returns NULL so the
 *     caller fails closed;
 *   - entries are process-local pointers only, never authority.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_SERVICE_REGISTRY_H
#define LVMPS_INTERNAL_SERVICE_REGISTRY_H

#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/fixed_point.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum lv_host_service_kind {
    LV_HOST_SVC_PROTOCOL_SYSTEM = 1,
    LV_HOST_SVC_CONSTRAINT = 2,
    LV_HOST_SVC_SLOTS = 3,
    LV_HOST_SVC_ASSEMBLY = 4,
    LV_HOST_SVC_AUTH = 5,
    LV_HOST_SVC_MODES = 6
} lv_host_service_kind;

#define LVMPS_HOST_SERVICE_MAX 64u

/* Register an instance. The boot generation is captured from the running
 * clock; cells/gate/arena are the exact objects the instance was configured
 * with. Registering the same (kind, ops) again updates the key. Returns
 * LV_E_POOL_FULL when the table is full. */
lv_err lvmps_host_service_register(uint32_t kind, const void *ops,
                                   const lv_arena *arena,
                                   lv_cell_core *cells, lv_gate *gate);

/* Remove a registration by (kind, ops). No-op when absent. */
void lvmps_host_service_unregister(uint32_t kind, const void *ops);

/* Look up the unique matching instance. Returns NULL on no match or ambiguity
 * (never an arbitrary default). */
const void *lvmps_host_service_lookup(uint32_t kind, const lv_arena *arena,
                                      lv_cell_core *cells, lv_gate *gate);

/* Observability for tests/diagnostics: number of live registrations. */
uint32_t lvmps_host_service_count(uint32_t kind);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_SERVICE_REGISTRY_H */

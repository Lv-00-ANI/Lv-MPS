/* lv-MPS v1.11 internal: instance-scoped real-service lookups for the
 * assembly stage-8 default verifier (M10 C2).
 *
 * NOT public ABI. Each helper returns the unique active service instance
 * configured for the same kernel context, or fails closed when absent or
 * ambiguous. The functions are defined by the owning service modules so the
 * assembly service never reaches into private service state.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_ASSEMBLY_LOOKUP_H
#define LVMPS_INTERNAL_ASSEMBLY_LOOKUP_H

#include <lvmps/common.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/disposal.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/modes.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Real authorization service instance installed for the matching
 * (arena, cells, gate) context; NULL when absent/ambiguous. */
const lv_kernel_auth_ops *lvmps_auth_service_ops_for(const lv_arena *arena,
                                                     lv_cell_core *cells,
                                                     lv_gate *gate);

typedef enum lvmps_auth_actor_source {
    LVMPS_AUTH_ACTOR_SOURCE_NONE = 0,
    LVMPS_AUTH_ACTOR_SOURCE_M4_BINDING = 1, /* installed M4 local binding B */
    LVMPS_AUTH_ACTOR_SOURCE_M1_BINDING = 2  /* installed M1 explicit snapshot */
} lvmps_auth_actor_source;

/* Observed actor authorization state (read-only). source identifies whether
 * the observed snapshot is an M4 local binding B backed by a real
 * AuthBinding record, or an installed M1 explicit kernel-default binding.
 * binding_kind is lv_binding_auth_kind for M4 and lv_auth_binding_kind for
 * M1. auth_version/binding_gen/task_gen are the real observed values used for
 * the gate tuple. observed_generation/content_hash are the backing binding
 * record generation/hash when available (0 for the M1 snapshot). */
typedef struct lvmps_auth_actor_observation {
    uint32_t struct_size;
    uint32_t source;       /* lvmps_auth_actor_source */
    uint32_t binding_kind; /* M4 lv_binding_auth_kind or M1 kind */
    uint32_t flags;
    uint64_t auth_version;
    uint64_t binding_gen;
    uint64_t task_gen;
    uint64_t observed_generation;
    uint64_t content_hash;
} lvmps_auth_actor_observation;

/* Observe the installed authorization state of actor. Missing binding ->
 * E_NOT_READY/binding.absent or AUTH_MISSING; corrupt/expired/revoked/
 * provider-unavailable failures preserve the auth service mapping. When an
 * installed M1 snapshot exists it is observed before attempting an M4
 * domain-binding-only lookup (the gate AUTH hook requires a real B for M4). */
lv_err lvmps_auth_service_observe_actor(void *auth_state,
                                         const lv_cell_id *actor,
                                         lvmps_auth_actor_observation *out,
                                         lv_diag *diag);

/* Real mode service instance for (arena, cells, gate); NULL if absent. */
const lv_mode_service_ops *lvmps_mode_service_ops_for(const lv_arena *arena,
                                                      lv_cell_core *cells,
                                                      lv_gate *gate);

/* Look up the DisposalBinding at an explicit key through the unique open
 * disposal host configured for the same arena. The host's own store
 * performs the binding lookup; the returned state record and binding record
 * are copies. No host -> E_NOT_READY/NOT_READY (fail closed); corrupt/
 * expired/revoked follow the store binding validation mapping. */
lv_err lvmps_disposal_host_lookup_binding(const lv_arena *arena,
                                          const lv_binding_key *key,
                                          const lv_mono_time *now,
                                          lv_binding_state *out_state,
                                          lv_binding_record *out,
                                          lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_ASSEMBLY_LOOKUP_H */

/* M3 independent verification: service bundle (kplug loading, public configure).
 * Only public lvmps headers; no implementation internals.
 */
#ifndef M3_SERVICES_H
#define M3_SERVICES_H

#include "m3_fixture.h"

#include <lvmps/protocol.h>
#include <lvmps/kernel/protocol.h>
#include <lvmps/kernel/assembly.h>
#include <lvmps/kernel/slots.h>
#include <lvmps/kernel/handover.h>
#include <lvmps/kernel/lifecycle.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/unit.h>
#include <lvmps/plugin/protocol.h>
#include <lvmps/plugin/meta.h>

#ifdef __cplusplus
extern "C" {
#endif

/* M3 services loaded as real kernel C plugins through the public kernel plugin
 * loader and resolved through the public ops symbols. */
typedef struct m3_services {
    m3_fixture *fx;
    const lv_protocol_system_ops *proto;
    const lv_assembly_ops *assembly;
    const lv_slots_ops *slots;
    const lv_handover_ops *handover;
    const lv_lifecycle_ops *lifecycle;
    const lv_retire_guard_ops *guard;
    const lv_type_retire_ops *type_retire;
    const lv_meta_loader_ext_ops *meta_ext;
    const lv_unit_ops *unit;
    uint64_t load_proto_system;
    uint64_t load_slots_handover;
    uint64_t load_lifecycle;
    int proto_cfg;
    int asm_cfg;
    int slots_cfg;
    int ho_cfg;
    int life_cfg;
    int guard_cfg;
    int unit_cfg;
} m3_services;

/* Callbacks for handover configure (all optional at load; required ones are
 * checked by the service itself). */
typedef struct m3_ho_hooks {
    lv_err (*revalidate)(void *ctx, const lv_handover_info *info,
                         const lv_handover_compat *compat, uint32_t point,
                         lv_hook_decision *out);
    void *revalidate_ctx;
    lv_err (*probe)(void *ctx, const lv_handover_info *info,
                    lv_handover_counts *out);
    void *probe_ctx;
    lv_err (*state_export)(void *ctx, const lv_handover_info *info,
                           lv_bytes_out *out, lv_diag *diag);
    lv_err (*state_restore)(void *ctx, const lv_handover_info *info,
                            lv_bytes_in state, lv_diag *diag);
    void *state_ctx;
} m3_ho_hooks;

/* Load the three M3 kernel plugins (protocol_system, slots_handover, lifecycle)
 * and resolve their ops plus the extensions exported by kplug.meta_loader and
 * kplug.type_system (already loaded as initial materials). Returns LV_OK only
 * when every required ops pointer and symbol resolved. Missing .so/symbol is
 * reported as LV_E_NOT_READY with the first missing item in diag->detail. */
lv_err m3_svc_load(m3_fixture *fx, m3_services *svc, lv_diag *diag);

/* Individual public configure calls. Order: protocol before assembly;
 * slots before handover. Each idempotent via the *_cfg flags (second call
 * returns LV_OK without reconfiguring). */
lv_err m3_svc_cfg_protocol(m3_services *svc, lv_diag *diag);
lv_err m3_svc_cfg_assembly(m3_services *svc, lv_diag *diag);
lv_err m3_svc_cfg_slots(m3_services *svc, lv_diag *diag);
lv_err m3_svc_cfg_handover(m3_services *svc, const m3_ho_hooks *hooks,
                           lv_diag *diag);
lv_err m3_svc_cfg_lifecycle(m3_services *svc, lv_lifecycle_probe_fn probe,
                            void *probe_ctx, lv_lifecycle_observe_fn observe,
                            void *observe_ctx, lv_diag *diag);
lv_err m3_svc_cfg_guard(m3_services *svc, lv_diag *diag);
lv_err m3_svc_cfg_unit(m3_services *svc, lv_diag *diag);

/* Create a live cell (CREATED->LOADING->READY->RUNNING) under parent (or root
 * when parent is all-zero) with the given opaque role bits. */
lv_err m3_make_cell(m3_fixture *fx, lv_cell_id parent, uint32_t roles,
                    uint32_t max_inflight, uint64_t quota_units,
                    lv_cell_id *out);
/* Fresh gate op id. */
lv_err m3_op(m3_fixture *fx, lv_op_id *out);

/* A default "no-pending" lifecycle probe (all zero). */
lv_err m3_probe_zero(void *ctx, const lv_cell_id *cell,
                     lv_lifecycle_pending *out);

#ifdef __cplusplus
}
#endif

#endif /* M3_SERVICES_H */

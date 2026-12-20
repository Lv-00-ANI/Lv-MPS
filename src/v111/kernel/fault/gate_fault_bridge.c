/* lv-MPS v1.11 internal gate-origin fault observer bridge (M10 C1).
 *
 * observer.observe -> lvmps_faults_ops.emit. Gate-origin full-field facts are
 * emitted into capacity reserved at startup so ordinary emissions cannot
 * consume it. A failing emit returns its error to the gate, which takes the
 * explicit M0 minimal fallback with MINIMAL_PROJECTION. The bridge never
 * deletes, rewrites or suppresses facts and never changes a gate verdict.
 */
#include "../../internal/fault/gate_fault_bridge.h"

#include "../../internal/fault/fault_internal.h"

#include <string.h>

static lv_err bridge_fail(lv_diag *diag, lv_err err, lv_reason reason,
                          const char *detail)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = err;
        diag->reason = reason;
        diag->component = "lvmps.kernel.fault_bridge";
        diag->component_version = 1u;
        diag->detail = detail;
    }
    return err;
}

static lv_err bridge_observe(void *ctx, const lv_fault_fact *fact,
                             lv_diag *out_diag)
{
    lvmps_gate_fault_bridge *bridge = (lvmps_gate_fault_bridge *)ctx;
    lv_err err;

    if (bridge == NULL || fact == NULL || bridge->ops == NULL ||
        bridge->faults == NULL) {
        return bridge_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS);
    }
    (void)atomic_fetch_add_explicit(&bridge->observe_calls, 1u,
                                    memory_order_relaxed);
    if (bridge->ops == lvmps_faults_ops_v1()) {
        err = lvmps_faults_internal_emit_gate(bridge->faults, fact, NULL,
                                              out_diag);
    } else {
        err = bridge->ops->emit(bridge->faults, fact, NULL, out_diag);
    }
    if (err != LV_OK) {
        (void)atomic_fetch_add_explicit(&bridge->observe_failures, 1u,
                                        memory_order_relaxed);
    }
    return err;
}

static lv_err bridge_check_ops(const lv_faults_ops *ops, lv_diag *diag)
{
    if (ops == NULL || ops->api_version != LVMPS_FAULTS_API_VERSION ||
        ops->struct_size != (uint32_t)sizeof(lv_faults_ops) ||
        ops->emit == NULL) {
        return bridge_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS);
    }
    return LV_OK;
}

lv_err lvmps_gate_fault_bridge_init(lvmps_gate_fault_bridge *bridge,
                                    const lv_faults_ops *ops,
                                    lv_faults *faults,
                                    uint32_t reserved_facts,
                                    lv_diag *diag)
{
    lv_err err;
    uint64_t audits64;
    uint32_t reserved_audits;

    if (bridge == NULL) {
        return bridge_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS);
    }
    memset(bridge, 0, sizeof(*bridge));
    if (faults == NULL) {
        return bridge_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS);
    }
    err = bridge_check_ops(ops, diag);
    if (err != LV_OK) {
        return err;
    }
    audits64 = (uint64_t)reserved_facts * 2u;
    if (audits64 > (uint64_t)UINT32_MAX) {
        return bridge_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS);
    }
    reserved_audits = (uint32_t)audits64;
    if (reserved_facts > 0u && ops != lvmps_faults_ops_v1()) {
        return bridge_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS);
    }
    if (reserved_facts > 0u) {
        err = lvmps_faults_internal_reserve_gate(faults, reserved_facts,
                                                 reserved_audits, diag);
        if (err != LV_OK) {
            return err;
        }
    }
    bridge->ops = ops;
    bridge->faults = faults;
    bridge->reserved_facts = reserved_facts;
    bridge->reserved_audits = reserved_facts > 0u ? reserved_audits : 0u;
    atomic_init(&bridge->observe_calls, 0u);
    atomic_init(&bridge->observe_failures, 0u);
    bridge->observer.api_version = LVMPS_FAULT_OBSERVER_API_VERSION;
    bridge->observer.struct_size = (uint32_t)sizeof(lv_fault_observer);
    bridge->observer.ctx = bridge;
    bridge->observer.observe = bridge_observe;
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = LV_OK;
        diag->reason = LV_REASON_NONE;
        diag->component = "lvmps.kernel.fault_bridge";
        diag->component_version = 1u;
    }
    return LV_OK;
}

lv_err lvmps_gate_fault_bridge_open(lvmps_gate_fault_bridge *bridge,
                                    const lv_faults_ops *ops,
                                    const lv_faults_config *cfg,
                                    uint32_t reserved_facts,
                                    lv_faults **out_faults,
                                    lv_diag *diag)
{
    lv_faults *faults = NULL;
    lv_err err;

    if (out_faults != NULL) {
        *out_faults = NULL;
    }
    if (bridge == NULL) {
        return bridge_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS);
    }
    memset(bridge, 0, sizeof(*bridge));
    if (out_faults == NULL || cfg == NULL) {
        return bridge_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS);
    }
    err = bridge_check_ops(ops, diag);
    if (err != LV_OK) {
        return err;
    }
    if (ops->open == NULL || ops->close == NULL) {
        return bridge_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS);
    }
    err = ops->open(ops->ctx, cfg, &faults, diag);
    if (err != LV_OK || faults == NULL) {
        if (faults != NULL) {
            (void)ops->close(faults, NULL);
        }
        if (err == LV_OK) {
            return bridge_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_FAULT_DETAIL_ARGS);
        }
        return err;
    }
    err = lvmps_gate_fault_bridge_init(bridge, ops, faults, reserved_facts,
                                       diag);
    if (err != LV_OK) {
        (void)ops->close(faults, NULL);
        memset(bridge, 0, sizeof(*bridge));
        return err;
    }
    *out_faults = faults;
    return LV_OK;
}

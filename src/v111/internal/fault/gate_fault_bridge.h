/* lv-MPS v1.11 internal gate-origin fault observer bridge (M10 C1).
 *
 * Host/kernel startup adapter: forwards lv_gate_config.fault_observer
 * callbacks to the M6a full-field fault service (lvmps_faults_ops.emit) and
 * reserves full-field capacity for gate-origin facts so ordinary emitters
 * cannot consume it. This is a kernel bridge, never a user hook kind; the
 * gate stores the observer pointer once at create and exposes no remove/
 * replace/suppress API. This header is internal, not installed ABI.
 */
#ifndef LVMPS_INTERNAL_GATE_FAULT_BRIDGE_H
#define LVMPS_INTERNAL_GATE_FAULT_BRIDGE_H

#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>

#include <stdatomic.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lvmps_gate_fault_bridge {
    lv_fault_observer observer; /* pass &bridge->observer as fault_observer */
    const lv_faults_ops *ops;   /* borrowed; must outlive the bridge */
    lv_faults *faults;          /* borrowed; must outlive the bridge */
    uint32_t reserved_facts;    /* facts reserved for gate-origin emits */
    uint32_t reserved_audits;   /* audits reserved for gate-origin emits */
    _Atomic uint64_t observe_calls;   /* observer invocations */
    _Atomic uint64_t observe_failures;/* non-LV_OK emit results forwarded */
} lvmps_gate_fault_bridge;

/* Borrow already-open faults service and initialize the observer adapter.
 * reserved_facts > 0 reserves reserved_facts fact slots and 2*reserved_facts
 * audit slots (one DETECTED audit plus one local report-result audit per
 * gate-origin emit) for gate-origin facts via the built-in service.
 * Capacity reservation is only available with the built-in ops table
 * (lvmps_faults_ops_v1); a foreign ops table is accepted only with
 * reserved_facts == 0. Invalid arguments/ops -> LV_E_INTERNAL (fault.args);
 * reservation failure propagates the service error. On failure the bridge is
 * zeroed and must not be used. */
lv_err lvmps_gate_fault_bridge_init(lvmps_gate_fault_bridge *bridge,
                                    const lv_faults_ops *ops,
                                    lv_faults *faults,
                                    uint32_t reserved_facts,
                                    lv_diag *diag);

/* Startup helper: open the full-field fault service with cfg, reserve
 * reserved_facts gate-origin fact slots (plus 2*reserved_facts audit slots),
 * and initialize the bridge. On success *out_faults owns the opened service
 * (close with ops->close) and *bridge holds the observer to inject into
 * lv_gate_config.fault_observer. On failure *out_faults is NULL; an opened
 * service is closed, and the bridge is zeroed. */
lv_err lvmps_gate_fault_bridge_open(lvmps_gate_fault_bridge *bridge,
                                    const lv_faults_ops *ops,
                                    const lv_faults_config *cfg,
                                    uint32_t reserved_facts,
                                    lv_faults **out_faults,
                                    lv_diag *diag);

/* Startup injection: set cfg->fault_observer to the bridge observer (or NULL
 * when bridge is NULL). The bridge must outlive the created gate. */
static inline void lvmps_gate_fault_bridge_inject(lv_gate_config *cfg,
                                                   lvmps_gate_fault_bridge *bridge)
{
    if (cfg != NULL) {
        cfg->fault_observer =
            bridge != NULL ? &bridge->observer : (const lv_fault_observer *)NULL;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_GATE_FAULT_BRIDGE_H */

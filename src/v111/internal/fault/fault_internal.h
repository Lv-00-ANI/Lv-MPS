/* lv-MPS v1.11 internal fault service hooks (M10 C1 gate-origin reservation).
 *
 * These functions are NOT public ABI. They exist only so the kernel/host
 * gate-origin fault bridge can reserve full-field service capacity for
 * gate events and emit them into that reserved capacity. No delete/clear/
 * suppress/rewrite operation is added; facts remain append-only.
 */
#ifndef LVMPS_INTERNAL_FAULT_H
#define LVMPS_INTERNAL_FAULT_H

#include <lvmps/kernel/fault.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Built-in kplug.faults ops table (fault_service.c). */
const lv_faults_ops *lvmps_faults_ops_v1(void);

/* Reserve capacity in a freshly opened built-in fault service for gate-origin
 * full-field facts. reserved_facts slots of the fact table and reserved_audits
 * slots of the audit table become usable only by the gate-origin emit path;
 * ordinary emit/append_audit callers are limited to the remaining slots and
 * fail closed (E_ARENA_FULL) when that ordinary capacity is exhausted.
 * Configuration is allowed only before any fact/audit was appended
 * (otherwise E_NOT_READY/fault.not_ready). Invalid counts -> E_INTERNAL
 * (fault.args); counts beyond the configured table sizes -> E_ARENA_FULL
 * (fault.capacity). Zero/zero is a no-op. */
lv_err lvmps_faults_internal_reserve_gate(lv_faults *faults,
                                          uint32_t reserved_facts,
                                          uint32_t reserved_audits,
                                          lv_diag *diag);

/* Emit one full-field fact using the gate-origin reserved capacity of the
 * built-in fault service. Same validation/semantics as ops.emit; the fact and
 * audit limits include the slots reserved for gate-origin facts. */
lv_err lvmps_faults_internal_emit_gate(lv_faults *faults,
                                       const lv_fault_fact *fact,
                                       lv_fault_fact *out, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_FAULT_H */

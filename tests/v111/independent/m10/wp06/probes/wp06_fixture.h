/* WP-06 independent public-ABI gate/fault fixture.
 * Uses only public lvmps headers plus the documented public built-in faults
 * service entry symbol lvmps_faults_ops_v1 (LVMPS_FAULTS_OPS_SYMBOL). */
#ifndef WP06_FIXTURE_H
#define WP06_FIXTURE_H

#include <lvmps/common.h>
#include <lvmps/abi.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WP06_ARENA_BYTES (8u * 1024u * 1024u)
#define WP06_TARGET_TYPE 0x44u
#define WP06_GATE_COMPONENT_ID "lvmps.kernel.gate"
#define WP06_GATE_COMPONENT_VERSION 1u

typedef struct wp06_fx {
    uint8_t *arena_mem;
    size_t arena_bytes;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *minimal;
    uint64_t boot_gen;
    uint64_t issuance;
    lv_cell_id actor;
    lv_cell_id actor2;
    lv_handle target;
    lv_handle target_unrestricted;
    lv_handle target2;
} wp06_fx;

typedef struct wp06_capture {
    lv_fault_fact fact;
    uint8_t evidence[LVMPS_FAULT_EVIDENCE_MAX];
    char detail[LVMPS_FAULT_DETAIL_MAX + 2u];
    int has_detail;
    int valid;
    const uint8_t *ev_ptr_seen;
    const char *detail_ptr_seen;
    const void *fact_ptr_seen;
} wp06_capture;

typedef struct wp06_observer {
    lv_fault_observer iface;
    uint32_t calls;
    uint32_t return_code; /* lv_err */
    int hostile_mutate;
    int hostile_diag;
    wp06_capture last;
    lv_fault_fact history[8];
    uint32_t history_count;
    void (*on_call)(struct wp06_observer *obs, const lv_fault_fact *fact);
    const lv_gate *stats_gate;
    lv_gate_stats stats_at_call;
    int have_stats;
} wp06_observer;

void wp06_observer_init(wp06_observer *obs, uint32_t return_code);
lv_err wp06_observer_cb(void *ctx, const lv_fault_fact *fact, lv_diag *out_diag);
lv_err wp06_fx_init(wp06_fx *fx, uint32_t minimal_capacity, uint32_t minimal_reserved);
void wp06_fx_destroy(wp06_fx *fx);
lv_gate_versions wp06_versions(void);
void wp06_cfg(wp06_fx *fx, const lv_fault_observer *observer,
               uint32_t required_hook_kinds, uint32_t flags,
               uint32_t max_hooks, uint32_t max_tickets,
               lv_gate_config *out);
lv_err wp06_gate_new(wp06_fx *fx, const lv_fault_observer *observer,
                     uint32_t required_hook_kinds, uint32_t flags,
                     uint32_t max_hooks, uint32_t max_tickets,
                     lv_gate **out);
void wp06_request(wp06_fx *fx, lv_gate *gate, lv_cell_id actor, lv_handle target,
                  uint32_t target_type, uint32_t mode, uint32_t effect_kind,
                  uint64_t units, lv_gate_request *out);
void wp06_hook_init(lv_gate_hook *h, uint32_t kind, uint32_t path_class,
                    const char *id, uint32_t version, void *ctx,
                    lv_err (*evaluate)(void *, const lv_gate_request *, lv_hook_decision *));
uint64_t wp06_fnv(const void *data, size_t len);
const char *wp06_err_name(lv_err err);
const lv_faults_ops *wp06_builtin_faults_ops(void);
void wp06_faults_cfg(wp06_fx *fx, uint32_t max_facts, uint32_t max_audits,
                     lv_faults_config *out);
lv_err wp06_faults_open(wp06_fx *fx, uint32_t max_facts, uint32_t max_audits,
                        lv_faults **out);

#ifdef __cplusplus
}
#endif

#endif /* WP06_FIXTURE_H */

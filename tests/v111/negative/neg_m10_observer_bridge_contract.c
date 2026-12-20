/* LVMPS-NEG: reason=E_INTERNAL exit=1 side_effect=0 */
/* The gate-origin fault bridge rejects invalid ops tables and reserved
 * capacity on foreign ops, and the built-in service rejects an invalid
 * forwarded full fact with E_INTERNAL/INTERNAL/fault.args while appending
 * nothing (no facts, no audit, no minimal record). */
#define _POSIX_C_SOURCE 200809L
#include "unit/m10_gate_fault_test_util.h"
#include "internal/fault/fault_internal.h"
#include "internal/fault/gate_fault_bridge.h"
#include <string.h>

static lv_err neg_clock(void *ctx, lv_mono_time *out) {
    (void)ctx;
    return lvmps_clock_mono(out);
}

static lv_err fake_emit(lv_faults *f, const lv_fault_fact *fact,
                        lv_fault_fact *out, lv_diag *d) {
    (void)f; (void)fact; (void)out; (void)d;
    return LV_OK;
}

static const lv_faults_ops g_foreign_ops = {
    .api_version = LVMPS_FAULTS_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_faults_ops),
    .emit = fake_emit
};

int main(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lvmps_gate_fault_bridge bridge;
    lv_faults_config cfg;
    lv_faults *fs = NULL;
    lv_faults_ops bops;
    lv_fault_fact bad;
    lv_diag d;
    lv_err err;
    uint32_t fn = 99u;
    int ok = 1;

    o.max_tickets = 8u;
    if (test_env_init(&e, &o) != LV_OK) {
        return 2;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e.arena;
    cfg.writer_id = 7u;
    cfg.max_facts = 2u;
    cfg.max_audits = 6u;
    cfg.max_pending_reports = 2u;
    cfg.report_policy.struct_size = (uint32_t)sizeof(cfg.report_policy);
    cfg.report_policy.required_durability = 0u;
    cfg.report_policy.batch_limit = 2u;
    cfg.report_policy.max_pending = 2u;
    cfg.clock = neg_clock;
    memset(&d, 0, sizeof(d));
    if (lvmps_gate_fault_bridge_init(NULL, &g_foreign_ops,
                                     (lv_faults *)&bridge, 0u, &d) !=
        LV_E_INTERNAL) {
        ok = 0;
    }
    bops = g_foreign_ops;
    bops.api_version = 9u;
    err = lvmps_gate_fault_bridge_open(&bridge, &bops, &cfg, 0u, &fs, &d);
    if (err != LV_E_INTERNAL || fs != NULL) {
        ok = 0;
    }
    /* reservation is only legal on the built-in service */
    err = lvmps_gate_fault_bridge_init(&bridge, &g_foreign_ops,
                                       (lv_faults *)&bridge, 1u, &d);
    if (err != LV_E_INTERNAL || bridge.observer.observe != NULL) {
        ok = 0;
    }
    if (lvmps_gate_fault_bridge_open(&bridge, lvmps_faults_ops_v1(), &cfg,
                                     0u, &fs, &d) != LV_OK || fs == NULL) {
        return 2;
    }
    /* invalid full fact forwarded by the observer is rejected, zero append */
    gf_valid_fact(&bad, e.child);
    bad.category = 0u;
    err = bridge.observer.observe(bridge.observer.ctx, &bad, &d);
    if (err != LV_E_INTERNAL || d.reason != LV_REASON_INTERNAL ||
        d.detail == NULL ||
        strcmp(d.detail, LVMPS_FAULT_DETAIL_ARGS) != 0) {
        ok = 0;
    }
    if (lvmps_faults_ops_v1()->count_facts(fs, &fn) != LV_OK || fn != 0u) {
        ok = 0;
    }
    if (lvmps_fault_count(e.faults, &fn) != LV_OK || fn != 0u) {
        ok = 0;
    }
    if (atomic_load(&bridge.observe_failures) != 1u ||
        atomic_load(&bridge.observe_calls) != 1u) {
        ok = 0;
    }
    (void)lvmps_faults_ops_v1()->close(fs, &d);
    if (!ok) {
        printf("FAIL bridge/emit invalid configuration was not rejected cleanly\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_INTERNAL side_effect=0\n");
    return 1;
}

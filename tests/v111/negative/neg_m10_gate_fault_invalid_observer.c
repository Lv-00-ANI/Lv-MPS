/* LVMPS-NEG: reason=E_INTERNAL exit=1 side_effect=0 */
/* A non-NULL gate fault observer with a wrong api_version, wrong
 * struct_size or NULL observe callback is rejected by lvmps_gate_create with
 * E_INTERNAL before any gate allocation/fault side effect. */
#define _POSIX_C_SOURCE 200809L
#include "unit/m10_gate_fault_test_util.h"

int main(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_config cfg;
    lv_gate *g = (lv_gate *)(uintptr_t)1;
    lv_fault_observer good;
    gf_capture cap;
    size_t before;
    uint32_t fn = 99u;
    int ok = 1;

    o.max_tickets = 8u;
    if (test_env_init(&e, &o) != LV_OK) {
        return 2;
    }
    gf_capture_init(&cap, LV_OK);
    good = gf_make_observer(&cap);
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = e.arena;
    cfg.handles = e.handles;
    cfg.cells = e.cells;
    cfg.faults = e.faults;
    cfg.issuance_domain = 11u;
    cfg.max_hooks = 8u;
    cfg.max_tickets = 8u;
    cfg.fault_observer = &good;
    before = lvmps_arena_used(e.arena);
    {
        lv_fault_observer b = good;
        lv_err err;
        b.api_version = 2u;
        cfg.fault_observer = &b;
        g = (lv_gate *)(uintptr_t)1;
        err = lvmps_gate_create(&cfg, &g);
        if (err != LV_E_INTERNAL || g != NULL) {
            ok = 0;
        }
        b = good;
        b.struct_size = (uint32_t)sizeof(b) - 1u;
        cfg.fault_observer = &b;
        g = (lv_gate *)(uintptr_t)1;
        err = lvmps_gate_create(&cfg, &g);
        if (err != LV_E_INTERNAL || g != NULL) {
            ok = 0;
        }
        b = good;
        b.observe = NULL;
        cfg.fault_observer = &b;
        g = (lv_gate *)(uintptr_t)1;
        err = lvmps_gate_create(&cfg, &g);
        if (err != LV_E_INTERNAL || g != NULL) {
            ok = 0;
        }
    }
    if (lvmps_arena_used(e.arena) != before) {
        ok = 0;
    }
    if (lvmps_fault_count(e.faults, &fn) != LV_OK || fn != 0u) {
        ok = 0;
    }
    if (cap.calls != 0) {
        ok = 0;
    }
    if (!ok) {
        printf("FAIL invalid observer configuration was not rejected cleanly\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_INTERNAL side_effect=0\n");
    return 1;
}

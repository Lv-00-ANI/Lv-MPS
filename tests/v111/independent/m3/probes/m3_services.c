/* M3 independent verification: service bundle implementation. */
#include "m3_services.h"

#include <stdio.h>
#include <string.h>

static void set_detail(lv_diag *diag, lv_err err, lv_reason reason,
                       const char *detail) {
    if (diag == NULL) {
        return;
    }
    memset(diag, 0, sizeof(*diag));
    diag->status = err;
    diag->reason = reason;
    diag->detail = detail;
}

static lv_err load_kplug(m3_fixture *fx, const char *soname,
                         const char *expected_id, uint64_t *out_load_id,
                         lv_diag *diag) {
    char path[M3_FX_PATH_MAX + 64];
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_err err;
    (void)snprintf(path, sizeof(path), "%s/%s", fx->plugin_dir, soname);
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = NULL;
    spec.expected_id_hash = 0u;
    spec.expected_version = 0u;
    spec.role = LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 8u;
    spec.cell_quota_units = 4096u;
    memset(&rec, 0, sizeof(rec));
    err = lvmps_plugin_loader_load(fx->loader, path, &spec, &rec, diag);
    if (err != LV_OK) {
        return err;
    }
    if (rec.state != LV_PLUGIN_ACTIVE) {
        set_detail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "m3: loaded kplug is not ACTIVE");
        return LV_E_NOT_READY;
    }
    if (expected_id != NULL && (rec.plugin_id == NULL ||
                                strcmp(rec.plugin_id, expected_id) != 0)) {
        set_detail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                   "m3: kplug plugin_id mismatch");
        return LV_E_TYPE_MISMATCH;
    }
    *out_load_id = rec.load_id;
    return LV_OK;
}

/* v111 ops symbols are zero-argument functions returning the ops pointer
 * (lvmps_plugin_loader_resolve returns the function address; the contract's
 * entry convention is "lvmps_*_entry_fn"). Resolve then call it. */
typedef const void *(*m3_ops_entry_fn)(void);

static lv_err resolve_sym(m3_fixture *fx, uint64_t load_id,
                          const char *symbol, const void **out,
                          lv_diag *diag) {
    void *p = NULL;
    m3_ops_entry_fn fn;
    const void *ops;
    lv_err err = lvmps_plugin_loader_resolve(fx->loader, load_id, symbol, &p);
    if (err != LV_OK || p == NULL) {
        set_detail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "m3: required ops symbol not resolved");
        return err != LV_OK ? err : LV_E_NOT_READY;
    }
    fn = (m3_ops_entry_fn)p;
    ops = fn();
    if (ops == NULL) {
        set_detail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "m3: ops entry function returned NULL");
        return LV_E_NOT_READY;
    }
    *out = ops;
    return LV_OK;
}

static uint64_t find_initial_load(m3_fixture *fx, const char *plugin_id) {
    for (uint32_t i = 0; i < fx->initial_count && i < M3_FX_MAX_INITIAL; i++) {
        if (fx->initial_records[i].plugin_id != NULL &&
            strcmp(fx->initial_records[i].plugin_id, plugin_id) == 0) {
            return fx->initial_records[i].load_id;
        }
    }
    return 0u;
}

lv_err m3_svc_load(m3_fixture *fx, m3_services *svc, lv_diag *diag) {
    lv_err err;
    const void *p = NULL;
    uint64_t meta_load, type_load;
    memset(svc, 0, sizeof(*svc));
    svc->fx = fx;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (fx->loader == NULL || fx->initial_count == 0u) {
        set_detail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "m3: fixture not started");
        return LV_E_NOT_READY;
    }
    err = load_kplug(fx, "kplug_protocol_system.so", "kplug.protocol_system",
                     &svc->load_proto_system, diag);
    if (err != LV_OK) {
        return err;
    }
    err = resolve_sym(fx, svc->load_proto_system,
                      LVMPS_PROTOCOL_SYSTEM_OPS_SYMBOL, (const void **)&svc->proto,
                      diag);
    if (err != LV_OK) {
        return err;
    }
    err = load_kplug(fx, "kplug_slots_handover.so", "kplug.slots_handover",
                     &svc->load_slots_handover, diag);
    if (err != LV_OK) {
        return err;
    }
    err = resolve_sym(fx, svc->load_slots_handover,
                      LVMPS_SLOTS_OPS_SYMBOL, (const void **)&svc->slots, diag);
    if (err != LV_OK) {
        return err;
    }
    err = resolve_sym(fx, svc->load_slots_handover,
                      LVMPS_HANDOVER_OPS_SYMBOL, (const void **)&svc->handover,
                      diag);
    if (err != LV_OK) {
        return err;
    }
    err = load_kplug(fx, "kplug_lifecycle.so", "kplug.lifecycle",
                     &svc->load_lifecycle, diag);
    if (err != LV_OK) {
        return err;
    }
    err = resolve_sym(fx, svc->load_lifecycle, LVMPS_LIFECYCLE_OPS_SYMBOL,
                      (const void **)&svc->lifecycle, diag);
    if (err != LV_OK) {
        return err;
    }
    err = resolve_sym(fx, svc->load_lifecycle, LVMPS_RETIRE_GUARD_OPS_SYMBOL,
                      (const void **)&svc->guard, diag);
    if (err != LV_OK) {
        return err;
    }
    meta_load = find_initial_load(fx, "kplug.meta_loader");
    if (meta_load == 0u) {
        set_detail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "m3: kplug.meta_loader load id missing");
        return LV_E_NOT_READY;
    }
    err = resolve_sym(fx, meta_load, LVMPS_META_LOADER_EXT_OPS_SYMBOL,
                      (const void **)&svc->meta_ext, diag);
    if (err != LV_OK) {
        return err;
    }
    err = resolve_sym(fx, meta_load, LVMPS_UNIT_OPS_SYMBOL,
                      (const void **)&svc->unit, diag);
    if (err != LV_OK) {
        return err;
    }
    err = resolve_sym(fx, meta_load, LVMPS_ASSEMBLY_OPS_SYMBOL,
                      (const void **)&svc->assembly, diag);
    if (err != LV_OK) {
        return err;
    }
    type_load = find_initial_load(fx, "kplug.type_system");
    if (type_load == 0u) {
        set_detail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "m3: kplug.type_system load id missing");
        return LV_E_NOT_READY;
    }
    err = resolve_sym(fx, type_load, LVMPS_TYPE_SYSTEM_RETIRE_OPS_SYMBOL,
                      (const void **)&svc->type_retire, diag);
    if (err != LV_OK) {
        return err;
    }
    (void)p;
    return LV_OK;
}

lv_err m3_svc_cfg_protocol(m3_services *svc, lv_diag *diag) {
    lv_protocol_system_config cfg;
    lv_err err;
    if (svc->proto_cfg) {
        return LV_OK;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = svc->fx->arena;
    cfg.cells = svc->fx->cells;
    cfg.gate = svc->fx->gate;
    cfg.faults = svc->fx->faults;
    cfg.max_definitions = 64u;
    cfg.max_instances = 64u;
    cfg.max_groups = 32u;
    cfg.max_implementations = 32u;
    cfg.max_domains = 16u;
    err = svc->proto->configure(svc->proto->ctx, &cfg, diag);
    if (err == LV_OK) {
        svc->proto_cfg = 1;
    }
    return err;
}

lv_err m3_svc_cfg_assembly(m3_services *svc, lv_diag *diag) {
    lv_assembly_service_config cfg;
    lv_err err;
    if (svc->asm_cfg) {
        return LV_OK;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = svc->fx->arena;
    cfg.cells = svc->fx->cells;
    cfg.gate = svc->fx->gate;
    cfg.faults = svc->fx->faults;
    cfg.max_assemblies = 16u;
    err = svc->assembly->configure(svc->assembly->ctx, &cfg, diag);
    if (err == LV_OK) {
        svc->asm_cfg = 1;
    }
    return err;
}

lv_err m3_svc_cfg_slots(m3_services *svc, lv_diag *diag) {
    lv_slots_config cfg;
    lv_err err;
    if (svc->slots_cfg) {
        return LV_OK;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = svc->fx->arena;
    cfg.cells = svc->fx->cells;
    cfg.gate = svc->fx->gate;
    cfg.faults = svc->fx->faults;
    cfg.max_slots = 32u;
    cfg.max_leases = 64u;
    cfg.max_backends = 32u;
    err = svc->slots->configure(svc->slots->ctx, &cfg, diag);
    if (err == LV_OK) {
        svc->slots_cfg = 1;
    }
    return err;
}

lv_err m3_svc_cfg_handover(m3_services *svc, const m3_ho_hooks *hooks,
                           lv_diag *diag) {
    lv_handover_config cfg;
    lv_err err;
    if (svc->ho_cfg) {
        return LV_OK;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = svc->fx->arena;
    cfg.cells = svc->fx->cells;
    cfg.gate = svc->fx->gate;
    cfg.faults = svc->fx->faults;
    cfg.max_handovers = 16u;
    if (hooks != NULL) {
        cfg.revalidate = hooks->revalidate;
        cfg.revalidate_ctx = hooks->revalidate_ctx;
        cfg.probe = hooks->probe;
        cfg.probe_ctx = hooks->probe_ctx;
        cfg.state_export = hooks->state_export;
        cfg.state_restore = hooks->state_restore;
        cfg.state_ctx = hooks->state_ctx;
    }
    err = svc->handover->configure(svc->handover->ctx, &cfg, diag);
    if (err == LV_OK) {
        svc->ho_cfg = 1;
    }
    return err;
}

lv_err m3_svc_cfg_lifecycle(m3_services *svc, lv_lifecycle_probe_fn probe,
                            void *probe_ctx, lv_lifecycle_observe_fn observe,
                            void *observe_ctx, lv_diag *diag) {
    lv_lifecycle_config cfg;
    lv_err err;
    if (svc->life_cfg) {
        return LV_OK;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = svc->fx->arena;
    cfg.cells = svc->fx->cells;
    cfg.gate = svc->fx->gate;
    cfg.faults = svc->fx->faults;
    cfg.probe = probe;
    cfg.probe_ctx = probe_ctx;
    cfg.observe = observe;
    cfg.observe_ctx = observe_ctx;
    cfg.max_tasks = 32u;
    cfg.max_transfers = 16u;
    cfg.max_ends = 16u;
    err = svc->lifecycle->configure(svc->lifecycle->ctx, &cfg, diag);
    if (err == LV_OK) {
        svc->life_cfg = 1;
    }
    return err;
}

lv_err m3_svc_cfg_guard(m3_services *svc, lv_diag *diag) {
    lv_retire_guard_config cfg;
    lv_err err;
    if (svc->guard_cfg) {
        return LV_OK;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = svc->fx->arena;
    cfg.cells = svc->fx->cells;
    cfg.max_holds = 128u;
    cfg.max_holders = 128u;
    err = svc->guard->configure(svc->guard->ctx, &cfg, diag);
    if (err == LV_OK) {
        svc->guard_cfg = 1;
    }
    return err;
}

lv_err m3_svc_cfg_unit(m3_services *svc, lv_diag *diag) {
    lv_unit_config cfg;
    lv_err err;
    if (svc->unit_cfg) {
        return LV_OK;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = svc->fx->arena;
    cfg.faults = svc->fx->faults;
    cfg.max_units = 128u;
    err = svc->unit->configure(svc->unit->ctx, &cfg, diag);
    if (err == LV_OK) {
        svc->unit_cfg = 1;
    }
    return err;
}

lv_err m3_make_cell(m3_fixture *fx, lv_cell_id parent, uint32_t roles,
                    uint32_t max_inflight, uint64_t quota_units,
                    lv_cell_id *out) {
    lv_cell_spec spec;
    lv_err err;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = LV_MODE_RESTRICTED;
    spec.roles = roles;
    spec.image_ref = 0u;
    spec.max_inflight = max_inflight;
    spec.quota_units = quota_units;
    err = lvmps_cell_core_add(fx->cells, &spec, out);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(fx->cells, out, LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(fx->cells, out, LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(fx->cells, out, LV_CELL_RUNNING);
    }
    return err;
}

lv_err m3_op(m3_fixture *fx, lv_op_id *out) {
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    return lvmps_gate_op_id(fx->gate, out);
}

lv_err m3_probe_zero(void *ctx, const lv_cell_id *cell,
                     lv_lifecycle_pending *out) {
    (void)ctx;
    (void)cell;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return LV_OK;
}

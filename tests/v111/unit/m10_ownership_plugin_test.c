/* M10 WP-10 kplug.resource wrapper unit test: the real kplug_resource.so is
 * loaded through the kernel plugin loader; descriptor/symbol/ops validation,
 * service open/close through the .so, a full acquire -> transfer -> confirm
 * flow, independent service instances from one wrapper mapping, unload/reload
 * giving a fresh wrapper lifetime, and init failing closed without a gate.
 */
#include "unit/m10_ownership_test_util.h"

#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>

#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR "build/linux/v111/kplug"
#endif

#define PT_PLUGIN_ID "kplug.resource"

static const char *pt_plugin_dir(void)
{
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    return (d != NULL && d[0] != '\0') ? d : LVMPS_V111_KPLUG_DIR;
}

static lv_err pt_loader(m10o_env *e, lv_mechanism_table *mech,
                        lv_plugin_loader **out_loader, int with_gate)
{
    lv_plugin_loader_config lcfg;
    memset(&mech[0], 0, sizeof(*mech));
    mech->api_version = LVMPS_MECHANISM_API_VERSION;
    mech->struct_size = (uint32_t)sizeof(*mech);
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = e->base.arena;
    lcfg.cells = e->base.cells;
    lcfg.handles = e->base.handles;
    lcfg.gate = with_gate != 0 ? e->base.gate : NULL;
    lcfg.faults = with_gate != 0 ? e->base.faults : NULL;
    lcfg.judge = e->base.judge;
    lcfg.mechanisms = mech;
    lcfg.issuance_domain = M1TY_DOMAIN;
    lcfg.max_plugins = 8u;
    return lvmps_plugin_loader_create(&lcfg, out_loader);
}

static lv_err pt_load(lv_plugin_loader *loader, const char *path,
                      lv_plugin_load_record *rec, lv_diag *diag)
{
    lv_plugin_load_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = PT_PLUGIN_ID;
    spec.expected_id_hash = lvmps_fnv1a64(PT_PLUGIN_ID, strlen(PT_PLUGIN_ID));
    spec.expected_version = 1u;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 4u;
    spec.cell_quota_units = 64u;
    memset(rec, 0, sizeof(*rec));
    return lvmps_plugin_loader_load(loader, path, &spec, rec, diag);
}

static const lv_ownership_ops *pt_resolve_ops(lv_plugin_loader *loader,
                                             uint64_t load_id, lv_err *out_err)
{
    void *sym = NULL;
    lv_err err = lvmps_plugin_loader_resolve(loader, load_id,
                                             LVMPS_OWNERSHIP_OPS_SYMBOL, &sym);
    *out_err = err;
    if (err != LV_OK || sym == NULL) {
        return NULL;
    }
    {
        const lv_ownership_ops *(*entry)(void) = NULL;
        _Static_assert(sizeof(entry) == sizeof(sym),
                       "function/data pointer size mismatch");
        memcpy(&entry, &sym, sizeof(entry));
        return entry();
    }
}

int main(void)
{
    m10o_result r;
    m10o_env e;
    lv_err err;
    lv_cell_id zero;
    lv_cell_id root;
    lv_cell_id c1;
    lv_cell_id c2;
    lv_ownership_owner o1;
    lv_ownership_owner o2;
    uint64_t h1;
    uint64_t h2;
    lv_mechanism_table mech;
    lv_plugin_loader *loader = NULL;
    lv_plugin_load_record rec;
    const lv_ownership_ops *ops = NULL;
    lv_ownership *own = NULL;
    lv_ownership *own2 = NULL;
    lv_ownership_config cfg;
    lv_ownership_acquire_request areq;
    lv_ownership_transfer_request treq;
    lv_ownership_transfer_confirm_request creq;
    lv_ownership_record r_out;
    lv_ownership_transfer tr;
    lv_ownership_write_check cw;
    lv_ownership_key key;
    char path[512];
    uint32_t i;
    void *sym = NULL;

    memset(&r, 0, sizeof(r));
    memset(&zero, 0, sizeof(zero));
    err = m10o_start(&e, 1);
    if (err == LV_OK) {
        err = m10o_add_cell(&e, zero, &root);
    }
    if (err == LV_OK) {
        err = m10o_add_cell(&e, root, &c1);
    }
    if (err == LV_OK) {
        err = m10o_add_cell(&e, root, &c2);
    }
    m10o_check(&r, "real_env_and_cells", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_plugin_test");
    }
    o1 = m10o_owner_cell(c1);
    o2 = m10o_owner_cell(c2);
    h1 = m10o_hash_cell(c1);
    h2 = m10o_hash_cell(c2);
    (void)snprintf(path, sizeof(path), "%s/kplug_resource.so",
                   pt_plugin_dir());
    err = pt_loader(&e, &mech, &loader, 1);
    m10o_check(&r, "plugin_loader_create", err == LV_OK && loader != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_plugin_test");
    }
    err = pt_load(loader, path, &rec, &e.diag);
    m10o_check(&r, "load_real_kplug_resource_so",
               err == LV_OK && rec.state == (uint32_t)LV_PLUGIN_ACTIVE &&
                   rec.plugin_id != NULL &&
                   strcmp(rec.plugin_id, PT_PLUGIN_ID) == 0 &&
                   rec.plugin_id_hash ==
                       lvmps_fnv1a64(PT_PLUGIN_ID, strlen(PT_PLUGIN_ID)) &&
                   rec.plugin_version == 1u,
               "err=%s state=%u id=%s detail=%s", lvmps_err_name(err),
               rec.state, rec.plugin_id != NULL ? rec.plugin_id : "?",
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (err != LV_OK) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_plugin_test");
    }
    ops = pt_resolve_ops(loader, rec.load_id, &err);
    m10o_check(&r, "resolve_ownership_ops_symbol",
               err == LV_OK && ops != NULL &&
                   ops->api_version == LVMPS_OWNERSHIP_API_VERSION &&
                   ops->struct_size == (uint32_t)sizeof(lv_ownership_ops) &&
                   ops->ctx != NULL && ops->open != NULL &&
                   ops->close != NULL && ops->acquire != NULL &&
                   ops->derive != NULL && ops->transfer_begin != NULL &&
                   ops->transfer_confirm != NULL && ops->end != NULL &&
                   ops->check_write != NULL && ops->obligation_add != NULL &&
                   ops->obligation_resolve != NULL && ops->get != NULL &&
                   ops->list != NULL && ops->get_transfer != NULL &&
                   ops->list_transfers != NULL &&
                   ops->list_obligations != NULL && ops->stats != NULL,
               "err=%s ops=%p", lvmps_err_name(err), (void *)ops);
    err = lvmps_plugin_loader_resolve(loader, rec.load_id,
                                      "lvmps_kernel_plugin_v1", &sym);
    if (err == LV_OK && sym != NULL) {
        const lv_kernel_plugin_desc *(*entry)(void) = NULL;
        const lv_kernel_plugin_desc *desc;
        memcpy(&entry, &sym, sizeof(entry));
        desc = entry();
        m10o_check(&r, "wrapper_descriptor_identity",
                   desc != NULL && desc->version == 1u &&
                       desc->plugin_id_hash ==
                           lvmps_fnv1a64(PT_PLUGIN_ID,
                                         strlen(PT_PLUGIN_ID)) &&
                       desc->abi_major == LVMPS_ABI_MAJOR &&
                       desc->abi_minor == LVMPS_ABI_MINOR &&
                       desc->init != NULL && desc->fini != NULL &&
                       desc->build_id != NULL,
                   "desc=%p", (const void *)desc);
    } else {
        m10o_check(&r, "wrapper_descriptor_identity", 0, "resolve err=%s",
                   lvmps_err_name(err));
    }
    if (ops == NULL) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_plugin_test");
    }

    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e.base.arena;
    cfg.cells = e.base.cells;
    cfg.gate = e.base.gate;
    cfg.faults = e.base.faults;
    cfg.types = e.base.ts;
    cfg.required_durability = (uint32_t)LV_AT0_CONTEXT;
    cfg.max_objects = 16u;
    cfg.max_obligations = 16u;
    cfg.max_transfers = 16u;
    cfg.clock = m10o_clock;
    err = ops->open(ops->ctx, &cfg, &own, &e.diag);
    m10o_check(&r, "open_service_through_so_ops", err == LV_OK && own != NULL,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (err != LV_OK) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_plugin_test");
    }
    memset(&areq, 0, sizeof(areq));
    areq.struct_size = (uint32_t)sizeof(areq);
    (void)m10o_op(&e, &areq.op);
    areq.actor = c1;
    areq.actor_id_hash = h1;
    areq.object_id = 1000u;
    areq.object_generation = 1u;
    areq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    areq.owner = o1;
    err = ops->acquire(own, &areq, &r_out, &e.diag);
    m10o_check(&r, "acquire_through_so_ops",
               err == LV_OK && r_out.owner.cell.instance == c1.instance,
               "err=%s", lvmps_err_name(err));
    memset(&treq, 0, sizeof(treq));
    treq.struct_size = (uint32_t)sizeof(treq);
    (void)m10o_op(&e, &treq.op);
    treq.actor = c1;
    treq.actor_id_hash = h1;
    treq.object_id = 1000u;
    treq.object_generation = 1u;
    treq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    treq.expected_ownership_generation = 1u;
    treq.receiver = o2;
    err = ops->transfer_begin(own, &treq, &tr, &e.diag);
    memset(&creq, 0, sizeof(creq));
    creq.struct_size = (uint32_t)sizeof(creq);
    (void)m10o_op(&e, &creq.op);
    creq.actor = c2;
    creq.actor_id_hash = h2;
    creq.transfer_id = tr.transfer_id;
    creq.expected_ownership_generation = 1u;
    creq.accept = 1u;
    err = err == LV_OK ? ops->transfer_confirm(own, &creq, &tr, &r_out, &e.diag)
                       : err;
    m10o_check(&r, "transfer_through_so_ops_moves_owner",
               err == LV_OK &&
                   r_out.owner.cell.instance == c2.instance &&
                   r_out.ownership_generation == 2u,
               "err=%s", lvmps_err_name(err));
    memset(&cw, 0, sizeof(cw));
    cw.struct_size = (uint32_t)sizeof(cw);
    (void)m10o_op(&e, &cw.op);
    cw.actor = c1;
    cw.actor_id_hash = h1;
    cw.object_id = 1000u;
    cw.object_generation = 1u;
    cw.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    cw.ownership_generation = 1u;
    err = ops->check_write(own, &cw, NULL, &e.diag);
    m10o_check(&r, "so_ops_old_owner_rejected", err == LV_E_OWNER_MISMATCH,
               "err=%s", lvmps_err_name(err));
    err = ops->close(own, &e.diag);
    m10o_check(&r, "close_service_through_so_ops", err == LV_OK,
               "err=%s", lvmps_err_name(err));
    own = NULL;

    /* one wrapper instance can open independent service instances */
    err = ops->open(ops->ctx, &cfg, &own, &e.diag);
    err = err == LV_OK ? ops->open(ops->ctx, &cfg, &own2, &e.diag) : err;
    m10o_check(&r, "two_independent_services_from_one_wrapper",
               err == LV_OK && own != NULL && own2 != NULL && own != own2,
               "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        memset(&key, 0, sizeof(key));
        key.struct_size = (uint32_t)sizeof(key);
        key.object_id = 1000u;
        key.object_generation = 1u;
        key.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        err = ops->get(own, &key, &r_out, &e.diag);
        m10o_check(&r, "fresh_service_has_no_prior_state",
                   err == LV_E_STALE_HANDLE, "err=%s", lvmps_err_name(err));
        areq.object_id = 1001u;
        err = ops->acquire(own2, &areq, &r_out, &e.diag);
        m10o_check(&r, "second_service_acquire_ok", err == LV_OK,
                   "err=%s", lvmps_err_name(err));
        (void)ops->close(own2, &e.diag);
        (void)ops->close(own, &e.diag);
        own = NULL;
        own2 = NULL;
    }
    err = lvmps_plugin_loader_unload(loader, rec.load_id, &e.diag);
    m10o_check(&r, "unload_kplug_resource", err == LV_OK, "err=%s detail=%s",
               lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    err = pt_load(loader, path, &rec, &e.diag);
    m10o_check(&r, "reload_kplug_resource_fresh_lifetime",
               err == LV_OK && rec.state == (uint32_t)LV_PLUGIN_ACTIVE,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (err == LV_OK) {
        const lv_ownership_ops *ops2 =
            pt_resolve_ops(loader, rec.load_id, &err);
        m10o_check(&r, "reload_resolves_fresh_ops",
                   err == LV_OK && ops2 != NULL &&
                       ops2->api_version == LVMPS_OWNERSHIP_API_VERSION,
                   "err=%s ops2=%p", lvmps_err_name(err), (const void *)ops2);
        if (ops2 != NULL) {
            err = ops2->open(ops2->ctx, &cfg, &own, &e.diag);
            m10o_check(&r, "reloaded_ops_open_ok",
                       err == LV_OK && own != NULL, "err=%s",
                       lvmps_err_name(err));
            if (own != NULL) {
                (void)ops2->close(own, &e.diag);
            }
        }
        (void)lvmps_plugin_loader_unload(loader, rec.load_id, &e.diag);
    }

    /* init fails closed when the gate is missing (plugin loader env) */
    {
        lv_plugin_loader *bad_loader = NULL;
        lv_plugin_load_record brec;
        lv_err berr = pt_loader(&e, &mech, &bad_loader, 0);
        if (berr == LV_OK) {
            berr = pt_load(bad_loader, path, &brec, &e.diag);
            m10o_check(&r, "wrapper_init_missing_gate_fails_closed",
                       berr == LV_E_NOT_READY &&
                           brec.state != (uint32_t)LV_PLUGIN_ACTIVE,
                       "err=%s state=%u", lvmps_err_name(berr), brec.state);
        } else {
            m10o_check(&r, "wrapper_init_missing_gate_fails_closed", 0,
                       "loader create err=%s", lvmps_err_name(berr));
        }
    }
    (void)i;
    m10o_stop(&e);
    return m10o_finish(&r, "m10_ownership_plugin_test");
}

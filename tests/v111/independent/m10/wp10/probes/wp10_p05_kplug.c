/* M10 WP-10 P05: real kplug.resource loader lifecycle, exported ops symbol,
 * manifest/loaded registration, multi-instance services, unload/reload, and
 * missing-gate / missing-dependency fail-closed at plugin init. */
#define _POSIX_C_SOURCE 200809L
#include "wp10_helpers.h"
#include <lvmps/kernel/ownership.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/plugin.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

static m10_ctx g;
typedef const void *(*ops_entry_fn)(void);
typedef const lv_kernel_plugin_desc *(*desc_entry_fn)(void);

static lv_err open_service(m10_fx *fx, const lv_ownership_ops *ops, lv_cell_id c1,
                           uint64_t object, lv_ownership_owner owner, lv_ownership **out,
                           lv_ownership_record *rec, lv_diag *d)
{
    lv_ownership_config cfg; lv_op_id op; lv_err rc;
    memset(&cfg, 0, sizeof(cfg)); cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = fx->arena; cfg.cells = fx->cells; cfg.gate = fx->gate; cfg.faults = fx->faults;
    cfg.types = fx->services.type_system; cfg.required_durability = (uint32_t)LV_AT0_CONTEXT;
    cfg.max_objects = 16u; cfg.max_obligations = 16u; cfg.max_transfers = 16u; cfg.clock = wp10_clock;
    memset(d, 0, sizeof(*d)); *out = NULL;
    rc = ops->open(ops->ctx, &cfg, out, d);
    if (rc != LV_OK || *out == NULL) return rc != LV_OK ? rc : LV_E_NOT_READY;
    { (void)lvmps_gate_op_id(fx->gate, &op);
      lv_ownership_acquire_request ar; memset(&ar, 0, sizeof(ar)); ar.struct_size = (uint32_t)sizeof(ar);
      ar.op = op; ar.actor = c1; ar.actor_id_hash = owner.owner_id_hash; ar.object_id = object;
      ar.object_generation = 1u; ar.dimension = LV_OWNERSHIP_DIM_RESOURCE; ar.owner = owner;
      memset(d, 0, sizeof(*d)); memset(rec, 0, sizeof(*rec));
      rc = ops->acquire(*out, &ar, rec, d); }
    return rc;
}

int main(void)
{
    m10_fx fx; lv_diag d; lv_err rc; lv_cell_id c1, c2, zero;
    char path[900]; const char *dir;
    lv_plugin_load_spec spec; lv_plugin_load_record rec, grec; uint64_t load1 = 0u, load2 = 0u;
    void *p = NULL; const lv_ownership_ops *ops = NULL;
    m10_init(&g, "M10-WP10-P05", "real-abi");
    memset(&zero, 0, sizeof(zero)); memset(&fx, 0, sizeof(fx)); lvmps_diag_clear(&d);
    rc = m10_fx_start(&fx, NULL, &d);
    if (rc != LV_OK) { m10_blocked(&g, "environment.boot", "m10_fx_start rc=%d", (int)rc); return m10_finish(&g); }
    if (m10_cell(&fx, zero, 0u, 16u, 4096u, &c1) != LV_OK ||
        m10_cell(&fx, zero, 0u, 16u, 4096u, &c2) != LV_OK) {
        m10_blocked(&g, "environment.cells", "cell create failed"); return m10_finish(&g);
    }
    /* manifest registration: declared, available, not required, exact identity/artifact/symbol */
    {
        const lv_kernel_plugin_manifest_entry *me = NULL; uint32_t mn = 0u, i; int found = 0;
        memset(&d, 0, sizeof(d)); rc = lvmps_kernel_plugin_manifest(&me, &mn);
        m10_check(&g, "manifest.api_ok", rc == LV_OK && me != NULL && mn > 0u, "rc=%d count=%u", (int)rc, mn);
        for (i = 0u; i < mn; i++) {
            if (me[i].id == (uint32_t)LV_INIT_RESOURCE) {
                found = 1;
                m10_check(&g, "manifest.resource_declared_available_not_required",
                          strcmp(me[i].plugin_id, "kplug.resource") == 0 &&
                          me[i].plugin_id_hash == lvmps_fnv1a64("kplug.resource", strlen("kplug.resource")) &&
                          me[i].expected_version == 1u &&
                          me[i].plugin_class == (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN &&
                          (me[i].flags & LV_KPLUG_MANIFEST_FLAG_AVAILABLE) != 0u &&
                          (me[i].flags & LV_KPLUG_MANIFEST_FLAG_REQUIRED) == 0u &&
                          (me[i].flags & LV_KPLUG_MANIFEST_FLAG_OPTIONAL) == 0u &&
                          me[i].artifact_name != NULL && strcmp(me[i].artifact_name, "kplug_resource.so") == 0 &&
                          me[i].ops_symbol != NULL && strcmp(me[i].ops_symbol, LVMPS_OWNERSHIP_OPS_SYMBOL) == 0,
                          "id=%s hash=%llx ver=%u flags=0x%x artifact=%s symbol=%s", me[i].plugin_id,
                          (unsigned long long)me[i].plugin_id_hash, me[i].expected_version, me[i].flags,
                          me[i].artifact_name ? me[i].artifact_name : "NULL",
                          me[i].ops_symbol ? me[i].ops_symbol : "NULL");
            }
        }
        m10_check(&g, "manifest.resource_entry_present", found == 1, "found=%d", found);
    }
    dir = fx.plugin_dir; (void)snprintf(path, sizeof(path), "%s/kplug_resource.so", dir);
    /* real loader load */
    memset(&spec, 0, sizeof(spec)); spec.role = LV_PLUGIN_ROLE_KERNEL;
    spec.expected_id = "kplug.resource";
    spec.expected_id_hash = lvmps_fnv1a64("kplug.resource", strlen("kplug.resource"));
    spec.expected_version = 1u; spec.cell_max_inflight = 8u; spec.cell_quota_units = 4096u;
    memset(&rec, 0, sizeof(rec)); memset(&d, 0, sizeof(d));
    rc = lvmps_plugin_loader_load(fx.loader, path, &spec, &rec, &d);
    load1 = rec.load_id;
    m10_check(&g, "kplug.loader_load_active_identity", rc == LV_OK && rec.load_id != 0u &&
              rec.state == LV_PLUGIN_ACTIVE && rec.plugin_id != NULL && strcmp(rec.plugin_id, "kplug.resource") == 0 &&
              rec.plugin_id_hash == spec.expected_id_hash && rec.plugin_version == 1u &&
              rec.kind == (uint32_t)LV_KPLUG_KIND_GENERIC && lvmps_cell_id_valid(rec.cell),
              "rc=%d load=%llu state=%u ver=%u kind=%u", (int)rc, (unsigned long long)rec.load_id, rec.state,
              rec.plugin_version, rec.kind);
    if (rc != LV_OK) { m10_blocked(&g, "kplug.load", "load failed rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL"); return m10_finish(&g); }
    /* loaded snapshot: resource entry ACTIVE + manifest_matches=1, no mismatch/unlisted flags */
    {
        lv_kernel_plugin_loaded_entry le[64]; uint32_t cnt = 0u, i; int found = 0;
        memset(le, 0, sizeof(le)); memset(&d, 0, sizeof(d));
        rc = lvmps_kernel_plugin_loaded_snapshot(fx.loader, le, 64u, &cnt, &d);
        for (i = 0u; i < cnt && i < 64u; i++) {
            if (le[i].load_id == load1) {
                found = 1;
                m10_check(&g, "kplug.loaded_snapshot_matches_manifest", le[i].id == (uint32_t)LV_INIT_RESOURCE &&
                          le[i].state == LV_PLUGIN_ACTIVE && le[i].manifest_matches == 1u && le[i].flags == 0u &&
                          le[i].plugin_version == le[i].manifest_expected_version &&
                          le[i].plugin_id != NULL && strcmp(le[i].plugin_id, "kplug.resource") == 0,
                          "id=%u state=%u flags=0x%x matches=%u ver=%u/%u", le[i].id, le[i].state, le[i].flags,
                          le[i].manifest_matches, le[i].plugin_version, le[i].manifest_expected_version);
            }
        }
        m10_check(&g, "kplug.loaded_snapshot_lists_load_id", found == 1, "found=%d count=%u rc=%d detail=%s", found, cnt, (int)rc, d.detail ? d.detail : "NULL");
    }
    /* resolve exported ops symbol through the real loader; verify ops surface */
    memset(&d, 0, sizeof(d));
    rc = lvmps_plugin_loader_resolve(fx.loader, load1, LVMPS_OWNERSHIP_OPS_SYMBOL, &p);
    m10_check(&g, "kplug.resolve_ops_symbol", rc == LV_OK && p != NULL, "rc=%d p=%p", (int)rc, p);
    if (rc == LV_OK && p != NULL) {
        ops_entry_fn fn = (ops_entry_fn)p; ops = (const lv_ownership_ops *)fn();
    }
    m10_check(&g, "kplug.ops_table_valid_and_complete", ops != NULL &&
              ops->api_version == LVMPS_OWNERSHIP_API_VERSION && ops->struct_size == (uint32_t)sizeof(lv_ownership_ops) &&
              ops->ctx != NULL && ops->open && ops->close && ops->acquire && ops->derive && ops->transfer_begin &&
              ops->transfer_confirm && ops->end && ops->check_write && ops->obligation_add && ops->obligation_resolve &&
              ops->get && ops->list && ops->get_transfer && ops->list_transfers && ops->list_obligations && ops->stats,
              "ops=%p api=%u size=%u", (const void *)ops, ops ? ops->api_version : 0u, ops ? ops->struct_size : 0u);
    if (ops != NULL) {
        void *other = NULL;
        memset(&d, 0, sizeof(d)); rc = lvmps_plugin_loader_resolve(fx.loader, load1, "wp10.no_such_symbol", &other);
        m10_check(&g, "kplug.resolve_unknown_symbol_rejected", rc == LV_E_OUT_OF_SCOPE && other == NULL,
                  "rc=%d reason=%d detail=%s", (int)rc, (int)d.reason, d.detail ? d.detail : "NULL");
        /* one wrapper mapping opens independent services */
        {
            lv_ownership *o1 = NULL, *o2 = NULL; lv_ownership_record r1, r2; lv_diag d1, d2;
            lv_ownership_owner oc1 = wp10_owner_cell(c1), oc2 = wp10_owner_cell(c2);
            memset(&d1, 0, sizeof(d1)); memset(&d2, 0, sizeof(d2));
            int rc1 = (int)open_service(&fx, ops, c1, 9001u, oc1, &o1, &r1, &d1);
            int rc2 = (int)open_service(&fx, ops, c2, 9001u, oc2, &o2, &r2, &d2);
            m10_check(&g, "kplug.two_service_instances_same_key_independent", rc1 == LV_OK && rc2 == LV_OK &&
                      o1 != NULL && o2 != NULL && o1 != o2 && r1.record_id == 1u && r2.record_id == 1u &&
                      wp10_owner_eq(&r1.owner, &oc1) && wp10_owner_eq(&r2.owner, &oc2),
                      "rc1=%d rc2=%d r1owner=%llu r2owner=%llu", rc1, rc2,
                      (unsigned long long)r1.owner.owner_id_hash, (unsigned long long)r2.owner.owner_id_hash);
            if (o1 != NULL) { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)ops->close(o1, &cd); o1 = NULL; }
            if (o2 != NULL) {
                lv_ownership_record q; lv_ownership_key k = wp10_key(9001u, 1u, LV_OWNERSHIP_DIM_RESOURCE);
                memset(&q, 0, sizeof(q)); lv_diag gd; memset(&gd, 0, sizeof(gd));
                int grc = (int)ops->get(o2, &k, &q, &gd);
                m10_check(&g, "kplug.closing_one_instance_leaves_other_intact", grc == LV_OK &&
                          wp10_owner_eq(&q.owner, &oc2) && q.record_id == 1u, "get=%d", grc);
                { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)ops->close(o2, &cd); }
            }
        }
    }
    /* unload: fini succeeds -> UNLOADED; resolve refused; reload gives a fresh ACTIVE record */
    memset(&d, 0, sizeof(d)); rc = lvmps_plugin_loader_unload(fx.loader, load1, &d);
    m10_check(&g, "kplug.unload_ok", rc == LV_OK, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&grec, 0, sizeof(grec)); (void)lvmps_plugin_loader_get(fx.loader, load1, &grec);
    m10_check(&g, "kplug.unload_record_state_unloaded", grec.state == LV_PLUGIN_UNLOADED, "state=%u", grec.state);
    p = NULL; memset(&d, 0, sizeof(d)); rc = lvmps_plugin_loader_resolve(fx.loader, load1, LVMPS_OWNERSHIP_OPS_SYMBOL, &p);
    m10_check(&g, "kplug.resolve_after_unload_not_ready", rc == LV_E_NOT_READY && p == NULL, "rc=%d", (int)rc);
    memset(&rec, 0, sizeof(rec)); memset(&d, 0, sizeof(d));
    rc = lvmps_plugin_loader_load(fx.loader, path, &spec, &rec, &d); load2 = rec.load_id;
    m10_check(&g, "kplug.reload_new_active_load_id", rc == LV_OK && rec.state == LV_PLUGIN_ACTIVE &&
              load2 != 0u && load2 != load1, "rc=%d load1=%llu load2=%llu state=%u", (int)rc,
              (unsigned long long)load1, (unsigned long long)load2, rec.state);
    p = NULL; memset(&d, 0, sizeof(d)); rc = lvmps_plugin_loader_resolve(fx.loader, load2, LVMPS_OWNERSHIP_OPS_SYMBOL, &p);
    if (rc == LV_OK && p != NULL) { ops_entry_fn fn = (ops_entry_fn)p; ops = (const lv_ownership_ops *)fn(); }
    m10_check(&g, "kplug.reload_ops_usable", rc == LV_OK && ops != NULL && ops->acquire != NULL, "rc=%d", (int)rc);
    if (ops != NULL) {
        lv_ownership *o = NULL; lv_ownership_record rr; lv_diag d2;
        memset(&d2, 0, sizeof(d2));
        int orc = (int)open_service(&fx, ops, c1, 9002u, wp10_owner_cell(c1), &o, &rr, &d2);
        m10_check(&g, "kplug.reload_service_acquire", orc == LV_OK && rr.record_id != 0u, "rc=%d", orc);
        if (o != NULL) { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)ops->close(o, &cd); }
    }
    memset(&d, 0, sizeof(d)); rc = lvmps_plugin_loader_unload(fx.loader, load2, &d);
    m10_check(&g, "kplug.second_unload_ok", rc == LV_OK, "rc=%d", (int)rc);
    /* direct dlopen: missing gate/cells/faults/arena => init NOT_READY; ops symbol NULL; valid env works */
    {
        void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (h == NULL) { m10_check(&g, "kplug.dlopen_direct", 0, "dlopen: %s", dlerror()); }
        else {
            desc_entry_fn dfn = (desc_entry_fn)dlsym(h, "lvmps_kernel_plugin_v1");
            ops_entry_fn sfn = (ops_entry_fn)dlsym(h, LVMPS_OWNERSHIP_OPS_SYMBOL);
            const lv_kernel_plugin_desc *desc = dfn != NULL ? dfn() : NULL;
            m10_check(&g, "kplug.direct_desc_exports", desc != NULL && sfn != NULL && desc->api_version == LVMPS_KERNEL_PLUGIN_API_VERSION &&
                      desc->kind == (uint32_t)LV_KPLUG_KIND_GENERIC && desc->version == 1u &&
                      desc->plugin_id != NULL && strcmp(desc->plugin_id, "kplug.resource") == 0 &&
                      desc->plugin_id_hash == lvmps_fnv1a64("kplug.resource", strlen("kplug.resource")) &&
                      desc->abi_major == LVMPS_ABI_MAJOR && desc->abi_minor == LVMPS_ABI_MINOR &&
                      desc->required_mechanisms == 0u && desc->dependency_count == 0u &&
                      desc->build_id != NULL && strstr(desc->build_id, "ownership") != NULL,
                      "desc=%p sym=%p", (const void *)desc, (const void *)sfn);
            if (desc != NULL && sfn != NULL) {
                int miss;
                m10_check(&g, "kplug.ops_symbol_null_before_init", sfn() == NULL, "before init");
                for (miss = 0; miss < 4; miss++) {
                    lv_kernel_plugin_env env; void *state = (void *)(uintptr_t)0x1; lv_err irc;
                    memset(&env, 0, sizeof(env)); env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
                    env.struct_size = (uint32_t)sizeof(env); env.arena = fx.arena; env.cells = fx.cells;
                    env.gate = fx.gate; env.faults = fx.faults;
                    if (miss == 0) { env.gate = NULL; }
                    if (miss == 1) { env.cells = NULL; }
                    if (miss == 2) { env.faults = NULL; }
                    if (miss == 3) { env.arena = NULL; }
                    irc = desc->init(&env, &state);
                    m10_check(&g, miss == 0 ? "kplug.init_missing_gate_not_ready" :
                                      miss == 1 ? "kplug.init_missing_cells_not_ready" :
                                      miss == 2 ? "kplug.init_missing_faults_not_ready" :
                                                  "kplug.init_missing_arena_not_ready",
                              irc == LV_E_NOT_READY && state == NULL, "rc=%d state=%p", (int)irc, state);
                    m10_check(&g, miss == 0 ? "kplug.missing_gate_no_ops_exported" : "kplug.missing_dep_no_ops_exported",
                              sfn() == NULL, "ops after failed init=%p", (const void *)sfn());
                }
                {
                    lv_kernel_plugin_env env; void *state = NULL; lv_err irc; const lv_ownership_ops *dops;
                    memset(&env, 0, sizeof(env)); env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
                    env.struct_size = (uint32_t)sizeof(env); env.arena = fx.arena; env.cells = fx.cells;
                    env.gate = fx.gate; env.faults = fx.faults; env.plugin_id = "kplug.resource";
                    irc = desc->init(&env, &state);
                    dops = sfn();
                    m10_check(&g, "kplug.direct_init_valid_env_ok", irc == LV_OK && state != NULL && dops != NULL &&
                              dops->api_version == LVMPS_OWNERSHIP_API_VERSION &&
                              dops->struct_size == (uint32_t)sizeof(lv_ownership_ops), "rc=%d", (int)irc);
                    if (irc == LV_OK && dops != NULL) {
                        lv_ownership *o = NULL; lv_ownership_record rr; lv_diag d2;
                        memset(&d2, 0, sizeof(d2));
                        int orc = (int)open_service(&fx, dops, c1, 9003u, wp10_owner_cell(c1), &o, &rr, &d2);
                        m10_check(&g, "kplug.direct_init_ops_open_acquire", orc == LV_OK && rr.record_id != 0u, "rc=%d", orc);
                        if (o != NULL) { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)dops->close(o, &cd); }
                        memset(&d, 0, sizeof(d));
                        irc = desc->fini(state);
                        m10_check(&g, "kplug.direct_fini_ok_ops_cleared", irc == LV_OK && sfn() == NULL, "rc=%d ops=%p",
                                  (int)irc, (const void *)sfn());
                    }
                }
            }
            (void)dlclose(h);
        }
    }
    return m10_finish(&g);
}

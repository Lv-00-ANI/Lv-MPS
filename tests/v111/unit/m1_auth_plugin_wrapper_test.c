/* M1.C kernel_auth wrapper unit test: real kplug_kernel_auth.so loaded via the
 * kernel plugin loader, descriptor/ops validation, resolve error mapping,
 * reload gives a fresh service lifetime, and init fails closed with no gate.
 */
#include "m1_auth_test_util.h"

static int allow_once(m1au_result *r, m1au_env *e, const char *name,
                      lv_cell_id actor, uint32_t tag, uint64_t epoch,
                      uint64_t sgen, uint64_t bgen, uint64_t tgen,
                      uint64_t authver) {
    lv_handle target;
    lv_gate_request req;
    m1au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err = m1au_issue(e, actor, tag, &target);
    if (err == LV_OK) {
        err = m1au_request(e, actor, target, tag, (uint32_t)LV_EFFECT_NONE, 0u,
                           &req);
    }
    if (err == LV_OK) {
        m1au_fill_versions(&req, epoch, sgen, bgen, tgen, authver);
        err = m1au_invoke(e, &req, &obs, &report, &diag);
    }
    int ok = err == LV_OK && obs.calls == 1 && obs.effects == 1;
    m1au_check(r, name, ok, "err=%s calls=%d", lvmps_err_name(err), obs.calls);
    return ok;
}

int main(void) {
    m1au_result r;
    m1au_env e;
    lv_err err;
    memset(&r, 0, sizeof(r));

    err = m1au_start(&e, LV_GATE_REQUIRE_AUTH, 64u);
    m1au_check(&r, "descriptor_and_ops",
               err == LV_OK && e.ops != NULL &&
                   e.rec.state == (uint32_t)LV_PLUGIN_ACTIVE &&
                   e.rec.plugin_version == M1AU_PLUGIN_VERSION &&
                   e.rec.plugin_id != NULL &&
                   strcmp(e.rec.plugin_id, M1AU_PLUGIN_ID) == 0 &&
                   e.rec.plugin_id_hash ==
                       lvmps_fnv1a64(M1AU_PLUGIN_ID, strlen(M1AU_PLUGIN_ID)) &&
                   e.ops->api_version == LVMPS_KERNEL_AUTH_API_VERSION &&
                   e.ops->struct_size == (uint32_t)sizeof(lv_kernel_auth_ops) &&
                   e.ops->ctx != NULL,
               "err=%s state=%u id=%s", lvmps_err_name(err), e.rec.state,
               e.rec.plugin_id ? e.rec.plugin_id : "?");
    if (err != LV_OK) {
        return m1au_finish(&r, "auth_plugin_wrapper_test");
    }
    {
        void *sym = NULL;
        lv_err miss = lvmps_plugin_loader_resolve(e.loader, e.rec.load_id,
                                                  "lvmps_no_such_symbol_v1",
                                                  &sym);
        lv_err stale = lvmps_plugin_loader_resolve(
            e.loader, UINT64_C(0xFFFFFF), M1AU_OPS_SYMBOL, &sym);
        lv_err badargs = lvmps_plugin_loader_resolve(e.loader, e.rec.load_id,
                                                     NULL, &sym);
        m1au_check(&r, "resolve_error_mapping",
                   miss == LV_E_OUT_OF_SCOPE && stale == LV_E_STALE_HANDLE &&
                       badargs == LV_E_INTERNAL,
                   "missing=%s stale=%s null=%s", lvmps_err_name(miss),
                   lvmps_err_name(stale), lvmps_err_name(badargs));
    }

    /* Bind, allow, unload (fini), then reload: fresh lifetime. */
    lv_cell_id task1, task2;
    lv_auth_binding_record b1, b2;
    memset(&b1, 0, sizeof(b1));
    memset(&b2, 0, sizeof(b2));
    err = m1au_make_task(&e, 8u, 2u, &task1);
    if (err == LV_OK) {
        err = m1au_bind(&e, task1, 3u, 1u, 1u, &b1);
    }
    if (err == LV_OK) {
        err = m1au_set_versions(&e, task1, 1u, 1u, 1u, 1u, b1.auth_version);
    }
    if (err == LV_OK) {
        allow_once(&r, &e, "first_lifetime_allowed", task1, 0x3111u, 1u, 1u, 1u,
                   1u, b1.auth_version);
    } else {
        m1au_check(&r, "first_lifetime_allowed", 0, "err=%s",
                   lvmps_err_name(err));
    }
    err = m1au_stop(&e);
    m1au_check(&r, "first_stop_clean", err == LV_OK, "err=%s",
               lvmps_err_name(err));

    err = m1au_start(&e, LV_GATE_REQUIRE_AUTH, 64u);
    m1au_check(&r, "reload_active", err == LV_OK && e.ops != NULL, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        err = m1au_make_task(&e, 8u, 2u, &task2);
        if (err == LV_OK) {
            lv_auth_binding_record g;
            memset(&g, 0, sizeof(g));
            lv_err ge = e.ops->get_binding(e.ops->ctx, &task2, &g, &e.diag);
            lv_err be = m1au_bind(&e, task2, 4u, 2u, 2u, &b2);
            m1au_check(&r, "reload_fresh_lifetime",
                       ge == LV_E_NOT_READY && be == LV_OK &&
                           b2.auth_version == 1u,
                       "get=%s bind=%s authv=%llu", lvmps_err_name(ge),
                       lvmps_err_name(be),
                       (unsigned long long)b2.auth_version);
            if (be == LV_OK) {
                lv_err se = m1au_set_versions(&e, task2, 1u, 1u, 2u, 2u,
                                              b2.auth_version);
                if (se == LV_OK) {
                    allow_once(&r, &e, "second_lifetime_allowed", task2,
                               0x3111u, 1u, 1u, 2u, 2u, b2.auth_version);
                } else {
                    m1au_check(&r, "second_lifetime_allowed", 0,
                               "set_versions err=%s", lvmps_err_name(se));
                }
            }
        }
        err = m1au_stop(&e);
        m1au_check(&r, "second_stop_clean", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
    }

    /* Missing gate: wrapper init fails closed and the loader stores a FAILED
     * record (no ACTIVE half-initialized plugin). Uses a copied .so path. */
    {
        char tmpsrc[64];
        char path[M1AU_PATH_MAX];
        void *mem;
        lv_arena *arena;
        lv_handle_table *handles;
        lv_cell_core *cells;
        lv_mechanism_table mech;
        lv_plugin_loader *loader;
        lv_plugin_load_record rec;
        lv_plugin_load_spec spec;
        lv_diag diag;
        lv_handle_config hcfg;
        lv_cell_core_config ccfg;
        lv_plugin_loader_config lcfg;
        lv_err e1;
        uint32_t count = 0u;

        if (m1au_copy_plugin("kplug_kernel_auth.so", tmpsrc, sizeof(tmpsrc)) !=
            0) {
            m1au_check(&r, "missing_gate_init_fails_closed", 0, "copy failed");
        } else {
            (void)snprintf(path, sizeof(path), "%s", tmpsrc);
            mem = aligned_alloc(64u, 1024u * 1024u);
            e1 = mem == NULL ? LV_E_ARENA_FULL
                             : lvmps_arena_create(mem, 1024u * 1024u, &arena);
            memset(&hcfg, 0, sizeof(hcfg));
            hcfg.issuance_domain = M1AU_DOMAIN;
            hcfg.boot_generation = lvmps_boot_generation();
            hcfg.pool_epoch = 1u;
            hcfg.capacity = 16u;
            if (e1 == LV_OK) {
                e1 = lvmps_handle_table_create(arena, &hcfg, &handles);
            }
            memset(&ccfg, 0, sizeof(ccfg));
            ccfg.arena = arena;
            ccfg.realm = M1AU_REALM;
            ccfg.max_cells = 16u;
            if (e1 == LV_OK) {
                e1 = lvmps_cell_core_create(&ccfg, &cells);
            }
            memset(&mech, 0, sizeof(mech));
            mech.api_version = LVMPS_MECHANISM_API_VERSION;
            mech.struct_size = (uint32_t)sizeof(mech);
            memset(&lcfg, 0, sizeof(lcfg));
            lcfg.arena = arena;
            lcfg.cells = cells;
            lcfg.handles = handles;
            lcfg.gate = NULL; /* missing gate */
            lcfg.faults = NULL;
            lcfg.judge = NULL;
            lcfg.mechanisms = &mech;
            lcfg.issuance_domain = M1AU_DOMAIN;
            lcfg.max_plugins = 4u;
            if (e1 == LV_OK) {
                e1 = lvmps_plugin_loader_create(&lcfg, &loader);
            }
            memset(&spec, 0, sizeof(spec));
            spec.expected_id = M1AU_PLUGIN_ID;
            spec.expected_id_hash =
                lvmps_fnv1a64(M1AU_PLUGIN_ID, strlen(M1AU_PLUGIN_ID));
            spec.expected_version = M1AU_PLUGIN_VERSION;
            spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
            spec.cell_max_inflight = 4u;
            spec.cell_quota_units = 64u;
            memset(&rec, 0, sizeof(rec));
            memset(&diag, 0, sizeof(diag));
            if (e1 == LV_OK) {
                e1 = lvmps_plugin_loader_load(loader, path, &spec, &rec, &diag);
            }
            (void)lvmps_plugin_loader_count(loader, &count);
            m1au_check(&r, "missing_gate_init_fails_closed",
                       e1 == LV_E_NOT_READY &&
                           rec.state == (uint32_t)LV_PLUGIN_FAILED &&
                           rec.last_error == LV_E_NOT_READY && count == 1u,
                       "err=%s state=%u last=%s count=%u", lvmps_err_name(e1),
                       rec.state, lvmps_err_name(rec.last_error), count);
            (void)unlink(tmpsrc);
            free(mem);
        }
    }
    return m1au_finish(&r, "auth_plugin_wrapper_test");
}

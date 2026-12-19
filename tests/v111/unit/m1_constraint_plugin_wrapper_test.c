/* M1.C constraint wrapper unit test: real kplug_constraint.so loaded via the
 * kernel plugin loader, descriptor/ops validation, resolve error mapping,
 * reload gives a fresh service lifetime, and init fails closed with no gate.
 */
#include "m1_constraint_test_util.h"

int main(void) {
    m1cu_result r;
    m1cu_env e;
    lv_err err;
    memset(&r, 0, sizeof(r));

    err = m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 64u);
    m1cu_check(&r, "descriptor_and_ops",
               err == LV_OK && e.ops != NULL &&
                   e.rec.state == (uint32_t)LV_PLUGIN_ACTIVE &&
                   e.rec.plugin_version == M1CU_PLUGIN_VERSION &&
                   e.rec.plugin_id != NULL &&
                   strcmp(e.rec.plugin_id, M1CU_PLUGIN_ID) == 0 &&
                   e.rec.plugin_id_hash ==
                       lvmps_fnv1a64(M1CU_PLUGIN_ID, strlen(M1CU_PLUGIN_ID)) &&
                   e.ops->api_version == LVMPS_CONSTRAINT_API_VERSION &&
                   e.ops->struct_size == (uint32_t)sizeof(lv_constraint_ops) &&
                   e.ops->ctx != NULL,
               "err=%s state=%u id=%s", lvmps_err_name(err), e.rec.state,
               e.rec.plugin_id ? e.rec.plugin_id : "?");
    if (err != LV_OK) {
        return m1cu_finish(&r, "constraint_plugin_wrapper_test");
    }
    {
        void *sym = NULL;
        lv_err miss = lvmps_plugin_loader_resolve(e.loader, e.rec.load_id,
                                                  "lvmps_no_such_symbol_v1",
                                                  &sym);
        lv_err stale = lvmps_plugin_loader_resolve(
            e.loader, UINT64_C(0xFFFFFF), M1CU_OPS_SYMBOL, &sym);
        lv_err badargs = lvmps_plugin_loader_resolve(e.loader, e.rec.load_id,
                                                     NULL, &sym);
        m1cu_check(&r, "resolve_error_mapping",
                   miss == LV_E_OUT_OF_SCOPE && stale == LV_E_STALE_HANDLE &&
                       badargs == LV_E_INTERNAL,
                   "missing=%s stale=%s null=%s", lvmps_err_name(miss),
                   lvmps_err_name(stale), lvmps_err_name(badargs));
    }

    /* Compile/install/allow, unload, reload: fresh lifetime with view ids
     * restarting at 1 and no bindings retained. */
    lv_cell_id task1, task2;
    lv_allow_entry allow = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3311u, 0u);
    lv_allow_view_info v1, v2;
    lv_allow_binding b1, b2;
    memset(&v1, 0, sizeof(v1));
    memset(&v2, 0, sizeof(v2));
    memset(&b1, 0, sizeof(b1));
    memset(&b2, 0, sizeof(b2));
    err = m1cu_make_task(&e, 8u, 2u, &task1);
    if (err == LV_OK) {
        err = m1cu_compile(&e, &allow, 1u, &v1);
    }
    if (err == LV_OK) {
        err = m1cu_install(&e, task1, &v1, &b1);
    }
    if (err == LV_OK) {
        err = m1cu_set_versions(&e, task1, b1.view_epoch,
                                b1.constraint_version);
    }
    m1cu_check(&r, "first_lifetime_setup",
               err == LV_OK && v1.view_id == 1u && v1.view_version == 1u,
               "err=%s id=%llu ver=%llu", lvmps_err_name(err),
               (unsigned long long)v1.view_id,
               (unsigned long long)v1.view_version);
    err = m1cu_stop(&e);
    m1cu_check(&r, "first_stop_clean", err == LV_OK, "err=%s",
               lvmps_err_name(err));

    err = m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 64u);
    m1cu_check(&r, "reload_active", err == LV_OK && e.ops != NULL, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        err = m1cu_make_task(&e, 8u, 2u, &task2);
        if (err == LV_OK) {
            lv_allow_binding g;
            memset(&g, 0, sizeof(g));
            lv_err ge = e.ops->get_binding(e.ops->ctx, &task2, &g, &e.diag);
            lv_err ce = m1cu_compile(&e, &allow, 1u, &v2);
            m1cu_check(&r, "reload_fresh_lifetime",
                       ge == LV_E_NOT_READY && ce == LV_OK && v2.view_id == 1u &&
                           v2.view_version == 1u,
                       "get=%s compile=%s id=%llu ver=%llu",
                       lvmps_err_name(ge), lvmps_err_name(ce),
                       (unsigned long long)v2.view_id,
                       (unsigned long long)v2.view_version);
            if (ce == LV_OK) {
                lv_err ie = m1cu_install(&e, task2, &v2, &b2);
                lv_err se = ie == LV_OK
                                ? m1cu_set_versions(&e, task2, b2.view_epoch,
                                                    b2.constraint_version)
                                : ie;
                if (se == LV_OK) {
                    lv_handle target;
                    lv_gate_request req;
                    m1cu_target_obs obs;
                    lv_finish_report report;
                    lv_diag diag;
                    lv_err ee = m1cu_issue(&e, task2, 0x3311u, &target);
                    if (ee == LV_OK) {
                        ee = m1cu_request(&e, task2, target, 0x3311u,
                                          (uint32_t)LV_EFFECT_NONE, 0u, &req);
                    }
                    if (ee == LV_OK) {
                        m1cu_fill_versions(&req, b2.view_epoch,
                                           b2.constraint_version);
                        ee = m1cu_invoke(&e, &req, &obs, &report, &diag);
                    }
                    m1cu_check(&r, "second_lifetime_allowed",
                               ee == LV_OK && obs.calls == 1,
                               "err=%s calls=%d", lvmps_err_name(ee),
                               obs.calls);
                } else {
                    m1cu_check(&r, "second_lifetime_allowed", 0,
                               "install/set_versions err=%s",
                               lvmps_err_name(se));
                }
            }
        }
        err = m1cu_stop(&e);
        m1cu_check(&r, "second_stop_clean", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
    }

    /* Missing gate: init fails closed; loader records FAILED (no ACTIVE). */
    {
        char tmpsrc[64];
        char path[M1CU_PATH_MAX];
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

        if (m1cu_copy_plugin("kplug_constraint.so", tmpsrc, sizeof(tmpsrc)) !=
            0) {
            m1cu_check(&r, "missing_gate_init_fails_closed", 0, "copy failed");
        } else {
            (void)snprintf(path, sizeof(path), "%s", tmpsrc);
            mem = aligned_alloc(64u, 1024u * 1024u);
            e1 = mem == NULL ? LV_E_ARENA_FULL
                             : lvmps_arena_create(mem, 1024u * 1024u, &arena);
            memset(&hcfg, 0, sizeof(hcfg));
            hcfg.issuance_domain = M1CU_DOMAIN;
            hcfg.boot_generation = lvmps_boot_generation();
            hcfg.pool_epoch = 1u;
            hcfg.capacity = 16u;
            if (e1 == LV_OK) {
                e1 = lvmps_handle_table_create(arena, &hcfg, &handles);
            }
            memset(&ccfg, 0, sizeof(ccfg));
            ccfg.arena = arena;
            ccfg.realm = M1CU_REALM;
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
            lcfg.issuance_domain = M1CU_DOMAIN;
            lcfg.max_plugins = 4u;
            if (e1 == LV_OK) {
                e1 = lvmps_plugin_loader_create(&lcfg, &loader);
            }
            memset(&spec, 0, sizeof(spec));
            spec.expected_id = M1CU_PLUGIN_ID;
            spec.expected_id_hash =
                lvmps_fnv1a64(M1CU_PLUGIN_ID, strlen(M1CU_PLUGIN_ID));
            spec.expected_version = M1CU_PLUGIN_VERSION;
            spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
            spec.cell_max_inflight = 4u;
            spec.cell_quota_units = 64u;
            memset(&rec, 0, sizeof(rec));
            memset(&diag, 0, sizeof(diag));
            if (e1 == LV_OK) {
                e1 = lvmps_plugin_loader_load(loader, path, &spec, &rec, &diag);
            }
            (void)lvmps_plugin_loader_count(loader, &count);
            m1cu_check(&r, "missing_gate_init_fails_closed",
                       e1 == LV_E_NOT_READY &&
                           rec.state == (uint32_t)LV_PLUGIN_FAILED &&
                           rec.last_error == LV_E_NOT_READY && count == 1u,
                       "err=%s state=%u last=%s count=%u", lvmps_err_name(e1),
                       rec.state, lvmps_err_name(rec.last_error), count);
            (void)unlink(tmpsrc);
            free(mem);
        }
    }
    return m1cu_finish(&r, "constraint_plugin_wrapper_test");
}

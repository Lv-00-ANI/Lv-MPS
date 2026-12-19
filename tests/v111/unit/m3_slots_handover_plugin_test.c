/* M3.B kplug.slots_handover wrapper unit: descriptor identity, both exported
 * ops from the SAME instance and shared slot registry, fail-closed configure,
 * one configure per instance, and independent state for a second loaded
 * plugin mapping (copied .so) in the same process.
 */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    m3sh_result r;
    lv_err err;
    lv_cell_id oldp;
    lv_cell_id cand;
    lv_cell_id controller;
    lv_slot_binding b;
    lv_handover_info info;
    lv_handover_prepare p;
    lv_slot_info list[4];
    size_t count = 0u;
    uint64_t slot_id = 0u;
    lv_slots_config scfg;
    lv_handover_config hcfg;
    char tmpsrc[M3SH_PATH_MAX];
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec2;
    lv_plugin_loader *loader2 = NULL;
    lv_plugin_loader_config lcfg2;
    lv_diag diag2;
    void *sym = NULL;
    const lv_slots_ops *slots2 = NULL;
    const lv_slots_ops *(*sentry)(void) = NULL;
    int detail_ok;

    memset(&r, 0, sizeof(r));
    memset(&b, 0, sizeof(b));
    memset(&info, 0, sizeof(info));
    err = m3sh_start_unconfigured(&e);
    m3sh_check(&r, "load_plugin", err == LV_OK && e.slots != NULL &&
                                       e.handover != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3sh_finish(&r, "m3_slots_handover_plugin_test");
    }
    m3sh_check(&r, "descriptor",
               e.rec.state == (uint32_t)LV_PLUGIN_ACTIVE &&
                   e.rec.plugin_version == M3SH_PLUGIN_VERSION &&
                   e.rec.plugin_id != NULL &&
                   strcmp(e.rec.plugin_id, M3SH_PLUGIN_ID) == 0 &&
                   e.rec.plugin_id_hash ==
                       lvmps_fnv1a64(M3SH_PLUGIN_ID,
                                     strlen(M3SH_PLUGIN_ID)) &&
                   e.rec.plugin_id_hash == M3SH_PLUGIN_ID_HASH,
               "state=%u id=%s hash=%llx", e.rec.state,
               e.rec.plugin_id ? e.rec.plugin_id : "?",
               (unsigned long long)e.rec.plugin_id_hash);
    m3sh_check(&r, "ops_abi",
               e.slots->api_version == LVMPS_SLOTS_API_VERSION &&
                   e.slots->struct_size == (uint32_t)sizeof(lv_slots_ops) &&
                   e.handover->api_version ==
                       LVMPS_HANDOVER_API_VERSION &&
                   e.handover->struct_size ==
                       (uint32_t)sizeof(lv_handover_ops) &&
                   e.slots->ctx != NULL && e.handover->ctx != NULL,
               "slots api=%u handover api=%u", e.slots->api_version,
               e.handover->api_version);
    {
        void *sym2 = NULL;
        lv_err miss = lvmps_plugin_loader_resolve(e.loader, e.rec.load_id,
                                                  "lvmps_no_such_symbol_v1",
                                                  &sym2);
        lv_err stale = lvmps_plugin_loader_resolve(
            e.loader, UINT64_C(0xFFFFFF), LVMPS_SLOTS_OPS_SYMBOL, &sym2);
        m3sh_check(&r, "resolve_error_mapping",
                   miss == LV_E_OUT_OF_SCOPE && stale == LV_E_STALE_HANDLE &&
                       sym2 == NULL,
                   "miss=%s stale=%s", lvmps_err_name(miss),
                   lvmps_err_name(stale));
    }

    err = m3sh_make_cell(&e, &oldp);
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &cand);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &controller);
    }
    m3sh_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* Prepare before either configure fails closed. */
    {
        lv_slot_binding fake;
        memset(&fake, 0, sizeof(fake));
        fake.slot_id = 1u;
        fake.binding_gen = 1u;
        fake.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
        fake.protocol_version = M3SH_PROTO_VERSION;
        fake.content_hash = M3SH_PROTO_CONTENT;
        fake.interface_hash = M3SH_PROTO_INTERFACE;
        m3sh_fill_prepare(&fake, &p, cand, (uint32_t)LV_PROVIDER_DIRECT,
                          (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                          m3sh_ctl(m3sh_op(1u), controller));
        memset(&info, 0, sizeof(info));
        err = e.handover->prepare(e.handover->ctx, &p, &info, &e.diag);
        m3sh_check(&r, "prepare_before_configure_rejected",
                   err == LV_E_NOT_READY, "err=%s", lvmps_err_name(err));
    }
    /* Handover configure fails closed without revalidate / probe / cells and
     * on malformed struct/flags. */
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.struct_size = (uint32_t)sizeof(hcfg);
    hcfg.arena = e.arena;
    hcfg.cells = e.cells;
    hcfg.probe = m3sh_cb_probe;
    hcfg.probe_ctx = &e.hooks;
    err = e.handover->configure(e.handover->ctx, &hcfg, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_ARGS) == 0;
    m3sh_check(&r, "handover_configure_missing_revalidate",
               err == LV_E_NOT_READY && detail_ok,
               "err=%s detail_ok=%d", lvmps_err_name(err), detail_ok);
    hcfg.revalidate = m3sh_cb_revalidate;
    hcfg.revalidate_ctx = &e.hooks;
    hcfg.probe = NULL;
    err = e.handover->configure(e.handover->ctx, &hcfg, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_ARGS) == 0;
    m3sh_check(&r, "handover_configure_missing_probe",
               err == LV_E_NOT_READY && detail_ok,
               "err=%s detail_ok=%d", lvmps_err_name(err), detail_ok);
    hcfg.probe = m3sh_cb_probe;
    hcfg.cells = NULL;
    err = e.handover->configure(e.handover->ctx, &hcfg, &e.diag);
    m3sh_check(&r, "handover_configure_missing_cells",
               err == LV_E_NOT_READY, "err=%s", lvmps_err_name(err));
    hcfg.cells = e.cells;
    hcfg.struct_size = 8u;
    err = e.handover->configure(e.handover->ctx, &hcfg, &e.diag);
    m3sh_check(&r, "handover_configure_bad_struct",
               err == LV_E_INTERNAL, "err=%s", lvmps_err_name(err));
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.struct_size = (uint32_t)sizeof(hcfg);
    hcfg.arena = e.arena;
    hcfg.cells = e.cells;
    hcfg.revalidate = m3sh_cb_revalidate;
    hcfg.revalidate_ctx = &e.hooks;
    hcfg.probe = m3sh_cb_probe;
    hcfg.probe_ctx = &e.hooks;
    hcfg.state_export = m3sh_cb_export;
    hcfg.state_restore = m3sh_cb_restore;
    hcfg.state_ctx = &e.hooks;
    hcfg.max_handovers = 8u;
    err = e.handover->configure(e.handover->ctx, &hcfg, &e.diag);
    m3sh_check(&r, "handover_configure_ok", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    /* Handover configured but slots not configured: prepare fails closed. */
    {
        lv_slots_config bad;
        memset(&bad, 0, sizeof(bad));
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.cells = NULL;
        err = e.slots->configure(e.slots->ctx, &bad, &e.diag);
        m3sh_check(&r, "slots_configure_missing_cells",
                   err == LV_E_NOT_READY, "err=%s", lvmps_err_name(err));
    }
    {
        lv_slot_binding fake;
        memset(&fake, 0, sizeof(fake));
        fake.slot_id = 1u;
        fake.binding_gen = 1u;
        fake.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
        fake.protocol_version = M3SH_PROTO_VERSION;
        fake.content_hash = M3SH_PROTO_CONTENT;
        fake.interface_hash = M3SH_PROTO_INTERFACE;
        m3sh_fill_prepare(&fake, &p, cand, (uint32_t)LV_PROVIDER_DIRECT,
                          (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                          m3sh_ctl(m3sh_op(2u), controller));
        memset(&info, 0, sizeof(info));
        err = e.handover->prepare(e.handover->ctx, &p, &info, &e.diag);
        detail_ok = e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_SLOT) == 0;
        m3sh_check(&r, "prepare_before_slots_configure_rejected",
                   err == LV_E_NOT_READY && detail_ok,
                   "err=%s detail_ok=%d", lvmps_err_name(err), detail_ok);
    }
    memset(&scfg, 0, sizeof(scfg));
    scfg.struct_size = (uint32_t)sizeof(scfg);
    scfg.arena = e.arena;
    scfg.cells = e.cells;
    scfg.max_slots = 8u;
    scfg.max_leases = 16u;
    scfg.max_backends = 8u;
    err = e.slots->configure(e.slots->ctx, &scfg, &e.diag);
    m3sh_check(&r, "slots_configure_ok", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    err = e.slots->configure(e.slots->ctx, &scfg, &e.diag);
    m3sh_check(&r, "slots_reconfigure_rejected", err == LV_E_NOT_READY,
               "err=%s", lvmps_err_name(err));
    err = e.handover->configure(e.handover->ctx, &hcfg, &e.diag);
    m3sh_check(&r, "handover_reconfigure_rejected", err == LV_E_NOT_READY,
               "err=%s", lvmps_err_name(err));

    /* Shared registry: bind via slots ops, observe DRAINING and FENCED via
     * both ops of the same instance. */
    err = m3sh_setup_direct(&e, "svc.plugin.shared", oldp, &slot_id, &b);
    m3sh_check(&r, "shared_setup", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    err = m3sh_prepare(&e, &b, cand, (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                       m3sh_op(10u), controller, NULL, &info);
    {
        lv_slot_binding sb;
        memset(&sb, 0, sizeof(sb));
        lv_err se = e.slots->get_binding(e.slots->ctx, slot_id, &sb, &e.diag);
        m3sh_check(&r, "shared_draining_visible_via_slots",
                   err == LV_OK && se == LV_OK &&
                       sb.state == (uint32_t)LV_SLOT_STATE_DRAINING &&
                       sb.binding_gen == 1u,
                   "prepare=%s get=%s state=%u", lvmps_err_name(err),
                   lvmps_err_name(se), sb.state);
    }
    if (err == LV_OK) {
        err = m3sh_drain(&e, info.handover_id, m3sh_op(11u), controller, &info);
    }
    if (err == LV_OK) {
        err = m3sh_fence(&e, info.handover_id, m3sh_op(12u), controller, &info);
    }
    {
        lv_slot_binding sb;
        memset(&sb, 0, sizeof(sb));
        lv_err se = e.slots->get_binding(e.slots->ctx, slot_id, &sb, &e.diag);
        m3sh_check(&r, "shared_fenced_visible_via_slots",
                   err == LV_OK && se == LV_OK &&
                       sb.state == (uint32_t)LV_SLOT_STATE_BOUND &&
                       sb.binding_gen == 2u &&
                       m3sh_cell_eq(sb.provider, cand) &&
                       sb.binding_flags ==
                           (uint32_t)LV_SLOT_BINDING_FLAG_TRIAL_ONLY,
                   "err=%s state=%u gen=%llu", lvmps_err_name(err), sb.state,
                   (unsigned long long)sb.binding_gen);
    }

    /* Second loaded mapping: independent service state, same slots API. */
    if (m3sh_copy_plugin("kplug_slots_handover.so", tmpsrc,
                         sizeof(tmpsrc)) != 0) {
        m3sh_check(&r, "second_mapping_copy", 0, "copy failed");
    } else {
        memset(&lcfg2, 0, sizeof(lcfg2));
        lcfg2.arena = e.arena;
        lcfg2.cells = e.cells;
        lcfg2.handles = e.handles;
        lcfg2.mechanisms = &e.mech;
        lcfg2.issuance_domain = M3SH_DOMAIN;
        lcfg2.max_plugins = 4u;
        memset(&diag2, 0, sizeof(diag2));
        /* A separate loader is required: one loader rejects duplicate active
         * plugin ids, while distinct kernel plugin instances are allowed. */
        err = lvmps_plugin_loader_create(&lcfg2, &loader2);
        memset(&spec, 0, sizeof(spec));
        spec.expected_id = M3SH_PLUGIN_ID;
        spec.expected_id_hash = M3SH_PLUGIN_ID_HASH;
        spec.expected_version = M3SH_PLUGIN_VERSION;
        spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
        spec.cell_max_inflight = 8u;
        spec.cell_quota_units = 128u;
        memset(&rec2, 0, sizeof(rec2));
        if (err == LV_OK) {
            err = lvmps_plugin_loader_load(loader2, tmpsrc, &spec, &rec2,
                                           &diag2);
        }
        m3sh_check(&r, "second_mapping_load",
                   err == LV_OK &&
                       rec2.state == (uint32_t)LV_PLUGIN_ACTIVE,
                   "err=%s state=%u", lvmps_err_name(err), rec2.state);
        if (err == LV_OK) {
            err = lvmps_plugin_loader_resolve(loader2, rec2.load_id,
                                              LVMPS_SLOTS_OPS_SYMBOL, &sym);
            if (err == LV_OK && sym != NULL) {
                memcpy(&sentry, &sym, sizeof(sentry));
                slots2 = sentry();
            }
        }
        m3sh_check(&r, "second_mapping_ops",
                   err == LV_OK && slots2 != NULL &&
                       slots2->ctx != e.slots->ctx,
                   "err=%s distinct=%d", lvmps_err_name(err),
                   slots2 != NULL ? slots2->ctx != e.slots->ctx : 0);
        if (slots2 != NULL) {
            memset(&scfg, 0, sizeof(scfg));
            scfg.struct_size = (uint32_t)sizeof(scfg);
            scfg.arena = e.arena;
            scfg.cells = e.cells;
            scfg.max_slots = 4u;
            scfg.max_leases = 8u;
            scfg.max_backends = 4u;
            err = slots2->configure(slots2->ctx, &scfg, &e.diag);
            m3sh_check(&r, "second_mapping_configure", err == LV_OK,
                       "err=%s", lvmps_err_name(err));
            if (err == LV_OK) {
                uint64_t s2 = 0u;
                lv_slot_spec ss;
                memset(&ss, 0, sizeof(ss));
                ss.struct_size = (uint32_t)sizeof(ss);
                ss.realm = M3SH_REALM;
                ss.service_key = "svc.plugin.second";
                ss.protocol_id = "m3.demo";
                err = slots2->create_slot(slots2->ctx, &ss, &s2, &e.diag);
                m3sh_check(&r, "second_mapping_slot", err == LV_OK &&
                                                           s2 != 0u,
                           "err=%s", lvmps_err_name(err));
                memset(list, 0, sizeof(list));
                count = 0u;
                (void)e.slots->list_slots(e.slots->ctx, M3SH_REALM, list, 4u,
                                          &count, &e.diag);
                m3sh_check(&r, "instance1_does_not_see_instance2_slot",
                           count == 1u, "instance1_count=%zu", count);
                count = 0u;
                memset(list, 0, sizeof(list));
                (void)slots2->list_slots(slots2->ctx, M3SH_REALM, list, 4u,
                                         &count, &e.diag);
                m3sh_check(&r, "instance2_sees_own_slot",
                           count == 1u && list[0].slot_id == s2,
                           "instance2_count=%zu", count);
            }
            (void)lvmps_plugin_loader_unload(loader2, rec2.load_id, &diag2);
        }
        (void)unlink(tmpsrc);
    }
    m3sh_stop(&e);
    return m3sh_finish(&r, "m3_slots_handover_plugin_test");
}

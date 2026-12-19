/* M3-P03 assembly nine stages / four-segment config provenance / permutation
 * invariance / reverse withdrawal (EU3; MPS-04/10/30). Independent public-ABI
 * probe. Oracle: O3, D13 5.2/6.2, frozen public headers.
 */
#include "m3_build.h"
#include "m3_proto_model.h"

#include <stdio.h>
#include <string.h>

static m3_fixture g_fx;
static m3_services g_svc;
static lv_cell_id g_parent, g_actor, g_ctrl, g_sys, g_prov1, g_prov2, g_prov3, g_prov4, g_comp;
static uint64_t g_slot_a, g_slot_b;
static uint64_t g_hA, g_hB, g_hC;
static uint64_t g_ifA, g_ifB, g_ifC;
static lv_auth_binding_record g_auth1, g_auth2, g_auth3;

static int rej(lv_err err, lv_reason rs, lv_err e, lv_reason r) {
    return err == e && (r == LV_REASON_NONE || rs == r);
}
static int tok(const lv_diag *d, const char *t) {
    return d->detail != NULL && strncmp(d->detail, t, strlen(t)) == 0;
}
static lv_err bind_kernel_auth(lv_cell_id cell, lv_auth_binding_record *out) {
    lv_auth_binding_record in;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    memset(&in, 0, sizeof(in));
    in.struct_size = (uint32_t)sizeof(in);
    in.kind = LV_AUTH_BINDING_KERNEL_DEFAULT;
    in.task = cell;
    in.policy_version = 1u;
    in.binding_gen = 1u;
    in.task_gen = 1u;
    memset(out, 0, sizeof(*out));
    return g_fx.services.kernel_auth->bind(g_fx.services.kernel_auth->ctx, &in, out, &d);
}

static lv_config_entry mk_ce(uint32_t seg, const char *key, const char *val,
                             const char *carrier, const char *loc, const char *scope,
                             uint64_t version) {
    lv_config_entry e;
    memset(&e, 0, sizeof(e));
    e.struct_size = (uint32_t)sizeof(e);
    e.segment = seg;
    e.key = key;
    e.value = val;
    e.carrier = carrier;
    e.key_location = loc;
    e.scope = scope;
    e.version = version;
    return e;
}

static lv_protocol_definition g_defA, g_defB, g_defC;
static lv_protocol_method g_mA[1], g_mB[1], g_mC[1];
static lv_module_group g_grpA, g_grpB, g_grpC;
static lv_group_protocol_req g_reqA[1], g_reqB[1], g_reqC[1];
static lv_assembly_implementation g_impl1, g_impl2, g_impl3;
static lv_protocol_impl_ref g_iref1, g_iref2, g_iref3;

static void build_defs(void) {
    g_mA[0] = m3_method("run", "run(bytes)->bytes", 0u, LV_PROTOCOL_EFFECT_NONE);
    g_mB[0] = m3_method("ping", "ping(bytes)->bytes", 0u, LV_PROTOCOL_EFFECT_NONE);
    g_mC[0] = m3_method("step", "step(bytes)->bytes", 0u, LV_PROTOCOL_EFFECT_NONE);
    m3_def_init(&g_defA, "m3v.asmA", 1u, LV_PROTOCOL_HANDOVER_STATELESS, g_mA, 1u, NULL, 0u, NULL);
    m3_def_init(&g_defB, "m3v.asmB", 1u, LV_PROTOCOL_HANDOVER_STATELESS, g_mB, 1u, NULL, 0u, NULL);
    m3_def_init(&g_defC, "m3v.asmC", 1u, LV_PROTOCOL_HANDOVER_STATELESS, g_mC, 1u, NULL, 0u, NULL);
    g_hA = m3_pm_content_hash(&g_defA);
    g_hB = m3_pm_content_hash(&g_defB);
    g_hC = m3_pm_content_hash(&g_defC);
    g_ifA = m3_pm_interface_hash(&g_defA);
    g_ifB = m3_pm_interface_hash(&g_defB);
    g_ifC = m3_pm_interface_hash(&g_defC);
    memset(g_reqA, 0, sizeof(g_reqA)); g_reqA[0].protocol_id = "m3v.asmA"; g_reqA[0].protocol_version = 1u; g_reqA[0].content_hash = g_hA;
    memset(g_reqB, 0, sizeof(g_reqB)); g_reqB[0].protocol_id = "m3v.asmB"; g_reqB[0].protocol_version = 1u; g_reqB[0].content_hash = g_hB;
    memset(g_reqC, 0, sizeof(g_reqC)); g_reqC[0].protocol_id = "m3v.asmC"; g_reqC[0].protocol_version = 1u; g_reqC[0].content_hash = g_hC;
    memset(&g_grpA, 0, sizeof(g_grpA)); g_grpA.struct_size = (uint32_t)sizeof(g_grpA); g_grpA.group_id = "m3v.asmA.grp"; g_grpA.group_version = 1u; g_grpA.match_mode = LV_GROUP_MATCH_ALL; g_grpA.protocol_count = 1u; g_grpA.protocols = g_reqA;
    memset(&g_grpB, 0, sizeof(g_grpB)); g_grpB.struct_size = (uint32_t)sizeof(g_grpB); g_grpB.group_id = "m3v.asmB.grp"; g_grpB.group_version = 1u; g_grpB.match_mode = LV_GROUP_MATCH_ALL; g_grpB.protocol_count = 1u; g_grpB.protocols = g_reqB;
    memset(&g_grpC, 0, sizeof(g_grpC)); g_grpC.struct_size = (uint32_t)sizeof(g_grpC); g_grpC.group_id = "m3v.asmC.grp"; g_grpC.group_version = 1u; g_grpC.match_mode = LV_GROUP_MATCH_ALL; g_grpC.protocol_count = 1u; g_grpC.protocols = g_reqC;
}

static void build_impls(void) {
    memset(&g_iref1, 0, sizeof(g_iref1)); g_iref1.protocol_id = "m3v.asmA"; g_iref1.protocol_version = 1u; g_iref1.content_hash = g_hA;
    memset(&g_iref2, 0, sizeof(g_iref2)); g_iref2.protocol_id = "m3v.asmB"; g_iref2.protocol_version = 1u; g_iref2.content_hash = g_hB;
    memset(&g_iref3, 0, sizeof(g_iref3)); g_iref3.protocol_id = "m3v.asmC"; g_iref3.protocol_version = 1u; g_iref3.content_hash = g_hC;
    memset(&g_impl1, 0, sizeof(g_impl1)); g_impl1.struct_size = (uint32_t)sizeof(g_impl1); g_impl1.cell = g_prov1; g_impl1.plugin_id = "m3v.asm.pluginA"; g_impl1.plugin_id_hash = m3_fnv1a64(g_impl1.plugin_id, strlen(g_impl1.plugin_id)); g_impl1.plugin_version = 1u; g_impl1.handover_class = LV_PROTOCOL_HANDOVER_STATELESS; g_impl1.impl_count = 1u; g_impl1.impls = &g_iref1;
    memset(&g_impl2, 0, sizeof(g_impl2)); g_impl2.struct_size = (uint32_t)sizeof(g_impl2); g_impl2.cell = g_prov2; g_impl2.plugin_id = "m3v.asm.pluginB"; g_impl2.plugin_id_hash = m3_fnv1a64(g_impl2.plugin_id, strlen(g_impl2.plugin_id)); g_impl2.plugin_version = 1u; g_impl2.handover_class = LV_PROTOCOL_HANDOVER_STATELESS; g_impl2.impl_count = 1u; g_impl2.impls = &g_iref2;
    memset(&g_impl3, 0, sizeof(g_impl3)); g_impl3.struct_size = (uint32_t)sizeof(g_impl3); g_impl3.cell = g_prov3; g_impl3.plugin_id = "m3v.asm.pluginC"; g_impl3.plugin_id_hash = m3_fnv1a64(g_impl3.plugin_id, strlen(g_impl3.plugin_id)); g_impl3.plugin_version = 1u; g_impl3.handover_class = LV_PROTOCOL_HANDOVER_STATELESS; g_impl3.impl_count = 1u; g_impl3.impls = &g_iref3;
}

static lv_allow_view_spec mk_view(lv_allow_entry *e) {
    lv_allow_view_spec v;
    memset(&v, 0, sizeof(v));
    v.struct_size = (uint32_t)sizeof(v);
    v.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    v.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    memset(e, 0, sizeof(*e));
    e->effect_kind = LV_EFFECT_NONE;
    e->target_type = 0u;
    e->flags = LV_ALLOW_ENTRY_ALLOW;
    e->max_units = 0u;
    v.entry_count = 1u;
    v.entry_size = (uint32_t)sizeof(lv_allow_entry);
    v.entries = e;
    return v;
}

static lv_assembly_admission mk_adm(lv_cell_id cell, lv_auth_binding_record *auth,
                                    lv_allow_entry *entry, lv_allow_view_spec *view) {
    lv_assembly_admission a;
    memset(&a, 0, sizeof(a));
    a.struct_size = (uint32_t)sizeof(a);
    a.cell = cell;
    a.view = mk_view(entry);
    *view = a.view;
    a.auth_version = auth->auth_version;
    a.binding_gen = auth->binding_gen;
    a.task_gen = auth->task_gen;
    a.disposal_version = 0u;
    a.service_gen = 1u;
    a.mode = LV_MODE_RESTRICTED;
    a.evidence = m3_evidence();
    return a;
}

static void fill_config(lv_assembly_config *cfg, lv_config_entry segs[4][8],
                        lv_config_layer layers[4], uint64_t version) {
    static const char *scopes[4] = {"entry", "module_group", "run_group", "plugin"};
    uint32_t counts[4] = {2u, 1u, 2u, 1u};
    for (int s = 0; s < 4; s++) {
        layers[s].entries = segs[s];
        layers[s].count = counts[s];
        layers[s].reserved = 0u;
        (void)scopes;
    }
    (void)segs;
    memset(cfg, 0, sizeof(*cfg));
    cfg->struct_size = (uint32_t)sizeof(*cfg);
    cfg->config_version = version;
    cfg->segment_count = 4u;
    cfg->segments = layers;
}

int main(void) {
    m3_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    lv_config_entry segs[4][8];
    lv_config_layer layers[4];
    lv_config_provenance prov[16];
    size_t pcount = 0;
    lv_allow_entry adm_e1, adm_e2;
    lv_allow_view_spec adm_v1, adm_v2;
    lv_assembly_admission adms_canon[2];
    lv_assembly_service_entry entries_canon[2], entries_fail[1];
    lv_assembly_group_binding gbs[2];
    lv_assembly_component comps[1];
    lv_assembly_request req;
    lv_assembly_info info, info2, pinfo;
    lv_assembly_stage_record sr;
    uint64_t aid = 0, fid = 0;
    m3_init(&ctx, "M3-P03", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);

    err = m3_fx_start(&g_fx, m3_plugin_dir(), &diag);
    m3_check(&ctx, "boot_initial_group_committed", err == LV_OK, "start err=%u (%s) %s",
             err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);
    err = m3_svc_load(&g_fx, &g_svc, &diag);
    m3_check(&ctx, "m3_kernel_plugins_loaded_and_ops_resolved", err == LV_OK,
             "load err=%u (%s) %s", err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) {
        m3_blocked(&ctx, "m3_services_available", "M3 ops not available: %s",
                   diag.detail ? diag.detail : "unknown");
        return m3_finish(&ctx);
    }
    err = m3_svc_cfg_protocol(&g_svc, &diag);
    if (err == LV_OK) err = m3_svc_cfg_assembly(&g_svc, &diag);
    if (err == LV_OK) err = m3_svc_cfg_slots(&g_svc, &diag);
    m3_check(&ctx, "protocol_assembly_slots_configured_same_instance_key", err == LV_OK,
             "cfg err=%u (%s) %s", err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) {
        m3_blocked(&ctx, "assembly_cross_service_wiring",
                   "assembly/slots/constraint configure or wiring unavailable: %s",
                   diag.detail ? diag.detail : "unknown");
        return m3_finish(&ctx);
    }

    /* cells */
    err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 4000u, &g_parent);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_actor);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_ctrl);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_sys);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_prov1);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_prov2);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_prov3);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_prov4);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_comp);
    m3_check(&ctx, "probe_cells_created", err == LV_OK, "err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);

    /* domain + auth bindings + slots */
    {
        lv_protocol_domain_spec ds;
        lv_protocol_domain_record dr;
        memset(&ds, 0, sizeof(ds));
        ds.struct_size = (uint32_t)sizeof(ds);
        ds.flags = LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
        ds.realm = M3_FX_REALM;
        ds.domain_name = "m3v.p03.realm";
        ds.system_cell = g_sys;
        ds.controller = g_ctrl;
        ds.control_gen = 1u;
        ds.evidence = m3_evidence();
        memset(&dr, 0, sizeof(dr));
        err = g_svc.proto->register_domain(g_svc.proto->ctx, &ds, &dr, &diag);
        m3_check(&ctx, "domain_registered", err == LV_OK, "err=%u (%s) %s", err,
                 lvmps_err_name(err), diag.detail ? diag.detail : "");
        if (err != LV_OK) return m3_finish(&ctx);
        err = bind_kernel_auth(g_prov1, &g_auth1);
        if (err == LV_OK) err = bind_kernel_auth(g_prov2, &g_auth2);
        if (err == LV_OK) err = bind_kernel_auth(g_prov3, &g_auth3);
        m3_check(&ctx, "kernel_default_auth_bound_for_providers", err == LV_OK, "err=%u", err);
        lv_slot_spec ss;
        m3_slot_spec_init(&ss, M3_FX_REALM, "m3v.svcA", "m3v.asmA");
        err = g_svc.slots->create_slot(g_svc.slots->ctx, &ss, &g_slot_a, &diag);
        if (err == LV_OK) {
            m3_slot_spec_init(&ss, M3_FX_REALM, "m3v.svcB", "m3v.asmA");
            err = g_svc.slots->create_slot(g_svc.slots->ctx, &ss, &g_slot_b, &diag);
        }
        m3_check(&ctx, "slots_created_for_assembly_entries", err == LV_OK && g_slot_a != 0u && g_slot_b != 0u,
                 "err=%u", err);
    }
    build_defs();
    build_impls();

    /* ---- 1. four-segment config merge / provenance ---- */
    {
        static const char *D = "m3v.p03.desc";
        memset(segs, 0, sizeof(segs));
        segs[0][0] = mk_ce(LV_CONFIG_SEGMENT_ENTRY, "k1", "entry-v", "carrier-entry", "loc/entry", "entry", 11u);
        segs[0][1] = mk_ce(LV_CONFIG_SEGMENT_ENTRY, "k2", "entry-k2", "carrier-entry", "loc/entry2", "entry", 11u);
        segs[1][0] = mk_ce(LV_CONFIG_SEGMENT_MODULE_GROUP, "k3", "mg-v", "carrier-mg", "loc/mg", "module_group", 22u);
        segs[2][0] = mk_ce(LV_CONFIG_SEGMENT_RUN_GROUP, "k1", "run-override", "carrier-run", "loc/run", "run_group", 33u);
        segs[2][1] = mk_ce(LV_CONFIG_SEGMENT_RUN_GROUP, "k4", "run-k4", "carrier-run", "loc/run2", "run_group", 33u);
        segs[3][0] = mk_ce(LV_CONFIG_SEGMENT_PLUGIN, "k2", "plugin-override", "carrier-plug", "loc/plug", "plugin", 44u);
        lv_assembly_config cfg;
        fill_config(&cfg, segs, layers, 100u);
        memset(prov, 0, sizeof(prov));
        pcount = 0;
        err = g_svc.assembly->merge_config(g_svc.assembly->ctx, &cfg, prov, 16u, &pcount, &diag);
        rs = diag.reason;
        m3_check(&ctx, "merge_config_later_segment_wins_with_provenance",
                 err == LV_OK && pcount == 4u,
                 "err=%u (%s) reason=%d count=%zu detail=%s", err, lvmps_err_name(err),
                 (int)rs, pcount, diag.detail ? diag.detail : "");
        if (err == LV_OK) {
            int k1 = -1, k2 = -1, k3 = -1, k4 = -1;
            for (size_t i = 0; i < pcount; i++) {
                if (prov[i].key == NULL) continue;
                if (strcmp(prov[i].key, "k1") == 0) k1 = (int)i;
                if (strcmp(prov[i].key, "k2") == 0) k2 = (int)i;
                if (strcmp(prov[i].key, "k3") == 0) k3 = (int)i;
                if (strcmp(prov[i].key, "k4") == 0) k4 = (int)i;
            }
            m3_check(&ctx, "provenance_k1_winning_segment_run_group",
                     k1 >= 0 && prov[k1].winning_segment == LV_CONFIG_SEGMENT_RUN_GROUP &&
                     strcmp(prov[k1].value, "run-override") == 0 &&
                     strcmp(prov[k1].carrier, "carrier-run") == 0 &&
                     strcmp(prov[k1].key_location, "loc/run") == 0 && prov[k1].version == 33u,
                     "k1=%d seg=%u val=%s ver=%llu", k1, k1 >= 0 ? prov[k1].winning_segment : 0u,
                     k1 >= 0 && prov[k1].value ? prov[k1].value : "(null)",
                     k1 >= 0 ? (unsigned long long)prov[k1].version : 0ull);
            m3_check(&ctx, "provenance_k2_winning_segment_plugin",
                     k2 >= 0 && prov[k2].winning_segment == LV_CONFIG_SEGMENT_PLUGIN &&
                     strcmp(prov[k2].value, "plugin-override") == 0 && prov[k2].version == 44u,
                     "k2=%d seg=%u val=%s", k2, k2 >= 0 ? prov[k2].winning_segment : 0u,
                     k2 >= 0 && prov[k2].value ? prov[k2].value : "(null)");
            m3_check(&ctx, "provenance_k3_module_group_and_k4_run_group",
                     k3 >= 0 && prov[k3].winning_segment == LV_CONFIG_SEGMENT_MODULE_GROUP &&
                     k4 >= 0 && prov[k4].winning_segment == LV_CONFIG_SEGMENT_RUN_GROUP,
                     "k3=%d k4=%d", k3, k4);
        }
        (void)D;
        /* duplicate key in same segment */
        segs[2][1] = mk_ce(LV_CONFIG_SEGMENT_RUN_GROUP, "k1", "dup", "carrier-run", "loc/dup", "run_group", 33u);
        err = g_svc.assembly->merge_config(g_svc.assembly->ctx, &cfg, prov, 16u, &pcount, &diag);
        rs = diag.reason;
        m3_check(&ctx, "merge_config_duplicate_key_in_segment_rejected",
                 err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        segs[2][1] = mk_ce(LV_CONFIG_SEGMENT_RUN_GROUP, "k4", "run-k4", "carrier-run", "loc/run2", "run_group", 33u);
        /* scope mismatch */
        segs[0][0] = mk_ce(LV_CONFIG_SEGMENT_ENTRY, "k1", "entry-v", "carrier-entry", "loc/entry", "plugin", 11u);
        err = g_svc.assembly->merge_config(g_svc.assembly->ctx, &cfg, prov, 16u, &pcount, &diag);
        rs = diag.reason;
        m3_check(&ctx, "merge_config_self_declared_scope_conflict_rejected",
                 err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        segs[0][0] = mk_ce(LV_CONFIG_SEGMENT_ENTRY, "k1", "entry-v", "carrier-entry", "loc/entry", "entry", 11u);
        /* wrong segment order */
        {
            lv_config_layer swapped[4];
            swapped[0] = layers[1]; swapped[1] = layers[0]; swapped[2] = layers[2]; swapped[3] = layers[3];
            cfg.segments = swapped;
            err = g_svc.assembly->merge_config(g_svc.assembly->ctx, &cfg, prov, 16u, &pcount, &diag);
            rs = diag.reason;
            m3_check(&ctx, "merge_config_wrong_segment_order_rejected",
                     err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                     lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
            cfg.segments = layers;
        }
        /* missing segment */
        cfg.segment_count = 3u;
        err = g_svc.assembly->merge_config(g_svc.assembly->ctx, &cfg, prov, 16u, &pcount, &diag);
        m3_check(&ctx, "merge_config_missing_segment_rejected", err != LV_OK,
                 "err=%u (%s)", err, lvmps_err_name(err));
        cfg.segment_count = 4u;
        /* ordering within segment irrelevant for merge result: swap k3/k4 etc. */
        {
            lv_config_provenance pa[16], pb[16];
            size_t ca = 0, cb = 0;
            memset(pa, 0, sizeof(pa));
            memset(pb, 0, sizeof(pb));
            err = g_svc.assembly->merge_config(g_svc.assembly->ctx, &cfg, pa, 16u, &ca, &diag);
            if (err == LV_OK) {
                char keys_a[16][96], vals_a[16][256];
                uint32_t seg_a[16];
                size_t sa = ca < 16u ? ca : 16u;
                for (size_t z = 0; z < sa; z++) {
                    snprintf(keys_a[z], sizeof(keys_a[z]), "%s", pa[z].key ? pa[z].key : "");
                    snprintf(vals_a[z], sizeof(vals_a[z]), "%s", pa[z].value ? pa[z].value : "");
                    seg_a[z] = pa[z].winning_segment;
                }
                lv_config_entry tmp = segs[0][0];
                segs[0][0] = segs[0][1];
                segs[0][1] = tmp;
                tmp = segs[2][0];
                segs[2][0] = segs[2][1];
                segs[2][1] = tmp;
                err = g_svc.assembly->merge_config(g_svc.assembly->ctx, &cfg, pb, 16u, &cb, &diag);
                int same = (err == LV_OK && ca == cb && ca <= 16u);
                for (size_t i = 0; same && i < ca; i++) {
                    if (strcmp(keys_a[i], pb[i].key ? pb[i].key : "") != 0 ||
                        strcmp(vals_a[i], pb[i].value ? pb[i].value : "") != 0 ||
                        seg_a[i] != pb[i].winning_segment) same = 0;
                }
                m3_check(&ctx, "merge_config_entry_order_within_segment_invariant", same,
                         "ca=%zu cb=%zu err=%u", ca, cb, err);
            } else {
                m3_check(&ctx, "merge_config_entry_order_within_segment_invariant", 0,
                         "err=%u", err);
            }
        }
    }

    /* ---- 2. build canonical request ---- */
    memset(gbs, 0, sizeof(gbs));
    gbs[0].struct_size = (uint32_t)sizeof(gbs[0]); gbs[0].group_id = "m3v.asmA.grp"; gbs[0].group_version = 1u;
    gbs[1].struct_size = (uint32_t)sizeof(gbs[1]); gbs[1].group_id = "m3v.asmB.grp"; gbs[1].group_version = 1u;
    memset(comps, 0, sizeof(comps));
    comps[0].struct_size = (uint32_t)sizeof(comps[0]);
    comps[0].flags = LV_ASSEMBLY_COMPONENT_INTERNAL_ONLY;
    comps[0].cell = g_comp;
    comps[0].roles = LVMPS_ROLE_BUSINESS;
    adms_canon[0] = mk_adm(g_prov1, &g_auth1, &adm_e1, &adm_v1);
    adms_canon[1] = mk_adm(g_prov2, &g_auth2, &adm_e2, &adm_v2);
    memset(entries_canon, 0, sizeof(entries_canon));
    entries_canon[0].struct_size = (uint32_t)sizeof(entries_canon[0]);
    entries_canon[0].flags = LV_ASSEMBLY_ENTRY_NONE;
    entries_canon[0].provider = g_prov1;
    entries_canon[0].protocol_version = 1u;
    entries_canon[0].content_hash = g_hA;
    entries_canon[0].slot_id = g_slot_a;
    entries_canon[0].service_key = "m3v.svcA";
    entries_canon[1].struct_size = (uint32_t)sizeof(entries_canon[1]);
    entries_canon[1].flags = LV_ASSEMBLY_ENTRY_PROTOCOL_ONLY;
    entries_canon[1].provider = g_prov2;
    entries_canon[1].protocol_version = 1u;
    entries_canon[1].content_hash = g_hB;
    entries_canon[1].slot_id = 0u;
    entries_canon[1].service_key = NULL;

    {
        static const char *D = "m3v.p03.desc";
        segs[0][0] = mk_ce(LV_CONFIG_SEGMENT_ENTRY, "entry.k1", "v1", "carrier-entry", "entry/k1", "entry", 1u);
        segs[0][1] = mk_ce(LV_CONFIG_SEGMENT_ENTRY, "entry.k2", "v2", "carrier-entry", "entry/k2", "entry", 1u);
        segs[1][0] = mk_ce(LV_CONFIG_SEGMENT_MODULE_GROUP, "mg.k", "v", "carrier-mg", "mg/k", "module_group", 2u);
        segs[2][0] = mk_ce(LV_CONFIG_SEGMENT_RUN_GROUP, "run.k", "v", "carrier-run", "run/k", "run_group", 3u);
        segs[2][1] = mk_ce(LV_CONFIG_SEGMENT_RUN_GROUP, "run.k2", "v2", "carrier-run", "run/k2", "run_group", 3u);
        segs[3][0] = mk_ce(LV_CONFIG_SEGMENT_PLUGIN, "plug.k", "v", "carrier-plug", "plug/k", "plugin", 4u);
        (void)D;
        uint32_t counts[4] = {2u, 1u, 2u, 1u};
        for (int s = 0; s < 4; s++) { layers[s].entries = segs[s]; layers[s].count = counts[s]; layers[s].reserved = 0u; }
        lv_assembly_config cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.struct_size = (uint32_t)sizeof(cfg);
        cfg.config_version = 77u;
        cfg.segment_count = 4u;
        cfg.segments = layers;

        lv_protocol_definition defs_arr[2] = {g_defA, g_defB};
        lv_module_group grps_arr[2] = {g_grpA, g_grpB};
        lv_assembly_implementation impls_arr[2] = {g_impl1, g_impl2};
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        req.realm = M3_FX_REALM;
        req.parent = g_parent;
        req.config = cfg;
        req.definition_count = 2u;
        req.definitions = defs_arr;
        req.group_count = 2u;
        req.groups = grps_arr;
        req.implementation_count = 2u;
        req.implementations = impls_arr;
        req.component_count = 1u;
        req.components = comps;
        req.group_binding_count = 2u;
        req.group_bindings = gbs;
        req.admission_count = 2u;
        req.admissions = adms_canon;
        req.entry_count = 2u;
        req.entries = entries_canon;

        /* --- negative begin: empty body --- */
        {
            lv_assembly_request bad = req;
            lv_assembly_info bi;
            bad.definition_count = 0u; bad.definitions = NULL;
            bad.group_count = 0u; bad.groups = NULL;
            bad.implementation_count = 0u; bad.implementations = NULL;
            bad.component_count = 0u; bad.components = NULL;
            bad.group_binding_count = 0u; bad.group_bindings = NULL;
            bad.admission_count = 0u; bad.admissions = NULL;
            bad.entry_count = 0u; bad.entries = NULL;
            memset(&bi, 0, sizeof(bi));
            err = g_svc.assembly->begin(g_svc.assembly->ctx, &bad, &bi, &diag);
            rs = diag.reason;
            m3_check(&ctx, "begin_empty_body_rejected",
                     err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                     lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        }
        /* --- negative begin: duplicate definition in request --- */
        {
            lv_protocol_definition defs2[2] = {g_defA, g_defA};
            lv_assembly_request bad = req;
            lv_assembly_info bi;
            bad.definitions = defs2;
            memset(&bi, 0, sizeof(bi));
            err = g_svc.assembly->begin(g_svc.assembly->ctx, &bad, &bi, &diag);
            rs = diag.reason;
            m3_check(&ctx, "begin_duplicate_definition_identity_rejected",
                     err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                     lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        }
        /* --- negative begin: missing parent (all-zero) --- */
        {
            lv_assembly_request bad = req;
            lv_assembly_info bi;
            bad.parent = (lv_cell_id){0, 0, 0};
            memset(&bi, 0, sizeof(bi));
            err = g_svc.assembly->begin(g_svc.assembly->ctx, &bad, &bi, &diag);
            rs = diag.reason;
            m3_check(&ctx, "begin_missing_parent_rejected",
                     err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                     lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        }
        /* --- negative begin: config version 0 --- */
        {
            lv_assembly_request bad = req;
            lv_assembly_info bi;
            bad.config.config_version = 0u;
            memset(&bi, 0, sizeof(bi));
            err = g_svc.assembly->begin(g_svc.assembly->ctx, &bad, &bi, &diag);
            m3_check(&ctx, "begin_zero_config_version_rejected", err != LV_OK,
                     "err=%u (%s)", err, lvmps_err_name(err));
        }

        /* --- valid begin --- */
        memset(&info, 0, sizeof(info));
        err = g_svc.assembly->begin(g_svc.assembly->ctx, &req, &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "begin_canonical_request_ready",
                 err == LV_OK && info.state == LV_ASSEMBLY_STATE_READY &&
                 info.assembly_id != 0u && info.config_version == 77u &&
                 info.stages_completed == 0u,
                 "err=%u (%s) reason=%d state=%u id=%llu detail=%s", err,
                 lvmps_err_name(err), (int)rs, info.state,
                 (unsigned long long)info.assembly_id, diag.detail ? diag.detail : "");
        if (err != LV_OK) return m3_finish(&ctx);
        aid = info.assembly_id;

        /* get_stage before execution rejected */
        memset(&sr, 0, sizeof(sr));
        err = g_svc.assembly->get_stage(g_svc.assembly->ctx, aid, 3u, &sr, &diag);
        m3_check(&ctx, "get_stage_before_execution_rejected", err != LV_OK,
                 "err=%u (%s)", err, lvmps_err_name(err));

        /* --- negative: advance after begin? none; run stages 1..9 --- */
        int ok_stages = 1;
        for (uint32_t st = 1u; st <= 9u; st++) {
            memset(&sr, 0, sizeof(sr));
            err = g_svc.assembly->advance(g_svc.assembly->ctx, aid, &sr, &diag);
            if (err != LV_OK || sr.stage != st || sr.outcome != LV_ASSEMBLY_OUTCOME_EXECUTED) {
                ok_stages = 0;
                m3_check(&ctx, "stage_executed_in_order", 0,
                         "stage=%u err=%u (%s) rec_stage=%u outcome=%u detail=%s",
                         st, err, lvmps_err_name(err), sr.stage, sr.outcome,
                         diag.detail ? diag.detail : "");
                break;
            }
            /* observables at selected stages */
            if (st == 3u) {
                lv_protocol_record dr;
                lv_protocol_instance_record rows[16];
                size_t cnt = 0;
                int constructed = 0;
                memset(&dr, 0, sizeof(dr));
                lv_err e2 = g_svc.proto->get_definition(g_svc.proto->ctx, "m3v.asmA", 1u, &dr, &diag);
                memset(rows, 0, sizeof(rows));
                lv_err e3 = g_svc.proto->list_instances(g_svc.proto->ctx, M3_FX_REALM,
                                                        rows, 16u, &cnt, &diag);
                for (size_t i = 0; i < cnt && e3 == LV_OK; i++) {
                    if (rows[i].state == LV_PROTOCOL_INSTANCE_CONSTRUCTED &&
                        rows[i].content_hash == g_hA) constructed++;
                }
                m3_check(&ctx, "stage3_registers_definition_and_constructs_unpublished_instance",
                         e2 == LV_OK && dr.content_hash == g_hA && e3 == LV_OK && constructed >= 1,
                         "e2=%u hash=%llx e3=%u constructed=%d", e2,
                         (unsigned long long)dr.content_hash, e3, constructed);
            }
            if (st == 8u) {
                lv_gate_versions gvrec;
                lv_allow_binding ab;
                memset(&gvrec, 0, sizeof(gvrec));
                lv_err e2 = lvmps_gate_get_versions((const lv_gate *)g_fx.gate, &g_prov1, &gvrec, &diag);
                memset(&ab, 0, sizeof(ab));
                lv_err e3 = g_fx.services.constraint->get_binding(g_fx.services.constraint->ctx,
                                                                  &g_prov1, &ab, &diag);
                if (e2 == LV_OK && e3 == LV_OK) {
                    m3_check(&ctx, "stage8_gate_versions_and_constraint_binding_installed",
                             gvrec.binding_gen == 1u && gvrec.task_gen == 1u &&
                             gvrec.service_gen == 1u &&
                             gvrec.auth_version == g_auth1.auth_version &&
                             gvrec.view_epoch == ab.view_epoch &&
                             gvrec.constraint_version == ab.constraint_version,
                             "binding_gen=%llu task_gen=%llu service_gen=%llu auth=%llu view_epoch=%llu cver=%llu",
                             (unsigned long long)gvrec.binding_gen,
                             (unsigned long long)gvrec.task_gen,
                             (unsigned long long)gvrec.service_gen,
                             (unsigned long long)gvrec.auth_version,
                             (unsigned long long)gvrec.view_epoch,
                             (unsigned long long)gvrec.constraint_version);
                } else {
                    m3_blocked(&ctx, "stage8_cross_service_observable",
                               "gate_get_versions=%u constraint_get_binding=%u; cross-service wiring not observable",
                               e2, e3);
                }
            }
            if (st == 9u) {
                lv_protocol_instance_record ir;
                lv_slot_binding sb;
                memset(&sb, 0, sizeof(sb));
                lv_err e3 = g_svc.slots->get_binding(g_svc.slots->ctx, g_slot_a, &sb, &diag);
                m3_check(&ctx, "stage9_slot_bound_to_provider_with_definition_identity",
                         e3 == LV_OK && sb.state == LV_SLOT_STATE_BOUND &&
                         sb.provider.instance == g_prov1.instance &&
                         sb.content_hash == g_hA && sb.interface_hash == g_ifA &&
                         sb.binding_gen >= 1u,
                         "e3=%u (%s) state=%u provider=%llu gen=%llu hash=%llx iface=%llx",
                         e3, lvmps_err_name(e3), sb.state,
                         (unsigned long long)sb.provider.instance,
                         (unsigned long long)sb.binding_gen,
                         (unsigned long long)sb.content_hash,
                         (unsigned long long)sb.interface_hash);
                /* find published instances through list (no direct id known) */
                lv_protocol_instance_record rows[16];
                size_t cnt = 0;
                memset(rows, 0, sizeof(rows));
                lv_err e4 = g_svc.proto->list_instances(g_svc.proto->ctx, M3_FX_REALM,
                                                        rows, 16u, &cnt, &diag);
                int pubA = 0, pubB = 0;
                for (size_t i = 0; i < cnt && e4 == LV_OK; i++) {
                    if (rows[i].state == LV_PROTOCOL_INSTANCE_PUBLISHED &&
                        rows[i].content_hash == g_hA) pubA++;
                    if (rows[i].state == LV_PROTOCOL_INSTANCE_PUBLISHED &&
                        rows[i].content_hash == g_hB) pubB++;
                }
                m3_check(&ctx, "stage9_publishes_both_instances_no_half_publish",
                         pubA == 1 && pubB == 1,
                         "publishedA=%d publishedB=%d total=%zu e4=%u", pubA, pubB, cnt, e4);
                (void)ir; (void)e4;
            }
        }
        if (!ok_stages) return m3_finish(&ctx);
        m3_check(&ctx, "nine_stages_executed_in_order", ok_stages == 1, "ok=%d", ok_stages);

        memset(&info2, 0, sizeof(info2));
        err = g_svc.assembly->get(g_svc.assembly->ctx, aid, &info2, &diag);
        m3_check(&ctx, "completed_assembly_reports_completed_and_counts",
                 err == LV_OK && info2.state == LV_ASSEMBLY_STATE_COMPLETED &&
                 info2.stages_completed == 9u && info2.items_failed == 0u &&
                 info2.items_executed >= 2u,
                 "err=%u state=%u stages=%u executed=%llu failed=%llu", err,
                 info2.state, info2.stages_completed,
                 (unsigned long long)info2.items_executed,
                 (unsigned long long)info2.items_failed);

        /* terminal: further advance / abort rejected */
        memset(&sr, 0, sizeof(sr));
        err = g_svc.assembly->advance(g_svc.assembly->ctx, aid, &sr, &diag);
        rs = diag.reason;
        m3_check(&ctx, "advance_after_completed_rejected",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) && tok(&diag, "assembly.phase"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        {
            lv_assembly_abort ab;
            lv_assembly_rollback_report rb;
            memset(&ab, 0, sizeof(ab));
            ab.struct_size = (uint32_t)sizeof(ab);
            m3_op(&g_fx, &ab.op);
            ab.actor = g_actor;
            ab.reason = LV_REASON_NONE;
            ab.evidence = m3_evidence();
            memset(&rb, 0, sizeof(rb));
            err = g_svc.assembly->abort(g_svc.assembly->ctx, aid, &ab, &rb, &diag);
            rs = diag.reason;
            m3_check(&ctx, "abort_after_completed_rejected",
                     rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }

        /* --- permutation invariance end-to-end: reversed input arrays, full
         * attempt on a second slot; observable result must match attempt1. --- */
        {
            lv_protocol_definition defs_rev[2] = {g_defB, g_defA};
            lv_module_group grps_rev[2] = {g_grpB, g_grpA};
            lv_assembly_implementation impls_rev[2] = {g_impl2, g_impl1};
            lv_assembly_admission adms_rev[2] = {adms_canon[1], adms_canon[0]};
            lv_assembly_service_entry ents_rev[2];
            lv_assembly_group_binding gbs_rev[2] = {gbs[1], gbs[0]};
            lv_assembly_request r2 = req;
            memset(ents_rev, 0, sizeof(ents_rev));
            ents_rev[0] = entries_canon[1]; /* defB, PROTOCOL_ONLY */
            ents_rev[1] = entries_canon[0]; /* defA, slot_b instead of slot_a */
            ents_rev[1].slot_id = g_slot_b;
            ents_rev[1].service_key = "m3v.svcB";
            r2.definitions = defs_rev;
            r2.groups = grps_rev;
            r2.implementations = impls_rev;
            r2.admissions = adms_rev;
            r2.entries = ents_rev;
            r2.group_bindings = gbs_rev;
            memset(&pinfo, 0, sizeof(pinfo));
            err = g_svc.assembly->begin(g_svc.assembly->ctx, &r2, &pinfo, &diag);
            rs = diag.reason;
            m3_check(&ctx, "permuted_begin_normalized_same_items_and_config_version",
                     err == LV_OK && pinfo.state == LV_ASSEMBLY_STATE_READY &&
                     pinfo.config_version == info.config_version &&
                     pinfo.items_expected == info.items_expected &&
                     pinfo.realm == info.realm,
                     "err=%u (%s) reason=%d items=%llu vs %llu cfgver=%llu vs %llu detail=%s",
                     err, lvmps_err_name(err), (int)rs,
                     (unsigned long long)pinfo.items_expected,
                     (unsigned long long)info.items_expected,
                     (unsigned long long)pinfo.config_version,
                     (unsigned long long)info.config_version,
                     diag.detail ? diag.detail : "");
            if (err == LV_OK) {
                uint64_t pid2 = pinfo.assembly_id;
                int p_ok = 1;
                for (uint32_t st = 1u; st <= 9u; st++) {
                    memset(&sr, 0, sizeof(sr));
                    lv_err pe = g_svc.assembly->advance(g_svc.assembly->ctx, pid2, &sr, &diag);
                    if (pe != LV_OK || sr.stage != st || sr.outcome != LV_ASSEMBLY_OUTCOME_EXECUTED) {
                        p_ok = 0;
                        m3_check(&ctx, "permuted_attempt_all_stages_executed", 0,
                                 "stage=%u err=%u (%s) detail=%s", st, pe,
                                 lvmps_err_name(pe), diag.detail ? diag.detail : "");
                        break;
                    }
                }
                m3_check(&ctx, "permuted_attempt_all_stages_executed", p_ok == 1, "ok=%d", p_ok);
                if (p_ok) {
                    lv_assembly_info pinfo2;
                    memset(&pinfo2, 0, sizeof(pinfo2));
                    lv_err ge = g_svc.assembly->get(g_svc.assembly->ctx, pid2, &pinfo2, &diag);
                    m3_check(&ctx, "permuted_attempt_completed_same_counts_as_canonical",
                             ge == LV_OK && pinfo2.state == LV_ASSEMBLY_STATE_COMPLETED &&
                             pinfo2.stages_completed == 9u &&
                             pinfo2.items_expected == info2.items_expected &&
                             pinfo2.items_executed == info2.items_executed &&
                             pinfo2.items_failed == 0u &&
                             info2.items_failed == 0u,
                             "ge=%u state=%u stages=%u exp=%llu/%llu exec=%llu/%llu", ge,
                             pinfo2.state, pinfo2.stages_completed,
                             (unsigned long long)pinfo2.items_expected,
                             (unsigned long long)info2.items_expected,
                             (unsigned long long)pinfo2.items_executed,
                             (unsigned long long)info2.items_executed);
                    /* same published set: each content_hash has 2 PUBLISHED instances */
                    lv_protocol_instance_record rows[16];
                    size_t cnt = 0;
                    memset(rows, 0, sizeof(rows));
                    lv_err le = g_svc.proto->list_instances(g_svc.proto->ctx, M3_FX_REALM,
                                                            rows, 16u, &cnt, &diag);
                    int pubA = 0, pubB = 0;
                    for (size_t i = 0; i < cnt && le == LV_OK; i++) {
                        if (rows[i].state == LV_PROTOCOL_INSTANCE_PUBLISHED &&
                            rows[i].content_hash == g_hA) pubA++;
                        if (rows[i].state == LV_PROTOCOL_INSTANCE_PUBLISHED &&
                            rows[i].content_hash == g_hB) pubB++;
                    }
                    m3_check(&ctx, "permuted_attempt_publishes_same_instance_set",
                             le == LV_OK && pubA == 2 && pubB == 2,
                             "le=%u pubA=%d pubB=%d total=%zu", le, pubA, pubB, cnt);
                    /* slot_b bound like slot_a; slot_a untouched */
                    lv_slot_binding sba, sbb;
                    memset(&sba, 0, sizeof(sba));
                    memset(&sbb, 0, sizeof(sbb));
                    lv_err e1 = g_svc.slots->get_binding(g_svc.slots->ctx, g_slot_a, &sba, &diag);
                    lv_err e2 = g_svc.slots->get_binding(g_svc.slots->ctx, g_slot_b, &sbb, &diag);
                    m3_check(&ctx, "permuted_attempt_slot_binding_equivalent_to_canonical",
                             e1 == LV_OK && e2 == LV_OK &&
                             sba.state == LV_SLOT_STATE_BOUND && sbb.state == LV_SLOT_STATE_BOUND &&
                             sba.provider.instance == sbb.provider.instance &&
                             sba.provider.instance == g_prov1.instance &&
                             sba.content_hash == sbb.content_hash && sba.content_hash == g_hA &&
                             sba.interface_hash == sbb.interface_hash && sba.interface_hash == g_ifA &&
                             sba.binding_gen == 1u && sbb.binding_gen == 1u,
                             "e1=%u e2=%u state=%u/%u prov=%llu/%llu hash=%llx/%llx gen=%llu/%llu",
                             e1, e2, sba.state, sbb.state,
                             (unsigned long long)sba.provider.instance,
                             (unsigned long long)sbb.provider.instance,
                             (unsigned long long)sba.content_hash,
                             (unsigned long long)sbb.content_hash,
                             (unsigned long long)sba.binding_gen,
                             (unsigned long long)sbb.binding_gen);
                }
            }
        }

        /* --- failure injection: stage 9 fails (entry provider has no admission);
         *     rollback must undo stage 8 admission and not publish; old attempt1
         *     slot binding and instances must be retained. --- */
        {
            lv_slot_binding sb_before, sb_after;
            lv_protocol_instance_record rows[16];
            size_t cnt = 0;
            uint64_t old_gen = 0;
            memset(&sb_before, 0, sizeof(sb_before));
            g_svc.slots->get_binding(g_svc.slots->ctx, g_slot_a, &sb_before, &diag);
            old_gen = sb_before.binding_gen;

            lv_protocol_definition defs_f[1] = {g_defC};
            lv_module_group grps_f[1] = {g_grpC};
            lv_assembly_implementation impls_f[1] = {g_impl3};
            lv_assembly_admission adms_f[1];
            lv_allow_entry adm_e4;
            lv_allow_view_spec adm_v4;
            adms_f[0] = mk_adm(g_prov3, &g_auth3, &adm_e4, &adm_v4);
            memset(entries_fail, 0, sizeof(entries_fail));
            entries_fail[0].struct_size = (uint32_t)sizeof(entries_fail[0]);
            entries_fail[0].flags = LV_ASSEMBLY_ENTRY_NONE;
            entries_fail[0].provider = g_prov4; /* RUNNING but no admission installed */
            entries_fail[0].protocol_version = 1u;
            entries_fail[0].content_hash = g_hC;
            entries_fail[0].slot_id = 0u;
            entries_fail[0].service_key = "unused";
            lv_assembly_group_binding gbs_f[1];
            gbs_f[0].struct_size = (uint32_t)sizeof(gbs_f[0]);
            gbs_f[0].group_id = "m3v.asmC.grp";
            gbs_f[0].group_version = 1u;
            lv_assembly_request rf = req;
            rf.definition_count = 1u; rf.definitions = defs_f;
            rf.group_count = 1u; rf.groups = grps_f;
            rf.implementation_count = 1u; rf.implementations = impls_f;
            rf.component_count = 0u; rf.components = NULL;
            rf.group_binding_count = 1u; rf.group_bindings = gbs_f;
            rf.admission_count = 1u; rf.admissions = adms_f;
            rf.entry_count = 1u; rf.entries = entries_fail;
            memset(&info2, 0, sizeof(info2));
            err = g_svc.assembly->begin(g_svc.assembly->ctx, &rf, &info2, &diag);
            m3_check(&ctx, "failure_attempt_begin_ready", err == LV_OK, "err=%u (%s)",
                     err, lvmps_err_name(err));
            if (err == LV_OK) {
                fid = info2.assembly_id;
                lv_err fail_err = LV_OK;
                uint32_t failed_stage = 0u;
                int installed_adm = 0;
                for (uint32_t st = 1u; st <= 9u; st++) {
                    memset(&sr, 0, sizeof(sr));
                    fail_err = g_svc.assembly->advance(g_svc.assembly->ctx, fid, &sr, &diag);
                    if (st == 8u) {
                        lv_allow_binding ab;
                        memset(&ab, 0, sizeof(ab));
                        installed_adm = g_fx.services.constraint->get_binding(
                                            g_fx.services.constraint->ctx, &g_prov3, &ab, &diag) == LV_OK;
                    }
                    if (fail_err != LV_OK) {
                        failed_stage = st;
                        break;
                    }
                }
                m3_check(&ctx, "failure_injected_at_stage9_returns_error",
                         fail_err != LV_OK && failed_stage == 9u,
                         "err=%u (%s) failed_stage=%u detail=%s", fail_err,
                         lvmps_err_name(fail_err), failed_stage,
                         diag.detail ? diag.detail : "");
                m3_check(&ctx, "failure_attempt_stage8_admission_installed_before_failure",
                         installed_adm == 1, "installed=%d", installed_adm);
                lv_assembly_info finfo;
                memset(&finfo, 0, sizeof(finfo));
                err = g_svc.assembly->get(g_svc.assembly->ctx, fid, &finfo, &diag);
                m3_check(&ctx, "failed_attempt_terminal_aborted_or_isolated_with_honest_residual",
                         err == LV_OK &&
                         (finfo.state == LV_ASSEMBLY_STATE_ABORTED ||
                          finfo.state == LV_ASSEMBLY_STATE_ISOLATED) &&
                         ((finfo.state == LV_ASSEMBLY_STATE_ABORTED &&
                           finfo.residual_items == 0u) ||
                          (finfo.state == LV_ASSEMBLY_STATE_ISOLATED &&
                           finfo.residual_items > 0u && finfo.cleanup_ref != 0u)),
                         "state=%u residual=%llu cleanup=%llu", finfo.state,
                         (unsigned long long)finfo.residual_items,
                         (unsigned long long)finfo.cleanup_ref);
                /* no half publication for defC */
                memset(rows, 0, sizeof(rows));
                cnt = 0;
                err = g_svc.proto->list_instances(g_svc.proto->ctx, M3_FX_REALM, rows, 16u, &cnt, &diag);
                int pubC = 0, constructC = 0;
                for (size_t i = 0; i < cnt && err == LV_OK; i++) {
                    if (rows[i].content_hash == g_hC) {
                        if (rows[i].state == LV_PROTOCOL_INSTANCE_PUBLISHED) pubC++;
                        if (rows[i].state == LV_PROTOCOL_INSTANCE_CONSTRUCTED) constructC++;
                    }
                }
                m3_check(&ctx, "failed_attempt_no_half_published_instance",
                         err == LV_OK && pubC == 0, "publishedC=%d constructedC=%d", pubC, constructC);
                /* old attempt1 slot binding retained */
                memset(&sb_after, 0, sizeof(sb_after));
                err = g_svc.slots->get_binding(g_svc.slots->ctx, g_slot_a, &sb_after, &diag);
                m3_check(&ctx, "failed_attempt_retains_old_slot_binding",
                         err == LV_OK && sb_after.state == LV_SLOT_STATE_BOUND &&
                         sb_after.binding_gen == old_gen &&
                         sb_after.provider.instance == g_prov1.instance,
                         "err=%u state=%u gen=%llu (was %llu) provider=%llu", err,
                         sb_after.state, (unsigned long long)sb_after.binding_gen,
                         (unsigned long long)old_gen,
                         (unsigned long long)sb_after.provider.instance);
                /* stage 8 admission for prov3 undone */
                {
                    lv_allow_binding ab;
                    memset(&ab, 0, sizeof(ab));
                    lv_err e2 = g_fx.services.constraint->get_binding(
                                    g_fx.services.constraint->ctx, &g_prov3, &ab, &diag);
                    lv_gate_versions gv3;
                    memset(&gv3, 0, sizeof(gv3));
                    lv_err e3 = lvmps_gate_get_versions((const lv_gate *)g_fx.gate, &g_prov3, &gv3, &diag);
                    m3_check(&ctx, "failed_attempt_undoes_new_admission_binding",
                             e2 != LV_OK, "constraint_get_binding=%u gate_get_versions=%u",
                             e2, e3);
                }
                /* advance after failure rejected (not resumable) */
                memset(&sr, 0, sizeof(sr));
                err = g_svc.assembly->advance(g_svc.assembly->ctx, fid, &sr, &diag);
                m3_check(&ctx, "failed_attempt_not_resumable",
                         rej(err, diag.reason, LV_E_NOT_READY, LV_REASON_NOT_READY) &&
                         tok(&diag, "assembly.phase"),
                         "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                         diag.detail ? diag.detail : "");
            }
        }

        /* --- mid-attempt abort: begin valid, advance 2 stages, abort --- */
        {
            lv_assembly_request ra = req;
            ra.entry_count = 0u; ra.entries = NULL;
            ra.admission_count = 0u; ra.admissions = NULL;
            ra.implementation_count = 0u; ra.implementations = NULL;
            ra.group_binding_count = 0u; ra.group_bindings = NULL;
            ra.component_count = 0u; ra.components = NULL;
            lv_assembly_info ai;
            lv_assembly_abort ab;
            lv_assembly_rollback_report rb;
            memset(&ai, 0, sizeof(ai));
            err = g_svc.assembly->begin(g_svc.assembly->ctx, &ra, &ai, &diag);
            m3_check(&ctx, "mid_attempt_begin_ready", err == LV_OK, "err=%u (%s)",
                     err, lvmps_err_name(err));
            if (err == LV_OK) {
                lv_assembly_stage_record s1, s2;
                memset(&s1, 0, sizeof(s1));
                memset(&s2, 0, sizeof(s2));
                lv_err e1 = g_svc.assembly->advance(g_svc.assembly->ctx, ai.assembly_id, &s1, &diag);
                lv_err e2 = g_svc.assembly->advance(g_svc.assembly->ctx, ai.assembly_id, &s2, &diag);
                memset(&ab, 0, sizeof(ab));
                ab.struct_size = (uint32_t)sizeof(ab);
                m3_op(&g_fx, &ab.op);
                ab.actor = g_actor;
                ab.reason = LV_REASON_NONE;
                ab.evidence = m3_evidence();
                memset(&rb, 0, sizeof(rb));
                err = g_svc.assembly->abort(g_svc.assembly->ctx, ai.assembly_id, &ab, &rb, &diag);
                m3_check(&ctx, "abort_mid_attempt_undoes_completed_stages",
                         e1 == LV_OK && e2 == LV_OK && err == LV_OK &&
                         rb.stages_undone >= 2u &&
                         (rb.state == LV_ASSEMBLY_STATE_ABORTED ||
                          rb.state == LV_ASSEMBLY_STATE_ISOLATED),
                         "e1=%u e2=%u err=%u state=%u undone=%u", e1, e2, err,
                         rb.state, rb.stages_undone);
            }
        }
    }

    (void)ctx;
    return m3_finish(&ctx);
}

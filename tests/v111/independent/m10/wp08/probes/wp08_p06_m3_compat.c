/* M10-WP08-P06: old M3-style assembly request compatibility under M10 D-5:
 * no type pin, no disposal declaration, explicit expected auth_version equal to
 * the real M1 snapshot version, protocol-only + slot-bound entries, nine stages
 * complete, gate tuple uses observed auth version (never synthetic 1), reports
 * carry TYPE/DISPOSAL NOT_APPLICABLE, slot binding published. Public ABI only.
 * Also records that the unmodified old independent M3-P03 probe needs the new
 * governance-actor auth observation (D-5) in its setup (see audit report). */
#define _GNU_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include "wp08_env.h"
#include <stdio.h>
#include <string.h>

static wp08_ctx g_ctx;

int main(void) {
    wp08_env e;
    lv_diag diag, d2;
    wp08_proto proto;
    wp08_proto *pl[1];
    wp08_bundle b;
    lv_cell_id root, dummy, prov;
    uint64_t root_auth = 0u, dummy_auth = 0u, prov_auth = 0u;
    uint64_t aid = 0u, slot_id = 0u;
    lv_assembly_info info;
    lv_assembly_stage_record sr;
    lv_assembly_verify_report stored;
    lv_gate_versions gv;
    lv_allow_binding binding;
    lv_slot_spec ss;
    lv_slot_info si;
    lv_slot_binding sb;
    uint32_t fail_stage = 0u;
    lv_err err;

    wp08_init(&g_ctx, "M10-WP08-P06");
    memset(&diag, 0, sizeof(diag)); memset(&d2, 0, sizeof(d2));
    memset(&gv, 0, sizeof(gv)); memset(&si, 0, sizeof(si)); memset(&sb, 0, sizeof(sb));
    lvmps_diag_clear(&diag); lvmps_diag_clear(&d2);
    err = wp08_env_start(&e, NULL, &diag);
    wp08_check(&g_ctx, "setup_boot", err == LV_OK, "err=%u detail=%s", err, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);
    err = wp08_make_cell(&e, (lv_cell_id){0,0,0}, 0u, 8u, 4000u, &root);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, root, &root_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &dummy);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, dummy, &dummy_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &prov);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, prov, &prov_auth);
    if (err == LV_OK) err = wp08_register_domain(&e, root, &diag);
    wp08_proto_init(&proto, "wp08.p06.legacy", prov);
    if (err == LV_OK) err = wp08_proto_register(&e, &proto, root, root_auth, &diag);
    wp08_check(&g_ctx, "setup_cells_auth_definition", err == LV_OK && prov_auth > 1u,
               "err=%u prov_auth=%llu detail=%s", err, (unsigned long long)prov_auth, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);

    memset(&ss, 0, sizeof(ss));
    ss.struct_size = (uint32_t)sizeof(ss);
    ss.realm = WP08_REALM;
    ss.service_key = "wp08.p06.svc";
    ss.protocol_id = proto.id;
    lvmps_diag_clear(&diag);
    err = e.slots->create_slot(e.slots->ctx, &ss, &slot_id, &diag);
    wp08_check(&g_ctx, "legacy_slot_created", err == LV_OK && slot_id != 0u,
               "err=%u slot=%llu detail=%s", err, (unsigned long long)slot_id, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);

    pl[0] = &proto;
    wp08_bundle_build(&e, &b, root, pl, 1u);
    /* old M3 style: no type pin, no disposal, explicit expected auth version,
     * entry publishes instance AND binds slot. */
    b.adm[0].type_pin = (lv_type_pin){0};
    b.adm[0].disposal_version = 0u;
    b.adm[0].auth_version = prov_auth;
    b.adm[0].mode = (uint32_t)LV_MODE_RESTRICTED;
    b.ent[0].flags = 0u;
    b.ent[0].slot_id = slot_id;
    b.ent[0].service_key = "wp08.p06.svc";
    memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&diag);
    err = e.as->begin(e.as->ctx, &b.req, &info, &diag);
    aid = info.assembly_id;
    if (err == LV_OK) err = wp08_advance(&e, aid, 9u, &sr, &fail_stage, &diag);
    wp08_check(&g_ctx, "legacy_request_nine_stages_complete", err == LV_OK && fail_stage == 0u && sr.stage == 9u,
               "err=%s fail_stage=%u stage=%u detail=%s", lvmps_err_name(err), fail_stage,
               sr.stage, wp08_detail(&diag));
    if (err == LV_OK) {
        memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
        (void)e.as->get(e.as->ctx, aid, &info, &d2);
        wp08_check(&g_ctx, "legacy_attempt_completed_state", info.state == (uint32_t)LV_ASSEMBLY_STATE_COMPLETED &&
                   info.stages_completed == 9u, "state=%u stages=%u", info.state, info.stages_completed);
        lvmps_diag_clear(&d2);
        {
            lv_err ge = lvmps_gate_get_versions(e.fx.gate, &prov, &gv, &d2);
            lv_err ce = e.fx.services.constraint->get_binding(e.fx.services.constraint->ctx, &prov, &binding, &d2);
            wp08_check(&g_ctx, "legacy_gate_tuple_real_observed_auth_and_zero_optional_versions",
                       ge == LV_OK && ce == LV_OK && gv.auth_version == prov_auth &&
                       gv.auth_version != 1u && gv.type_version == 0u && gv.disposal_version == 0u &&
                       gv.constraint_version == binding.constraint_version &&
                       gv.view_epoch == binding.view_epoch,
                       "ge=%s ce=%s auth=%llu/%llu type=%llu disp=%llu cver=%llu/%llu",
                       lvmps_err_name(ge), lvmps_err_name(ce),
                       (unsigned long long)gv.auth_version, (unsigned long long)prov_auth,
                       (unsigned long long)gv.type_version, (unsigned long long)gv.disposal_version,
                       (unsigned long long)gv.constraint_version,
                       (unsigned long long)binding.constraint_version);
        }
        memset(&stored, 0, sizeof(stored)); stored.struct_size = (uint32_t)sizeof(stored);
        lvmps_diag_clear(&d2);
        {
            lv_err re = e.as->get_verification(e.as->ctx, aid, &prov, &stored, &d2);
            wp08_check(&g_ctx, "legacy_stored_report_type_disposal_not_applicable_auth_ready",
                       re == LV_OK && stored.all_ready == 1u &&
                       wp08_item(&stored,1u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
                       wp08_item(&stored,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
                       wp08_item(&stored,2u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
                       wp08_item(&stored,2u)->observed_version == prov_auth &&
                       wp08_item(&stored,2u)->expected_version == prov_auth &&
                       stored.auth_version == prov_auth && stored.type_version == 0u &&
                       stored.disposal_version == 0u,
                       "re=%s all=%u type_state=%u disp_state=%u auth_state=%u obs=%llu exp=%llu",
                       lvmps_err_name(re), stored.all_ready,
                       wp08_item(&stored,1u)->state, wp08_item(&stored,3u)->state,
                       wp08_item(&stored,2u)->state,
                       (unsigned long long)wp08_item(&stored,2u)->observed_version,
                       (unsigned long long)wp08_item(&stored,2u)->expected_version);
        }
        memset(&si, 0, sizeof(si)); si.struct_size = (uint32_t)sizeof(si);
        lvmps_diag_clear(&d2);
        {
            lv_err se = e.slots->get_slot(e.slots->ctx, slot_id, &si, &d2);
            wp08_check(&g_ctx, "legacy_entry_slot_bound_and_published",
                       se == LV_OK && si.state == (uint32_t)LV_SLOT_STATE_BOUND &&
                       si.provider.realm == prov.realm && si.provider.instance == prov.instance,
                       "get_slot=%s state=%u provider_instance=%llu/%llu", lvmps_err_name(se),
                       si.state, (unsigned long long)si.provider.instance,
                       (unsigned long long)prov.instance);
        }
    }
    return wp08_finish(&g_ctx);
}

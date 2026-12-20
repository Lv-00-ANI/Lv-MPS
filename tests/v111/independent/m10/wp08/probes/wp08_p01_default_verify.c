/* M10-WP08-P01: default verifier (no configured verifier) five-dimension
 * deep verification, real service observation, stored report, stage 8 gate
 * tuple from real observed values (no synthetic auth_version=1), stage 9
 * publish. Oracle: D13 5.2/6.x/12.5, P-013 D3/D4/D7, assembly.h M10 C2,
 * v111-m10-contract-review D-4/D-5. Independent public-ABI probe. */
#define _POSIX_C_SOURCE 200809L
#include "wp08_env.h"

#include <stdio.h>
#include <string.h>

static wp08_ctx g_ctx;

static int instances_published(wp08_env *e, uint64_t hash, uint32_t *out_state) {
    lv_protocol_instance_record recs[32];
    size_t n = 0u, i;
    lv_diag d;
    lvmps_diag_clear(&d);
    memset(recs, 0, sizeof(recs));
    if (e->proto->list_instances(e->proto->ctx, WP08_REALM, recs, 32u, &n, &d) != LV_OK) {
        return -1;
    }
    for (i = 0u; i < n && i < 32u; ++i) {
        if (recs[i].content_hash == hash) {
            if (out_state != NULL) *out_state = recs[i].state;
            return 1;
        }
    }
    return 0;
}

int main(void) {
    wp08_env e;
    lv_diag diag;
    wp08_proto proto;
    wp08_bundle b;
    wp08_proto *plist[1];
    lv_type_pin pin;
    lv_type_record trec;
    lv_cell_id root, prov, dummy;
    uint64_t root_auth = 0u, prov_auth = 0u, dummy_auth = 0u;
    uint64_t aid = 0u;
    lv_assembly_admission adm;
    lv_assembly_verify_report rep, stored;
    lv_assembly_info info;
    lv_assembly_stage_record sr;
    lv_allow_binding binding;
    lv_gate_versions gv, gv0;
    uint32_t fail_stage = 0u;
    lv_err err;
    lv_diag d2;

    wp08_init(&g_ctx, "M10-WP08-P01");
    memset(&diag, 0, sizeof(diag));
    lvmps_diag_clear(&diag);
    memset(&binding, 0, sizeof(binding));
    binding.struct_size = (uint32_t)sizeof(binding);
    memset(&gv, 0, sizeof(gv));
    memset(&gv0, 0, sizeof(gv0));

    err = wp08_env_start(&e, NULL, &diag);
    wp08_check(&g_ctx, "setup_boot_initial_and_real_services", err == LV_OK,
               "err=%u (%s) detail=%s", err, lvmps_err_name(err), wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);

    err = wp08_make_cell(&e, (lv_cell_id){0, 0, 0}, 0u, 8u, 4000u, &root);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, root, &root_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &prov);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, prov, &prov_auth);
    /* Bind an extra cell first so the provider's observed auth_version is > 1;
     * a synthetic constant auth_version=1 would then be observable. */
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &dummy);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, dummy, &dummy_auth);
    wp08_check(&g_ctx, "setup_cells_and_m1_auth_snapshots", err == LV_OK && prov_auth > 1u,
               "err=%u root_auth=%llu dummy_auth=%llu prov_auth=%llu", err,
               (unsigned long long)root_auth, (unsigned long long)dummy_auth,
               (unsigned long long)prov_auth);
    if (err != LV_OK) return wp08_finish(&g_ctx);

    err = wp08_register_domain(&e, root, &diag);
    wp08_proto_init(&proto, "wp08.p01.alpha", prov);
    if (err == LV_OK) err = wp08_proto_register(&e, &proto, root, root_auth, &diag);
    wp08_check(&g_ctx, "setup_domain_and_definition_registered",
               err == LV_OK && proto.content_hash != 0u,
               "err=%u hash=%llx detail=%s", err,
               (unsigned long long)proto.content_hash, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);

    err = wp08_base_memory_pin(&e, &pin, &trec);
    wp08_check(&g_ctx, "setup_base_memory_pin_from_real_type_registry",
               err == LV_OK && pin.type_id != 0u && pin.type_version != 0u &&
               pin.content_hash != 0u && trec.checker.checker_id != NULL,
               "err=%u type_id=%llu ver=%llu hash=%llx checker=%s", err,
               (unsigned long long)pin.type_id, (unsigned long long)pin.type_version,
               (unsigned long long)pin.content_hash,
               trec.checker.checker_id ? trec.checker.checker_id : "(null)");
    if (err != LV_OK) return wp08_finish(&g_ctx);

    plist[0] = &proto;
    wp08_bundle_build(&e, &b, root, plist, 1u);
    b.adm[0].type_pin = pin;

    /* ---- 1. verify_admission positive: all five dimensions from real state */
    {
        lv_allow_binding before;
        lv_err gbefore, gafter;
        memset(&before, 0, sizeof(before));
        before.struct_size = (uint32_t)sizeof(before);
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        gbefore = e.fx.services.constraint->get_binding(
            e.fx.services.constraint->ctx, &prov, &before, NULL);
        err = e.as->verify_admission(e.as->ctx, &b.adm[0], &rep, &diag);
        lvmps_diag_clear(&d2);
        gafter = e.fx.services.constraint->get_binding(
            e.fx.services.constraint->ctx, &prov, &before, &d2);
        wp08_check(&g_ctx, "verify_admission_positive_all_ready", err == LV_OK && rep.all_ready == 1u,
                   "err=%u all_ready=%u first_dim=%u first_status=%s detail=%s",
                   err, rep.all_ready, rep.first_failed_dimension,
                   lvmps_err_name(rep.first_status), wp08_detail(&diag));
        wp08_check(&g_ctx, "verify_admission_no_gate_tuple_or_view_installed",
                   gbefore != LV_OK && gafter != LV_OK,
                   "get_binding before=%s after=%s", lvmps_err_name(gbefore), lvmps_err_name(gafter));
        wp08_check(&g_ctx, "report_type_ready_real_observed",
                   wp08_item_ok(&rep, LV_ASSEMBLY_VERIFY_TYPE) &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_TYPE)->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_TYPE)->observed_version == pin.type_version &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_TYPE)->observed_ref_hash == pin.content_hash &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_TYPE)->expected_version == pin.type_version &&
                   rep.type_version == pin.type_version,
                   "state=%u obs_ver=%llu exp_ver=%llu obs_hash=%llx", wp08_item(&rep, 1u)->state,
                   (unsigned long long)wp08_item(&rep, LV_ASSEMBLY_VERIFY_TYPE)->observed_version,
                   (unsigned long long)wp08_item(&rep, LV_ASSEMBLY_VERIFY_TYPE)->expected_version,
                   (unsigned long long)wp08_item(&rep, LV_ASSEMBLY_VERIFY_TYPE)->observed_ref_hash);
        wp08_check(&g_ctx, "report_auth_ready_real_observed_not_synthesized",
                   wp08_item_ok(&rep, LV_ASSEMBLY_VERIFY_AUTH) &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->observed_version == prov_auth &&
                   rep.auth_version == prov_auth && rep.auth_version != 1u &&
                   (wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->flags &
                    (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING) != 0u,
                   "obs=%llu rep.auth=%llu prov_auth=%llu flags=%x",
                   (unsigned long long)wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->observed_version,
                   (unsigned long long)rep.auth_version, (unsigned long long)prov_auth,
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->flags);
        wp08_check(&g_ctx, "report_disposal_not_applicable_when_undeclared",
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_DISPOSAL)->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_DISPOSAL)->status == LV_OK &&
                   rep.disposal_version == 0u,
                   "state=%u status=%s rep.disposal=%llu", wp08_item(&rep, 3u)->state,
                   lvmps_err_name(wp08_item(&rep, 3u)->status),
                   (unsigned long long)rep.disposal_version);
        wp08_check(&g_ctx, "report_mode_ready_restricted_actual",
                   wp08_item_ok(&rep, LV_ASSEMBLY_VERIFY_MODE) &&
                   rep.mode == (uint32_t)LV_MODE_RESTRICTED &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_MODE)->observed_version == 0u,
                   "state=%u mode=%u obs=%llu", wp08_item(&rep, 4u)->state, rep.mode,
                   (unsigned long long)wp08_item(&rep, 4u)->observed_version);
        wp08_check(&g_ctx, "report_constraint_ready_observed_nonzero",
                   wp08_item_ok(&rep, LV_ASSEMBLY_VERIFY_CONSTRAINT) &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_CONSTRAINT)->observed_version != 0u &&
                   rep.constraint_version != 0u &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_CONSTRAINT)->observed_ref_hash != 0u,
                   "state=%u obs=%llu rep.constraint=%llu ref=%llx",
                   wp08_item(&rep, 5u)->state,
                   (unsigned long long)wp08_item(&rep, 5u)->observed_version,
                   (unsigned long long)rep.constraint_version,
                   (unsigned long long)wp08_item(&rep, 5u)->observed_ref_hash);
    }

    /* ---- 2. admission.auth_version expected semantics: 0 adopt / exact / mismatch */
    {
        lv_assembly_admission a2 = b.adm[0];
        a2.auth_version = prov_auth;
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        err = e.as->verify_admission(e.as->ctx, &a2, &rep, &diag);
        wp08_check(&g_ctx, "admission_auth_version_equal_observed_accepted",
                   err == LV_OK && rep.all_ready == 1u && rep.auth_version == prov_auth &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->expected_version == prov_auth,
                   "err=%u all_ready=%u rep.auth=%llu exp=%llu", err, rep.all_ready,
                   (unsigned long long)rep.auth_version,
                   (unsigned long long)wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->expected_version);
        a2.auth_version = prov_auth + 100u;
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        err = e.as->verify_admission(e.as->ctx, &a2, &rep, &diag);
        wp08_check(&g_ctx, "admission_auth_version_mismatch_named_fail_closed",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
                   rep.first_status == LV_E_CONSTRAINT_CHANGED &&
                   rep.first_reason == LV_REASON_VERSION_MISMATCH &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->observed_version == prov_auth &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->expected_version == prov_auth + 100u &&
                   wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->diag.detail != NULL &&
                   strcmp(wp08_item(&rep, LV_ASSEMBLY_VERIFY_AUTH)->diag.detail, LVMPS_DETAIL_ASSEMBLY_BINDING) == 0,
                   "err=%u all_ready=%u first=%u status=%s reason=%s obs=%llu exp=%llu detail=%s",
                   err, rep.all_ready, rep.first_failed_dimension,
                   lvmps_err_name(rep.first_status), lvmps_reason_name(rep.first_reason),
                   (unsigned long long)wp08_item(&rep, 2u)->observed_version,
                   (unsigned long long)wp08_item(&rep, 2u)->expected_version,
                   wp08_item(&rep, 2u)->diag.detail ? wp08_item(&rep, 2u)->diag.detail : "(null)");
    }

    /* ---- 3. full nine-stage assembly with default verifier, stage 8 observed tuple */
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&diag);
    err = e.as->begin(e.as->ctx, &b.req, &info, &diag);
    aid = info.assembly_id;
    wp08_check(&g_ctx, "assembly_begin_ok", err == LV_OK && aid != 0u,
               "err=%u aid=%llu detail=%s", err, (unsigned long long)aid, wp08_detail(&diag));
    if (err == LV_OK) {
        err = wp08_advance(&e, aid, 7u, &sr, &fail_stage, &diag);
        wp08_check(&g_ctx, "assembly_stages_1_to_7_execute", err == LV_OK && fail_stage == 0u,
                   "err=%u fail_stage=%u detail=%s", err, fail_stage, wp08_detail(&diag));
        lvmps_diag_clear(&d2);
        {
            lv_err g0 = lvmps_gate_get_versions(e.fx.gate, &prov, &gv0, &d2);
            wp08_check(&g_ctx, "before_stage8_no_gate_tuple_for_provider",
                       g0 != LV_OK, "gate_get_versions=%s detail=%s", lvmps_err_name(g0),
                       wp08_detail(&d2));
        }
        if (err == LV_OK) {
            err = wp08_advance(&e, aid, 8u, &sr, &fail_stage, &diag);
            wp08_check(&g_ctx, "stage8_installs_admission_with_default_verifier",
                       err == LV_OK && fail_stage == 0u && sr.stage == 8u &&
                       sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_EXECUTED,
                       "err=%u fail_stage=%u stage=%u outcome=%u detail=%s",
                       err, fail_stage, sr.stage, sr.outcome, wp08_detail(&diag));
        }
        if (err == LV_OK) {
            lvmps_diag_clear(&d2);
            memset(&binding, 0, sizeof(binding));
            binding.struct_size = (uint32_t)sizeof(binding);
            {
                lv_err ce = e.fx.services.constraint->get_binding(
                    e.fx.services.constraint->ctx, &prov, &binding, &d2);
                wp08_check(&g_ctx, "stage8_constraint_binding_observable", ce == LV_OK &&
                           binding.view_id != 0u && binding.constraint_version != 0u &&
                           binding.view_epoch != 0u,
                           "get_binding=%s view=%llu cver=%llu epoch=%llu", lvmps_err_name(ce),
                           (unsigned long long)binding.view_id,
                           (unsigned long long)binding.constraint_version,
                           (unsigned long long)binding.view_epoch);
            }
            lvmps_diag_clear(&d2);
            {
                lv_err ge = lvmps_gate_get_versions(e.fx.gate, &prov, &gv, &d2);
                wp08_check(&g_ctx, "stage8_gate_tuple_uses_real_observed_auth_version",
                           ge == LV_OK && gv.auth_version == prov_auth && gv.auth_version != 1u &&
                           gv.type_version == pin.type_version && gv.disposal_version == 0u,
                           "get_versions=%s auth=%llu prov_auth=%llu type=%llu disp=%llu",
                           lvmps_err_name(ge), (unsigned long long)gv.auth_version,
                           (unsigned long long)prov_auth, (unsigned long long)gv.type_version,
                           (unsigned long long)gv.disposal_version);
                wp08_check(&g_ctx, "stage8_gate_tuple_constraint_fields_match_installed_binding",
                           ge == LV_OK && gv.view_epoch == binding.view_epoch &&
                           gv.constraint_version == binding.constraint_version &&
                           gv.binding_gen == 1u && gv.task_gen == 1u && gv.service_gen == 1u,
                           "epoch=%llu/%llu cver=%llu/%llu bg=%llu tg=%llu sg=%llu",
                           (unsigned long long)gv.view_epoch,
                           (unsigned long long)binding.view_epoch,
                           (unsigned long long)gv.constraint_version,
                           (unsigned long long)binding.constraint_version,
                           (unsigned long long)gv.binding_gen,
                           (unsigned long long)gv.task_gen,
                           (unsigned long long)gv.service_gen);
            }
            memset(&stored, 0, sizeof(stored));
            stored.struct_size = (uint32_t)sizeof(stored);
            lvmps_diag_clear(&d2);
            {
                lv_err re = e.as->get_verification(e.as->ctx, aid, &prov, &stored, &d2);
                wp08_check(&g_ctx, "get_verification_returns_stored_ready_report",
                           re == LV_OK && stored.all_ready == 1u &&
                           stored.auth_version == prov_auth &&
                           stored.type_version == pin.type_version &&
                           stored.constraint_version == binding.constraint_version &&
                           stored.view_epoch == binding.view_epoch &&
                           stored.mode == (uint32_t)LV_MODE_RESTRICTED &&
                           wp08_item(&stored, LV_ASSEMBLY_VERIFY_CONSTRAINT)->observed_version ==
                               binding.constraint_version,
                           "err=%s all_ready=%u auth=%llu/%llu cver=%llu/%llu epoch=%llu/%llu detail=%s",
                           lvmps_err_name(re), stored.all_ready,
                           (unsigned long long)stored.auth_version, (unsigned long long)prov_auth,
                           (unsigned long long)stored.constraint_version,
                           (unsigned long long)binding.constraint_version,
                           (unsigned long long)stored.view_epoch,
                           (unsigned long long)binding.view_epoch, wp08_detail(&d2));
            }
            lvmps_diag_clear(&d2);
            {
                lv_protocol_instance_spec ispec;
                lv_protocol_governance gov;
                lv_protocol_instance_record irec;
                /* Discover the newly constructed instance for proto.content_hash
                 * through the public list; it must be CONSTRUCTED before stage 9. */
                (void)ispec; (void)gov; (void)irec;
                {
                    uint32_t ist = 0u;
                    int found = instances_published(&e, proto.content_hash, &ist);
                    wp08_check(&g_ctx, "stage8_instance_constructed_not_yet_published",
                               found == 1 && ist == (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED,
                               "found=%d state=%u", found, ist);
                }
            }
        }
        if (err == LV_OK) {
            err = wp08_advance(&e, aid, 9u, &sr, &fail_stage, &diag);
            wp08_check(&g_ctx, "stage9_enables_all_ready_entry",
                       err == LV_OK && fail_stage == 0u && sr.stage == 9u &&
                       sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_EXECUTED,
                       "err=%u fail_stage=%u stage=%u outcome=%u detail=%s",
                       err, fail_stage, sr.stage, sr.outcome, wp08_detail(&diag));
            if (err == LV_OK) {
                uint32_t ist = 0u;
                int found = instances_published(&e, proto.content_hash, &ist);
                wp08_check(&g_ctx, "stage9_publishes_instance", found == 1 &&
                           ist == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED,
                           "found=%d state=%u", found, ist);
            }
        }
    }

    /* ---- 4. get_verification / verify_admission argument + unknown mapping */
    {
        lv_assembly_verify_report r2;
        memset(&r2, 0, sizeof(r2));
        r2.struct_size = (uint32_t)sizeof(r2);
        lvmps_diag_clear(&diag);
        err = e.as->get_verification(e.as->ctx, aid + 9999u, &prov, &r2, &diag);
        wp08_check(&g_ctx, "get_verification_unknown_assembly_stale_handle",
                   err == LV_E_STALE_HANDLE && diag.reason == LV_REASON_HANDLE_STALE &&
                   wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_UNKNOWN),
                   "err=%s reason=%s detail=%s", lvmps_err_name(err),
                   lvmps_reason_name(diag.reason), wp08_detail(&diag));
        lvmps_diag_clear(&diag);
        err = e.as->get_verification(e.as->ctx, aid, &dummy, &r2, &diag);
        wp08_check(&g_ctx, "get_verification_unverified_cell_not_ready",
                   err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                   (wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_RELATION) ||
                    wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_PHASE)),
                   "err=%s reason=%s detail=%s", lvmps_err_name(err),
                   lvmps_reason_name(diag.reason), wp08_detail(&diag));
        lvmps_diag_clear(&diag);
        err = e.as->verify_admission(e.as->ctx, NULL, &r2, &diag);
        wp08_check(&g_ctx, "verify_admission_bad_args_internal_args",
                   err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL &&
                   wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_ARGS),
                   "err=%s reason=%s detail=%s", lvmps_err_name(err),
                   lvmps_reason_name(diag.reason), wp08_detail(&diag));
        lvmps_diag_clear(&diag);
        err = e.as->get_verification(e.as->ctx, aid, &prov, NULL, &diag);
        wp08_check(&g_ctx, "get_verification_null_out_internal_args",
                   err == LV_E_INTERNAL && wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_ARGS),
                   "err=%s detail=%s", lvmps_err_name(err), wp08_detail(&diag));
    }

    (void)adm;
    return wp08_finish(&g_ctx);
}

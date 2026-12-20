/* M10-WP08-P02: default verifier negative/state matrix (public ABI only):
 * TYPE pin version/hash/missing target; AUTH missing, explicit M1 default,
 * real user-plugin AuthBinding READY/expiry/revocation/version+generation
 * mismatch; DISPOSAL absent/kernel-default/domain/plugin/unavailable/corrupt/
 * expired/revoked/version mismatch; MODE actual restricted/unrestricted grant/
 * revoked grant; CONSTRAINT compile failure and repeated verify_admission
 * capacity behaviour. Oracle: assembly.h M10 C2 dimension mapping, P-013 D3/D7,
 * contract review D-4/D-5. */
#define _GNU_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include "wp08_env.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static wp08_ctx g_ctx;

static lv_err verify_adm(wp08_env *e, const lv_assembly_admission *adm,
                         lv_assembly_verify_report *rep, lv_diag *d) {
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    lvmps_diag_clear(d);
    return e->as->verify_admission(e->as->ctx, adm, rep, d);
}

static int item_is_fail(const lv_assembly_verify_report *rep, uint32_t dim) {
    const lv_assembly_verify_item *it = wp08_item(rep, dim);
    return it != NULL && it->state != (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
           it->state != (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
           it->status != LV_OK && it->diag.detail != NULL &&
           strcmp(it->diag.detail, LVMPS_DETAIL_ASSEMBLY_BINDING) == 0;
}

int main(void) {
    wp08_env e;
    lv_diag diag;
    wp08_proto proto, proto_user, proto_disp;
    wp08_bundle b;
    wp08_proto *plist[1];
    lv_type_pin pin, badpin;
    lv_type_record trec;
    lv_cell_id root, prov, dummy, unbound, u_user, u_exp, u_rev, u_dom, ucell, p_disp, mid;
    uint64_t root_auth = 0u, prov_auth = 0u, dummy_auth = 0u;
    uint64_t u_user_auth = 0u, u_exp_auth = 0u, u_rev_auth = 0u, u_dom_auth = 0u;
    uint64_t p_disp_auth = 0u;
    lv_assembly_admission adm;
    lv_assembly_verify_report rep, stored;
    lv_assembly_stage_record sr;
    lv_gate_versions gv;
    lv_allow_binding binding;
    uint32_t fail_stage = 0u;
    uint64_t aid = 0u;
    lv_err err;
    lv_diag d2;
    m4_prov p_user, p_exp, p_rev, p_uc;
    lv_binding_record bout;
    lv_binding_key kcell;
    lv_auth_local_binding lb;
    m4_mode_grant_spec ms;
    lv_binding_record grant;
    lv_mono_time now;
    uint64_t user_ver = 5u, exp_ver = 6u, rev_ver = 7u;
    uint64_t gen_user = 0u, gen_exp = 0u, gen_rev = 0u;
    uint64_t dhash = 0u;
    uint64_t ucell_auth = 0u;

    wp08_init(&g_ctx, "M10-WP08-P02");
    memset(&diag, 0, sizeof(diag));
    lvmps_diag_clear(&diag);
    memset(&gv, 0, sizeof(gv));

    err = wp08_env_start(&e, NULL, &diag);
    wp08_check(&g_ctx, "setup_boot", err == LV_OK, "err=%u detail=%s", err, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);

    if (err == LV_OK) {
        err = wp08_make_cell(&e, (lv_cell_id){0,0,0}, 0u, 8u, 4000u, &root);
        if (err == LV_OK) err = wp08_bind_auth_m1(&e, root, &root_auth);
        if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &prov);
        if (err == LV_OK) err = wp08_bind_auth_m1(&e, prov, &prov_auth);
        if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &dummy);
        if (err == LV_OK) err = wp08_bind_auth_m1(&e, dummy, &dummy_auth);
        if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &unbound);
        if (err == LV_OK) err = wp08_register_domain(&e, root, &diag);
    }
    wp08_check(&g_ctx, "setup_cells_root_prov_dummy_unbound", err == LV_OK && root_auth > 0u &&
               prov_auth > 1u, "err=%u root=%llu prov=%llu", err,
               (unsigned long long)root_auth, (unsigned long long)prov_auth);
    if (err != LV_OK) return wp08_finish(&g_ctx);

    err = wp08_base_memory_pin(&e, &pin, &trec);
    wp08_proto_init(&proto, "wp08.p02.alpha", prov);
    if (err == LV_OK) err = wp08_proto_register(&e, &proto, root, root_auth, &diag);
    wp08_check(&g_ctx, "setup_pin_and_definition", err == LV_OK, "err=%u detail=%s",
               err, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);
    plist[0] = &proto;
    wp08_bundle_build(&e, &b, root, plist, 1u);
    adm = b.adm[0];

    /* ---------------- TYPE dimension ---------------- */
    {
        lv_assembly_admission a = adm;
        a.type_pin = pin;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "type_valid_pin_ready", err == LV_OK && rep.all_ready == 1u &&
                   wp08_item_ok(&rep, 1u) &&
                   wp08_item(&rep, 1u)->observed_version == pin.type_version &&
                   wp08_item(&rep, 1u)->observed_ref_hash == pin.content_hash,
                   "err=%u state=%u all=%u obs=%llu", err, wp08_item(&rep,1u)->state,
                   rep.all_ready, (unsigned long long)wp08_item(&rep,1u)->observed_version);
        a.type_pin = pin;
        a.type_pin.type_version = trec.type_version + 1u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "type_pin_nonexistent_version_named_absent",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_TYPE &&
                   item_is_fail(&rep, 1u) &&
                   wp08_item(&rep,1u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT &&
                   (rep.first_status == LV_E_OUT_OF_SCOPE ||
                    rep.first_status == LV_E_UNJUDGED) &&
                   (rep.first_reason == LV_REASON_MISSING_COVERAGE ||
                    rep.first_reason == LV_REASON_CHECKER_UNAVAILABLE),
                   "all=%u first=%u status=%s reason=%s item_state=%u obs=%llu exp=%llu",
                   rep.all_ready, rep.first_failed_dimension,
                   lvmps_err_name(rep.first_status), lvmps_reason_name(rep.first_reason),
                   wp08_item(&rep,1u)->state,
                   (unsigned long long)wp08_item(&rep,1u)->observed_version,
                   (unsigned long long)wp08_item(&rep,1u)->expected_version);
        a.type_pin = pin;
        a.type_pin.content_hash ^= 0x1u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "type_pin_content_hash_mismatch_fail_closed",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_TYPE &&
                   item_is_fail(&rep, 1u) &&
                   (rep.first_status == LV_E_CONSTRAINT_CHANGED ||
                    rep.first_status == LV_E_TYPE_MISMATCH) &&
                   (rep.first_reason == LV_REASON_VERSION_MISMATCH ||
                    rep.first_reason == LV_REASON_TYPE_MISMATCH),
                   "all=%u status=%s reason=%s state=%u", rep.all_ready,
                   lvmps_err_name(rep.first_status), lvmps_reason_name(rep.first_reason),
                   wp08_item(&rep,1u)->state);
        badpin = pin;
        badpin.type_id = 0xDEADBEEFull;
        a.type_pin = badpin;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "type_pin_unregistered_target_fail_closed",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_TYPE &&
                   item_is_fail(&rep, 1u) &&
                   (rep.first_status == LV_E_OUT_OF_SCOPE ||
                    rep.first_status == LV_E_UNJUDGED ||
                    rep.first_status == LV_E_TYPE_MISMATCH),
                   "all=%u status=%s reason=%s state=%u", rep.all_ready,
                   lvmps_err_name(rep.first_status), lvmps_reason_name(rep.first_reason),
                   wp08_item(&rep,1u)->state);
        a = adm;
        a.type_pin = (lv_type_pin){0};
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "type_no_pin_not_applicable_zero",
                   err == LV_OK && rep.all_ready == 1u &&
                   wp08_item(&rep,1u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
                   rep.type_version == 0u,
                   "all=%u state=%u type_version=%llu", rep.all_ready,
                   wp08_item(&rep,1u)->state, (unsigned long long)rep.type_version);
    }

    /* ---------------- AUTH: missing / domain binding without B ---------------- */
    {
        lv_assembly_admission a = adm;
        a.cell = unbound; a.type_pin = (lv_type_pin){0};
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "auth_missing_binding_fail_closed",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
                   wp08_item(&rep,2u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT &&
                   wp08_item(&rep,2u)->status == LV_E_NOT_READY &&
                   wp08_item(&rep,2u)->reason == LV_REASON_AUTH_MISSING &&
                   item_is_fail(&rep, 2u),
                   "all=%u state=%u status=%s reason=%s detail=%s", rep.all_ready,
                   wp08_item(&rep,2u)->state, lvmps_err_name(wp08_item(&rep,2u)->status),
                   lvmps_reason_name(wp08_item(&rep,2u)->reason),
                   wp08_detail(&wp08_item(&rep,2u)->diag));
    }
    /* domain-scope explicit kernel-default AuthBinding, no local B/snapshot */
    {
        lv_binding_record rq = m4_rec_auth_domain_default(WP08_REALM, root.instance, M4_DOMAIN_OWNER_HASH);
        lv_assembly_admission a = adm;
        memset(&bout, 0, sizeof(bout));
        bout.struct_size = (uint32_t)sizeof(bout);
        err = e.fx.model->bind_provider(e.fx.model->ctx, &rq, NULL, NULL, &bout, &diag);
        wp08_check(&g_ctx, "setup_domain_explicit_auth_binding", err == LV_OK,
                   "err=%s detail=%s", lvmps_err_name(err), wp08_detail(&diag));
        a.cell = unbound; a.type_pin = (lv_type_pin){0};
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "auth_domain_binding_without_local_B_fail_closed_missing",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
                   wp08_item(&rep,2u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT &&
                   wp08_item(&rep,2u)->status == LV_E_NOT_READY &&
                   wp08_item(&rep,2u)->reason == LV_REASON_AUTH_MISSING,
                   "all=%u state=%u status=%s reason=%s", rep.all_ready,
                   wp08_item(&rep,2u)->state, lvmps_err_name(wp08_item(&rep,2u)->status),
                   lvmps_reason_name(wp08_item(&rep,2u)->reason));
    }

    /* ---------------- AUTH: real user-plugin AuthBinding states ---------------- */
    if (err == LV_OK) {
        err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &u_user);
        if (err == LV_OK) err = wp08_bind_auth_m1(&e, u_user, &u_user_auth);
        if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &u_exp);
        if (err == LV_OK) err = wp08_bind_auth_m1(&e, u_exp, &u_exp_auth);
        if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &u_rev);
        if (err == LV_OK) err = wp08_bind_auth_m1(&e, u_rev, &u_rev_auth);
        if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &u_dom);
        if (err == LV_OK) err = wp08_bind_auth_m1(&e, u_dom, &u_dom_auth);
        wp08_check(&g_ctx, "setup_user_binding_cells", err == LV_OK, "err=%u detail=%s",
                   err, wp08_detail(&diag));
    }
    if (err == LV_OK) {
        m4_prov_init(&p_user, "wp08.auth.user.A", (uint32_t)user_ver, LV_AUTH_FAST,
                     M4_PROV_ALLOW, 0, 0u);
        kcell = m4_key_cell(u_user, 0u);
        {
            lv_binding_record rq = m4_prov_binding(&p_user, kcell, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                                   M4_DOMAIN_OWNER_HASH, NULL, 0u);
            memset(&bout, 0, sizeof(bout)); bout.struct_size = (uint32_t)sizeof(bout);
            err = e.fx.model->bind_provider(e.fx.model->ctx, &rq, &p_user.v1, NULL, &bout, &diag);
            gen_user = bout.record_generation;
        }
        if (err == LV_OK) err = m4_fx_task_bind(&e.fx, u_user, u_user, 0u, user_ver, 0u, 1u, 1u,
                                                LV_MODE_RESTRICTED, &lb, &diag);
        wp08_check(&g_ctx, "setup_user_AuthBinding_active_and_B", err == LV_OK && gen_user != 0u,
                   "err=%s gen=%llu detail=%s", lvmps_err_name(err),
                   (unsigned long long)gen_user, wp08_detail(&diag));
    }
    if (err == LV_OK) {
        lv_assembly_admission a = adm;
        a.cell = u_user; a.type_pin = (lv_type_pin){0}; a.auth_version = 0u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "auth_user_plugin_binding_ready_observed",
                   err == LV_OK && rep.all_ready == 1u &&
                   wp08_item(&rep,2u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
                   wp08_item(&rep,2u)->observed_version == user_ver &&
                   rep.auth_version == user_ver &&
                   (wp08_item(&rep,2u)->flags & (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_USER_BINDING) != 0u &&
                   (wp08_item(&rep,2u)->flags & (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING) == 0u,
                   "err=%u all=%u obs=%llu rep.auth=%llu flags=%x", err, rep.all_ready,
                   (unsigned long long)wp08_item(&rep,2u)->observed_version,
                   (unsigned long long)rep.auth_version, wp08_item(&rep,2u)->flags);
        a.auth_version = user_ver + 9u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "auth_user_binding_admission_version_mismatch",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
                   wp08_item(&rep,2u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                   wp08_item(&rep,2u)->status == LV_E_CONSTRAINT_CHANGED &&
                   wp08_item(&rep,2u)->reason == LV_REASON_VERSION_MISMATCH,
                   "all=%u state=%u status=%s reason=%s obs=%llu exp=%llu", rep.all_ready,
                   wp08_item(&rep,2u)->state, lvmps_err_name(wp08_item(&rep,2u)->status),
                   lvmps_reason_name(wp08_item(&rep,2u)->reason),
                   (unsigned long long)wp08_item(&rep,2u)->observed_version,
                   (unsigned long long)wp08_item(&rep,2u)->expected_version);
        a.auth_version = user_ver; a.binding_gen = 2u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "auth_binding_generation_mismatch_stale",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
                   wp08_item(&rep,2u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                   wp08_item(&rep,2u)->status == LV_E_CONSTRAINT_CHANGED &&
                   wp08_item(&rep,2u)->reason == LV_REASON_BINDING_STALE,
                   "all=%u state=%u status=%s reason=%s", rep.all_ready,
                   wp08_item(&rep,2u)->state, lvmps_err_name(wp08_item(&rep,2u)->status),
                   lvmps_reason_name(wp08_item(&rep,2u)->reason));
    }
    if (err == LV_OK) {
        /* expired user binding: active at bind, expires 200ms later */
        m4_prov_init(&p_exp, "wp08.auth.user.E", (uint32_t)exp_ver, LV_AUTH_FAST,
                     M4_PROV_ALLOW, 0, 0u);
        kcell = m4_key_cell(u_exp, 0u);
        (void)m4_fx_now(&e.fx, &now);
        {
            lv_binding_record rq = m4_prov_binding(&p_exp, kcell, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                                   M4_DOMAIN_OWNER_HASH, NULL, 0u);
            rq.expires_at_ns = now.ns + 200000000ull;
            rq.boot_generation = lvmps_boot_generation();
            memset(&bout, 0, sizeof(bout)); bout.struct_size = (uint32_t)sizeof(bout);
            err = e.fx.model->bind_provider(e.fx.model->ctx, &rq, &p_exp.v1, NULL, &bout, &diag);
            gen_exp = bout.record_generation;
        }
        if (err == LV_OK) err = m4_fx_task_bind(&e.fx, u_exp, u_exp, 0u, exp_ver, 0u, 1u, 1u,
                                                LV_MODE_RESTRICTED, &lb, &diag);
        if (err == LV_OK) {
            lv_assembly_admission a = adm;
            a.cell = u_exp; a.type_pin = (lv_type_pin){0};
            err = verify_adm(&e, &a, &rep, &diag);
            wp08_check(&g_ctx, "auth_expiring_binding_ready_before_expiry",
                       err == LV_OK && rep.all_ready == 1u &&
                       rep.auth_version == exp_ver,
                       "err=%u all=%u auth=%llu detail=%s", err, rep.all_ready,
                       (unsigned long long)rep.auth_version, wp08_detail(&diag));
            usleep(300000u);
            err = verify_adm(&e, &a, &rep, &diag);
            wp08_check(&g_ctx, "auth_expired_binding_fail_closed_named",
                       err == LV_OK && rep.all_ready == 0u &&
                       rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
                       wp08_item(&rep,2u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                       rep.first_status == LV_E_LEASE_EXPIRED &&
                       rep.first_reason == LV_REASON_LEASE_EXPIRED &&
                       item_is_fail(&rep, 2u),
                       "all=%u state=%u status=%s reason=%s", rep.all_ready,
                       wp08_item(&rep,2u)->state, lvmps_err_name(rep.first_status),
                       lvmps_reason_name(rep.first_reason));
        } else {
            wp08_blocked(&g_ctx, "auth_expired_binding_fail_closed_named",
                         "public task_bind/bind_provider could not construct an expiring user AuthBinding: %s %s",
                         lvmps_err_name(err), wp08_detail(&diag));
        }
    }
    if (err == LV_OK) {
        /* revoked user binding: unbind_provider after READY */
        m4_prov_init(&p_rev, "wp08.auth.user.R", (uint32_t)rev_ver, LV_AUTH_FAST,
                     M4_PROV_ALLOW, 0, 0u);
        kcell = m4_key_cell(u_rev, 0u);
        {
            lv_binding_record rq = m4_prov_binding(&p_rev, kcell, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                                   M4_DOMAIN_OWNER_HASH, NULL, 0u);
            memset(&bout, 0, sizeof(bout)); bout.struct_size = (uint32_t)sizeof(bout);
            err = e.fx.model->bind_provider(e.fx.model->ctx, &rq, &p_rev.v1, NULL, &bout, &diag);
            gen_rev = bout.record_generation;
        }
        if (err == LV_OK) err = m4_fx_task_bind(&e.fx, u_rev, u_rev, 0u, rev_ver, 0u, 1u, 1u,
                                                LV_MODE_RESTRICTED, &lb, &diag);
        if (err == LV_OK) {
            lv_assembly_admission a = adm;
            lv_binding_revoke_spec rs;
            a.cell = u_rev; a.type_pin = (lv_type_pin){0};
            err = verify_adm(&e, &a, &rep, &diag);
            wp08_check(&g_ctx, "auth_revocable_binding_ready_before_revoke",
                       err == LV_OK && rep.all_ready == 1u && rep.auth_version == rev_ver,
                       "all=%u auth=%llu detail=%s", rep.all_ready,
                       (unsigned long long)rep.auth_version, wp08_detail(&diag));
            memset(&rs, 0, sizeof(rs));
            rs.struct_size = (uint32_t)sizeof(rs);
            rs.revoker_cell = root;
            rs.revoker_id_hash = M4_DOMAIN_OWNER_HASH;
            rs.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
            rs.reason = (uint32_t)LV_REASON_AUTH_DENIED;
            err = e.fx.model->unbind_provider(e.fx.model->ctx, &kcell, gen_rev, &rs, &diag);
            wp08_check(&g_ctx, "auth_unbind_provider_revokes", err == LV_OK,
                       "err=%s detail=%s", lvmps_err_name(err), wp08_detail(&diag));
            if (err == LV_OK) {
                err = verify_adm(&e, &a, &rep, &diag);
                wp08_check(&g_ctx, "auth_revoked_binding_fail_closed_named",
                           err == LV_OK && rep.all_ready == 0u &&
                           rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
                           wp08_item(&rep,2u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                           rep.first_status == LV_E_OUT_OF_SCOPE &&
                           rep.first_reason == LV_REASON_AUTH_DENIED &&
                           item_is_fail(&rep, 2u),
                           "all=%u state=%u status=%s reason=%s", rep.all_ready,
                           wp08_item(&rep,2u)->state, lvmps_err_name(rep.first_status),
                           lvmps_reason_name(rep.first_reason));
            }
        }
    }
    wp08_blocked(&g_ctx, "auth_corrupt_binding_fail_closed_named",
                 "no public blackbox ABI can persist a corrupt AuthBinding record (gap-plan C9); not claimed as covered");
    wp08_blocked(&g_ctx, "auth_provider_unavailable_fail_closed_named",
                 "provider-unavailable injection is not exposed by the public auth model ABI; not claimed as covered");

    /* ---------------- DISPOSAL dimension ---------------- */
    {
        lv_assembly_admission a = adm;
        a.cell = prov; a.type_pin = (lv_type_pin){0};
        wp08_store_clear(&e);
        a.disposal_version = 1u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_absent_fail_closed_named",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT &&
                   rep.first_status == LV_E_NOT_READY &&
                   rep.first_reason == LV_REASON_DISPOSAL_UNAVAILABLE &&
                   item_is_fail(&rep, 3u),
                   "all=%u state=%u status=%s reason=%s", rep.all_ready,
                   wp08_item(&rep,3u)->state, lvmps_err_name(rep.first_status),
                   lvmps_reason_name(rep.first_reason));
        /* explicit kernel-default DisposalBinding gen 5 */
        wp08_store_clear(&e);
        if (!wp08_store_add_disposal(&e, prov, 5u, 0, 0, 0, 0, &dhash)) err = LV_E_INTERNAL;
        a.disposal_version = 5u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_explicit_kernel_default_ready_flags",
                   err == LV_OK && rep.all_ready == 1u &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
                   wp08_item(&rep,3u)->observed_version == 5u &&
                   rep.disposal_version == 5u &&
                   (wp08_item(&rep,3u)->flags &
                    ((uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING |
                     (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_FALLBACK_DEFAULT)) ==
                    ((uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING |
                     (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_FALLBACK_DEFAULT),
                   "all=%u state=%u obs=%llu rep=%llu flags=%x", rep.all_ready,
                   wp08_item(&rep,3u)->state,
                   (unsigned long long)wp08_item(&rep,3u)->observed_version,
                   (unsigned long long)rep.disposal_version, wp08_item(&rep,3u)->flags);
        a.disposal_version = 6u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_generation_mismatch_version_mismatch",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                   rep.first_status == LV_E_CONSTRAINT_CHANGED &&
                   rep.first_reason == LV_REASON_VERSION_MISMATCH &&
                   wp08_item(&rep,3u)->observed_version == 5u &&
                   wp08_item(&rep,3u)->expected_version == 6u,
                   "all=%u state=%u status=%s reason=%s obs=%llu exp=%llu", rep.all_ready,
                   wp08_item(&rep,3u)->state, lvmps_err_name(rep.first_status),
                   lvmps_reason_name(rep.first_reason),
                   (unsigned long long)wp08_item(&rep,3u)->observed_version,
                   (unsigned long long)wp08_item(&rep,3u)->expected_version);
        /* domain fallback: no cell binding, active domain binding */
        wp08_store_clear(&e);
        if (!wp08_store_add_disposal_domain(&e, root.instance, 7u, 0, 0, 0, 0, &dhash)) err = LV_E_INTERNAL;
        a.disposal_version = 7u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_domain_scope_fallback_ready",
                   err == LV_OK && rep.all_ready == 1u &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
                   wp08_item(&rep,3u)->observed_version == 7u,
                   "all=%u state=%u obs=%llu", rep.all_ready, wp08_item(&rep,3u)->state,
                   (unsigned long long)wp08_item(&rep,3u)->observed_version);
        /* corrupt */
        wp08_store_clear(&e);
        (void)wp08_store_add_disposal(&e, prov, 5u, 0, 0, 0, 1, &dhash);
        a.disposal_version = 5u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_corrupt_fail_closed_named",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_CORRUPT &&
                   rep.first_status == LV_E_TYPE_MISMATCH &&
                   rep.first_reason == LV_REASON_TYPE_MISMATCH &&
                   item_is_fail(&rep, 3u),
                   "all=%u state=%u status=%s reason=%s", rep.all_ready,
                   wp08_item(&rep,3u)->state, lvmps_err_name(rep.first_status),
                   lvmps_reason_name(rep.first_reason));
        /* expired */
        wp08_store_clear(&e);
        (void)wp08_store_add_disposal(&e, prov, 5u, 0, 1, 0, 0, &dhash);
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_expired_fail_closed_named",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                   rep.first_status == LV_E_LEASE_EXPIRED &&
                   rep.first_reason == LV_REASON_LEASE_EXPIRED &&
                   item_is_fail(&rep, 3u),
                   "all=%u state=%u status=%s reason=%s", rep.all_ready,
                   wp08_item(&rep,3u)->state, lvmps_err_name(rep.first_status),
                   lvmps_reason_name(rep.first_reason));
        /* revoked */
        wp08_store_clear(&e);
        (void)wp08_store_add_disposal(&e, prov, 5u, 0, 0, 1, 0, &dhash);
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_revoked_fail_closed_named",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                   rep.first_status == LV_E_OUT_OF_SCOPE &&
                   rep.first_reason == LV_REASON_OUT_OF_SCOPE &&
                   item_is_fail(&rep, 3u),
                   "all=%u state=%u status=%s reason=%s", rep.all_ready,
                   wp08_item(&rep,3u)->state, lvmps_err_name(rep.first_status),
                   lvmps_reason_name(rep.first_reason));
        /* plugin binding active + provider available */
        wp08_store_clear(&e);
        e.provider_unavailable = 0;
        (void)wp08_store_add_disposal(&e, prov, 5u, 1, 0, 0, 0, &dhash);
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_plugin_binding_ready_user_binding_flag",
                   err == LV_OK && rep.all_ready == 1u &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
                   wp08_item(&rep,3u)->observed_version == 5u &&
                   (wp08_item(&rep,3u)->flags & (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_USER_BINDING) != 0u,
                   "all=%u state=%u obs=%llu flags=%x", rep.all_ready,
                   wp08_item(&rep,3u)->state,
                   (unsigned long long)wp08_item(&rep,3u)->observed_version,
                   wp08_item(&rep,3u)->flags);
        /* plugin binding active + provider unavailable */
        e.provider_unavailable = 1;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_plugin_provider_unavailable_fail_closed_named",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE &&
                   rep.first_status == LV_E_UNJUDGED &&
                   rep.first_reason == LV_REASON_DISPOSAL_UNAVAILABLE,
                   "all=%u state=%u status=%s reason=%s", rep.all_ready,
                   wp08_item(&rep,3u)->state, lvmps_err_name(rep.first_status),
                   lvmps_reason_name(rep.first_reason));
        e.provider_unavailable = 0;
        /* store unavailable */
        e.store.fail_get = 1;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_store_unavailable_fail_closed_named",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE &&
                   rep.first_status == LV_E_UNJUDGED &&
                   rep.first_reason == LV_REASON_DISPOSAL_UNAVAILABLE,
                   "all=%u state=%u status=%s reason=%s", rep.all_ready,
                   wp08_item(&rep,3u)->state, lvmps_err_name(rep.first_status),
                   lvmps_reason_name(rep.first_reason));
        e.store.fail_get = 0;
        /* admission disposal_version=0 => NOT_APPLICABLE regardless of store */
        a.disposal_version = 0u;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "disposal_undeclared_not_applicable_ignores_store",
                   err == LV_OK && rep.all_ready == 1u &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
                   rep.disposal_version == 0u,
                   "all=%u state=%u rep.disp=%llu", rep.all_ready,
                   wp08_item(&rep,3u)->state, (unsigned long long)rep.disposal_version);
    }

    /* ---------------- MODE dimension ---------------- */
    {
        lv_assembly_admission a = adm;
        a.cell = prov; a.type_pin = (lv_type_pin){0}; a.disposal_version = 0u;
        a.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "mode_admission_unrestricted_on_restricted_cell_fail",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_MODE &&
                   wp08_item(&rep,4u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                   rep.first_status == LV_E_OUT_OF_SCOPE &&
                   rep.first_reason == LV_REASON_MODE_VIOLATION &&
                   item_is_fail(&rep, 4u) && rep.mode == (uint32_t)LV_MODE_RESTRICTED,
                   "all=%u state=%u status=%s reason=%s mode=%u", rep.all_ready,
                   wp08_item(&rep,4u)->state, lvmps_err_name(rep.first_status),
                   lvmps_reason_name(rep.first_reason), rep.mode);
    }
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &mid);
    if (err == LV_OK) {
        /* real UNRESTRICTED cell created through the public mode service grant:
         * the immediate parent is a restricted intermediate cell under the
         * root domain owner (the grantor); the grant is independent. */
        memset(&ms, 0, sizeof(ms));
        ms.key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
        ms.key.realm = WP08_REALM;
        ms.key.domain = root.instance;
        ms.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
        ms.grantor_cell = root;
        {
            lv_binding_record rq = m4_rec_mode_grant(&ms);
            memset(&grant, 0, sizeof(grant)); grant.struct_size = (uint32_t)sizeof(grant);
            lvmps_diag_clear(&diag);
            err = e.fx.mode->grant_issue(e.fx.mode->ctx, &rq, &grant, &diag);
            wp08_check(&g_ctx, "mode_domain_grant_issue_succeeds",
                       err == LV_OK && grant.record_generation != 0u,
                       "err=%s reason=%s detail=%s", lvmps_err_name(err),
                       lvmps_reason_name(diag.reason), wp08_detail(&diag));
        }
        if (err == LV_OK) {
            lvmps_diag_clear(&diag);
            err = m4_fx_make_unrestricted(&e.fx, mid, 100u, 4u, &ms.key,
                                          grant.record_generation, &ucell, &diag);
            wp08_check(&g_ctx, "mode_unrestricted_cell_add_with_independent_grant",
                       err == LV_OK, "err=%s reason=%s detail=%s", lvmps_err_name(err),
                       lvmps_reason_name(diag.reason), wp08_detail(&diag));
        }
        if (err == LV_OK) {
            /* M1 snapshots are restricted-only; an UNRESTRICTED cell needs a
             * real M4 AuthBinding (user provider) + local B with mode UNRESTRICTED. */
            m4_prov_init(&p_uc, "wp08.auth.user.UNR", 9u, LV_AUTH_FAST, M4_PROV_ALLOW, 0, 0u);
            {
                lv_binding_key kc = m4_key_cell(ucell, 0u);
                lv_binding_record rq = m4_prov_binding(&p_uc, kc, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                                       M4_DOMAIN_OWNER_HASH, NULL, 0u);
                memset(&bout, 0, sizeof(bout)); bout.struct_size = (uint32_t)sizeof(bout);
                err = e.fx.model->bind_provider(e.fx.model->ctx, &rq, &p_uc.v1, NULL, &bout, &diag);
            }
            if (err == LV_OK) err = m4_fx_task_bind(&e.fx, ucell, ucell, 0u, 9u, 0u, 1u, 1u,
                                                    LV_MODE_UNRESTRICTED, &lb, &diag);
            ucell_auth = 9u;
        }
        if (err == LV_OK) {
            lv_mode_check_result mc;
            lv_assembly_admission a = adm;
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            (void)e.fx.mode->cell_mode(e.fx.mode->ctx, &ucell, &mc, &diag);
            a.cell = ucell; a.type_pin = (lv_type_pin){0}; a.disposal_version = 0u;
            a.mode = (uint32_t)LV_MODE_UNRESTRICTED;
            err = verify_adm(&e, &a, &rep, &diag);
            wp08_check(&g_ctx, "mode_unrestricted_with_active_grant_ready_observed",
                       err == LV_OK && rep.all_ready == 1u && rep.mode == (uint32_t)LV_MODE_UNRESTRICTED &&
                       wp08_item(&rep,4u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
                       wp08_item(&rep,4u)->observed_version == mc.grant_generation &&
                       mc.state == (uint32_t)LV_BINDING_STATE_ACTIVE,
                       "all=%u state=%u obs=%llu grantgen=%llu mode=%u", rep.all_ready,
                       wp08_item(&rep,4u)->state,
                       (unsigned long long)wp08_item(&rep,4u)->observed_version,
                       (unsigned long long)mc.grant_generation, rep.mode);
            /* revoke the grant; actual cell mode remains UNRESTRICTED but MODE must fail closed */
            {
                lv_binding_revoke_spec rs;
                lv_mode_check_result mc2;
                memset(&rs, 0, sizeof(rs));
                rs.struct_size = (uint32_t)sizeof(rs);
                rs.revoker_cell = root;
                rs.revoker_id_hash = M4_DOMAIN_OWNER_HASH;
                rs.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
                rs.reason = (uint32_t)LV_REASON_AUTH_DENIED;
                err = e.fx.mode->grant_revoke(e.fx.mode->ctx, &ms.key,
                                              grant.record_generation, &rs, &diag);
                wp08_check(&g_ctx, "mode_grant_revoke_succeeds", err == LV_OK,
                           "err=%s detail=%s", lvmps_err_name(err), wp08_detail(&diag));
                memset(&mc2, 0, sizeof(mc2)); mc2.struct_size = (uint32_t)sizeof(mc2);
                (void)e.fx.mode->cell_mode(e.fx.mode->ctx, &ucell, &mc2, &d2);
                err = verify_adm(&e, &a, &rep, &diag);
                wp08_check(&g_ctx, "mode_unrestricted_revoked_grant_fail_closed_named",
                           err == LV_OK && rep.all_ready == 0u &&
                           rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_MODE &&
                           wp08_item(&rep,4u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT &&
                           rep.first_status == LV_E_OUT_OF_SCOPE &&
                           rep.first_reason == LV_REASON_MODE_VIOLATION &&
                           rep.mode == (uint32_t)LV_MODE_UNRESTRICTED && item_is_fail(&rep, 4u),
                           "all=%u state=%u status=%s reason=%s cell_mode_after=%s",
                           rep.all_ready, wp08_item(&rep,4u)->state,
                           lvmps_err_name(rep.first_status), lvmps_reason_name(rep.first_reason),
                           lvmps_err_name(mc2.status));
            }
        }
        if (err != LV_OK) {
            wp08_blocked(&g_ctx, "mode_unrestricted_with_active_grant_ready_observed",
                         "public mode grant/cell_add setup failed: %s reason=%s detail=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason), wp08_detail(&diag));
            wp08_blocked(&g_ctx, "mode_unrestricted_revoked_grant_fail_closed_named",
                         "public mode grant/cell_add setup failed: %s reason=%s detail=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason), wp08_detail(&diag));
        }
        err = LV_OK;
    }

    /* ---------------- CONSTRAINT dimension ---------------- */
    {
        lv_assembly_admission a = adm;
        lv_allow_entry bad[1];
        a.cell = prov; a.type_pin = (lv_type_pin){0}; a.disposal_version = 0u;
        bad[0] = b.allow[0];
        bad[0].flags = 0x80000000u; /* reserved bit -> compile must fail closed */
        a.view.entries = bad;
        err = verify_adm(&e, &a, &rep, &diag);
        wp08_check(&g_ctx, "constraint_invalid_allow_view_fail_closed_named",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_CONSTRAINT &&
                   wp08_item(&rep,5u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE &&
                   wp08_item(&rep,5u)->status != LV_OK &&
                   wp08_item(&rep,5u)->reason != LV_REASON_NONE &&
                   item_is_fail(&rep, 5u) && rep.constraint_version == 0u,
                   "all=%u state=%u status=%s reason=%s detail=%s", rep.all_ready,
                   wp08_item(&rep,5u)->state, lvmps_err_name(wp08_item(&rep,5u)->status),
                   lvmps_reason_name(wp08_item(&rep,5u)->reason),
                   wp08_detail(&wp08_item(&rep,5u)->diag));
    }
    /* ---------------- full stage8 with real disposal + real user AuthBinding ---------------- */
    if (err == LV_OK) {
        wp08_store_clear(&e);
        (void)wp08_store_add_disposal(&e, prov, 5u, 0, 0, 0, 0, &dhash);
        wp08_proto_init(&proto_disp, "wp08.p02.dispdelta", prov);
        err = wp08_proto_register(&e, &proto_disp, root, root_auth, &diag);
        if (err == LV_OK) {
            wp08_proto *pl[1];
            pl[0] = &proto_disp;
            wp08_bundle_build(&e, &b, root, pl, 1u);
            b.adm[0].disposal_version = 5u;
            b.adm[0].type_pin = pin;
            {
                lv_assembly_info info;
                memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
                lvmps_diag_clear(&diag);
                err = e.as->begin(e.as->ctx, &b.req, &info, &diag);
                if (err == LV_OK) {
                    aid = info.assembly_id;
                    err = wp08_advance(&e, aid, 8u, &sr, &fail_stage, &diag);
                }
                wp08_check(&g_ctx, "stage8_with_active_default_disposal_binding_ok",
                           err == LV_OK && fail_stage == 0u && sr.stage == 8u,
                           "err=%u fail_stage=%u stage=%u detail=%s", err, fail_stage, sr.stage, wp08_detail(&diag));
                if (err == LV_OK) {
                    lv_gate_versions g2;
                    memset(&g2, 0, sizeof(g2));
                    lvmps_diag_clear(&d2);
                    {
                        lv_err ge = lvmps_gate_get_versions(e.fx.gate, &prov, &g2, &d2);
                        memset(&stored, 0, sizeof(stored)); stored.struct_size = (uint32_t)sizeof(stored);
                        lv_err re = e.as->get_verification(e.as->ctx, aid, &prov, &stored, &d2);
                        wp08_check(&g_ctx, "stage8_gate_tuple_disposal_real_observed_and_report_flags",
                                   ge == LV_OK && g2.disposal_version == 5u &&
                                   g2.auth_version == prov_auth && g2.type_version == pin.type_version &&
                                   re == LV_OK && stored.all_ready == 1u && stored.disposal_version == 5u &&
                                   (wp08_item(&stored,3u)->flags &
                                    ((uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING |
                                     (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_FALLBACK_DEFAULT)) != 0u,
                                   "ge=%s disp=%llu auth=%llu type=%llu re=%s stored_disp=%llu flags=%x",
                                   lvmps_err_name(ge), (unsigned long long)g2.disposal_version,
                                   (unsigned long long)g2.auth_version, (unsigned long long)g2.type_version,
                                   lvmps_err_name(re), (unsigned long long)stored.disposal_version,
                                   wp08_item(&stored,3u)->flags);
                    }
                }
            }
        }
    }
    if (err == LV_OK) {
        wp08_proto_init(&proto_user, "wp08.p02.userbeta", u_user);
        err = wp08_proto_register(&e, &proto_user, root, root_auth, &diag);
        wp08_check(&g_ctx, "userbeta_definition_registered_before_assembly", err == LV_OK && proto_user.content_hash != 0u,
                   "err=%s hash=%llx reason=%s detail=%s", lvmps_err_name(err),
                   (unsigned long long)proto_user.content_hash, lvmps_reason_name(diag.reason), wp08_detail(&diag));
        if (err == LV_OK) {
            wp08_proto *pl[1];
            lv_assembly_info info;
            pl[0] = &proto_user;
            wp08_bundle_build(&e, &b, root, pl, 1u);
            b.adm[0].type_pin = (lv_type_pin){0};
            b.adm[0].auth_version = 0u;
            memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
            lvmps_diag_clear(&diag);
            err = e.as->begin(e.as->ctx, &b.req, &info, &diag);
            if (err == LV_OK) {
                aid = info.assembly_id;
                err = wp08_advance(&e, aid, 8u, &sr, &fail_stage, &diag);
            }
            wp08_check(&g_ctx, "stage8_user_plugin_AuthBinding_installs_observed_tuple",
                       err == LV_OK && fail_stage == 0u && sr.stage == 8u,
                       "err=%u fail_stage=%u detail=%s", err, fail_stage, wp08_detail(&diag));
            if (err == LV_OK) {
                lv_gate_versions g2;
                memset(&g2, 0, sizeof(g2));
                lvmps_diag_clear(&d2);
                {
                    lv_err ge = lvmps_gate_get_versions(e.fx.gate, &u_user, &g2, &d2);
                    memset(&stored, 0, sizeof(stored)); stored.struct_size = (uint32_t)sizeof(stored);
                    (void)e.as->get_verification(e.as->ctx, aid, &u_user, &stored, &d2);
                    wp08_check(&g_ctx, "stage8_user_auth_gate_tuple_uses_provider_auth_version",
                               ge == LV_OK && g2.auth_version == user_ver && g2.auth_version != 1u &&
                               stored.all_ready == 1u && stored.auth_version == user_ver &&
                               (wp08_item(&stored,2u)->flags & (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_USER_BINDING) != 0u,
                               "ge=%s tuple_auth=%llu user_ver=%llu stored_all=%u stored_auth=%llu flags=%x",
                               lvmps_err_name(ge), (unsigned long long)g2.auth_version,
                               (unsigned long long)user_ver, stored.all_ready,
                               (unsigned long long)stored.auth_version, wp08_item(&stored,2u)->flags);
                }
            }
        }
    }
    if (err != LV_OK) {
        wp08_blocked(&g_ctx, "stage8_with_active_default_disposal_binding_ok",
                     "setup failed: %s %s", lvmps_err_name(err), wp08_detail(&diag));
    }

    /* repeated verify_admission: compile-only pre-check must not exhaust the
     * constraint view capacity (pure pre-check claim in assembly.h). */
    {
        lv_assembly_admission a = adm;
        a.cell = prov; a.type_pin = (lv_type_pin){0}; a.disposal_version = 0u;
        int i, first_fail = -1;
        int last_all = 0;
        for (i = 0; i < 300; ++i) {
            lv_err e2 = verify_adm(&e, &a, &rep, &diag);
            last_all = rep.all_ready;
            if (e2 != LV_OK || rep.all_ready != 1u) { first_fail = i; break; }
        }
        wp08_check(&g_ctx, "verify_admission_repeated_300_stays_ready_no_capacity_leak",
                   first_fail < 0 && last_all == 1,
                   "first_fail_at=%d last_all_ready=%d item_status=%s detail=%s",
                   first_fail, last_all, lvmps_err_name(wp08_item(&rep,5u)->status),
                   wp08_detail(&wp08_item(&rep,5u)->diag));
    }


    (void)proto; (void)binding; (void)gv; (void)dummy_auth; (void)p_disp; (void)p_disp_auth;
    (void)u_dom; (void)u_dom_auth; (void)gen_exp; (void)ucell_auth;
    return wp08_finish(&g_ctx);
}
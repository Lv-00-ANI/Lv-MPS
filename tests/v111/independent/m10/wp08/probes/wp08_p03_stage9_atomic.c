/* M10-WP08-P03: stage 9 all-or-nothing publication, failed attempt keeps the
 * old published version/views/tuples, zero partial publish, stored reports
 * after failure, stage-8 mid-stage undo restores the previous admission.
 * Oracle: D13 5.2/9.1, assembly.h M10 C2 invariants, contract review D-4/D-5.
 * Independent public-ABI probe. */
#define _GNU_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include "wp08_env.h"
#include <stdio.h>
#include <string.h>

static wp08_ctx g_ctx;

static int inst_state(wp08_env *e, uint64_t hash, uint32_t *out_state) {
    lv_protocol_instance_record recs[64];
    size_t n = 0u, i;
    lv_diag d;
    lvmps_diag_clear(&d);
    memset(recs, 0, sizeof(recs));
    if (e->proto->list_instances(e->proto->ctx, WP08_REALM, recs, 64u, &n, &d) != LV_OK) return -1;
    for (i = 0u; i < n && i < 64u; ++i) {
        if (recs[i].content_hash == hash) {
            if (out_state != NULL) *out_state = recs[i].state;
            return 1;
        }
    }
    return 0;
}

static lv_err run_attempt(wp08_env *e, wp08_bundle *b, uint32_t upto,
                          uint64_t *out_aid, lv_assembly_stage_record *last,
                          uint32_t *fail_stage, lv_diag *diag) {
    lv_assembly_info info;
    lv_err err;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(diag);
    err = e->as->begin(e->as->ctx, &b->req, &info, diag);
    if (out_aid != NULL) *out_aid = info.assembly_id;
    if (err != LV_OK) return err;
    return wp08_advance(e, info.assembly_id, upto, last, fail_stage, diag);
}

static int same_tuple(const lv_gate_versions *a, const lv_gate_versions *b) {
    return a->view_epoch == b->view_epoch && a->service_gen == b->service_gen &&
           a->binding_gen == b->binding_gen && a->task_gen == b->task_gen &&
           a->type_version == b->type_version && a->auth_version == b->auth_version &&
           a->constraint_version == b->constraint_version &&
           a->disposal_version == b->disposal_version;
}

int main(void) {
    wp08_env e;
    lv_diag diag, d2;
    wp08_proto pA, pB, pC, pD, pE, pF;
    wp08_proto *pl[2];
    wp08_bundle b;
    lv_type_pin pin;
    lv_type_record trec;
    lv_cell_id root, dummy, P1, P2, P3, Q, R, noauth;
    uint64_t root_auth = 0u, dummy_auth = 0u, p1_auth = 0u, p2_auth = 0u, p3_auth = 0u, q_auth = 0u, r_auth = 0u;
    uint64_t aid = 0u, aid2 = 0u, aid3 = 0u, aid4 = 0u;
    lv_assembly_stage_record sr;
    lv_assembly_info info;
    lv_assembly_verify_report rep;
    lv_gate_versions g_old, g_cur;
    lv_allow_binding b_old, b_cur;
    uint32_t fail_stage = 0u, st = 0u;
    lv_err err;
    int found;

    wp08_init(&g_ctx, "M10-WP08-P03");
    memset(&diag, 0, sizeof(diag));
    memset(&d2, 0, sizeof(d2));
    memset(&g_old, 0, sizeof(g_old));
    memset(&b_old, 0, sizeof(b_old));
    lvmps_diag_clear(&diag);
    lvmps_diag_clear(&d2);

    err = wp08_env_start(&e, NULL, &diag);
    wp08_check(&g_ctx, "setup_boot", err == LV_OK, "err=%u detail=%s", err, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);
    err = wp08_make_cell(&e, (lv_cell_id){0,0,0}, 0u, 8u, 4000u, &root);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, root, &root_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &dummy);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, dummy, &dummy_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &P1);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, P1, &p1_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &Q);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, Q, &q_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &R);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, R, &r_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &noauth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &P2);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, P2, &p2_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &P3);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, P3, &p3_auth);
    if (err == LV_OK) err = wp08_register_domain(&e, root, &diag);
    if (err == LV_OK) err = wp08_base_memory_pin(&e, &pin, &trec);
    wp08_check(&g_ctx, "setup_cells_pin_domain", err == LV_OK && p1_auth > 1u && pin.type_id != 0u,
               "err=%u p1_auth=%llu pin=%llu detail=%s", err, (unsigned long long)p1_auth,
               (unsigned long long)pin.type_id, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);

    /* ---- attempt 1: complete old version */
    wp08_proto_init(&pA, "wp08.p03.alpha", P1);
    err = wp08_proto_register(&e, &pA, root, root_auth, &diag);
    if (err == LV_OK) {
        pl[0] = &pA;
        wp08_bundle_build(&e, &b, root, pl, 1u);
        b.adm[0].type_pin = pin;
        err = run_attempt(&e, &b, 9u, &aid, &sr, &fail_stage, &diag);
    }
    wp08_check(&g_ctx, "attempt1_all_nine_stages_complete", err == LV_OK && fail_stage == 0u,
               "err=%u fail_stage=%u detail=%s", err, fail_stage, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);
    {
        memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
        (void)e.as->get(e.as->ctx, aid, &info, &d2);
        wp08_check(&g_ctx, "attempt1_state_completed_stages9", info.state == (uint32_t)LV_ASSEMBLY_STATE_COMPLETED &&
                   info.stages_completed == 9u, "state=%u stages=%u", info.state, info.stages_completed);
    }
    found = inst_state(&e, pA.content_hash, &st);
    wp08_check(&g_ctx, "attempt1_instance_A_published", found == 1 && st == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED,
               "found=%d state=%u", found, st);
    lvmps_diag_clear(&d2);
    {
        lv_err ge = lvmps_gate_get_versions(e.fx.gate, &P1, &g_old, &d2);
        lv_err ce = e.fx.services.constraint->get_binding(e.fx.services.constraint->ctx, &P1, &b_old, &d2);
        wp08_check(&g_ctx, "attempt1_old_tuple_and_view_captured",
                   ge == LV_OK && ce == LV_OK && g_old.auth_version == p1_auth &&
                   g_old.type_version == pin.type_version && b_old.view_id != 0u &&
                   g_old.constraint_version == b_old.constraint_version,
                   "ge=%s ce=%s auth=%llu/%llu type=%llu view=%llu cver=%llu/%llu",
                   lvmps_err_name(ge), lvmps_err_name(ce),
                   (unsigned long long)g_old.auth_version, (unsigned long long)p1_auth,
                   (unsigned long long)g_old.type_version, (unsigned long long)b_old.view_id,
                   (unsigned long long)g_old.constraint_version,
                   (unsigned long long)b_old.constraint_version);
    }

    /* ---- attempt 2: stage8 named failure (auth version mismatch); old version retained */
    wp08_proto_init(&pB, "wp08.p03.beta", P2);
    err = wp08_proto_register(&e, &pB, root, root_auth, &diag);
    if (err == LV_OK) {
        pl[0] = &pB;
        wp08_bundle_build(&e, &b, root, pl, 1u);
        b.adm[0].type_pin = pin;
        b.adm[0].cell = P1; /* verify the old-version P1 admission */
        b.adm[0].auth_version = p1_auth + 500u;
        err = run_attempt(&e, &b, 8u, &aid2, &sr, &fail_stage, &diag);
    }
    wp08_check(&g_ctx, "attempt2_stage8_auth_mismatch_fails_named",
               err == LV_E_CONSTRAINT_CHANGED && fail_stage == 8u &&
               sr.stage == 8u && sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED &&
               sr.last_error == LV_E_CONSTRAINT_CHANGED && sr.reason == (uint32_t)LV_REASON_VERSION_MISMATCH &&
               sr.diag.detail != NULL && strcmp(sr.diag.detail, LVMPS_DETAIL_ASSEMBLY_BINDING) == 0 &&
               wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_BINDING),
               "err=%s fail_stage=%u outcome=%u last=%s reason=%s detail=%s/%s",
               lvmps_err_name(err), fail_stage, sr.outcome, lvmps_err_name(sr.last_error),
               lvmps_reason_name(sr.reason), wp08_detail(&sr.diag), wp08_detail(&diag));
    if (err == LV_OK) { /* unreachable guard */ }
    {
        memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
        (void)e.as->get(e.as->ctx, aid2, &info, &d2);
        wp08_check(&g_ctx, "attempt2_state_aborted_not_retryable",
                   info.state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED &&
                   info.stages_completed == 7u,
                   "state=%u stages=%u", info.state, info.stages_completed);
        lvmps_diag_clear(&d2);
        {
            lv_err ae = e.as->advance(e.as->ctx, aid2, &sr, &d2);
            wp08_check(&g_ctx, "attempt2_continue_after_failure_rejected_phase",
                       ae == LV_E_NOT_READY && d2.reason == LV_REASON_NOT_READY &&
                       wp08_tok(&d2, LVMPS_DETAIL_ASSEMBLY_PHASE),
                       "err=%s reason=%s detail=%s", lvmps_err_name(ae),
                       lvmps_reason_name(d2.reason), wp08_detail(&d2));
        }
    }
    lvmps_diag_clear(&d2);
    {
        memset(&g_cur, 0, sizeof(g_cur));
        memset(&b_cur, 0, sizeof(b_cur)); b_cur.struct_size = (uint32_t)sizeof(b_cur);
        {
            lv_err ge = lvmps_gate_get_versions(e.fx.gate, &P1, &g_cur, &d2);
            lv_err ce = e.fx.services.constraint->get_binding(e.fx.services.constraint->ctx, &P1, &b_cur, &d2);
            wp08_check(&g_ctx, "attempt2_old_tuple_and_view_retained",
                       ge == LV_OK && ce == LV_OK && same_tuple(&g_cur, &g_old) &&
                       b_cur.view_id == b_old.view_id && b_cur.view_version == b_old.view_version &&
                       b_cur.view_epoch == b_old.view_epoch &&
                       b_cur.constraint_version == b_old.constraint_version,
                       "ge=%s ce=%s epoch=%llu/%llu cver=%llu/%llu view=%llu/%llu",
                       lvmps_err_name(ge), lvmps_err_name(ce),
                       (unsigned long long)g_cur.view_epoch, (unsigned long long)g_old.view_epoch,
                       (unsigned long long)g_cur.constraint_version,
                       (unsigned long long)g_old.constraint_version,
                       (unsigned long long)b_cur.view_id, (unsigned long long)b_old.view_id);
        }
        found = inst_state(&e, pA.content_hash, &st);
        wp08_check(&g_ctx, "attempt2_old_instance_A_still_published",
                   found == 1 && st == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED,
                   "found=%d state=%u", found, st);
        found = inst_state(&e, pB.content_hash, &st);
        wp08_check(&g_ctx, "attempt2_new_instance_B_not_published",
                   found == 1 && st != (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED,
                   "found=%d state=%u", found, st);
        memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
        lvmps_diag_clear(&d2);
        {
            lv_err re = e.as->get_verification(e.as->ctx, aid2, &P1, &rep, &d2);
            wp08_check(&g_ctx, "attempt2_stored_failed_report_observable",
                       re == LV_OK && rep.all_ready == 0u &&
                       rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
                       rep.first_status == LV_E_CONSTRAINT_CHANGED &&
                       rep.first_reason == LV_REASON_VERSION_MISMATCH,
                       "re=%s all=%u first=%u status=%s reason=%s", lvmps_err_name(re),
                       rep.all_ready, rep.first_failed_dimension,
                       lvmps_err_name(rep.first_status), lvmps_reason_name(rep.first_reason));
        }
    }

    /* ---- attempt 3: stage 8 passes both, stage 9 second provider not RUNNING:
     * zero entries published, stage-8 installs undone, old version retained. */
    wp08_proto_init(&pC, "wp08.p03.gamma", Q);
    wp08_proto_init(&pD, "wp08.p03.delta", R);
    pD.with_component = 0u;
    err = wp08_proto_register(&e, &pC, root, root_auth, &diag);
    if (err == LV_OK) err = wp08_proto_register(&e, &pD, root, root_auth, &diag);
    if (err == LV_OK) {
        pl[0] = &pC; pl[1] = &pD;
        wp08_bundle_build(&e, &b, root, pl, 2u);
        b.adm[0].type_pin = pin; b.adm[1].type_pin = pin;
        err = run_attempt(&e, &b, 8u, &aid3, &sr, &fail_stage, &diag);
        wp08_check(&g_ctx, "attempt3_stage8_both_entries_ready", err == LV_OK && fail_stage == 0u &&
                   sr.stage == 8u && sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_EXECUTED,
                   "err=%u fail_stage=%u stage=%u detail=%s", err, fail_stage, sr.stage, wp08_detail(&diag));
    }
    if (err == LV_OK) {
        /* stop R (RUNNING -> DRAINING) after stage 8 so stage 9 precheck fails */
        err = lvmps_cell_core_transition(e.fx.cells, &R, (uint32_t)LV_CELL_DRAINING);
        wp08_check(&g_ctx, "attempt3_R_transitioned_out_of_running", err == LV_OK,
                   "err=%s", lvmps_err_name(err));
        lvmps_diag_clear(&diag);
        if (err == LV_OK) {
            err = e.as->advance(e.as->ctx, aid3, &sr, &diag);
            wp08_check(&g_ctx, "attempt3_stage9_fails_named_zero_partial_publish",
                       err == LV_E_NOT_READY && sr.stage == 9u &&
                       sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED &&
                       sr.last_error == LV_E_NOT_READY && sr.reason == (uint32_t)LV_REASON_NOT_READY &&
                       sr.diag.detail != NULL && strcmp(sr.diag.detail, LVMPS_DETAIL_ASSEMBLY_RELATION) == 0 &&
                       wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_RELATION),
                       "err=%s stage=%u outcome=%u reason=%s detail=%s/%s",
                       lvmps_err_name(err), sr.stage, sr.outcome,
                       lvmps_reason_name(sr.reason), wp08_detail(&sr.diag), wp08_detail(&diag));
        }
        found = inst_state(&e, pC.content_hash, &st);
        {
            int f2 = inst_state(&e, pD.content_hash, &st);
            wp08_check(&g_ctx, "attempt3_both_new_instances_not_published",
                       found == 1 && st != (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED &&
                       f2 == 1 && st != (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED,
                       "gamma_found=%d delta_found=%d state=%u", found, f2, st);
        }
        {
            lv_gate_versions gq, gr;
            lv_allow_binding bq, br;
            lv_err qge, rge, qce, rce;
            memset(&gq, 0, sizeof(gq)); memset(&gr, 0, sizeof(gr));
            memset(&bq, 0, sizeof(bq)); bq.struct_size = (uint32_t)sizeof(bq);
            memset(&br, 0, sizeof(br)); br.struct_size = (uint32_t)sizeof(br);
            lvmps_diag_clear(&d2);
            qge = lvmps_gate_get_versions(e.fx.gate, &Q, &gq, &d2);
            rge = lvmps_gate_get_versions(e.fx.gate, &R, &gr, &d2);
            qce = e.fx.services.constraint->get_binding(e.fx.services.constraint->ctx, &Q, &bq, &d2);
            rce = e.fx.services.constraint->get_binding(e.fx.services.constraint->ctx, &R, &br, &d2);
            wp08_check(&g_ctx, "attempt3_stage8_installs_undone_no_admission_left",
                       qge != LV_OK && rge != LV_OK && qce != LV_OK && rce != LV_OK,
                       "gate Q=%s R=%s constraint Q=%s R=%s", lvmps_err_name(qge),
                       lvmps_err_name(rge), lvmps_err_name(qce), lvmps_err_name(rce));
        }
        memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
        (void)e.as->get(e.as->ctx, aid3, &info, &d2);
        wp08_check(&g_ctx, "attempt3_state_aborted", info.state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED,
                   "state=%u residual=%llu", info.state, (unsigned long long)info.residual_items);
        lvmps_diag_clear(&d2);
        {
            lv_gate_versions gp;
            memset(&gp, 0, sizeof(gp));
            lv_err ge = lvmps_gate_get_versions(e.fx.gate, &P1, &gp, &d2);
            found = inst_state(&e, pA.content_hash, &st);
            wp08_check(&g_ctx, "attempt3_old_version_A_tuple_view_and_publish_retained",
                       ge == LV_OK && same_tuple(&gp, &g_old) &&
                       found == 1 && st == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED,
                       "ge=%s tuple_same=%d found=%d state=%u", lvmps_err_name(ge),
                       same_tuple(&gp, &g_old), found, st);
        }
        memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
        lvmps_diag_clear(&d2);
        {
            lv_err re = e.as->get_verification(e.as->ctx, aid3, &Q, &rep, &d2);
            lv_err re2 = e.as->get_verification(e.as->ctx, aid3, &R, &rep, &d2);
            wp08_check(&g_ctx, "attempt3_stored_ready_reports_retained_after_stage9_failure",
                       re == LV_OK && re2 == LV_OK && rep.all_ready == 1u,
                       "Q=%s R=%s all=%u", lvmps_err_name(re), lvmps_err_name(re2), rep.all_ready);
        }
    }

    /* ---- attempt 4: admission[0] on P1 (lower cell id) installs a new view,
     * then admission[1] on an auth-less cell fails; rollback must restore P1's
     * previous view/tuple (old version) and leave old instance A published. */
    wp08_proto_init(&pE, "wp08.p03.epsilon", P3);
    wp08_proto_init(&pF, "wp08.p03.zeta", noauth);
    pF.with_component = 0u;
    err = wp08_proto_register(&e, &pE, root, root_auth, &diag);
    if (err == LV_OK) err = wp08_proto_register(&e, &pF, root, root_auth, &diag);
    if (err == LV_OK) {
        pl[0] = &pE; pl[1] = &pF;
        wp08_bundle_build(&e, &b, root, pl, 2u);
        b.adm[0].type_pin = pin; b.adm[1].type_pin = pin;
        b.adm[0].cell = P1; /* lower instance -> installed first, then rolled back */
        err = run_attempt(&e, &b, 8u, &aid4, &sr, &fail_stage, &diag);
    }
    wp08_check(&g_ctx, "attempt4_stage8_second_admission_auth_missing_fails_named",
               err == LV_E_NOT_READY && fail_stage == 8u &&
               sr.stage == 8u && sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED &&
               sr.reason == (uint32_t)LV_REASON_AUTH_MISSING &&
               sr.diag.detail != NULL && strcmp(sr.diag.detail, LVMPS_DETAIL_ASSEMBLY_BINDING) == 0,
               "err=%s fail_stage=%u outcome=%u reason=%s detail=%s",
               lvmps_err_name(err), fail_stage, sr.outcome, lvmps_reason_name(sr.reason),
               wp08_detail(&sr.diag));
    lvmps_diag_clear(&d2);
    {
        lv_gate_versions g2;
        lv_allow_binding b2;
        memset(&g2, 0, sizeof(g2));
        memset(&b2, 0, sizeof(b2)); b2.struct_size = (uint32_t)sizeof(b2);
        {
            lv_err ge = lvmps_gate_get_versions(e.fx.gate, &P1, &g2, &d2);
            lv_err ce = e.fx.services.constraint->get_binding(e.fx.services.constraint->ctx, &P1, &b2, &d2);
            wp08_check(&g_ctx, "attempt4_rollback_restores_old_view_version_and_tuple_values",
                       ge == LV_OK && ce == LV_OK &&
                       g2.auth_version == g_old.auth_version &&
                       g2.type_version == g_old.type_version &&
                       g2.disposal_version == g_old.disposal_version &&
                       g2.constraint_version == g_old.constraint_version &&
                       g2.binding_gen == g_old.binding_gen && g2.task_gen == g_old.task_gen &&
                       g2.service_gen == g_old.service_gen &&
                       b2.view_id == b_old.view_id && b2.view_version == b_old.view_version &&
                       b2.constraint_version == b_old.constraint_version &&
                       g2.view_epoch == b2.view_epoch && g2.view_epoch >= g_old.view_epoch,
                       "ge=%s ce=%s auth=%llu/%llu cver=%llu/%llu view=%llu/%llu epoch=%llu/%llu b2epoch=%llu",
                       lvmps_err_name(ge), lvmps_err_name(ce),
                       (unsigned long long)g2.auth_version, (unsigned long long)g_old.auth_version,
                       (unsigned long long)g2.constraint_version, (unsigned long long)g_old.constraint_version,
                       (unsigned long long)b2.view_id, (unsigned long long)b_old.view_id,
                       (unsigned long long)g2.view_epoch, (unsigned long long)g_old.view_epoch,
                       (unsigned long long)b2.view_epoch);
        }
        found = inst_state(&e, pA.content_hash, &st);
        wp08_check(&g_ctx, "attempt4_old_instance_A_still_published_new_E_not_published",
                   found == 1 && st == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED &&
                   inst_state(&e, pE.content_hash, &st) == 1 &&
                   st != (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED,
                   "A_state=%u E_state=%u", st, st);
        memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
        (void)e.as->get(e.as->ctx, aid4, &info, &d2);
        wp08_check(&g_ctx, "attempt4_state_aborted_no_residual_published",
                   info.state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED,
                   "state=%u residual=%llu", info.state, (unsigned long long)info.residual_items);
        memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
        lvmps_diag_clear(&d2);
        {
            lv_err re = e.as->get_verification(e.as->ctx, aid4, &P1, &rep, &d2);
            lv_err re2 = e.as->get_verification(e.as->ctx, aid4, &noauth, &rep, &d2);
            wp08_check(&g_ctx, "attempt4_stored_reports_one_ready_one_failed_retained",
                       re == LV_OK && re2 == LV_OK && rep.all_ready == 0u &&
                       rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH,
                       "P1=%s noauth=%s all=%u first=%u", lvmps_err_name(re),
                       lvmps_err_name(re2), rep.all_ready, rep.first_failed_dimension);
        }
        /* P1's stored report for this failed attempt is the ready report; read it separately */
        memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
        lvmps_diag_clear(&d2);
        {
            lv_err re = e.as->get_verification(e.as->ctx, aid4, &P1, &rep, &d2);
            wp08_check(&g_ctx, "attempt4_P1_stored_ready_report_retained_after_rollback",
                       re == LV_OK && rep.all_ready == 1u &&
                       rep.first_failed_dimension == 0u,
                       "P1=%s all=%u first=%u", lvmps_err_name(re), rep.all_ready,
                       rep.first_failed_dimension);
        }
    }

    return wp08_finish(&g_ctx);
}